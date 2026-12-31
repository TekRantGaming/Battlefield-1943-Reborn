// Host tests of task T-0109: NtClose and NtDuplicateObject of a timer handle, through the threads group's
// entries and the close the binding installs (../sync_handle_close.h). They run without the game and without
// ReXGlue, on the real timer service and the real dispatcher of the sync group.

#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <thread>
#include <vector>

#include "host_runtime.h"

#include "../../time/timer_core.h"
#include "../sync_handle_close.h"

using namespace bf::platform::threads;
namespace bt = bf::platform::time;
namespace sy = bf::platform::sync;

namespace {

std::atomic<int> g_failures{0};
std::atomic<int> g_checks{0};

#define CHECK(cond)                                                                    \
    do {                                                                               \
        ++g_checks;                                                                    \
        if (!(cond)) {                                                                 \
            ++g_failures;                                                              \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                \
        }                                                                              \
    } while (0)

std::vector<u32> g_memory(2 * 1024 * 1024);  // 8 MB
bt::GuestMemory g_mem{reinterpret_cast<bt::u8 *>(g_memory.data())};
Guest g_guest{reinterpret_cast<u8 *>(g_memory.data())};

constexpr u32 kOut = 0x100000;
constexpr u32 kDue = 0x100100;
constexpr u32 kPeriodMs = 5;
constexpr std::int64_t kTicksPerMs = 10000;

void sleep_ms(u32 ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

bool wait_for(const std::function<bool()> &done)
{
    for (int i = 0; i < 4000; ++i) {
        if (done())
            return true;
        sleep_ms(1);
    }
    return false;
}

u32 make_timer()
{
    g_guest.store32(kOut, 0);
    const bt::TimerAnswer a = bt::nt_create_timer(g_mem, kOut, 0, bt::kTimerSynchronization);
    CHECK(!a.forward && a.status == bt::kStatusSuccess);
    return g_guest.load32(kOut);
}

void arm(u32 handle, u32 due_ms, u32 period_ms)
{
    g_mem.store64(kDue, bt::u64(-(std::int64_t(due_ms) * kTicksPerMs)));
    const bt::TimerAnswer a = bt::nt_set_timer_ex(g_mem, handle, kDue, 0, 1, 0, 0, period_ms, 0);
    CHECK(!a.forward && a.status == bt::kStatusSuccess);
}

u32 make_event() { return sy::dispatcher().create_event(false, false, ""); }

// A periodic timer that has fired is closed through the entry. It fires no more, and the handle is given out
// again to an event, which must never get the dead timer's signal.
void test_close_periodic(const Caller &c)
{
    const u32 h = make_timer();
    CHECK(is_sync_handle(h));
    const bt::u64 fired = bt::timer_stats().fired;
    arm(h, kPeriodMs, kPeriodMs);
    CHECK(wait_for([&] { return bt::timer_stats().fired >= fired + 3; }));

    CHECK(nt_close(c, h) == kStatusSuccess);
    const bt::TimerStats at_close = bt::timer_stats();
    CHECK(!bt::is_timer(h));
    CHECK(at_close.live == 0);

    const u32 event = make_event();
    CHECK(event == h);
    sleep_ms(kPeriodMs * 16);
    CHECK(bt::timer_stats().fired == at_close.fired);
    sy::Object *object = sy::dispatcher().lookup_handle(event);
    CHECK(object && sy::dispatcher().state_of(object) == 0);
    CHECK(nt_close(c, event) == kStatusSuccess);

    // The same handle as a new timer works as a timer.
    const u32 again = make_timer();
    CHECK(again == h && bt::is_timer(again));
    const bt::u64 before = bt::timer_stats().fired;
    arm(again, 1, 0);
    CHECK(wait_for([&] { return bt::timer_stats().fired == before + 1; }));
    CHECK(nt_close(c, again) == kStatusSuccess);
}

// Closed while armed and before it fired. This is where the close of before wrote into freed memory: the
// address sanitizer (run.sh --sanitize) sees that write.
void test_close_before_due(const Caller &c)
{
    const bt::u64 fired = bt::timer_stats().fired;
    const u32 h = make_timer();
    arm(h, 40, 0);
    CHECK(nt_close(c, h) == kStatusSuccess);
    CHECK(!bt::is_timer(h));
    CHECK(nt_close(c, h) == kStatusInvalidHandle);
    sleep_ms(100);
    CHECK(bt::timer_stats().fired == fired);
}

// A duplicate of a timer's handle is the same timer. The timer goes on when DUPLICATE_CLOSE_SOURCE closes the first
// handle, and stops when the last one closes.
void test_duplicate(const Caller &c)
{
    const u32 h = make_timer();
    g_guest.store32(kOut, 0);
    CHECK(nt_duplicate_object(c, h, kOut, 0) == kStatusSuccess);
    const u32 copy = g_guest.load32(kOut);
    CHECK(copy != h && bt::is_timer(h) && bt::is_timer(copy) && bt::timer_stats().live == 1);

    const bt::u64 fired = bt::timer_stats().fired;
    arm(copy, kPeriodMs, kPeriodMs);
    CHECK(wait_for([&] { return bt::timer_stats().fired > fired; }));
    CHECK(nt_duplicate_object(c, h, kOut, 1) == kStatusSuccess);
    const u32 last = g_guest.load32(kOut);
    CHECK(!bt::is_timer(h) && bt::is_timer(last));
    CHECK(nt_close(c, copy) == kStatusSuccess);
    const bt::u64 after = bt::timer_stats().fired;
    CHECK(wait_for([&] { return bt::timer_stats().fired > after; }));
    CHECK(nt_close(c, last) == kStatusSuccess);
    const bt::TimerStats at_close = bt::timer_stats();
    CHECK(!bt::is_timer(last) && at_close.live == 0);
    sleep_ms(kPeriodMs * 8);
    CHECK(bt::timer_stats().fired == at_close.fired);
}

// Every other handle as before.
void test_other_handles(const Caller &c, test::HostRuntime &rt)
{
    const u32 event = make_event();
    const u32 timer = make_timer();
    CHECK(event != timer);
    CHECK(nt_close(c, event) == kStatusSuccess);
    CHECK(sy::dispatcher().lookup_handle(event) == nullptr);
    CHECK(bt::is_timer(timer));
    CHECK(nt_close(c, event) == kStatusInvalidHandle);

    const u32 own = rt.add_object(ObjectType::kEvent, 2, 0x5900);
    CHECK(!is_sync_handle(own));
    CHECK(nt_close(c, own) == kStatusSuccess);
    CHECK(rt.object_of_handle(own) == nullptr);
    CHECK(nt_close(c, 0xF4FFFFFC) == kStatusInvalidHandle);

    CHECK(nt_close(c, timer) == kStatusSuccess);
    CHECK(!bt::is_timer(timer));
}

// Many closes against the service thread while timers fire.
void test_close_while_firing(const Caller &c)
{
    for (int i = 0; i < 200; ++i) {
        const u32 h = make_timer();
        arm(h, 1, 1);
        if (i % 3)
            sleep_ms(u32(i % 3));
        CHECK(nt_close(c, h) == kStatusSuccess);
    }
    CHECK(bt::timer_stats().live == 0);
    const bt::u64 fired = bt::timer_stats().fired;
    sleep_ms(30);
    CHECK(bt::timer_stats().fired == fired);
}

}  // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    test::HostRuntime rt(g_guest);
    test::HostThread *self = rt.adopt_current();
    const Caller c = rt.caller_for(self);
    sync_hooks().close = close_sync_group_handle;

    test_close_periodic(c);
    test_close_before_due(c);
    test_duplicate(c);
    test_other_handles(c, rt);
    test_close_while_firing(c);

    std::printf("timer close tests: %d checks, %d failed\n", g_checks.load(), g_failures.load());
    return g_failures ? 1 : 0;
}
