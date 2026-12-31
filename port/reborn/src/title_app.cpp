// SDK 0.12's TitleApp on our layer, for Reborn 0.4.8.7's Bf1943App (bf/reborn/title_app.h). Task T-0243.
//
// What each phase does here:
// - kStart: our program's own defaults, the default paths at the title layer, OnConfigure, OnSettingsSettled, then the
//   log.
//   The command line, the environment and the config file were already applied by Reborn's own main, to the one
//   registry, so the title layer stays below them as SDK 0.12's does.
// - kProviders: the renderer's choice from gpu.driver, the input and sound factories, the runtime's host. Then the
//   modules the app registers (OnRegisterModules) are connected and started, as SDK 0.12 does with its own; our layer
//   loads no module of its own and no DLL. hid.drivers selects pad drivers from their driver lists (start_modules,
//   module_pad_driver).
// - kRunning: our SDL window, overlay and Dear ImGui drawer, or none when the app needs no window or ui.driver is
//   none; then OnInit.
// - LaunchTitle: the runtime set up on title.game_root and default.xex loaded (load_title), OnTitleLaunch, the title
//   attached, the main thread started. Its end calls OnTitleExit on the UI thread.
// - Shutdown: the title stopped (TerminateTitle), OnShutdown, the log flushed. Reborn's main then ends the process
//   without a teardown.
#if defined(BF_REBORN_LAYER)

#include <bf/reborn/cache_keeper.h>
#include <bf/reborn/crash.h>
#include <bf/reborn/game_files.h>
#include <bf/reborn/keybinds.h>
#include <bf/reborn/log.h>
#include <bf/reborn/log_category.h>
#include <bf/reborn/player_file.h>
#include <bf/reborn/scripted_run.h>
#include <bf/reborn/second_start.h>
#include <bf/reborn/shortcut_keys.h>
#include <bf/reborn/menu_scene.h>
#include <bf/reborn/split_screen.h>
#include <bf/reborn/start_parts.h>
#include <bf/reborn/stop_signals.h>
#include <bf/reborn/tick_files.h>
#include <bf/reborn/title_app.h>
#include <bf/reborn/window_sdl.h>

#include "command_line.h"
#include "platform/core/thread_name.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>

REXCVAR_DECLARE(std::string, log_level); // app.cpp
REXCVAR_DECLARE(std::string, log_file);
REXCVAR_DECLARE(bool, log_verbose);
REXCVAR_DECLARE(std::int32_t, log_max_file_size_mb);
REXCVAR_DECLARE(std::int32_t, log_max_files);
REXCVAR_DECLARE(bool, log_file_writer_thread);
REXCVAR_DECLARE(bool, log_console);
REXCVAR_DECLARE(bool, fullscreen);

