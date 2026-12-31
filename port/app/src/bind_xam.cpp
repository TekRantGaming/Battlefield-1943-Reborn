// The XAM users group's 17 imports (task T-0051) and the XAM system group's 37 (task T-0052) on the host (task
// T-0166). One file, since the two share the notifications, the overlapped completions and the enumerators.
//
// The answers are the groups' (xam_user_core.cpp, xam_system_core.cpp). What they need from a runtime is given here by the
// host:
// - Notification listeners: events of the sync group (notify_sync.h, T-0102). The hub has the listeners, gives the
//   startup notices itself, and the XAM system group's broadcasts go to it.
// - Overlapped completions: overlapped_core.h, at once on the calling thread, or later on the kernel state's
//   dispatch thread after 100 ms as ReXGlue's CompleteOverlappedDeferredEx. No APC runs: the kernel state has
//   none yet (docs/loader-start.md), so a completion routine is logged and not called.
// - The achievement enumerator: an enumerator of the XAM system group's kind in a second table of its own. Its
//   handles are that table's moved 0x00800000 lower, 0xF2800000 to 0xF2FFFFFC, below every block of
//   port/platform/core/README.md and far below ReXGlue's and the kernel state's (0xF8000004 up). They
//   must lie outside the group's block: XamEnumerate looks only in the group's own table for a handle of it.
// - Threads of XamTaskSchedule: guest threads of the kernel state of T-0165.
// - Content packages: devices of the files group (T-0107).
// - Reborn's settings, its player, its achievements and the video mode: reborn_net.h. live_layers.cpp is
//   left out (port/reborn/src/compat_files.tsv); reborn_side/net_reborn.cpp defines what it gave the rest of Reborn.
#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS // getenv and fopen
#endif

#include <bf/app/app_host.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <bf/runtime/log.h>

#include "bind_common.h"
#include "bind_net.h"
#include "bind_xam.h"
#include "platform/core/files/files.h"
#include "platform/core/memory/guest_space.h"
#include "platform/core/sync/sync_entries.h"
#include "platform/net/common/guest.h"
#include "platform/net/common/layout.h"
#include "platform/net/xam_system/enumerators.h"
#include "platform/net/xam_system/xam_system_core.h"
#include "platform/net/xam_user/notify_core.h"
#include "platform/net/xam_user/notify_sync.h"
#include "platform/net/xam_user/overlapped_core.h"
#include "platform/net/xam_user/xam_user_core.h"
#include "reborn_net.h"

