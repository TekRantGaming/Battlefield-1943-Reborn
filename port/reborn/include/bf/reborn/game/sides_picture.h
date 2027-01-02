// The game's pictures as points and back (docs/r2d/sides.md), for what is painted over on the player's PC: 92 bytes of header, then
// every size in rooms of 32 x 32 blocks, in the console's tiled order, with the two bytes of every word the other way round.
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <thread>

#include "sides_files.h"

namespace bf::reborn::sides
{

struct Picture
{
    int w = 0, h = 0;
    Bytes rgba; // 4 bytes a point, the first row at the top
    std::uint8_t *at(int x, int y) { return &rgba[(std::size_t(y) * std::size_t(w) + std::size_t(x)) * 4]; }
    const std::uint8_t *at(int x, int y) const { return &rgba[(std::size_t(y) * std::size_t(w) + std::size_t(x)) * 4]; }
};

namespace picture
{

enum class Form { none, dxt1, dxt5, dxt5a, dxn };
inline Form form_of(std::uint32_t f)
{
    switch (f)
    {
    case 0: case 6: case 18: case 22: case 25: case 26: case 27: return Form::dxt1;
    case 2: case 19: case 20: return Form::dxt5;
    case 3: return Form::dxt5a;
    case 4: case 17: return Form::dxn;
    default: return Form::none;
    }
}
inline std::size_t block(Form f) { return f == Form::dxt1 || f == Form::dxt5a ? 8 : 16; }
inline int lg(int v) { return v > 1 ? int(std::bit_width(unsigned(v - 1))) : 0; }

// A block's number in a tiled room that is `width` blocks wide.
inline std::size_t tiled(int x, int y, int width, std::size_t size)
{
    const int al = (width + 31) & ~31, lb = int(size >> 2) + int((size >> 1) >> (size >> 2));
    const int macro = ((x >> 5) + (y >> 5) * (al >> 5)) << (lb + 7), micro = ((x & 7) + ((y & 6) << 2)) << lb;
    const int off = macro + ((micro & ~15) << 1) + (micro & 15) + ((y & 8) << (3 + lb)) + ((y & 1) << 4);
    return std::size_t((((off & ~511) << 3) + ((off & 448) << 2) + (off & 63) + ((y & 16) << 7) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)) >> lb);
}

// Where each size lies: its room, how many blocks a row of the room has, its first block in it, and its own blocks.
struct Place
{
    std::size_t at;
    int row, x, y, bw, bh;
};
inline std::vector<Place> places(int w, int h, int levels, std::size_t size, std::size_t &all)
{
    std::vector<Place> out;
    const auto up = [](int a) { return ((a + 3) / 4 + 31) & ~31; };
    const int base = std::max(0, std::min(lg(w), lg(h)) - 4); // the sizes from here share one room
    std::size_t at = 0, tail = 0;
    int tail_row = 0;
    for (int n = 0; n < levels; ++n)
    {
        const int lw = std::max(1, w >> n), lh = std::max(1, h >> n), bw = std::max(1, (lw + 3) / 4), bh = std::max(1, (lh + 3) / 4);
        const int rw = up(n ? 1 << std::max(0, lg(w) - n) : lw), rh = up(n ? 1 << std::max(0, lg(h) - n) : lh);
        if (n >= base && levels > 1)
        {
            if (!tail_row) tail = at, tail_row = rw, at += std::size_t(rw) * std::size_t(rh) * size;
            const int k = n - base;
            const bool wide = lg(w) > lg(h);
            int x = 0, y = 0;
            if (k < 3) (wide ? y : x) = 16 >> k;
            else (wide ? x : y) = (1 << ((wide ? lg(w) : lg(h)) - base)) >> (k - 2);
            out.push_back({tail, tail_row, x / 4, y / 4, bw, bh});
        }
        else out.push_back({at, rw, 0, 0, bw, bh}), at += std::size_t(rw) * std::size_t(rh) * size;
    }
    all = at;
    return out;
}

using Block = std::array<std::uint8_t, 64>; // 16 points

inline void colours(const std::uint8_t *b, bool four_always, Block &to)
{
    const auto wide = [](std::uint32_t v) { return std::array<int, 3>{int(v >> 11 & 31) * 255 / 31, int(v >> 5 & 63) * 255 / 63, int(v & 31) * 255 / 31}; };
    const std::uint32_t c0 = b[0] | b[1] << 8, c1 = b[2] | b[3] << 8;
    const auto p0 = wide(c0), p1 = wide(c1);
    const bool four = four_always || c0 > c1;
    std::uint32_t bits = b[4] | b[5] << 8 | b[6] << 16 | std::uint32_t(b[7]) << 24;
    for (std::size_t k = 0; k < 16; ++k, bits >>= 2)
    {
        const std::uint32_t i = bits & 3;
        for (std::size_t q = 0; q < 3; ++q)
            to[k * 4 + q] = std::uint8_t(i == 0 ? p0[q] : i == 1 ? p1[q] : i == 2 ? (four ? (2 * p0[q] + p1[q]) / 3 : (p0[q] + p1[q]) / 2) : four ? (p0[q] + 2 * p1[q]) / 3 : 0);
        to[k * 4 + 3] = i == 3 && !four ? 0 : 255;
    }
}
inline std::array<int, 8> steps(int a0, int a1)
{
    std::array<int, 8> p{a0, a1, 0, 0, 0, 0, 0, 255};
    if (a0 > a1) for (int i = 1; i < 7; ++i) p[std::size_t(i) + 1] = ((7 - i) * a0 + i * a1) / 7;
    else for (int i = 1; i < 5; ++i) p[std::size_t(i) + 1] = ((5 - i) * a0 + i * a1) / 5;
    return p;
}
inline void single(const std::uint8_t *b, Block &to, std::size_t channel)
{
    const auto p = steps(b[0], b[1]);
    std::uint64_t bits = 0;
    for (std::size_t i = 0; i < 6; ++i) bits |= std::uint64_t(b[2 + i]) << (8 * i);
    for (std::size_t k = 0; k < 16; ++k, bits >>= 3) to[k * 4 + channel] = std::uint8_t(p[bits & 7]);
}

// The other way. Two ends along the line on which the colours lie, moved once to where the sixteen points want them.
inline void pack_colours(const Block &from, std::uint8_t *b, bool holes)
{
    std::array<float, 3> mean{}, axis{};
    int many = 0;
    bool hole = false;
    for (std::size_t k = 0; k < 16; ++k)
    {
        if (holes && from[k * 4 + 3] < 128) { hole = true; continue; }
        ++many;
        for (std::size_t q = 0; q < 3; ++q) mean[q] += from[k * 4 + q];
    }
    if (!many) { std::memset(b, 0, 4), std::memset(b + 4, 255, 4); return; } // all holes
    for (float &m : mean) m /= float(many);
    std::array<float, 6> cov{};
    const auto solid = [&](std::size_t k) { return !holes || from[k * 4 + 3] >= 128; };
    for (std::size_t k = 0; k < 16; ++k)
    {
        if (!solid(k)) continue;
        const float r = from[k * 4] - mean[0], g = from[k * 4 + 1] - mean[1], u = from[k * 4 + 2] - mean[2];
        cov[0] += r * r, cov[1] += r * g, cov[2] += r * u, cov[3] += g * g, cov[4] += g * u, cov[5] += u * u;
    }
    axis = {cov[0] + .01f, cov[3] + .01f, cov[5] + .01f};
    for (int i = 0; i < 5; ++i)
    {
        const std::array<float, 3> a{cov[0] * axis[0] + cov[1] * axis[1] + cov[2] * axis[2], cov[1] * axis[0] + cov[3] * axis[1] + cov[4] * axis[2], cov[2] * axis[0] + cov[4] * axis[1] + cov[5] * axis[2]};
        const float top = std::max({std::fabs(a[0]), std::fabs(a[1]), std::fabs(a[2])});
        if (top < 1e-4f) break;
        axis = {a[0] / top, a[1] / top, a[2] / top};
    }
    const float len = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
    for (float &a : axis) a /= std::max(len, 1e-6f);
    float lo = 1e9f, hi = -1e9f;
    for (std::size_t k = 0; k < 16; ++k)
    {
        if (!solid(k)) continue;
        float t = 0;
        for (std::size_t q = 0; q < 3; ++q) t += (from[k * 4 + q] - mean[q]) * axis[q];
        lo = std::min(lo, t), hi = std::max(hi, t);
    }
    std::array<float, 3> e0, e1;
    const float in = hole ? 0 : (hi - lo) / 16;
    for (std::size_t q = 0; q < 3; ++q) e0[q] = mean[q] + axis[q] * (hi - in), e1[q] = mean[q] + axis[q] * (lo + in);
    const auto small = [](const std::array<float, 3> &c) {
        const auto r = [](float v, float top) { return std::uint32_t(std::clamp(std::lround(v * top / 255), 0l, long(top))); };
        return r(c[0], 31) << 11 | r(c[1], 63) << 5 | r(c[2], 31);
    };
    std::uint32_t best_bits = 0, b0 = 0, b1 = 0;
    long least = -1;
    for (int pass = 0; pass < 2; ++pass)
    {
        std::uint32_t c0 = small(e0), c1 = small(e1);
        if (hole ? c0 > c1 : c0 < c1) std::swap(c0, c1);
        if (!hole && c0 == c1) { if (c1) --c1; else ++c0; }
        const std::uint8_t head[8] = {std::uint8_t(c0), std::uint8_t(c0 >> 8), std::uint8_t(c1), std::uint8_t(c1 >> 8), 0xE4, 0xE4, 0xE4, 0xE4};
        Block four;
        colours(head, !hole, four); // its first four points: the four colours
        std::uint32_t bits = 0;
        long error = 0;
        std::array<float, 3> x{}, y{};
        float aa = 0, ab = 0, bb = 0;
        for (std::size_t k = 0; k < 16; ++k)
        {
            std::uint32_t pick = 3;
            if (solid(k))
            {
                long near = -1;
                for (std::uint32_t i = 0; i < (hole ? 3u : 4u); ++i)
                {
                    long d = 0;
                    for (std::size_t q = 0; q < 3; ++q) { const long v = long(from[k * 4 + q]) - four[i * 4 + q]; d += v * v * (q == 1 ? 2 : 1); }
                    if (near < 0 || d < near) near = d, pick = i;
                }
                error += near;
                const float w = pick == 0 ? 1.f : pick == 1 ? 0.f : hole ? .5f : pick == 2 ? 2 / 3.f : 1 / 3.f;
                aa += w * w, ab += w * (1 - w), bb += (1 - w) * (1 - w);
                for (std::size_t q = 0; q < 3; ++q) x[q] += w * from[k * 4 + q], y[q] += (1 - w) * from[k * 4 + q];
            }
            bits |= pick << (2 * k);
        }
        if (least < 0 || error < least) least = error, best_bits = bits, b0 = c0, b1 = c1;
        const float det = aa * bb - ab * ab;
        if (error == 0 || std::fabs(det) < 1e-3f) break;
        for (std::size_t q = 0; q < 3; ++q) e0[q] = std::clamp((x[q] * bb - y[q] * ab) / det, 0.f, 255.f), e1[q] = std::clamp((y[q] * aa - x[q] * ab) / det, 0.f, 255.f);
    }
    b[0] = std::uint8_t(b0), b[1] = std::uint8_t(b0 >> 8), b[2] = std::uint8_t(b1), b[3] = std::uint8_t(b1 >> 8);
    for (int i = 0; i < 4; ++i) b[4 + i] = std::uint8_t(best_bits >> (8 * i));
}
inline void pack_single(const Block &from, std::uint8_t *b, std::size_t channel)
{
    int lo = 255, hi = 0;
    for (std::size_t k = 0; k < 16; ++k) lo = std::min<int>(lo, from[k * 4 + channel]), hi = std::max<int>(hi, from[k * 4 + channel]);
    b[0] = std::uint8_t(hi), b[1] = std::uint8_t(lo);
    const auto p = steps(hi, lo);
    std::uint64_t bits = 0;
    for (std::size_t k = 0; k < 16; ++k)
    {
        std::uint64_t pick = 0;
        for (std::uint64_t i = 1; i < (hi > lo ? 8u : 1u); ++i)
            if (std::abs(p[i] - from[k * 4 + channel]) < std::abs(p[pick] - from[k * 4 + channel])) pick = i;
        bits |= pick << (3 * k);
    }
    for (std::size_t i = 0; i < 6; ++i) b[2 + i] = std::uint8_t(bits >> (8 * i));
}

// Work on rows, on all of the PC's threads but a few.
template <class F> void rows(int many, const F &one)
{
    const int threads = std::clamp(int(std::thread::hardware_concurrency()) / 2, 1, 8);
    if (many < 32 || threads == 1) { for (int y = 0; y < many; ++y) one(y); return; }
    std::vector<std::thread> all;
    for (int t = 0; t < threads; ++t) all.emplace_back([&, t] { for (int y = t; y < many; y += threads) one(y); });
    for (std::thread &t : all) t.join();
}

} // namespace picture

