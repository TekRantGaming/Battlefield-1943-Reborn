// The host of Reborn's layer (task T-0166): bf::reborn::create_host and AppHost. docs/app.md has the order.
#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS // getenv
#endif

#include <bf/app/app_host.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <thread>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <bf/runtime/context.h>
#include <bf/runtime/dispatch.h>
#include <bf/runtime/hook.h>
#include <bf/runtime/log.h>
#include <rex/image_info.h>

#include "bind_net.h"
#include "bind_render.h"
#include "bind_render_store.h"
#include "bind_xam.h"
#include "bindings.h"
#include "give_back.h"
#include "object_router.h"
#include "platform/core/files/files.h"
#include "platform/core/memory/native/mapped_space.h"
#include "platform/core/sync/sync_entries.h"
#include "platform/core/thread_name.h"
#include "platform/net/sockets/sockets.h"

namespace bf::app
{

namespace start = bf::loader::start;
namespace files = bf::platform::files;
namespace sync = bf::platform::sync;
using bf::platform::memory::MappedGuestSpace;
using bf::runtime::LogLevel;

namespace
{

constexpr u32 kStatusSuccess = 0x00000000;
constexpr u32 kStatusUnsuccessful = 0xC0000001;
constexpr u32 kStatusInvalidParameter = 0xC000000D;
constexpr u32 kStatusNoSuchFile = 0xC000000F;
constexpr u32 kErrorMrMidNotFound = 317;

std::atomic<AppHost *> g_host{nullptr};

// The guest clock of the kernel state is also the time base that mftb reads, as in ReXGlue, where both are
// rex::chrono::Clock's guest clock.
std::atomic<bf::platform::time::NativeClock *> g_clock{nullptr};
std::unique_ptr<bf::platform::time::NativeClock> g_own_clock;
std::atomic<bool> g_image_there{false}; // the game's own memory may be read. It stays until the program ends

u64 time_base()
{
    bf::platform::time::NativeClock *clock = g_clock.load(std::memory_order_acquire);
    return clock ? clock->guest_tick_count() : 0;
}

std::string lower(std::string_view text)
{
    std::string out(text);
    for (char &c : out)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return out;
}

// The link of a guest path and the rest after its backslash: "game:\default.xex" gives "game:" and
// "default.xex".
bool split_link(std::string_view guest_path, std::string *link, std::string *rest)
{
    const std::size_t colon = guest_path.find(':');
    if (colon == std::string_view::npos)
        return false;
    *link = lower(guest_path.substr(0, colon + 1));
    std::string_view tail = guest_path.substr(colon + 1);
    while (!tail.empty() && (tail.front() == '\\' || tail.front() == '/'))
        tail.remove_prefix(1);
    *rest = std::string(tail);
    return true;
}

} // namespace

AppHost::AppHost() = default;

AppHost::~AppHost()
{
    if (g_clock.load() && kernel_)
    {
        bf::runtime::set_time_base_source(nullptr);
        g_clock.store(nullptr);
    }
    AppHost *self = this;
    g_host.compare_exchange_strong(self, nullptr);
    // The main thread's object belongs to the kernel state; its destructor ends the dispatch thread.
    if (main_)
        main_->release();
    main_ = nullptr;
    unbind_platform();
    router_.reset();
    kernel_.reset();
    table_.reset();
}

std::unique_ptr<AppHost> AppHost::create(std::string *error)
{
    std::unique_ptr<AppHost> host(new AppHost());
    host->space_ = MappedGuestSpace::create(error);
    if (!host->space_)
        return nullptr;
    AppHost *expected = nullptr;
    g_host.compare_exchange_strong(expected, host.get());
    return host;
}

AppHost *AppHost::current()
{
    return g_host.load(std::memory_order_acquire);
}

bf::platform::memory::GuestSpace &AppHost::guest_space()
{
    return *space_;
}

u8 *AppHost::virtual_base()
{
    return space_->virtual_base();
}

u8 *AppHost::physical_base()
{
    return space_->physical_base();
}

bf::platform::threads::Runtime &AppHost::objects()
{
    return *router_;
}

u32 AppHost::current_thread_id()
{
    // No guest memory is read: a crash report calls this.
    start::Thread *thread = start::Thread::current();
    return thread ? thread->thread_id() : 0;
}

std::vector<bf::reborn::GuestThreadInfo> AppHost::guest_threads()
{
    std::vector<bf::reborn::GuestThreadInfo> out;
    if (!kernel_)
        return out;
    for (start::Object *object : kernel_->all_objects())
    {
        if (object->kind() == start::Object::Kind::Thread)
        {
            start::Thread *thread = static_cast<start::Thread *>(object);
            if (thread->is_guest())
            {
                bf::reborn::GuestThreadInfo info;
                info.context = thread->context();
                info.id = thread->thread_id();
                info.handle = thread->handle();
                info.start_address = thread->params().start_address;
                info.start_context = thread->params().start_context;
                info.main = thread == main_;
                info.guest = true;
                info.name = thread->name();
                out.push_back(std::move(info));
            }
        }
        object->release();
    }
    return out;
}

void AppHost::set_event(u32 handle)
{
    // The events the game makes by handle are the sync group's.
    if (sync::is_our_handle(handle))
    {
        if (sync::Object *object = sync::dispatcher().lookup_handle(handle))
            if (object->kind == sync::Kind::kEvent)
                sync::dispatcher().event_set(object);
        return;
    }
    bf::runtime::log_message(LogLevel::warn, "host: set_event on {:08X}, which is no event of the sync group",
                             {handle});
}

u32 AppHost::dos_error(u32 status)
{
    // The answer of RtlNtStatusToDosError, whoever binds that import (docs/app.md). It reads only r3.
    static PPCFunc *const entry = bf::runtime::find_named_function("__imp__RtlNtStatusToDosError");
    if (!entry)
        return kErrorMrMidNotFound;
    PPCContext ctx{};
    ctx.r3.u64 = status;
    entry(ctx, space_->virtual_base());
    return ctx.r3.u32;
}

bool AppHost::mount_folder(const std::string &device, const std::filesystem::path &folder, bool writable)
{
    const std::string name = lower(device);
    for (const char *own : {kGamePartition, kUpdatePartition, kNullDeviceRoot})
        if (name == lower(own))
            return false;
    files::Mount mount;
    mount.mount_path = device;
    mount.host_root = folder;
    mount.read_only = !writable;
    files::file_system().add_mount(mount);
    return true;
}

bool AppHost::mount_memory(const std::string &device, const std::vector<MemoryFile> &files)
{
    return files.empty() ? files::file_system().remove_mount(device) : files::file_system().add_memory_device(device, files);
}

bool AppHost::link_device(const std::string &link, const std::string &device)
{
    const std::string name = lower(link);
    for (const char *own : {"game:", "d:", "update:"})
        if (name == own)
            return false;
    files::file_system().add_link(link, device);
    return true;
}

u32 AppHost::setup(const bf::reborn::StartConfig &config)
{
    if (set_up_)
        return kStatusUnsuccessful;
    if (!config.image)
    {
        bf::runtime::log_message(LogLevel::error, "host: setup without the image of the recompiled code", {});
        return kStatusInvalidParameter;
    }
    config_ = config;

    // SDK 0.12's line, word for word. Every address of a crash is read against this place, and it is another one when
    // something of the program already lies at 4 GB (a thread's stack, an overlay's DLL).
    char virtual_at[24], physical_at[24];
    std::snprintf(virtual_at, sizeof(virtual_at), "0x%016llX",
                  static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(space_->virtual_base())));
    std::snprintf(physical_at, sizeof(physical_at), "0x%016llX",
                  static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(space_->physical_base())));
    bf::runtime::log_message(LogLevel::info, "Guest memory mapped at virtual base {}, physical base {}",
                             {virtual_at, physical_at});

    // The guest clock first: the kernel state starts its KeTimeStampBundle timer on it, when game_clock_thread asks for one.
    // BF_DEV_CLOCK_AHEAD=<ms>, for a test: the game finds a clock that has run for so long. 4294807296 goes round after 160 s, and
    // 2147323648 gets the sign bit then.
    const char *ahead = std::getenv("BF_DEV_CLOCK_AHEAD");
    g_own_clock = std::make_unique<bf::platform::time::NativeClock>(ahead ? std::strtoull(ahead, nullptr, 10) : 0);
    if (ahead)
        bf::runtime::log_message(LogLevel::info, "The game's clock is {} ms ahead (BF_DEV_CLOCK_AHEAD)", {ahead});
    start::KernelOptions options;
    options.clock = g_own_clock.get();
    options.command_line_extra = config.command_line;
    options.timestamp_timer = game_clock_thread();
    kernel_ = std::make_unique<start::KernelState>(*space_, options);
    g_clock.store(g_own_clock.get(), std::memory_order_release);
    bf::runtime::set_time_base_source(time_base);

    // Memory::InitializeFunctionTable, before the load.
    const rex::PPCImageInfo &image = *config.image;
    if (!start::reserve_function_table(*space_, image.code_base, image.code_size, image.image_base,
                                       image.image_size))
    {
        bf::runtime::log_message(LogLevel::error, "host: the function table's pages could not be reserved", {});
        return kStatusUnsuccessful;
    }
    table_ = std::make_unique<bf::runtime::FunctionTable>(
        space_->virtual_base(),
        bf::runtime::CodeLayout{image.code_base, image.code_size, image.image_base, image.image_size});
    table_->install(image.func_mappings);

    router_ = std::make_unique<ObjectRouter>(*kernel_);

    // Runtime::SetupVfs. ReXGlue's allow_game_relative_writes is off by default and this layer has no such
    // setting, so the game folder is read only. cache: is not mounted, as in ReXGlue. The null device of the raw
    // partitions (\Device\Harddisk0 with \Partition0, \Cache0 and \Cache1) comes after the partitions, as in
    // ReXGlue: the files group resolves devices in the order they were added. Like ReXGlue, none of it is set up
    // without a game folder.
    if (!config.game_root.empty())
    {
        std::error_code error;
        const std::filesystem::path root = std::filesystem::absolute(config.game_root, error);
        if (error || !std::filesystem::exists(root, error))
        {
            bf::runtime::log_message(LogLevel::error, "host: game_data_root does not exist: {}",
                                     {config.game_root.string().c_str()});
            return kStatusUnsuccessful;
        }
        std::filesystem::path update;
        if (!config.update_root.empty())
            update = std::filesystem::absolute(config.update_root, error);
        files::file_system().mount_reborn(root, true, update);
        files::file_system().add_reborn_null_device();
    }
    bind_platform(*this);
    set_up_ = true;
    return kStatusSuccess;
}

