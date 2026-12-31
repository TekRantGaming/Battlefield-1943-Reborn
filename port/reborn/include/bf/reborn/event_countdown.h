// The next event in the game, on the main menu (docs/r2d/main-menu.md): when it is, how long until then, and the words on
// the billboard of the menu's live picture. The hour is one moment for everybody, shown by the clock of the player's PC.
#pragma once

#include <chrono>
#include <string>

namespace bf::reborn::event_countdown
{

// 3 January 2027, 20:00 in the United Kingdom, which is 20:00 UTC in winter. The next event is a change of these two lines
// and of the title in menu/event_words.inc.
constexpr std::chrono::sys_seconds kStart = std::chrono::sys_days{std::chrono::January / 3 / 2027} + std::chrono::hours{20};
constexpr std::chrono::hours kLasts{3}; // how long the board says that it is on

enum class Phase
{
    kNone, // over: no board, no words
    kComing,
    kOn,
};
struct Now
{
    Phase phase = Phase::kNone;
    int days = 0, hours = 0, minutes = 0, seconds = 0; // until it begins
};
Now now();
std::string title();     // in the menu's language, as everything here
std::string when();      // "Sunday 3 January, 20:00", by this PC's own time zone
std::string your_time(); // that it is
std::string is_on();
std::string left();      // "7 d 04:07:31"
// What a picture of the board shows, for its file's name: a picture with other words is made again.
std::string mark();

// The board's face in the world: its upper left corner and its two sides, in metres.
struct Face
{
    float corner[3], right[3], down[3];
};
// In the program that draws the scene: painted from now on, a new picture each second, by a thread of its own.
void paint_on(const Face &face);
// Without the running numbers, for a picture that is kept.
void numbers(bool shown);

} // namespace bf::reborn::event_countdown
