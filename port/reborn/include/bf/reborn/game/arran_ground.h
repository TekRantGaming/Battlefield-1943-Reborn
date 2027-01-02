// The ground's file of the Isle of Arran (docs/r2d/arran.md): its own heights and its own painted ground, in the frame of Wake Island's
// file, whose sea reaches far beyond it. Every byte of it is the same on every PC.
#pragma once

#include "arran_burns.h"
#include "arran_light.h"
#include "arran_floors.h"
#include "arran_pack.h"
#include "arran_ways.h"
#include "large_level.h"

namespace bf::reborn::large::arran
{

// The coarse heights. The game takes what hides behind a hill out of the picture by them, so their faces never stand over the ground:
// each point lies as far under its height as the faces round it would stand out.
inline void put_coarse(const std::vector<uint16_t> &h, Bytes &field)
{
    constexpr int N = Ground::N;
    auto H = [&](int c, int r) { return int(h[size_t(std::min(r, N - 1)) * N + std::min(c, N - 1)]); };
    for (int n : {2, 3, 5, 9, 17, 33, 65, 129, 257})
    {
        const int m = n - 1, step = N / m;
        std::vector<double> under(size_t(n) * n, 0);
        for (int r = 0; r < m; ++r)
            for (int c = 0; c < m; ++c)
            {
                const double a = H(c * step, r * step), b = H((c + 1) * step, r * step), d = H(c * step, (r + 1) * step), e = H((c + 1) * step, (r + 1) * step);
                double over = 0;
                for (int j = 0; j <= step; ++j)
                {
                    const double y = double(j) / step;
                    for (int i = 0; i <= step; ++i)
                    {
                        const double x = double(i) / step, is = H(c * step + i, r * step + j);
                        const double flat = a * (1 - x) * (1 - y) + b * x * (1 - y) + d * (1 - x) * y + e * x * y;       // however the face is cut
                        const double one = x + y <= 1 ? a + (b - a) * x + (d - a) * y : e + (d - e) * (1 - x) + (b - e) * (1 - y);
                        const double two = x >= y ? a + (b - a) * x + (e - b) * y : a + (e - d) * x + (d - a) * y;
                        over = std::max(over, std::max({flat, one, two}) - is);
                    }
                }
                for (int j = 0; j < 2; ++j) for (int i = 0; i < 2; ++i) { double &u = under[size_t(r + j) * n + c + i]; u = std::max(u, over); }
            }
        for (int r = 0; r < n; ++r)
            for (int c = 0; c < n; ++c) put16(field, uint32_t(std::clamp(int(std::floor(H(c * step, r * step) - under[size_t(r) * n + c])), 0, 65535)));
    }
}

// What grows on the land, by the number that each patch of 16 m has in the pack (paint_land.py, GROWTH). A patch has up to four kinds, the
// game's own or ours (arran_plants.h): the mesh, how many stand along a metre, the smallest and the largest (times the mesh), how far the
// wind moves one (times its height) and how far it is seen. Bracken stands less in rows than the game's grass. Grass takes the ground's own colour (arran_colour.h), heather and bracken have
// colours of their own. No more than 10,240 plants are drawn in all, and no more than 16 kinds stand in a patch.
struct Growing { const char *mesh; float many, small, large, wind, far; };
inline constexpr const char *kBeach = "Objects/UnderGrowth/Beach_grass_01_Mesh", *kMoorGrass = "Objects/Arran/Plants/Undergrowth/Moor_Grass_01_Mesh", *kStraw = "Objects/Arran/Plants/Undergrowth/Moor_Grass_02_Mesh",
                            *kHeather = "Objects/Arran/Plants/Undergrowth/Heather_01_Mesh", *kHeath = "Objects/Arran/Plants/Undergrowth/Heather_02_Mesh", *kBracken = "Objects/Arran/Plants/Undergrowth/Bracken_01_Mesh",
                            *kRush = "Objects/Arran/Plants/Undergrowth/Rush_01_Mesh", *kThistle = "Objects/Arran/Plants/Undergrowth/Thistle_01_Mesh",
                            *kFoxglove = "Objects/Arran/Plants/Undergrowth/Foxglove_01_Mesh", *kCotton = "Objects/Arran/Plants/Undergrowth/Cotton_Grass_01_Mesh";
// None is higher than half a metre, but for a few thistles and foxgloves, which are thin: a soldier who lies in it is not hidden from players,
// for bots see through it.
inline constexpr uint8_t kLawn = 1;
inline constexpr std::array<std::array<Growing, 4>, 22> kGrowing{{
    {}, // nothing
    // lawn, round houses, roads, flags and stations
    {{{kBeach, .7f, 22, 34, .1f, 50}}},
    // meadow
    {{{kBeach, 1, 34, 50, .1f, 55}, {kMoorGrass, .3f, .52f, .68f, .1f, 55}, {kBracken, .08f, .8f, 1.05f, .05f, 60}}},
    // meadow with moor grass
    {{{kBeach, .7f, 32, 46, .1f, 55}, {kMoorGrass, .6f, .52f, .68f, .1f, 55}, {kStraw, .3f, .5f, .68f, .1f, 55}, {kHeath, .12f, .8f, 1.1f, .03f, 60}}},
    // moor
    {{{kMoorGrass, .8f, .5f, .68f, .1f, 55}, {kStraw, .6f, .5f, .68f, .1f, 55}, {kHeath, .22f, .8f, 1.15f, .03f, 60}, {kHeather, .1f, .7f, .95f, .03f, 60}}},
    // moor with some heather
    {{{kStraw, .75f, .5f, .68f, .1f, 55}, {kMoorGrass, .5f, .5f, .68f, .1f, 55}, {kHeath, .25f, .8f, 1.2f, .03f, 60}, {kHeather, .2f, .7f, 1, .03f, 60}}},
    // moor with heather
    {{{kStraw, .8f, .48f, .66f, .1f, 55}, {kHeather, .32f, .75f, 1.05f, .03f, 60}, {kHeath, .27f, .8f, 1.2f, .03f, 60}, {kMoorGrass, .25f, .5f, .66f, .1f, 55}}},
    // heather
    {{{kHeather, .43f, .75f, 1.1f, .03f, 60}, {kHeath, .3f, .8f, 1.2f, .03f, 60}, {kStraw, .6f, .48f, .64f, .1f, 55}}},
    // bracken
    {{{kBracken, .7f, .8f, 1.06f, .05f, 60}, {kMoorGrass, .8f, .52f, .68f, .1f, 55}, {kHeath, .15f, .8f, 1.1f, .03f, 60}}},
    // meadow with bracken
    {{{kBeach, .7f, 34, 48, .1f, 55}, {kMoorGrass, .5f, .52f, .68f, .1f, 55}, {kBracken, .42f, .8f, 1.06f, .05f, 60}}},
    // wet meadow beside the river
    {{{kBeach, .8f, 32, 46, .1f, 55}, {kRush, .4f, .58f, .75f, .06f, 60}, {kMoorGrass, .4f, .52f, .68f, .1f, 55}}},
    // steep moor: no tufts, they would lie on it
    {{{kHeath, .3f, .8f, 1.1f, .03f, 60}, {kBracken, .16f, .8f, 1.05f, .05f, 60}}},
    // steep heather
    {{{kHeather, .43f, .75f, 1.1f, .03f, 60}, {kHeath, .3f, .8f, 1.2f, .03f, 60}}},
    // lawn and meadow with a few thistles
    {{{kBeach, .7f, 22, 34, .1f, 50}, {kThistle, .15f, .7f, 1, .04f, 60}}},
    {{{kBeach, 1, 34, 50, .1f, 55}, {kMoorGrass, .3f, .52f, .68f, .1f, 55}, {kBracken, .08f, .8f, 1.05f, .05f, 60}, {kThistle, .17f, .72f, 1.05f, .04f, 60}}},
    // lawn, meadow and bracken with a few foxgloves
    {{{kBeach, .7f, 22, 34, .1f, 50}, {kFoxglove, .11f, .72f, 1, .05f, 60}}},
    {{{kBeach, 1, 34, 50, .1f, 55}, {kMoorGrass, .3f, .52f, .68f, .1f, 55}, {kBracken, .08f, .8f, 1.05f, .05f, 60}, {kFoxglove, .13f, .75f, 1.05f, .05f, 60}}},
    {{{kBracken, .6f, .8f, 1.06f, .05f, 60}, {kMoorGrass, .7f, .52f, .68f, .1f, 55}, {kHeath, .1f, .8f, 1.1f, .03f, 60}, {kFoxglove, .14f, .8f, 1.08f, .05f, 60}}},
    // lawn, meadow and moor with cotton grass
    {{{kBeach, .7f, 22, 34, .1f, 50}, {kCotton, .18f, .7f, .9f, .08f, 60}}},
    {{{kBeach, .9f, 32, 46, .1f, 55}, {kMoorGrass, .4f, .52f, .68f, .1f, 55}, {kCotton, .26f, .72f, .95f, .08f, 60}}},
    {{{kMoorGrass, .6f, .5f, .68f, .1f, 55}, {kStraw, .5f, .5f, .68f, .1f, 55}, {kHeath, .2f, .8f, 1.15f, .03f, 60}, {kCotton, .3f, .72f, .95f, .08f, 60}}},
    // moor with some bracken, round the patches of bracken
    {{{kMoorGrass, .7f, .5f, .68f, .1f, 55}, {kStraw, .5f, .5f, .68f, .1f, 55}, {kHeath, .2f, .8f, 1.15f, .03f, 60}, {kBracken, .32f, .78f, 1, .05f, 60}}},
}};
inline Ground::Mix grown(const Ground::Mix &of, const std::array<Growing, 4> &is)
{
    size_t at = 0;
    Ground::text(of.raw, at);
    const size_t name = at;
    Ground::text(of.raw, at);
    need(at + 16 < of.raw.size() && be32(&of.raw[at + 8]) == 1, "a mix of ground is not as known");
    Ground::Mix m = of;
    if (!is[0].mesh)
    {   // without the program that says where plants stand, and without plants
        m.raw.assign(of.raw.begin(), of.raw.begin() + ptrdiff_t(name)), m.raw.push_back(0);
        m.raw.insert(m.raw.end(), of.raw.begin() + ptrdiff_t(at), of.raw.begin() + ptrdiff_t(at + 8)), put32(m.raw, 0);
        return m;
    }
    // The game's list stands behind it: each kind's mesh, nothing, the program that keeps the ground's colour, 12 numbers and 2 switches. The
    // first one (its grass) is the pattern.
    need(be32(&of.raw[at + 12]) > 0, "a mix of ground is not as known");
    size_t to = at + 16;
    Ground::text(of.raw, to);
    const size_t behind = to; // the two other texts and the numbers
    Ground::text(of.raw, to), Ground::text(of.raw, to);
    need(to + 50 <= of.raw.size(), "a mix of ground is not as known");
    m.raw.assign(of.raw.begin(), of.raw.begin() + ptrdiff_t(at + 12));
    put32(m.raw, uint32_t(std::count_if(is.begin(), is.end(), [](const Growing &g) { return g.mesh != nullptr; })));
    for (const Growing &g : is)
    {
        if (!g.mesh) continue;
        m.raw.insert(m.raw.end(), g.mesh, g.mesh + std::strlen(g.mesh) + 1);
        m.raw.insert(m.raw.end(), of.raw.begin() + ptrdiff_t(behind), of.raw.begin() + ptrdiff_t(to + 50));
        uint8_t *n = &m.raw[m.raw.size() - 50];
        const std::pair<size_t, float> mine[] = {{0, g.many}, {1, g.mesh == kBracken ? 2.f : 1.f}, {4, g.small}, {5, g.small}, {6, g.large}, {7, g.large}, {10, g.wind}, {11, g.far}};
        for (const auto &[which, is_now] : mine) setf(n + which * 4, is_now);
    }
    return m;
}

// Flags and stations, x and z and how far round them the grass is a lawn's (arran_land.h).
inline std::vector<std::array<double, 3>> open_places();

inline void build_ground(Sea &sea, const std::filesystem::path &out, Report &said)
{
    constexpr int N = Ground::N, P = Ground::P, M = Ground::M, B = P / 4, T = Mask::kTile;
    const Ground &wake = sea.g[0];
    Pack pack = *shared_pack(); // a copy: some of it is changed here
    auto over = [&](int c, int r) { return sea.h[size_t(std::clamp(r, 0, N - 1)) * N + std::clamp(c, 0, N - 1)] * kUnit - kWater; }; // metres over the sea
    auto tilt = [&](int c, int r) { return std::hypot(over(c + 1, r) - over(c - 1, r), over(c, r + 1) - over(c, r - 1)) / 2; };

    // The roads and marks, near and far.
    Bytes visual;
    put32(visual, 1);
    for (int p = 0; p < 2; ++p)
    {
        Ground::Decals all;
        lay_strips(sea, sea.part, p, all, &kOwnWays);
        // The game counts how long a piece is in triangles, lay_sheet in the numbers of their corners (docs/r2d/large-map.md): with those the
        // last pieces would take what lies behind the list for corners, and a wall of earth would stand across the island.
        uint32_t next = 0;
        for (Ground::Decal &d : all.list)
        {
            need(d.first == next && d.count > 0 && d.count % 3 == 0, "a flat picture's piece does not begin where the one before it ends");
            next = d.first + d.count, d.count /= 3;
        }
        need(next == all.indices.size(), "the flat pictures' pieces do not end where the list of their corners does");
        Ground::write_decals(all, visual);
    }

    // What lies where, for each square metre: the first painted kind and the second, 0 to 255.
    std::vector<uint8_t> &first = pack.first, &second = pack.second;
    for (const Painted &q : sea.places.paints)
    {
        const double a = q.heading * 3.14159265358979 / 180, sn = std::sin(a), cs = std::cos(a), reach = std::hypot(q.half_x, q.half_z) + std::max(.5, q.blend) + 1;
        for (int r = std::max(0, int(q.z + 1024 - reach)); r < std::min(N, int(q.z + 1024 + reach) + 1); ++r)
            for (int c = std::max(0, int(q.x + 1024 - reach)); c < std::min(N, int(q.x + 1024 + reach) + 1); ++c)
            {
                const double x = c + .5 - 1024, z = r + .5 - 1024, dx = x - q.x, dz = z - q.z;
                const double wander = .35 * std::sin(x * .21 + 1.3 * std::sin(z * .13)) + .25 * std::sin(z * .33 + 1.7 * std::sin(x * .17));
                const double along = std::abs(dx * sn + dz * cs) - q.half_z, across = std::abs(dx * cs - dz * sn) - q.half_x;
                const double off = std::hypot(std::max(0.0, along), std::max(0.0, across)) + (q.blend > 1 ? wander * std::min(1.5, q.blend * .3) : 0), t = 1 - step(off, 0, std::max(.5, q.blend));
                if (t <= 0) continue;
                uint8_t &one = first[size_t(r) * N + c], &two = second[size_t(r) * N + c];
                if (q.kind != 's') one = uint8_t(std::lround(one * (1 - t)));
                if (q.kind != 'd') two = uint8_t(std::lround(two * (1 - t)));
                uint8_t &to = q.kind == 's' ? one : two;
                if (q.kind != 'g') to = std::max(to, uint8_t(std::lround(t * 255)));
            }
    }

    // Under a house lies bare earth: no grass comes through its floor.
    each_floor(sea, [&](const Put &q, const Floor &f) {
        const double a = q.heading * 3.14159265358979 / 180, sn = std::sin(a), cs = std::cos(a), x0 = q.x + cs * f.mid_x + sn * f.mid_z, z0 = q.z - sn * f.mid_x + cs * f.mid_z;
        const double reach = std::hypot(f.half_x, f.half_z) + 2;
        for (int r = std::max(0, int(z0 + 1024 - reach)); r < std::min(N, int(z0 + 1024 + reach) + 1); ++r)
            for (int c = std::max(0, int(x0 + 1024 - reach)); c < std::min(N, int(x0 + 1024 + reach) + 1); ++c)
            {
                const double dx = c + .5 - 1024 - x0, dz = r + .5 - 1024 - z0, out = std::max(std::abs(dx * cs - dz * sn) - f.half_x, std::abs(dx * sn + dz * cs) - f.half_z);
                const double t = 1 - step(out, .2, 1.4);
                uint8_t &one = first[size_t(r) * N + c], &two = second[size_t(r) * N + c];
                one = uint8_t(std::lround(one * (1 - t))), two = std::max(two, uint8_t(std::lround(t * 255)));
            }
    });

    // The mixes of ground, two of Wake Island's with our plants, and for each patch of 16 m its mix and the tiles of its masks.
    auto called = [&](const std::string &end) {
        for (size_t m = 0; m < wake.mixes.size(); ++m)
        {
            const std::string name = lvl::Lower(reinterpret_cast<const char *>(wake.mixes[m].raw.data()));
            if (name.substr(name.rfind('/') + 1) == end) return uint8_t(m);
        }
        throw std::runtime_error("a mix of ground is not as known");
    };
    const uint8_t dry = called("wake_grey_wake_grass_wake_cliffs_wake_sand_wake_dirtyard_wake_destr"), wet = called("wake_grey_wake_grass_wake_cliffs_wake_sand_wake_dirtyard_wake_destr_wake_seafloor");
    const std::vector<std::array<double, 3>> open = open_places();
    std::vector<uint8_t> kinds(size_t(P) * P);
    for (int r = 0; r < P; ++r)
        for (int c = 0; c < P; ++c)
        {
            double low = 1e9;
            for (int j = 0; j <= 16; ++j) for (int i = 0; i <= 16; ++i) low = std::min(low, over(c * 16 + i, r * 16 + j));
            uint8_t grow = uint8_t(std::min<size_t>(pack.grows[size_t(r) * P + c], kGrowing.size() - 1));
            for (const auto &q : open) if (grow > kLawn && std::hypot(c * 16 + 8 - 1024 - q[0], r * 16 + 8 - 1024 - q[1]) < q[2]) grow = kLawn;
            kinds[size_t(r) * P + c] = uint8_t(grow + (low < 1 ? kGrowing.size() : 0));
        }
    std::vector<Ground::Mix> mixes;
    for (uint8_t of : {dry, wet}) for (const auto &q : kGrowing) mixes.push_back(grown(wake.mixes[of], q));
    // A tile for each 64 m and each painted kind, 1 m a texel with an edge of one; none where the kind is nowhere or everywhere.
    std::vector<std::array<int, 2>> tiles(size_t(B) * B, {0, 0});
    std::vector<std::vector<uint8_t>> own;
    for (int r = 0; r < B; ++r)
        for (int c = 0; c < B; ++c)
            for (size_t q = 0; q < 2; ++q)
            {
                const std::vector<uint8_t> &of = q ? second : first;
                std::vector<uint8_t> v(size_t(T) * T);
                int lo = 255, hi = 0;
                for (int j = 0; j < T; ++j) for (int i = 0; i < T; ++i)
                {
                    const int t = of[size_t(std::clamp(r * 64 + j - 1, 0, N - 1)) * N + std::clamp(c * 64 + i - 1, 0, N - 1)];
                    v[size_t(j) * T + i] = uint8_t(t), lo = std::min(lo, t), hi = std::max(hi, t);
                }
                if (hi < 6 || lo > 249) { tiles[size_t(r) * B + c][q] = lo > 249; continue; }
                tiles[size_t(r) * B + c][q] = int(own.size()) + 2, own.push_back(std::move(v));
            }
    // The game's picture of them has 930 places, two of them taken. Where the land needs more, the squares with least in them go without.
    if (constexpr size_t kMost = 62 * 15 - 2; own.size() > kMost)
    {
        std::vector<std::array<int, 3>> lost; // what is lost without it, its place, what is then said of the square
        for (size_t k = 0; k < own.size(); ++k)
        {
            int all = 0;
            for (uint8_t v : own[k]) all += v;
            const bool much = all > T * T * 128;
            lost.push_back({much ? T * T * 255 - all : all, int(k), much});
        }
        std::sort(lost.begin(), lost.end());
        std::vector<int> to(own.size(), 0);
        for (size_t k = 0; k + kMost < lost.size(); ++k) to[size_t(lost[k][1])] = -1 - lost[k][2];
        std::vector<std::vector<uint8_t>> kept;
        for (size_t k = 0; k < own.size(); ++k) if (!to[k]) kept.push_back(std::move(own[k])), to[k] = int(kept.size()) + 1;
        for (auto &two : tiles) for (int &q : two) if (q > 1) q = to[size_t(q - 2)] < 0 ? -1 - to[size_t(q - 2)] : to[size_t(q - 2)];
        own.swap(kept);
    }
    // Their picture, as high as they need: 15, 31 or 62 rows of 15 places.
    Bytes atlas;
    for (const Ground &x : sea.g) if (x.atlas.size() > atlas.size()) atlas = x.atlas;
    Mask to(atlas);
    const int places = int(own.size()) + 2, rows = places <= 15 * 15 ? 15 : places <= 31 * 15 ? 31 : 62;
    need(places <= rows * Mask::kCols, "the painted ground does not fit into one picture");
    to.h = rows == 15 ? 1024 : rows == 31 ? 2048 : 4096, to.px.assign(size_t(to.w) * to.h, 0);
    set32(&atlas[20], uint32_t(to.h)), set32(&atlas[32], uint32_t(to.w * to.h / 2)), atlas.resize(Mask::kData + size_t(to.w) * to.h / 2);
    const Mask has(wake.atlas);
    Mask was = has;
    for (int y = 0; y < T; ++y) for (int x = 0; x < T; ++x) for (int t = 0; t < 2; ++t) to.at(t, x, y) = was.at(t, x, y);
    for (size_t k = 0; k < own.size(); ++k) for (int y = 0; y < T; ++y) for (int x = 0; x < T; ++x) to.at(int(k) + 2, x, y) = own[k][size_t(y) * T + x];
    to.write(atlas);
    said.own_tiles = int(own.size()), said.mixes = int(mixes.size());

    put32(visual, uint32_t(mixes.size()));
    for (const Ground::Mix &m : mixes) visual.insert(visual.end(), m.raw.begin(), m.raw.end());
    visual.insert(visual.end(), wake.visual.begin() + ptrdiff_t(wake.head - 28), wake.visual.begin() + ptrdiff_t(wake.head + 20));
    set32(&visual[visual.size() - 8], uint32_t(rows));
    Bytes numbers, scales;
    for (size_t at = 0; at < kinds.size(); ++at)
    {
        const auto &of = tiles[at / P / 4 * B + at % P / 4];
        for (size_t q = 0; q < 4; ++q) put16(numbers, uint32_t(q < 2 ? of[q] : 0)), scales.push_back(4);
    }
    for (const Bytes *b : {&numbers, &scales}) visual.insert(visual.end(), b->begin(), b->end());
    put32(visual, 128);
    visual.insert(visual.end(), kinds.begin(), kinds.end());
    visual.insert(visual.end(), wake.visual.begin() + ptrdiff_t(wake.head + 20 + 196608 + 4 + 16384), wake.visual.end());

    // How deep a blast may cut: everywhere, but not into roads, nor under what stands on the ground (its feet would hang in the air).
    std::vector<uint8_t> &crater = pack.deep;
    auto keep = [&](double x, double z, double inner, double outer) {
        for (int r = std::max(0, int(z + 1024 - outer)); r <= std::min(N - 1, int(z + 1024 + outer) + 1); ++r)
            for (int c = std::max(0, int(x + 1024 - outer)); c <= std::min(N - 1, int(x + 1024 + outer) + 1); ++c)
            {
                uint8_t &v = crater[size_t(r) * N + c];
                v = std::min(v, uint8_t(std::lround(255 * step(std::hypot(c - 1024 - x, r - 1024 - z), inner, outer))));
            }
    };
    for (const Road &q : sea.places.roads)
    {
        const auto line = Sea::rounded(q.way);
        for (size_t k = 0; k < line.size(); ++k) keep(line[k][0], line[k][1], q.wide / 2 + .5, q.wide / 2 + 3);
    }
    const std::vector<Burn> burns = burns_of(sea);
    for (const Burn &b : burns) for (const BurnPoint &p : b) keep(p.x, p.z, std::max(p.left, p.right) + .5, std::max(p.left, p.right) + 3);
    each_floor(sea, [&](const Put &q, const Floor &f) {
        const double a = q.heading * 3.14159265358979 / 180, sn = std::sin(a), cs = std::cos(a);
        for (double v = -f.half_z; v <= f.half_z + .01; v += std::min(1.0, f.half_z)) for (double u = -f.half_x; u <= f.half_x + .01; u += std::min(1.0, f.half_x))
            keep(q.x + cs * (f.mid_x + u) + sn * (f.mid_z + v), q.z - sn * (f.mid_x + u) + cs * (f.mid_z + v), 1, 4);
    });

    // Steps and bullets' marks.
    auto index_of = [&](const std::string &n) { for (size_t k = 0; k < wake.names.size(); ++k) if (wake.names[k] == n) return uint8_t(k); return uint8_t(0); };
    const uint8_t grass = index_of("Grass"), dirt = index_of("Dirt"), sand = index_of("Sand"), rock = index_of("Rock"), deep = index_of("Water"), shallow = index_of("Water_solidground");
    std::vector<uint8_t> matter(size_t(M) * M), runs(size_t(N) * N, 0); // runs: where a burn runs, feet splash as in the shallow sea
    for (const Burn &b : burns)
        for (const BurnPoint &p : b)
            for (double o = -p.left; o <= p.right; o += .4)
            {
                const int c = int(std::floor(p.x + p.over_x * o + 1024)), r = int(std::floor(p.z + p.over_z * o + 1024));
                if (c >= 0 && r >= 0 && c < N && r < N && over(c, r) + kWater < p.water - .03) runs[size_t(r) * N + c] = 1;
            }
    for (int r = 0; r < M; ++r)
        for (int c = 0; c < M; ++c)
        {
            const int mc = c / 2, mr = r / 2;
            const size_t at = size_t(mr) * N + mc;
            const double y = over(mc, mr);
            matter[size_t(r) * M + c] = y < -2.5 ? deep : y < -.05 || runs[at] ? shallow : first[at] > 127 ? sand : second[at] > 127 ? dirt : tilt(mc, mr) > .9 ? rock : grass;
        }

    Bytes field = write_field(wake, sea.h, crater);
    put_coarse(sea.h, field);
    write_ground(sea.base, out, field, visual, write_matter(wake, matter), atlas, with_burns(light::sea(sea.base), burns));
}

} // namespace bf::reborn::large::arran
