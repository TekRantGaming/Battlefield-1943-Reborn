// Host tests of the platform core sync group (task T-0036). They run without the game and without ReXGlue, on
// a block of fake guest memory, with real threads. Every expected value is what the entry of SDK 0.12 gives (see the
// comments in sync_entries.cpp). Build and run: tests/run.sh (Linux) or tests/run.ps1 (Windows).

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <thread>
#include <vector>

#include "../sync_entries.h"

using namespace bf::platform::sync;

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        ++g_checks;                                                                    \
        if (!(cond)) {                                                                 \
            ++g_failures;                                                              \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                \
        }                                                                              \
    } while (0)

// Fake guest memory: 8 MB, 4 byte aligned for the atomics.
std::vector<u32> g_memory(2 * 1024 * 1024);
Guest g_guest{reinterpret_cast<u8 *>(g_memory.data())};

constexpr u32 kProcess = 0x1000;
constexpr u32 kOtherProcess = 0x1100;
constexpr u32 kTlsLock = 0x2000;
constexpr u32 kTlsTotal = 0x100;  // 64 slots, so the bounds can be tested
constexpr u32 kObjects = 0x400000;

std::vector<u32> g_threads;  // KTHREAD addresses, for the for_each_thread hook

struct TestThread {
    u32 pcr;
    u32 kthread;
    HostParker parker;
    Caller c;

    explicit TestThread(u32 index, u32 process = kProcess)
    {
        pcr = 0x10000 + index * 0x1000;
        kthread = pcr + 0x400;
        const u32 tls = 0x100000 + index * 0x1000;
        g_guest.store32(pcr + kPcrCurrentThread, kthread);
        g_guest.store8(pcr + kPcrCurrentIrql, 0);
        g_guest.store32(kthread + kThreadTlsAddress, tls);
        g_guest.store32(kthread + kThreadProcess, process);
        std::memset(g_guest.ptr(kthread + kThreadApcDisableCount), 0, 4);
        std::memset(g_guest.ptr(tls), 0xAB, 0x200);
        c.g = g_guest;
        c.pcr = pcr;
        c.parker = &parker;
        g_threads.push_back(kthread);
    }
};

u32 g_next_object = kObjects;
u32 new_guest(u32 size)
{
    const u32 a = g_next_object;
    g_next_object += (size + 15) & ~15u;
    std::memset(g_guest.ptr(a), 0, size);
    return a;
}

// A guest 64 bit tick count for a timeout.
u32 ticks(i64 value)
{
    const u32 p = new_guest(8);
    g_guest.store32(p, u32(u64(value) >> 32));
    g_guest.store32(p + 4, u32(u64(value)));
    return p;
}

u32 bytes_at(u32 addr)
{
    const u8 *p = g_guest.ptr(addr);
    return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | p[3];
}

long long ms_since(std::chrono::steady_clock::time_point t)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t).count();
}

std::vector<std::unique_ptr<TestThread>> g_pool;
TestThread &thread_n(u32 n)
{
    while (g_pool.size() <= n)
        g_pool.push_back(std::make_unique<TestThread>(u32(g_pool.size())));
    return *g_pool[n];
}

void test_timeout_conversion()
{
    CHECK(timeout_ticks_to_ms(0) == 0);
    CHECK(timeout_ticks_to_ms(-1) == 1);  // a wait never ends early
    CHECK(timeout_ticks_to_ms(-10000) == 1);
    CHECK(timeout_ticks_to_ms(-10001) == 2);
    CHECK(timeout_ticks_to_ms(-250000) == 25);
    CHECK(timeout_ticks_to_ms(i64(0x8000000000000000ull)) == 0xFFFFFFFE);
    // A time of day: what is left until then.
    CHECK(timeout_ticks_to_ms(5000000) == 0);
    CHECK(timeout_ticks_to_ms(5000000, 5000000) == 0);
    CHECK(timeout_ticks_to_ms(5000001, 5000000) == 1);
    CHECK(timeout_ticks_to_ms(5250000, 5000000) == 25);
    CHECK(timeout_ticks_to_ms(0x7FFFFFFFFFFFFFFF, 0) == 0xFFFFFFFE);
}

void test_critical_section_init()
{
    TestThread &t = thread_n(0);
    const u32 cs = new_guest(28);
    std::memset(g_guest.ptr(cs), 0x5A, 28);
    rtl_initialize_critical_section(t.c, cs);
    CHECK(g_guest.load8(cs) == 1);
    CHECK(g_guest.load8(cs + 1) == 0);
    CHECK(g_guest.load32(cs + 4) == 0);
    CHECK(bytes_at(cs + 0x10) == 0xFFFFFFFF);
    CHECK(g_guest.load32(cs + 0x14) == 0);
    CHECK(g_guest.load32(cs + 0x18) == 0);
    CHECK(g_guest.load32(cs + 8) == 0x5A5A5A5A);  // the wait list words are left alone, as ReXGlue does

    struct Case {
        u32 spin, stored;
    } cases[] = {{0, 0}, {1, 1}, {256, 1}, {257, 2}, {4000, 16}, {65280, 255}, {100000, 255}, {0xFFFFFF01, 0}};
    for (const auto &k : cases) {
        CHECK(rtl_initialize_critical_section_and_spin_count(t.c, cs, k.spin) == kStatusSuccess);
        CHECK(g_guest.load8(cs + 1) == k.stored);
    }
}

