// The XNet and online messages group's 25 imports (task T-0050) on the host (task T-0166).
//
// The answers are the group's (xnet_core.cpp). Its Runtime is ReXGlue's objects in the group's ReXGlue binding;
// here: the current thread of the kernel state of T-0165, the sync group's events through their imports, the
// last error in the guest thread block, and the system heap of the guest space. Reborn's online_services.cpp
// is left out (port/reborn/src/compat_files.tsv).
//
// ReXGlue's app manager answered what the group's own apps do not: XGI 0x000B0008 (XGIUserWriteAchievements)
// and the rest of the apps 0xFA (XMP) and 0xFE (XAM). The first is done here as ReXGlue's XGI app does it, on
// Reborn's achievements (reborn_net.h). The XMP message the game sends (0x0007001B) is the group's own
// (xmsg_apps.cpp, task T-0174). The game sends no other XMP message and no XAM app message in the recorded
// scenarios (swarm/reports/T-0174.md), so those log once as not answered and give X_E_FAIL.
#include <bf/app/app_host.h>

#include <chrono>
#include <string>
#include <thread>

#include <bf/runtime/log.h>

#include "bind_common.h"
#include "online_backend.h"
#include "platform/core/memory/guest_space.h"
#include "platform/core/sync/sync_entries.h"
#include "platform/net/common/guest.h"
#include "platform/net/xnet/xmsg_apps.h"
#include "platform/net/xnet/xnet_core.h"
#include "reborn_net.h"

extern "C" void bf_app_imp_NtWaitForSingleObjectEx(PPCContext &, std::uint8_t *);

namespace
{

namespace xnet = bf::net::xnet;
namespace sync = bf::platform::sync;
namespace mem = bf::platform::memory;
using bf::app::AppHost;
using bf::runtime::LogLevel;
using std::uint32_t;
using std::uint8_t;

constexpr uint32_t kPrcbCurrentThread = 0x100; // X_KPCR prcb_data.current_thread
constexpr uint32_t kLastError = 0x160;         // X_KTHREAD last_error
constexpr uint32_t kXgiWriteAchievements = 0x000B0008;
constexpr uint32_t kServiceAddress = 4; // XONLINE_SERVICE_INFO serviceIP

// The guest context of the import being answered on this thread.
thread_local PPCContext *t_ctx = nullptr;

uint8_t *guest_base()
{
    return AppHost::current()->virtual_base();
}

bool is_event(uint32_t handle)
{
    if (!sync::is_our_handle(handle))
        return false;
    sync::Object *object = sync::dispatcher().lookup_handle(handle);
    return object && object->kind == sync::Kind::kEvent;
}

// ReXGlue's XgiApp, message 0x000B0008: the achievements at {count, pointer}, each {u32, id} of 8 bytes, unlocked
// with a notification. X_E_FAIL for an unreasonable count or a list outside the heaps.
uint32_t write_achievements(uint32_t buffer, uint32_t length)
{
    mem::GuestSpace &space = AppHost::current()->guest_space();
    const uint32_t count = length >= 4 ? space.read_u32(buffer) : 0;
    const uint32_t list = length >= 8 ? space.read_u32(buffer + 4) : 0;
    bf::runtime::write_log(LogLevel::info, "XGIUserWriteAchievements called: buf_len={} raw[0]={:08X} raw[4]={:08X}",
                           length, count, list);
    if (!list || !count)
    {
        bf::runtime::write_log(LogLevel::info, "XGIUserWriteAchievements: skipped (count={} ptr={:08X})", count,
                               list);
        return xnet::result::success;
    }
    if (count > 1000)
    {
        bf::runtime::write_log(LogLevel::warn, "XGIUserWriteAchievements: count={} unreasonable, ignoring", count);
        return xnet::result::e_fail;
    }
    if (!space.lookup_heap(list) || !space.lookup_heap(list + count * 8 - 1))
    {
        bf::runtime::write_log(LogLevel::warn, "XGIUserWriteAchievements: ptr {:08X} OOB", list);
        return xnet::result::e_fail;
    }
    for (uint32_t i = 0; i < count; ++i)
    {
        const uint32_t id = space.read_u32(list + i * 8 + 4);
        bf::runtime::write_log(LogLevel::info, "XGIUserWriteAchievements: id={} ({})", id, i);
        if (auto *unlock = bf::app::reborn_net().unlock_achievement)
            unlock(id);
    }
    return xnet::result::success;
}

class HostRuntime final : public xnet::Runtime
{
public:
    uint32_t app_dispatch(uint32_t app, uint32_t message, uint32_t buffer, uint32_t length) override
    {
        if (app == xnet::app_xgi && message == kXgiWriteAchievements)
            return write_achievements(buffer, length);
        // The rest of ReXGlue's apps 0xFA and 0xFE and of 0xFB: nobody answers them here.
        if (app != 0xFA && app != xnet::app_xgi && app != 0xFE)
            return xnet::result::e_notfound;
        PPCContext ctx{};
        bf::app::not_answered(app == 0xFA ? "XMsg to the XMP app" : app == 0xFE ? "XMsg to the XAM app"
                                                                                : "XMsg to the XGI app",
                              ctx, xnet::result::e_fail, message);
        return xnet::result::e_fail;
    }

