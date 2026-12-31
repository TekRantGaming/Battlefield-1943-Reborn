// The guest time base: 50 MHz, from the host's monotonic counter, from the start of the process.

#include "bf/runtime/clock.h"

#include <atomic>

#include "bf/runtime/host.h"

#if REX_PLATFORM_WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <ctime>
#endif

namespace bf::runtime
{
namespace
{

struct HostCounter
{
    u64 frequency;
    u64 start;
};

u64 host_ticks()
{
#if REX_PLATFORM_WIN32
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return static_cast<u64>(now.QuadPart);
#else
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<u64>(now.tv_sec) * 1'000'000'000u + static_cast<u64>(now.tv_nsec);
#endif
}

u64 host_frequency()
{
#if REX_PLATFORM_WIN32
    LARGE_INTEGER frequency;
    QueryPerformanceFrequency(&frequency);
    return static_cast<u64>(frequency.QuadPart);
#else
    return 1'000'000'000u;
#endif
}

const HostCounter &host_counter()
{
    static const HostCounter counter{host_frequency(), host_ticks()};
    return counter;
}

// Take the start when the process starts, not at the first mftb.
[[maybe_unused]] const u64 g_start = host_counter().start;

std::atomic<TimeBaseSource> g_source{nullptr};

} // namespace

void set_time_base_source(TimeBaseSource source)
{
    g_source.store(source, std::memory_order_release);
}

u64 TimeBase::QueryGuestTickCount()
{
    if (const TimeBaseSource source = g_source.load(std::memory_order_acquire))
        return source();
    const HostCounter &counter = host_counter();
    const u64 now = host_ticks();
    return scale_ticks(now > counter.start ? now - counter.start : 0, kGuestTickFrequency, counter.frequency);
}

} // namespace bf::runtime
