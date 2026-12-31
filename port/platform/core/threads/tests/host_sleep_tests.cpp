// Host tests of the host sleep of SDK 0.12 (task T-0251, host_sleep.cpp), on the real clock. The bounds are wide
// on purpose: the PC runs other tests at the same time, so only "not shorter" and "not very much longer" are
// checked. Build and run: tests/run.sh (Linux) or tests/run.ps1 (Windows).

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>

#include "../host_sleep.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

using bf::platform::threads::host_sleep_for_us;
using bf::platform::threads::host_sleep_timer_fallbacks;
using Clock = std::chrono::steady_clock;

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

std::int64_t elapsed_us(Clock::time_point t0)
{
    return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - t0).count();
}

void test_sleep()
{
    // Never shorter than asked, whatever the timer does (the spin covers an early end).
    for (std::uint64_t us : {1ull, 100ull, 1000ull, 1500ull, 2000ull, 15000ull}) {
        for (int i = 0; i < 5; ++i) {
            const auto t0 = Clock::now();
            host_sleep_for_us(us);
            const std::int64_t took = elapsed_us(t0);
            CHECK(took >= std::int64_t(us));
            CHECK(took < std::int64_t(us) + 200000);  // not stuck: a wide bound for a busy PC
        }
    }
    // 0 is a yield (Windows) or an empty nanosleep (Linux): it returns at once.
    const auto t0 = Clock::now();
    host_sleep_for_us(0);
    CHECK(elapsed_us(t0) < 200000);
    // The median of 1 ms sleeps, printed only. On Windows the high resolution timer keeps it near 1 ms on a quiet
    // PC (1.03 ms seen), where a plain Sleep(1) on the default timer period takes up to 15.6 ms. It is not checked:
    // with the CPU at 100% (games and Level 1 tests) medians of 5 to 31 ms were seen. That the timer is used is
    // checked below instead.
    std::int64_t took[21];
    for (auto &t : took) {
        const auto s = Clock::now();
        host_sleep_for_us(1000);
        t = elapsed_us(s);
    }
    for (int i = 0; i < 21; ++i)
        for (int j = i + 1; j < 21; ++j)
            if (took[j] < took[i]) {
                const std::int64_t x = took[i];
                took[i] = took[j];
                took[j] = x;
            }
    std::printf("host sleep of 1000 us: median %lld us, shortest %lld us, longest %lld us\n",
                static_cast<long long>(took[10]), static_cast<long long>(took[0]), static_cast<long long>(took[20]));
    // The high resolution timer was made and used every time (Windows 10 1803 and later).
    CHECK(host_sleep_timer_fallbacks() == 0);
}

#if defined(_WIN32)
void CALLBACK nothing(ULONG_PTR) {}

void test_alertable()
{
    using bf::platform::threads::host_alertable_sleep_for_us;
    // Not alerted: the whole time, and false.
    auto t0 = Clock::now();
    CHECK(!host_alertable_sleep_for_us(3000));
    CHECK(elapsed_us(t0) >= 3000);
    // 0: SleepEx(0, TRUE), false with nothing queued.
    CHECK(!host_alertable_sleep_for_us(0));
    // A host APC queued before: the sleep ends at once with true, and the APC ran.
    CHECK(QueueUserAPC(nothing, GetCurrentThread(), 0) != 0);
    t0 = Clock::now();
    CHECK(host_alertable_sleep_for_us(2000000));
    CHECK(elapsed_us(t0) < 1000000);
    CHECK(QueueUserAPC(nothing, GetCurrentThread(), 0) != 0);
    CHECK(host_alertable_sleep_for_us(0));
    // A host APC queued by another thread during a long sleep ends it early.
    HANDLE self = nullptr;
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &self, 0, FALSE,
                    DUPLICATE_SAME_ACCESS);
    std::atomic<bool> queued{false};
    std::thread other([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        queued = QueueUserAPC(nothing, self, 0) != 0;
    });
    t0 = Clock::now();
    const bool alerted = host_alertable_sleep_for_us(5000000);
    const std::int64_t took = elapsed_us(t0);
    other.join();
    CloseHandle(self);
    CHECK(queued.load());
    CHECK(alerted);
    CHECK(took >= 40000);
    CHECK(took < 4000000);
    CHECK(host_sleep_timer_fallbacks() == 0);
}
#endif

}  // namespace

int main()
{
    test_sleep();
#if defined(_WIN32)
    test_alertable();
#endif
    std::printf("host sleep tests: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