void test_critical_section_recursion()
{
    TestThread &t = thread_n(0);
    TestThread &u = thread_n(1);
    const u32 cs = new_guest(28);
    rtl_initialize_critical_section(t.c, cs);
    rtl_enter_critical_section(t.c, cs);
    CHECK(bytes_at(cs + 0x10) == 0);
    CHECK(g_guest.load32(cs + 0x14) == 1);
    CHECK(g_guest.load32(cs + 0x18) == t.kthread);
    rtl_enter_critical_section(t.c, cs);
    CHECK(bytes_at(cs + 0x10) == 1);  // the Xbox byte order: 00 00 00 01
    CHECK(g_guest.load32(cs + 0x14) == 2);
    CHECK(rtl_try_enter_critical_section(t.c, cs) == 1);
    CHECK(g_guest.load32(cs + 0x14) == 3);

    u32 other = 99;
    std::thread th([&] { other = rtl_try_enter_critical_section(u.c, cs); });
    th.join();
    CHECK(other == 0);

    rtl_leave_critical_section(t.c, cs);
    rtl_leave_critical_section(t.c, cs);
    CHECK(g_guest.load32(cs + 0x18) == t.kthread);
    rtl_leave_critical_section(t.c, cs);
    CHECK(bytes_at(cs + 0x10) == 0xFFFFFFFF);
    CHECK(g_guest.load32(cs + 0x14) == 0);
    CHECK(g_guest.load32(cs + 0x18) == 0);
    CHECK(g_guest.load32(cs + 8) != kOurSignature);  // never contended, so no wait object was made
}

void test_critical_section_contention(u32 spin)
{
    const u32 cs = new_guest(28);
    rtl_initialize_critical_section_and_spin_count(thread_n(0).c, cs, spin);
    constexpr int kThreads = 8;
    constexpr int kRounds = 20000;
    long long counter = 0;
    std::atomic<int> inside{0};
    std::atomic<bool> overlap{false};
    std::vector<std::thread> threads;
    for (int i = 0; i < kThreads; ++i) {
        TestThread &t = thread_n(u32(2 + i));
        threads.emplace_back([&] {
            for (int r = 0; r < kRounds; ++r) {
                rtl_enter_critical_section(t.c, cs);
                if (r % 7 == 0)
                    rtl_enter_critical_section(t.c, cs);
                if (inside.fetch_add(1) != 0)
                    overlap = true;
                ++counter;
                inside.fetch_sub(1);
                if (r % 7 == 0)
                    rtl_leave_critical_section(t.c, cs);
                rtl_leave_critical_section(t.c, cs);
            }
        });
    }
    for (auto &th : threads)
        th.join();
    CHECK(counter == (long long)kThreads * kRounds);
    CHECK(!overlap);
    CHECK(bytes_at(cs + 0x10) == 0xFFFFFFFF);
    CHECK(g_guest.load32(cs + 0x18) == 0);
    CHECK(g_guest.load32(cs + 4) == 0);  // no permit is left
}

