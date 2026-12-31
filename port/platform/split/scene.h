// The picture behind the main menu, drawn by a second program (docs/r2d/main-menu.md). The same link and the same pictures as
// split screen's, but a pair of its own: the program with the menu stays alone for everything else, and its window is all its own.
// The program that draws the scene is a second game to its own renderer (screen.h, Role::kSecond).
//
// Host C++20. Any thread, but `make`.
#pragma once

#include "link.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace bf::split::scene
{

constexpr const char *kWord = "BF_MENU_SCENE"; // set for the program that draws the scene

bool mine(); // this program is the scene

// The program with the menu. The link is made once and stays until the program ends.
Link *make(std::string *error);
Link *link();

namespace detail
{
extern std::atomic<bool> g_alive, g_wanted, g_refused;
extern std::atomic<std::uint64_t> g_drawn;
}
// The scene's program runs, told by whoever starts and ends it.
inline bool alive() { return detail::g_alive.load(std::memory_order_acquire); }
inline void set_alive(bool on) { detail::g_alive.store(on, std::memory_order_release); }
// The menu wants it on the window: else no picture is asked for, and the scene rests.
inline bool wanted() { return detail::g_wanted.load(std::memory_order_relaxed); }
inline void set_wanted(bool on) { detail::g_wanted.store(on, std::memory_order_relaxed); }
// The menu's card does not take the scene's pictures: nobody waits for them, and the menu has the picture that is kept.
inline bool refused() { return detail::g_refused.load(std::memory_order_relaxed); }
inline void refuse() { detail::g_refused.store(true, std::memory_order_relaxed); }
// The camera stands, so the pictures are of the scene.
bool ready();
void tell_ready(); // the scene's own program
// How many of the window's pictures had the scene behind them.
inline std::uint64_t drawn() { return detail::g_drawn.load(std::memory_order_relaxed); }
// A picture of the scene out of the card, for the one that is kept. The scene's own program: `ask_still` from any thread, and
// `take` hears it once from the thread that shows.
struct Still
{
    std::vector<std::uint8_t> pixels; // 32 bits each, no gap between the lines
    std::uint32_t width = 0, height = 0;
    bool bgra = true, ten_bits = false; // ten bits of each colour, red lowest
};
void ask_still(std::function<void(Still)> take);
bool still_asked();
void give_still(Still still);
// The card that shows the menu, for the choice of who gets a live picture.
struct Card
{
    std::uint64_t memory = 0; // its own, in bytes; 0: not known yet
    bool own = false;         // a card with memory of its own, not a part of the processor
};
void tell_card(Card card);
Card card();
inline void note_drawn() { detail::g_drawn.fetch_add(1, std::memory_order_relaxed); }

} // namespace bf::split::scene