// One size of one of the game's pictures. DXN: its two numbers in red and green. DXT5A: the one number in all three.
inline Picture read_picture(const Bytes &file, int level = 0)
{
    using namespace picture;
    need(file.size() > 92 && be32(&file[0]) == 3 && be32(&file[4]) == 0, "a picture is not as known");
    const Form form = form_of(be32(&file[8]));
    const int w = int(be32(&file[16])), h = int(be32(&file[20])), levels = int(be32(&file[28]));
    need(form != Form::none && w > 0 && h > 0 && w <= 4096 && h <= 4096 && level < levels, "a picture's form is not known");
    const std::size_t size = block(form);
    std::size_t all = 0;
    const Place p = places(w, h, levels, size, all)[std::size_t(level)];
    need(92 + all <= file.size(), "a picture is too short");
    Picture out;
    out.w = std::max(1, w >> level), out.h = std::max(1, h >> level);
    out.rgba.resize(std::size_t(out.w) * std::size_t(out.h) * 4);
    rows(p.bh, [&](int by) {
        for (int bx = 0; bx < p.bw; ++bx)
        {
            const std::uint8_t *from = &file[92 + p.at + tiled(bx + p.x, by + p.y, p.row, size) * size];
            std::uint8_t b[16];
            for (std::size_t k = 0; k < size; ++k) b[k] = from[k ^ 1];
            Block t;
            if (form == Form::dxt1) colours(b, false, t);
            else if (form == Form::dxt5) colours(b + 8, true, t), single(b, t, 3);
            else
            {
                t.fill(255), single(b, t, 0);
                if (form == Form::dxn) single(b + 8, t, 1);
                else for (std::size_t k = 0; k < 16; ++k) t[k * 4 + 1] = t[k * 4 + 2] = t[k * 4];
            }
            for (int y = 0; y < 4 && by * 4 + y < out.h; ++y)
                for (int x = 0; x < 4 && bx * 4 + x < out.w; ++x) std::memcpy(out.at(bx * 4 + x, by * 4 + y), &t[std::size_t(y * 4 + x) * 4], 4);
        }
    });
    return out;
}

