// Host tests of the timers of the time group (task T-0085). They run without the game and without ReXGlue, on a
// block of fake guest memory, with real threads. The waits go through the sync group's own entries
// (NtWaitForSingleObjectEx, NtWaitForMultipleObjectsEx), so a timer is tested the way the game waits on it. Every
// expected value is what ReXGlue's entry gives (timer_core.cpp says where). Build and run: tests/run.py.

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "../../sync/sync_entries.h"
#include "../timer_core.h"

namespace bt = bf::platform::time;
namespace sy = bf::platform::sync;
using bt::u32;
using bt::u64;
using bt::s64;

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

// Fake guest memory: 8 MB, 4 byte aligned for the atomics of the sync group.
std::vector<u32> g_memory(2 * 1024 * 1024);
bt::GuestMemory g_mem{reinterpret_cast<bt::u8 *>(g_memory.data())};
sy::Guest g_guest{reinterpret_cast<sy::u8 *>(g_memory.data())};

std::mutex g_alloc_lock;
u32 g_next = 0x400000;
u32 new_guest(u32 size)
{
    std::lock_guard<std::mutex> l(g_alloc_lock);
    const u32 a = g_next;
    g_next += (size + 15) & ~15u;
    std::memset(g_mem.translate(a), 0, size);
    return a;
}

using clock_type = std::chrono::steady_clock;
s64 ms_since(clock_type::time_point start)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(clock_type::now() - start).count();
}
void sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// A guest thread: its processor control region, its KTHREAD and its parker. The token given to the timer as the
// thread that set it is the address of this object.
struct TestThread {
    u32 pcr;
    u32 kthread;
    sy::HostParker parker;
    sy::Caller c;

    explicit TestThread(u32 index)
    {
        pcr = 0x10000 + index * 0x1000;
        kthread = pcr + 0x400;
        g_guest.store32(pcr + sy::kPcrCurrentThread, kthread);
        c.g = g_guest;
        c.pcr = pcr;
        c.parker = &parker;
    }
    u64 token() const { return reinterpret_cast<u64>(this); }
};

thread_local TestThread *t_current = nullptr;

// The APCs the timers queued.
struct Apc {
    u64 thread;
    u32 routine, arg, low, high;
};
std::mutex g_apc_lock;
std::vector<Apc> g_apcs;

void install_hooks()
{
    bt::TimerHooks &h = bt::timer_hooks();
    h.current_thread = [] { return t_current ? t_current->token() : u64(0); };
    h.queue_apc = [](u64 thread, u32 routine, u32 arg, u32 low, u32 high) {
        {
            std::lock_guard<std::mutex> l(g_apc_lock);
            g_apcs.push_back({thread, routine, arg, low, high});
        }
        // A user APC ends an alertable wait of that thread, as XThread::EnqueueApc's hint does.
        if (thread)
            reinterpret_cast<TestThread *>(thread)->parker.alert();
    };
}

// The entries on guest memory, as the binding calls them.
u32 g_handle_out = 0;
bt::TimerAnswer create(u32 type, const char *name = nullptr, bool want_handle = true, u32 flags = 0x80)
{
    u32 attributes = 0;
    if (name) {
        const u32 len = u32(std::strlen(name));
        const u32 text = new_guest(len + 1);
        std::memcpy(g_mem.translate(text), name, len);
        const u32 ansi = new_guest(8);
        g_mem.store16(ansi, bt::u16(len));
        g_mem.store16(ansi + 2, bt::u16(len + 1));
        g_mem.store32(ansi + 4, text);
        attributes = new_guest(12);
        g_mem.store32(attributes + 4, ansi);
        g_mem.store32(attributes + 8, flags);  // OBJ_OPENIF, as the game's library passes it (0x827E5A10)
    }
    const u32 out = want_handle ? new_guest(4) : 0;
    if (out)
        g_mem.store32(out, 0xDEADBEEF);
    const bt::TimerAnswer a = bt::nt_create_timer(g_mem, out, attributes, type);
    g_handle_out = out ? g_mem.load32(out) : 0;
    return a;
}

