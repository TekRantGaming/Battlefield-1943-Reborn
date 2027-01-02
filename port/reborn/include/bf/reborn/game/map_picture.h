// The map picture of Air Superiority on an island (docs/r2d/air.md): the island's own, without its old carriers and with the
// Coral Sea's four and its ring where they are now. Made on the player's PC from their own two pictures (1,024 points over
// 2,048 m, DXT1, in the Xbox 360's tiled order). The sea is the same drawing in all of the game's map pictures, so clean water
// from elsewhere in the picture covers an old ship, and only its brightness is fitted to the place.
//
// No game memory in here: bytes in, bytes out.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace bf::reborn::map_picture
{

inline constexpr int kSide = 1024, kBlocks = kSide / 4;
inline constexpr double kMetres = 2.0; // of one point
inline constexpr size_t kBytes = size_t(kSide) * kSide / 2;
inline constexpr int kGrid = 25; // the drawing's lines stand about that many points apart

using Colour = std::array<float, 3>;
struct Place // of a ship: where, and the ways to its right and to its bow, in the world
{
    double x, z, right_x, right_z, bow_x, bow_z;
};
inline constexpr double kShipHalf = 124, kShipWide = 30; // metres

// Whether a file holds such a picture: 1,024 points each way in DXT1, with nothing after them.
inline bool as_expected(const std::vector<uint8_t> &file)
{
    if (file.size() < kBytes + 0x5C)
        return false;
    const uint8_t *head = file.data() + file.size() - kBytes - 0x5C;
    const auto word = [&](int at) { return uint32_t(head[at]) << 24 | uint32_t(head[at + 1]) << 16 | uint32_t(head[at + 2]) << 8 | head[at + 3]; };
    return word(8) == 0 && word(16) == uint32_t(kSide) && word(20) == uint32_t(kSide);
}

struct Picture
{
    std::vector<Colour> at = std::vector<Colour>(size_t(kSide) * kSide);
    std::vector<uint8_t> changed = std::vector<uint8_t>(size_t(kBlocks) * kBlocks);
    Colour &operator()(int u, int v) { return at[size_t(v) * kSide + size_t(u)]; }
    const Colour &operator()(int u, int v) const { return at[size_t(v) * kSide + size_t(u)]; }
    void set(int u, int v, const Colour &c)
    {
        (*this)(u, v) = c;
        changed[size_t(v / 4) * kBlocks + size_t(u / 4)] = 1;
    }
    Colour between(double u, double v) const
    {
        u = std::clamp(u, 0.0, kSide - 1.001), v = std::clamp(v, 0.0, kSide - 1.001);
        const int a = int(u), b = int(v);
        const float s = float(u - a), t = float(v - b);
        Colour out{};
        for (size_t k = 0; k < 3; ++k)
            out[k] = ((*this)(a, b)[k] * (1 - s) + (*this)(a + 1, b)[k] * s) * (1 - t) + ((*this)(a, b + 1)[k] * (1 - s) + (*this)(a + 1, b + 1)[k] * s) * t;
        return out;
    }
};

// The world's +x is to the left in the picture and +z is up.
inline double world(double point) { return (kSide / 2 - point) * kMetres; }
inline double point(double metres) { return kSide / 2 - metres / kMetres; }

// The place of a block in the texture (XGAddress2DTiledOffset, for blocks of 8 bytes).
inline size_t tiled(uint32_t x, uint32_t y)
{
    constexpr uint32_t lb = 3;
    const uint32_t macro = ((x >> 5) + (y >> 5) * (uint32_t(kBlocks) >> 5)) << (lb + 7);
    const uint32_t micro = ((x & 7) + ((y & 6) << 2)) << lb;
    const uint32_t off = macro + ((micro & ~15U) << 1) + (micro & 15) + ((y & 8) << (3 + lb)) + ((y & 1) << 4);
    return ((off & ~511U) << 3) + ((off & 448) << 2) + (off & 63) + ((y & 16) << 7) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6);
}

inline Colour from565(uint32_t c)
{
    return {float((c >> 11) & 31) * 255 / 31, float((c >> 5) & 63) * 255 / 63, float(c & 31) * 255 / 31};
}
inline uint32_t to565(const Colour &c)
{
    const auto part = [](float v, float top) { return uint32_t(std::clamp(std::lround(v / 255 * top), 0L, long(top))); };
    return part(c[0], 31) << 11 | part(c[1], 63) << 5 | part(c[2], 31);
}
inline std::array<Colour, 4> palette(uint32_t a, uint32_t b)
{
    std::array<Colour, 4> p{from565(a), from565(b), {}, {}};
    for (size_t k = 0; k < 3; ++k)
    {
        p[2][k] = a > b ? (2 * p[0][k] + p[1][k]) / 3 : (p[0][k] + p[1][k]) / 2;
        p[3][k] = a > b ? (p[0][k] + 2 * p[1][k]) / 3 : 0;
    }
    return p;
}