namespace
{

// SDK 0.12's settings that SDK 0.10 never had, under their SDK 0.12 names (settings_registry.h). Each says what our
// layer does with it.
std::string &ui_title_storage()
{
    static std::string value;
    return value;
}
std::string &ui_driver_storage()
{
    static std::string value = "sdl";
    return value;
}
std::string &gpu_driver_storage()
{
    static std::string value = "bfnative";
    return value;
}
std::string &log_root_storage()
{
    static std::string value;
    return value;
}
bool &toast_storage()
{
    static bool value = true;
    return value;
}
bool &keep_memory_storage()
{
    static bool value = false;
    return value;
}
bool &shared_pads_storage()
{
    static bool value = false;
    return value;
}
std::string &hid_drivers_storage()
{
    static std::string value = "sdl3";
    return value;
}

// The window's title (empty: the app's name).
auto g_ui_title = rex::cvar::MakeFlag<std::string>("ui.title", &ui_title_storage, std::string(), "UI");
// sdl: our SDL window. none: no window (headless).
auto g_ui_driver =
    std::move(rex::cvar::MakeFlag<std::string>("ui.driver", &ui_driver_storage, std::string("sdl"), "UI"))
        .allowed({"sdl", "none"});
// bfnative: our render layer. null: nothing drawn (a dedicated server). vulkan: SDK 0.12's own Vulkan driver, not in
// this build (bfnative is used).
auto g_gpu_driver =
    std::move(rex::cvar::MakeFlag<std::string>("gpu.driver", &gpu_driver_storage, std::string("bfnative"), "GPU"))
        .allowed({"bfnative", "null", "vulkan"});
// The log's folder when log.file_name names none (empty: logs beside the program).
auto g_log_root = rex::cvar::MakeFlag<std::string>("app.log_root", &log_root_storage, std::string(), "Log");
// Kept for Reborn's settings: our layer has no popup of its own, so nothing is shown either way.
auto g_toast = rex::cvar::MakeFlag<bool>("ui.achievement_toast", &toast_storage, true, "UI");
// Kept: our runtime never unmaps the guest's memory before the process ends, so it always stays.
auto g_keep_memory =
    rex::cvar::MakeFlag<bool>("runtime.keep_guest_memory_at_exit", &keep_memory_storage, false, "Runtime");
// Every pad feeds the one player. Reborn's app sets it on Linux, where a handheld shows several pads for one.
auto g_shared_pads = rex::cvar::MakeFlag<bool>("hid.shared_pads", &shared_pads_storage, false, "Input");
// SDK 0.12's list of pad drivers, in order, with commas. sdl3 (and xinput) are our SDL pads; another name is a driver
// of an app module, such as the developers' scripted pad (BF_DEV_PAD, devpad). The keyboard and mouse and the stand in
// are always there.
auto g_hid_drivers =
    rex::cvar::MakeFlag<std::string>("hid.drivers", &hid_drivers_storage, std::string("sdl3"), "Input");

constexpr std::uint32_t kWindowWidth = 1280;
constexpr std::uint32_t kWindowHeight = 720;
constexpr std::size_t kOverlayLayer = 64;
constexpr int kFrameWaitMs = 16;
constexpr int kUnnamedTest = 3; // the exit code of a test that named no folder

std::atomic<bool> g_shutdown{false};
std::atomic<bool> g_shutdown_code_given{false};
std::atomic<std::int32_t> g_exit_code{0};
std::atomic<bool> g_no_card{false};
std::atomic<rex::ui::WindowedAppContext *> g_context{nullptr};
std::atomic<rex::ui::IUISystem *> g_ui{nullptr};

bool failed(u32 status)
{
    return static_cast<i32>(status) < 0;
}

// SDL's paths are UTF-8.
std::filesystem::path from_utf8(const char *text)
{
    return text ? std::filesystem::path(std::u8string(reinterpret_cast<const char8_t *>(text)))
                : std::filesystem::path();
}

std::filesystem::path executable_folder()
{
    std::filesystem::path folder = from_utf8(SDL_GetBasePath());
    return folder.has_filename() ? folder : folder.parent_path();
}

// Whether this copy is a release that players got: only its package has this file, from scripts/r2d/make_zip.py or
// make_appimage.py with --release. So a release is the very program that was tested.
bool is_a_release()
{
    std::error_code error;
    return std::filesystem::is_regular_file(executable_folder() / "data" / "release.txt", error);
}

void set_switch(const char *name, const char *value)
{
#if defined(_WIN32)
    _putenv_s(name, value); // SDL's own does not reach getenv here
#else
    setenv(name, value, 1);
#endif
}

// A card that was lost with this very program: the next start draws in the most careful way there is, and the log says so.
// Nobody has to choose anything. The first line of the file names the program, so another one begins without it, and each
// loss adds a line (tell_of_lost_card of bind_render.cpp). The words for the log, or none.
std::string help_after_lost_cards(const std::filesystem::path &user)
{
    std::filesystem::path file = user / "lost_card.txt";
    if (const char *const other = std::getenv("BF_RENDER_LOST_FILE"); other && *other)
        file = other; // a test's
    std::error_code error;
    std::filesystem::path program = executable_folder() / "bf1943.exe";
#if !defined(_WIN32)
    program = std::filesystem::read_symlink("/proc/self/exe", error);
#endif
    const auto bytes = std::filesystem::file_size(program, error);
    const auto time = std::filesystem::last_write_time(program, error).time_since_epoch().count();
    const std::string name = std::to_string(error ? 0 : bytes) + " " + std::to_string(error ? 0 : time);
    std::string line;
    int lost = 0;
    {
        std::ifstream in(file);
        if (in && std::getline(in, line) && line == name)
            while (std::getline(in, line))
                ++lost;
        else
        {
            in.close();
            std::filesystem::create_directories(file.parent_path(), error);
            std::ofstream(file, std::ios::binary) << name << "\n";
        }
    }
#if defined(_WIN32)
    _wputenv_s(L"BF_RENDER_LOST_FILE", file.c_str()); // a player's folder may have any letters
#else
    set_switch("BF_RENDER_LOST_FILE", file.c_str());
#endif
    if (!lost)
        return {};
    std::string words = "the graphics card was lost " + std::to_string(lost) +
                        " time(s) with this program, so this start draws in the most careful way:";
    for (const auto &[key, value] : {std::pair{"BF_RENDER_CAREFUL", "1"}, std::pair{"BF_RENDER_FAULT", "1"},
                                     std::pair{"BF_RENDER_CALLS", "0"}, std::pair{"BF_RENDER_PRESENT_THREAD", "0"},
                                     std::pair{"BF_RENDER_PRESENT_QUEUE", "0"}, std::pair{"BF_RENDER_POOL", "0"},
                                     std::pair{"BF_RENDER_SPARSE", "0"}})
    {
        if (std::getenv(key) && std::string_view(key) != "BF_RENDER_FAULT")
            continue;
        set_switch(key, value);
        words += std::string(" ") + (key + 10) + "=" + value;
    }
    return words;
}

std::filesystem::path user_folder()
{
#if defined(_WIN32)
    std::filesystem::path documents = from_utf8(SDL_GetUserFolder(SDL_FOLDER_DOCUMENTS));
    return documents.has_filename() ? documents : documents.parent_path();
#else
    if (const char *data = std::getenv("XDG_DATA_HOME"))
        return data;
    if (const char *home = std::getenv("HOME"))
        return std::filesystem::path(home) / ".local" / "share";
    return from_utf8(SDL_GetUserFolder(SDL_FOLDER_HOME)) / ".local" / "share";
#endif
}

// The UI thread's loop with no window: the calls sent to it, and a sleep until one comes.
class HeadlessContext final : public rex::ui::WindowedAppContext
{
public:
    ~HeadlessContext() override { finish_calls(); }