u32 make(u32 type)
{
    const bt::TimerAnswer a = create(type);
    CHECK(!a.forward && a.status == bt::kStatusSuccess);
    return g_handle_out;
}

u32 set(u32 handle, s64 due, u32 period_ms = 0, u32 routine = 0, u32 arg = 0, u32 resume = 0, bool *forward = nullptr)
{
    // One slot per thread for the due time, so a loop of sets does not use up the fake memory.
    thread_local const u32 p = new_guest(8);
    g_mem.store64(p, u64(due));
    const bt::TimerAnswer a = bt::nt_set_timer_ex(g_mem, handle, p, routine, 1, arg, resume, period_ms, 0);
    if (forward)
        *forward = a.forward;
    else
        CHECK(!a.forward);
    return a.status;
}

constexpr s64 kMs = 10000;  // 100 ns units in a millisecond
constexpr u32 kForever = 0xFFFFFFFF;

// NtWaitForSingleObjectEx of the sync group, as the game's WaitForSingleObjectEx calls it (wait mode 1).
u32 wait(TestThread &t, u32 handle, u32 timeout_ms, bool alertable = false)
{
    u32 timeout_ptr = 0;
    if (timeout_ms != kForever) {
        thread_local const u32 slot = new_guest(8);
        timeout_ptr = slot;
        g_mem.store64(timeout_ptr, u64(-s64(timeout_ms) * kMs));
    }
    const sy::Answer a = sy::nt_wait_for_single_object_ex(t.c, handle, 1, alertable ? 1 : 0, timeout_ptr);
    CHECK(!a.forward);
    return a.value;
}

u64 fired() { return bt::timer_stats().fired; }

void test_create()
{
    const u64 before = bt::timer_stats().created;
    const u32 h1 = make(bt::kTimerSynchronization);
    const u32 h0 = make(bt::kTimerNotification);
    CHECK(h1 != h0);
    CHECK(bt::is_our_timer_block(h1) && bt::is_our_timer_block(h0));
    CHECK(h1 >= 0xF4000000 && h1 < 0xF5000000 && (h1 & 3) == 0);
    CHECK(bt::is_timer(h1) && bt::is_timer(h0));
    CHECK(bt::timer_stats().created == before + 2);

    // Another type: refused, and nothing is written.
    bt::TimerAnswer a = create(2);
    CHECK(!a.forward && a.status == bt::kStatusInvalidParameter);
    CHECK(g_handle_out == 0xDEADBEEF);
    a = create(9);
    CHECK(!a.forward && a.status == bt::kStatusInvalidParameter);

    // No handle pointer: made, nothing written.
    a = create(bt::kTimerSynchronization, nullptr, false);
    CHECK(!a.forward && a.status == bt::kStatusSuccess);
    CHECK(bt::timer_stats().created == before + 3);

    // A handle of ReXGlue's block, or outside every block, is not a timer of ours.
    CHECK(!bt::is_our_timer_block(0xF8000004));
    CHECK(!bt::is_our_timer_block(0xF7000000));
    CHECK(!bt::is_timer(0xF8000004));
    // A sync event of the same block is not a timer.
    const u32 ev = sy::dispatcher().create_event(true, false, "");
    CHECK(bt::is_our_timer_block(ev) && !bt::is_timer(ev));
    sy::dispatcher().close_handle(ev);
}