std::filesystem::path AppHost::host_path(std::string_view guest_path) const
{
    std::string link, rest;
    if (!split_link(guest_path, &link, &rest))
        return {};
    std::filesystem::path root;
    if (link == "game:" || link == "d:")
        root = config_.game_root;
    else if (link == "update:")
        root = config_.update_root;
    if (root.empty())
        return {};
    for (char &c : rest)
        if (c == '\\')
            c = '/';
    return root / rest;
}

std::string AppHost::device_path(std::string_view guest_path)
{
    std::string link, rest;
    if (!split_link(guest_path, &link, &rest))
        return std::string(guest_path);
    std::string device = link == "update:" ? kUpdatePartition : kGamePartition;
    return device + "\\" + rest;
}

AppHost::Image AppHost::read_image(const std::filesystem::path &file) const
{
    Image out;
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (file.empty() || !in)
        return out;
    out.found = true;
    std::vector<u8> bytes(static_cast<std::size_t>(std::max<std::streamoff>(in.tellg(), 0)));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
        out.error = "the file cannot be read to its end";
    else if (!bf::loader::read_module(*space_, bytes.data(), bytes.size(), {}, &out.module, &out.error) && out.error.empty())
        out.error = "unknown";
    return out;
}

// To read, to decrypt, to unpack and to check it takes 0.2 s of one processor, and setup waits nearly as long for Windows
// to tell the pads.
void AppHost::image_to_come(const std::filesystem::path &file)
{
    if (loaded_ || image_.valid())
        return;
    image_path_ = file;
    image_ = std::async(std::launch::async, [this, file] {
        bf::name_this_thread("BF Image");
        return read_image(file);
    });
}