// A picture as the game has it, with all its sizes: the form, the flags and the count of sizes of `like`, the size of `p`.
// `holes`: a DXT1 picture whose points are there or not (leaves).
inline Bytes write_picture(const Bytes &like, Picture p, bool holes = false)
{
    using namespace picture;
    need(like.size() > 92 && be32(&like[0]) == 3, "a picture is not as known");
    const Form form = form_of(be32(&like[8]));
    need(form != Form::none && std::has_single_bit(unsigned(p.w)) && std::has_single_bit(unsigned(p.h)), "a picture's form is not known");
    const int full = lg(std::max(p.w, p.h)) + 1, was = int(be32(&like[28])), was_full = lg(int(std::max(be32(&like[16]), be32(&like[20])))) + 1;
    const int levels = was == 1 ? 1 : std::max(1, full - (was_full - was));
    const std::size_t size = block(form);
    std::size_t all = 0;
    const std::vector<Place> at = places(p.w, p.h, levels, size, all);
    Bytes out(92 + all);
    std::memcpy(out.data(), like.data(), 92);
    put32(&out[16], std::uint32_t(p.w)), put32(&out[20], std::uint32_t(p.h)), put32(&out[28], std::uint32_t(levels)), put32(&out[32], std::uint32_t(all));
    for (int n = 0; n < levels; ++n)
    {
        const Place &q = at[std::size_t(n)];
        rows(q.bh, [&](int by) {
            for (int bx = 0; bx < q.bw; ++bx)
            {
                Block t;
                for (int y = 0; y < 4; ++y)
                    for (int x = 0; x < 4; ++x) std::memcpy(&t[std::size_t(y * 4 + x) * 4], p.at(std::min(bx * 4 + x, p.w - 1), std::min(by * 4 + y, p.h - 1)), 4);
                std::uint8_t b[16];
                if (form == Form::dxt1) pack_colours(t, b, holes);
                else if (form == Form::dxt5) pack_single(t, b, 3), pack_colours(t, b + 8, false);
                else
                {
                    pack_single(t, b, 0);
                    if (form == Form::dxn) pack_single(t, b + 8, 1);
                }
                // DXT5 always has four colours, whatever its two ends are: nothing to turn round
                std::uint8_t *to = &out[92 + q.at + tiled(bx + q.x, by + q.y, q.row, size) * size];
                for (std::size_t k = 0; k < size; ++k) to[k ^ 1] = b[k];
            }
        });
        if (n + 1 == levels) break;
        Picture half;
        half.w = std::max(1, p.w / 2), half.h = std::max(1, p.h / 2);
        half.rgba.resize(std::size_t(half.w) * std::size_t(half.h) * 4);
        rows(half.h, [&](int y) {
            for (int x = 0; x < half.w; ++x)
            {
                const int x0 = std::min(x * 2, p.w - 1), x1 = std::min(x * 2 + 1, p.w - 1), y0 = std::min(y * 2, p.h - 1), y1 = std::min(y * 2 + 1, p.h - 1);
                const std::uint8_t *four[4] = {p.at(x0, y0), p.at(x1, y0), p.at(x0, y1), p.at(x1, y1)};
                std::uint8_t *to = half.at(x, y);
                int there = 0;
                for (const std::uint8_t *f : four) there += f[3] >= 128;
                for (std::size_t c = 0; c < 4; ++c)
                {
                    int sum = 2, by = 4;
                    for (const std::uint8_t *f : four) sum += holes && c < 3 && there && f[3] < 128 ? 0 : f[c]; // a hole's colour does not bleed into the leaf
                    if (holes && c < 3 && there) by = there, sum = sum - 2 + by / 2;
                    to[c] = std::uint8_t(sum / by);
                }
                if (holes) to[3] = there >= 2 ? 255 : 0;
            }
        });
        p = std::move(half);
    }
    return out;
}