void test_names()
{
    bt::TimerAnswer a = create(bt::kTimerSynchronization, "Net.Timer");
    CHECK(!a.forward && a.status == bt::kStatusSuccess);
    const u32 h = g_handle_out;

    // The same name in another case: a handle of its own to the same timer, NAME_EXISTS (0x40000000).
    a = create(bt::kTimerSynchronization, "NET.TIMER");
    CHECK(!a.forward && a.status == bt::kStatusObjectNameExists);
    const u32 h2 = g_handle_out;
    CHECK(h2 != h && bt::is_timer(h2) && sy::dispatcher().lookup_handle(h2) == sy::dispatcher().lookup_handle(h));
    // Also with another type: the existing timer answers before the type is looked at.
    a = create(bt::kTimerNotification, "net.timer");
    const u32 h3 = g_handle_out;
    CHECK(a.status == bt::kStatusObjectNameExists && bt::is_timer(h3));
    a = create(7, "net.timer");
    const u32 h4 = g_handle_out;
    CHECK(!a.forward && a.status == bt::kStatusObjectNameExists && bt::is_timer(h4));
    // Without a handle pointer: NAME_EXISTS and no handle.
    a = create(bt::kTimerSynchronization, "Net.Timer", false);
    CHECK(!a.forward && a.status == bt::kStatusObjectNameExists);
    // Without OBJ_OPENIF the name is taken.
    a = create(bt::kTimerSynchronization, "Net.Timer", true, 0x40);
    CHECK(!a.forward && a.status == bt::kStatusObjectNameCollision && g_handle_out == 0);

    // Four creates took a handle: the timer ends with the fourth close, whichever handle is the last.
    const bt::u64 live = bt::timer_stats().live;
    for (const u32 one : {h, h3, h4}) {
        CHECK(bt::nt_close_timer(one).status == bt::kStatusSuccess);
        CHECK(!bt::is_timer(one) && bt::is_timer(h2) && bt::timer_stats().live == live);
    }
    CHECK(bt::nt_close_timer(h2).status == bt::kStatusSuccess);
    CHECK(!bt::is_timer(h2) && bt::timer_stats().live == live - 1);
    CHECK(bt::nt_close_timer(h2).forward);  // no timer any more: for the sync group's close
    a = create(bt::kTimerSynchronization, "net.timer");
    CHECK(!a.forward && a.status == bt::kStatusSuccess);

    // An empty name (length 0) is no name.
    a = create(bt::kTimerSynchronization, "");
    CHECK(!a.forward && a.status == bt::kStatusSuccess);
    const u32 e1 = g_handle_out;
    a = create(bt::kTimerSynchronization, "");
    CHECK(!a.forward && a.status == bt::kStatusSuccess && g_handle_out != e1);
}

void test_relative(TestThread &t)
{
    const u32 h = make(bt::kTimerSynchronization);
    const auto start = clock_type::now();
    CHECK(set(h, -50 * kMs) == bt::kStatusSuccess);
    CHECK(wait(t, h, 2000) == sy::kStatusSuccess);
    const s64 spent = ms_since(start);
    CHECK(spent >= 49);
    CHECK(spent < 1500);
    // Taken: the synchronization timer is not signalled any more.
    CHECK(wait(t, h, 0) == sy::kStatusTimeout);
}

void test_timeout(TestThread &t)
{
    const u32 h = make(bt::kTimerSynchronization);
    auto start = clock_type::now();
    CHECK(wait(t, h, 30) == sy::kStatusTimeout);  // never set
    CHECK(ms_since(start) >= 14);
    CHECK(set(h, -300 * kMs) == bt::kStatusSuccess);
    start = clock_type::now();
    const u32 r40 = wait(t, h, 40);  // set, not due yet
    CHECK(r40 == sy::kStatusTimeout);
    const s64 s40 = ms_since(start);
    CHECK(s40 < 290);
    if (s40 >= 290)
        std::printf("  a wait of 40 ms took %lld ms, status %08X\n", static_cast<long long>(s40), r40);
    CHECK(wait(t, h, 2000) == sy::kStatusSuccess);
    CHECK(ms_since(start) >= 250);
}

