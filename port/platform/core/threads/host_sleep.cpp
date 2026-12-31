// Platform core, threads group (task T-0251): the host sleep of SDK 0.12. host_sleep.h says what it does.

#include "host_sleep.h"

#include <atomic>
#include <chrono>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <ctime>
#include <utility>
#endif

namespace bf::platform::threads {

namespace {

std::atomic<std::uint64_t> g_fallbacks{0};

#if defined(_WIN32)

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

// One timer for each thread, made at its first sleep, as SDK 0.12's thread_local SleepTimer.
struct SleepTimer {
    SleepTimer()
        : handle(CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS))
    {
    }
    ~SleepTimer()
    {
        if (handle)
            CloseHandle(handle);
    }
    SleepTimer(const SleepTimer &) = delete;
    SleepTimer &operator=(const SleepTimer &) = delete;
    HANDLE handle;
};

enum class TimerWait { kFailed, kElapsed, kAlerted };

TimerWait fail()
{
    g_fallbacks.fetch_add(1, std::memory_order_relaxed);
    return TimerWait::kFailed;
}

TimerWait wait_on_timer(std::uint64_t us, bool alertable)
{
    thread_local SleepTimer timer;
    if (!timer.handle)
        return fail();
    LARGE_INTEGER due;
    due.QuadPart = -static_cast<LONGLONG>(us) * 10;
    if (!SetWaitableTimer(timer.handle, &due, 0, nullptr, nullptr, FALSE))
        return fail();
    switch (WaitForSingleObjectEx(timer.handle, INFINITE, alertable ? TRUE : FALSE)) {
    case WAIT_OBJECT_0:
        return TimerWait::kElapsed;
    case WAIT_IO_COMPLETION:
        return TimerWait::kAlerted;
    default:
        return fail();
    }
}

// The rest of the time, when the wait ended early. SDK 0.12 spins with YieldProcessor here.
void spin_until(std::chrono::steady_clock::time_point target)
{
    while (std::chrono::steady_clock::now() < target)
        YieldProcessor();
}

#endif

}  // namespace

#if defined(_WIN32)

void host_sleep_for_us(std::uint64_t us)
{
    if (us == 0) {
        SwitchToThread();
        MemoryBarrier();
        return;
    }
    const auto target = std::chrono::steady_clock::now() + std::chrono::microseconds(us);
    // The fallback is whole milliseconds cut down, then the spin, as in SDK 0.12.
    if (wait_on_timer(us, false) != TimerWait::kElapsed)
        ::Sleep(static_cast<DWORD>(us / 1000));
    spin_until(target);
}

bool host_alertable_sleep_for_us(std::uint64_t us)
{
    if (us == 0)
        return SleepEx(0, TRUE) == WAIT_IO_COMPLETION;
    const auto target = std::chrono::steady_clock::now() + std::chrono::microseconds(us);
    switch (wait_on_timer(us, true)) {
    case TimerWait::kAlerted:
        return true;
    case TimerWait::kFailed: {
        // Whole milliseconds rounded up here (std::chrono::ceil in SDK 0.12), and no spin after it.
        const std::uint64_t ms = us / 1000 + (us % 1000 != 0 ? 1 : 0);
        return SleepEx(static_cast<DWORD>(ms), TRUE) == WAIT_IO_COMPLETION;
    }
    case TimerWait::kElapsed:
        break;
    }
    spin_until(target);
    return false;
}

#else

void host_sleep_for_us(std::uint64_t us)
{
    // SDK 0.12's posix SleepFor: no yield for 0, nanosleep of the rest after a signal.
    timespec request{static_cast<time_t>(us / 1000000), static_cast<long>((us % 1000000) * 1000)};
    timespec left{};
    timespec *a = &request;
    timespec *b = &left;
    int ret = 0;
    do {
        ret = nanosleep(a, b);
        std::swap(a, b);
    } while (ret == -1 && errno == EINTR);
}

#endif

std::uint64_t host_sleep_timer_fallbacks() { return g_fallbacks.load(std::memory_order_relaxed); }

}  // namespace bf::platform::threads