    void wait_frame(int timeout_ms)
    {
        std::unique_lock lock(mutex_);
        wake_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this] { return woken_; });
        woken_ = false;
    }

protected:
    void wake_loop() override
    {
        {
            std::lock_guard lock(mutex_);
            woken_ = true;
        }
        wake_.notify_one();
    }

private:
    std::mutex mutex_;
    std::condition_variable wake_;
    bool woken_ = false;
};

// What a driver of an app module gets at Initialize: nothing on our layer (bf/reborn/driver.h).
class DriverContext final : public rex::IDriverContext
{
};

// The binds' keys.
class BindKeys final : public rex::ui::WindowInputListener
{
public:
    void OnKeyDown(rex::ui::KeyEvent &event) override { rex::ui::ProcessKeyEvent(event); }
};

} // namespace

void bf::reborn::take_over_storage(const std::filesystem::path &cache)
{
    const std::filesystem::path theirs = cache / "native_x_renderer", ours = cache / "renderer";
    std::error_code error;
    if (std::filesystem::exists(ours, error) || !std::filesystem::is_directory(theirs, error))
        return;
    std::filesystem::rename(theirs, ours, error);
    if (error)
        REXLOG_WARN("The shaders and pipelines of an earlier version are made again: {}", error.message());
    else
        REXLOG_INFO("The shaders and pipelines of an earlier version are taken over");
}

