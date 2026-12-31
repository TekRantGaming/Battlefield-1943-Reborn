// The one session of the host program, between bind_render.cpp (start, present, end), bind_play.cpp (what is recorded
// into it) and bind_render_draw.cpp. One lock guards it. No call into the game and no wait for another thread happens
// under the lock.
#pragma once

#include <cstdint>
#include <mutex>
#include <string>

namespace bf::render::draw
{
class HostSession;
}

namespace bf::app::render
{

using u8 = std::uint8_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

std::mutex &session_mutex();
bf::render::draw::HostSession *session(); // under the lock

// The session takes the game's calls from now on. The features linked in are attached.
void attach_session(bf::render::draw::HostSession *made, u8 *base);
// The calls end. What is recorded is submitted. Returns the session, for the caller to destroy.
bf::render::draw::HostSession *detach_session();

// At Swap and at Present, under the lock. The number of the frame that begins.
u64 frame_swapped_locked();
void frame_features_locked(u64 number);

struct FrameCounts
{
    static constexpr u32 kResults = 32;
    u64 frames = 0, draws = 0, drawn = 0, clears = 0, resolves = 0, submits = 0;
    u64 recorded = 0, recorded_lost = 0, runs = 0, runs_unknown = 0, replayed = 0;
    u64 results[kResults] = {}; // draws by bf::render::draw::DrawResult
    u64 stream_bytes = 0, slept = 0; // of the calls played, and how often the reader had nothing to play
    u64 waits = 0;              // draws that waited for their pipeline
    double waited_ms = 0.0, longest_wait_ms = 0.0;
    u64 late_frames = 0;        // pictures in which a draw was left out because its pipeline was not there yet
    // The pixel shaders that know their textures (port/renderer/draw/src/matched_pipelines.h): the draws that had one,
    // and how many there are. All 0 when they are off.
    u64 pixels = 0, matched = 0;
    u64 matched_first = 0; // draws that had one before the pipeline itself was made
    u32 matched_asked = 0, matched_made = 0, matched_cached = 0, matched_refused = 0, matched_over = 0;
    u32 general = 0; // pipelines that draws are drawn with as they are, for good
    double matched_ms = 0.0, matched_longest_ms = 0.0;
};
FrameCounts frame_counts();
// What the features wanted to draw again since the last call and did not, because its pipeline was not there yet, in words
// ("" for nothing). The game's own draws are counted above. On the thread that draws.
std::string late_repeats();
// The pipelines that a draw asked for more than 2 s ago and that are still not there, with the worker that has each ("" for
// none), and what a worker makes for 10 s that nobody is known to have asked for.
std::string standing_pipelines();

// The frame that is drawn now holds a picture that the game reads and waits for, so the graphics card is held no more
// than `depth` frames behind for a while (0: as always). On the thread that draws (bind_render.cpp).
void frame_reads_back(u32 depth);

} // namespace bf::app::render
