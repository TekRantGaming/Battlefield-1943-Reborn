// The console's memory in large pages, on Linux.
//
// The game's data lies in one piece of shared memory, because the game reads the same bytes at several addresses. Linux gives
// shared memory in pages of 4 KB unless its owner changed a setting that only an administrator can (shmem_enabled). The
// processor keeps the places of 3000 pages or so, 12 MB, and a frame of the game touches far more. So it looks pages up all the
// time.
//
// Since 6.1 Linux takes a request for one place, now: MADV_COLLAPSE puts 2 MB that are in use already into one large page,
// whatever that setting says. It takes about half a millisecond, and whoever touches those 2 MB meanwhile waits for it. So
// this asks for one after the other, with a rest between them, and never twice for the same. Nearly all of it falls into the
// loading of a map. An older Linux says no at the first request, and that is the end of it.
#if defined(__linux__)

#include "large_memory.h"

#include "platform/core/thread_name.h"

#include <bf/runtime/log.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>

#include <sys/mman.h>

namespace bf::app
{

namespace
{

using bf::runtime::log_message;
using bf::runtime::LogLevel;

constexpr std::size_t kLarge = 2u << 20, kPage = 4096, kBlocks = (512u << 20) / kLarge;
constexpr std::size_t kInUse = kLarge / kPage / 2; // a block of which half is in use is worth a large page
constexpr int kNow = 25;                           // MADV_COLLAPSE, which the headers of an older system do not name

struct Work
{
    std::mutex lock;
    std::condition_variable wake;
    bool stop = false;
    std::thread thread;
};

Work &work()
{
    static Work *const one = new Work; // the program may end with the thread still there
    return *one;
}

void run(std::uint8_t *base, std::uint8_t *physical)
{
    bf::name_this_thread("BF Large pages");
    // Where the game reads these bytes: as pages of 64 KB, of 16 MB, and as they are. The view for pages of 4 KB begins 4 KB
    // later in the memory (host_pages.cpp), so no large page fits there.
    std::uint8_t *const views[] = {physical, base + 0xA0000000ull, base + 0xC0000000ull};
    std::array<bool, kBlocks> done{};
    std::size_t large = 0, told = 0;
    double longest = 0.0;
    Work &w = work();
    const auto rest = [&w](std::chrono::milliseconds time) {
        std::unique_lock<std::mutex> hold(w.lock);
        return w.wake.wait_for(hold, time, [&w] { return w.stop; });
    };
    while (!rest(std::chrono::milliseconds(500)))
    {
        const std::size_t before = large;
        for (std::size_t i = 0; i < kBlocks; ++i)
        {
            if (done[i])
                continue;
            unsigned char there[kLarge / kPage];
            if (mincore(physical + i * kLarge, kLarge, there))
                continue;
            if (std::size_t(std::count_if(std::begin(there), std::end(there), [](unsigned char c) { return c & 1; })) < kInUse)
                continue;
            const auto begun = std::chrono::steady_clock::now();
            if (madvise(physical + i * kLarge, kLarge, kNow))
            {
                if (errno == EINVAL && !large)
                {
                    log_message(LogLevel::info, "Large pages: none for the game's memory, this Linux gives none on request", {});
                    return;
                }
                continue; // somebody holds a page of it: later
            }
            for (std::uint8_t *const view : views)
                if (view != physical)
                    (void)madvise(view + i * kLarge, kLarge, kNow); // its own list of places; the bytes are there already
            longest = std::max(longest, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count());
            done[i] = true;
            ++large;
            if (rest(std::chrono::milliseconds(2)))
                return;
        }
        if (large == before && large != told)
        {
            told = large;
            log_message(LogLevel::info, "Large pages: {} MB of the game's memory, the longest request {} us",
                        {large * kLarge >> 20, std::uint64_t(longest * 1000.0)});
        }
    }
}

} // namespace

void large_memory_start(std::uint8_t *base, std::uint8_t *physical)
{
    const char *const wanted = std::getenv("BF_LARGE_MEMORY");
    Work &w = work();
    if ((wanted && wanted[0] == '0') || w.thread.joinable())
        return;
    w.stop = false;
    w.thread = std::thread(run, base, physical);
}

void large_memory_stop()
{
    Work &w = work();
    if (!w.thread.joinable())
        return;
    {
        std::lock_guard<std::mutex> hold(w.lock);
        w.stop = true;
    }
    w.wake.notify_all();
    w.thread.join();
}

} // namespace bf::app

#endif