u32 AppHost::load_image(std::string_view guest_path)
{
    if (!set_up_ || loaded_)
        return kStatusUnsuccessful;
    const std::filesystem::path path = host_path(guest_path);
    std::error_code ignored;
    Image image = image_.valid() ? image_.get() : Image();
    if (!image.found || !std::filesystem::equivalent(path, image_path_, ignored))
        image = read_image(path);
    if (!image.found)
    {
        bf::runtime::log_message(LogLevel::error, "host: no file for {}", {std::string(guest_path).c_str()});
        return kStatusNoSuchFile;
    }

    // UserModule::LoadFromFile: the module object and its handle first, then the image with its loader data entry.
    start::Module *module = kernel_->create_user_module(device_path(guest_path));
    bf::loader::LoadOptions options;
    options.module_handle = module->handle();
    loaded_ = std::make_unique<bf::loader::LoadedModule>();
    std::string error = image.error;
    if (!error.empty() ||
        !bf::loader::load_module(*space_, std::move(image.module), kernel_.get(), options, loaded_.get(), &error))
    {
        bf::runtime::log_message(LogLevel::error, "host: the load of {} failed: {}",
                                 {std::string(guest_path).c_str(), error.c_str()});
        loaded_.reset();
        return kStatusUnsuccessful;
    }
    if (!kernel_->set_executable_module(module, *loaded_, &error))
    {
        bf::runtime::log_message(LogLevel::error, "host: the executable module could not be set: {}", {error.c_str()});
        return kStatusUnsuccessful;
    }
    bind_loaded(*this);
    g_image_there.store(true, std::memory_order_release);
    return kStatusSuccess;
}

