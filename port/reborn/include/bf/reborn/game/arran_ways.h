// The ways of the Isle of Arran as they look from near by (docs/r2d/arran.md): wheel tracks on roads, one pair of ruts on a jeep's track, a
// trodden trail on a footpath. They are strips over the ground like the other seas' roads, and wear three pictures of our own
// (make_tracks.py) in the place of the ones that the game's roads have. What is a way by its colour lies in the ground itself.
//
// The text gives a way in pieces. Here they become whole lines: pieces that meet go on as one, and where ways meet or cross only the
// first one's tracks go through. The other one's fade out before it, and so do all tracks at an open end.
#pragma once

#include "arran_pack.h"
#include "large_level.h"

#include <utility>

namespace bf::reborn::large::arran
{

inline double step(double v, double a, double b) { const double t = std::clamp((v - a) / (b - a), 0.0, 1.0); return t * t * (3 - 2 * t); }

// Where in the pictures each kind of way lies (in parts of their width), how wide that is in metres, how far from the middle its earth
// reaches, and over how many metres it ends. One round of the pictures is 20 m of way; the game's programs take one for 4 m.
struct Wear { const char *kind; double from, part, wide, reach, end; };
inline constexpr std::array<Wear, 3> kWears{{{"dirt", 0, .5, 4.4, 1.9, 7}, {"track", .5, .375, 3, 1, 7}, {"path", .875, .125, 2.2, .6, 4}}};
inline constexpr double kRound = 20, kGameRound = 4;

struct Way
{
    size_t kind;                             // a place in kWears: the first ones go through where ways meet
    std::vector<std::array<double, 2>> line; // a point each metre
    std::array<int, 2> next{-1, -1};         // the way of another kind that it goes over into, at its start and at its end
};

inline std::vector<Way> ways_of(const Layout &l)
{
    using Point = std::array<double, 2>;
    struct End { double x, z, dx, dz; int to = -1; }; // each piece has two: 2 * its number, and one more for its last point. d: into the piece
    std::vector<End> ends;
    std::vector<size_t> kind;
    for (const Road &q : l.roads)
    {
        size_t k = 0;
        while (k + 1 < kWears.size() && q.kind != kWears[k].kind) ++k;
        kind.push_back(k);
        for (int e = 0; e < 2; ++e)
        {
            const Point &a = e ? q.way.back() : q.way.front();
            Point b = a;
            for (size_t n = 1; n < q.way.size() && std::hypot(b[0] - a[0], b[1] - a[1]) < 3; ++n) b = e ? q.way[q.way.size() - 1 - n] : q.way[n];
            const double d = std::max(1e-9, std::hypot(b[0] - a[0], b[1] - a[1]));
            ends.push_back({a[0], a[1], (b[0] - a[0]) / d, (b[1] - a[1]) / d});
        }
    }
    // Which ends go on into each other: the straightest pair of a kind first, a sharp turn only where no third one comes in.
    auto near_by = [&](size_t a, size_t b) { return std::hypot(ends[a].x - ends[b].x, ends[a].z - ends[b].z) < 1; };
    struct Pair { double how; size_t a, b; };
    std::vector<Pair> pairs, over;
    for (size_t a = 0; a < ends.size(); ++a)
        for (size_t b = a + 1; b < ends.size(); ++b)
        {
            if (a / 2 == b / 2 || !near_by(a, b)) continue;
            size_t here = 0;
            for (size_t c = 0; c < ends.size(); ++c) here += near_by(a, c);
            const double turn = ends[a].dx * ends[b].dx + ends[a].dz * ends[b].dz; // -1: straight on
            if (kind[a / 2] != kind[b / 2]) { if (turn < -.5) over.push_back({turn, a, b}); }
            else if (turn < (here == 2 ? .6 : -.3)) pairs.push_back({turn + .3 * double(kind[a / 2]), a, b});
        }
    auto sorted = [](std::vector<Pair> &q) { std::stable_sort(q.begin(), q.end(), [](const Pair &a, const Pair &b) { return a.how < b.how; }); };
    sorted(pairs), sorted(over);
    for (const Pair &q : pairs) if (ends[q.a].to < 0 && ends[q.b].to < 0) ends[q.a].to = int(q.b), ends[q.b].to = int(q.a);
    // The lines, each from an end that goes on into nothing; then the rings.
    std::vector<Way> ways;
    std::vector<std::array<size_t, 2>> open; // the two ends of each
    std::vector<uint8_t> done(l.roads.size(), 0);
    for (int ring = 0; ring < 2; ++ring)
        for (size_t first = 0; first < ends.size(); ++first)
        {
            if (done[first / 2] || (!ring && ends[first].to >= 0)) continue;
            std::vector<Point> all;
            size_t at = first;
            for (;;)
            {
                const Road &q = l.roads[at / 2];
                done[at / 2] = 1;
                std::vector<Point> way = q.way;
                if (at % 2) std::reverse(way.begin(), way.end());
                all.insert(all.end(), way.begin() + (all.empty() ? 0 : 1), way.end());
                at ^= 1; // its other end
                if (ends[at].to < 0 || done[size_t(ends[at].to) / 2]) break;
                at = size_t(ends[at].to);
            }
            ways.push_back({kind[first / 2], Sea::rounded(all)}), open.push_back({first, at});
        }
    for (const Pair &q : over)
        for (size_t a = 0; a < ways.size(); ++a) for (size_t b = 0; b < ways.size(); ++b) for (size_t i = 0; i < 2; ++i) for (size_t j = 0; j < 2; ++j)
            if (a != b && open[a][i] == q.a && open[b][j] == q.b && ends[q.a].to < 0 && ends[q.b].to < 0 && ways[a].next[i] < 0 && ways[b].next[j] < 0) ways[a].next[i] = int(b), ways[b].next[j] = int(a);
    // The pictures' light takes a way for one that runs south (the programs know no other): so most of it does.
    std::vector<size_t> order(ways.size()), place(ways.size());
    for (size_t k = 0; k < order.size(); ++k) order[k] = k;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return ways[a].kind != ways[b].kind ? ways[a].kind < ways[b].kind : ways[a].line.size() > ways[b].line.size(); });
    for (size_t k = 0; k < order.size(); ++k) place[order[k]] = k;
    std::vector<Way> o;
    for (size_t k : order)
    {
        Way w = std::move(ways[k]);
        for (int &n : w.next) if (n >= 0) n = int(place[size_t(n)]);
        if (w.line.back()[1] < w.line.front()[1]) std::reverse(w.line.begin(), w.line.end()), std::swap(w.next[0], w.next[1]);
        o.push_back(std::move(w));
    }
    return o;
}