namespace
{

namespace xu = bf::net::xam_user;
namespace xs = bf::net::xam_system;
namespace psync = bf::platform::sync;
namespace start = bf::loader::start;
using bf::app::AppHost;
using bf::runtime::LogLevel;
using std::uint32_t;
using std::uint64_t;
using std::uint8_t;

constexpr uint32_t kAchievementShift = 0x00800000; // the achievement handles lie this much below the table's
constexpr uint32_t kAchievementFirst = 0xF2800000;
constexpr uint32_t kAchievementLast = 0xF2FFFFFC;

constexpr bool is_achievement_handle(uint32_t handle)
{
    return handle >= kAchievementFirst && handle <= kAchievementLast && (handle & 3) == 0;
}
constexpr uint32_t kIoPending = 0x3E5;              // X_ERROR_IO_PENDING

AppHost &host()
{
    return *AppHost::current();
}

uint8_t *guest_base()
{
    return host().virtual_base();
}

xs::Guest xs_guest(uint8_t *base)
{
    return xs::Guest{base};
}

xu::CompletionMemory completion_memory()
{
    return {guest_base()};
}

uint32_t current_thread_handle()
{
    start::Thread *thread = start::Thread::current();
    return thread ? thread->handle() : 0;
}

// The completion's runtime. `thread` is the handle written into the context word: the calling thread's at once,
// the requesting thread's (kept when queued) on the dispatch thread.
struct HostCompletion final : xu::CompletionRuntime
{
    uint32_t thread = 0;
    explicit HostCompletion(uint32_t t) : thread(t) {}
    uint32_t current_thread_handle() override { return thread; }
    void set_event(uint32_t handle) override
    {
        if (psync::is_our_handle(handle))
            if (psync::Object *o = psync::dispatcher().lookup_handle(handle); o && o->kind == psync::Kind::kEvent)
                psync::dispatcher().event_set(o);
    }
    void queue_apc(uint32_t, uint32_t routine, uint32_t, uint32_t, uint32_t) override
    {
        PPCContext ctx{};
        bf::app::not_answered("an XAM overlapped completion routine (no APCs)", ctx, 0, routine);
    }
};

// CompleteOverlappedImmediateEx.
void complete_now(const xu::Completion &c)
{
    if (!c.overlapped)
        return;
    HostCompletion rt(current_thread_handle());
    xu::complete_overlapped_now(completion_memory(), rt, c);
}

// ---- XAM users: the player, the profile, the notifications ----

std::mutex g_mutex; // the player, the profile and Reborn's listener record

// The player. A change (set_xam_player) makes a new record and the old ones stay: other threads hold references to the
// name, and the login's answer may name the player anew while the game runs (reborn_side/net_reborn.cpp).
std::atomic<xu::Identity *> &player()
{
    static std::atomic<xu::Identity *> now{[] {
        auto *i = new xu::Identity;
        i->loopback = xu::parse_loopback(std::getenv("BF_LOOPBACK_ADDR"));
        return i;
    }()};
    return now;
}

xu::Identity &who()
{
    return *player().load();
}

// ReXGlue's ContentManager root: the user data folder, made absolute.
std::filesystem::path content_root()
{
    const std::filesystem::path &root = host().config().user_root;
    return root.empty() ? root : std::filesystem::absolute(root);
}

std::string title_hex()
{
    char text[12];
    std::snprintf(text, sizeof(text), "%08X", host().title_id());
    return text;
}

// UserProfile::LoadSetting: the file named by the setting id in <root>/<title>/profile/<name>.
bool load_title_setting(uint32_t setting_id, std::vector<uint8_t> &bytes)
{
    char name[12];
    std::snprintf(name, sizeof(name), "%08X", setting_id);
    const std::filesystem::path path = content_root() / title_hex() / "profile" / "User" / name;
    FILE *file = std::fopen(path.string().c_str(), "rb");
    if (!file)
        return false;
    std::fseek(file, 0, SEEK_END);
    const long size = std::ftell(file);
    std::fseek(file, 0, SEEK_SET);
    bytes.assign(size > 0 ? size_t(size) : 0, 0);
    if (!bytes.empty() && std::fread(bytes.data(), 1, bytes.size(), file) != bytes.size())
        bf::runtime::write_log(LogLevel::warn, "host xam_user: short read of profile setting {:08X}", setting_id);
    std::fclose(file);
    return true;
}

xu::Profile &profile()
{
    static xu::Profile p = [] {
        xu::Profile q;
        q.title_id = [] { return host().title_id(); };
        q.load_title_setting = load_title_setting;
        return q;
    }();
    return p;
}

xu::LiveNotice g_notice;

struct Notifications
{
    xu::NotifyHub hub;
    xu::SyncListeners listeners{hub, psync::dispatcher()};
};

Notifications &notifications()
{
    static Notifications *n = new Notifications();
    return *n;
}

// ---- The achievement enumerator ----

class AchievementEnumerator final : public xs::Enumerator
{
public:
    AchievementEnumerator(std::vector<xu::Achievement> items, uint32_t count, uint32_t flags)
    {
        list_.items = std::move(items);
        list_.flags = flags;
        list_.items_per_enumerate = count;
    }
    uint32_t write_items(uint32_t buffer_address, uint8_t *buffer, uint32_t *written) override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return list_.write_items(buffer_address, buffer, written);
    }

private:
    std::mutex mutex_;
    xu::AchievementList list_;
};

// ---- XAM system: its runtime on the host ----

