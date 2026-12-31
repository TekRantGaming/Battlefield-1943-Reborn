// The time group's seven imports (task T-0034) on the host's guest clock (task T-0166). The clock is the
// kernel state's NativeClock, the one mftb reads too (AppHost::setup).

#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS // getenv
#endif

#include <bf/app/app_host.h>

#include <cstdlib>

#include <bf/runtime/dispatch.h>
#include <bf/runtime/hook.h>

#include "bind_common.h"
#include "platform/core/time/time_core.h"
#include "platform/core/time/timer_core.h"

namespace
{

namespace bt = bf::platform::time;
using bf::app::AppHost;

bt::GuestMemory guest(std::uint8_t *base)
{
    bt::GuestMemory m;
    m.base = base;
    return m;
}

bt::Clock &guest_clock()
{
    return AppHost::current()->kernel()->clock();
}

} // namespace

namespace bf::app
{

// Called by bind_platform: the timers on the kernel state's clock.
// No APC is queued: the kernel state has no APCs yet (docs/loader-start.md), so a timer routine does not run.
void bind_time()
{
    bt::TimerHooks &h = bt::timer_hooks();
    h.system_time = []() -> bt::u64 { return guest_clock().guest_system_time(); };
    h.current_thread = nullptr;
    h.queue_apc = nullptr;
}

bool game_clock_thread()
{
    static const bool wanted = [] {
        const char *value = std::getenv("BF_GAME_CLOCK_THREAD");
        return value && *value == '1';
    }();
    return wanted;
}

} // namespace bf::app

// The game's GetTickCount, the only code of the game that reads KeTimeStampBundle. It reads the clock itself: the thread
// that wrote the bundle woke 900 times a second for it, also when nobody asked, and with every processor busy it came
// late, so that the game's time stood still for up to 0.4 s (docs/r2d/platform.md, "Few cores").
REX_EXTERN(__imp__sub_827D8B98);
REX_HOOK_RAW(sub_827D8B98)
{
    static const bool from_memory = bf::app::game_clock_thread();
    if (from_memory)
        __imp__sub_827D8B98(ctx, base);
    else
        ctx.r3.u64 = guest_clock().guest_uptime_millis();
}

BF_APP_IMPORT(KeQueryPerformanceFrequency)
{
    ctx.r3.u64 = bt::ke_query_performance_frequency(guest_clock());
}

BF_APP_IMPORT(KeQuerySystemTime)
{
    bt::ke_query_system_time(guest(base), guest_clock(), ctx.r3.u32);
}

BF_APP_IMPORT(RtlTimeToTimeFields)
{
    bt::rtl_time_to_time_fields(guest(base), ctx.r3.u32, ctx.r4.u32);
}

BF_APP_IMPORT(RtlTimeFieldsToTime)
{
    ctx.r3.u64 = bt::rtl_time_fields_to_time(guest(base), ctx.r3.u32, ctx.r4.u32);
}

BF_APP_IMPORT(NtCreateTimer)
{
    ctx.r3.u64 = bt::nt_create_timer(guest(base), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32).status;
}

BF_APP_IMPORT(NtSetTimerEx)
{
    const bt::TimerAnswer a = bt::nt_set_timer_ex(guest(base), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                                  ctx.r7.u32, ctx.r8.u32, ctx.r9.u32, ctx.r10.u32);
    if (a.forward)
        bf::app::not_answered("NtSetTimerEx", ctx, bf::app::kStatusInvalidHandle, ctx.r3.u32);
    else
        ctx.r3.u64 = a.status;
}

BF_APP_IMPORT(NtCancelTimer)
{
    const bt::TimerAnswer a = bt::nt_cancel_timer(guest(base), ctx.r3.u32, ctx.r4.u32);
    if (a.forward)
        bf::app::not_answered("NtCancelTimer", ctx, bf::app::kStatusInvalidHandle, ctx.r3.u32);
    else
        ctx.r3.u64 = a.status;
}