namespace rex
{

bool NoGraphicsCard()
{
    return g_no_card.load();
}

namespace app
{

void RequestShutdown(std::int32_t exit_code)
{
    if (!g_shutdown_code_given.exchange(true))
        g_exit_code.store(exit_code);
    g_shutdown.store(true, std::memory_order_release);
    if (ui::WindowedAppContext *context = g_context.load(std::memory_order_acquire))
        context->CallInUIThreadDeferred([] {}); // wakes the loop
}

bool ShutdownRequested()
{
    return g_shutdown.load(std::memory_order_acquire);
}

TitleApp::TitleApp(std::string_view name, const PPCImageInfo &image) : name_(name), image_(image)
{
}

TitleApp::~TitleApp()
{
    // The title's main thread may still run: the process ends without a teardown (Reborn's main).
    if (main_thread_wait_.joinable())
        main_thread_wait_.detach();
    if (window_ && ui_)
        window_->RemoveListener(ui_.get());
    kernel::SetProcessRuntime(nullptr);
    g_ui.store(nullptr);
    g_context.store(nullptr);
}

void TitleApp::ReportError(std::string_view message)
{
    REXLOG_ERROR("{}", message);
    std::fprintf(stderr, "[ERROR] %.*s\n", static_cast<int>(message.size()), message.data());
}

bool TitleApp::fail(std::string_view message)
{
    failed_ = true;
    ReportError(message);
    return false;
}

namespace
{

// The options of the command line that have set nothing yet, judged as Reborn's own program does it. SDK 0.12's name of
// a setting that ours keeps under its older one sets that one. An option of the old runtime for which our program has
// no setting is named in the log and left out. One that neither program knows, or a value that a setting of the runtime
// does not take, ends the start: whoever mistyped it is told so, and does not play or run a server without it. (A
// setting of the game itself keeps its value when it does not take the one given, there as here.)
std::string option_error()
{
    std::string unknown;
    for (const cvar::IdleOption &option : cvar::IdleOptions())
    {
        const std::string_view ours = SettingsRegistry::OurName(option.name);
        if (!cvar::GetFlagInfo(ours))
        {
            if (bf::reborn::option_of_old_runtime(option.name))
                REXLOG_WARN("Command line: {} left out (the old runtime's, not a setting of this program)", option.word);
            else
                unknown += (unknown.empty() ? "'" : ", '") + option.word + "'";
            continue;
        }
        if (!option.refused && cvar::SetFlagFromCommandLine(ours, option.value))
            continue;
        if (SettingsRegistry::IsRuntimeSetting(ours))
            return option.name + " does not take '" + option.value + "'";
        REXLOG_WARN("Command line: {} left out (the setting does not take the value)", option.word);
    }
    return unknown.empty() ? unknown : "unknown option " + unknown;
}

} // namespace

bool TitleApp::Init(const CLIArgList &args)
{
    phase_.store(AppPhase::kStart);
    bf::reborn::start_part("the settings and the player's folder");
    if (std::string why; !bf::reborn::split_screen::begin(&why))
    {
        std::fprintf(stderr, "[ERROR] split screen: %s\n", why.c_str());
        std::fflush(nullptr);
        std::_Exit(EXIT_FAILURE); // the first game says so to its player
    }
    bf::reborn::hear_stop_signals([] { RequestShutdown(0); });
    // A copy that is not a release takes no update: it would put the released program in its place. And Reborn's server
    // gets no pipeline list, whose lines ours do not fit. bf1943.toml and the command line, which Reborn's main has read
    // by now, can switch both on.
    if (!is_a_release())
    {
        cvar::SetProgramDefault("bf_update_feed", "");
        // A test copy says what a card of AMD was at when it is lost (port/renderer/backend/trail.h). It costs a little speed.
        if (!std::getenv("BF_RENDER_FAULT"))
            set_switch("BF_RENDER_FAULT", "amd");
    }
    cvar::SetProgramDefault("bf_share_pipelines", "false");
    for (const std::string &word : args.GetAll())
        REXLOG_WARN("Command line: '{}' left (this program takes no positional word)", word);

    // SDK 0.12's default roots, under the layer of every source: OnConfigure sees them and may change them.
    const std::string documents = (user_folder() / name_).string();
    const bool named = !REXCVAR_GET(user_data_root).empty();
    if (!named)
        cvar::SetFlagAtTitle("user_data_root", documents);
    if (REXCVAR_GET(cache_root).empty())
        cvar::SetFlagAtTitle("cache_root", (std::filesystem::path(REXCVAR_GET(user_data_root)) / "cache").string());

    // The names stay for saved settings and for Reborn's app, whose OnConfigure empties them (ui.bind.*): those overlays
    // of the old runtime are not in this build.
    for (const auto &[name, key] : {std::pair{"bind_debug_overlay", "F3"}, std::pair{"bind_console", "Backtick"},
                                    std::pair{"bind_settings", "F4"}, std::pair{"bind_achievements", "F7"}})
        ui::RegisterBind(name, key, "An overlay of the old runtime, not in this build", nullptr);

    if (auto result = OnConfigure(REX_SETTINGS()); !result.has_value())
        return fail("The settings could not be set: " + result.error().GetDescription());
    if (const std::string error = option_error(); !error.empty())
        return fail("command line failed: " + error);
    // The players' program has chosen the folder beside it by now. The developers' would go on with the documents of whoever
    // uses this PC, and a test did, twice, on 24 December 2026.
    if (!named && bf::reborn::scripted_run() && REXCVAR_GET(user_data_root) == documents)
        refuse_unnamed_test();
    if (ui_driver_storage() != "none" && bf::reborn::runs_already(REXCVAR_GET(user_data_root)))
    {
        std::fflush(nullptr);
        std::_Exit(EXIT_SUCCESS); // the window that the player wants is in front now
    }
    bf::reborn::keep_cache(REXCVAR_GET(cache_root), bf::reborn::level_loads); // before anybody reads it
    const std::string careful =
        ui_driver_storage() != "none" ? help_after_lost_cards(REXCVAR_GET(user_data_root)) : std::string();
    if (ui_driver_storage() != "none") // Reborn's app looks for the graphics cards in the next hook
        bf::reborn::before_graphics(REXCVAR_GET(cache_root), REXCVAR_GET(user_data_root));
    if (auto result = OnSettingsSettled(REX_SETTINGS()); !result.has_value())
        return fail("The settings could not be applied: " + result.error().GetDescription());
    bf::reborn::start_disks(REXCVAR_GET(user_data_root), REXCVAR_GET(user_data_root));
    if (!start_log())
        REXLOG_WARN("The log file could not be opened");
    if (!careful.empty())
        REXLOG_WARN("render: {}", careful);
    bf::reborn::set_last_words({name_, ui_title_storage().empty() ? name_ : ui_title_storage(),
                                ui_driver_storage() != "none"});
    bf::reborn::take_over_storage(REXCVAR_GET(cache_root));
    REXLOG_DEBUG("{} starting", name_);

    phase_.store(AppPhase::kProviders);
    bf::reborn::start_part("the start of the app's modules");
    if (!start_providers())
        return fail("The renderer or the runtime's host could not be set up. See the log for details.");
    const AppSysRequirements needs = GetRequirements();
    OnRegisterModules(modules_);
    if (!start_modules())
        return fail("An app module could not be started. See the log for details.");

    phase_.store(AppPhase::kRunning);
    bf::reborn::start_part("the opening of the window");
    if (needs.ui && ui_driver_storage() != "none")
        bf::reborn::split_screen::start_as_asked();
    if (!start_ui(needs.ui && ui_driver_storage() != "none"))
        return fail("The window and its presentation could not be set up.");
    bf::reborn::start_part("the start of Reborn's menus");
    if (ui_driver_storage() != "none") // a server goes on without the file: another map may be whole
        bf::reborn::on_broken_game([this] { title_ended(kernel::TitleExitReason::kTitleDataError); });
    if (auto result = OnInit(); !result.has_value())
        return fail("The app could not start: " + result.error().GetDescription());
    return start_drawing(false);
}

// Ends the program before anything of the folder was read or made.
void TitleApp::refuse_unnamed_test()
{
    constexpr const char *kWords = "a test must name its folder: BF_DEV_SCRIPTED=1 is set and --user_data_root is not";
    std::fprintf(stderr, "[ERROR] %s\n", kWords);
    if (!REXCVAR_GET(log_file).empty() && start_log())
    {
        REXLOG_ERROR("{}", kWords);
        rex::DrainLogFile(std::chrono::seconds(2));
    }
    std::fflush(nullptr);
    std::_Exit(kUnnamedTest);
}

// Without a renderer there is only an empty window: the player is told and the program ends.
bool TitleApp::start_drawing(bool in_game)
{
    bool no_card = false;
    if (!overlay_ || overlay_->can_draw(in_game, no_card))
        return true;
    g_no_card.store(no_card);
    phase_.store(AppPhase::kRunning);
    return fail(no_card ? "no graphics card and driver that can draw the game" : "the renderer did not start");
}

bool TitleApp::start_log()
{
    bf::reborn::LogConfig log;
    std::string level = REXCVAR_GET(log_level);
    if (REXCVAR_GET(log_verbose) && level == "info")
        level = "trace";
    bf::reborn::parse_log_level(level, log.level);
    log.max_bytes = static_cast<long long>(REXCVAR_GET(log_max_file_size_mb)) * 1024 * 1024;
    log.max_files = REXCVAR_GET(log_max_files);
    log.writer_thread = REXCVAR_GET(log_file_writer_thread);
    log.console = REXCVAR_GET(log_console);
    log.file = REXCVAR_GET(log_file);
    log.folder = log_root_storage().empty() ? executable_folder() / "logs" : std::filesystem::path(log_root_storage());
    log.app = name_;
    const bool opened = bf::reborn::log_open(log);
    cvar::RegisterChangeCallback("log_level", [](std::string_view, std::string_view value) {
        bf::reborn::LogLevel now;
        if (bf::reborn::parse_log_level(value, now))
            bf::reborn::set_log_level(now);
    });
    return opened;
}

bool TitleApp::start_providers()
{
    const std::string driver = gpu_driver_storage();
    if (driver == "null")
    {
        config_.graphics = system::LoadGpuPlugin("bfnative", "null");
    }
    else
    {
        if (driver == "vulkan")
            REXLOG_WARN("gpu.driver vulkan: SDK 0.12's own Vulkan driver is not in this build; bfnative draws");
        config_.graphics = system::LoadGpuPlugin("bfnative");
    }
    if (!config_.graphics)
        return false;
    config_.audio_factory = [] { return true; };
    // Called when the title loads, after the app's modules started (Init), so their pad drivers can be selected.
    config_.input_factory = [this](bool tool_mode) -> std::unique_ptr<system::IInputSystem> {
        auto input = input::CreateInputSystem(tool_mode, hid_drivers_storage(), shared_pads_storage(),
                                              [this](std::string_view name) { return module_pad_driver(name); });
        input->SetConnectionListener([this](std::uint32_t user, bool connected) {
            // XN_SYS_INPUTDEVICESCHANGED: the game looks again whether its player has a controller.
            constexpr u32 kInputDevicesChanged = 0x12;
            if (connected)
                REXLOG_INFO("New controller connected to user {}.", user);
            else
                REXLOG_INFO("Controller disconnected from user {}.", user);
            host_->broadcast_notice(kInputDevicesChanged, 0);
        });
        return input;
    };
    host_ = bf::reborn::create_host();
    if (!host_)
    {
        REXLOG_ERROR("The runtime's host could not be made");
        return false;
    }
    return true;
}

bool TitleApp::start_ui(bool with_window)
{
    if (with_window)
    {
        auto context = std::make_unique<ui::SDLWindowedAppContext>();
        if (!context->Initialize())
            return false;
        context_ = std::move(context);
    }
    else
    {
        context_ = std::make_unique<HeadlessContext>();
        headless_ = true;
        REXLOG_INFO("No window: the app runs headless");
    }
    g_context.store(context_.get(), std::memory_order_release);

    if (with_window)
    {
        const std::string title = ui_title_storage().empty() ? name_ : ui_title_storage();
        window_ = ui::Window::Create(*context_, title, kWindowWidth, kWindowHeight);
        if (!window_)
            return false;
        keys_ = std::make_unique<BindKeys>();
        window_->AddInputListener(keys_.get(), 0);
        if (REXCVAR_GET(fullscreen))
            window_->SetFullscreen(true);
        cvar::RegisterChangeCallback("fullscreen", [this](std::string_view, std::string_view value) {
            bool on = false;
            cvar::ParseValue(value, on);
            context_->CallInUIThread([this, on] {
                if (window_)
                    window_->SetFullscreen(on);
            });
        });
        if (!window_->Open())
        {
            REXLOG_ERROR("Failed to create window");
            return false;
        }
        overlay_ = host_->create_overlay(*window_, config_.graphics.get());
        drawer_ = std::make_unique<ui::ImGuiDrawer>(window_.get(), kOverlayLayer);
        drawer_->set_renderer(overlay_.get());
    }
    ui_ = std::make_unique<ui::IUISystem>(*context_, window_.get(), drawer_.get());
    if (window_)
        window_->AddListener(ui_.get());
    g_ui.store(ui_.get(), std::memory_order_release);
    return true;
}

bool TitleApp::RunFrame()
{
    if (!context_ || ShutdownRequested())
        return false;
    if (!headless_)
    {
        static_cast<ui::SDLWindowedAppContext *>(context_.get())->RunFrame(kFrameWaitMs);
    }
    else
    {
        static_cast<HeadlessContext *>(context_.get())->wait_frame(kFrameWaitMs);
        context_->ExecutePendingFunctionsFromUIThread();
    }
    return !ShutdownRequested();
}

void TitleApp::Run()
{
    while (RunFrame())
    {
    }
}

bool TitleApp::load_title()
{
    PathConfig paths;
    paths.game_data_root = REXCVAR_GET(game_data_root);
    paths.user_data_root = REXCVAR_GET(user_data_root);
    paths.update_data_root = REXCVAR_GET(update_data_root);
    paths.cache_root = REXCVAR_GET(cache_root);
    if (paths.cache_root.empty())
        paths.cache_root = paths.user_data_root / "cache";
    if (paths.game_data_root.empty())
        return fail("title.game_root was not provided.");
    bf::reborn::start_disks(paths.game_data_root, paths.user_data_root);
    std::error_code error;
    if (!std::filesystem::is_directory(paths.game_data_root, error))
        return fail("title.game_root does not exist: " + paths.game_data_root.string());

    const std::filesystem::path on_disk = paths.game_data_root / "default.xex";
    host_->image_to_come(on_disk);
    runtime_ = std::make_unique<Runtime>(*host_, paths);
    config_.title_ended = [this](kernel::TitleExitReason reason) { title_ended(reason); };
    if (!runtime_->Setup(image_, std::move(config_), window_.get()))
        return fail("The runtime could not be set up. See the log for details.");
    if (system::IInputSystem *input = runtime_->input_system())
    {
        if (window_)
            input->AttachWindow(window_.get());
        input->SetActiveCallback([] { return true; }); // no overlay of the runtime's takes the input
        input_.attach(input);
    }

    const std::string image = "game:\\default.xex";
    if (!std::filesystem::is_regular_file(on_disk, error))
        return fail("Entrypoint XEX not found: " + on_disk.string());
    const u32 status = host_->load_image(image);
    if (failed(status))
        return fail(std::format("Failed to load XEX ({}): {:08X}", image, status));
    runtime_->kernel_state()->LoadAchievementsData(paths.user_data_root);
    // Not in the server of a match that a player hosts: that player waits for it, and their own program looks.
    if (ui_driver_storage() == "none" && cvar::GetFlagByName("bf_gm_parent_pid") == "0")
        bf::reborn::look_after_a_crash(paths.game_data_root, paths.user_data_root / "crashes");
    return true;
}

bool TitleApp::LaunchTitle()
{
    phase_.store(AppPhase::kTitleLaunch);
    bf::reborn::start_part("the loading of the game's program");
    if (!load_title())
    {
        phase_.store(AppPhase::kRunning);
        return false;
    }
    bf::reborn::start_part("the launch");
    title_ = std::make_unique<kernel::TitleRuntime>(*runtime_->kernel_state());
    kernel::SetProcessRuntime(title_.get());
    if (auto result = OnTitleLaunch(*title_); !result.has_value())
    {
        phase_.store(AppPhase::kRunning);
        return fail("The game could not be launched: " + result.error().GetDescription());
    }

    bf::reborn::GuestThreadInfo info;
    bool made = host_->prepare_main_thread(&info);
    // REX_TEST_FAIL_LAUNCH=1 (Reborn's tests): as if the module had not launched.
    if (const char *test = std::getenv("REX_TEST_FAIL_LAUNCH"); test && *test == '1')
        made = false;
    if (!made)
    {
        phase_.store(AppPhase::kRunning);
        return fail("Failed to launch module");
    }
    bf::reborn::start_part("the start of the renderer");
    title_->NoteAttached(); // before the guest runs, as SDK 0.12's OnTitleAttached: here Reborn starts the renderer
    if (!start_drawing(true))
        return false;
    // Up to its first picture (port/app/reborn_side/layers_reborn.cpp). A server shows none.
    bf::reborn::start_part("the game's own start", std::chrono::seconds(5));
    host_->resume_main_thread();
    phase_.store(AppPhase::kTitleRunning);
    if (headless_)
        bf::reborn::start_through();

    main_thread_wait_ = std::thread([this] {
        bf::name_this_thread("BF Title end");
        host_->wait_main_thread();
        REXLOG_INFO("Execution complete");
        title_ended(kernel::TitleExitReason::kNormalExit);
    });
    return true;
}

void TitleApp::title_ended(kernel::TitleExitReason reason)
{
    if (title_end_told_.exchange(true) || ShutdownRequested())
        return;
    context_->CallInUIThreadDeferred([this, reason] {
        phase_.store(AppPhase::kTitleStop);
        OnTitleExit(reason);
    });
}

bool TitleApp::start_modules()
{
    for (IModule *module : modules_)
    {
        if (!module)
            continue;
        if (auto result = module->Connect(module_factory_); !result.has_value())
        {
            REXLOG_ERROR("App module '{}' did not connect: {}", module->GetName(), result.error().GetDescription());
            return false;
        }
        if (auto result = module->Init(); !result.has_value())
        {
            REXLOG_ERROR("App module '{}' did not start: {}", module->GetName(), result.error().GetDescription());
            module->Disconnect();
            return false;
        }
        started_modules_.push_back(module);
        REXLOG_INFO("App module '{}' started", module->GetName());
    }
    return true;
}

void TitleApp::stop_modules()
{
    // In the reverse order, as SDK 0.12. A pad driver of a module stays with the input system, which the process's end
    // takes with it (no teardown); the scripted pad's module needs nothing of it.
    for (auto it = started_modules_.rbegin(); it != started_modules_.rend(); ++it)
    {
        (*it)->Shutdown();
        (*it)->Disconnect();
    }
    started_modules_.clear();
}

std::unique_ptr<input::InputDriver> TitleApp::module_pad_driver(std::string_view name)
{
    for (IModule *module : started_modules_)
    {
        auto *drivers = static_cast<IDriverModule *>(
            QueryModule(*module, IDriverModule::kInterface.name, IDriverModule::kInterface.version));
        if (!drivers)
            continue;
        for (const DriverRegistration &entry : drivers->GetDrivers())
        {
            if (entry.type != DriverType::kInput || entry.name != name || !entry.create)
                continue;
            std::unique_ptr<IDriver> driver = entry.create();
            if (!driver)
                return nullptr;
            static DriverContext context;
            if (auto result = driver->Initialize(context); !result.has_value())
            {
                REXLOG_WARN("input drivers: '{}' did not start: {}", name, result.error().GetDescription());
                return nullptr;
            }
            // A registration of type kInput makes a pad driver (SDK 0.12's rule).
            return bf::reborn::wrap_pad_driver(
                std::unique_ptr<hid::IInputDriver>(static_cast<hid::IInputDriver *>(driver.release())));
        }
    }
    return nullptr;
}

int TitleApp::Shutdown()
{
    const bool code_given = g_shutdown_code_given.load();
    g_shutdown.store(true, std::memory_order_release); // the title's end no longer calls OnTitleExit
    phase_.store(AppPhase::kShutdown);
    bf::reborn::on_broken_game({});
    bf::reborn::give_way_to_the_next_start();
    bf::reborn::after_graphics();
    bf::reborn::shortcut_keys().back(); // the window may still have the keyboard
    kernel::SetProcessRuntime(nullptr);
    // The title first, as SDK 0.12 stops it before OnShutdown. No teardown: a guest thread left running can hold a
    // lock it needs, and the process ends right after (Reborn's main).
    if (runtime_ && runtime_->kernel_state())
        runtime_->kernel_state()->TerminateTitle();
    FlushLogging();
    OnShutdown();
    stop_modules();
    bf::reborn::menu_scene::end();
    bf::reborn::split_screen::end();
    bf::reborn::tick_files::finish_all();
    if (!bf::reborn::finish_player_files(std::chrono::minutes(1)))
        REXLOG_WARN("the disk did not take the player's files within a minute: what was changed last may be lost");
    bf::reborn::leave_cache(std::chrono::seconds(5));
    FlushLogging();
    bf::reborn::stop_signals_done();
    const int code = code_given ? g_exit_code.load() : failed_ ? EXIT_FAILURE : EXIT_SUCCESS;
    std::fflush(nullptr); // as Reborn's main does in front of the end
    bf::reborn::leave(code);
    return code;
}

} // namespace app

namespace ui
{

IUISystem::IUISystem(WindowedAppContext &context, Window *window, ImGuiDrawer *drawer)
    : context_(context), window_(window), drawer_(drawer)
{
}

IUISystem::~IUISystem() = default;

ScopeGuard IUISystem::AddEventListener(IUIEventListener &listener)
{
    {
        std::lock_guard lock(mutex_);
        listeners_.push_back(&listener);
    }
    return ScopeGuard([this, at = &listener] {
        std::lock_guard lock(mutex_);
        std::erase(listeners_, at);
    });
}

ImFontAtlas &IUISystem::GetFonts()
{
    return *drawer_->GetIO().Fonts;
}

bool IUISystem::PostTask(std::function<void()> task)
{
    return context_.CallInUIThreadDeferred(std::move(task));
}

void IUISystem::send(UIEvent::Type type)
{
    std::vector<IUIEventListener *> listeners;
    {
        std::lock_guard lock(mutex_);
        listeners = listeners_;
    }
    const UIEvent event(window_, type);
    for (IUIEventListener *listener : listeners)
        listener->OnUIEvent(event);
}

void IUISystem::OnClosing(UIEvent &)
{
    REXLOG_INFO("Window closing, shutting down...");
    send(UIEvent::Type::kClosing);
    app::RequestShutdown(0); // the close button ends the app, as SDK 0.12's
}

bool IUISystem::OnCloseRequested(UIEvent &)
{
    // Before the close, as SDK 0.12: Reborn keeps the map editor's unsaved work here. The close goes on.
    send(UIEvent::Type::kClose);
    return true;
}

void IUISystem::OnMinimized(UIEvent &)
{
    send(UIEvent::Type::kMinimized);
}

void IUISystem::OnRestored(UIEvent &)
{
    send(UIEvent::Type::kRestored);
}

void IUISystem::OnResize(UISetupEvent &)
{
    send(UIEvent::Type::kResize);
}

void IUISystem::OnDpiChanged(UISetupEvent &)
{
    send(UIEvent::Type::kDpiChanged);
}

void IUISystem::OnGotFocus(UISetupEvent &)
{
    focused_.store(true, std::memory_order_release);
    send(UIEvent::Type::kFocus);
}

void IUISystem::OnLostFocus(UISetupEvent &)
{
    focused_.store(false, std::memory_order_release);
    send(UIEvent::Type::kFocus);
}

} // namespace ui
} // namespace rex