void test_absolute(TestThread &t)
{
    static bt::NativeClock clock;
    bt::timer_hooks().system_time = [] { return clock.guest_system_time(); };
    const u32 h = make(bt::kTimerSynchronization);
    auto start = clock_type::now();
    CHECK(set(h, s64(clock.guest_system_time()) + 60 * kMs) == bt::kStatusSuccess);
    CHECK(wait(t, h, 2000) == sy::kStatusSuccess);
    s64 spent = ms_since(start);
    CHECK(spent >= 58);
    CHECK(spent < 1500);

    // In the past: at once.
    start = clock_type::now();
    CHECK(set(h, s64(clock.guest_system_time()) - 1000 * kMs) == bt::kStatusSuccess);
    CHECK(wait(t, h, 1000) == sy::kStatusSuccess);
    CHECK(ms_since(start) < 1000);
    // 0 is an absolute time too (1601): at once.
    start = clock_type::now();
    CHECK(set(h, 0) == bt::kStatusSuccess);
    CHECK(wait(t, h, 1000) == sy::kStatusSuccess);
    CHECK(ms_since(start) < 1000);
    // The most negative delay wraps negative, as hundrednanoseconds(-due) does: at once.
    start = clock_type::now();
    CHECK(set(h, INT64_MIN) == bt::kStatusSuccess);
    CHECK(wait(t, h, 1000) == sy::kStatusSuccess);
    CHECK(ms_since(start) < 1000);
    // Far away: not in the next while.
    CHECK(set(h, INT64_MAX) == bt::kStatusSuccess);
    CHECK(wait(t, h, 30) == sy::kStatusTimeout);
    CHECK(bt::nt_cancel_timer(g_mem, h, 0).status == bt::kStatusSuccess);
    bt::timer_hooks().system_time = nullptr;
}

void test_periodic(TestThread &t)
{
    const u32 h = make(bt::kTimerSynchronization);
    const auto start = clock_type::now();
    CHECK(set(h, -10 * kMs, 10) == bt::kStatusSuccess);
    int ok = 0;
    for (int i = 0; i < 20; ++i)
        ok += wait(t, h, 1000) == sy::kStatusSuccess ? 1 : 0;
    CHECK(ok == 20);
    const s64 spent = ms_since(start);
    CHECK(spent >= 190);
    CHECK(spent < 3000);

    CHECK(bt::nt_cancel_timer(g_mem, h, 0).status == bt::kStatusSuccess);
    sleep_ms(5);
    const u64 after_cancel = fired();
    sleep_ms(60);
    CHECK(fired() == after_cancel);
}

void test_notification(TestThread &t)
{
    const u32 h = make(bt::kTimerNotification);
    CHECK(set(h, -20 * kMs) == bt::kStatusSuccess);
    CHECK(wait(t, h, 2000) == sy::kStatusSuccess);
    // It stays signalled for every wait.
    CHECK(wait(t, h, 0) == sy::kStatusSuccess);
    CHECK(wait(t, h, 0) == sy::kStatusSuccess);
    // Setting it again clears the signal.
    CHECK(set(h, -500 * kMs) == bt::kStatusSuccess);
    CHECK(wait(t, h, 0) == sy::kStatusTimeout);
    // A cancel keeps the signal as it is: not signalled here.
    CHECK(bt::nt_cancel_timer(g_mem, h, 0).status == bt::kStatusSuccess);
    CHECK(wait(t, h, 0) == sy::kStatusTimeout);
    // And signalled here.
    CHECK(set(h, -5 * kMs) == bt::kStatusSuccess);
    CHECK(wait(t, h, 2000) == sy::kStatusSuccess);
    CHECK(bt::nt_cancel_timer(g_mem, h, 0).status == bt::kStatusSuccess);
    CHECK(wait(t, h, 0) == sy::kStatusSuccess);
}

void test_two_waiters()
{
    const u32 h = make(bt::kTimerSynchronization);
    std::atomic<int> success{0}, timeout{0};
    std::vector<std::thread> threads;
    for (u32 i = 0; i < 2; ++i) {
        threads.emplace_back([&, i] {
            TestThread t(20 + i);
            const u32 r = wait(t, h, 400);
            (r == sy::kStatusSuccess ? success : timeout)++;
        });
    }
    sleep_ms(20);
    CHECK(set(h, -30 * kMs) == bt::kStatusSuccess);
    for (auto &th : threads)
        th.join();
    // A synchronization timer that fires once lets one wait through.
    CHECK(success == 1);
    CHECK(timeout == 1);
    TestThread t(22);
    CHECK(wait(t, h, 0) == sy::kStatusTimeout);

    // A notification timer lets both through.
    const u32 n = make(bt::kTimerNotification);
    success = 0;
    timeout = 0;
    threads.clear();
    for (u32 i = 0; i < 2; ++i) {
        threads.emplace_back([&, i] {
            TestThread w(24 + i);
            const u32 r = wait(w, n, 1000);
            (r == sy::kStatusSuccess ? success : timeout)++;
        });
    }
    sleep_ms(20);
    CHECK(set(n, -30 * kMs) == bt::kStatusSuccess);
    for (auto &th : threads)
        th.join();
    CHECK(success == 2);
}