class HostXamRuntime final : public xs::Runtime
{
public:
    uint32_t alloc(uint32_t size) override { return host().guest_space().system_heap_alloc(size, 0x20); }
    void free(uint32_t address) override { host().guest_space().system_heap_free(address); }
    uint64_t xuid() override { return profile().xuid; }
    uint32_t title_id() override { return host().title_id(); }
    std::filesystem::path content_root() override { return ::content_root(); }
    uint32_t license_mask() override
    {
        auto *fn = bf::app::reborn_net().license_mask;
        return fn ? fn() : 0;
    }
    xs::VideoMode video_mode() override
    {
        xs::VideoMode mode{1280, 720, 60.0f};
        if (auto *fn = bf::app::reborn_net().video_mode)
            fn(mode.width, mode.height, mode.refresh_rate);
        return mode;
    }
    uint32_t language() override { return host().config().language; }
    uint32_t execution_info(uint32_t *guest_address) override
    {
        // UserModule::GetOptHeader(XEX_HEADER_EXECUTION_INFO) on the guest copy of the header.
        *guest_address = 0;
        const bf::loader::LoadedModule *loaded = host().loaded();
        if (!loaded || !loaded->guest_header)
            return 0xC0000001; // X_STATUS_UNSUCCESSFUL
        bf::platform::memory::GuestSpace &space = host().guest_space();
        const uint32_t header = loaded->guest_header;
        const uint32_t count = space.read_u32(header + 0x14);
        for (uint32_t i = 0; i < count; ++i)
        {
            const uint32_t entry = header + 0x18 + i * 8;
            const uint32_t key = space.read_u32(entry);
            if (key != kXexExecutionInfo)
                continue;
            const uint32_t value = space.read_u32(entry + 4);
            *guest_address = (key & 0xFF) == 0 ? value : (key & 0xFF) == 1 ? entry + 4 : header + value;
            return 0;
        }
        return 0xC0000225; // X_STATUS_NOT_FOUND
    }
    std::string module_path() override
    {
        start::Module *module = host().kernel()->executable_module();
        return module ? module->path() : std::string();
    }
    void mount(const std::string &root, const std::string &device, const std::filesystem::path &folder) override
    {
        bf::platform::files::file_system().mount_package(root, device, folder);
    }
    void unmount(const std::string &root, const std::string &device) override
    {
        bf::platform::files::file_system().unmount_package(root, device);
    }
    void close_files(const std::string &root) override
    {
        bf::platform::files::file_system().close_below(root + ":");
    }
    void complete_now(uint32_t overlapped, uint32_t result, uint32_t extended_error, uint32_t length) override
    {
        ::complete_now({overlapped, result, extended_error, length});
    }
    void complete_later(uint32_t overlapped, xs::Work work, std::function<void()> pre,
                        std::function<void()> post) override
    {
        // ReXGlue's CompleteOverlappedDeferredEx: pending now with the caller's thread in the context word, then on
        // the dispatch thread: pre, 100 ms, the work, CompleteOverlappedEx, post.
        const xu::CompletionMemory m = completion_memory();
        const uint32_t thread = current_thread_handle();
        bf::net::store_be32(m.at(overlapped), 0, kIoPending);
        bf::net::store_be32(m.at(overlapped + 8), 0, thread);
        host().kernel()->dispatch([overlapped, work, pre, post, thread] {
            if (pre)
                pre();
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            uint32_t extended_error = 0, length = 0;
            const uint32_t result = work(extended_error, length);
            HostCompletion rt(thread);
            xu::complete_overlapped_now(completion_memory(), rt, {overlapped, result, extended_error, length});
            if (post)
                post();
        });
    }
    void broadcast(uint32_t id, uint32_t data) override { notifications().hub.broadcast(id, data); }
    void sleep_ms(uint32_t ms) override { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
    std::shared_ptr<xs::Enumerator> other_enumerator(uint32_t handle) override
    {
        if (!is_achievement_handle(handle))
            return nullptr;
        return achievements().find(handle + kAchievementShift);
    }
    bool other_private_enumerator(uint32_t handle, uint32_t *guest_object) override
    {
        if (!is_achievement_handle(handle))
            return false;
        return achievements().retain(handle + kAchievementShift, guest_object);
    }
    // ReXGlue's setting `headless` has no setting of Reborn's layer: off, its default.
    bool headless() override { return false; }
    // No dialog is drawn: the keyboard's answer is its default text (Reborn's pages never come to that call), and after a
    // disc error the program ends with Reborn's own page (exit_process below, port/reborn/patches/0020).
    bool has_dialogs() override { return false; }
    uint32_t module_stack_size() override
    {
        const bf::loader::LoadedModule *loaded = host().loaded();
        return loaded ? loaded->stack_size : 0;
    }
    uint32_t start_task_thread(uint32_t stack_size, uint32_t callback, uint32_t message) override
    {
        // new XThread(kernel, stack_size, 0, callback, message, 0, true) and Create.
        start::Thread::Params params;
        params.stack_size = stack_size;
        params.start_address = callback;
        params.start_context = message;
        params.guest = true;
        auto *thread = new start::Thread(host().kernel(), std::move(params));
        const uint32_t status = thread->create();
        thread->release();
        return status;
    }
    void terminate_title() override { host().terminate_title(); }
    // Only the disc error asks for it. An open that failed has its own line in the log already.
    void exit_process(int) override
    {
        const auto last = bf::platform::files::file_system().last_failed_read();
        if (!last.path.empty())
            bf::runtime::write_log(LogLevel::error, "the last read that failed: {} bytes at {} of '{}' -> {:#x}",
                                   last.length, last.offset, last.path, last.status);
        host().end_title(rex::kernel::TitleExitReason::kTitleDataError);
    }
    void warn(const char *text) override { bf::runtime::write_log(LogLevel::warn, "{}", text); }
    void error(const char *text) override { bf::runtime::write_log(LogLevel::error, "{}", text); }

    xs::EnumeratorTable &achievements() { return achievements_; }

private:
    static constexpr uint32_t kXexExecutionInfo = 0x00040006;
    xs::EnumeratorTable achievements_{*this};
};

HostXamRuntime &xam_runtime()
{
    static HostXamRuntime *rt = new HostXamRuntime();
    return *rt;
}

// Never destroyed: the dispatch thread may run a completion of the group until the process ends.
xs::System &xam_system()
{
    static xs::System *instance = new xs::System(xam_runtime());
    return *instance;
}

std::vector<xu::Achievement> title_achievements()
{
    std::vector<xu::Achievement> out;
    if (auto *fn = bf::app::reborn_net().achievements)
        fn(out);
    return out;
}

} // namespace

