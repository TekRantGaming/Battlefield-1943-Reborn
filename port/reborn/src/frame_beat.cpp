// When a frame of the game begins (bf/reborn/frame_beat.h).
#include "bf/reborn/frame_beat.h"

#include "platform/core/threads/host_sleep.h"

#include <algorithm>
#include <utility>

namespace bf::reborn::frame_beat
{
namespace
{

// A frame that takes longer than all of the last ones by no more than this still meets its swap.
constexpr double kMarginMs = 1.5;
// The wait in front of a frame takes from it the time in which a stop would have hidden: with the wait behind it a frame that takes
// 8 ms longer than the others still meets its swap. So the longest frames count, however long they were, but for so many of those
// that are known: with one of 500 pictures that comes later than it would have come, nobody sees a difference.
constexpr int kStops = 2;
constexpr int kKnown = 30; // frames, before the limit waits in front of one

std::atomic<bool> g_late_look{false}, g_limit_behind{false};
std::atomic<Clock::time_point (*)(Clock::duration)> g_screen{nullptr};
std::atomic<double> g_screen_limit{0.0}, g_player_limit{0.0}; // pictures a second, 0: none
std::atomic<Clock::duration (*)(Clock::time_point, Clock::duration, bool)> g_screen_push{nullptr};

struct Game // the game's thread
{
    bool presenting = false, late = false;
    bool by_the_screen = false; // it says when the swaps are due, and when a frame begins
    bool screen_limits = false; // the limit is the screen's and not the player's
    void (*begin)() = nullptr;
    Clock::time_point began = kNoMoment, due = kNoMoment;
    std::atomic<std::uint64_t> *waited_us = nullptr;
    Work work, others;
};
Game g_game;

bool screen_counts(double fps, double screen)
{
    return screen > 0 && (fps <= 0 || fps >= screen * 0.995);
}

double ms_between(Clock::time_point from, Clock::time_point to)
{
    return std::chrono::duration<double, std::milli>(to - from).count();
}

void wait_in_front(double waited_ms)
{
    const auto now = Clock::now(), at = begins();
    g_game.due = kNoMoment;
    if (const double ms = at == kNoMoment ? 0 : ms_between(now, at); ms > 0.2)
    {
        bf::platform::threads::host_sleep_for_us(std::uint64_t(ms * 1000.0));
        waited_ms += ms_between(now, Clock::now());
    }
    if (g_game.waited_us)
        *g_game.waited_us += std::uint64_t(waited_ms * 1000.0);
    g_game.began = Clock::now();
}

} // namespace

void Work::add(double ms)
{
    ms_[at_] = float(ms);
    at_ = (at_ + 1) % kFrames;
    count_ = std::min(count_ + 1, kFrames);
}

double Work::longest() const
{
    if (count_ < kKnown)
        return 0.0;
    float longest[kStops + 1] = {}; // the shortest of them first
    for (int i = 0; i < count_; ++i)
        if (ms_[i] > longest[0])
        {
            longest[0] = ms_[i];
            for (int k = 0; k < kStops && longest[k] > longest[k + 1]; ++k)
                std::swap(longest[k], longest[k + 1]);
        }
    return longest[kStops - kStops * count_ / kFrames];
}

double Work::lead() const
{
    const double longest = this->longest();
    return longest > 0 ? longest + kMarginMs : 0.0;
}

void set(Ways ways)
{
    g_late_look.store(ways.late_look, std::memory_order_relaxed);
    g_limit_behind.store(ways.limit_behind, std::memory_order_relaxed);
}

Ways ways()
{
    return {g_late_look.load(std::memory_order_relaxed), g_limit_behind.load(std::memory_order_relaxed)};
}

void set_screen(Clock::time_point (*due)(Clock::duration period))
{
    g_screen.store(due, std::memory_order_relaxed);
}

double set_screen_limit(double hertz)
{
    g_screen_limit.store(hertz, std::memory_order_relaxed);
    const double fps = g_player_limit.load(std::memory_order_relaxed);
    return screen_counts(fps, hertz) ? 0 : fps;
}

double limit(double fps)
{
    g_player_limit.store(std::max(fps, 0.0), std::memory_order_relaxed);
    const double screen = g_screen_limit.load(std::memory_order_relaxed);
    g_game.screen_limits = screen_counts(fps, screen);
    return g_game.screen_limits ? screen : fps;
}

void set_screen_push(Clock::duration (*push)(Clock::time_point due, Clock::duration period, bool waits))
{
    g_screen_push.store(push, std::memory_order_relaxed);
}

Clock::time_point due(Clock::duration period, Clock::time_point next)
{
    const auto screen = g_game.presenting ? g_screen.load(std::memory_order_relaxed) : nullptr;
    const Clock::time_point at = screen ? screen(period) : kNoMoment;
    g_game.by_the_screen = at != kNoMoment;
    if (g_game.by_the_screen)
        return at;
    const auto push = g_game.screen_limits ? g_screen_push.load(std::memory_order_relaxed) : nullptr;
    return push ? next + push(next, period, Clock::now() < next) : next;
}

void limited(Clock::time_point finished, Clock::time_point due, std::atomic<std::uint64_t> &waited_us)
{
    if (g_game.began != kNoMoment)
        g_game.work.add(ms_between(g_game.began, finished));
    g_game.due = g_game.by_the_screen ? kNoMoment : due;
    g_game.waited_us = &waited_us;
}

void swapped(void (*begin)())
{
    if (g_game.presenting && (g_game.late || g_late_look.load(std::memory_order_relaxed) ||
                              g_limit_behind.load(std::memory_order_relaxed)))
    {
        g_game.begin = begin;
        return;
    }
    begin();
    g_game.began = Clock::now();
}

void present_begins(bool late)
{
    g_game.presenting = true;
    g_game.late = late;
}

Clock::time_point begins()
{
    // The picture is ready in time for its swap when our thread and the card have so long for it as well. Without that a PC that
    // only just reaches the limit would have nothing in hand, and its pictures would come unevenly. They begin a little behind
    // the game, so they need the time to spare too.
    const double game = g_game.work.lead(), lead = game > 0 ? std::max(game, g_game.others.lead()) : 0.0;
    if (!g_limit_behind.load(std::memory_order_relaxed) || g_game.due == kNoMoment || lead <= 0)
        return kNoMoment;
    return g_game.due - std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(lead));
}

void others_took(double ms)
{
    if (ms > 0)
        g_game.others.add(ms);
}

bool present_returned(double waited_ms)
{
    g_game.presenting = false;
    const auto begin = std::exchange(g_game.begin, nullptr);
    if (!begin)
        return false;
    wait_in_front(waited_ms);
    begin();
    return true;
}

} // namespace bf::reborn::frame_beat
