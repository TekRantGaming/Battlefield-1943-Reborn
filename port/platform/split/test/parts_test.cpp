// The parts of a window for two to four players: inside of it, none over another, together all of it but the dark lines, and for two
// players what it always was.
#include <cstdint>
#include <cstdio>
#include <vector>

#include "../screen.h"

using namespace bf::split;

namespace
{
int g_checks = 0, g_failed = 0;
void check(bool good, const char *what, Layout layout, int players, std::uint32_t w, std::uint32_t h)
{
    ++g_checks;
    if (!good && ++g_failed < 20)
        std::printf("FAILED: %s (layout %u, %d players, %u x %u)\n", what, unsigned(layout), players, w, h);
}
} // namespace

int main()
{
    static constexpr std::uint32_t kSizes[][2] = {{1920, 1080}, {3840, 2160}, {1280, 720}, {1366, 768}, {2560, 1080}, {3440, 1440}, {1281, 801}, {640, 480}};
    for (const auto &size : kSizes)
        for (const Layout layout : {Layout::kTopBottom, Layout::kLeftRight, Layout::kQuarters})
            for (int players = 2; players <= kMostPlayers; ++players)
            {
                const std::uint32_t w = size[0], h = size[1];
                std::vector<std::uint8_t> seen(std::size_t(w) * h);
                const int parts = fitting(layout, players) == Layout::kQuarters ? 4 : players;
                bool inside = true, twice = false;
                std::uint64_t covered = 0;
                for (int i = 0; i < parts; ++i)
                {
                    const Part p = part(layout, players, w, h, i);
                    inside = inside && p.x >= 0 && p.y >= 0 && p.width && p.height && p.x + p.width <= w && p.y + p.height <= h;
                    for (std::uint32_t y = 0; inside && y < p.height; ++y)
                        for (std::uint32_t x = 0; x < p.width; ++x)
                        {
                            std::uint8_t &at = seen[(p.y + y) * std::size_t(w) + p.x + x];
                            twice = twice || at;
                            covered += !at;
                            at = 1;
                        }
                }
                check(inside, "a part leaves the window", layout, players, w, h);
                check(!twice, "two parts lie over each other", layout, players, w, h);
                check(std::uint64_t(w) * h - covered <= 12ull * (w + h), "more than the lines is left out", layout, players, w, h);
                check(players != 4 || fitting(layout, players) == Layout::kQuarters, "four players have no quarters", layout, players, w, h);
                check(players != 2 || fitting(layout, players) != Layout::kQuarters, "two players have quarters", layout, players, w, h);
            }
    // Monitors: players apart from each other, everybody inside of the window, the first where they are.
    using Desk = std::vector<Part>;
    const Desk desks[] = {{{0, 0, 1920, 1080}, {1920, 0, 1920, 1080}},
                          {{0, 0, 3840, 2160}, {-1920, 700, 1920, 1080}},
                          {{0, 0, 2560, 1440}, {2560, -300, 1440, 2560}, {-1920, 200, 1920, 1080}},
                          {{0, 0, 1920, 1080}, {1920, 0, 1920, 1080}, {3840, 0, 1920, 1080}, {0, -1080, 1920, 1080}},
                          {{0, 0, 1920, 1080}, {1920, 0, 1920, 1080}, {3840, 0, 1920, 1080}, {5760, 0, 1920, 1080}, {7680, 0, 1920, 1080}}};
    for (const Desk &desk : desks)
        for (int main = 0; main < int(desk.size()); ++main)
            for (int players = 2; players <= kMostPlayers; ++players)
            {
                const Spread over = spread_over(desk, main, players);
                const auto say = [&](bool good, const char *what) {
                    check(good, what, Layout::kScreens, players, std::uint32_t(desk.size()), std::uint32_t(main));
                };
                say(over.players == players, "monitors do not fit");
                const Part &first = over.parts[0], &on = desk[std::size_t(main)];
                say(first.x + over.window.x == on.x && first.y + over.window.y == on.y, "player 1 is not on their monitor");
                say(first.width == on.width && first.height == on.height, "player 1 has not all of it");
                for (int i = 0; i < players; ++i)
                {
                    const Part &a = over.parts[i];
                    say(a.x >= 0 && a.y >= 0 && a.x + a.width <= over.window.width && a.y + a.height <= over.window.height, "outside of the window");
                    int whole = 0;
                    for (const Part &m : desk)
                        whole += a.x + over.window.x >= m.x && a.y + over.window.y >= m.y &&
                                 a.x + over.window.x + std::int64_t(a.width) <= m.x + std::int64_t(m.width) &&
                                 a.y + over.window.y + std::int64_t(a.height) <= m.y + std::int64_t(m.height);
                    say(whole == 1, "a picture lies over two monitors");
                    for (int j = 0; j < i; ++j)
                    {
                        const Part &b = over.parts[j];
                        say(a.x + std::int64_t(a.width) <= b.x || b.x + std::int64_t(b.width) <= a.x ||
                                a.y + std::int64_t(a.height) <= b.y || b.y + std::int64_t(b.height) <= a.y, "two pictures lie over each other");
                    }
                }
                // In force for a window of that size, and for no other.
                set_spread(over);
                say(part(Layout::kScreens, players, over.window.width, over.window.height, 1) == over.parts[1], "not in force");
                say(part(Layout::kScreens, players, 1280, 720, 1) == part(Layout::kTopBottom, players, 1280, 720, 1), "in force for another window");
            }
    check(!spread_over({{0, 0, 1920, 1080}}, 0, 2), "one monitor is enough", Layout::kScreens, 2, 1920, 1080);
    set_spread({});
    check(part(Layout::kScreens, 4, 1920, 1080, 3) == part(Layout::kQuarters, 4, 1920, 1080, 3), "no way back", Layout::kScreens, 4, 1920, 1080);
    // The first player alone in the middle of a match: the whole window, and the half again when somebody comes back.
    const Part whole{0, 0, 1920, 1080}, half = match_part(1920, 1080, 0), theirs = match_part(1920, 1080, 1);
    set_alone(true);
    check(match_part(1920, 1080, 0) == whole && match_part(1920, 1080, 1) == theirs, "alone, and not the whole window", Layout::kTopBottom, 2, 1920, 1080);
    set_alone(false);
    check(match_part(1920, 1080, 0) == half && !(half == whole), "not alone, and not the half", Layout::kTopBottom, 2, 1920, 1080);
    std::printf("parts of the window: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