namespace bf::app
{

xu::Identity &xam_identity()
{
    return who();
}

void set_xam_player(const std::string &name, uint32_t id)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    auto *next = new xu::Identity(who());
    next->name = name;
    next->id = id;
    player() = next;
}

bool close_xam_handle(uint32_t handle, uint32_t *status)
{
    if (is_achievement_handle(handle))
    {
        *status = xam_runtime().achievements().close(handle + kAchievementShift);
        return true;
    }
    return xs::is_our_handle(handle) && xam_system().close_handle(handle, status);
}

void broadcast_xam_notice(uint32_t id, uint32_t data)
{
    notifications().hub.broadcast(id, data);
}

} // namespace bf::app

// ---- XAM users ----

namespace
{
// Reborn's own line of the log for each answer it gives as signed in to Xbox LIVE, at the first one.
void log_live_answer(std::once_flag &logged, const char *what)
{
    std::call_once(logged, [what] {
        bf::runtime::write_log(LogLevel::info, "BF LIVE: answering {} as signed in to Xbox LIVE", what);
    });
}
} // namespace

BF_APP_IMPORT(XamUserGetSigninState)
{
    ctx.r3.u64 = xu::signin_state(profile(), ctx.r3.u32).r3;
    static std::once_flag logged;
    if (ctx.r3.u32 != 0)
        log_live_answer(logged, "sign in state");
}

BF_APP_IMPORT(XamUserGetSigninInfo)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    ctx.r3.u64 = xu::signin_info(base, who(), profile(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32).r3;
    static std::once_flag logged;
    if (ctx.r3.u32 == 0)
        log_live_answer(logged, "sign in info");
}

