// BF_RENDER_FEEL=<seconds after the start>,<seconds of a turn>,<rounds>, for a measurement: what a player feels of a
// frame, which the frame rate alone does not say. From the moment when the game's thread is back from its Present, and
// reads the player's input next, to the moment when the screen shows that frame's picture (VK_KHR_present_wait; on a
// driver without it, when the picture is done and given to the driver). The same from the moment when Reborn takes the
// mouse's way. The time between two pictures on the screen. And how evenly things move: a picture shows the world as it
// was when its frame began, so where two frames begin 16 ms apart and their pictures come 24 ms apart, all that moves
// is 8 ms off.
//
// BF_RENDER_FEEL_WAYS=<name>:<setting>=<value>,<setting>=<value>;<name>:... names the ways that take turns within one
// run, so that nothing but these settings differs between them. A setting is one of Reborn's, `fps` its frame limit (0:
// none), `screen` its V-Sync, `late_look` and `limit_behind` when a frame begins (bf/reborn/frame_beat.h), `late_card` for
// BF_RENDER_LATE_BEGIN, 0 to 3, `late_spare` for BF_RENDER_LATE_SPARE, 0 to 2 (bind_render_begin.h), `done` for
// BF_RENDER_PRESENT_DONE, 0 to 3, `calls` for BF_RENDER_CALLS, `image_fence` for BF_RENDER_IMAGE_FENCE, `in_order`
// for the picture's part of BF_RENDER_IN_ORDER, `image_first` for BF_RENDER_IMAGE_FIRST or `follow` for BF_RENDER_FOLLOW_SCREEN, 0 or 1. Name every setting in each
// way. Without it there is one way, the game as it is. The log gets one line for each way at the end, and render-feel.csv
// beside it one for each frame. Each turn has a line too, with how often the frame limit waited in front of a frame: where
// it never did, the limit in front and behind are the same. Nothing is done without the switch.
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>

namespace bf::app::render
{

struct FeelCalls
{
    std::function<void(int)> show_when;    // as BF_RENDER_PRESENT_DONE
    std::function<void(int)> call_thread; // as BF_RENDER_CALLS
    // `calls_wait`=<looks>/<kilobytes>: how often that thread looks for more before it sleeps, and what is told to it at once.
    std::function<void(std::uint32_t, std::uint64_t)> call_waits;
    std::function<void(bool)> image_fence; // as BF_RENDER_IMAGE_FENCE
    std::function<void(bool)> in_order;    // the picture's part of BF_RENDER_IN_ORDER
    std::function<void(int)> image_first;  // as BF_RENDER_IMAGE_FIRST
};
// Behind begin_start, whose threads tell when the card was through with a frame and when its picture came on the screen.
void feel_start(FeelCalls calls);
void feel_stop(); // before the device goes
// The game's thread: the frame that ends with the swap of this number begins, and that swap has come. `looked`: the
// mouse was read for the frame now, and not at the swap before it. `waited`: so many milliseconds the game waited in front
// of the frame, for it to begin late (bind_render_begin.h).
void feel_begins(std::uint64_t number, bool looked, double waited);
// In front of that, while something is measured: the frame limit wants the frame to begin at that moment and not now, or
// has no such wish (Moment{}).
bool feel_measures();
void feel_limit(std::uint64_t number, std::chrono::steady_clock::time_point until);
void feel_swapped(std::uint64_t number);
// Our drawing thread: the frame's last submit. The thread that shows: when the driver's present of the frame returned.
void feel_submitted(std::uint64_t number);
void feel_shown(std::uint64_t number, std::chrono::steady_clock::time_point at);
// What the graphics card itself needed for a frame, and our drawing thread, without its waits.
void feel_card(std::uint64_t number, double ms);
void feel_ours(std::uint64_t number, double ms);
// How long the game's threads stood ready without a processor in the frame that this swap ended, all together.
void feel_unserved(std::uint64_t number, double ms);

} // namespace bf::app::render
