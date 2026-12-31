// Which level the game opens, from the first of its files on: a server that goes on to its next map does not say which one it
// is, and the game's list of servers says it late (menu/join_page.inc, docs/r2d/main-menu.md).
#pragma once

#include <chrono>
#include <mutex>
#include <string>

namespace bf::reborn::next_level
{

struct Opened
{
    std::string folder; // "guadal_canal"
    std::chrono::steady_clock::time_point at{};
};

struct Seen
{
    std::mutex mutex;
    Opened last;
};

inline Seen &seen()
{
    static Seen s;
    return s;
}

// From every open of a level's file: `at` is the last one's time, so one look at the clock and a lock.
inline void opened(const std::string &folder)
{
    Seen &s = seen();
    std::lock_guard lock(s.mutex);
    if (s.last.folder != folder)
        s.last.folder = folder;
    s.last.at = std::chrono::steady_clock::now();
}

inline Opened last()
{
    Seen &s = seen();
    std::lock_guard lock(s.mutex);
    return s.last;
}

} // namespace bf::reborn::next_level
