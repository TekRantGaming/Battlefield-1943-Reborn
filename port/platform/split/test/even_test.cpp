// Both players' share of the card (even.h), with a card that is made up: it works at the first game's pictures before the second's.
#include <cstdio>
#include <deque>

#include "../even.h"

using bf::split::Even;

namespace
{

int bad = 0, count = 0;
void check(bool good, const char *what)
{
    ++count;
    if (!good)
        ++bad, std::printf("BAD: %s\n", what);
}

struct Rates
{
    double first, second;
};

// Ten seconds or more in steps of 100 us. Each game has `cpu` us of work before a picture and gives it to the card, two under way at most. Of the
// card's time the first gets all but `rest` percent while it has work there.
Rates play(bool even, int cpu1, int gpu1, int cpu2, int gpu2, int rest, int second_stops_at = 1 << 30, int seconds = 10)
{
    struct Game
    {
        int cpu, gpu, left;
        std::deque<int> card;
        std::uint64_t whole = 0;
    } a{cpu1, gpu1, cpu1, {}, 0}, b{cpu2, gpu2, cpu2, {}, 0};
    Even fair;
    constexpr int kStep = 100;
    for (int i = 0; i < seconds * 10'000; ++i)
    {
        const std::int64_t now = std::int64_t(i) * kStep + 1'000'000;
        const bool stopped = i > second_stops_at;
        const auto work = [&](Game &g, bool held, bool first) {
            if (g.left > 0)
            {
                if ((g.left -= kStep) <= 0)
                {
                    g.card.push_back(g.gpu);
                    if (first)
                        fair.picture(b.whole, !b.card.empty(), now);
                }
            }
            else if (g.card.size() < 2 && !held)
                g.left = g.cpu;
        };
        work(a, even && fair.waits(b.whole, !b.card.empty(), now), true);
        if (!stopped)
            work(b, false, false);
        Game *on = !a.card.empty() ? &a : &b;
        if (on == &a && !b.card.empty() && i % 100 < rest)
            on = &b;
        if (stopped && on == &b)
            on = &a;
        if (!on->card.empty() && (on->card.front() -= kStep) <= 0)
            on->card.pop_front(), ++on->whole;
    }
    return {double(a.whole) / seconds, double(b.whole) / seconds};
}

} // namespace

int main()
{
    const auto show = [](const char *what, Rates r) { std::printf("%-58s %6.1f and %6.1f\n", what, r.first, r.second); return r; };
    Rates r = show("a full card, the first favoured, as it was", play(false, 3000, 7500, 3000, 7500, 10));
    check(r.first > 100 && r.second < 20, "the fault is there without it");
    r = show("the same, even", play(true, 3000, 7500, 3000, 7500, 10));
    check(r.second > 55 && r.first < r.second * 1.1 && r.first + r.second > 125, "both get the same, and the card stays full");
    r = show("the first gets the whole card as long as it wants it", play(true, 3000, 7500, 3000, 7500, 0));
    check(r.second > 55 && r.first < r.second * 1.1, "both get the same there too");
    r = show("the second's picture costs twice as much", play(true, 3000, 5000, 3000, 10000, 10));
    check(r.second > 55 && r.first < r.second * 1.1, "both get the same");
    r = show("the second gives the card nothing until its picture is made", play(true, 3000, 6000, 9000, 6000, 0));
    check(r.second > 60 && r.first < r.second * 1.15, "nearly the same");
    r = show("a card with room", play(true, 4000, 1500, 4000, 1500, 10));
    const Rates free = show("a card with room, as it was", play(false, 4000, 1500, 4000, 1500, 10));
    check(r.first > free.first * 0.97 && r.second > free.second * 0.97, "nobody loses anything where the card has room");
    r = show("the second waits for its processor", play(true, 4000, 2000, 60000, 2000, 10));
    check(r.first > 230, "a slow processor of the second holds the first up not at all");
    r = show("the second stands from the middle on", play(true, 4000, 2000, 4000, 2000, 10, 50'000));
    check(r.first > 200, "a second game that stands does not stop the first");
    r = show("a full card that is shared well by itself, as it was", play(false, 3000, 5000, 3000, 6500, 50));
    const Rates kept = show("the same, even", play(true, 3000, 5000, 3000, 6500, 50));
    check(kept.first > r.first * 0.98 && kept.second > r.second * 0.98, "the first is not held where the second gets enough");
    r = show("five minutes on a full card", play(true, 3000, 7500, 3000, 7500, 10, 1 << 30, 300));
    check(r.second > 65 && r.first < r.second * 1.05, "it is let go now and then, and that costs the second nearly nothing");
    Even e;
    int at = 1'000'000;
    for (int i = 0; i < 60 && !e.held(); ++i)
        e.picture(500, true, at += 8'000);
    check(e.held() && at < 1'400'000, "it is held within 0.4 s");
    check(e.waits(500, true, at + 1'000), "and waits");
    check(!e.waits(501, true, at + 2'000), "until the second has one more");
    e.picture(501, true, at += 8'000);
    check(!e.waits(3, true, at + 1'000), "another second game begins to count anew");
    std::printf("even: %d checks, %d failed\n", count, bad);
    return bad ? 1 : 0;
}
