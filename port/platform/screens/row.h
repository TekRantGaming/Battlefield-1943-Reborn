// One player's picture over several monitors beside each other (docs/r2d/monitors.md): which monitors make a row, where the
// window lies over them, and what of the window belongs to the menus.
//
// The view is one flat picture as wide as the row, with the height of its angle as on one monitor. So the monitor in its
// middle shows what it shows alone, and the others add to the sides. The view's middle lies in the middle of one monitor, never
// on a frame. With an even number of monitors the picture is therefore wider than the window: what would lie on a monitor that
// is not there is drawn and not shown. A projection that begins beside the middle would save that, but every effect that goes
// from a pixel back to its place in the world would have to know it.
//
// Host C++20, no more than the standard library. The rule has no state. What is in force is told by the window's thread and
// read by any.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace bf::screens
{

struct Screen
{
    int x = 0, y = 0, width = 0, height = 0;
};

// In the window's pixels.
struct Spread
{
    int menu_x = 0; // the monitor with the view's middle: menus, HUD, loading screens
    int menu_width = 0;
    int picture_x = 0; // the game's picture, which may begin left of the window and end right of it
    int picture_width = 0;
    int width = 0, height = 0; // of the window
    explicit operator bool() const { return picture_width > 0; }
    bool operator==(const Spread &) const = default;
};

struct Row
{
    enum class Why
    {
        kFits,
        kOne,     // only one monitor
        kApart,   // none lies beside the chosen one, at about its height
        kSystem,  // the system places no windows for a program (Wayland)
    };
    Why why = Why::kOne;
    std::vector<int> screens; // from left to right, as places in the list that was given
    int main = -1;            // the one with the view's middle, of the same list
    Screen window;            // on the desktop
    bool cut = false;         // the monitors have unequal heights, or stand unequally: only the common part is used
    bool narrower = false;    // the view ends before the row does (kWidest)
    Spread spread;
};

// The widest view: three monitors of 16:9 beside each other, 48:9. The driver's own ways to join monitors (NVIDIA Surround, AMD
// Eyefinity) give a player the same today. A row that is wider has black at its ends.
inline constexpr double kWidest = 48.0 / 9.0;
// A neighbour belongs to the row when it shares at least this part of the height.
inline constexpr double kShared = 0.6;

// The row that `chosen` stands in.
inline Row row_of(const std::vector<Screen> &all, int chosen)
{
    Row row;
    const int count = static_cast<int>(all.size());
    if (count < 2 || chosen < 0 || chosen >= count)
        return row;
    row.screens = {chosen};
    int top = all[chosen].y, bottom = top + all[chosen].height;
    const auto take = [&](bool right) {
        const Screen &end = all[right ? row.screens.back() : row.screens.front()];
        const int edge = right ? end.x + end.width : end.x;
        for (int i = 0; i < count; ++i)
        {
            const Screen &next = all[i];
            if ((right ? next.x : next.x + next.width) != edge || next.width <= 0 ||
                std::find(row.screens.begin(), row.screens.end(), i) != row.screens.end())
                continue;
            const int up = std::max(top, next.y), down = std::min(bottom, next.y + next.height);
            if (down - up < kShared * std::max(all[chosen].height, next.height))
                continue;
            top = up, bottom = down;
            row.screens.insert(right ? row.screens.end() : row.screens.begin(), i);
            return true;
        }
        return false;
    };
    while (take(true))
        ;
    while (take(false))
        ;
    const int number = static_cast<int>(row.screens.size());
    if (number < 2)
    {
        row.why = Row::Why::kApart;
        return row;
    }
    row.why = Row::Why::kFits;
    // The middle one. Of an even number the chosen one, when it is one of the two in the middle.
    const int half = number / 2;
    row.main = row.screens[half];
    if (number % 2 == 0 && row.screens[half] != chosen)
        row.main = row.screens[half - 1];
    const Screen &first = all[row.screens.front()], &last = all[row.screens.back()], &main = all[row.main];
    row.window = {first.x, top, last.x + last.width - first.x, bottom - top};
    for (const int i : row.screens)
        row.cut = row.cut || all[i].y != top || all[i].height != bottom - top;
    Spread &spread = row.spread;
    spread.width = row.window.width, spread.height = row.window.height;
    spread.menu_x = main.x - first.x, spread.menu_width = main.width;
    // As far to both sides as the farther end of the row.
    const int twice = 2 * spread.menu_x + main.width; // the middle, twice, so that nothing is rounded
    int wide = std::max(twice, 2 * spread.width - twice);
    const int widest = static_cast<int>(kWidest * spread.height + 0.5);
    if (wide > widest)
        wide = std::max(widest, main.width);
    wide -= (twice - wide) % 2 != 0 ? 1 : 0; // the left edge on a whole pixel
    spread.picture_width = wide;
    spread.picture_x = (twice - wide) / 2;
    row.narrower = spread.picture_x > 0 || spread.picture_x + wide < spread.width - 1;
    return row;
}

namespace detail
{
inline std::mutex g_mutex;
inline Spread g_spread;
inline std::atomic<bool> g_on{false};
inline std::atomic<std::uint32_t> g_shape{0};
} // namespace detail

// In force: the window lies over a row. None: false in its bool.
inline Spread spread()
{
    if (!detail::g_on.load(std::memory_order_acquire))
        return {};
    std::lock_guard lock(detail::g_mutex);
    return detail::g_spread;
}
inline void set_spread(const Spread &now)
{
    std::lock_guard lock(detail::g_mutex);
    detail::g_spread = now;
    detail::g_on.store(static_cast<bool>(now), std::memory_order_release);
}
// The same, for a window of that size: a spread of another size is of a window that is just changing.
inline Spread spread_of(std::uint32_t width, std::uint32_t height)
{
    const Spread now = spread();
    return now && now.width == static_cast<int>(width) && now.height == static_cast<int>(height) ? now : Spread{};
}

// Counts how often the player gave the game other monitors. With each the picture takes the shape of its new place; when only a
// window is pulled larger it keeps the one it has.
inline std::uint32_t shape() { return detail::g_shape.load(std::memory_order_relaxed); }
inline void shape_again() { detail::g_shape.fetch_add(1, std::memory_order_relaxed); }

} // namespace bf::screens