void test_unwaited(TestThread &t)
{
    // A synchronization timer that fired with no waiter keeps its signal for the next wait, once.
    const u32 h = make(bt::kTimerSynchronization);
    CHECK(set(h, -10 * kMs) == bt::kStatusSuccess);
    sleep_ms(60);
    CHECK(wait(t, h, 0) == sy::kStatusSuccess);
    CHECK(wait(t, h, 0) == sy::kStatusTimeout);
}

void test_cancel(TestThread &t)
{
    const u32 h = make(bt::kTimerSynchronization);
    CHECK(set(h, -50 * kMs) == bt::kStatusSuccess);
    const u32 state = new_guest(4);
    g_mem.store32(state, 0xDEADBEEF);
    bt::TimerAnswer a = bt::nt_cancel_timer(g_mem, h, state);
    CHECK(!a.forward && a.status == bt::kStatusSuccess);
    CHECK(g_mem.load32(state) == 0);
    CHECK(wait(t, h, 150) == sy::kStatusTimeout);
    // A cancel of a timer that is not set is fine.
    CHECK(bt::nt_cancel_timer(g_mem, h, 0).status == bt::kStatusSuccess);

    // A handle of our block that is no timer: INVALID_HANDLE, and 0 is written all the same.
    const u32 ev = sy::dispatcher().create_event(false, false, "");
    g_mem.store32(state, 0xDEADBEEF);
    a = bt::nt_cancel_timer(g_mem, ev, state);
    CHECK(!a.forward && a.status == bt::kStatusInvalidHandle);
    CHECK(g_mem.load32(state) == 0);
    // Another handle: ReXGlue's, nothing written here.
    g_mem.store32(state, 0xDEADBEEF);
    a = bt::nt_cancel_timer(g_mem, 0xF8000010, state);
    CHECK(a.forward);
    CHECK(g_mem.load32(state) == 0xDEADBEEF);
    sy::dispatcher().close_handle(ev);

    // A waiter stays blocked when another thread cancels: a cancel signals nothing.
    // The margins are wide because the PC may be busy with other work.
    CHECK(set(h, -400 * kMs) == bt::kStatusSuccess);
    std::thread canceller([&] {
        sleep_ms(20);
        CHECK(bt::nt_cancel_timer(g_mem, h, 0).status == bt::kStatusSuccess);
    });
    CHECK(wait(t, h, 600) == sy::kStatusTimeout);
    canceller.join();
}

