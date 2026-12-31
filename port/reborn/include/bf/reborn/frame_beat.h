// When a frame of the game begins, and where the frame limit waits.
//
// Reborn takes the mouse's way for the next frame at the swap (LookFrame, look.cpp). Then the game waits, still in its
// Present, until the frame before is drawn, which is held back by the graphics card. And the frame limit (LimitFrame,
// frame_rate.cpp) holds each finished frame back until its moment has come. A picture answers what the player did before
// both waits.
//
// Here a frame begins later instead, when the game is back from its Present: the mouse is read then, and most of the
// limit's wait lies in front of it. What is left of the wait stays in front of the swap, so the swaps keep their beat.
//
// With V-Sync the screen has a beat too, and two clocks are never quite the same: a limit of 60 on a screen of 60 holds a
// frame up until the refresh that it was made for is over. The program knows the screen's beat and may say when the swap
// is due instead of the limit's own clock.
//
// Reborn's code calls it by patches/0024-frame-begins-late.patch, the program around the game's Present. The game's
// thread alone, but `set` from any.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace bf::reborn::frame_beat
{

using Clock = std::chrono::steady_clock;

struct Ways
{
    bool late_look = false;    // the mouse is read when the game is back from its Present
    bool limit_behind = false; // the limit waits in front of the frame, and not only behind it
};
void set(Ways ways);
Ways ways();

constexpr Clock::time_point kNoMoment{};
// The program: when the swap that comes now is due with the limit of `period` for a frame, kNoMoment when the limit's own
// clock is to say it.
void set_screen(Clock::time_point (*due)(Clock::duration period));

// The program, at each present: the screen shows `hertz` pictures a second, V-Sync is on, and the driver does not wait for
// the screen by itself (MAILBOX). To draw more would only cost heat. 0: no such limit. Gives the player's own limit when
// that is the one that counts, else 0.
double set_screen_limit(double hertz);
// LimitFrame: the limit that counts, of the player's `fps` (0: none) and the screen's the smaller one. A limit of 60 on a
// screen of 60.02 means the screen: up to half a hundredth below its rate it is the screen's.
double limit(double fps);
// The program: while the screen's limit is the one that counts, how much later than by the limit's own clock the swap that
// comes now is to be, so that the pictures keep to the screen. By that clock it is due at `due`. `waits`: the limit holds this
// frame. Null: the clock is its own.
void set_screen_push(Clock::duration (*push)(Clock::time_point due, Clock::duration period, bool waits));

// LimitFrame, in front of its wait: when the swap that comes now is due. By its own clock it is at `next`.
Clock::time_point due(Clock::duration period, Clock::time_point next);
// LimitFrame: the frame was finished at `finished`, and the swap after the one that comes now is due at `due`. A wait
// in front of that one's frame is added to `waited_us`, the limit's own count.
void limited(Clock::time_point finished, Clock::time_point due, std::atomic<std::uint64_t> &waited_us);
// The hook of the game's swap, behind the swap: `begin` is what Reborn does for the frame that comes next.
void swapped(void (*begin)());

// The program, around the game's Present. When it waits in front of the next frame itself, it asks between the two until
// when the limit wants that, kNoMoment: not at all, and tells how long it was. What is left the last one waits. That gives
// true when the frame began here and not at the swap, which is so when the program asks for it, `late`, and with both ways
// above.
void present_begins(bool late = false);
Clock::time_point begins();
bool present_returned(double waited_ms = 0);
// The program, before it asks `begins`: what the newest frame that is known took of our thread or of the card, whichever took
// longer, without their waits.
void others_took(double ms);

// How long before its swap is due a frame begins, from what the frames before it took (in milliseconds). For the test
// the parts of the rule are here.
class Work
{
  public:
    void add(double ms);
    // The longest of the last ones but for one of 500, and that with some time to spare. 0 while too few are known.
    double longest() const;
    double lead() const;

  private:
    static constexpr int kFrames = 1024;
    float ms_[kFrames] = {};
    int count_ = 0, at_ = 0;
};

} // namespace bf::reborn::frame_beat