u32 AppHost::title_id()
{
    return loaded_ && loaded_->header.has_execution_info ? loaded_->header.execution.title_id : 0;
}

bf::reborn::TitleData AppHost::title_data()
{
    // KernelState::module_xdbf: the resource named by the title id in eight upper case hex digits.
    bf::reborn::TitleData out;
    if (!loaded_)
        return out;
    char name[16];
    std::snprintf(name, sizeof(name), "%08X", title_id());
    for (const bf::loader::XexResource &resource : loaded_->header.resources)
    {
        if (resource.name == name)
        {
            out.data = space_->translate_virtual(resource.address);
            out.size = resource.size;
            break;
        }
    }
    return out;
}

bool AppHost::prepare_main_thread(bf::reborn::GuestThreadInfo *info)
{
    if (!loaded_ || main_)
        return false;
    main_ = kernel_->prepare_module_launch();
    if (!main_)
        return false;
    if (info)
    {
        info->context = main_->context();
        info->id = main_->thread_id();
        info->handle = main_->handle();
        info->start_address = main_->params().start_address;
        info->start_context = main_->params().start_context;
        info->main = true;
        info->guest = true;
        info->name = main_->name();
    }
    return true;
}

void AppHost::resume_main_thread()
{
    if (main_)
        main_->resume(nullptr);
}