BF_APP_IMPORT(XamUserGetName)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    ctx.r3.u64 = xu::get_name(base, who(), profile(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32).r3;
}

BF_APP_IMPORT(XamUserGetXUID)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    ctx.r3.u64 = xu::get_xuid(base, who(), profile(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32).r3;
    static std::once_flag logged;
    if (ctx.r3.u32 == 0)
        log_live_answer(logged, "XUID");
}

BF_APP_IMPORT(XamUserCheckPrivilege)
{
    const uint32_t privilege = ctx.r4.u32;
    ctx.r3.u64 = xu::check_privilege(base, ctx.r3.u32, privilege, ctx.r5.u32).r3;
    static std::once_flag logged;
    std::call_once(logged, [&] {
        bf::runtime::write_log(LogLevel::info, "BF LIVE: granting privileges (first asked: {})", privilege);
    });
}

BF_APP_IMPORT(XamUserAreUsersFriends)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    const xu::Answer a =
        xu::are_users_friends(base, profile(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32);
    complete_now(a.completion);
    ctx.r3.u64 = a.r3;
}

BF_APP_IMPORT(XamUserReadProfileSettings)
{
    const uint32_t overlapped = bf::net::load_be32(base, ctx.r1.u32 + bf::net::layout::stack_args::ninth);
    std::lock_guard<std::mutex> lock(g_mutex);
    const xu::Answer a = xu::read_profile_settings(base, profile(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                                   ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32, overlapped);
    complete_now(a.completion);
    ctx.r3.u64 = a.r3;
}

BF_APP_IMPORT(XamUserCreateAchievementEnumerator)
{
    // title r3, xuid r5 and offset r7 are not read, as in ReXGlue.
    const uint32_t user = ctx.r4.u32, flags = ctx.r6.u32, count = ctx.r8.u32, size_ptr = ctx.r9.u32,
                   handle_ptr = ctx.r10.u32;
    if (const auto error = xu::achievement_enumerator_check(base, user, flags, count, size_ptr, handle_ptr))
    {
        ctx.r3.u64 = xu::r3_u32(*error);
        return;
    }
    // XEnumerator::Initialize(user, 0xFB, 0xB000A, 0xB000B, 0) with `count` items each time.
    xs::EnumeratorInfo info{user, 0xFB, 0xB000A, 0xB000B, 0, count};
    auto list = std::make_shared<AchievementEnumerator>(title_achievements(), count, flags);
    uint32_t handle = 0;
    const uint32_t result = xam_runtime().achievements().create(xs_guest(base), info, list, &handle);
    if (int32_t(result) < 0)
    {
        ctx.r3.u64 = xu::r3_u32(result);
        return;
    }
    bf::net::store_be32(base, handle_ptr, handle - kAchievementShift);
    ctx.r3.u64 = xu::r3_u32(0);
}

BF_APP_IMPORT(NetDll_XNetGetEthernetLinkStatus)
{
    ctx.r3.u64 = xu::ethernet_link_status().r3;
    static std::once_flag logged;
    log_live_answer(logged, "network link");
}

BF_APP_IMPORT(NetDll_XNetGetTitleXnAddr)
{
    ctx.r3.u64 = xu::title_xnaddr(base, who(), ctx.r4.u32).r3;
    static std::once_flag logged;
    log_live_answer(logged, "title address");
}

BF_APP_IMPORT(XamNotifyCreateListener)
{
    // ReXGlue's hook passes the low word of r3 as the 64 bit mask; Reborn reads all 64 bits for the LIVE area.
    const uint64_t areas = ctx.r3.u64;
    const uint64_t mask = ctx.r3.u32;
    uint32_t max_version = ctx.r4.u32;
    if (max_version > 10)
        max_version = 10;
    const uint32_t handle = notifications().listeners.create(mask, max_version);
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_notice.created(handle, areas);
    }
    ctx.r3.u64 = handle;
}

