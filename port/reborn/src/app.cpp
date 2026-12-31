// The log's settings, and what the app holds once the runtime is set up. The start and the end: title_app.cpp.
#if defined(BF_REBORN_LAYER)

#include <bf/reborn/app.h>
#include <bf/reborn/log.h>
#include <bf/runtime/host.h>

REXCVAR_DEFINE_STRING(log_level, "info", "Log", "Global log level: trace, debug, info, warn, error, critical, off")
    .allowed({"trace", "debug", "info", "warn", "error", "critical", "off"});
REXCVAR_DEFINE_STRING(log_file, "", "Log", "Log file path (empty = the next free name)");
REXCVAR_DEFINE_BOOL(log_verbose, false, "Log", "Enable verbose logging (sets level to trace)").debug_only();
REXCVAR_DEFINE_INT32(log_max_file_size_mb, 5, "Log", "Max log file size in MB before rotation").range(0, 4096); // SDK 0.12's: 0 never rotates, Diagnostics' Large is 200
REXCVAR_DEFINE_INT32(log_max_files, 20, "Log", "Max number of rotated log files to keep").range(1, 100);
REXCVAR_DEFINE_BOOL(log_console, true, "Log", "Write to the console");
// SDK 0.12 has this off, and a player's game has it with its file filter alone. A dedicated server has no filter: each
// line of its tick waited for the disk, 100 to 300 ms on a busy one (24 Dec 2026).
REXCVAR_DEFINE_BOOL(log_file_writer_thread, true, "Log",
                    "Write the log file on a thread of its own: a line logged never waits for the disk (always on "
                    "with a file filter)");

REXCVAR_DECLARE(std::string, cl); // shared_settings.cpp
REXCVAR_DECLARE(bool, guest_invalid_call_skip);

namespace rex
{
namespace
{

bool failed(u32 status)
{
    return static_cast<i32>(status) < 0;
}

} // namespace

Runtime::Runtime(bf::reborn::Host &host, const PathConfig &paths) : host_(host), paths_(paths)
{
    bf::reborn::set_host(&host_);
}

Runtime::~Runtime()
{
    bf::reborn::set_game_input(nullptr);
    if (input_)
        input_->Shutdown();
    kernel_.reset();
    bf::reborn::set_host(nullptr);
}

bool Runtime::Setup(const PPCImageInfo &image, RuntimeConfig config, ui::Window *window)
{
    graphics_ = std::move(config.graphics);
    if (config.input_factory)
        input_ = config.input_factory(false);
    if (input_ && failed(input_->Setup()))
    {
        REXLOG_ERROR("Input setup failed");
        return false;
    }

    bf::reborn::StartConfig start;
    start.game_root = paths_.game_data_root;
    start.user_root = paths_.user_data_root;
    start.update_root = paths_.update_data_root;
    start.cache_root = paths_.cache_root;
    start.language = bf::reborn::title_language();
    start.command_line = REXCVAR_GET(cl);
    start.image = &image;
    start.window = window;
    start.input = input_.get();
    start.graphics = graphics_.get();
    start.audio = config.audio_factory && config.audio_factory();
    start.title_ended = std::move(config.title_ended);
    const u32 status = host_.setup(start);
    if (failed(status))
    {
        REXLOG_ERROR("Runtime setup failed: {:08X}", status);
        return false;
    }
    bf::runtime::set_invalid_call_skip(REXCVAR_GET(guest_invalid_call_skip));
    cvar::RegisterChangeCallback("guest_invalid_call_skip", [](std::string_view, std::string_view value) {
        bool on = false;
        cvar::ParseValue(value, on);
        bf::runtime::set_invalid_call_skip(on);
    });
    bf::reborn::set_game_input(input_.get());
    kernel_ = std::make_unique<system::KernelState>(host_);
    return true;
}

} // namespace rex

#endif
