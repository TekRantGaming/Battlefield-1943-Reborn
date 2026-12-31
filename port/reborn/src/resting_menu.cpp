// The menu while nobody is at the PC (bf/reborn/resting_menu.h).
#include "bf/reborn/resting_menu.h"

#include <atomic>
#include <condition_variable>
#include <mutex>

namespace bf::reborn::resting_menu
{
namespace
{

using Rep = Clock::rep;

// What plays by itself is told with each picture, and a resting menu draws one in 33 ms.
constexpr Clock::duration kPlayed = std::chrono::milliseconds(500);

std::atomic<Rep> g_after{kAfter.count()};
std::atomic<Rep> g_touched{Clock::now().time_since_epoch().count()};
std::atomic<Rep> g_played{0};
std::atomic<int> g_page{kNone};

std::mutex g_mutex;
std::condition_variable g_came;
std::atomic<bool> g_waits{false};

Rep now()
{
    return Clock::now().time_since_epoch().count();
}

// Whoever waits has said so before it looked for the last time, so it either sees the new time or is woken.
void wake()
{
    if (!g_waits.load())
        return;
    {
        std::lock_guard lock(g_mutex);
    }
    g_came.notify_all();
}

} // namespace

void touched()
{
    g_touched.store(now());
    wake();
}

void page(int which, Clock::duration after)
{
    g_after.store(after.count());
    if (g_page.exchange(which) != which)
        touched();
}

void playing()
{
    g_played.store(now());
    wake();
}

bool resting()
{
    if (g_page.load() == kNone)
        return false;
    const Rep at = now();
    return at - g_touched.load() >= g_after.load() && at - g_played.load() >= kPlayed.count();
}

bool wait_until(Clock::time_point at)
{
    std::unique_lock lock(g_mutex);
    g_waits.store(true);
    const bool came = g_came.wait_until(lock, at, [] { return !resting(); });
    g_waits.store(false);
    return !came;
}

Clock::time_point last_touch()
{
    return Clock::time_point(Clock::duration(g_touched.load()));
}

} // namespace bf::reborn::resting_menu