void test_set_answers(TestThread &t)
{
    const u32 h = make(bt::kTimerSynchronization);
    // A handle of our block that is no timer, and one outside it.
    const u32 ev = sy::dispatcher().create_event(false, false, "");
    CHECK(set(ev, -10 * kMs) == bt::kStatusInvalidHandle);
    sy::dispatcher().close_handle(ev);
    bool forward = false;
    set(0xF8000004, -10 * kMs, 0, 0, 0, 0, &forward);
    CHECK(forward);

    // resume: TIMER_RESUME_IGNORED (0x40000025) and nothing changes; the earlier schedule stays.
    auto start = clock_type::now();
    CHECK(set(h, -60 * kMs) == bt::kStatusSuccess);
    CHECK(set(h, -5 * kMs, 0, 0, 0, 1) == bt::kStatusTimerResumeIgnored);
    CHECK(wait(t, h, 2000) == sy::kStatusSuccess);
    CHECK(ms_since(start) >= 55);
    const u32 fresh = make(bt::kTimerSynchronization);
    CHECK(set(fresh, -5 * kMs, 0, 0, 0, 1) == bt::kStatusTimerResumeIgnored);
    CHECK(wait(t, fresh, 80) == sy::kStatusTimeout);

    // A new set replaces the schedule.
    start = clock_type::now();
    CHECK(set(h, -30 * kMs) == bt::kStatusSuccess);
    CHECK(set(h, -300 * kMs) == bt::kStatusSuccess);
    CHECK(wait(t, h, 120) == sy::kStatusTimeout);
    CHECK(wait(t, h, 2000) == sy::kStatusSuccess);
    CHECK(ms_since(start) >= 295);

    // The longest periods are taken, also one that is negative as a signed 32 bit count.
    for (const u32 period : {0x7FFFFFFFu, 0x80000000u, 0xFFFFFFFFu}) {
        CHECK(set(h, -5 * kMs, period) == bt::kStatusSuccess);
        CHECK(wait(t, h, 2000) == sy::kStatusSuccess);
        CHECK(wait(t, h, 40) == sy::kStatusTimeout);
    }
    CHECK(bt::nt_cancel_timer(g_mem, h, 0).status == bt::kStatusSuccess);
}

void test_apc()
{
    TestThread t(30);
    t_current = &t;
    {
        std::lock_guard<std::mutex> l(g_apc_lock);
        g_apcs.clear();
    }
    static bt::NativeClock clock;
    bt::timer_hooks().system_time = [] { return clock.guest_system_time(); };
    const u32 h = make(bt::kTimerSynchronization);
    const u32 ev = sy::dispatcher().create_event(false, false, "");
    const u64 before = clock.guest_system_time();
    CHECK(set(h, -20 * kMs, 0, 0x82001234, 0x55667788) == bt::kStatusSuccess);
    // An alertable wait on something else ends with the APC (STATUS_USER_APC, 0xC0).
    CHECK(wait(t, ev, 2000, true) == sy::kStatusUserApc);
    const u64 after = clock.guest_system_time();
    {
        std::lock_guard<std::mutex> l(g_apc_lock);
        CHECK(g_apcs.size() == 1);
        if (!g_apcs.empty()) {
            const Apc &a = g_apcs[0];
            CHECK(a.thread == t.token());
            CHECK(a.routine == 0x82001234);
            CHECK(a.arg == 0x55667788);
            const u64 time = (u64(a.high) << 32) | a.low;
            CHECK(time >= before && time <= after);
        }
    }
    // The timer was signalled as well.
    CHECK(wait(t, h, 0) == sy::kStatusSuccess);
    // A wait that is not alertable is not ended by it.
    CHECK(set(h, -10 * kMs, 0, 0x82001234, 1) == bt::kStatusSuccess);
    CHECK(wait(t, ev, 80) == sy::kStatusTimeout);

    // Periodic, with a routine: one APC each time it fires.
    {
        std::lock_guard<std::mutex> l(g_apc_lock);
        g_apcs.clear();
    }
    const u64 apcs_before = bt::timer_stats().apcs;
    const auto periodic_start = clock_type::now();
    CHECK(set(h, -10 * kMs, 10, 0x82005678, 9) == bt::kStatusSuccess);
    sleep_ms(120);
    CHECK(bt::nt_cancel_timer(g_mem, h, 0).status == bt::kStatusSuccess);
    const s64 periodic_spent = ms_since(periodic_start);
    sleep_ms(5);
    // Read before g_apc_lock: the service thread takes that lock inside its own.
    const u64 apcs_after = bt::timer_stats().apcs;
    {
        std::lock_guard<std::mutex> l(g_apc_lock);
        // Fires every 10 ms from 10 ms on, so at most spent / 10 of them.
        CHECK(g_apcs.size() >= 5);
        CHECK(s64(g_apcs.size()) <= periodic_spent / 10);
        bool same = true;
        for (const Apc &a : g_apcs)
            same &= a.thread == t.token() && a.routine == 0x82005678 && a.arg == 9;
        CHECK(same);
        CHECK(apcs_after - apcs_before == g_apcs.size());
    }
    // No routine: no APC.
    {
        std::lock_guard<std::mutex> l(g_apc_lock);
        g_apcs.clear();
    }
    CHECK(set(h, -5 * kMs) == bt::kStatusSuccess);
    CHECK(wait(t, h, 2000) == sy::kStatusSuccess);
    {
        std::lock_guard<std::mutex> l(g_apc_lock);
        CHECK(g_apcs.empty());
    }
    // The APC goes to the thread that set the timer, not to the one that waits.
    TestThread other(31);
    std::thread setter([&] {
        t_current = &other;
        CHECK(set(h, -10 * kMs, 0, 0x8200ABCD, 3) == bt::kStatusSuccess);
        CHECK(wait(other, ev, 2000, true) == sy::kStatusUserApc);
    });
    setter.join();
    {
        std::lock_guard<std::mutex> l(g_apc_lock);
        CHECK(g_apcs.size() == 1 && g_apcs[0].thread == other.token() && g_apcs[0].routine == 0x8200ABCD);
    }
    // A cancel waits for a firing under way, which still uses the parkers of t and other.
    CHECK(bt::nt_cancel_timer(g_mem, h, 0).status == bt::kStatusSuccess);
    sy::dispatcher().close_handle(ev);
    bt::timer_hooks().system_time = nullptr;
    t_current = nullptr;
}

