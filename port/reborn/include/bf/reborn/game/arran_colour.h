// The colour of the Isle of Arran's ground (docs/r2d/arran.md). Every ground program of the game reads one picture that spans the
// level: the light baked on its island, in grey. On our land this picture holds the ground's own colour, each square metre of it, and
// the four programs that draw the land lay it on every kind of ground (arran_programs.inc says what changes in them). So a hillside
// goes over from grass to heather to granite without a line, and the game's own pictures of grass, rock, sand and earth give the grain.
// The grass that grows there takes the same colour, and so do the flat roads.
#pragma once

#include "arran_floors.h"
#include "arran_pack.h"
#include "large_level.h"

#include <bit>
#include <span>

namespace bf::reborn::large::arran
{

// ---- the programs

struct Change { uint16_t at; char kind; uint32_t x, y, z; }; // our part of one instruction
struct Number { uint16_t row, lane; float is; };             // one of the program's own numbers
struct Program { uint64_t word; uint32_t size; int first; std::span<const Change> changes; std::span<const Number> numbers; };

#include "arran_programs.inc"

inline uint64_t word_of(const uint8_t *p, size_t n)
{
    uint64_t h = 0xCBF29CE484222325;
    for (size_t k = 0; k < n; ++k) h = (h ^ p[k]) * 0x100000001B3;
    return h;
}

// Changes them in the level's list of programs. Each stands there as a container (large_shaders.h says how it is laid out).
inline void colour_programs(Bytes &b)
{
    // What of an instruction is ours to write, by the kind of change: a picture's target ('f', with its place 'g'), one source ('0', '1',
    // '2'), the whole half that counts with four numbers at once as a product ('m') or as a product and a sum ('a'). The other half stays.
    // The rock is written anew, seen from the side where it is steep: whole instructions ('w'), the half that counts with one number ('s'),
    // a picture read as the program does it at another place, with a target and a place of ours ('t'), and what a run of six is made of ('c').
    auto ours = [](char kind) -> std::array<uint32_t, 3> {
        if (kind == 'w') return {~0u, ~0u, ~0u};
        if (kind == 's') return {0xFEF03F00, 0x010000FF, 0x200000FF};
        if (kind == 't') return {0x3C03F7E0, 0xFFF, 0};
        if (kind == 'f') return {0x3F000, 0xFFF, 0};
        if (kind == 'g') return {0x3F7E0, 0xFFF, 0};
        if (kind == 'm') return {0x010F80BF, 0x06FFFF00, 0xDFFFFF00};
        if (kind == 'a') return {0x010F80BF, 0x07FFFFFF, 0xFFFFFFFF};
        const int k = kind - '0', at = 16 - 8 * k;
        return {0, 255u << at | 1u << (26 - k), 255u << at | 1u << (31 - k)};
    };
    size_t found = 0;
    for (size_t h = 0; h + 36 <= b.size(); ++h)
    {
        if (be32(&b[h]) != 0x102A1100) continue;
        const uint32_t head = be32(&b[h + 4]), body = be32(&b[h + 8]), table = be32(&b[h + 20]), program = be32(&b[h + 24]);
        if (head > 0x4000 || body > 0x20000 || h + head + body > b.size() || !table || table + 32 > head || !program || program + 8 > head) continue;
        const size_t code = h + head + be32(&b[h + program]), size = be32(&b[h + program + 4]), numbers = h + head + be32(&b[h + table + 24]);
        if (code + size > b.size()) continue;
        for (const Program &p : kPrograms)
        {
            if (size != p.size || word_of(&b[code], size) != p.word) continue;
            const uint32_t entry = be32(&b[h + table + 20]);
            need(int(entry >> 16) - 256 == p.first, "a program of the ground is not as known");
            const std::vector<uint8_t> was(b.begin() + ptrdiff_t(code), b.begin() + ptrdiff_t(code + size));
            for (const Change &c : p.changes)
            {
                if (c.kind == 'c') // two runs lie in three words: what each of the six is, and the condition
                {
                    uint8_t *at = &b[code + size_t(c.at / 2) * 12];
                    if (c.at % 2 == 0) set32(at, (be32(at) & ~0x0FFF0000u) | c.x), set32(at + 4, (be32(at + 4) & 0xFFFF0000u) | c.y);
                    else set32(at + 8, c.y << 16 | (be32(at + 8) & 0xF000u) | c.x >> 16);
                    continue;
                }
                const std::array<uint32_t, 3> mine = ours(c.kind), is{c.x, c.y, c.kind == 't' ? 0 : c.z};
                const uint8_t *from = c.kind == 't' ? &was[size_t(c.z) * 12] : &b[code + c.at * 12];
                for (size_t w = 0; w < 3; ++w) set32(&b[code + c.at * 12 + w * 4], (be32(from + w * 4) & ~mine[w]) | is[w]);
            }
            for (const Number &q : p.numbers) { need(q.row < (entry & 0xFFFF) / 4, "a program of the ground is not as known"); set32(&b[numbers + q.row * 16 + q.lane * 4], std::bit_cast<uint32_t>(q.is)); }
            ++found;
            break;
        }
    }
    need(found >= kPrograms.size(), "the programs of the ground are not as known");
}

// ---- the picture

// 4 x 4 points (red, green, blue, in a screen's 255 steps) in the card's packed form, 8 bytes as the console has them: two ends in 5, 6 and 5
// bits and for each point one of four places between them. So few bits would paint pink and green fields on grey rock. So the ends are
// chosen for the whole square's mean, the places between them are mixed like a printer's dots, and what is still missing goes on into the
// squares around it (`owed`, the squares of this row and of the next).
struct Owed
{
    std::vector<std::array<double, 3>> here, next;
    explicit Owed(int blocks) : here(size_t(blocks) + 2), next(size_t(blocks) + 2) {}
    void row() { here.swap(next), std::fill(next.begin(), next.end(), std::array<double, 3>{}); }
};
inline void pack_points(const std::array<std::array<double, 3>, 16> &points, Owed &owed, size_t x, uint8_t *to)
{
    constexpr std::array<double, 3> kFull{31, 63, 31}, kStep{255.0 / 31, 255.0 / 63, 255.0 / 31}, kWeigh{1, 1.4, .8};
    constexpr std::array<uint8_t, 16> kDots{0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
    const std::array<double, 3> before = owed.here[x + 1];
    std::array<double, 3> mean{}, axis{}, lo{}, hi{};
    std::array<std::array<double, 3>, 16> px = points;
    for (auto &p : px) for (size_t k = 0; k < 3; ++k) p[k] = std::clamp(p[k] + before[k], 0.0, 255.0), mean[k] += p[k] / 16;
    std::array<double, 6> co{};
    lo = hi = px[0];
    for (const auto &p : px)
    {
        const double a = p[0] - mean[0], b = p[1] - mean[1], c = p[2] - mean[2];
        co[0] += a * a, co[1] += a * b, co[2] += a * c, co[3] += b * b, co[4] += b * c, co[5] += c * c;
        for (size_t k = 0; k < 3; ++k) lo[k] = std::min(lo[k], p[k]), hi[k] = std::max(hi[k], p[k]);
    }
    axis = {co[1] < 0 ? lo[0] - hi[0] : hi[0] - lo[0], hi[1] - lo[1], co[4] < 0 ? lo[2] - hi[2] : hi[2] - lo[2]};
    for (int turn = 0; turn < 3; ++turn)
    {
        const std::array<double, 3> v{co[0] * axis[0] + co[1] * axis[1] + co[2] * axis[2], co[1] * axis[0] + co[3] * axis[1] + co[4] * axis[2], co[2] * axis[0] + co[4] * axis[1] + co[5] * axis[2]};
        const double most = std::max({std::abs(v[0]), std::abs(v[1]), std::abs(v[2])});
        if (most < 1e-9) break;
        for (size_t k = 0; k < 3; ++k) axis[k] = v[k] / most;
    }
    const double long_ = axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2];
    double least = 0, most = 0;
    if (long_ > 1e-9)
        for (const auto &p : px)
        {
            const double t = ((p[0] - mean[0]) * axis[0] + (p[1] - mean[1]) * axis[1] + (p[2] - mean[2]) * axis[2]) / long_;
            least = std::min(least, t), most = std::max(most, t);
        }
    // Each end's numbers rounded up or down, 64 ways: the one whose line goes nearest to the mean.
    std::array<std::array<int, 4>, 3> way{};
    for (size_t k = 0; k < 3; ++k)
    {
        const double a = std::clamp(mean[k] + axis[k] * least * .94, 0.0, 255.0) / kStep[k], b = std::clamp(mean[k] + axis[k] * most * .94, 0.0, 255.0) / kStep[k];
        const int top = int(kFull[k]), a0 = std::min(int(a), top), b0 = std::min(int(b), top);
        way[k] = {a0, std::min(a0 + 1, top), b0, std::min(b0 + 1, top)};
    }
    double best = 1e30;
    std::array<int, 3> one{}, two{};
    for (unsigned w = 0; w < 64; ++w)
    {
        double dd = 0, dm = 0, mm = 0;
        for (size_t k = 0; k < 3; ++k)
        {
            const double a = way[k][w >> k & 1] * kStep[k], d = way[k][2 + (w >> (k + 3) & 1)] * kStep[k] - a, m = mean[k] - a;
            dd += d * d * kWeigh[k], dm += d * m * kWeigh[k], mm += m * m * kWeigh[k];
        }
        const double t = dd > 0 ? std::clamp(dm / dd, 0.0, 1.0) : 0, off = mm - 2 * t * dm + t * t * dd + dd * .004;
        if (off < best) { best = off; for (size_t k = 0; k < 3; ++k) one[k] = way[k][w >> k & 1], two[k] = way[k][2 + (w >> (k + 3) & 1)]; }
    }
    auto word = [](const std::array<int, 3> &a) { return a[0] << 11 | a[1] << 5 | a[2]; };
    if (word(one) < word(two)) std::swap(one, two);
    const int first = word(one), second = word(two);
    to[0] = uint8_t(first >> 8), to[1] = uint8_t(first), to[2] = uint8_t(second >> 8), to[3] = uint8_t(second);
    std::array<double, 3> a{}, d{}, made{};
    double dd = 0;
    for (size_t k = 0; k < 3; ++k) a[k] = one[k] * kStep[k], d[k] = two[k] * kStep[k] - a[k], dd += d[k] * d[k] * kWeigh[k];
    const double dots = dd < 900 ? 1 : std::max(.25, 900 / dd); // on hard edges the nearest place counts
    for (size_t v = 0; v < 4; ++v)
    {
        uint8_t row = 0;
        for (size_t u = 0; u < 4; ++u)
        {
            const auto &p = px[v * 4 + u];
            int q = 0;
            if (dd > 0)
            {
                const double t = ((p[0] - a[0]) * d[0] * kWeigh[0] + (p[1] - a[1]) * d[1] * kWeigh[1] + (p[2] - a[2]) * d[2] * kWeigh[2]) / dd;
                q = std::clamp(int(std::floor(t * 3 + .5 + ((kDots[v * 4 + u] + .5) / 16 - .5) * dots)), 0, 3);
            }
            for (size_t k = 0; k < 3; ++k) made[k] += (a[k] + d[k] * q / 3) / 16;
            row |= uint8_t((q == 0 ? 0 : q == 3 ? 1 : q + 1) << (u * 2));
        }
        to[(4 + v) ^ 1] = row;
    }
    for (size_t k = 0; k < 3; ++k)
    {
        const double left = std::clamp(mean[k] - made[k], -kStep[k], kStep[k]);
        owed.here[x + 2][k] += left * 7 / 16, owed.next[x][k] += left * 3 / 16, owed.next[x + 1][k] += left * 5 / 16, owed.next[x + 2][k] += left / 16;
    }
}

// Writes the picture in the place of Wake Island's baked light (2,048 x 2,048, packed 4 x 4 points in 8 bytes, 12 sizes).
inline void paint_picture(Bytes &res, const Sea &sea)
{
    constexpr int N = Pack::N;
    need(res.size() == 2818140 && be32(&res[8]) == 0 && be32(&res[16]) == uint32_t(N) && be32(&res[20]) == uint32_t(N) && be32(&res[28]) == 12, "the island's light picture is not as known");
    const SharedPack held = shared_pack();
    const Pack &pack = *held;

    // What stands on the ground darkens it: under a roof most, a little of it to one side, soft under trees and bushes.
    std::vector<uint8_t> dark(size_t(N) * N, 0);
    auto shade = [&](double x, double z, double half_x, double half_z, double heading, double round, double soft, double how) {
        const double a = heading * 3.14159265358979 / 180, cs = std::cos(a), sn = std::sin(a), reach = (round > 0 ? round : std::hypot(half_x, half_z)) + soft;
        for (int r = std::max(0, int(z + 1024 - reach)); r <= std::min(N - 1, int(z + 1024 + reach) + 1); ++r)
            for (int c = std::max(0, int(x + 1024 - reach)); c <= std::min(N - 1, int(x + 1024 + reach) + 1); ++c)
            {
                const double dx = c + .5 - 1024 - x, dz = r + .5 - 1024 - z;
                const double out = round > 0 ? std::sqrt(dx * dx + dz * dz) - round : std::max(std::abs(dx * cs - dz * sn) - half_x, std::abs(dx * sn + dz * cs) - half_z);
                const double t = std::clamp(.5 - out / soft, 0.0, 1.0);
                uint8_t &v = dark[size_t(r) * N + size_t(c)];
                v = std::max(v, uint8_t(t * t * (3 - 2 * t) * how * 255));
            }
    };
    each_floor(sea, [&](const Put &q, const Floor &f) {
        const double t = q.heading * 3.14159265358979 / 180, cs = std::cos(t), sn = std::sin(t);
        const double x = q.x + cs * f.mid_x + sn * f.mid_z, z = q.z - sn * f.mid_x + cs * f.mid_z;
        shade(x, z, f.half_x + .3, f.half_z + .3, q.heading, 0, 2.4, 1);
        shade(x + 1.9, z - 1.1, f.half_x + .3, f.half_z + .3, q.heading, 0, 4.5, .6); // away from the evening's sun (arran_light.h)
    });
    // Trees, bushes and stones: round and soft; walls, sandbags and boxes: as long and wide as they are.
    struct Small { const char *begins; double half_x, half_z, soft, how; };
    static constexpr std::array<Small, 23> kSmall{{
        {"pine_tall", 3, 0, 3, .6}, {"pine_bent", 2.6, 0, 2.6, .65}, {"pine_dead", .8, 0, 1.6, .5}, {"birch", 2.3, 0, 2.4, .55}, {"gorse", 1, 0, 1.6, .7}, {"acacia", 3.2, 0, 2.4, .7},
        {"beech", 2.6, 0, 2.4, .7}, {"fill_tree", 3, 0, 2.4, .7}, {"mebush", 1.2, 0, 2.2, .55}, {"boulder_granite_c", 2.5, 0, 1.8, .8}, {"boulder", 1.7, 0, 1.8, .75}, {"cliff", 1.8, 0, 2.2, .7},
        {"container", 1.8, 0, 2.2, .7}, {"tank", 1.8, 0, 2.2, .7}, {"drystone_gap", 1.2, .4, 1.1, .6}, {"drystone", 1.7, .35, 1.3, .75}, {"seawall", 3.2, .8, 1.4, .7}, {"barriersandbag", 1.5, .5, 1.2, .75},
        {"dragonteeth", 1, 0, 1.3, .7}, {"peat_stack", 1.2, .8, 1.2, .7}, {"hay_stook", .7, 0, 1.3, .6}, {"cart", 1.7, .8, 1.3, .6}, {"box_medium", .6, .6, 1, .6},
    }};
    for (const Put &q : sea.places.puts)
        for (const Small &s : kSmall)
            if (q.what.rfind(s.begins, 0) == 0)
            {
                shade(q.x + .4, q.z - .25, s.half_x, s.half_z, q.heading, s.half_z > 0 ? 0 : s.half_x, s.soft, s.how);
                break;
            }

    // The fine grain, 512 m of it: patches of 2, 4 and 8 m, half above and half below nothing.
    constexpr int G = 512;
    std::vector<int8_t> grain(size_t(G) * G);
    {
        auto at = [](uint32_t x, uint32_t y, uint32_t s) { uint32_t h = x * 0x9E3779B1u ^ y * 0x85EBCA77u ^ s * 0xC2B2AE3Du; h ^= h >> 15, h *= 0x2C1B3C6Du, h ^= h >> 12, h *= 0x297A2D39u, h ^= h >> 15; return int(h & 255); };
        for (int y = 0; y < G; ++y)
            for (int x = 0; x < G; ++x)
            {
                int all = (at(uint32_t(x), uint32_t(y), 1) - 128) * 3;
                for (int cell : {2, 4, 8})
                {
                    const int m = G / cell - 1, cx = x / cell, cy = y / cell, fx = x % cell, fy = y % cell;
                    const uint32_t s = uint32_t(cell);
                    auto v = [&](int i, int j) { return at(uint32_t((cx + i) & m), uint32_t((cy + j) & m), s); };
                    const int top = v(0, 0) * (cell - fx) + v(1, 0) * fx, low = v(0, 1) * (cell - fx) + v(1, 1) * fx;
                    all += ((top * (cell - fy) + low * fy) / (cell * cell) - 128) * 4;
                }
                grain[size_t(y) * G + size_t(x)] = int8_t(std::clamp(all / 8, -127, 127));
            }
    }

    // The largest size: the pack's colour, with the grain and the shade on it.
    std::vector<float> px(size_t(N) * N * 3);
    for (int r = 0; r < N; ++r)
        for (int c = 0; c < N; ++c)
        {
            auto hue = [&](const std::vector<uint8_t> &of) { // between the four nearest of them, 2 m apart
                constexpr int H = N / 2;
                const int x = std::clamp(c * 2 - 1, 0, 4 * H - 4), y = std::clamp(r * 2 - 1, 0, 4 * H - 4), i = x / 4, j = y / 4, fx = x % 4, fy = y % 4, i2 = std::min(i + 1, H - 1), j2 = std::min(j + 1, H - 1);
                auto v = [&](int a, int b) { return int(of[size_t(b) * H + size_t(a)]) - 64; };
                return ((v(i, j) * (4 - fx) + v(i2, j) * fx) * (4 - fy) + (v(i, j2) * (4 - fx) + v(i2, j2) * fx) * fy) / 4; // in 256ths of the tone
            };
            const size_t at = size_t(r) * N + size_t(c);
            const int tone = pack.steps[pack.tone[at]], red = tone + tone * hue(pack.redder) / 256, blue = tone + tone * hue(pack.bluer) / 256, green = (16 * tone - 5 * red - 2 * blue) / 9;
            const bool dry = sea.h[at] * kUnit > kWater - .3;
            const int g = dry ? grain[size_t(r % G) * G + size_t(c % G)] : 0, d = dark[at]; // in 1/1,000: grain 60 at most, shade 280
            const int by = 1000 + g * 60 / 127, k[3] = {by * (1000 - d * 250 / 255) / 1000, by * (1000 - d * 270 / 255) / 1000, by * (1000 - d * 285 / 255) / 1000}, is[3] = {red, green, blue};
            for (size_t q = 0; q < 3; ++q) px[at * 3 + q] = float(std::clamp(is[q] * k[q] / 1000, 0, 4080)) / 16;
        }

    // Each size into its place: the large ones have rooms of their own, those of 16 points and less share one.
    set32(&res[12], 1); // its values are those of a screen, as in the game's pictures of ground
    size_t room = 92;
    for (int w = N, size = 0; w > 0; w /= 2, ++size)
    {
        const int blocks = std::max(1, w / 4);
        int x0 = 0, y0 = 0, wide = std::max(32, blocks);
        if (w <= 16) { const int k = size - 7; if (k < 3) x0 = (16 >> k) / 4; else y0 = (16 >> (k - 2)) / 4; wide = 32; }
        Owed owed(blocks);
        for (int y = 0; y < blocks; ++y, owed.row())
            for (int x = 0; x < blocks; ++x)
            {
                std::array<std::array<double, 3>, 16> of;
                for (int v = 0; v < 4; ++v) for (int u = 0; u < 4; ++u)
                {
                    const float *p = &px[(size_t(std::min(y * 4 + v, w - 1)) * size_t(w) + size_t(std::min(x * 4 + u, w - 1))) * 3];
                    of[size_t(v * 4 + u)] = {p[0], p[1], p[2]};
                }
                pack_points(of, owed, size_t(x), &res[room + tiled(x0 + x, y0 + y, wide, 8) * 8]);
            }
        if (w > 16) room += std::max<size_t>(8192, size_t(blocks) * size_t(blocks) * 8);
        if (w == 1) break;
        std::vector<float> half(size_t(w / 2) * size_t(w / 2) * 3); // light is added as squares of the values
        for (int y = 0; y < w / 2; ++y) for (int x = 0; x < w / 2; ++x) for (int q = 0; q < 3; ++q)
        {
            float all = 0;
            for (int k = 0; k < 4; ++k) { const float v = px[(size_t(y * 2 + k / 2) * size_t(w) + size_t(x * 2 + k % 2)) * 3 + size_t(q)]; all += v * v; }
            half[(size_t(y) * size_t(w / 2) + size_t(x)) * 3 + size_t(q)] = std::sqrt(all / 4);
        }
        px.swap(half);
    }
}

} // namespace bf::reborn::large::arran