// ---- painting: what the recipes need

// A small map of ours, read at any point between its own: `channels` numbers a point.
struct Map
{
    int w = 0, h = 0, channels = 0;
    const std::uint8_t *data = nullptr;
    Map() = default;
    Map(const Bytes &b) // u16 width, u16 height, u8 channels, u8 0, then the points
    {
        need(b.size() > 6, "a map of colours is broken");
        w = int(be16(&b[0])), h = int(be16(&b[2])), channels = b[4], data = &b[6];
        need(w > 0 && h > 0 && channels > 0 && b.size() == 6 + std::size_t(w) * std::size_t(h) * std::size_t(channels), "a map of colours is broken");
    }
    explicit operator bool() const { return data != nullptr; }
    float at(float u, float v, int c) const // u and v from 0 to 1, soft between the points
    {
        const float x = std::clamp(u * float(w) - .5f, 0.f, float(w - 1)), y = std::clamp(v * float(h) - .5f, 0.f, float(h - 1));
        const int x0 = int(x), y0 = int(y), x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
        const auto p = [&](int a, int b) { return float(data[(std::size_t(b) * std::size_t(w) + std::size_t(a)) * std::size_t(channels) + std::size_t(c)]); };
        const float fx = x - float(x0), fy = y - float(y0);
        return (p(x0, y0) * (1 - fx) + p(x1, y0) * fx) * (1 - fy) + (p(x0, y1) * (1 - fx) + p(x1, y1) * fx) * fy;
    }
};