void test_wait_multiple(TestThread &t)
{
    const u32 h = make(bt::kTimerSynchronization);
    const u32 ev = sy::dispatcher().create_event(true, false, "");
    const u32 handles = new_guest(8);
    g_mem.store32(handles, ev);
    g_mem.store32(handles + 4, h);
    const u32 timeout = new_guest(8);
    g_mem.store64(timeout, u64(-2000 * kMs));
    CHECK(set(h, -30 * kMs) == bt::kStatusSuccess);
    // Wait for any (type 1): the timer is the second object.
    sy::Answer a = sy::nt_wait_for_multiple_objects_ex(t.c, 2, handles, 1, 1, 0, timeout);
    CHECK(!a.forward && a.value == 1);
    // Wait for all (type 0): needs both.
    CHECK(set(h, -20 * kMs) == bt::kStatusSuccess);
    std::thread setter([&] {
        sleep_ms(60);
        sy::dispatcher().event_set(sy::dispatcher().lookup_handle(ev));
    });
    const auto start = clock_type::now();
    a = sy::nt_wait_for_multiple_objects_ex(t.c, 2, handles, 0, 1, 0, timeout);
    CHECK(!a.forward && a.value == sy::kStatusSuccess);
    CHECK(ms_since(start) >= 55);
    setter.join();
    sy::dispatcher().close_handle(ev);
}

void test_close(TestThread &t)
{
    const u32 h = make(bt::kTimerSynchronization);
    CHECK(set(h, -10 * kMs, 10) == bt::kStatusSuccess);
    CHECK(wait(t, h, 1000) == sy::kStatusSuccess);
    const u64 live = bt::timer_stats().live;
    CHECK(bt::nt_close_timer(h).status == bt::kStatusSuccess);
    CHECK(bt::timer_stats().live == live - 1);
    sleep_ms(5);
    const u64 after = fired();
    sleep_ms(50);
    CHECK(fired() == after);  // a closed timer is stopped
    CHECK(!bt::is_timer(h));
    CHECK(set(h, -10 * kMs) == bt::kStatusInvalidHandle);
    CHECK(bt::nt_cancel_timer(g_mem, h, 0).status == bt::kStatusInvalidHandle);
    CHECK(bt::nt_close_timer(0xF8000004).forward);
}

void test_close_while_armed()
{
    // The service thread sleeps until the due time of a timer that is closed under it. It must not read the
    // closed timer when it wakes. Only a run with --sanitize sees such a read.
    for (int i = 0; i < 20; ++i) {
        const u32 h = make(bt::kTimerSynchronization);
        CHECK(set(h, -10000 * kMs) == bt::kStatusSuccess);
        sleep_ms(3);
        CHECK(bt::nt_close_timer(h).status == bt::kStatusSuccess);
        sleep_ms(3);
        CHECK(!bt::is_timer(h));
    }
}

