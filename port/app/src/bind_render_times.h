// Where a frame's time goes, in play (docs/app-render.md, "Where the time goes"). Three threads are timed: ours that
// draws, ours that shows the pictures, and the one of the game's that swaps. A frame is from one swap to the next. A
// part's time is its own: a part inside another stops the outer one's clock, so the parts of a thread add up to its
// frame.
//
// A frame longer than native_x_renderer_hitch_ms, at most 60 ms, is told in the log with its parts, the largest first.
// BF_RENDER_LONG_FRAME=<ms> stands above that, 0: none is told.
#pragma once

#include <chrono>
#include <cstdint>
#include <string>

#include "renderer/sync/src/timeline.h"

namespace bf::render::backend
{
struct Functions;
}
namespace bf::render::draw
{
class HostSession;
}

namespace bf::app::render
{

enum class Phase : std::uint32_t
{
    kRest,     // what no other part has: the draws on our thread, the game's code on the game's
    kClears,
    kResolves,
    kEffects,  // our features at a Resolve and at the present
    kShow,     // the picture put together for the window
    kOverlay,  // waiting for the window's thread, which builds the overlay
    kStream,   // waiting for the game's calls
    kRoom,     // waiting for room in the stream
    kPlayed,   // waiting for our thread, in a fence of the library's
    kLimit,    // held by Reborn's frame limit or its pacing
    kLock,     // waiting for the session's lock
    kCard,     // waiting for the graphics card
    kReadBack, // waiting for texels that the game reads
    kShown,    // waiting for the last picture to be shown
    kPicture,  // the swap chain: its next picture, and making it
    kPresent,  // the driver's present
    kSubmit,   // the driver's submits
    kMake,     // pipelines and shaders made on this thread
    kMemory,   // memory, buffers and images made or given back
    kBegins,   // the next frame waits until the card or the screen nearly needs it (bind_render_begin.h)
    kCount
};
constexpr std::uint32_t kParts = std::uint32_t(Phase::kCount);

struct PhaseClock
{
    bool on = false; // off on every thread that never ended a frame
    Phase now = Phase::kRest;
    std::uint64_t since = 0;
    std::uint64_t ticks[kParts] = {};
    std::uint32_t times[kParts] = {};
};
inline constinit thread_local PhaseClock t_phases{};

inline std::uint64_t ticks_now()
{
#if defined(__x86_64__)
    return __builtin_ia32_rdtsc();
#else
    return std::uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
}

// The calling thread is in this part until the end of the scope. Two reads of the clock.
class InPhase
{
public:
    explicit InPhase(Phase part) : before_(t_phases.now), on_(t_phases.on)
    {
        if (!on_)
            return;
        turn(part);
        ++t_phases.times[std::uint32_t(part)];
    }
    ~InPhase()
    {
        if (on_)
            turn(before_);
    }
    InPhase(const InPhase &) = delete;
    InPhase &operator=(const InPhase &) = delete;

private:
    static void turn(Phase to)
    {
        PhaseClock &clock = t_phases;
        const std::uint64_t at = ticks_now();
        clock.ticks[std::uint32_t(clock.now)] += at - clock.since;
        bf::sync::timeline_add(bf::sync::Moment::kPart + std::uint32_t(clock.now), clock.since, at);
        clock.since = at;
        clock.now = to;
    }
    Phase before_;
    bool on_;
};

// For a test: from now on the time of each of the game's frames goes into the shared memory that BF_RENDER_FRAME_TIMES
// names, when there is one. Before the game's threads start.
void share_frame_times();

// The driver's calls that wait or make something are timed from now on, on every thread that is.
void time_driver(bf::render::backend::Functions &functions);

// The frame that this swap ends, by the number of the swap (swaps_issued), which Reborn's own line of a long frame
// ("BF hitch: game frame") counts too. On the thread that swaps.
void game_frame_ended(std::uint64_t number);
// The same frame on our thread, once it is shown. Under the session's lock before that: what the session did in it.
void frame_work_locked(const bf::render::draw::HostSession &session);
void our_frame_ended(std::uint64_t number);
// Which part of that frame the frame limit held, from 0 to 1, or with V-Sync the screen. On our thread.
double frame_was_held(bool vsync);
// The same frame on the thread that shows the pictures, when there is one (bind_render_show.h).
void show_frame_ended(std::uint64_t number);
// How long the graphics card worked on a frame, some frames later (features/present/src/frame_times.h, CardTimer).
void card_frame_ended(std::uint64_t number, double ms);

// The parts of the threads' frames since the last call, on average, for the log.
std::string average_frame();

} // namespace bf::app::render
