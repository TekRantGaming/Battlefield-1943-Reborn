// Split screen as this program sees it: whether it is the first game of up to four, one of the others, or alone (link.h,
// docs/r2d/split-screen.md). Alone it costs one look at a number.
//
// Each of them goes by its own part of the window everywhere: its picture, its menus, its render scale, its mouse. Only
// the first game's present knows the whole window.
//
// The first game has a link to each of the others. They know nothing of one another, and each is "the second game" to itself.
//
// Host C++20. Any thread, but begin and end.
#pragma once

#include "link.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace bf::split
{

constexpr int kMostPlayers = 4;

enum class Role : std::uint32_t
{
    kAlone = 0,
    kFirst,
    kSecond, // the game of player 2, 3 or 4
};
enum class Layout : std::uint32_t
{
    kTopBottom = 0, // with three: a large one above, two small ones below
    kLeftRight,     // with three: a large one at the left
    kQuarters,      // three or four; with three the last quarter is free
    kScreens,       // a monitor for each, by set_spread. While the window does not lie over them it is as if it were kTopBottom
};
// What becomes of a layout with so many players: two have halves, four have quarters.
Layout fitting(Layout layout, int players);

// Whose picture the window shows. Everybody's part is there for a match alone: before one the first player's menu has the whole
// window, and one of the others' when it is asked for.
enum class View : std::uint32_t
{
    kHalves = 0,
    kFirst,
    kSecond,
};

struct Part
{
    std::int32_t x = 0, y = 0;
    std::uint32_t width = 0, height = 0;
    bool operator==(const Part &) const = default;
};
// The part of player 0 to 3 in a window of that size, with a dark line between them.
Part part(Layout layout, int players, std::uint32_t width, std::uint32_t height, int player);

// The players on several monitors: one window over all that are used, and in it a part for each player.
struct Spread
{
    int players = 0; // 0: none
    Part window;     // on the desktop
    Part parts[kMostPlayers]; // in the window
    explicit operator bool() const { return players > 0; }
    bool operator==(const Spread &) const = default;
};
// Player 0 has the monitor `main`, the others those nearest to it, from left to right. Who finds none shares the last one. With
// fewer than two monitors there is no spread.
Spread spread_over(const std::vector<Part> &monitors, int main, int players);
// The first game's: what is in force from now on. It counts for a window of its size alone, so that a picture made for the window
// before or after it is whole too.
void set_spread(const Spread &spread);
Spread spread();
// The part that player 0 to 3 has in a match, also while the window shows a menu and lies on one monitor. The first player's is the
// whole window while they are alone.
Part match_part(std::uint32_t width, std::uint32_t height, int player);

namespace detail
{
extern std::atomic<Role> g_role;
extern std::atomic<Layout> g_layout;
extern std::atomic<View> g_view;
extern std::atomic<int> g_players, g_viewed;
extern std::atomic<bool> g_first_alone;
}
inline Role role() { return detail::g_role.load(std::memory_order_relaxed); }
inline Layout layout() { return detail::g_layout.load(std::memory_order_relaxed); }
// How many players the window is divided for, 2 to 4.
inline int players() { return detail::g_players.load(std::memory_order_relaxed); }

// The first game. A link is made once and stays until the program ends.
bool begin_first(Layout layout, std::string *error);
void set_layout(Layout layout);
bool set_players(int players, std::string *error); // the games of those who are no longer meant are ended
void set_view(View view, int player = 1);          // `player`: whose it is with View::kSecond
void set_alone(bool on);                           // all the others' games are gone in the middle of a match
void end_first(); // the whole window is the first's again, and the other games are ended

// The second game, at the very start of the program. False when it is no second one, or the first does not fit it.
bool begin_second(std::string *error);

// The first game's link to player 1 to 3 (the first is 0), or in one of the others its own, whatever is asked for. Null when alone.
Link *link(int player = 1);
inline Block *block(int player = 1)
{
    Link *const l = link(player);
    return l ? l->block() : nullptr;
}

// What of a window of that size is this program's own: all of it, the first's part, or for the second what the first asks for.
Part own_part(std::uint32_t width, std::uint32_t height);
// The first game's: where the picture of player 1 to 3 is, or would be while it is not shown.
Part others_part(std::uint32_t width, std::uint32_t height, int player);
// Whether the window has a part that is nobody's: three players in quarters.
bool free_part(std::uint32_t width, std::uint32_t height, Part &out);
// Whether the first game's menus are drawn with the whole window as their target: its part is `own`, and either not at the window's
// corner or beside a free one.
bool over_all(std::uint32_t width, std::uint32_t height, Part &own);
// As one of the other games knows it, too: kSecond there means its own.
View view();
// What is free of the graphics card's memory now, in bytes, as the first game's renderer asked it lately. 0: not known.
void tell_card_free(std::uint64_t bytes);
std::uint64_t card_free();
// How many the window is divided for, in each of the games. 1: no split screen.
int everybody();
inline int viewed() { return detail::g_viewed.load(std::memory_order_relaxed); } // the first game's: whose with View::kSecond

} // namespace bf::split