BF_APP_IMPORT(XNotifyGetNext)
{
    bf::app::end_backend_connections(ctx, base); // a call the game makes all the time, on its own thread
    const uint32_t handle = ctx.r3.u32;
    Notifications &n = notifications();
    n.listeners.open(handle); // forgets the listener when the game closed its handle
    bool sent = false;
    xu::Answer a;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        a = xu::notify_get_next(base, n.hub, g_notice, handle, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, &sent);
    }
    ctx.r3.u64 = a.r3;
    if (sent)
        bf::runtime::write_log(LogLevel::info, "BF LIVE: sent listener {:08X} the Xbox LIVE connection as established",
                               handle);
}

BF_APP_IMPORT(XNotifyPositionUI) {} // ignored, as in ReXGlue; r3 stays

BF_APP_IMPORT(XamVoiceCreate)
{
    ctx.r3.u64 = xu::voice_create(base, ctx.r5.u32).r3;
}

BF_APP_IMPORT(XamVoiceClose)
{
    ctx.r3.u64 = xu::voice_zero().r3;
}

BF_APP_IMPORT(XamVoiceHeadsetPresent)
{
    ctx.r3.u64 = xu::voice_zero().r3;
}

BF_APP_IMPORT(XamVoiceSubmitPacket)
{
    // As ReXGlue's stub: a warning, r3 left as it was. Here the warning comes once.
    static std::once_flag logged;
    std::call_once(logged, [] {
        bf::runtime::write_log(LogLevel::warn, "host xam_user: XamVoiceSubmitPacket does nothing");
    });
}

// ---- XAM system ----

namespace
{

// The registers, and the ninth argument from the caller's stack.
struct Args
{
    uint32_t a[9];
    xs::Guest g;
    Args(PPCContext &ctx, uint8_t *base, bool ninth) : a{}, g(xs_guest(base))
    {
        const uint32_t r[8] = {ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                               ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32};
        for (int i = 0; i < 8; ++i)
            a[i] = r[i];
        if (ninth)
            a[8] = g.load32(ctx.r1.u32 + bf::net::layout::stack_args::ninth);
    }
    uint32_t operator[](int i) const { return a[i]; }
};

// The keyboard and the dirty disc dialogs are drawn by the host when it can (has_dialogs). It cannot yet.
void dialog_not_drawn(const char *import, PPCContext &ctx)
{
    bf::app::not_answered(import, ctx, static_cast<uint32_t>(ctx.r3.u64), 0);
}

} // namespace

#define BF_APP_XAM(Name, Ninth, Answer)                                                                           \
    BF_APP_IMPORT(Name)                                                                                           \
    {                                                                                                             \
        [[maybe_unused]] const Args call(ctx, base, Ninth);                                                       \
        Answer;                                                                                                   \
    }
// A value is zero extended in r3. A void entry and a stub leave r3.
#define BF_RETURN(...) ctx.r3.u64 = uint64_t(__VA_ARGS__)

BF_APP_XAM(XGetAVPack, false, BF_RETURN(xs::System::get_av_pack()))
BF_APP_XAM(XGetGameRegion, false, BF_RETURN(xs::System::get_game_region()))
BF_APP_XAM(XGetLanguage, false, BF_RETURN(xam_system().get_language()))
BF_APP_XAM(XGetVideoMode, false, xam_system().get_video_mode(call.g, call[0]))
BF_APP_XAM(XamGetSystemVersion, false, BF_RETURN(xs::System::get_system_version()))
BF_APP_XAM(XamGetExecutionId, false, BF_RETURN(xam_system().get_execution_id(call.g, call[0])))
BF_APP_XAM(XamAlloc, false, BF_RETURN(xam_system().alloc(call.g, call[0], call[1], call[2])))
BF_APP_XAM(XamFree, false, BF_RETURN(xam_system().free(call[0])))
BF_APP_XAM(XamLoaderGetLaunchData, false, BF_RETURN(xam_system().loader_get_launch_data(call.g, call[0], call[1])))
BF_APP_XAM(XamLoaderSetLaunchData, false, BF_RETURN(xam_system().loader_set_launch_data(call.g, call[0], call[1])))
BF_APP_XAM(XamLoaderLaunchTitle, false, xam_system().loader_launch_title(call.g, call[0], call[1]))
BF_APP_XAM(XamLoaderTerminateTitle, false, xam_system().loader_terminate_title())
BF_APP_XAM(XamContentClose, false, BF_RETURN(xam_system().content_close(call.g, call[0], call[1])))
BF_APP_XAM(XamContentCreateEnumerator, false,
           BF_RETURN(xam_system().content_create_enumerator(call.g, call[0], call[1], call[2], call[3], call[4],
                                                            call[5], call[6])))
