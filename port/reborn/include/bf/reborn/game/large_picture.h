// The map picture of Large Conquest: the three islands cut out of their own pictures, turned and set where they lie now, on the sea
// that all of the game's map pictures share, with the four carriers (map_picture.h has the picture's form). The small islands, the
// sandbars and the docks are drawn from what stands in the layout: their ground, their roads and their houses are ours.
//
// No game memory and no game file in here: bytes in, bytes out.
#pragma once

#include "large_level.h"
#include "map_picture.h"

namespace bf::reborn::large
{

// Everything of ours, from its heights and its lines, in the colours of the game's own map pictures. `docks`: from x, z to x, z.
template <class Docks> void draw_ours(const Sea &sea, const Docks &docks, map_picture::Picture &p)
{
    namespace mp = map_picture;
    using C = mp::Colour;
    static constexpr C kSand{206, 196, 186}, kShallow{104, 134, 124}, kRoad{250, 250, 250}, kPath{176, 162, 134}, kYard{152, 141, 118}, kRoof{62, 61, 62}, kDock{66, 66, 66}, kLeaf{58, 62, 42}, kStone{132, 126, 118};
    static constexpr C kLand[kIslands] = {{101, 97, 72}, {90, 88, 60}, {122, 111, 82}}, kSteep[kIslands] = {{142, 132, 108}, {138, 131, 121}, {178, 158, 118}};
    auto smooth = [](double t) { t = std::clamp(t, 0.0, 1.0); return float(t * t * (3 - 2 * t)); };
    auto mix = [](C &c, const C &to, float a) { for (size_t k = 0; k < 3; ++k) c[k] += (to[k] - c[k]) * a; };
    auto noise = [](int x, int y) { uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u; h = (h ^ (h >> 13)) * 1274126177u; return float((h ^ (h >> 16)) & 255) / 127.5f - 1; };
    auto cloud = [&](double x, double y) {
        const int a = int(std::floor(x)), b = int(std::floor(y));
        const float s = smooth(x - a), t = smooth(y - b);
        return (noise(a, b) * (1 - s) + noise(a + 1, b) * s) * (1 - t) + (noise(a, b + 1) * (1 - s) + noise(a + 1, b + 1) * s) * t;
    };
    std::vector<uint8_t> ours(size_t(mp::kSide) * mp::kSide);
    for (int v = 1; v + 1 < mp::kSide; ++v)
        for (int u = 1; u + 1 < mp::kSide; ++u)
        {
            const double x = mp::world(u), z = mp::world(v);
            double big = 1e9, near_ = 1e9;
            int of = 0;
            for (const Sea::Part &q : sea.part)
            {
                const double d = q.shore.at(x + 1024, z + 1024);
                if (!q.small_one) { big = std::min(big, d); continue; }
                if (d < near_) near_ = d, of = q.of;
            }
            if (big < 12) continue; // that one has its own picture
            if (near_ > 70)
            {   // else only where the layout lifts the sea's floor
                bool lifted = false;
                for (const Shape &q : sea.places.shapes) lifted |= q.kind == 'r' && std::hypot(q.x - x, q.z - z) < q.half_x + q.blend + 6;
                if (!lifted) continue;
            }
            double y = 0;
            for (double a : {-.5, .5}) for (double b : {-.5, .5}) y += (sea.height(x + a, z + b) - kWater) / 4;
            if (y < -9) continue;
            const float whole = smooth((big - 12) / 30), wet = smooth((y + 9) / 9);
            C c = p(u, v);
            mix(c, kShallow, smooth((big - 25) / 60) * .7f * wet * std::sqrt(wet) * smooth(near_ > 70 ? 1 : (95 - near_) / 25));
            if (y > -.2)
            {
                const double gx = (sea.height(x + 2, z) - sea.height(x - 2, z)) / 4, gz = (sea.height(x, z + 2) - sea.height(x, z - 2)) / 4;
                const float rough = cloud(u / 7.0, v / 7.0) * .6f + cloud(u / 2.6, v / 2.6) * .4f;
                C land = kSand;
                mix(land, kLand[of], near_ < 60 ? smooth((y - 1 + rough * .5) / 1.5) : 0);
                mix(land, kSteep[of], smooth((std::hypot(gx, gz) - .38) / .5) * smooth((y - 1) / 2) * .85f);
                const float light = float(1 - std::clamp((gx + gz) * .32, -.24, .3)) + rough * .07f + noise(u, v) * .035f; // from the upper left
                for (size_t k = 0; k < 3; ++k) land[k] = std::clamp(land[k] * light, 0.0f, 255.0f);
                mix(c, land, whole * smooth((y + .2) / .5));
                ours[size_t(v) * mp::kSide + size_t(u)] = 1;
            }
            p.set(u, v, c);
        }
    // Shapes with soft edges: `far_(u, v)` says how many points a point lies outside.
    auto paint = [&](double u0, double v0, double u1, double v1, const C &to, float a, bool land_only, auto far_) {
        for (int v = std::max(0, int(std::min(v0, v1)) - 2); v <= std::min(mp::kSide - 1, int(std::max(v0, v1)) + 2); ++v)
            for (int u = std::max(0, int(std::min(u0, u1)) - 2); u <= std::min(mp::kSide - 1, int(std::max(u0, u1)) + 2); ++u)
            {
                const float t = float(std::clamp(.5 - far_(double(u), double(v)), 0.0, 1.0)) * a;
                if (t <= 0 || (land_only && !ours[size_t(v) * mp::kSide + size_t(u)])) continue;
                C c = p(u, v);
                mix(c, to, t);
                p.set(u, v, c);
            }
    };
    auto dot = [&](double x, double z, double r, const C &to, float a) {
        const double pu = mp::point(x), pv = mp::point(z);
        paint(pu - r, pv - r, pu + r, pv + r, to, a, true, [=](double u, double v) { return std::hypot(u - pu, v - pv) - r; });
    };
    auto box = [&](double x, double z, double half_x, double half_z, double heading, const C &to, float a, bool land_only) {
        const double t = heading * 3.14159265358979 / 180, sn = std::sin(t), cs = std::cos(t), pu = mp::point(x), pv = mp::point(z), hx = half_x / mp::kMetres, hz = half_z / mp::kMetres, r = std::hypot(hx, hz);
        paint(pu - r, pv - r, pu + r, pv + r, to, a, land_only, [=](double u, double v) {
            const double dx = pu - u, dz = pv - v; // (the world's x and z go the other way)
            return std::max(std::abs(dx * cs - dz * sn) - hx, std::abs(dx * sn + dz * cs) - hz);
        });
    };
    auto line = [&](const std::vector<std::array<double, 2>> &way, double half, const C &to, float a, bool land_only) {
        double u0 = 1e9, v0 = 1e9, u1 = -1e9, v1 = -1e9;
        std::vector<std::array<double, 2>> q;
        for (const auto &w : way) q.push_back({mp::point(w[0]), mp::point(w[1])}), u0 = std::min(u0, q.back()[0] - half), v0 = std::min(v0, q.back()[1] - half), u1 = std::max(u1, q.back()[0] + half), v1 = std::max(v1, q.back()[1] + half);
        paint(u0, v0, u1, v1, to, a, land_only, [&](double u, double v) {
            double best = 1e9;
            for (size_t k = 0; k + 1 < q.size(); ++k)
            {
                const double x = q[k + 1][0] - q[k][0], y = q[k + 1][1] - q[k][1], t = std::clamp(((u - q[k][0]) * x + (v - q[k][1]) * y) / std::max(1e-9, x * x + y * y), 0.0, 1.0);
                best = std::min(best, std::hypot(u - q[k][0] - x * t, v - q[k][1] - y * t));
            }
            return best - half;
        });
    };
    const Layout &l = sea.places;
    for (const Painted &q : l.paints) if (q.kind == 'd') box(q.x, q.z, q.half_x, q.half_z, q.heading, kYard, .4f, true);
    auto is = [](const Put &q, const char *what) { return q.what.rfind(what, 0) == 0; };
    for (const Put &q : l.puts)
    {
        if (is(q, "boulder_1") || is(q, "cliff_")) dot(q.x, q.z, is(q, "cliff_") ? 2.6 : 1, kStone, .6f);
        else if (is(q, "mebush") || is(q, "palm_plant")) dot(q.x, q.z, .7, kLeaf, .4f);
        else if (is(q, "acacia")) dot(q.x, q.z, 1.9, kLeaf, .6f);
        else if (is(q, "palmtree")) dot(q.x, q.z, 1.1, kLeaf, .6f);
    }
    for (const auto &d : docks) line({{d[0], d[1]}, {d[2], d[3]}}, 1.4, kDock, 1, false);
    for (const Put &q : l.puts)
        if (is(q, "com_bridge_t07")) // over the water, across its heading
        {
            const double a = q.heading * 3.14159265358979 / 180, x = std::cos(a) * 19, z = -std::sin(a) * 19;
            line({{q.x - x, q.z - z}, {q.x + x, q.z + z}}, 2.1, kDock, 1, false), line({{q.x - x, q.z - z}, {q.x + x, q.z + z}}, 1, kRoad, 1, false);
        }
    for (const Road &q : l.roads) if (q.kind == "path") line(Sea::rounded(q.way), .55, kPath, .85f, true);
    for (const Road &q : l.roads) if (q.kind != "path") line(Sea::rounded(q.way), q.kind == "track" ? .8 : 1.1, kRoad, 1, true);
    for (const Put &q : l.puts)
        for (const Floor &f : kFloors)
            if (q.what == f.kind && std::min(f.half_x, f.half_z) > 2.5)
            {
                const double a = q.heading * 3.14159265358979 / 180;
                box(q.x + std::cos(a) * f.mid_x + std::sin(a) * f.mid_z, q.z - std::sin(a) * f.mid_x + std::cos(a) * f.mid_z, f.half_x, f.half_z, q.heading, kRoof, 1, false);
            }
}

template <class Docks> bool draw_picture(const Sea &sea, const Docks &docks, std::array<Bytes, kIslands> pictures, Bytes &out)
{
    namespace mp = map_picture;
    std::array<mp::Picture, kIslands> from;
    for (int i = 0; i < kIslands; ++i)
    {
        const Bytes &b = pictures[size_t(i)];
        if (b.size() < mp::kBytes + 0x5C) return false;
        const uint8_t *head = b.data() + b.size() - mp::kBytes - 0x5C;
        if (be32(head + 8) != 0 || be32(head + 16) != uint32_t(mp::kSide) || be32(head + 20) != uint32_t(mp::kSide)) return false;
        from[size_t(i)] = mp::read(b.data() + b.size() - mp::kBytes);
    }
    // The first picture's sea; where its own island and ships are, a plain piece of it again and again, by whole steps of the drawing's lines.
    constexpr int kU = 425, kV = 125, kWide = 6 * mp::kGrid, kHigh = 7 * mp::kGrid;
    const mp::Picture &first = from[0];
    mp::Colour mean{};
    for (int v = 0; v < kHigh; ++v) for (int u = 0; u < kWide; ++u) for (size_t k = 0; k < 3; ++k) mean[k] += first(kU + u, kV + v)[k] / float(kWide * kHigh);
    std::vector<mp::Colour> tone(size_t(kWide) * kHigh); // the piece without its slow changes, so that no seam shows
    for (int v = 0; v < kHigh; ++v)
        for (int u = 0; u < kWide; ++u)
        {
            mp::Colour round{};
            int n = 0;
            for (int b = -12; b <= 12; b += 4) for (int a = -12; a <= 12; a += 4) { const mp::Colour &c = first(kU + u + a, kV + v + b); ++n; for (size_t k = 0; k < 3; ++k) round[k] += c[k]; }
            for (size_t k = 0; k < 3; ++k) tone[size_t(v) * kWide + size_t(u)][k] = first(kU + u, kV + v)[k] - round[k] / float(n) + mean[k];
        }
    Shore still; // the first island as its own picture has it
    {
        Island at = kLayout[0];
        at.x = kLayout[0].x, at.z = kLayout[0].z;
        still.make(sea.g[0], at);
    }
    auto smooth = [](double t) { t = std::clamp(t, 0.0, 1.0); return float(t * t * (3 - 2 * t)); };
    // A place of the new map on an island's own: the way back.
    auto back = [](const Island &i, double x, double z) {
        x -= i.x, z -= i.z;
        for (int k = 0; k < i.turn; ++k) { const double t = x; x = -z, z = t; }
        return std::pair{x, z};
    };
    auto forth = [](const Island &i, double x, double z) {
        for (int k = 0; k < i.turn; ++k) { const double t = x; x = z, z = -t; }
        return std::pair{x + i.x, z + i.z};
    };
    mp::Picture p;
    for (int v = 0; v < mp::kSide; ++v)
        for (int u = 0; u < mp::kSide; ++u)
        {
            const double x = mp::world(u), z = mp::world(v);
            const auto old = forth(kLayout[0], x, z); // where the first island's own picture has it
            double busy = still.at(old.first + 1024, old.second + 1024) / 170;
            for (const Ship &s : kShips) if (s.island == 0) busy = std::min(busy, std::hypot(x - s.x, z - s.z) / 170);
            const float keep = smooth((busy - 1) * 2);
            mp::Colour c = first(u, v);
            const mp::Colour &t = tone[size_t(((v - kV) % kHigh + kHigh) % kHigh) * kWide + size_t(((u - kU) % kWide + kWide) % kWide)];
            for (size_t k = 0; k < 3; ++k) c[k] = t[k] + (c[k] - t[k]) * keep;
            int who = -1;
            double least = 130;
            for (int i = 0; i < int(sea.part.size()); ++i) if (sea.part[size_t(i)].small_one) continue; else if (const double d = sea.part[size_t(i)].shore.at(x + 1024, z + 1024); d < least) least = d, who = i;
            if (who >= 0)
            {
                const Sea::Part &part = sea.part[size_t(who)];
                Island there = kLayout[part.of];
                there.x = part.x, there.z = part.z;
                const auto [ox, oz] = back(there, x, z);
                const mp::Colour land = from[size_t(part.of)].between(mp::point(ox), mp::point(oz));
                const float a = smooth((115 - least) / 70);
                for (size_t k = 0; k < 3; ++k) c[k] += (land[k] - c[k]) * a;
            }
            p.set(u, v, c);
        }
    if (sea.places.land && sea.places.land->chart) sea.places.land->chart(p, sea, docks);
    else draw_ours(sea, docks, p);
    auto place = [](const auto &s) { const double a = s.bow * 3.14159265358979 / 180; return mp::Place{s.x, s.z, std::cos(a), -std::sin(a), std::sin(a), std::cos(a)}; };
    for (const Berth &b : sea.places.berths) // each as its own island's picture has it; the third is the first once more
        for (const Ship &s : kShips) if (s.us == b.us && s.slot == b.slot % 2) mp::ship(p, from[size_t(s.island)], place(s), place(b));
    out = std::move(pictures[0]);
    mp::write(p, out.data() + out.size() - mp::kBytes);
    return true;
}

} // namespace bf::reborn::large