    uint32_t current_thread_handle() override
    {
        bf::loader::start::Thread *thread = bf::loader::start::Thread::current();
        return thread ? thread->handle() : 0;
    }

    void set_event(uint32_t handle) override
    {
        if (is_event(handle))
            AppHost::current()->set_event(handle);
    }

    void wait_event(uint32_t handle) override
    {
        if (!is_event(handle) || !t_ctx)
            return;
        // XEvent::Wait(0, 0, true, nullptr): kernel mode, alertable, no time limit.
        PPCContext frame = *t_ctx;
        frame.r3.u64 = handle;
        frame.r4.u64 = 0;
        frame.r5.u64 = 1;
        frame.r6.u64 = 0;
        bf_app_imp_NtWaitForSingleObjectEx(frame, guest_base());
    }

    void queue_apc(uint32_t, uint32_t routine, uint32_t, uint32_t, uint32_t) override
    {
        // The kernel state has no APCs yet (docs/loader-start.md): the completion routine does not run.
        PPCContext ctx{};
        bf::app::not_answered("an XMsg completion routine (no APCs)", ctx, 0, routine);
    }

    void set_last_error(uint32_t code) override
    {
        if (!t_ctx)
            return;
        uint8_t *base = guest_base();
        const uint32_t thread = bf::net::load_be32(base, t_ctx->r13.u32 + kPrcbCurrentThread);
        bf::net::store_be32(base, thread + kLastError, code);
    }

    uint32_t system_heap_alloc(uint32_t size) override
    {
        mem::GuestSpace &space = AppHost::current()->guest_space();
        const uint32_t address = space.system_heap_alloc(size, 0x20);
        if (address)
            space.zero(address, size);
        return address;
    }

    void system_heap_free(uint32_t address) override
    {
        AppHost::current()->guest_space().system_heap_free(address);
    }

    void log(xnet::LogLevel level, const char *text) override
    {
        bf::runtime::write_log(level == xnet::LogLevel::info      ? LogLevel::info
                               : level == xnet::LogLevel::warning ? LogLevel::warn
                                                                  : LogLevel::error,
                               "{}", text);
    }

    void sleep_unless_main_thread(uint32_t ms) override
    {
        // ReXGlue's main thread is the one KernelState::PrepareModuleLaunch made; the kernel state of T-0165 makes
        // it at the entry point of the executable with no XAPI startup routine, which no thread of
        // ExCreateThread has. A call on no guest thread sleeps too, as in the group's ReXGlue binding.
        bf::loader::start::Thread *thread = bf::loader::start::Thread::current();
        bf::loader::start::KernelState *kernel = AppHost::current()->kernel();
        const bf::loader::LoadedModule *loaded = kernel ? kernel->loaded() : nullptr;
        const bool main_thread = thread && loaded && thread->params().xapi_startup == 0 &&
                                 thread->params().start_address == loaded->entry_point;
        if (!main_thread)
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }
};

xnet::XnetGroup &group()
{
    static HostRuntime runtime;
    static xnet::XnetGroup g(runtime, bf::app::online_config());
    return g;
}

// Keeps the caller's context for the runtime's calls while one import runs.
struct Current
{
    PPCContext *outer;
    explicit Current(PPCContext &ctx) : outer(t_ctx) { t_ctx = &ctx; }
    ~Current() { t_ctx = outer; }
};

} // namespace

