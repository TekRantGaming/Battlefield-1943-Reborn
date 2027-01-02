// The map picture of the Isle of Arran (docs/r2d/arran.md): the small map, the map of the deploy screen and of the pause. It is drawn as
// the game's own three are: muted ground with its relief in the light from the upper left, a light rim at the coast, white roads and
// runway, dark houses, piers and bridges; and thin dark lines for the trenches. The colours come from the picture of the whole island
// (arran_colour.h) and are held back, for flags, letters and men are drawn over it.
//
// No game memory and no game file in here: bytes in, bytes out.
#pragma once

#include "arran_floors.h"
#include "arran_pack.h"
#include "map_picture.h"

namespace bf::reborn::large::arran
{

inline constexpr int kChartRecipe = 1; // counts up whenever this file draws something else
inline constexpr double kStrip[4]{-553, 474, 7.5, 100}; // the airstrip on Machrie Moor: its middle and half its size

inline void draw_chart(map_picture::Picture &p, const Sea &sea, const std::vector<std::array<double, 7>> &docks)
{
    namespace mp = map_picture;
    using C = mp::Colour;
    constexpr int N = Pack::N, S = mp::kSide;
    constexpr C kSand{206, 196, 180}, kShallow{104, 134, 124}, kRoad{250, 250, 250}, kPath{184, 172, 146}, kYard{150, 142, 122}, kRoof{60, 60, 62}, kDock{66, 66, 66}, kLeaf{56, 63, 42}, kTrench{46, 41, 34}, kBurn{72, 92, 92};
    auto smooth = [](double t) { t = std::clamp(t, 0.0, 1.0); return float(t * t * (3 - 2 * t)); };
    auto mix = [](C &c, const C &to, float a) { for (size_t k = 0; k < 3; ++k) c[k] += (to[k] - c[k]) * a; };
    const SharedPack held = shared_pack();
    const Pack &pack = *held;

    // Heights over the sea at the middle of each point of the picture, and the same without what is smaller than 40 m.
    std::vector<float> high(size_t(S) * S), wide;
    std::vector<float> ditch(size_t(S) * S); // how much of it is a trench
    auto at = [](int u, int v) { return size_t(v) * size_t(S) + size_t(u); };
    std::vector<float> round(size_t(N) * N); // the mean height 5 m around each metre
    {
        constexpr int R = 5;
        std::vector<int64_t> sum(size_t(N + 1) * (N + 1));
        for (int r = 0; r < N; ++r)
        {
            int64_t row = 0;
            for (int c = 0; c < N; ++c) row += sea.h[size_t(r) * N + size_t(c)], sum[size_t(r + 1) * (N + 1) + size_t(c + 1)] = sum[size_t(r) * (N + 1) + size_t(c + 1)] + row;
        }
        for (int r = 0; r < N; ++r)
            for (int c = 0; c < N; ++c)
            {
                const int r0 = std::max(0, r - R), r1 = std::min(N, r + R + 1), c0 = std::max(0, c - R), c1 = std::min(N, c + R + 1);
                auto s = [&](int a, int b) { return sum[size_t(a) * (N + 1) + size_t(b)]; };
                round[size_t(r) * N + size_t(c)] = float(double(s(r1, c1) - s(r0, c1) - s(r1, c0) + s(r0, c0)) / double((r1 - r0) * (c1 - c0)) * kUnit);
            }
    }
    for (int v = 0; v < S; ++v)
        for (int u = 0; u < S; ++u)
        {
            const int c = std::clamp(int(mp::world(u)) + N / 2, 1, N - 1), r = std::clamp(int(mp::world(v)) + N / 2, 1, N - 1);
            double y = 0, dug = 0;
            for (int b = -1; b < 1; ++b)
                for (int a = -1; a < 1; ++a)
                {
                    const size_t k = size_t(r + b) * N + size_t(c + a);
                    const double h = sea.h[k] * kUnit;
                    y += h / 4;
                    if (pack.deep[k] < 9) dug += smooth((round[k] - h - .45) / .6) / 4;
                }
            high[at(u, v)] = float(y - kWater), ditch[at(u, v)] = float(dug);
        }
    wide = high;
    for (int turn = 0; turn < 3; ++turn) // three times a mean of 9 points, along and across
        for (int way = 0; way < 2; ++way)
        {
            std::vector<float> out(wide.size());
            for (int a = 0; a < S; ++a)
            {
                double row = 0;
                auto is = [&](int b) { b = std::clamp(b, 0, S - 1); return double(way ? wide[at(a, b)] : wide[at(b, a)]); };
                for (int b = -4; b <= 4; ++b) row += is(b);
                for (int b = 0; b < S; ++b) { (way ? out[at(a, b)] : out[at(b, a)]) = float(row / 9); row += is(b + 5) - is(b - 4); }
            }
            wide.swap(out);
        }

    for (int v = 1; v + 1 < S; ++v)
        for (int u = 1; u + 1 < S; ++u)
        {
            const float y = high[at(u, v)];
            if (y < -9) continue;
            C c = p(u, v);
            const float wet = smooth((y + 9) / 9);
            mix(c, kShallow, .7f * wet * std::sqrt(wet));
            if (y > -.2f)
            {
                // the ground's own colour, in a screen's steps, with less green and purple than it has
                C land{};
                const int x = std::clamp(int(mp::world(u)) + N / 2, 1, N - 1), z = std::clamp(int(mp::world(v)) + N / 2, 1, N - 1);
                for (int b = -1; b < 1; ++b)
                    for (int a = -1; a < 1; ++a)
                    {
                        const size_t big = size_t(z + b) * N + size_t(x + a), small = size_t((z + b) / 2) * (N / 2) + size_t((x + a) / 2);
                        const float tone = float(pack.steps[pack.tone[big]]) / 16, red = tone * (1 + float(int(pack.redder[small]) - 64) / 64), blue = tone * (1 + float(int(pack.bluer[small]) - 64) / 64);
                        land[0] += red / 4, land[1] += (16 * tone - 5 * red - 2 * blue) / 36, land[2] += blue / 4;
                    }
                const float light = .3f * land[0] + .59f * land[1] + .11f * land[2];
                const C muted{light * 1.04f, light * 1.0f, light * .82f};
                mix(land, muted, .45f);
                // (to the picture's left the world's x grows, and upwards its z)
                const float near_x = (high[at(u - 1, v)] - high[at(u + 1, v)]) / 4, near_z = (high[at(u, v - 1)] - high[at(u, v + 1)]) / 4;
                const float far_x = (wide[at(u - 1, v)] - wide[at(u + 1, v)]) / 4, far_z = (wide[at(u, v - 1)] - wide[at(u, v + 1)]) / 4;
                const float shine = 1.02f - std::clamp((near_x + near_z) * .2f, -.18f, .2f) - std::clamp((far_x + far_z) * .32f, -.22f, .24f);
                for (size_t k = 0; k < 3; ++k) land[k] = std::clamp(land[k] * shine, 0.0f, 255.0f);
                mix(land, kSand, .8f * (1 - smooth((y - .2) / 1.3)));
                mix(land, kTrench, .8f * ditch[at(u, v)]);
                mix(c, land, smooth((y + .2) / .5));
            }
            p.set(u, v, c);
        }

    // Shapes with soft edges: `far_(u, v)` says how many points a point lies outside.
    auto paint = [&](double u0, double v0, double u1, double v1, const C &to, float a, bool land_only, auto far_) {
        for (int v = std::max(0, int(std::min(v0, v1)) - 2); v <= std::min(S - 1, int(std::max(v0, v1)) + 2); ++v)
            for (int u = std::max(0, int(std::min(u0, u1)) - 2); u <= std::min(S - 1, int(std::max(u0, u1)) + 2); ++u)
            {
                const float t = float(std::clamp(.5 - far_(double(u), double(v)), 0.0, 1.0)) * a;
                if (t <= 0 || (land_only && high[at(u, v)] < 0)) continue;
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
            const double dx = pu - u, dz = pv - v;
            return std::max(std::abs(dx * cs - dz * sn) - hx, std::abs(dx * sn + dz * cs) - hz);
        });
    };
    auto line = [&](const std::vector<std::array<double, 2>> &way, double half, const C &to, float a, bool land_only) {
        for (size_t k = 0; k + 1 < way.size(); ++k) // each stretch for itself: where two meet, the same colour lies on itself
        {
            const double u0 = mp::point(way[k][0]), v0 = mp::point(way[k][1]), x = mp::point(way[k + 1][0]) - u0, y = mp::point(way[k + 1][1]) - v0, most = std::max(1e-9, x * x + y * y);
            paint(std::min(u0, u0 + x) - half, std::min(v0, v0 + y) - half, std::max(u0, u0 + x) + half, std::max(v0, v0 + y) + half, to, a, land_only, [=](double u, double v) {
                const double t = std::clamp(((u - u0) * x + (v - v0) * y) / most, 0.0, 1.0);
                return std::hypot(u - u0 - x * t, v - v0 - y * t) - half;
            });
        }
    };
    const Layout &l = sea.places;
    auto is = [](const Put &q, const char *what) { return q.what.rfind(what, 0) == 0; };
    for (const Put &q : l.puts)
    {
        if (is(q, "pine_tall") || is(q, "acacia") || is(q, "beech")) dot(q.x, q.z, 1.5, kLeaf, .4f);
        else if (is(q, "pine_bent") || is(q, "birch")) dot(q.x, q.z, 1.1, kLeaf, .36f);
    }
    auto place = [&](const Put &q, const Floor &f, double more, const C &to, float a, bool land_only) {
        const double t = q.heading * 3.14159265358979 / 180;
        box(q.x + std::cos(t) * f.mid_x + std::sin(t) * f.mid_z, q.z - std::sin(t) * f.mid_x + std::cos(t) * f.mid_z, std::max(f.half_x, .9) + more, std::max(f.half_z, .9) + more, q.heading, to, a, land_only);
    };
    auto trench = [&](const Put &q) { return is(q, "straight_18m") || is(q, "bend_") || is(q, "curved_") || is(q, "t_cross") || is(q, "trenchwall"); };
    auto bridge = [&](const Put &q) { return is(q, "bridge_stone") || is(q, "com_bridge_t07"); };
    auto house = [&](const Put &q, const Floor &f) { return !trench(q) && !bridge(q) && std::min(f.half_x, f.half_z) > 2.5; };
    each_floor(sea, [&](const Put &q, const Floor &f) { if (house(q, f)) place(q, f, 3.5, kYard, .6f, true); });
    each_floor(sea, [&](const Put &q, const Floor &f) { if (trench(q)) place(q, f, 0, kTrench, .75f, true); });
    for (const auto &d : docks) line({{d[0], d[1]}, {d[2], d[3]}}, 1.5, kDock, 1, false);
    for (const Road &q : l.burns) line(Sea::rounded(q.way), .6, kBurn, .75f, true);
    for (const Road &q : l.roads) if (q.kind == "path") line(Sea::rounded(q.way), .6, kPath, .8f, true);
    for (const Road &q : l.roads) if (q.kind != "path") line(Sea::rounded(q.way), q.kind == "track" ? .8 : 1.1, kRoad, 1, true);
    box(kStrip[0], kStrip[1], kStrip[2], kStrip[3], 0, kRoad, 1, true);
    for (const Put &q : l.puts)
        if (bridge(q)) // over the water, along its own x: dark sides, and the road on it
        {
            const double half = is(q, "bridge_stone") ? 17 : 19, a = q.heading * 3.14159265358979 / 180, x = std::cos(a) * half, z = -std::sin(a) * half;
            line({{q.x - x, q.z - z}, {q.x + x, q.z + z}}, 2.3, kDock, 1, false), line({{q.x - x, q.z - z}, {q.x + x, q.z + z}}, 1.1, kRoad, 1, false);
        }
    each_floor(sea, [&](const Put &q, const Floor &f) { if (is(q, "castle_wall")) place(q, f, 0, kRoof, .8f, false); });
    each_floor(sea, [&](const Put &q, const Floor &f) { if (house(q, f)) place(q, f, 0, kRoof, 1, false); });
}

} // namespace bf::reborn::large::arran
