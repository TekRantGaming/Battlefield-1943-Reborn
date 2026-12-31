// glibc keeps what a program frees: each thread has a heap of its own there, and only the free end of a heap goes back to
// the system, never a hole in its middle. At a first start the graphics driver compiles all of the game's pipelines on six
// threads of ours, and their heaps kept what that took for as long as the program ran: 1,547 MB in the menu on a ROG Ally
// with 11.6 GB for both processors, of which malloc_trim gave back 902 (25 December 2026, called from outside). Neither
// MALLOC_ARENA_MAX nor MALLOC_TRIM_THRESHOLD_ changes that.
//
// malloc_trim holds a heap while it goes through it, and a thread that wants memory of that heap waits for it. So this
// thread stays at the program's own priority: one that stood below the others could be held up with the heap in its hands.
#include "give_back.h"

#include <cstdlib> // it says whether this is glibc

#if defined(__linux__) && defined(__GLIBC__)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>

#include <malloc.h>
#include <sys/resource.h>
#include <unistd.h>

#include <bf/runtime/log.h>

#include "platform/core/thread_name.h"

namespace bf::app
{

namespace
{

using Clock = std::chrono::steady_clock;

std::thread g_thread; // the last one, joined by the next or by the end
constexpr std::chrono::seconds kLevelThere{20}; // from a server's change of the map until its load is over
std::atomic<unsigned> g_levels{0};              // the maps that a server has begun to load

double ms_of(Clock::duration time)
{
    return std::chrono::duration<double, std::milli>(time).count();
}

// What the program has in the memory now, in MB.
double resident()
{
    long all = 0, here = 0;
    if (std::FILE *const f = std::fopen("/proc/self/statm", "r"))
    {
        if (std::fscanf(f, "%ld %ld", &all, &here) != 2)
            here = 0;
        std::fclose(f);
    }
    return double(here) * double(sysconf(_SC_PAGESIZE)) / double(1 << 20);
}

std::string tenths(double value)
{
    const long all = std::lround(value * 10);
    return std::to_string(all / 10) + "." + std::to_string(all % 10);
}

// Pages that the program asked for and that were not there, since its start.
long faults()
{
    rusage used{};
    getrusage(RUSAGE_SELF, &used);
    return used.ru_minflt;
}

void give_back()
{
    name_this_thread("BF Give Back");
    const double before = resident();
    const auto began = Clock::now();
    malloc_trim(0);
    const double ms = ms_of(Clock::now() - began), now = resident();
    runtime::write_log(runtime::LogLevel::info, "memory: {} MB given back to the system in {} ms, the program has {} MB now",
                       std::lround(before - now), std::lround(ms), std::lround(now));
}

bool never()
{
    static const char *const set = std::getenv("BF_GIVE_BACK");
    return set && set[0] == '0';
}

} // namespace

void give_back_step(unsigned made, Where where)
{
    static unsigned parts = 0;
    static bool due = false, loading = false, watched = false;
    static Clock::time_point since, last, began, window;
    static double older = 0, newer = 0; // the longest picture of the last whole second and of this one, in ms
    static double before = 0, after = 0;
    static long asked = 0;
    if (never() || !made)
        return;
    const Clock::time_point now = Clock::now();
    if (made != parts)
    {
        if (!parts)
            last = window = now;
        parts = made;
        since = now;
        due = true;
    }
    const double ms = ms_of(now - last);
    last = now;
    if (ms_of(now - window) >= 1000)
    {
        older = newer;
        newer = 0;
        window = now;
    }
    newer = std::max(newer, ms);
    const bool loaded = loading && where != Where::kLoading;
    loading = where == Where::kLoading;
    if (watched)
    {
        after = std::max(after, ms);
        if (ms_of(now - began) < 1000)
            return;
        watched = false;
        runtime::write_log(runtime::LogLevel::info,
                           "memory: the longest picture was {} ms in the second before that and {} ms in the one after; {} pages "
                           "were asked for since",
                           tenths(before), tenths(after), faults() - asked);
    }
    if (!loaded && !(due && where == Where::kMenu && ms_of(now - since) >= 15000))
        return;
    due = false;
    watched = true;
    began = now;
    before = std::max(older, newer);
    after = 0;
    asked = faults();
    if (g_thread.joinable())
        g_thread.join(); // it ended long ago
    g_thread = std::thread(give_back);
}

void give_back_after_level()
{
    if (never())
        return;
    const unsigned mine = ++g_levels;
    std::thread([mine] {
        std::this_thread::sleep_for(kLevelThere);
        if (mine == g_levels) // no newer map since
            give_back();
    }).detach();
}

void give_back_end()
{
    if (g_thread.joinable())
        g_thread.join();
}

} // namespace bf::app

#else

namespace bf::app
{

void give_back_step(unsigned, Where)
{
}

void give_back_after_level()
{
}

void give_back_end()
{
}

} // namespace bf::app

#endif