// How much of a way's tracks is there, 0 to 1, for each point of its line: nothing at its ends, and nothing beside a way that goes through.
inline std::vector<double> there(const std::vector<Way> &ways, size_t of, const Layout &l)
{
    const Way &w = ways[of];
    const Wear &is = kWears[w.kind];
    const size_t n = w.line.size();
    auto off = [](const Way &v, double x, double z, size_t from, size_t to) { // metres from a part of a way's middle
        double least = 1e9;
        for (size_t m = from; m < to; ++m)
        {
            const double a = v.line[m][0] - x, b = v.line[m][1] - z, d = a * a + b * b;
            least = std::min(least, d);
            if (d > 90000) m += 200; // far off: no point of it is near for a while
        }
        return std::sqrt(least);
    };
    // Whether an end of one comes upon the middle of another: then the other one goes through there, whatever it is.
    auto comes_upon = [&](const Way &v, size_t e, const Way &other) {
        const auto &p = e ? v.line.back() : v.line.front();
        return other.line.size() > 30 && off(other, p[0], p[1], 15, other.line.size() - 15) < kWears[other.kind].reach + 3;
    };
    std::vector<double> o(n, 1);
    for (size_t e = 0; e < 2; ++e)
    {
        const auto &p = e ? w.line.back() : w.line.front();
        double over = w.next[e] >= 0 ? 4 : is.end;
        for (const Put &q : l.puts) if (q.what.find("bridge") != std::string::npos && std::hypot(q.x - p[0], q.z - p[1]) < 30) over = 2; // up to the bridge's stones
        for (size_t k = 0; k < n; ++k) o[k] = std::min(o[k], step(double(e ? n - 1 - k : k), 0, over));
    }
    for (size_t j = 0; j < ways.size(); ++j)
    {
        const Way &v = ways[j];
        const bool upon[2] = {j != of && comes_upon(w, 0, v), j != of && comes_upon(w, 1, v)}, under[2] = {j != of && comes_upon(v, 0, w), j != of && comes_upon(v, 1, w)};
        for (size_t k = 0; k < n; ++k)
        {
            const size_t back = n - 1 - k;
            const double x = w.line[k][0], z = w.line[k][1];
            bool yields = j < of || (upon[0] && k < 60) || (upon[1] && back < 60);
            for (size_t e = 0; e < 2; ++e) if (under[e]) { const auto &p = e ? v.line.back() : v.line.front(); yields = yields && std::hypot(p[0] - x, p[1] - z) > 60; }
            if ((w.next[0] == int(j) && k < 60) || (w.next[1] == int(j) && back < 60)) yields = false;
            if (j == of) yields = w.kind != 2 && (k <= 25 || back <= 25); // only its ends can come upon its own middle
            if (!yields) continue;
            const double gap = (j == of ? std::min(off(v, x, z, 0, k > 40 ? k - 40 : 0), off(v, x, z, std::min(n, k + 40), n)) : off(v, x, z, 0, v.line.size())) - kWears[v.kind].reach;
            o[k] = std::min(o[k], w.kind == 2 ? step(gap, .2, 2.5) : step(gap, 3, 10));
        }
    }
    return o;
}