void AppHost::wait_main_thread()
{
    if (main_)
        main_->wait();
}

void AppHost::terminate_title()
{
    // The app's own end: Reborn's main ends the process right after its OnShutdown, with its exit code. The kernel
    // state cannot stop the game's threads yet (docs/loader-start.md, "What is left"), so they go on until then.
    if (start::Thread::current())
        end_title(rex::kernel::TitleExitReason::kNormalExit);
}

void AppHost::broadcast_notice(u32 id, u32 data)
{
    broadcast_xam_notice(id, data);
}

void AppHost::end_title(rex::kernel::TitleExitReason reason)
{
    if (!config_.title_ended)
    {
        std::fflush(nullptr);
        std::_Exit(reason == rex::kernel::TitleExitReason::kNormalExit ? 0 : 1);
    }
    bf::runtime::write_log(LogLevel::info, "host: the game ended itself (reason {})", static_cast<int>(reason));
    config_.title_ended(reason);
    for (;;)
        std::this_thread::sleep_for(std::chrono::hours(1));
}

std::unique_ptr<bf::reborn::OverlayRenderer> AppHost::create_overlay(rex::ui::Window &window,
                                                                     rex::system::IGraphicsSystem *graphics)
{
    // Reborn's side of the renderer makes it (port/app/reborn_side/render_reborn.cpp). Null: nothing drawn.
    const auto make = render::reborn_render().create_overlay;
    return make ? make(window, graphics) : nullptr;
}

bool check_named_imports(std::vector<std::string> *missing)
{
    bool ok = true;
    for (const char *const *name = reborn_imports(); *name; ++name)
    {
        if (!bf::runtime::find_named_function(*name))
        {
            ok = false;
            if (missing)
                missing->push_back(*name);
        }
    }
    return ok;
}

} // namespace bf::app

bool level_loads_at(std::uint8_t *base); // port/reborn/src/resource_release.cpp

namespace bf::reborn
{

void before_graphics(const std::filesystem::path &cache_root, const std::filesystem::path &player_root)
{
    bf::app::render::reborn_render().pictures.start(cache_root, player_root);
    bf::app::render::own_driver_store(cache_root);
}

void after_graphics()
{
    using Pictures = bf::app::render::FirstPictures;
    const Pictures &pictures = bf::app::render::reborn_render().pictures;
    pictures.end(Pictures::kPages);
    pictures.end(Pictures::kGame);
    bf::app::render::end_of_program();
}

void leave([[maybe_unused]] int code)
{
#if defined(_WIN32)
    if (bf::app::render::card_stands())
        TerminateProcess(GetCurrentProcess(), static_cast<UINT>(code));
#endif
}

bool level_loads()
{
    // Before that, as while the player still installs the game, there is no memory at its addresses.
    if (!bf::app::g_image_there.load(std::memory_order_acquire))
        return false;
    bf::app::AppHost *const host = bf::app::AppHost::current();
    return host && ::level_loads_at(host->virtual_base());
}

void after_level_change()
{
    bf::app::give_back_after_level();
}

std::unique_ptr<Host> create_host()
{
    // At the start, every import Reborn's code finds by name must have an answer, or the program stops with
    // the names (docs/reborn-on-runtime.md, "What the loader has to do", point 3).
    std::vector<std::string> missing;
    if (!bf::app::check_named_imports(&missing))
    {
        std::fprintf(stderr, "These imports have no answer of the platform layer:");
        for (const std::string &name : missing)
            std::fprintf(stderr, " %s", name.c_str());
        std::fprintf(stderr, "\n");
        std::fflush(stderr);
        std::abort();
    }
    std::string error;
    std::unique_ptr<bf::app::AppHost> host = bf::app::AppHost::create(&error);
    if (!host)
    {
        std::fprintf(stderr, "The guest space could not be made: %s\n", error.c_str());
        return nullptr;
    }
    return host;
}

} // namespace bf::reborn