// `data`: the picture's kBytes, as they lie in the game's file.
inline Picture read(const uint8_t *data)
{
    Picture out;
    for (int y = 0; y < kBlocks; ++y)
        for (int x = 0; x < kBlocks; ++x)
        {
            const uint8_t *b = data + tiled(uint32_t(x), uint32_t(y));
            const auto word = [&](int i) { return uint32_t(b[i * 2]) << 8 | b[i * 2 + 1]; };
            const auto p = palette(word(0), word(1));
            const uint32_t which = word(2) | word(3) << 16;
            for (int i = 0; i < 16; ++i)
                out(x * 4 + i % 4, y * 4 + i / 4) = p[(which >> (2 * i)) & 3];
        }
    return out;
}

// The blocks that changed, back into the file's bytes; all others stay as they are.
inline void write(const Picture &p, uint8_t *data)
{
    for (int y = 0; y < kBlocks; ++y)
        for (int x = 0; x < kBlocks; ++x)
        {
            if (!p.changed[size_t(y) * kBlocks + size_t(x)])
                continue;
            std::array<Colour, 16> c;
            Colour mean{};
            for (int i = 0; i < 16; ++i)
            {
                c[size_t(i)] = p(x * 4 + i % 4, y * 4 + i / 4);
                for (size_t k = 0; k < 3; ++k)
                    mean[k] += c[size_t(i)][k] / 16;
            }
            // The two ends lie on the line along which the block's colours differ most.
            Colour way{1, 1, 1};
            for (int again = 0; again < 6; ++again)
            {
                Colour next{};
                for (const Colour &one : c)
                {
                    float d = 0;
                    for (size_t k = 0; k < 3; ++k)
                        d += (one[k] - mean[k]) * way[k];
                    for (size_t k = 0; k < 3; ++k)
                        next[k] += (one[k] - mean[k]) * d;
                }
                const float length = std::sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2]);
                if (length < 1e-3F)
                    break;
                for (size_t k = 0; k < 3; ++k)
                    way[k] = next[k] / length;
            }
            const float size = way[0] * way[0] + way[1] * way[1] + way[2] * way[2];
            float low = 0, high = 0;
            for (const Colour &one : c)
            {
                float d = 0;
                for (size_t k = 0; k < 3; ++k)
                    d += (one[k] - mean[k]) * way[k] / size;
                low = std::min(low, d), high = std::max(high, d);
            }
            Colour one = mean, two = mean;
            for (size_t k = 0; k < 3; ++k)
                one[k] += way[k] * high, two[k] += way[k] * low;
            uint32_t a = to565(one), b = to565(two);
            if (a < b)
                std::swap(a, b);
            if (a == b) // two different ends keep the palette's four colours
                a < 0xFFFF ? ++a : --b;
            const auto four = palette(a, b);
            uint32_t which = 0;
            for (int i = 0; i < 16; ++i)
            {
                uint32_t best = 0;
                float least = 1e30F;
                for (uint32_t k = 0; k < 4; ++k)
                {
                    float d = 0;
                    for (size_t n = 0; n < 3; ++n)
                        d += (four[k][n] - c[size_t(i)][n]) * (four[k][n] - c[size_t(i)][n]);
                    if (d < least)
                        least = d, best = k;
                }
                which |= best << (2 * i);
            }
            uint8_t *to = data + tiled(uint32_t(x), uint32_t(y));
            const std::array<uint32_t, 4> words{a, b, which & 0xFFFF, which >> 16};
            for (size_t i = 0; i < 4; ++i)
                to[i * 2] = uint8_t(words[i] >> 8), to[i * 2 + 1] = uint8_t(words[i]);
        }
}