// out = colour * (light / 128) ^ contrast, light being the original's. `colour`: our map, 3 numbers, or 4 with how much of it holds
// (0: the original stays). `signs`: ours in full size over it, 4 numbers, the last how dense. They take the folds and the dirt of
// what is below by `worn` (0 to 1).
inline void paint(Picture &p, const Map &colour, float contrast = 1, const Map &signs = {}, float worn = .5f)
{
    std::array<float, 256> lift;
    for (std::size_t k = 0; k < 256; ++k) lift[k] = std::pow((float(k) + 1) / 129.f, contrast);
    picture::rows(p.h, [&](int y) {
        const float v = (float(y) + .5f) / float(p.h);
        for (int x = 0; x < p.w; ++x)
        {
            const float u = (float(x) + .5f) / float(p.w);
            std::uint8_t *to = p.at(x, y);
            const float light = lift[std::size_t((to[0] * 77 + to[1] * 151 + to[2] * 28) >> 8)];
            const float full = colour.channels > 3 ? colour.at(u, v, 3) / 255 : 1, sign = signs ? signs.at(u, v, 3) / 255 : 0;
            for (int c = 0; c < 3; ++c)
            {
                float out = to[c] * (1 - full) + colour.at(u, v, c) * light * full;
                if (sign > 0) out = out * (1 - sign) + signs.at(u, v, c) * (1 - worn + worn * light) * sign;
                to[c] = std::uint8_t(std::clamp(out + .5f, 0.f, 255.f));
            }
        }
    });
}

} // namespace bf::reborn::sides