inline void lay_ways(const Sea &sea, int far, const Ground::Decal *kind, Ground::Decals &all)
{
    const std::vector<Way> ways = ways_of(sea.places);
    const size_t each = far ? 4 : 1;
    for (size_t a = 0; a < ways.size(); ++a)
    {
        const auto &line = ways[a].line;
        const Wear &is = kWears[ways[a].kind];
        const std::vector<double> much = there(ways, a, sea.places);
        const int n = std::max(2, int(std::ceil(is.wide / double(each))));
        std::vector<Corner> o;
        for (size_t k = 0; k < line.size(); k = k + 1 == line.size() ? k + 1 : std::min(line.size() - 1, k + each))
        {
            const auto &p = line[k ? k - 1 : 0], &q = line[std::min(k + 1, line.size() - 1)];
            const double dx = q[0] - p[0], dz = q[1] - p[1], d = std::max(1e-9, std::hypot(dx, dz));
            for (int i = 0; i <= n; ++i)
            {
                const double u = double(i) / n, off = (u - .5) * is.wide;
                o.push_back({line[k][0] + dz / d * off, line[k][1] - dx / d * off, is.from + is.part * u, (double(k) + 7.3 * double(a)) * kGameRound / kRound, much[k]});
            }
        }
        // Where nothing of it is to be seen there is no strip.
        const size_t across = size_t(n) + 1, rows = o.size() / across;
        auto bare = [&](size_t r) { return o[r * across].thick < .004 && o[(r + 1) * across].thick < .004; };
        for (size_t from = 0, to; from + 1 < rows; from = to)
        {
            to = from + 1;
            if (bare(from)) continue;
            while (to + 1 < rows && !bare(to)) ++to;
            lay_sheet(sea, kind, std::vector<Corner>(o.begin() + ptrdiff_t(from * across), o.begin() + ptrdiff_t((to + 1) * across)), across, all);
        }
    }
}

// Bare earth on a floor or a yard: out of the trodden trail's middle, there and back again from one column of corners to the next.
inline std::array<double, 2> earth_at(size_t column, double x, double z)
{
    return {kWears[2].from + kWears[2].part * (column % 2 ? .6 : .4), (z + x * .6) * kGameRound / kRound};
}
inline constexpr OwnWays kOwnWays{earth_at, lay_ways};

// The three pictures, in the place of the ones that the game's roads have: how the ground leans, how pale it is, how much of it there is.
inline void put_tracks(std::vector<bf1943::lvl::OutEntry> &entries)
{
    const SharedPack held = shared_pack();
    const Pack &pack = *held;
    static constexpr std::array<std::pair<const char *, const char *>, 3> kNames{{{"TRKN", "tiretracks_02_n"}, {"TRKD", "dirt_road_01"}, {"TRKM", "road_masks_01_rgbm"}}};
    for (size_t k = 0; k < kNames.size(); ++k)
    {
        const std::vector<uint8_t> &b = pack.tracks[k];
        const std::string name = std::string("textures/terrain/roads/") + kNames[k].second + ".res";
        int found = 0;
        for (auto &e : entries)
            if (bf1943::lvl::Lower(e.name) == name)
            {
                need(e.bytes.size() > 92 && be32(&e.bytes[0]) == 3 && be32(&e.bytes[4]) == 0 && be32(&e.bytes[8]) == be32(&b[0]), "a road's picture is not as known");
                e.bytes.resize(92); // its head says how it is packed; the size, how many sizes and how many bytes are ours
                set32(&e.bytes[16], be32(&b[4])), set32(&e.bytes[20], be32(&b[8])), set32(&e.bytes[28], be32(&b[12])), set32(&e.bytes[32], uint32_t(b.size() - 16));
                e.bytes.insert(e.bytes.end(), b.begin() + 16, b.end());
                ++found;
            }
        need(found == 1, "a road's picture is missing");
    }
}

} // namespace bf::reborn::large::arran