// Water over an old ship. `margin`: how many metres around the hull go with it.
inline void cover(Picture &p, const Place &ship, double margin)
{
    const double mu = point(ship.x), mv = point(ship.z);
    const int reach = int((std::hypot(kShipHalf, kShipWide) + margin) / kMetres) + 3;
    const int u0 = std::clamp(int(mu) - reach, 1, kSide - 2), u1 = std::clamp(int(mu) + reach, 1, kSide - 2);
    const int v0 = std::clamp(int(mv) - reach, 1, kSide - 2), v1 = std::clamp(int(mv) + reach, 1, kSide - 2);
    struct Point
    {
        int u, v;
    };
    std::vector<Point> in, rim;
    std::vector<uint8_t> inside(size_t(kSide) * kSide);
    const auto is_in = [&](int u, int v) -> uint8_t & { return inside[size_t(v) * kSide + size_t(u)]; };
    for (int v = v0; v <= v1; ++v)
        for (int u = u0; u <= u1; ++u)
        {
            const double x = world(u) - ship.x, z = world(v) - ship.z;
            if (std::fabs(x * ship.bow_x + z * ship.bow_z) < kShipHalf + margin && std::fabs(x * ship.right_x + z * ship.right_z) < kShipWide + margin)
                in.push_back({u, v}), is_in(u, v) = 1;
        }
    for (const Point &one : in)
        for (const Point &by : {Point{1, 0}, Point{-1, 0}, Point{0, 1}, Point{0, -1}})
            if (!is_in(one.u + by.u, one.v + by.v))
                rim.push_back({one.u + by.u, one.v + by.v});
    // The water to take: whole steps of the drawing's lines away, plain sea all over, and as like the place's rim as there is.
    int su = 0, sv = 0;
    double least = 1e30;
    for (int gv = -16; gv <= 16; ++gv)
        for (int gu = -16; gu <= 16; ++gu)
        {
            const int du = gu * kGrid, dv = gv * kGrid;
            if (u0 + du < 1 || u1 + du > kSide - 2 || v0 + dv < 1 || v1 + dv > kSide - 2 || (!gu && !gv))
                continue;
            double bad = 0;
            for (size_t i = 0; i < in.size() && bad < 1e6; i += 3)
            {
                const Colour &c = p(in[i].u + du, in[i].v + dv);
                if (is_in(in[i].u + du, in[i].v + dv) || c[2] - c[0] < 32 || c[1] > c[2] + 4)
                    bad += 1e6;
            }
            if (bad >= 1e6)
                continue;
            std::array<double, 3> sum{}, square{};
            for (const Point &one : rim)
                for (size_t k = 0; k < 3; ++k)
                {
                    const double d = double(p(one.u, one.v)[k]) - double(p(one.u + du, one.v + dv)[k]);
                    sum[k] += d, square[k] += d * d;
                }
            const double n = double(rim.size());
            for (size_t k = 0; k < 3; ++k)
                bad += square[k] / n - (sum[k] / n) * (sum[k] / n) + std::fabs(sum[k] / n) * 0.5;
            if (bad < least)
                least = bad, su = du, sv = dv;
        }
    if (least > 1e29)
        return;
    // What the rim differs from that water, carried evenly over the place.
    std::vector<Colour> add(size_t(kSide) * kSide);
    const auto more = [&](int u, int v) -> Colour & { return add[size_t(v) * kSide + size_t(u)]; };
    for (const Point &one : rim)
        for (size_t k = 0; k < 3; ++k)
            more(one.u, one.v)[k] = p(one.u, one.v)[k] - p(one.u + su, one.v + sv)[k];
    for (int again = 0; again < 400; ++again)
        for (const Point &one : in)
            for (size_t k = 0; k < 3; ++k)
                more(one.u, one.v)[k] = (more(one.u - 1, one.v)[k] + more(one.u + 1, one.v)[k] + more(one.u, one.v - 1)[k] + more(one.u, one.v + 1)[k]) / 4;
    std::vector<Colour> fresh;
    for (const Point &one : in)
    {
        Colour c = p(one.u + su, one.v + sv);
        for (size_t k = 0; k < 3; ++k)
            c[k] = std::clamp(c[k] + more(one.u, one.v)[k], 0.0F, 255.0F);
        fresh.push_back(c);
    }
    for (size_t i = 0; i < in.size(); ++i)
        p.set(in[i].u, in[i].v, fresh[i]);
}

// The ring: a light glass over the ground, with a finer line at its edge.
inline void ring(Picture &p, double x, double z, double radius)
{
    const double mu = point(x), mv = point(z), r = radius / kMetres;
    for (int v = std::max(0, int(mv - r) - 2); v <= std::min(kSide - 1, int(mv + r) + 2); ++v)
        for (int u = std::max(0, int(mu - r) - 2); u <= std::min(kSide - 1, int(mu + r) + 2); ++u)
        {
            const double d = std::hypot(u - mu, v - mv);
            const double fill = std::clamp(r + 0.5 - d, 0.0, 1.0) * 0.16, line = std::clamp(1.6 - std::fabs(d - r), 0.0, 1.0) * 0.45;
            const float a = float(std::max(fill, line));
            if (a <= 0)
                continue;
            Colour c = p(u, v);
            const Colour glass{150, 210, 225};
            for (size_t k = 0; k < 3; ++k)
                c[k] += (glass[k] - c[k]) * a;
            p.set(u, v, c);
        }
}

// A ship of another picture, from its place there to its place here. The sea is blue and a ship is not: so only the hull comes.
inline void ship(Picture &p, const Picture &other, const Place &there, const Place &here)
{
    const double mu = point(here.x), mv = point(here.z);
    const int reach = int(std::hypot(kShipHalf, kShipWide) / kMetres) + 2;
    for (int v = std::max(0, int(mv) - reach); v <= std::min(kSide - 1, int(mv) + reach); ++v)
        for (int u = std::max(0, int(mu) - reach); u <= std::min(kSide - 1, int(mu) + reach); ++u)
        {
            const double x = world(u) - here.x, z = world(v) - here.z;
            const double bow = x * here.bow_x + z * here.bow_z, right = x * here.right_x + z * here.right_z;
            if (std::fabs(bow) > kShipHalf || std::fabs(right) > kShipWide)
                continue;
            const Colour c = other.between(point(there.x + bow * there.bow_x + right * there.right_x), point(there.z + bow * there.bow_z + right * there.right_z));
            const float a = std::clamp((36 - (c[2] - c[0])) / 16, 0.0F, 1.0F);
            if (a <= 0)
                continue;
            Colour to = p(u, v);
            for (size_t k = 0; k < 3; ++k)
                to[k] += (c[k] - to[k]) * a;
            p.set(u, v, to);
        }
}

} // namespace bf::reborn::map_picture
