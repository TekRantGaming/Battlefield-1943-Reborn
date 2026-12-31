// The game's frames begin late while the graphics card or, with V-Sync, the screen is the limit: the clock, the threads that
// hear from both, and the wait itself. The rule is port/renderer/sync/src/late_begin.h, and why is said there.
//
// So it is while the card is the limit, where matches have shown it: with NVIDIA's driver on Windows (late_begin_default). For
// the screen it is off everywhere until matches have shown that. BF_RENDER_LATE_BEGIN says it for any card: 0 never,
// 1 for the card alone, 2 for both, 3 for both and with a frame limit that keeps to the screen's beat. Reborn's
// "Future frame rendering" asks for frames in line and leaves it out. The screen counts where the driver tells when a picture is
// on it (VK_KHR_present_wait) and the system how often it refreshes. On Windows it counts without the driver's word too: the
// system tells each refresh then (bind_render_refresh.h). For a test, BF_RENDER_SCREEN_TELLS: 0 as with a driver that has no
// word for it, 2 the second form of the extension alone. And BF_RENDER_LATE_SPARE: with V-Sync a picture is ready up to 8 ms
// sooner than it has to be, and whole refreshes sooner when pictures are lost all the same. 1: the 8 ms alone. 0: just in time.
// 10 + n: n refreshes besides, no more and no less. 20 + n: n always, and more when pictures are lost.
#pragma once

#include "renderer/sync/src/screen_clock.h"

#include <chrono>
#include <cstdint>
#include <functional>

namespace bf::render::backend
{
class Device;
}

namespace bf::app::render
{

// `window`: its handle in the system, HWND. `seen`: Presenter::seen_within.
void begin_start(bf::render::backend::Device &device, void *window, std::function<bool(std::uint64_t, std::chrono::milliseconds)> seen);
// What holds without BF_RENDER_LATE_BEGIN with this driver.
int late_begin_default(int driver); // a VkDriverId
void begin_stop(); // before the device goes
// As BF_RENDER_LATE_BEGIN, from the next frame on. Any thread.
void begin_late(int for_whom);
void begin_spare(int how); // as BF_RENDER_LATE_SPARE, 2 is both

// The game's thread. Whether the next frame waits, asked before the swap, so that the player's input is read behind the wait
// and not there. When the swap of this frame is due with a frame limit of `period` for a frame, a moment of 0: the limit's
// own clock is to say it. Then the wait, no shorter than until `limit` when that is given, and how many milliseconds it
// was; then that the frame of this number began.
bool begins_late();
std::chrono::steady_clock::time_point begin_limited(std::uint64_t number, std::chrono::steady_clock::duration period);
double begin_wait(std::uint64_t number, std::chrono::steady_clock::time_point limit);
void begin_begun(std::uint64_t number);

// Our drawing thread: the frame's last submit, which ends at this point of the graphics queue, whether the screen holds the
// pictures (V-Sync) and whether the driver tells when one is on it (Presenter::tells). It gives back whether `begin_given`
// is wanted, by any thread, once the driver has that submit.
bool begin_submitted(std::uint64_t number, std::uint64_t point, bool paced, bool tells);
void begin_given(std::uint64_t number);
// The same thread, at each present: how often the screen refreshes in a second, 0 when nobody knows. Then the screen does not
// count. It is asked only while frames may begin late.
void begin_screen(double (*rate)());
// V-Sync without a driver that waits for the screen (MAILBOX), where a frame limit of as many pictures as the screen shows
// stands in: its clock follows the screen (port/renderer/sync/src/screen_clock.h). The first is our drawing thread's, at each
// present, whether such a limit counts now. The second is the game's, in front of the limit's wait: how much later than by
// the limit's own clock, which says `due`, the swap of this number is to be. BF_RENDER_FOLLOW_SCREEN=0 leaves the clock alone, and so does the third, from any
// thread.
void begin_follow(bool limited);
std::chrono::steady_clock::duration begin_push(std::uint64_t number, std::chrono::steady_clock::time_point due,
                                               std::chrono::steady_clock::duration period, bool waits);
void begin_may_follow(bool may);
bf::sync::ScreenClock::Known begin_follows();
// Our drawing thread: that the card or the screen held it up until now, since that moment, before it had drawn this frame;
// and the card's own time for a frame, and ours without its waits.
void begin_held(std::uint64_t number, std::chrono::steady_clock::time_point since);
void begin_card(double ms);
void begin_ours(double ms);
// The game's thread: the longest of those since it asked last, 0 without one, for the frame limit (frame_beat::others_took).
double begin_others_took();

// For the clock of BF_RENDER_FEEL: from now on the two threads note for each frame when the card was through with it and when
// its picture came on the screen. The other two wait until that is known, but no longer than `patience`, and give it in
// milliseconds of the steady clock, 0 when nobody knows.
void begin_noted();
double begin_done(std::uint64_t number, std::chrono::milliseconds patience);
double begin_seen(std::uint64_t number, std::chrono::milliseconds patience);
// When the driver said so: before the card was through with the picture when it said it too early.
double begin_told(std::uint64_t number);

// What the waits were since the last call, for the log.
struct BeginTimes
{
    std::uint64_t frames = 0, waited = 0;
    double ms = 0; // of all the waits
    double lead = 0, cost = 0, refresh = 0, spare = 0, ahead = 0; // LateBegin::Known, and the next two
    std::uint32_t more = 0, lost = 0;
};
BeginTimes begin_times();

} // namespace bf::app::render
