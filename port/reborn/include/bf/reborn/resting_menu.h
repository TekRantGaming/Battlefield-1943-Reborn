// The menu while nobody is at the PC.
//
// Home and the main menu with the game behind them are drawn as often as the player chose, with Unlimited as often as the
// card can, for as long as the PC stands there. Reborn has a rule for Home before the game: 30 pictures a second when
// nobody has touched anything for ten seconds. This is the same rule for the game behind it.
//
// TekRantGaming said yes to it on 26 December 2026. Reborn's code asks it in front of the frame limit, by
// patches/0097-the-menus-rest.patch. bf_menu_rest_fps says how many pictures a second, 0 is the way back.
#pragma once

#include <chrono>

namespace bf::reborn::resting_menu
{

using Clock = std::chrono::steady_clock;

// Somebody is there. From any thread: the window says it for a key, a button of the mouse, its wheel, a way of it, and when it
// gets the keyboard; the controllers for a button, and for a stick or a trigger that moves (Way).
void touched();
// The thread that draws, for each picture: the page that is up if it may rest, else kNone, and after how long without a touch.
// Another page counts as a touch.
inline constexpr int kNone = -1;
inline constexpr Clock::duration kAfter = std::chrono::seconds(10);
void page(int which, Clock::duration after = kAfter);
// The thread that draws, for each picture on which something moves by itself: a film, a notice that runs out.
void playing();

// The game's thread: nobody has been there for long enough, and the page may rest.
bool resting();
// It waits until `at`. False when somebody came: the wait ends then.
bool wait_until(Clock::time_point at);

// One axis of a stick, or a trigger, of 32767. A worn stick rests beside its middle, trembles there and wanders while it gets
// warm: that is no hand. An eighth of its way within a second is one.
class Way
{
public:
    // Whether the move to `now` at `at` is a hand.
    bool moved(int now, Clock::time_point at)
    {
        constexpr int kEighth = 4096;
        constexpr Clock::duration kStep = std::chrono::milliseconds(500);
        if (at - since_ >= kStep)
        {
            older_ = at - since_ >= 2 * kStep ? last_ : newer_;
            newer_ = last_;
            since_ = at;
        }
        last_ = now;
        const auto far_from = [now](int from) { return now - from >= kEighth || from - now >= kEighth; };
        if (!far_from(older_) && !far_from(newer_))
            return false;
        older_ = newer_ = now;
        return true;
    }

private:
    int older_ = 0, newer_ = 0; // where it was up to a second ago, and up to half of one
    int last_ = 0;
    Clock::time_point since_{};
};

// When somebody was there last.
Clock::time_point last_touch();

} // namespace bf::reborn::resting_menu