void test_many()
{
    // Eight periodic timers with their own waiters at once, and a thread that sets and cancels a ninth.
    constexpr int kTimers = 8;
    const u32 periods[kTimers] = {5, 7, 10, 13, 16, 20, 25, 40};
    u32 handles[kTimers];
    for (int i = 0; i < kTimers; ++i)
        handles[i] = make(bt::kTimerSynchronization);
    std::atomic<bool> stop{false};
    std::atomic<int> counts[kTimers];
    std::vector<std::thread> threads;
    for (int i = 0; i < kTimers; ++i) {
        counts[i] = 0;
        threads.emplace_back([&, i] {
            TestThread t(40 + u32(i));
            while (!stop) {
                if (wait(t, handles[i], 200) == sy::kStatusSuccess)
                    counts[i]++;
            }
        });
    }
    const u32 extra = make(bt::kTimerNotification);
    std::thread churn([&] {
        while (!stop) {
            set(extra, -1 * kMs, 1);
            bt::nt_cancel_timer(g_mem, extra, 0);
        }
    });
    const auto start = clock_type::now();
    for (int i = 0; i < kTimers; ++i)
        CHECK(set(handles[i], -s64(periods[i]) * kMs, periods[i]) == bt::kStatusSuccess);
    sleep_ms(400);
    for (int i = 0; i < kTimers; ++i)
        CHECK(bt::nt_cancel_timer(g_mem, handles[i], 0).status == bt::kStatusSuccess);
    const s64 spent = ms_since(start);
    stop = true;
    for (auto &th : threads)
        th.join();
    churn.join();
    for (int i = 0; i < kTimers; ++i) {
        const s64 most = spent / periods[i] + 2;
        // The host's sleep may be coarse (Windows' timer resolution), so fires can come late and fall together
        // into one signal; at least a third of them must be seen, and never more than fired.
        CHECK(counts[i] <= most);
        CHECK(counts[i] * 3 >= s64(400 / periods[i]) - 3);
        if (counts[i] > most || counts[i] * 3 < s64(400 / periods[i]) - 3)
            std::printf("  timer %d period %u: %d waits in %lld ms\n", i, periods[i], counts[i].load(),
                        static_cast<long long>(spent));
    }
}

}  // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    install_hooks();
    TestThread main_thread(1);
    t_current = &main_thread;

    std::printf("test_create\n");
    test_create();
    std::printf("test_names\n");
    test_names();
    std::printf("test_relative\n");
    test_relative(main_thread);
    std::printf("test_timeout\n");
    test_timeout(main_thread);
    std::printf("test_absolute\n");
    test_absolute(main_thread);
    std::printf("test_periodic\n");
    test_periodic(main_thread);
    std::printf("test_notification\n");
    test_notification(main_thread);
    std::printf("test_two_waiters\n");
    test_two_waiters();
    std::printf("test_unwaited\n");
    test_unwaited(main_thread);
    std::printf("test_cancel\n");
    test_cancel(main_thread);
    std::printf("test_set_answers\n");
    test_set_answers(main_thread);
    std::printf("test_apc\n");
    test_apc();
    t_current = &main_thread;
    std::printf("test_wait_multiple\n");
    test_wait_multiple(main_thread);
    std::printf("test_close\n");
    test_close(main_thread);
    std::printf("test_close_while_armed\n");
    test_close_while_armed();
    std::printf("test_many\n");
    test_many();

    const bt::TimerStats s = bt::timer_stats();
    std::printf("timer tests: %d checks, %d failed (timers made %llu, fired %llu, APCs %llu)\n", g_checks.load(),
                g_failures.load(), static_cast<unsigned long long>(s.created),
                static_cast<unsigned long long>(s.fired), static_cast<unsigned long long>(s.apcs));
    return g_failures == 0 ? 0 : 1;
}