// An entry that sets r3 from the group.
#define BF_APP_XNET(name, expr)                                                                                   \
    BF_APP_IMPORT(name)                                                                                           \
    {                                                                                                             \
        Current current(ctx);                                                                                     \
        ctx.r3.u64 = static_cast<uint32_t>(expr);                                                                 \
    }

// ReXGlue's stubs: r3 stays as the caller left it.
#define BF_APP_XNET_STUB(name)                                                                                    \
    BF_APP_IMPORT(name) {}

BF_APP_XNET(NetDll_XNetStartup, group().xnet_startup(base, ctx.r4.u32))
BF_APP_XNET(NetDll_XNetCleanup, group().xnet_cleanup())
BF_APP_XNET(NetDll_XNetRandom, group().xnet_random(base, ctx.r4.u32, ctx.r5.u32))
BF_APP_XNET(NetDll_XNetConnect, group().xnet_connect(ctx.r4.u32))
BF_APP_XNET(NetDll_XNetGetConnectStatus, group().xnet_get_connect_status(ctx.r4.u32))
BF_APP_XNET(NetDll_XNetXnAddrToInAddr, group().xnet_xnaddr_to_inaddr(base, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32))
BF_APP_XNET(NetDll_XNetInAddrToXnAddr, group().xnet_inaddr_to_xnaddr(base, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32))
BF_APP_XNET(NetDll_XNetDnsLookup, group().xnet_dns_lookup(base, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32))
BF_APP_XNET(NetDll_XNetDnsRelease, group().xnet_dns_release(ctx.r4.u32))
BF_APP_XNET(NetDll_XNetQosServiceLookup, group().xnet_qos_service_lookup(base, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32))
BF_APP_XNET(NetDll_XNetQosRelease, group().xnet_qos_release(ctx.r4.u32))
BF_APP_XNET(NetDll_XNetQosListen, group().xnet_qos_listen())
BF_APP_XNET(XamSessionCreateHandle, group().session_create_handle(base, ctx.r3.u32))
BF_APP_XNET(XamSessionRefObjByHandle, group().session_ref_obj_by_handle(base, ctx.r3.u32, ctx.r4.u32))
BF_APP_XNET(XMsgCancelIORequest, group().xmsg_cancel_io_request(base, ctx.r3.u32, ctx.r4.u32))
BF_APP_XNET_STUB(NetDll_XNetCreateKey)
BF_APP_XNET_STUB(NetDll_XNetRegisterKey)
BF_APP_XNET_STUB(NetDll_XNetUnregisterKey)
BF_APP_XNET_STUB(NetDll_XNetServerToInAddr)
BF_APP_XNET_STUB(NetDll_XNetQosLookup)
BF_APP_XNET_STUB(XNetLogonGetMachineID)
BF_APP_XNET_STUB(XNetLogonGetTitleID)

BF_APP_IMPORT(XMsgInProcessCall)
{
    Current current(ctx);
    const uint32_t app = ctx.r3.u32, message = ctx.r4.u32, info = ctx.r6.u32;
    xnet::Answered who = xnet::Answered::ours;
    ctx.r3.u64 = group().xmsg_in_process_call(base, app, message, ctx.r5.u32, info, &who);
    // The group knows the backend of the start. After a switch the address in the answer is the new one.
    const uint32_t switched = bf::app::online_backend().switched_host();
    if (switched && info && app == bf::net::online::app_xlive_base &&
        message == bf::net::online::msg_get_service_info)
        bf::net::store_be32(base, info + kServiceAddress, switched);
}

BF_APP_IMPORT(XMsgStartIORequest)
{
    Current current(ctx);
    xnet::Answered who = xnet::Answered::ours;
    ctx.r3.u64 = group().xmsg_start_io_request(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
                                               &who);
}

BF_APP_IMPORT(XMsgStartIORequestEx)
{
    Current current(ctx);
    xnet::Answered who = xnet::Answered::ours;
    ctx.r3.u64 = group().xmsg_start_io_request(base, ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
                                               &who);
}