// An owner that keeps the section for long: the others sleep, and each gets it once.
void test_critical_section_sleepers()
{
    TestThread &t = thread_n(0);
    const u32 cs = new_guest(28);
    rtl_initialize_critical_section_and_spin_count(t.c, cs, 1024);
    rtl_enter_critical_section(t.c, cs);
    std::atomic<int> got{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < 4; ++i) {
        TestThread &x = thread_n(u32(1 + i));
        threads.emplace_back([&] {
            rtl_enter_critical_section(x.c, cs);
            got++;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            rtl_leave_critical_section(x.c, cs);
        });
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(got == 0);
    CHECK(bytes_at(cs + 0x10) == 4);
    CHECK(rtl_try_enter_critical_section(thread_n(5).c, cs) == 0);
    rtl_leave_critical_section(t.c, cs);
    for (auto &th : threads)
        th.join();
    CHECK(got == 4);
    CHECK(bytes_at(cs + 0x10) == 0xFFFFFFFF);
    CHECK(g_guest.load32(cs + 4) == 0);

    // A wake with no permit behind it is not an owner's.
    rtl_enter_critical_section(t.c, cs);
    std::thread w([&] {
        rtl_enter_critical_section(thread_n(1).c, cs);
        got++;
        rtl_leave_critical_section(thread_n(1).c, cs);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    ke_set_event(t.c, cs, 0, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    CHECK(got == 4);
    rtl_leave_critical_section(t.c, cs);
    w.join();
    CHECK(got == 5);
}

void test_spin_locks_and_irql()
{
    TestThread &t = thread_n(0);
    const u32 lock = new_guest(4);
    g_guest.store8(t.pcr + kPcrCurrentIrql, 0);
    CHECK(kf_acquire_spin_lock(t.c, lock) == 0);
    CHECK(g_guest.load8(t.pcr + kPcrCurrentIrql) == 2);
    CHECK(bytes_at(lock) == t.pcr);  // the owner word holds the PCR address in the Xbox byte order
    kf_release_spin_lock(t.c, lock, 0);
    CHECK(bytes_at(lock) == 0);
    CHECK(g_guest.load8(t.pcr + kPcrCurrentIrql) == 0);

    // An old IRQL of DISPATCH or more is not restored.
    g_guest.store8(t.pcr + kPcrCurrentIrql, 2);
    CHECK(kf_acquire_spin_lock(t.c, lock) == 2);
    g_guest.store8(t.pcr + kPcrCurrentIrql, 5);
    kf_release_spin_lock(t.c, lock, 3);
    CHECK(g_guest.load8(t.pcr + kPcrCurrentIrql) == 5);

    g_guest.store8(t.pcr + kPcrCurrentIrql, 1);
    ke_acquire_spin_lock_at_raised_irql(t.c, lock);
    CHECK(g_guest.load8(t.pcr + kPcrCurrentIrql) == 1);
    CHECK(bytes_at(lock) == t.pcr);
    ke_release_spin_lock_from_raised_irql(t.c, lock);
    CHECK(bytes_at(lock) == 0);
    CHECK(g_guest.load8(t.pcr + kPcrCurrentIrql) == 1);

    CHECK(ke_raise_irql_to_dpc_level(t.c) == 1);
    CHECK(g_guest.load8(t.pcr + kPcrCurrentIrql) == 2);
    kf_lower_irql(t.c, 0x100 + 0);  // only the low byte is stored
    CHECK(g_guest.load8(t.pcr + kPcrCurrentIrql) == 0);

    // Contention.
    long long counter = 0;
    std::vector<std::thread> threads;
    for (int i = 0; i < 6; ++i) {
        TestThread &w = thread_n(u32(2 + i));
        threads.emplace_back([&] {
            for (int r = 0; r < 20000; ++r) {
                const u32 old = kf_acquire_spin_lock(w.c, lock);
                ++counter;
                kf_release_spin_lock(w.c, lock, old);
            }
        });
    }
    for (auto &th : threads)
        th.join();
    CHECK(counter == 6 * 20000);
}

void test_critical_region()
{
    TestThread &t = thread_n(0);
    ke_enter_critical_region(t.c);
    ke_enter_critical_region(t.c);
    i32 v;
    std::memcpy(&v, g_guest.ptr(t.kthread + kThreadApcDisableCount), 4);
    CHECK(v == -2);  // host order, as ReXGlue keeps it
    ke_leave_critical_region(t.c);
    ke_leave_critical_region(t.c);
    std::memcpy(&v, g_guest.ptr(t.kthread + kThreadApcDisableCount), 4);
    CHECK(v == 0);
}

void test_tls()
{
    TestThread &t = thread_n(0);
    TestThread &u = thread_n(1);
    TestThread other(40, kOtherProcess);
    for (u32 i = 0; i < 8; ++i)
        g_guest.store32(kProcess + kProcessTlsSlotBitmap + i * 4, 0);
    g_guest.store32(kProcess + kProcessTlsSlotBitmap + 0, 0xC0000000);  // slots 0 and 1 free
    g_guest.store32(kProcess + kProcessTlsSlotBitmap + 4 * 2, 0x00010000);  // slot 64 + 15 = 79 free

    CHECK(ke_tls_alloc(t.c) == 0);
    CHECK(g_guest.load32(kProcess + kProcessTlsSlotBitmap) == 0x40000000);
    CHECK(ke_tls_get_value(t.c, 0) == 0);  // the new slot is cleared for the caller
    CHECK(ke_tls_alloc(t.c) == 1);
    CHECK(ke_tls_alloc(t.c) == 79);         // beyond the TLS block: allocated, not cleared
    CHECK(ke_tls_alloc(t.c) == kTlsOutOfIndexes);
    CHECK(bytes_at(kTlsLock) == 0);
    CHECK(g_guest.load8(t.pcr + kPcrCurrentIrql) == 0);

    CHECK(ke_tls_set_value(t.c, 1, 0x12345678) == 1);
    CHECK(ke_tls_get_value(t.c, 1) == 0x12345678);
    CHECK(bytes_at(g_guest.load32(t.kthread + kThreadTlsAddress) + 4) == 0x12345678);
    CHECK(ke_tls_set_value(u.c, 1, 0x0BADF00D) == 1);
    CHECK(ke_tls_set_value(other.c, 1, 0x0D15EA5E) == 1);

    // Bounds: a slot past the block is refused both ways.
    CHECK(ke_tls_set_value(t.c, kTlsTotal / 4, 1) == 0);
    CHECK(ke_tls_set_value(t.c, kTlsTotal / 4 - 1, 0x77) == 1);
    CHECK(ke_tls_get_value(t.c, kTlsTotal / 4 - 1) == 0x77);
    g_guest.store32(g_guest.load32(t.kthread + kThreadTlsAddress) + kTlsTotal, 0x31415926);
    CHECK(ke_tls_get_value(t.c, kTlsTotal / 4) == 0);
    CHECK(ke_tls_get_value(t.c, 0x40000000) == 0);
    CHECK(ke_tls_set_value(t.c, 0x40000000, 1) == 0);

    // Free clears the slot in every thread of the same process, and only there.
    CHECK(ke_tls_free(t.c, 1) == 1);
    CHECK(ke_tls_get_value(t.c, 1) == 0);
    CHECK(ke_tls_get_value(u.c, 1) == 0);
    CHECK(ke_tls_get_value(other.c, 1) == 0x0D15EA5E);
    CHECK(g_guest.load32(kProcess + kProcessTlsSlotBitmap) == 0x40000000);
    CHECK(ke_tls_free(t.c, 1) == 1);  // already free: a warning, nothing changes
    CHECK(g_guest.load32(kProcess + kProcessTlsSlotBitmap) == 0x40000000);
    CHECK(ke_tls_free(t.c, 300) == 1);
    CHECK(ke_tls_free(t.c, kTlsOutOfIndexes) == 0);
    CHECK(ke_tls_alloc(t.c) == 1);
}

void test_guest_events()
{
    TestThread &t = thread_n(0);
    TestThread &u = thread_n(1);

    // A header the game set up in its data (no KeInitializeEvent): a signalled notification event.
    const u32 ev = new_guest(16);
    g_guest.store8(ev, kTypeEventNotification);
    g_guest.store32(ev + 4, 1);
    auto a = ke_wait_for_single_object(t.c, ev, 3, 1, 0, 0);
    CHECK(!a.forward && a.value == kStatusSuccess);
    CHECK(g_guest.load32(ev + 8) == kOurSignature);
    a = ke_wait_for_single_object(t.c, ev, 3, 1, 0, ticks(0));
    CHECK(a.value == kStatusSuccess);  // manual reset: still signalled
    a = ke_reset_event(t.c, ev);
    CHECK(!a.forward && a.value == 1);
    CHECK(g_guest.load32(ev + 4) == 1);  // the guest signal state is not written after the first use
    a = ke_wait_for_single_object(t.c, ev, 3, 1, 0, ticks(0));
    CHECK(a.value == kStatusTimeout);

    // Auto reset: one set releases one waiter.
    const u32 ae = new_guest(16);
    g_guest.store8(ae, kTypeEventSynchronization);
    std::atomic<int> released{0};
    std::thread w1([&] {
        if (ke_wait_for_single_object(u.c, ae, 3, 1, 0, ticks(-2000000)).value == kStatusSuccess)
            released++;
    });
    TestThread &v = thread_n(2);
    std::thread w2([&] {
        if (ke_wait_for_single_object(v.c, ae, 3, 1, 0, ticks(-2000000)).value == kStatusSuccess)
            released++;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    a = ke_set_event(t.c, ae, 1, 0);
    CHECK(!a.forward && a.value == 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(released == 1);
    ke_set_event(t.c, ae, 1, 0);
    w1.join();
    w2.join();
    CHECK(released == 2);
    CHECK(ke_wait_for_single_object(t.c, ae, 3, 1, 0, ticks(0)).value == kStatusTimeout);

    // Manual reset: one set releases every waiter.
    const u32 me = new_guest(16);
    g_guest.store8(me, kTypeEventNotification);
    released = 0;
    std::vector<std::thread> ws;
    for (int i = 0; i < 4; ++i) {
        TestThread &x = thread_n(u32(3 + i));
        ws.emplace_back([&] {
            if (ke_wait_for_single_object(x.c, me, 3, 1, 0, 0).value == kStatusSuccess)
                released++;
        });
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    ke_set_event(t.c, me, 0, 0);
    for (auto &th : ws)
        th.join();
    CHECK(released == 4);

    // Types we do not own are not answered.
    const u32 thr = new_guest(16);
    g_guest.store8(thr, 6);
    CHECK(ke_wait_for_single_object(t.c, thr, 3, 1, 0, 0).forward);
    CHECK(ke_set_event(t.c, thr, 0, 0).forward);
    CHECK(g_guest.load32(thr + 8) == 0);
}

void test_timeouts_and_alerts()
{
    TestThread &t = thread_n(0);
    const u32 ev = new_guest(16);
    g_guest.store8(ev, kTypeEventSynchronization);

    auto start = std::chrono::steady_clock::now();
    CHECK(ke_wait_for_single_object(t.c, ev, 3, 1, 0, ticks(-300000)).value == kStatusTimeout);
    CHECK(ms_since(start) >= 29);
    start = std::chrono::steady_clock::now();
    CHECK(ke_wait_for_single_object(t.c, ev, 3, 1, 0, ticks(100000000)).value == kStatusTimeout);  // a time long ago
    CHECK(ms_since(start) < 5000);

    // An alert ends an alertable wait with USER_APC; a wait that is not alertable keeps waiting.
    std::thread alerter([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        t.parker.alert();
    });
    start = std::chrono::steady_clock::now();
    CHECK(ke_wait_for_single_object(t.c, ev, 3, 1, 1, ticks(-20000000)).value == kStatusUserApc);
    CHECK(ms_since(start) < 1000);
    alerter.join();

    std::thread alerter2([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        t.parker.alert();
    });
    start = std::chrono::steady_clock::now();
    CHECK(ke_wait_for_single_object(t.c, ev, 3, 1, 0, ticks(-600000)).value == kStatusTimeout);
    CHECK(ms_since(start) >= 59);
    alerter2.join();
    // The alert is still pending: the next alertable wait sees it at once, even with a zero timeout.
    CHECK(ke_wait_for_single_object(t.c, ev, 3, 1, 1, ticks(0)).value == kStatusUserApc);
    // A signalled object wins over a pending alert.
    t.parker.alert();
    ke_set_event(t.c, ev, 0, 0);
    CHECK(ke_wait_for_single_object(t.c, ev, 3, 1, 1, 0).value == kStatusSuccess);
    CHECK(ke_wait_for_single_object(t.c, ev, 3, 1, 1, ticks(0)).value == kStatusUserApc);
}

void test_guest_semaphores()
{
    TestThread &t = thread_n(0);
    TestThread &u = thread_n(1);
    const u32 sem = new_guest(20);
    ke_initialize_semaphore(t.c, sem, 2, 3);
    CHECK(g_guest.load8(sem) == 5);
    CHECK(g_guest.load32(sem + 4) == 2);
    CHECK(g_guest.load32(sem + 0x10) == 3);
    CHECK(g_guest.load32(sem + 8) == kOurSignature);
    CHECK(ke_wait_for_single_object(t.c, sem, 3, 1, 0, ticks(0)).value == kStatusSuccess);
    CHECK(ke_wait_for_single_object(t.c, sem, 3, 1, 0, ticks(0)).value == kStatusSuccess);
    CHECK(ke_wait_for_single_object(t.c, sem, 3, 1, 0, ticks(0)).value == kStatusTimeout);
    auto a = ke_release_semaphore(t.c, sem, 1, 2, 0);
    CHECK(!a.forward && a.value == 0);
    a = ke_release_semaphore(t.c, sem, 1, 1, 0);
    CHECK(a.value == 2);
    a = ke_release_semaphore(t.c, sem, 1, 1, 0);  // past the limit: fails, previous 0, count kept
    CHECK(a.value == 0);
    // Initializing again makes a new semaphore. Its count is at most the limit, and the limit at least 1.
    const auto count = [&] {
        u32 n = 0;
        while (n < 100 && ke_wait_for_single_object(t.c, sem, 3, 1, 0, ticks(0)).value == kStatusSuccess)
            ++n;
        return n;
    };
    ke_initialize_semaphore(t.c, sem, 1, 3);
    CHECK(count() == 1);
    ke_initialize_semaphore(t.c, sem, 0, 3);
    CHECK(count() == 0);
    ke_initialize_semaphore(t.c, sem, 9, 4);
    CHECK(count() == 4);
    ke_initialize_semaphore(t.c, sem, 0xFFFFFFFF, 0);
    CHECK(count() == 1);

    // Who waits on the old one does not get the new one's count.
    ke_initialize_semaphore(t.c, sem, 0, 3);
    u32 old_status = 1;
    std::thread old_waiter(
        [&] { old_status = ke_wait_for_single_object(u.c, sem, 3, 1, 0, ticks(-1500000)).value; });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    ke_initialize_semaphore(t.c, sem, 2, 3);
    old_waiter.join();
    CHECK(old_status == kStatusTimeout);
    CHECK(count() == 2);

    // The same place as another kind of object, with our mark still in it: a section's event.
    rtl_initialize_critical_section(t.c, sem);
    CHECK(g_guest.load32(sem + 8) == kOurSignature);
    CHECK(ke_wait_for_single_object(t.c, sem, 3, 1, 0, ticks(0)).value == kStatusTimeout);
    CHECK(ke_set_event(t.c, sem, 0, 0).value == 1);
    CHECK(count() == 1);

    // The game sets a header up by itself again and again: the table does not grow.
    const u32 again = new_guest(16);
    u32 highest = 0;
    for (u32 i = 0; i < 20000; ++i) {
        g_guest.store8(again, kTypeEventNotification);
        g_guest.store32(again + 4, i & 1);
        g_guest.store32(again + 8, again + 8);
        g_guest.store32(again + 12, again + 8);
        const u32 want = (i & 1) ? kStatusSuccess : kStatusTimeout;
        if (ke_wait_for_single_object(t.c, again, 3, 1, 0, ticks(0)).value != want)
            highest = 0xFFFFFFFF;
        else if (g_guest.load32(again + 12) > highest)
            highest = g_guest.load32(again + 12);
    }
    CHECK(highest < 200);
    ke_initialize_semaphore(t.c, sem, 0, 3);

    // A release wakes a waiter on another thread.
    u32 status = 1;
    std::thread w([&] { status = ke_wait_for_single_object(u.c, sem, 3, 1, 0, 0).value; });
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    ke_release_semaphore(t.c, sem, 1, 1, 0);
    w.join();
    CHECK(status == kStatusSuccess);

    const u32 other = new_guest(20);
    g_guest.store8(other, 6);
    CHECK(ke_release_semaphore(t.c, other, 1, 1, 0).forward);
}

void test_wait_multiple()
{
    TestThread &t = thread_n(0);
    TestThread &u = thread_n(1);
    const u32 e0 = new_guest(16), e1 = new_guest(16), list = new_guest(8);
    g_guest.store8(e0, kTypeEventSynchronization);
    g_guest.store8(e1, kTypeEventSynchronization);
    g_guest.store32(list, e0);
    g_guest.store32(list + 4, e1);

    // Wait for any (wait_type 1): the index of the signalled object.
    ke_set_event(t.c, e1, 0, 0);
    auto a = ke_wait_for_multiple_objects(t.c, 2, list, 1, 3, 1, 0, 0, 0);
    CHECK(!a.forward && a.value == 1);
    a = ke_wait_for_multiple_objects(t.c, 2, list, 1, 3, 1, 0, ticks(0), 0);
    CHECK(a.value == kStatusTimeout);

    // Wait for all (wait_type 0): only when both are set, and both are consumed together.
    ke_set_event(t.c, e0, 0, 0);
    a = ke_wait_for_multiple_objects(t.c, 2, list, 0, 3, 1, 0, ticks(0), 0);
    CHECK(a.value == kStatusTimeout);
    CHECK(ke_wait_for_single_object(t.c, e0, 3, 1, 0, ticks(0)).value == kStatusSuccess);  // e0 was kept
    u32 status = 1;
    std::thread w([&] { status = ke_wait_for_multiple_objects(u.c, 2, list, 0, 3, 1, 0, 0, 0).value; });
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    ke_set_event(t.c, e0, 0, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    CHECK(status == 1);
    ke_set_event(t.c, e1, 0, 0);
    w.join();
    CHECK(status == kStatusSuccess);
    CHECK(ke_wait_for_single_object(t.c, e0, 3, 1, 0, ticks(0)).value == kStatusTimeout);
    CHECK(ke_wait_for_single_object(t.c, e1, 3, 1, 0, ticks(0)).value == kStatusTimeout);

    // One object that is not ours: the whole wait is not answered.
    const u32 thread = new_guest(16);
    g_guest.store8(thread, 6);
    g_guest.store32(list + 4, thread);
    CHECK(ke_wait_for_multiple_objects(t.c, 2, list, 1, 3, 1, 0, 0, 0).forward);
}

void test_handles()
{
    TestThread &t = thread_n(0);
    TestThread &u = thread_n(1);
    const u32 hp = new_guest(4), prev = new_guest(4);

    CHECK(nt_create_event(t.c, hp, 0, 0, 0) == kStatusSuccess);
    const u32 manual = g_guest.load32(hp);
    CHECK(is_our_handle(manual));
    CHECK(nt_create_event(t.c, hp, 0, 1, 1) == kStatusSuccess);
    const u32 autoev = g_guest.load32(hp);
    CHECK(autoev != manual && is_our_handle(autoev));

    g_guest.store32(prev, 7);
    auto a = nt_set_event(t.c, manual, prev);
    CHECK(!a.forward && a.value == kStatusSuccess && g_guest.load32(prev) == 1);
    CHECK(nt_wait_for_single_object_ex(t.c, manual, 1, 0, ticks(0)).value == kStatusSuccess);
    CHECK(nt_wait_for_single_object_ex(t.c, manual, 1, 0, ticks(0)).value == kStatusSuccess);
    CHECK(nt_clear_event(t.c, manual).value == kStatusSuccess);
    CHECK(nt_wait_for_single_object_ex(t.c, manual, 1, 0, ticks(0)).value == kStatusTimeout);
    CHECK(nt_wait_for_single_object_ex(t.c, autoev, 1, 0, ticks(0)).value == kStatusSuccess);  // initial state
    CHECK(nt_wait_for_single_object_ex(t.c, autoev, 1, 0, ticks(0)).value == kStatusTimeout);

    // Handles outside our range go to ReXGlue unchanged.
    CHECK(nt_set_event(t.c, 0xF8000004, prev).forward);
    CHECK(nt_wait_for_single_object_ex(t.c, 0xF8000010, 1, 0, 0).forward);
    CHECK(nt_clear_event(t.c, 0xFFFFFFFE).forward);
    CHECK(nt_close(0xF8000004).forward);

    // Names, compared without case. With OBJ_OPENIF a create call opens the object of that name: a handle of its own to
    // the same object. An object of another kind is a mismatch, and without the flag the name is taken.
    const u32 str = new_guest(8), text = new_guest(8), attr = new_guest(12);
    std::memcpy(g_guest.ptr(text), "BfEvent", 7);
    g_guest.store32(str, 0x00070008);
    g_guest.store32(str + 4, text);
    g_guest.store32(attr + 4, str);
    g_guest.store32(attr + 8, kObjectOpenIf | 0x40);
    CHECK(nt_create_event(t.c, hp, attr, 0, 0) == kStatusSuccess);
    const u32 named = g_guest.load32(hp);
    std::memcpy(g_guest.ptr(text), "bFeVENT", 7);
    CHECK(nt_create_event(t.c, hp, attr, 1, 1) == kStatusObjectNameExists);
    const u32 opened = g_guest.load32(hp);
    CHECK(opened != named && is_our_handle(opened));
    CHECK(nt_create_event(t.c, 0, attr, 1, 1) == kStatusObjectNameExists);
    CHECK(nt_set_event(t.c, named, 0).value == kStatusSuccess);
    CHECK(nt_wait_for_single_object_ex(t.c, opened, 1, 0, ticks(0)).value == kStatusSuccess);  // the same object
    CHECK(nt_create_semaphore(t.c, hp, attr, 0, 1) == kStatusObjectTypeMismatch);
    CHECK(g_guest.load32(hp) == 0);
    g_guest.store32(attr + 8, 0x40);
    g_guest.store32(hp, 0x55);
    CHECK(nt_create_event(t.c, hp, attr, 1, 1) == kStatusObjectNameCollision);
    CHECK(g_guest.load32(hp) == 0);
    CHECK(nt_create_mutant(t.c, hp, attr, 0) == kStatusObjectNameCollision);

    // Each handle closes by itself. The object and its name go with the last one.
    CHECK(nt_close(named).value == kStatusSuccess);
    CHECK(nt_set_event(t.c, named, 0).value == kStatusInvalidHandle);
    CHECK(nt_close(named).value == kStatusInvalidHandle);
    CHECK(nt_set_event(t.c, opened, 0).value == kStatusSuccess);
    CHECK(nt_create_event(t.c, hp, attr, 1, 1) == kStatusObjectNameCollision);
    CHECK(nt_close(opened).value == kStatusSuccess);
    CHECK(nt_set_event(t.c, opened, 0).value == kStatusInvalidHandle);
    CHECK(nt_create_semaphore(t.c, hp, attr, 0, 1) == kStatusSuccess);
    CHECK(nt_close(g_guest.load32(hp)).value == kStatusSuccess);

    // A duplicate, and what a close says about the object.
    Dispatcher &d = dispatcher();
    CHECK(nt_create_event(t.c, hp, 0, 0, 0) == kStatusSuccess);
    const u32 first = g_guest.load32(hp);
    const u32 second = d.duplicate_handle(first);
    CHECK(second && second != first && d.lookup_handle(second) == d.lookup_handle(first));
    CHECK(d.duplicate_handle(0xF8000004) == 0 && d.duplicate_handle(kHandleBase + 0xFFF0) == 0);
    const Object *object = d.lookup_handle(first), *ended = object;
    CHECK(d.close_handle(first, &ended) == kStatusSuccess && ended == nullptr);
    CHECK(nt_set_event(t.c, second, 0).value == kStatusSuccess);
    CHECK(d.close_handle(second, &ended) == kStatusSuccess && ended == object);
    CHECK(d.close_handle(second, &ended) == kStatusInvalidHandle && ended == nullptr);

    // Semaphores.
    g_guest.store32(hp, 0x55);
    CHECK(nt_create_semaphore(t.c, hp, 0, 2, 1) == kStatusInvalidParameter);
    CHECK(g_guest.load32(hp) == 0);
    CHECK(nt_create_semaphore(t.c, hp, 0, 0, 0) == kStatusInvalidParameter);
    CHECK(nt_create_semaphore(t.c, hp, 0, 0xFFFFFFFF, 4) == kStatusInvalidParameter);
    CHECK(nt_create_semaphore(t.c, hp, 0, 1, 2) == kStatusSuccess);
    const u32 sem = g_guest.load32(hp);
    g_guest.store32(prev, 9);
    CHECK(nt_release_semaphore(t.c, sem, 1, prev).value == kStatusSuccess && g_guest.load32(prev) == 1);
    g_guest.store32(prev, 9);
    CHECK(nt_release_semaphore(t.c, sem, 1, prev).value == kStatusSemaphoreLimitExceeded);
    CHECK(g_guest.load32(prev) == 0);
    CHECK(nt_release_semaphore(t.c, sem, 0, 0).value == kStatusSemaphoreLimitExceeded);
    CHECK(nt_release_semaphore(t.c, manual, 1, prev).value == kStatusInvalidHandle);
    CHECK(nt_wait_for_single_object_ex(t.c, sem, 1, 0, ticks(0)).value == kStatusSuccess);
    CHECK(nt_wait_for_single_object_ex(t.c, sem, 1, 0, ticks(0)).value == kStatusSuccess);
    CHECK(nt_wait_for_single_object_ex(t.c, sem, 1, 0, ticks(0)).value == kStatusTimeout);

    // Mutants: owned with recursion; another thread cannot release it and waits until it is free.
    CHECK(nt_create_mutant(t.c, hp, 0, 1) == kStatusSuccess);
    const u32 mutant = g_guest.load32(hp);
    CHECK(nt_wait_for_single_object_ex(t.c, mutant, 1, 0, ticks(0)).value == kStatusSuccess);
    u32 other_release = 0, other_wait = 1;
    std::thread w([&] {
        other_release = nt_release_mutant(u.c, mutant, 0).value;
        other_wait = nt_wait_for_single_object_ex(u.c, mutant, 1, 0, ticks(-20000000)).value;
        nt_release_mutant(u.c, mutant, 0);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    CHECK(nt_release_mutant(t.c, mutant, 0).value == kStatusSuccess);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    CHECK(other_wait == 1);  // one level of recursion is left
    CHECK(nt_release_mutant(t.c, mutant, 0).value == kStatusSuccess);
    w.join();
    CHECK(other_release == kStatusMutantNotOwned);
    CHECK(other_wait == kStatusSuccess);
    CHECK(nt_release_mutant(t.c, mutant, 0).value == kStatusMutantNotOwned);
    CHECK(nt_create_mutant(t.c, hp, 0, 0) == kStatusSuccess);
    CHECK(nt_release_mutant(t.c, g_guest.load32(hp), 0).value == kStatusMutantNotOwned);

    // Waits on many handles.
    const u32 list = new_guest(8);
    nt_create_event(t.c, hp, 0, 1, 0);
    const u32 h0 = g_guest.load32(hp);
    nt_create_event(t.c, hp, 0, 1, 0);
    const u32 h1 = g_guest.load32(hp);
    g_guest.store32(list, h0);
    g_guest.store32(list + 4, h1);
    nt_set_event(t.c, h1, 0);
    CHECK(nt_wait_for_multiple_objects_ex(t.c, 2, list, 1, 1, 0, 0).value == 1);
    CHECK(nt_wait_for_multiple_objects_ex(t.c, 2, list, 0, 1, 0, ticks(0)).value == kStatusTimeout);
    nt_set_event(t.c, h0, 0);
    nt_set_event(t.c, h1, 0);
    CHECK(nt_wait_for_multiple_objects_ex(t.c, 2, list, 0, 1, 0, 0).value == kStatusSuccess);
    g_guest.store32(list + 4, 0xF8000004);
    CHECK(nt_wait_for_multiple_objects_ex(t.c, 2, list, 1, 1, 0, 0).forward);
}

void test_many_waiters_stress()
{
    // Producers release a semaphore, consumers wait on it with short timeouts: every unit is taken once.
    TestThread &t = thread_n(0);
    const u32 hp = new_guest(4);
    nt_create_semaphore(t.c, hp, 0, 0, 1000000);
    const u32 sem = g_guest.load32(hp);
    constexpr int kUnits = 40000;
    std::atomic<int> taken{0};
    std::atomic<bool> stop{false};
    std::vector<std::thread> consumers;
    const u32 to = ticks(-10000);
    for (int i = 0; i < 6; ++i) {
        TestThread &c = thread_n(u32(10 + i));
        consumers.emplace_back([&] {
            while (!stop) {
                if (nt_wait_for_single_object_ex(c.c, sem, 1, 0, to).value == kStatusSuccess)
                    taken++;
            }
        });
    }
    std::vector<std::thread> producers;
    for (int i = 0; i < 4; ++i) {
        TestThread &p = thread_n(u32(20 + i));
        producers.emplace_back([&] {
            for (int k = 0; k < kUnits / 4; ++k)
                nt_release_semaphore(p.c, sem, 1, 0);
        });
    }
    for (auto &th : producers)
        th.join();
    auto start = std::chrono::steady_clock::now();
    while (taken < kUnits && ms_since(start) < 20000)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    stop = true;
    for (auto &th : consumers)
        th.join();
    CHECK(taken == kUnits);
    CHECK(nt_wait_for_single_object_ex(t.c, sem, 1, 0, ticks(0)).value == kStatusTimeout);
}

// The game's job threads (sub_826070B8): who posts work sets the event of every job thread, asleep or not. A set of an
// event that is set already takes no lock, so what was posted before it must still be seen by the thread that takes the
// event. Each poster writes its own box and waits for the answer: a wake that is lost, or a box that is seen too late, is
// a thread asleep over work.
void test_no_wake_is_lost()
{
    constexpr int kWorkers = 4, kPosters = 3, kPosts = 60000;
    struct alignas(64) Box {
        std::atomic<u32> posted{0}, seen{0};
    };
    static Box box[kPosters][kWorkers];
    TestThread &t = thread_n(0);
    const u32 hp = new_guest(4);
    u32 event[kWorkers];
    for (u32 &e : event) {
        nt_create_event(t.c, hp, 0, 1, 0);
        e = g_guest.load32(hp);
    }
    std::atomic<bool> stop{false};
    std::atomic<int> lost{0}, waits{0};
    std::vector<std::thread> workers, posters;
    for (int i = 0; i < kWorkers; ++i) {
        TestThread &w = thread_n(u32(30 + i));
        workers.emplace_back([&, i] {
            while (!stop) {
                nt_wait_for_single_object_ex(w.c, event[i], 1, 0, 0);
                waits++;
                for (int p = 0; p < kPosters; ++p)
                    box[p][i].seen.store(box[p][i].posted.load(std::memory_order_relaxed), std::memory_order_relaxed);
            }
        });
    }
    for (int p = 0; p < kPosters; ++p) {
        TestThread &c = thread_n(u32(40 + p));
        posters.emplace_back([&, p] {
            for (u32 n = 1; n <= kPosts && !lost; ++n) {
                for (int i = 0; i < kWorkers; ++i) {
                    box[p][i].posted.store(n, std::memory_order_relaxed);
                    nt_set_event(c.c, event[i], 0);
                }
                // Now and then until every worker has answered, so that they fall asleep in between.
                if (n % 16)
                    continue;
                const auto start = std::chrono::steady_clock::now();
                for (int i = 0; i < kWorkers; ++i) {
                    while (box[p][i].seen.load(std::memory_order_relaxed) != n && !lost) {
                        if (ms_since(start) > 5000)
                            lost++;
                        std::this_thread::yield();
                    }
                }
            }
        });
    }
    for (auto &th : posters)
        th.join();
    stop = true;
    for (u32 e : event)
        nt_set_event(t.c, e, 0);
    for (auto &th : workers)
        th.join();
    CHECK(lost == 0);
    CHECK(waits > 0);
    for (u32 e : event)
        nt_close(e);
}

// Waits that end by time at the moment somebody sets the event: each set gives one wait, whoever takes it.
void test_time_against_set()
{
    TestThread &t = thread_n(0);
    const u32 hp = new_guest(4);
    nt_create_event(t.c, hp, 0, 1, 0);
    const u32 event = g_guest.load32(hp);
    constexpr int kSets = 4000;
    std::atomic<int> taken{0}, ended{0};
    std::vector<std::thread> waiters;
    const u32 to = ticks(-10000);  // 1 ms
    for (int i = 0; i < 3; ++i) {
        TestThread &w = thread_n(u32(50 + i));
        waiters.emplace_back([&] {
            while (taken < kSets) {
                const u32 r = nt_wait_for_single_object_ex(w.c, event, 1, 0, to).value;
                if (r == kStatusSuccess)
                    taken++;
                else if (r == kStatusTimeout)
                    ended++;
            }
        });
    }
    int late = 0;
    for (int n = 1; n <= kSets && !late; ++n) {
        nt_set_event(t.c, event, 0);
        const auto start = std::chrono::steady_clock::now();
        while (taken < n && !late) {
            if (ms_since(start) > 5000)
                late = n;
            std::this_thread::yield();
        }
        if (n % 4 == 0)
            std::this_thread::sleep_for(std::chrono::microseconds(900));
    }
    if (late)
        taken = kSets;
    for (auto &th : waiters)
        th.join();
    CHECK(late == 0);
    CHECK(taken == kSets);
    nt_close(event);
}

// Handles are looked up without the lock while others make and close some.
void test_handles_while_others_close()
{
    std::atomic<bool> stop{false};
    std::atomic<int> wrong{0};
    std::vector<std::thread> makers;
    TestThread &t = thread_n(0);
    const u32 hp = new_guest(4);
    nt_create_event(t.c, hp, 0, 0, 1);
    const u32 kept = g_guest.load32(hp);
    for (int i = 0; i < 3; ++i) {
        TestThread &m = thread_n(u32(60 + i));
        const u32 p = new_guest(4);
        makers.emplace_back([&, p] {
            std::vector<u32> open;
            for (int n = 0; n < 30000; ++n) {
                nt_create_event(m.c, p, 0, u32(n & 1), 0);
                open.push_back(g_guest.load32(p));
                if (nt_set_event(m.c, open.back(), 0).value != kStatusSuccess)
                    wrong++;
                if (open.size() > 40) {
                    if (nt_close(open.front()).value != kStatusSuccess)
                        wrong++;
                    open.erase(open.begin());
                }
            }
            for (u32 h : open)
                nt_close(h);
        });
    }
    TestThread &l = thread_n(63);
    const u32 at_once = ticks(0);
    std::atomic<u32> found{0};
    std::thread looker([&] {
        for (u32 n = 0; !stop; ++n) {
            if (nt_wait_for_single_object_ex(l.c, kept, 1, 0, at_once).value != kStatusSuccess)
                wrong++;
            // Somebody's, or nobody's. Only looked up: who closes a handle may not use its object.
            if (dispatcher().lookup_handle(kept + (n % 200) * 4))
                found++;
        }
    });
    for (auto &th : makers)
        th.join();
    stop = true;
    looker.join();
    CHECK(wrong == 0);
    CHECK(found > 0);
    CHECK(dispatcher().lookup_handle(kHandleLimit - 4) == nullptr);
    CHECK(dispatcher().lookup_handle(kHandleLimit) == nullptr);
    CHECK(dispatcher().lookup_handle(kHandleBase + 1) == nullptr);
    nt_close(kept);
}

// What a set costs: of an event that is set, alone and from five threads at once, and with a thread asleep on it.
void time_sets()
{
    TestThread &t = thread_n(0);
    const u32 hp = new_guest(4);
    nt_create_event(t.c, hp, 0, 1, 1);
    const u32 event = g_guest.load32(hp);
    constexpr int kTimes = 2000000;
    const auto one = [&](TestThread &c) {
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < kTimes; ++i)
            nt_set_event(c.c, event, 0);
        return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / kTimes;
    };
    const double alone = one(t);
    std::vector<std::thread> threads;
    std::vector<double> each(5);
    for (int i = 0; i < 5; ++i)
        threads.emplace_back([&, i, c = &thread_n(u32(70 + i))] { each[std::size_t(i)] = one(*c); });
    for (auto &th : threads)
        th.join();
    std::printf("a set of an event that is set: %.0f ns alone, %.0f ns from five threads at once\n", alone, each[0]);
    nt_close(event);
}

}  // namespace

int main()
{
    Hooks &h = hooks();
    h.tls_slot_count = kTlsTotal / 4;
    h.tls_lock = kTlsLock;
    h.for_each_thread = [](void (*fn)(u32, void *), void *ctx) {
        for (u32 k : g_threads)
            fn(k, ctx);
    };
    test_timeout_conversion();
    test_critical_section_init();
    test_critical_section_recursion();
    test_critical_section_contention(0);
    test_critical_section_contention(4000);
    test_critical_section_sleepers();
    test_spin_locks_and_irql();
    test_critical_region();
    test_tls();
    test_guest_events();
    test_timeouts_and_alerts();
    test_guest_semaphores();
    test_wait_multiple();
    test_handles();
    test_many_waiters_stress();
    test_no_wake_is_lost();
    test_time_against_set();
    test_handles_while_others_close();
    time_sets();
    std::printf("%s: %d checks, %d failed\n", g_failures ? "FAILED" : "PASSED", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