BF_APP_XAM(XamContentCreateEx, true,
           BF_RETURN(xam_system().content_create_ex(call.g, call[0], call[1], call[2], call[3], call[4], call[5],
                                                    call[8])))
BF_APP_XAM(XamContentDelete, false, BF_RETURN(xam_system().content_delete(call.g, call[0], call[1], call[2])))
BF_APP_XAM(XamContentGetCreator, false,
           BF_RETURN(xam_system().content_get_creator(call.g, call[0], call[1], call[2], call[3], call[4])))
BF_APP_XAM(XamContentGetDeviceData, false, BF_RETURN(xam_system().content_get_device_data(call.g, call[0], call[1])))
BF_APP_XAM(XamContentGetDeviceState, false, BF_RETURN(xam_system().content_get_device_state(call[0], call[1])))
BF_APP_XAM(XamContentGetLicenseMask, false,
           BF_RETURN(xam_system().content_get_license_mask(call.g, call[0], call[1])))
BF_APP_XAM(XamContentSetThumbnail, false,
           BF_RETURN(xam_system().content_set_thumbnail(call.g, call[0], call[1], call[2], call[3], call[4])))
BF_APP_XAM(XamCreateEnumeratorHandle, false, BF_RETURN(xs::System::create_enumerator_handle()))
BF_APP_XAM(XamEnumerate, false,
           BF_RETURN(xam_system().enumerate(call.g, call[0], call[1], call[2], call[4], call[5])))
BF_APP_XAM(XamGetPrivateEnumStructureFromHandle, false,
           BF_RETURN(xam_system().get_private_enum_structure(call.g, call[0], call[1])))
BF_APP_XAM(XamShowSigninUI, false, BF_RETURN(xam_system().show_signin_ui()))
BF_APP_XAM(XamShowDeviceSelectorUI, false, BF_RETURN(xam_system().show_device_selector_ui(call.g, call[4], call[5])))
BF_APP_XAM(XamShowKeyboardUI, false, {
    bool forward;
    const uint32_t result = xam_system().show_keyboard_ui(call.g, call[2], call[5], call[6], call[7], &forward);
    if (forward)
        dialog_not_drawn("XamShowKeyboardUI", ctx);
    else
        BF_RETURN(result);
})
BF_APP_XAM(XamShowDirtyDiscErrorUI, false, {
    bool forward;
    xam_system().show_dirty_disc_error_ui(call[0], &forward);
    if (forward)
        dialog_not_drawn("XamShowDirtyDiscErrorUI", ctx);
})
BF_APP_XAM(XamShowMessageBoxUIEx, false, BF_RETURN(xam_system().show_message_box_ui_ex()))
BF_APP_XAM(XamShowFriendsUI, false, xam_system().ui_stub("__imp__XamShowFriendsUI"))
BF_APP_XAM(XamShowAchievementsUI, false, xam_system().ui_stub("__imp__XamShowAchievementsUI"))
BF_APP_XAM(XamShowGamerCardUIForXUID, false, xam_system().ui_stub("__imp__XamShowGamerCardUIForXUID"))
BF_APP_XAM(XamShowPlayerReviewUI, false, xam_system().ui_stub("__imp__XamShowPlayerReviewUI"))
BF_APP_XAM(XamShowMarketplaceUI, false, xam_system().ui_stub("__imp__XamShowMarketplaceUI"))
BF_APP_XAM(XamTaskSchedule, false, BF_RETURN(xam_system().task_schedule(call.g, call[0], call[1], call[3])))
BF_APP_XAM(XamTaskShouldExit, false, BF_RETURN(xs::System::task_should_exit()))
BF_APP_XAM(XamTaskCloseHandle, false, BF_RETURN(xs::System::task_close_handle()))
