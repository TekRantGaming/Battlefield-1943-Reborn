// Split screen as this program sees it (screen.h).
#include "screen.h"

#include <algorithm>
#include <cstdint>
#include <mutex>

namespace bf::split
{

namespace detail
{
std::atomic<Role> g_role{Role::kAlone};
std::atomic<Layout> g_layout{Layout::kTopBottom};
std::atomic<View> g_view{View::kHalves};
std::atomic<int> g_players{2}, g_viewed{1};
std::atomic<bool> g_first_alone{false};
}

namespace
{
std::atomic<std::uint64_t> g_card_free{0};
std::mutex g_spread_mutex;
Spread g_spread; // under it
std::atomic<Link *> g_links[kMostPlayers - 1] = {}; // of one of the others: only the first of them, its own

bool make_link(int player, std::string *error)
{
    if (link(player))
        return true;
    auto *const made = new Link(); // its end is the program's: the other game must not outlive that
    if (!made->make(error))
    {
        delete made;
        return false;
    }
    g_links[player - 1].store(made, std::memory_order_release);
    return true;
}

// What the other games need to know of the window.
void tell()
{
    for (int i = 1; i < kMostPlayers; ++i)
        if (Block *const b = role() == Role::kFirst ? block(i) : nullptr)
        {
            b->player.store(std::uint32_t(i));
            b->players.store(std::uint32_t(players()));
            b->layout.store(std::uint32_t(fitting(layout(), players())));
        }
}
}

Layout fitting(Layout layout, int players)
{
    if (layout == Layout::kScreens)
        return layout;
    if (players >= 4)
        return Layout::kQuarters;
    return players < 3 && layout == Layout::kQuarters ? Layout::kTopBottom : layout;
}

Part part(Layout layout, int players, std::uint32_t width, std::uint32_t height, int player)
{
    if (layout == Layout::kScreens)
    {
        if (const Spread over = spread(); over.players == players && over.window.width == width && over.window.height == height &&
                                          player >= 0 && player < players)
            return over.parts[player];
        layout = Layout::kTopBottom;
    }
    layout = fitting(layout, players);
    const std::uint32_t line = std::max(2u, (height / 540u) * 2u);
    // Even: the render targets have half and quarter sizes.
    const auto half = [line](std::uint32_t whole) { return whole > line + 32 ? ((whole - line) / 2) & ~1u : whole / 2; };
    // Which halves of the window it has, across and down: 0 all of it, 1 the first, 2 the last.
    int across = 0, down = 0;
    if (layout == Layout::kQuarters)
        across = player % 2 + 1, down = player / 2 + 1;
    else
    {
        int &first = layout == Layout::kLeftRight ? across : down, &other = layout == Layout::kLeftRight ? down : across;
        first = player ? 2 : 1;
        if (players == 3 && player)
            other = player;
    }
    Part out{0, 0, across ? half(width) : width, down ? half(height) : height};
    if (across == 2)
        out.x = std::int32_t(width - out.width);
    if (down == 2)
        out.y = std::int32_t(height - out.height);
    return out;
}

Spread spread_over(const std::vector<Part> &monitors, int main, int players)
{
    Spread out;
    const int count = int(monitors.size());
    if (count < 2 || main < 0 || main >= count || players < 2 || players > kMostPlayers)
        return out;
    const auto far = [&](int i) {
        const Part &a = monitors[std::size_t(main)], &b = monitors[std::size_t(i)];
        const std::int64_t x = (std::int64_t(b.x) * 2 + b.width) - (std::int64_t(a.x) * 2 + a.width);
        const std::int64_t y = (std::int64_t(b.y) * 2 + b.height) - (std::int64_t(a.y) * 2 + a.height);
        return x * x + y * y;
    };
    std::vector<int> used;
    for (int i = 0; i < count; ++i)
        if (i != main)
            used.push_back(i);
    std::stable_sort(used.begin(), used.end(), [&](int a, int b) { return far(a) < far(b); });
    used.resize(std::size_t(std::min(count, players) - 1));
    std::stable_sort(used.begin(), used.end(), [&](int a, int b) {
        const Part &l = monitors[std::size_t(a)], &r = monitors[std::size_t(b)];
        return l.x != r.x ? l.x < r.x : l.y < r.y;
    });
    used.insert(used.begin(), main);
    std::int32_t left = INT32_MAX, top = INT32_MAX, right = INT32_MIN, bottom = INT32_MIN;
    for (const int i : used)
    {
        const Part &at = monitors[std::size_t(i)];
        if (!at.width || !at.height)
            return out;
        left = std::min(left, at.x), top = std::min(top, at.y);
        right = std::max(right, at.x + std::int32_t(at.width)), bottom = std::max(bottom, at.y + std::int32_t(at.height));
    }
    out.window = {left, top, std::uint32_t(right - left), std::uint32_t(bottom - top)};
    const int last = int(used.size()) - 1, share = players - last; // so many have the last monitor
    for (int i = 0; i < players; ++i)
    {
        const Part &at = monitors[std::size_t(used[std::size_t(std::min(i, last))])];
        Part own{0, 0, at.width, at.height};
        if (i >= last && share > 1)
            own = part(at.width > at.height * 2 ? Layout::kLeftRight : Layout::kTopBottom, share, at.width, at.height, i - last);
        own.x += at.x - left, own.y += at.y - top;
        out.parts[i] = own;
    }
    out.players = players;
    return out;
}

void set_spread(const Spread &spread)
{
    std::lock_guard lock(g_spread_mutex);
    g_spread = spread;
}

Spread spread()
{
    std::lock_guard lock(g_spread_mutex);
    return g_spread;
}

Part match_part(std::uint32_t width, std::uint32_t height, int player)
{
    if (layout() == Layout::kScreens && player >= 0 && player < players())
        if (const Spread over = spread(); over.players == players())
            return over.parts[player];
    if (player == 0 && detail::g_first_alone.load(std::memory_order_relaxed))
        return {0, 0, width, height};
    return part(layout(), players(), width, height, player);
}

Link *link(int player)
{
    const int at = role() == Role::kSecond ? 0 : player - 1;
    return at < 0 || at >= kMostPlayers - 1 ? nullptr : g_links[at].load(std::memory_order_acquire);
}

bool begin_first(Layout layout, std::string *error)
{
    if (role() == Role::kSecond)
    {
        if (error)
            *error = "this is the second game of a split screen itself";
        return false;
    }
    if (!make_link(1, error))
        return false;
    detail::g_layout.store(layout);
    detail::g_players.store(2);
    detail::g_role.store(Role::kFirst);
    tell();
    return true;
}

void set_layout(Layout layout)
{
    detail::g_layout.store(layout);
    tell();
}

bool set_players(int players, std::string *error)
{
    players = std::clamp(players, 2, kMostPlayers);
    for (int i = 1; i < players; ++i)
        if (!make_link(i, error))
            return false;
    detail::g_players.store(players);
    tell();
    for (int i = players; i < kMostPlayers; ++i)
        if (Link *const l = link(i))
            l->end(1000);
    return true;
}

void set_view(View view, int player)
{
    detail::g_viewed.store(player);
    detail::g_view.store(view);
    for (int i = 1; i < kMostPlayers; ++i)
        if (Block *const b = block(i))
            b->view.store(std::uint32_t(view == View::kSecond && i != player ? View::kFirst : view));
}

void set_alone(bool on) { detail::g_first_alone.store(on, std::memory_order_relaxed); }

void tell_card_free(std::uint64_t bytes) { g_card_free.store(bytes, std::memory_order_relaxed); }
std::uint64_t card_free() { return g_card_free.load(std::memory_order_relaxed); }

int everybody()
{
    if (role() == Role::kSecond)
        return block() ? int(block()->players.load(std::memory_order_relaxed)) : 1;
    return role() == Role::kFirst ? players() : 1;
}

View view()
{
    if (role() != Role::kSecond)
        return detail::g_view.load(std::memory_order_relaxed);
    const Block *const b = block();
    return b ? View(b->view.load(std::memory_order_relaxed)) : View::kHalves;
}

Part others_part(std::uint32_t width, std::uint32_t height, int player)
{
    if (view() == View::kSecond && viewed() == player)
        return {0, 0, width, height};
    return view() == View::kHalves ? part(layout(), players(), width, height, player) : match_part(width, height, player);
}

bool free_part(std::uint32_t width, std::uint32_t height, Part &out)
{
    if (role() != Role::kFirst || players() != 3 || view() != View::kHalves || fitting(layout(), 3) != Layout::kQuarters)
        return false;
    out = part(Layout::kQuarters, 3, width, height, 3);
    return true;
}

bool over_all(std::uint32_t width, std::uint32_t height, Part &own)
{
    if (role() != Role::kFirst || view() != View::kHalves)
        return false;
    Part free;
    own = part(layout(), players(), width, height, 0);
    return own.x || own.y || free_part(width, height, free);
}

void end_first()
{
    if (role() != Role::kFirst)
        return;
    detail::g_role.store(Role::kAlone);
    // All of them close at once. (The menu stands so long at the most: their settings are saved first.)
    for (int i = 1; i < kMostPlayers; ++i)
        if (Block *const b = block(i))
            b->asks.fetch_or(kAskEnd);
    for (int i = 1; i < kMostPlayers; ++i)
        if (Link *const l = link(i))
        {
            l->end(1000);
            l->block()->asks.fetch_and(~std::uint32_t(kAskEnd));
        }
}

bool begin_second(std::string *error)
{
    if (!Link::is_second())
        return false;
    auto *const made = new Link();
    if (!made->open(error))
    {
        delete made;
        return false;
    }
    g_links[0].store(made, std::memory_order_release);
    detail::g_role.store(Role::kSecond);
    return true;
}

Part own_part(std::uint32_t width, std::uint32_t height)
{
    switch (role())
    {
    case Role::kFirst: return view() == View::kHalves ? part(layout(), players(), width, height, 0) : Part{0, 0, width, height};
    case Role::kSecond:
        if (const Block *const b = block())
            if (const std::uint32_t w = b->want_width.load(), h = b->want_height.load(); w && h)
                return {0, 0, w, h};
        [[fallthrough]];
    default: return {0, 0, width, height};
    }
}

} // namespace bf::split