bool bf::reborn::window_focused()
{
    const rex::ui::IUISystem *ui = g_ui.load(std::memory_order_acquire);
    return !ui || ui->IsHeadless() || ui->IsFocused();
}

namespace rex
{
namespace ui
{

// Reborn 0.4.8.7's compat/ui_compat.h: its window and drawer facade, on the one UI system. compat/ui_compat.cpp is
// left out of the build (compat_files.tsv).
namespace compat
{

void Attach(IUISystem &ui)
{
    g_ui.store(&ui, std::memory_order_release);
}

void Detach()
{
    // The window and the drawer stay until the process ends; Reborn's code asks for them no more after this.
}

Window *GetWindow()
{
    IUISystem *ui = g_ui.load(std::memory_order_acquire);
    return ui ? ui->window() : nullptr;
}

ImGuiDrawer *GetDrawer()
{
    IUISystem *ui = g_ui.load(std::memory_order_acquire);
    return ui ? ui->drawer() : nullptr;
}

IUISystem *GetUI()
{
    return g_ui.load(std::memory_order_acquire);
}

} // namespace compat

} // namespace ui

namespace hid
{

Result<void> IInputSystem::SetVibration(std::uint32_t user, const PadVibration &motors)
{
    system::IInputSystem *input = input_.load(std::memory_order_acquire);
    input::X_INPUT_VIBRATION sent{};
    sent.left_motor_speed = motors.left_motor;
    sent.right_motor_speed = motors.right_motor;
    if (!input || input->SetState(user, &sent) != X_ERROR_SUCCESS)
        return Unexpected{Error(ErrorCategory::kNotFound, "no pad is assigned to the user")};
    return {};
}

} // namespace hid

namespace kernel
{
namespace
{
std::atomic<TitleRuntime *> g_process_runtime{nullptr};
} // namespace

TitleRuntime *GetProcessRuntime()
{
    return g_process_runtime.load(std::memory_order_acquire);
}

void SetProcessRuntime(TitleRuntime *runtime)
{
    g_process_runtime.store(runtime, std::memory_order_release);
}

TitleRuntime::TitleRuntime(system::KernelState &kernel) : kernel_(kernel), achievements_(kernel.achievements())
{
}

ScopeGuard TitleRuntime::OnTitleAttached(std::function<void()> callback)
{
    std::unique_lock lock(mutex_);
    if (attached_)
    {
        lock.unlock();
        callback();
        return {};
    }
    const std::uint64_t id = next_id_++;
    waiting_.push_back({id, std::move(callback)});
    return ScopeGuard([this, id] {
        std::lock_guard taken(mutex_);
        std::erase_if(waiting_, [id](const Waiting &one) { return one.id == id; });
    });
}

void TitleRuntime::NoteAttached()
{
    std::vector<Waiting> calls;
    {
        std::lock_guard lock(mutex_);
        attached_ = true;
        calls.swap(waiting_);
    }
    for (Waiting &one : calls)
        one.callback();
}

} // namespace kernel

Result<void> Logger::AddCategories(std::span<const log::LogCategory *const> categories)
{
    static std::mutex mutex;
    static auto *levels = new std::map<std::string, std::string, std::less<>>; // kept to the end
    std::lock_guard lock(mutex);
    for (const log::LogCategory *category : categories)
    {
        const std::string name = std::string("log.categories.") + category->name;
        if (levels->contains(name))
            return MakeError("the log category '" + std::string(category->name) + "' was added already");
        std::string &level = (*levels)[name];
        cvar::FlagEntry entry;
        entry.name = name;
        entry.type = cvar::FlagType::String;
        entry.category = "Log";
        entry.setter = [&level, own = std::string(category->name)](std::string_view text) {
            bf::reborn::LogLevel now;
            if (text.empty())
                bf::reborn::clear_category_level(own);
            else if (bf::reborn::parse_log_level(text, now))
                bf::reborn::set_category_level(own, now);
            else
                return false;
            level = std::string(text);
            return true;
        };
        entry.getter = [&level] { return level; };
        if (!cvar::RegisterFlag(std::move(entry)))
            return MakeError("the setting " + name + " exists already");
    }
    return {};
}

Logger &GetLogger()
{
    static Logger logger;
    return logger;
}

} // namespace rex

#endif
