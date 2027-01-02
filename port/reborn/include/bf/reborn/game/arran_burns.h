// The burns of the Isle of Arran (docs/r2d/arran.md): water that runs down the glens. The game has a river's water that none of its islands
// uses: it moves, is clear at its edge, has the light and the shadows of the day. It lies in the sea's file as one more part: a strip over
// each burn's bed (`road burn WIDTH x z x z ...`), no deeper than a hand or two. It is only drawn: nobody is slowed in it, no boat floats
// there and to bots it is no sea.
//
// No edge of a strip is ever seen. It goes into the bank on both sides, it comes out of the ground where the burn begins and goes into it
// again where the burn ends, before a road too, as if it ran on through a pipe; and at a mouth it goes under the sea's own water. Where a
// stone mouth stands (`put culvert_head`, within 4 m of an end) it does not sink: it runs into the dark hole and ends there.
#pragma once

#include "large_level.h"

#include <string_view>

namespace bf::reborn::large::arran
{

// A point of a burn each metre, downhill: where, the way across it, how high its water stands (the level's own metres), and how far its
// water reaches to both sides.
struct BurnPoint { double x, z, over_x, over_z, water, left, right; };
using Burn = std::vector<BurnPoint>;
inline constexpr double kBurnDeep = .32, kBurnHidden = .35; // how deep it is, and how far its strip goes into the bank

inline std::vector<Burn> burns_of(const Sea &sea)
{
    constexpr int N = 2048;
    auto ground = [&](double x, double z) {
        const double c = std::clamp(x + 1024, 0.0, N - 1.001), r = std::clamp(z + 1024, 0.0, N - 1.001);
        const int i = int(c), j = int(r);
        auto h = [&](int a, int b) { return double(sea.h[size_t(b) * N + size_t(a)]); };
        return ((h(i, j) * (1 - c + i) + h(i + 1, j) * (c - i)) * (1 - r + j) + (h(i, j + 1) * (1 - c + i) + h(i + 1, j + 1) * (c - i)) * (r - j)) * kUnit;
    };
    auto even = [](std::vector<double> &v, int times) { // each point a little like its neighbours
        for (std::vector<double> was; times > 0; --times)
        {
            was = v;
            for (size_t k = 0; k < v.size(); ++k) v[k] = (was[k ? k - 1 : k] + 2 * was[k] + was[std::min(k + 1, v.size() - 1)]) / 4;
        }
    };
    auto soft = [](double t) { t = std::clamp(t, 0.0, 1.0); return t * t * (3 - 2 * t); };
    // The line's end at a stone mouth: .7 m behind the stone's face. The mouth's front looks to the water.
    auto into_mouth = [&](std::vector<std::array<double, 2>> &line, bool last) {
        if (last) std::reverse(line.begin(), line.end());
        bool there = false;
        for (const Put &p : sea.places.puts)
        {
            if (there || p.what != "culvert_head" || std::hypot(p.x - line[0][0], p.z - line[0][1]) > 4) continue;
            const double turn = p.heading * 3.14159265358979 / 180, x = std::sin(turn), z = std::cos(turn);
            size_t behind = 0;
            while (behind + 12 < line.size() && (line[behind][0] - p.x) * x + (line[behind][1] - p.z) * z < .8) ++behind;
            line.erase(line.begin(), line.begin() + std::ptrdiff_t(behind));
            line.insert(line.begin(), {{p.x - .7 * x, p.z - .7 * z}, {p.x, p.z}}), there = true;
        }
        if (last) std::reverse(line.begin(), line.end());
        return there;
    };
    std::vector<Burn> all;
    for (const Road &q : sea.places.burns)
    {
        std::vector<std::array<double, 2>> line = Sea::rounded(q.way);
        if (ground(line.front()[0], line.front()[1]) < ground(line.back()[0], line.back()[1])) std::reverse(line.begin(), line.end());
        const bool from_mouth = into_mouth(line, false), to_mouth = into_mouth(line, true);
        Burn b;
        std::vector<double> bed;
        for (size_t k = 0; k < line.size(); ++k)
        {
            const auto &from = line[k < 2 ? 0 : k - 2], &to = line[std::min(k + 2, line.size() - 1)];
            const double dx = to[0] - from[0], dz = to[1] - from[1], d = std::max(1e-9, std::hypot(dx, dz));
            b.push_back({line[k][0], line[k][1], -dz / d, dx / d, 0, 0, 0});
            double low = 1e9;
            for (double o = -q.wide / 2; o <= q.wide / 2 + .01; o += q.wide / 8) low = std::min(low, ground(b[k].x + b[k].over_x * o, b[k].z + b[k].over_z * o));
            bed.push_back(low);
        }
        even(bed, 4);
        // Where its bed is under the sea its water ends.
        size_t n = 0;
        while (n < bed.size() && bed[n] > kWater - .12) ++n;
        b.resize(std::min(n + 1, b.size())), bed.resize(b.size()), n = b.size();
        if (n < 12) continue;
        // The lowest ground so far beside the line, here and at the points before and after: the strip's edge runs straight from point to point.
        auto beside = [&](size_t k, double o) {
            double low = 1e9;
            for (size_t i = k ? k - 1 : 0; i <= std::min(k + 1, n - 1); ++i) low = std::min(low, ground(b[i].x + b[i].over_x * o, b[i].z + b[i].over_z * o));
            return low;
        };
        // Its water: so much over the bed, never so high that it would leave it, and never uphill.
        std::vector<double> bank(n), water(n);
        for (size_t k = 0; k < n; ++k)
        {
            double side[2] = {-1e9, -1e9};
            for (int s = 0; s < 2; ++s) for (double o = 1.25; o < 4.6; o += .25) side[s] = std::max(side[s], beside(k, s ? o : -o));
            bank[k] = std::min(side[0], side[1]);
            water[k] = std::min(bed[k] + kBurnDeep, bank[k] - .1);
            if (k) water[k] = std::min(water[k], water[k - 1]);
        }
        even(water, 6);
        if (from_mouth) // out of a stone mouth it runs over the ground there, however steep that is
            for (size_t k = std::min<size_t>(5, n - 1); k-- > 0;)
            {
                water[k] = std::max(water[k], water[k + 1]);
                for (double o = -.5; o < .6; o += .25) water[k] = std::max(water[k], ground(b[k].x + b[k].over_x * o, b[k].z + b[k].over_z * o) + .16);
            }
        for (size_t k = 0; k < n; ++k)
        {
            const double in = (from_mouth ? 1 : soft(double(k) / 8)) * (to_mouth ? 1 : soft(double(n - 1 - k) / 5));
            b[k].water = std::min(water[k], bank[k] - .07) - (kBurnDeep + .08) * (1 - in);
            for (int s = 0; s < 2; ++s)
            {
                double o = 0;
                while (o < 6 && beside(k, s ? o : -o) < b[k].water + .03) o += .1;
                (s ? b[k].right : b[k].left) = o + kBurnHidden;
            }
        }
        if (from_mouth) b.front().left = b.front().right = .6; // in the hole no wider than the stone over it
        if (to_mouth) b.back().left = b.back().right = .6;
        all.push_back(std::move(b));
    }
    return all;
}

// The sea's file with the burns in it. It holds corners of 28 bytes (the place as four numbers of 16 bits, the rest is not read for a
// river), three corners for each triangle, the names of the sea's materials, and its parts: which material, how many triangles, from where.
inline Bytes with_burns(const Bytes &sea, const std::vector<Burn> &burns)
{
    auto half = [](double v) { // the nearest number of 16 bits
        if (v == 0) return uint32_t(0);
        int e;
        const double m = std::frexp(std::abs(v), &e); // .5 to 1
        uint32_t w = uint32_t((e + 14) << 10) + uint32_t(std::lround((m * 2 - 1) * 1024));
        return w | (v < 0 ? 0x8000u : 0u);
    };
    Bytes corners, turns; // the corners, and three numbers for each triangle
    const size_t known = sea.size() > 16 ? be32(&sea[8]) : 0;
    need(known && be32(&sea[4]) == 28 && known % 28 == 0 && 16 + known < sea.size(), "the sea's file is not as known");
    const size_t triples = be32(&sea[12 + known]), names = 16 + known + triples;
    need(names + 4 < sea.size(), "the sea's file is not as known");
    uint32_t count = uint32_t(known / 28), river = 0xFFFFFFFF;
    size_t at = names + 4;
    for (uint32_t k = 0, all = be32(&sea[names]); k < 2 * all; ++k)
    {
        const size_t end = size_t(std::find(sea.begin() + ptrdiff_t(at), sea.end(), uint8_t(0)) - sea.begin());
        need(end < sea.size(), "the sea's file is not as known");
        if (k % 2 == 0 && lvl::Lower(std::string(sea.begin() + ptrdiff_t(at), sea.begin() + ptrdiff_t(end))) == "shaders/waterriver") river = k / 2;
        at = end + 1;
    }
    need(river != 0xFFFFFFFF && at + 4 <= sea.size() && be32(&sea[at]) == 1, "the sea's file is not as known"); // one part, the sea
    for (const Burn &b : burns)
    {
        // A row of two corners each two metres or so. Their heights can only be told in steps of 12 or 25 centimetres: so a row lies where
        // the water's height is such a step, and on a slow stretch the nearest step is taken.
        struct Row { double at, water; };
        std::vector<Row> rows;
        auto water = [&](double k) { const size_t i = std::min(size_t(k), b.size() - 2); return b[i].water + (b[i + 1].water - b[i].water) * (k - double(i)); };
        auto step = [](double y) { return y < 256 ? .125 : .25; };
        auto near_by = [&](double y) { return std::round(y / step(y)) * step(y); };
        const double last = double(b.size() - 1);
        rows.push_back({0, near_by(water(0))});
        for (int k = 1; k <= int(last * 20); ++k)
        {
            const double to = k / 20.0, y = water(to), before = water(to - .05), s = step(y), line = std::floor(before / s) * s;
            if (y <= line && line < before && to - rows.back().at > .6) rows.push_back({to, line});
            else if (to - rows.back().at > 2.2) rows.push_back({to, near_by(y)});
        }
        rows.push_back({last, near_by(water(last))});
        const uint32_t first = count;
        for (const Row &r : rows)
        {
            const size_t i = std::min(size_t(r.at), b.size() - 2);
            const double t = r.at - double(i);
            const BurnPoint &p = b[i], &q = b[i + 1];
            auto mid = [&](double a, double c) { return a + (c - a) * t; };
            for (int s = 0; s < 2; ++s)
            {
                const double far = s ? std::max(p.right, q.right) : -std::max(p.left, q.left), x = mid(p.x, q.x) + mid(p.over_x, q.over_x) * far, z = mid(p.z, q.z) + mid(p.over_z, q.over_z) * far;
                for (double v : {x, r.water, z, 1.0}) put16(corners, half(v));
                put32(corners, 0x0007FC00), put32(corners, 0x000001FF);
                for (int e = 0; e < 3; ++e) put32(corners, 0);
                ++count;
            }
        }
        // (seen from above, turned as the sea's own triangles are)
        for (uint32_t k = first; k + 3 < count; k += 2) for (uint32_t i : {k, k + 1, k + 2, k + 1, k + 3, k + 2}) put32(turns, i);
    }
    if (corners.empty()) return sea;
    Bytes b(sea.begin(), sea.begin() + 8);
    put32(b, uint32_t(known + corners.size()));
    b.insert(b.end(), sea.begin() + 12, sea.begin() + ptrdiff_t(12 + known)), b.insert(b.end(), corners.begin(), corners.end());
    put32(b, uint32_t(triples + turns.size()));
    b.insert(b.end(), sea.begin() + ptrdiff_t(16 + known), sea.begin() + ptrdiff_t(names)), b.insert(b.end(), turns.begin(), turns.end());
    b.insert(b.end(), sea.begin() + ptrdiff_t(names), sea.begin() + ptrdiff_t(at));
    put32(b, 2);
    b.insert(b.end(), sea.begin() + ptrdiff_t(at + 4), sea.begin() + ptrdiff_t(at + 20));
    for (uint32_t v : {river, uint32_t(turns.size() / 12), uint32_t(triples / 4), uint32_t(turns.size() / 4)}) put32(b, v);
    b.insert(b.end(), sea.begin() + ptrdiff_t(at + 20), sea.end());
    return b;
}

} // namespace bf::reborn::large::arran
