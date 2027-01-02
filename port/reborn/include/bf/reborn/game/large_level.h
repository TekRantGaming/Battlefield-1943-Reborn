// The large map: Wake Island, Guadalcanal and Iwo Jima in one sea (docs/r2d/large-map.md). Built on the player's PC from the
// player's own three levels. This file only knows archives: no game memory, so a small tool can build and check it alone.
//
// The ground of a level is one square of 2,048 m and everything about it is stored in blocks: so an island is moved by whole
// steps of 128 m and turned by whole quarters, and what the game's makers baked for it (heights, craters, coarse heights, masks,
// materials, decals) goes with it exactly.
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "large_layout.h"
#include "level_build.h"

namespace bf::reborn::large
{

namespace lvl = bf1943::lvl;
using Bytes = std::vector<uint8_t>;
using lvl::Node;

template <class T> void spin(int turns, T &x, T &z) { for (; turns > 0; --turns) { const T was = x; x = z, z = -was; } }
// A square of n x n things turned: `cells` for areas, otherwise points on whole metres, of which the last row is one short.
template <class T> void turn_square(std::vector<T> &v, int n, int turns, bool cells = true)
{
    for (; turns > 0; --turns)
    {
        std::vector<T> to(v.size());
        constexpr int B = 64; // in blocks: a whole column of a large square at a time leaves the processor's memory at every step
        for (int r0 = 0; r0 < n; r0 += B)
            for (int c0 = 0; c0 < n; c0 += B)
                for (int r = r0; r < std::min(n, r0 + B); ++r)
                    for (int c = c0; c < std::min(n, c0 + B); ++c) to[size_t(r) * n + c] = v[size_t(c) * n + (cells ? n - 1 - r : std::min(n - r, n - 1))];
        v.swap(to);
    }
}

inline uint32_t be32(const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
inline uint16_t be16(const uint8_t *p) { return uint16_t(p[0] << 8 | p[1]); }
inline void set32(uint8_t *p, uint32_t v) { p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v); }
inline void set16(uint8_t *p, uint32_t v) { p[0] = uint8_t(v >> 8), p[1] = uint8_t(v); }
inline void put32(Bytes &b, uint32_t v) { b.resize(b.size() + 4), set32(&b[b.size() - 4], v); }
inline void put16(Bytes &b, uint32_t v) { b.push_back(uint8_t(v >> 8)), b.push_back(uint8_t(v)); }
inline float bef(const uint8_t *p) { uint32_t w = be32(p); float f; std::memcpy(&f, &w, 4); return f; }
inline void setf(uint8_t *p, float f) { uint32_t w; std::memcpy(&w, &f, 4); set32(p, w); }
inline void need(bool ok, const char *what) { if (!ok) throw std::runtime_error(what); }

// ---- one island's ground, taken apart
struct Ground
{
    static constexpr int N = 2048, P = 128, M = 4096;        // cells of 1 m, patches of 16 m, material squares of half a metre
    static constexpr size_t kHeights = 45, kPairs = 21845, kCoarse = 88412;
    struct Decal { std::string names[3]; uint32_t first, count; float box[6]; uint32_t order; };
    struct Decals { std::vector<Decal> list; Bytes vertices; std::vector<uint32_t> indices; };
    struct Mix { Bytes raw; };

    Bytes field, visual, material, atlas;
    std::vector<uint8_t> crater;             // N x N
    std::vector<uint8_t> matter;             // M x M, an index into names
    std::vector<std::string> names;
    Decals part[2];
    std::vector<Mix> mixes;
    size_t mixes_at = 0, head = 0;           // of the visual file
    std::array<std::array<uint16_t, 4>, size_t(P) * P> tile{};
    std::array<std::array<uint8_t, 4>, size_t(P) * P> scale{}; // a mask tile covers 4 x 4 or 8 x 8 patches
    std::array<uint8_t, size_t(P) * P> mix{};

    int height(int c, int r) const { return be16(&field[kHeights + (size_t(r) * N + c) * 2]); }
    size_t coarse_at() const { return field.size() - kCoarse * 2; }

    static std::string text(const Bytes &b, size_t &at)
    {
        const void *end = at < b.size() ? std::memchr(&b[at], 0, b.size() - at) : nullptr;
        need(end != nullptr, "a text without an end");
        std::string s(reinterpret_cast<const char *>(&b[at]));
        at += s.size() + 1;
        return s;
    }
    static Decals read_decals(const Bytes &v, size_t &at)
    {
        Decals d;
        const uint32_t n = be32(&v.at(at));
        at += 4;
        for (uint32_t i = 0; i < n; ++i)
        {
            Decal x;
            for (std::string &s : x.names) s = text(v, at);
            need(at + 36 <= v.size(), "the decals end early");
            x.first = be32(&v[at]), x.count = be32(&v[at + 4]);
            for (int k = 0; k < 6; ++k) x.box[k] = bef(&v[at + 8 + k * 4]);
            x.order = be32(&v[at + 32]), at += 36;
            d.list.push_back(std::move(x));
        }
        const uint32_t nv = be32(&v.at(at)), vb = be32(&v.at(at + 4)), ni = be32(&v.at(at + 8));
        at += 12;
        need(vb == nv * 28 && at + vb + size_t(ni) * 4 <= v.size(), "the decals' corners are not as known");
        d.vertices.assign(v.begin() + ptrdiff_t(at), v.begin() + ptrdiff_t(at + vb)), at += vb;
        for (uint32_t i = 0; i < ni; ++i, at += 4) d.indices.push_back(be32(&v[at]));
        return d;
    }
    static void write_decals(const Decals &d, Bytes &out)
    {
        put32(out, uint32_t(d.list.size()));
        for (const Decal &x : d.list)
        {
            for (const std::string &s : x.names) out.insert(out.end(), s.begin(), s.end()), out.push_back(0);
            put32(out, x.first), put32(out, x.count);
            for (float f : x.box) { uint8_t w[4]; setf(w, f); out.insert(out.end(), w, w + 4); }
            put32(out, x.order);
        }
        put32(out, uint32_t(d.vertices.size() / 28)), put32(out, uint32_t(d.vertices.size())), put32(out, uint32_t(d.indices.size()));
        out.insert(out.end(), d.vertices.begin(), d.vertices.end());
        for (uint32_t i : d.indices) put32(out, i);
    }

    void read_field()
    {
        const size_t rows = kHeights + size_t(N) * N * 2;
        need(field.size() > rows + 8192 && be32(&field[41]) + rows + kPairs * 4 + kCoarse * 2 == field.size(), "the heights are not as known");
        crater.resize(size_t(N) * N);
        const size_t runs = rows + size_t(N) * 4, end = rows + be32(&field[41]);
        for (int r = 0; r < N; ++r)
        {
            size_t at = runs + size_t(be32(&field[rows + size_t(r) * 4])) * 2;
            for (int c = 0; c < N;)
            {
                need(at + 4 <= end, "the craters' rows are not as known");
                const int n = be16(&field[at]);
                need(n > 0 && c + n <= N, "a craters' row is too long");
                std::fill_n(&crater[size_t(r) * N + c], n, field[at + 3]);
                c += n, at += 4;
            }
        }
    }
    void read_visual()
    {
        size_t at = 4;
        const uint32_t n = be32(visual.data());
        for (int p = 0; p < 2; ++p)
            for (uint32_t h = 0; h < n; ++h)
            {
                Decals d = read_decals(visual, at);
                if (h == 0) part[p] = std::move(d);
                else need(d.list.empty(), "decals beyond the ground");
            }
        mixes_at = at;
        const uint32_t count = be32(&visual.at(at));
        at += 4;
        for (uint32_t i = 0; i < count; ++i)
        {
            const size_t from = at;
            text(visual, at), text(visual, at);
            need(at + 12 <= visual.size(), "the mixes end early");
            const uint32_t plants = be32(&visual[at + 8]);
            at += 12;
            for (uint32_t k = 0; k < plants; ++k)
            {
                const uint32_t kinds = be32(&visual.at(at));
                at += 4;
                for (uint32_t j = 0; j < kinds; ++j) text(visual, at), text(visual, at), text(visual, at), at += 50;
            }
            mixes.push_back({Bytes(visual.begin() + ptrdiff_t(from), visual.begin() + ptrdiff_t(at))});
        }
        head = at + 28;
        need(visual.size() > head + 20 + 196608 + 4 + 16384 && be32(&visual[head]) == 66 && be32(&visual[head + 8]) == 15 && be32(&visual[head + 16]) == 128 &&
                 be32(&visual[head + 20 + 196608]) == 128,
             "the ground's squares are not as known");
        const uint8_t *t = &visual[head + 20], *s = t + 16384 * 8, *m = t + 196608 + 4;
        for (size_t k = 0; k < tile.size(); ++k)
        {
            for (int q = 0; q < 4; ++q) tile[k][q] = be16(t + k * 8 + q * 2), scale[k][q] = s[k * 4 + q];
            mix[k] = m[k];
        }
    }
    // The whole ground turned round its middle, once it is read.
    void turn(int turns)
    {
        if (!turns) return;
        std::vector<uint16_t> h(size_t(N) * N);
        for (size_t k = 0; k < h.size(); ++k) h[k] = be16(&field[kHeights + k * 2]);
        turn_square(h, N, turns, false);
        for (size_t k = 0; k < h.size(); ++k) set16(&field[kHeights + k * 2], h[k]);
        size_t from = coarse_at();
        for (int n : {2, 3, 5, 9, 17, 33, 65, 129, 257})
        {
            std::vector<uint16_t> l(size_t(n) * n);
            for (size_t k = 0; k < l.size(); ++k) l[k] = be16(&field[from + k * 2]);
            turn_square(l, n, turns);
            for (size_t k = 0; k < l.size(); ++k) set16(&field[from + k * 2], l[k]);
            from += l.size() * 2;
        }
        turn_square(crater, N, turns), turn_square(matter, M, turns);
        auto patches = [&](auto &a) { std::vector<typename std::decay_t<decltype(a)>::value_type> v(a.begin(), a.end()); turn_square(v, P, turns); std::copy(v.begin(), v.end(), a.begin()); };
        patches(tile), patches(scale), patches(mix);
        for (Decals &d : part)
        {
            for (size_t v = 0; v < d.vertices.size(); v += 28) { float x = bef(&d.vertices[v]), z = bef(&d.vertices[v + 8]); spin(turns, x, z); setf(&d.vertices[v], x), setf(&d.vertices[v + 8], z); }
            for (Decal &x : d.list)
            {
                spin(turns, x.box[0], x.box[2]), spin(turns, x.box[3], x.box[5]);
                if (x.box[0] > x.box[3]) std::swap(x.box[0], x.box[3]);
                if (x.box[2] > x.box[5]) std::swap(x.box[2], x.box[5]);
            }
        }
    }
    void read_material()
    {
        need(material.size() > 6 && be32(material.data()) == M && be16(&material[4]) == 128, "the materials are not as known");
        matter.resize(size_t(M) * M);
        size_t at = 6;
        for (int k = 0; k < 128; ++k)
        {
            const size_t size = be32(&material.at(at));
            const uint8_t *p = &material[at + 4], *lengths = p + size;
            need(at + 4 + size + 512 <= material.size(), "the materials end early");
            for (int r = 0; r < 256; ++r)
            {
                const uint8_t *end = p + be16(lengths + r * 2);
                uint8_t *out = &matter[size_t(k / 8 * 256 + r) * M + size_t(k % 8) * 512];
                int c = 0;
                auto two = [&](uint8_t v) { need(c < 256, "a materials' row is too long"); out[c * 2] = v >> 4, out[c * 2 + 1] = v & 15, ++c; };
                while (p < end)
                    if (p + 2 < end && p[0] == p[1]) { for (int n = p[2] + 1; n > 0; --n) two(p[0]); p += 3; }
                    else two(*p++);
                need(c == 256, "a materials' row is too short");
            }
            at += 4 + size + 512;
        }
        at += 4;
        while (at < material.size()) names.push_back(text(material, at));
    }
};

// ---- a texture of one channel in 4 x 4 blocks (the masks' atlas), and the console's order of blocks
inline size_t tiled(int x, int y, int width, int bytes)
{
    const int aligned = (width + 31) & ~31, lb = (bytes >> 2) + ((bytes >> 1) >> (bytes >> 2));
    const int macro = ((x >> 5) + (y >> 5) * (aligned >> 5)) << (lb + 7), micro = ((x & 7) + ((y & 6) << 2)) << lb;
    const int off = macro + ((micro & ~15) << 1) + (micro & 15) + ((y & 8) << (3 + lb)) + ((y & 1) << 4);
    return size_t((((off & ~511) << 3) + ((off & 448) << 2) + (off & 63) + ((y & 16) << 7) + (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)) >> lb);
}
struct Mask
{
    static constexpr size_t kData = 92;
    static constexpr int kTile = 66, kCols = 15;
    int w = 0, h = 0;
    std::vector<uint8_t> px;
    explicit Mask(const Bytes &f)
    {
        w = int(be32(&f.at(16))), h = int(be32(&f.at(20)));
        need(w == 1024 && (h == 512 || h == 1024) && f.size() >= kData + size_t(w) * h / 2, "the masks' picture is not as known");
        px.resize(size_t(w) * h);
        for (int by = 0; by < h / 4; ++by)
            for (int bx = 0; bx < w / 4; ++bx)
            {
                uint8_t b[8];
                std::memcpy(b, &f[kData + tiled(bx, by, w / 4, 8) * 8], 8);
                for (int i = 0; i < 8; i += 2) std::swap(b[i], b[i + 1]);
                int pal[8] = {b[0], b[1]};
                if (b[0] > b[1]) for (int k = 1; k <= 6; ++k) pal[k + 1] = ((7 - k) * b[0] + k * b[1]) / 7;
                else { for (int k = 1; k <= 4; ++k) pal[k + 1] = ((5 - k) * b[0] + k * b[1]) / 5; pal[6] = 0, pal[7] = 255; }
                uint64_t bits = 0;
                for (int i = 0; i < 6; ++i) bits |= uint64_t(b[2 + i]) << (8 * i);
                for (int i = 0; i < 16; ++i) px[size_t(by * 4 + i / 4) * w + bx * 4 + i % 4] = uint8_t(pal[(bits >> (3 * i)) & 7]);
            }
    }
    uint8_t &at(int k, int x, int y) { return px[size_t(k / kCols * kTile + y) * w + k % kCols * kTile + x]; }
    void turn(int turns) // each mask by itself, with its edge
    {
        for (int k = 0; turns && k < h / kTile * kCols; ++k)
        {
            std::vector<uint8_t> t(size_t(kTile) * kTile);
            for (int y = 0; y < kTile; ++y) for (int x = 0; x < kTile; ++x) t[size_t(y) * kTile + x] = at(k, x, y);
            turn_square(t, kTile, turns);
            for (int y = 0; y < kTile; ++y) for (int x = 0; x < kTile; ++x) at(k, x, y) = t[size_t(y) * kTile + x];
        }
    }
    void write(Bytes &f) const
    {
        for (int by = 0; by < h / 4; ++by)
            for (int bx = 0; bx < w / 4; ++bx)
            {
                int v[16], hi = 0, lo = 255;
                for (int i = 0; i < 16; ++i) v[i] = px[size_t(by * 4 + i / 4) * w + bx * 4 + i % 4], hi = std::max(hi, v[i]), lo = std::min(lo, v[i]);
                if (hi == lo) hi < 255 ? ++hi : --lo;
                int pal[8] = {hi, lo};
                for (int k = 1; k <= 6; ++k) pal[k + 1] = ((7 - k) * hi + k * lo) / 7;
                uint64_t bits = 0;
                for (int i = 0; i < 16; ++i)
                {
                    int best = 0;
                    for (int k = 1; k < 8; ++k) if (std::abs(pal[k] - v[i]) < std::abs(pal[best] - v[i])) best = k;
                    bits |= uint64_t(best) << (3 * i);
                }
                uint8_t b[8] = {uint8_t(hi), uint8_t(lo)};
                for (int i = 0; i < 6; ++i) b[2 + i] = uint8_t(bits >> (8 * i));
                for (int i = 0; i < 8; i += 2) std::swap(b[i], b[i + 1]);
                std::memcpy(&f[kData + tiled(bx, by, w / 4, 8) * 8], b, 8);
            }
    }
};

// ---- how far each place is from an island's land, in metres, on squares of 4 m
// How far a piece that is cut out goes, on each side: no circle, but bays and points, others for each piece.
inline double cut_edge(double round, double mid_x, double mid_z, double dx, double dz)
{
    const double a = std::atan2(dx, dz), k = mid_x * .013 + mid_z * .029;
    return round * (1 + .10 * std::sin(2 * a + k) + .08 * std::sin(3 * a + 2.3 * k + 1) + .045 * std::sin(5 * a + 1.7 * k + 2) + .025 * std::sin(9 * a + k));
}
struct Shore
{
    static constexpr int S = 4, N = 2048 / S;
    std::vector<float> d;
    static void line(std::vector<double> &f)
    {
        const int n = int(f.size());
        std::vector<double> z(size_t(n) + 1), out(n);
        std::vector<int> v(n);
        int k = 0;
        z[0] = -1e30, z[1] = 1e30;
        for (int q = 1; q < n; ++q)
        {
            double s;
            for (;; --k) { s = ((f[q] + double(q) * q) - (f[v[k]] + double(v[k]) * v[k])) / (2.0 * q - 2.0 * v[k]); if (s > z[k] || k == 0) break; }
            if (s <= z[k]) { v[0] = q, z[0] = -1e30, z[1] = 1e30, k = 0; continue; }
            v[++k] = q, z[k] = s, z[k + 1] = 1e30;
        }
        k = 0;
        for (int q = 0; q < n; ++q) { while (z[k + 1] < q) ++k; out[q] = double(q - v[k]) * (q - v[k]) + f[v[k]]; }
        f = out;
    }
    // `body`: only the body of land at that place of the new ground counts. `round`: only what lies so near to it, whatever body.
    void make(const Ground &g, const Island &i, const double *body = nullptr, double round = 0)
    {
        std::vector<double> a(size_t(N) * N, 1e12);
        const int sea = int(i.water / kUnit);
        for (int r = 0; r < 2048; ++r)
            for (int c = 0; c < 2048; ++c)
                if (const int x = c + i.x, z = r + i.z; g.height(c, r) > sea && x >= 0 && z >= 0 && x < 2048 && z < 2048) a[size_t(z / S) * N + x / S] = 0;
        if (body && round > 0)
        {
            for (int z = 0; z < N; ++z) for (int x = 0; x < N; ++x) if (const double u = (x + .5) * S - body[0], v = (z + .5) * S - body[1]; std::hypot(u, v) > cut_edge(round, body[0], body[1], u, v)) a[size_t(z) * N + x] = 1e12;
        }
        else if (body)
        {
            int at = -1;
            double best = 40.0 * 40.0 / (S * S);
            for (int z = 0; z < N; ++z)
                for (int x = 0; x < N; ++x)
                    if (const double u = x + .5 - body[0] / S, v = z + .5 - body[1] / S; a[size_t(z) * N + x] == 0 && u * u + v * v < best) best = u * u + v * v, at = z * N + x;
            need(at >= 0, "a small island is not where it should be");
            std::vector<double> only(a.size(), 1e12);
            std::vector<int> todo{at};
            only[size_t(at)] = 0;
            while (!todo.empty())
            {
                const int k = todo.back(), x = k % N, z = k / N;
                todo.pop_back();
                for (const auto &[u, v] : {std::pair{x - 1, z}, std::pair{x + 1, z}, std::pair{x, z - 1}, std::pair{x, z + 1}})
                    if (const size_t q = size_t(v) * N + size_t(u); u >= 0 && v >= 0 && u < N && v < N && a[q] == 0 && only[q] != 0) only[q] = 0, todo.push_back(int(q));
            }
            a.swap(only);
        }
        measure(a);
    }
    // Of a land of our own, by its heights.
    void make(const std::vector<uint16_t> &h)
    {
        std::vector<double> a(size_t(N) * N, 1e12);
        const int sea = int(kWater / kUnit);
        for (size_t k = 0; k < h.size(); ++k) if (h[k] > sea) a[k / 2048 / S * N + k % 2048 / S] = 0;
        measure(a);
    }
    void measure(std::vector<double> &a) // 0 where land is: how far the others are from it
    {
        std::vector<double> l(N);
        for (int r = 0; r < N; ++r) { std::copy_n(&a[size_t(r) * N], N, l.begin()), line(l), std::copy(l.begin(), l.end(), &a[size_t(r) * N]); }
        for (int c = 0; c < N; ++c) { for (int r = 0; r < N; ++r) l[r] = a[size_t(r) * N + c]; line(l); for (int r = 0; r < N; ++r) a[size_t(r) * N + c] = l[r]; }
        d.resize(a.size());
        for (size_t k = 0; k < a.size(); ++k) d[k] = float(std::sqrt(a[k]) * S);
    }
    void none() { d.assign(size_t(N) * N, 1e6f); } // no land of it anywhere
    // At a place of the new ground, 0 to 2,048 m.
    double at(double x, double z) const
    {
        const double u = std::clamp(x / S - .5, 0.0, N - 1.001), v = std::clamp(z / S - .5, 0.0, N - 1.001);
        const int c = int(u), r = int(v);
        const double fu = u - c, fv = v - r;
        const float *p = &d[size_t(r) * N + c];
        return (p[0] * (1 - fu) + p[1] * fu) * (1 - fv) + (p[N] * (1 - fu) + p[N + 1] * fu) * fv;
    }
};

struct Report
{
    int tiles = 0, tiles_before = 0, own_tiles = 0, mixes = 0, entries = 0, placed[kIslands]{}, moved_in_physics = 0, not_found = 0, leaves[2]{}, numbers = 0, left_out = 0, heights = 0, places = 0, borrowed = 0, unlike = 0, links = 0, copies = 0, rocks = 0, plants = 0, docks = 0, boats = 0, vehicles = 0, dark = 0;
    bool picture = false;
    int starts[2]{};
    std::vector<std::string> lacking;                       // what the layout asks for and nobody has
    std::map<std::string, int> left_in_store;               // of each kind
    std::vector<std::array<double, 3>> boats_at;            // x, z, heading
    std::vector<std::array<double, 4>> rocks_at;            // x, over the sea, z, heading
    std::vector<std::array<double, 7>> docks_at;            // from x, z to x, z, the ground over the sea at both ends, parts
};

inline Bytes pick(const lvl::Archive &a, const std::string &end, std::string *name = nullptr)
{
    for (const lvl::Entry &e : a.entries)
        if (const std::string n = lvl::Lower(e.name); n.size() >= end.size() && n.compare(n.size() - end.size(), end.size(), end) == 0)
        {
            if (name) *name = e.name;
            return a.Bytes(e);
        }
    throw std::runtime_error("a file of the ground is missing: " + end);
}

// The three islands and the small ones in one sea: whose ground lies where, and the heights of all of it.
struct Sea
{
    struct Part { int of, x, z; bool small_one; Shore shore; double mid_x = 0, mid_z = 0, round = 0; }; // `round`: of a piece that is cut out
    static constexpr int N = Ground::N;
    std::vector<Ground> g;       // turned as their islands are
    const Layout &places;
    std::vector<Part> part;      // the islands, then the layout's pieces
    std::vector<Shore> lenders;  // where the three islands would have their land, on a sea without them (Layout::alone)
    std::vector<uint16_t> h;
    std::vector<uint8_t> owner;  // which part, 255: the open sea
    lvl::Archive base;

    static bool inside(int v, int n) { return v >= 0 && v < n; }
    explicit Sea(const std::filesystem::path &levels, const Layout &layout = Layout::the()) : g(kIslands), places(layout), h(size_t(N) * N), owner(size_t(N) * N)
    {
        for (int i = 0; i < kIslands; ++i)
        {
            lvl::Archive a;
            need(a.Load(levels / kLayout[i].folder / "terrain-00.fbrb"), "a level's ground could not be read");
            g[i].field = pick(a, "heightfield-000.res"), g[i].visual = pick(a, ".visual.res"), g[i].material = pick(a, "-materialmap.res"), g[i].atlas = pick(a, ".masktileatlas.res");
            g[i].read_field(), g[i].read_visual(), g[i].read_material(), g[i].turn(kLayout[i].turn);
            part.push_back({i, kLayout[i].x, kLayout[i].z, false, {}}), part.back().shore.make(g[i], kLayout[i]);
            if (places.alone) lenders.push_back(part.back().shore), part.back().shore.none();
            if (i == 0) base = std::move(a);
        }
        if (places.land)
        {
            h = places.land->heights();
            need(places.alone && h.size() == size_t(N) * N, "a land of our own is not as it has to be");
            shape();
            part.push_back({0, 0, 0, true, {}}), part.back().shore.make(h);
            for (int r = 0; r < N; ++r) for (int c = 0; c < N; ++c) owner[size_t(r) * N + c] = part.back().shore.at(c + .5, r + .5) < reach(kIslands) + 10 ? uint8_t(kIslands) : 255;
            return;
        }
        for (const Piece &p : places.pieces)
        {
            Island there = kLayout[p.of];
            there.x += p.by_x, there.z += p.by_z;
            const double at[2] = {p.x + p.by_x + 1024, p.z + p.by_z + 1024};
            part.push_back({p.of, there.x, there.z, true, {}, at[0], at[1], p.cut ? p.reach : 0}), part.back().shore.make(g[p.of], there, at, p.cut ? p.reach : 0);
        }
        // Each island's own heights up to 60 m from its beach, then down to the common floor at 160 m. A small one is steeper, and
        // what else of its island lay near it stays under water.
        const double floor = kFloor / kUnit, level = kWater / kUnit;
        for (int r = 0; r < N; ++r)
            for (int c = 0; c < N; ++c)
            {
                double y = floor, small_y = 0, nearest = 1e9;
                int who = 0;
                for (int i = places.alone ? kIslands : 0; i < int(part.size()); ++i)
                {
                    const Part &p = part[size_t(i)];
                    const double d = p.shore.at(c + .5, r + .5);
                    if (d < nearest) nearest = d, who = i;
                    const int sc = c - p.x, sr = r - p.z;
                    if (d >= reach(i) || !inside(sc, N) || !inside(sr, N)) continue;
                    double t = std::clamp((reach(i) - d) / (p.small_one ? 74 : 100), 0.0, 1.0), top = g[p.of].height(sc, sr) + kLayout[p.of].up;
                    t = t * t * (3 - 2 * t);
                    if (!p.small_one) { y += (top - floor) * t; continue; }
                    if (p.round > 0 && top > level) // a cut edge goes down to the water like a beach
                    {
                        const double u = c + .5 - p.mid_x, v = r + .5 - p.mid_z, wide = std::clamp((top - level) * kUnit * 2.8, 16.0, 40.0);
                        double e = std::clamp((cut_edge(p.round, p.mid_x, p.mid_z, u, v) + 3 - std::hypot(u, v)) / wide, 0.0, 1.0);
                        e = e * e * (3 - 2 * e), top = level + (top - level) * e - (1 - e) * 1.2 / kUnit;
                    }
                    if (d > 6) top = std::min(top, level - std::min(d - 6, 40.0) * .12 / kUnit);
                    small_y = std::max(small_y, floor + (top - floor) * t);
                }
                const size_t k = size_t(r) * N + c;
                h[k] = uint16_t(std::clamp(std::lround(std::max(y, small_y)), 0L, 65535L)), owner[k] = uint8_t(nearest < reach(who) + (part[size_t(who)].small_one ? 10 : 40) ? who : 255);
            }
        shape();
        part_floors();
    }
    // Guadalcanal and Iwo Jima have a sea floor of their own, all else wears Wake Island's. A patch has one kind, so two kinds meet in a
    // stepped line of 16 m squares. That line lies where nobody sees the bottom: an island keeps its floor until the sea is deep, and where a
    // small island, a sandbar or Wake Island is too near for that, a channel runs along the line, half way between the two.
    // Below 0: the nearer land is one of those two (`big`), else a small island, the foot of a sandbar or Wake Island.
    double whose_floor(double x, double z, int &big, double &off) const
    {
        const double one = part[1].shore.at(x + 1024, z + 1024), two = part[2].shore.at(x + 1024, z + 1024);
        big = one < two ? 1 : 2, off = std::min(one, two);
        if (off > 170) return off; // (far from both: most of the sea)
        double other = part[0].shore.at(x + 1024, z + 1024);
        for (const Part &p : part) if (p.small_one) other = std::min(other, p.shore.at(x + 1024, z + 1024));
        for (const Shape &q : places.shapes) if (q.kind == 'r') other = std::min(other, std::hypot(q.x - x, q.z - z) - q.half_x - q.blend * .6); // (further out it is deep)
        return off - other;
    }
    void part_floors()
    {
        constexpr double kHidden = 26; // the channel's depth
        for (int r = 0; r < N; ++r)
            for (int c = 0; c < N; ++c)
            {
                uint16_t &v = h[size_t(r) * N + c];
                const double y = v * kUnit - kWater;
                if (y > 0 || y < -kHidden) continue;
                int big;
                double off;
                const double by = whose_floor(c - 1024, r - 1024, big, off), f = std::abs(by) / 2;
                // Its bank ends before either shore: in a narrow strait it is steeper.
                const double bank = std::clamp((off + off - by) / 2 - 5, 26.0, 42.0), bed = bank * .3;
                if (off > 170 || f >= bank) continue;
                double t = std::clamp((f - bed) / (bank - bed), 0.0, 1.0);
                t = t * t * (3 - 2 * t);
                v = uint16_t(std::clamp(std::lround((kWater + std::min(y, -kHidden * (1 - t))) / kUnit), 0L, 65535L));
            }
    }
    // The ground made fit for what stands on it: only of the small islands and the open sea, 60 m and more from the large ones.
    double from_large(int c, int r) const
    {
        double big = 1e9;
        for (int i = 0; i < kIslands; ++i) big = std::min(big, part[size_t(i)].shore.at(c + .5, r + .5));
        return big;
    }
    void smooth(const Shape &q)
    {
        const int reach_ = int(q.half_x) + 3, c0 = std::max(2, int(q.x + 1024) - reach_), c1 = std::min(N - 3, int(q.x + 1024) + reach_), r0 = std::max(2, int(q.z + 1024) - reach_), r1 = std::min(N - 3, int(q.z + 1024) + reach_);
        const int w = c1 - c0 + 1, t = r1 - r0 + 1;
        if (w < 1 || t < 1) return;
        std::vector<double> a(size_t(w) * t), b, by(a.size());
        for (int r = 0; r < t; ++r) for (int c = 0; c < w; ++c)
        {
            a[size_t(r) * w + c] = h[size_t(r + r0) * N + c + c0];
            double k = std::clamp((q.half_x - std::hypot(c + c0 - 1024 - q.x, r + r0 - 1024 - q.z)) / std::max(1.0, q.blend), 0.0, 1.0);
            by[size_t(r) * w + c] = from_large(c + c0, r + r0) < 60 ? 0 : k * k * (3 - 2 * k);
        }
        for (int n = 0; n < int(q.top); ++n)
        {
            b = a;
            for (int r = 0; r < t; ++r) for (int c = 0; c < w; ++c)
            {
                double sum = 0;
                for (int j = -1; j <= 1; ++j) for (int k = -1; k <= 1; ++k) sum += b[size_t(std::clamp(r + j, 0, t - 1)) * w + std::clamp(c + k, 0, w - 1)];
                double &v = a[size_t(r) * w + c];
                v += (sum / 9 - v) * by[size_t(r) * w + c];
            }
        }
        for (int r = 0; r < t; ++r) for (int c = 0; c < w; ++c) if (by[size_t(r) * w + c] > 0) h[size_t(r + r0) * N + c + c0] = uint16_t(std::clamp(std::lround(a[size_t(r) * w + c]), 0L, 65535L));
    }
    // The bed of a way: level across, and along it the ground's own height without its steps.
    void bed(const Shape &q)
    {
        const auto line = rounded(q.way);
        std::vector<double> top;
        for (const auto &v : line) top.push_back(height(v[0], v[1]) / kUnit);
        for (int n = 0; n < 60; ++n)
        {
            const std::vector<double> was = top;
            for (size_t k = 1; k + 1 < top.size(); ++k) top[k] = (was[k - 1] + was[k] * 2 + was[k + 1]) / 4;
        }
        const double out = q.half_x + q.blend;
        std::unordered_map<size_t, std::array<double, 2>> near_; // a cell: how far from the middle, and the height there
        for (size_t k = 0; k < line.size(); ++k)
            for (int r = std::max(0, int(line[k][1] + 1024 - out)); r <= std::min(N - 1, int(line[k][1] + 1024 + out) + 1); ++r)
                for (int c = std::max(0, int(line[k][0] + 1024 - out)); c <= std::min(N - 1, int(line[k][0] + 1024 + out) + 1); ++c)
                {
                    double d = std::hypot(c - 1024 - line[k][0], r - 1024 - line[k][1]), y = top[k];
                    if (k + 1 < line.size())
                    {
                        const double ux = line[k + 1][0] - line[k][0], uz = line[k + 1][1] - line[k][1], l2 = std::max(1e-9, ux * ux + uz * uz);
                        const double t = std::clamp(((c - 1024 - line[k][0]) * ux + (r - 1024 - line[k][1]) * uz) / l2, 0.0, 1.0);
                        d = std::hypot(c - 1024 - line[k][0] - ux * t, r - 1024 - line[k][1] - uz * t), y = top[k] + (top[k + 1] - top[k]) * t;
                    }
                    if (d > out) continue;
                    const auto [it, fresh] = near_.try_emplace(size_t(r) * N + c, std::array<double, 2>{d, y});
                    if (!fresh && d < it->second[0]) it->second = {d, y};
                }
        for (const auto &[k, v] : near_)
        {
            if (from_large(int(k % N), int(k / N)) < 60) continue;
            double t = v[0] <= q.half_x ? 1 : q.blend > 0 ? std::clamp(1 - (v[0] - q.half_x) / q.blend, 0.0, 1.0) : 0;
            t = t * t * (3 - 2 * t), h[k] = uint16_t(std::clamp(std::lround(h[k] + (v[1] - h[k]) * t), 0L, 65535L));
        }
    }
    // A way through its corners without a kink, a point each metre.
    static std::vector<std::array<double, 2>> rounded(const std::vector<std::array<double, 2>> &q)
    {
        std::vector<std::array<double, 2>> fine, o;
        for (size_t k = 0; k + 1 < q.size(); ++k)
        {
            const auto &b = q[k], &c = q[k + 1], a = k ? q[k - 1] : std::array<double, 2>{2 * b[0] - c[0], 2 * b[1] - c[1]}, d = k + 2 < q.size() ? q[k + 2] : std::array<double, 2>{2 * c[0] - b[0], 2 * c[1] - b[1]};
            // (centripetal, so that a short piece beside a long one makes no loop)
            auto gap = [](const std::array<double, 2> &p, const std::array<double, 2> &r) { return std::max(1e-3, std::sqrt(std::hypot(p[0] - r[0], p[1] - r[1]))); };
            const double t1 = gap(a, b), t2 = t1 + gap(b, c), t3 = t2 + gap(c, d);
            const int n = std::max(2, int(std::hypot(c[0] - b[0], c[1] - b[1]) * 4));
            for (int i = 0; i < n; ++i)
            {
                const double t = t1 + (t2 - t1) * i / n;
                std::array<double, 2> v{};
                for (size_t e = 0; e < 2; ++e)
                {
                    const double A = (a[e] * (t1 - t) + b[e] * t) / t1, B = (b[e] * (t2 - t) + c[e] * (t - t1)) / (t2 - t1), C = (c[e] * (t3 - t) + d[e] * (t - t2)) / (t3 - t2);
                    const double D = (A * (t2 - t) + B * t) / t2, E = (B * (t3 - t) + C * (t - t1)) / (t3 - t1);
                    v[e] = (D * (t2 - t) + E * (t - t1)) / (t2 - t1);
                }
                fine.push_back(v);
            }
        }
        fine.push_back(q.back());
        double whole = 0;
        for (size_t k = 1; k < fine.size(); ++k) whole += std::hypot(fine[k][0] - fine[k - 1][0], fine[k][1] - fine[k - 1][1]);
        const int n = std::max(1, int(std::lround(whole)));
        double gone = 0;
        size_t at = 1;
        o.push_back(fine.front());
        for (int i = 1; i < n; ++i)
        {
            const double to = whole * i / n;
            for (double step; at < fine.size() && gone + (step = std::hypot(fine[at][0] - fine[at - 1][0], fine[at][1] - fine[at - 1][1])) < to; ++at) gone += step;
            const double step = std::max(1e-9, std::hypot(fine[at][0] - fine[at - 1][0], fine[at][1] - fine[at - 1][1])), t = (to - gone) / step;
            o.push_back({fine[at - 1][0] + (fine[at][0] - fine[at - 1][0]) * t, fine[at - 1][1] + (fine[at][1] - fine[at - 1][1]) * t});
        }
        o.push_back(fine.back());
        return o;
    }
    void shape()
    {
        for (const Shape &q : places.shapes)
        {
            if (q.kind == 's') { smooth(q); continue; }
            if (q.kind == 'b') { bed(q); continue; }
            const double a = q.heading * 3.14159265358979 / 180, sn = std::sin(a), cs = std::cos(a), out = std::hypot(q.half_x, q.half_z) + q.blend + 2;
            const double top = q.here ? height(q.x, q.z) / kUnit : (kWater + q.top) / kUnit;
            for (int r = std::max(0, int(q.z + 1024 - out)); r < std::min(N, int(q.z + 1024 + out) + 1); ++r)
                for (int c = std::max(0, int(q.x + 1024 - out)); c < std::min(N, int(q.x + 1024 + out) + 1); ++c)
                {
                    const double dx = c - 1024 - q.x, dz = r - 1024 - q.z;
                    double off;
                    if (q.kind == 'r') off = std::max(0.0, std::hypot(dx, dz) - q.half_x);
                    else
                    {
                        const double along = std::abs(dx * sn + dz * cs) - q.half_z, across = std::abs(dx * cs - dz * sn) - q.half_x;
                        off = std::hypot(std::max(0.0, along), std::max(0.0, across));
                    }
                    if (off >= q.blend + .01) continue;
                    if (from_large(c, r) < 60) continue;
                    double t = q.blend > 0 ? std::clamp(1 - off / q.blend, 0.0, 1.0) : 1;
                    t = t * t * (3 - 2 * t);
                    uint16_t &v = h[size_t(r) * N + c];
                    const double to = v + (top - v) * t;
                    v = uint16_t(std::clamp(std::lround(q.kind == 'r' ? std::max(double(v), to) : to), 0L, 65535L));
                }
        }
    }
    double reach(int i) const { return part[size_t(i)].small_one ? 90 : 160; }
    double height(double x, double z) const // of the ground, at a place of the joined map
    {
        const double u = std::clamp(x + 1024, 0.0, N - 1.001), v = std::clamp(z + 1024, 0.0, N - 1.001);
        const int c = int(u), r = int(v);
        const double s = u - c, t = v - r;
        const uint16_t *p = &h[size_t(r) * N + c];
        return ((p[0] * (1 - s) + p[1] * s) * (1 - t) + (p[N] * (1 - s) + p[N + 1] * s) * t) * kUnit;
    }
    // The ground of one of the three islands where it lies in Large Conquest, whether it is part of this sea or not.
    double lent(double x, double z) const
    {
        if (!places.alone) return height(x, z);
        size_t of = 0;
        for (size_t i = 1; i < lenders.size(); ++i) if (lenders[i].at(x + 1024, z + 1024) < lenders[of].at(x + 1024, z + 1024)) of = i;
        const double u = std::clamp(x + 1024 - kLayout[of].x, 0.0, N - 1.001), v = std::clamp(z + 1024 - kLayout[of].z, 0.0, N - 1.001);
        const int c = int(u), r = int(v);
        const double s = u - c, t = v - r;
        return ((g[of].height(c, r) * (1 - s) + g[of].height(c + 1, r) * s) * (1 - t) + (g[of].height(c, r + 1) * (1 - s) + g[of].height(c + 1, r + 1) * s) * t + kLayout[of].up) * kUnit;
    }
    double shore(double x, double z, bool small_ones = true) const // how far the nearest land is
    {
        double d = 1e9;
        for (const Part &p : part) if (small_ones || !p.small_one) d = std::min(d, p.shore.at(x + 1024, z + 1024));
        return d;
    }
};

// Our own roads, marks and floors, in the way of the game's: strips on the ground with a picture, which keep the undergrowth
// away. `p`: 0 for the near view, 1 for the far one.
inline constexpr double kDeep = 13; // metres of water, below which no sand of ours is seen

// The sea map has the ground of Wake Island alone and none of the pictures of the others' ground. A road that came with a piece of
// another island takes Wake Island's picture of the same kind: without one it would be white.
inline void wear_wake(const Ground &wake, Ground::Decals &all)
{
    static const std::string kOthers[] = {"/guadal_canal_", "/iwo_jima_"};
    for (Ground::Decal &d : all.list)
        for (const std::string &other : kOthers)
        {
            const std::string name = lvl::Lower(d.names[0]);
            const size_t at = name.find(other);
            if (at == std::string::npos) continue;
            const std::string end = "/wake_" + name.substr(at + other.size());
            const auto same = std::find_if(wake.part[0].list.begin(), wake.part[0].list.end(), [&](const Ground::Decal &w) {
                const std::string n = lvl::Lower(w.names[0]);
                return n.size() >= end.size() && n.compare(n.size() - end.size(), end.size(), end) == 0;
            });
            need(same != wake.part[0].list.end(), "a road that Wake Island has no picture for");
            for (int k = 0; k < 3; ++k) d.names[k] = same->names[k];
            break;
        }
}
struct Corner { double x, z, u, v, thick; };
// A sheet of corners over the ground, `across` of them in each row, as the game's flat roads are.
inline void lay_sheet(const Sea &sea, const Ground::Decal *kind, const std::vector<Corner> &q, size_t across, Ground::Decals &all)
{
    need(kind != nullptr, "a strip of an unknown kind");
    const uint32_t from = uint32_t(all.vertices.size() / 28);
    for (const Corner &c : q)
    {
        uint8_t w[28];
        setf(w, float(c.x)), setf(w + 4, float(sea.height(c.x, c.z) + .03)), setf(w + 8, float(c.z)), setf(w + 12, float(c.u)), setf(w + 16, float(c.v));
        // (1 is 0x3C00 as a half; between, rounded to the table's tenth bit)
        const double t = std::clamp(c.thick, 0.0, 1.0);
        uint32_t half = 0;
        if (t > 6.2e-5) { int e; const double m = std::frexp(t, &e); half = uint32_t((e - 1 + 15) << 10) + uint32_t(std::lround((m * 2 - 1) * 1024)); }
        for (int k = 0; k < 4; ++k) set16(w + 20 + k * 2, half);
        all.vertices.insert(all.vertices.end(), w, w + 28);
    }
    const size_t rows = q.size() / across;
    constexpr size_t kRows = 48; // a piece of its own each 48 rows, for the camera's sake
    for (size_t a = 0; a + 1 < rows; a += kRows)
    {
        Ground::Decal d = *kind;
        d.first = uint32_t(all.indices.size());
        const size_t b = std::min(rows - 1, a + kRows);
        double low[2] = {1e9, 1e9}, high[2] = {-1e9, -1e9};
        for (size_t r = a; r <= b; ++r) for (size_t c = 0; c < across; ++c) { const Corner &v = q[r * across + c]; low[0] = std::min(low[0], v.x), low[1] = std::min(low[1], v.z), high[0] = std::max(high[0], v.x), high[1] = std::max(high[1], v.z); }
        for (size_t r = a; r < b; ++r)
            for (size_t c = 0; c + 1 < across; ++c)
            {
                const uint32_t k = from + uint32_t(r * across + c), n = k + uint32_t(across);
                const Corner &A = q[r * across + c], &B = q[r * across + c + 1], &C = q[(r + 1) * across + c];
                // the side that is seen from above, as the game's: x to z turns the other way there
                if ((B.x - A.x) * (C.z - A.z) - (B.z - A.z) * (C.x - A.x) > 0) for (uint32_t i : {k, n, k + 1, k + 1, n, n + 1}) all.indices.push_back(i);
                else for (uint32_t i : {k, k + 1, n, k + 1, n + 1, n}) all.indices.push_back(i);
            }
        d.count = uint32_t(all.indices.size()) - d.first;
        d.box[0] = float(low[0]), d.box[1] = 0, d.box[2] = float(low[1]), d.box[3] = float(high[0]), d.box[4] = 1000, d.box[5] = float(high[1]);
        all.list.push_back(std::move(d));
    }
}
// How a land of our own does it: where in the roads' pictures bare earth lies, and who lays its roads.
struct OwnWays { std::array<double, 2> (*earth)(size_t column, double x, double z); void (*lay)(const Sea &, int far, const Ground::Decal *, Ground::Decals &); };
inline void lay_strips(const Sea &sea, const std::vector<Sea::Part> &part, int p, Ground::Decals &all, const OwnWays *own = nullptr)
{
    const Layout &l = sea.places;
    auto named = [&](const std::string &end) -> const Ground::Decal * {
        for (const Ground &g : sea.g) for (const Ground::Decal &d : g.part[0].list) if (d.names[0].size() >= end.size() && lvl::Lower(d.names[0]).compare(d.names[0].size() - end.size(), end.size(), end) == 0) return &d;
        return nullptr;
    };
    static const char *const kEarth[kIslands] = {"/wake_dirtroad", "/guadal_canal_dirtroad", "/iwo_jima_dirtroad"}, *const kTrack[kIslands] = {"/wake_roaddarktrack", "/guadal_canal_roaddarktrack", "/iwo_jima_roaddarktrack"};
    auto whose = [&](double x, double z) {
        int o = 0;
        if (l.alone) return o; // all of its ground is Wake Island's
        double best = 1e9;
        for (const Sea::Part &q : part) if (const double d = q.shore.at(x + 1024, z + 1024); d < best) best = d, o = q.of;
        return o;
    };
    const double fine = p ? 4 : 1;
    // A box. `earth`: bare ground, from the middle of a road's picture, which ends softly at its edge.
    auto box = [&](const std::string &kind, double x, double z, double half_x, double half_z, double heading) {
        const bool earth = kind == "bare";
        const double a = heading * 3.14159265358979 / 180, sn = std::sin(a), cs = std::cos(a), soft = earth ? .6 : 0;
        auto cuts = [&](double half) {
            std::vector<double> o;
            const double in = half - soft;
            if (soft > 0) o.push_back(-half);
            const int n = std::max(1, int(std::ceil(2 * in / fine)));
            for (int k = 0; k <= n; ++k) o.push_back(-in + 2 * in * k / n);
            if (soft > 0) o.push_back(half);
            return o;
        };
        half_x = std::max(half_x, soft + .2), half_z = std::max(half_z, soft + .2);
        const auto us = cuts(half_x), vs = cuts(half_z);
        std::vector<Corner> q;
        for (const double &v : vs) for (const double &u : us)
        {
            const double edge = std::min(half_x - std::abs(u), half_z - std::abs(v));
            q.push_back({x + cs * u + sn * v, z - sn * u + cs * v, earth ? .5 + .22 * u / half_x : (u + half_x) / (2 * half_x), earth ? v : (v + half_z) / (2 * half_z), earth && edge < soft * .5 ? 0.0 : 1.0});
            if (earth && own) { const auto at = own->earth(size_t(&u - &us[0]), u, v); q.back().u = at[0], q.back().v = at[1]; }
        }
        const std::string end = kind == "oil" ? "/quad_oil" : kind == "tires" ? "/quad_tiretracks" : kind == "leaves" ? "/decal_leaves" : kind == "trash" ? "/decal_trash" : kind == "wet" ? "/decal_wet" : kEarth[whose(x, z)];
        lay_sheet(sea, named(end), q, us.size(), all);
    };
    for (const Put &q : l.puts)
        for (const Floor &f : kFloors)
            if (q.what == f.kind)
            {
                const double a = q.heading * 3.14159265358979 / 180;
                box("bare", q.x + std::cos(a) * f.mid_x + std::sin(a) * f.mid_z, q.z - std::sin(a) * f.mid_x + std::cos(a) * f.mid_z, f.half_x + .45, f.half_z + .45, q.heading);
            }
    for (const Mark &q : l.marks) if (q.kind == "bare") box(q.kind, q.x, q.z, q.half_x, q.half_z, q.heading);
    if (own) own->lay(sea, p, named(kEarth[0]), all);
    else for (const Road &q : l.roads)
    {
        const auto line = Sea::rounded(q.way);
        const int n = std::max(2, int(std::ceil(q.wide / fine)));
        std::vector<Corner> o;
        const double whole = double(line.size() - 1);
        for (size_t k = 0; k < line.size(); k = k + 1 == line.size() ? k + 1 : std::min(line.size() - 1, k + size_t(fine)))
        {
            const auto &a = line[k ? k - 1 : 0], &b = line[std::min(k + 1, line.size() - 1)];
            const double dx = b[0] - a[0], dz = b[1] - a[1], d = std::max(1e-9, std::hypot(dx, dz));
            const double end = std::min(double(k), whole - double(k)) / std::min(3.0, whole / 2);
            for (int i = 0; i <= n; ++i)
            {
                const double u = double(i) / n, off = (u - .5) * q.wide;
                o.push_back({line[k][0] + dz / d * off, line[k][1] - dx / d * off, u, double(k), std::min(1.0, end)});
            }
        }
        const int of = whose(q.way[q.way.size() / 2][0], q.way[q.way.size() / 2][1]);
        lay_sheet(sea, named(q.kind == "track" ? kTrack[of] : kEarth[of]), o, size_t(n) + 1, all);
    }
    for (const Mark &q : l.marks) if (q.kind != "bare") box(q.kind, q.x, q.z, q.half_x, q.half_z, q.heading);
}

// ---- what every maker of a ground writes the same way
// The heights' file up to the coarse ones: its head, the heights, how deep a blast may cut, and the lowest and highest of each patch.
inline Bytes write_field(const Ground &frame, const std::vector<uint16_t> &h, const std::vector<uint8_t> &crater)
{
    constexpr int N = Ground::N, P = Ground::P;
    Bytes field(frame.field.begin(), frame.field.begin() + Ground::kHeights);
    field.resize(field.size() + h.size() * 2);
    for (size_t k = 0; k < h.size(); ++k) set16(&field[Ground::kHeights + k * 2], h[k]);
    {
        Bytes offsets, runs;
        for (int r = 0; r < N; ++r)
        {
            put32(offsets, uint32_t(runs.size() / 2));
            for (int c = 0; c < N;)
            {
                int n = 1;
                while (c + n < N && crater[size_t(r) * N + c + n] == crater[size_t(r) * N + c]) ++n;
                put16(runs, uint32_t(n)), put16(runs, crater[size_t(r) * N + c]), c += n;
            }
        }
        set32(&field[41], uint32_t(offsets.size() + runs.size()));
        field.insert(field.end(), offsets.begin(), offsets.end()), field.insert(field.end(), runs.begin(), runs.end());
    }
    auto H = [&](int c, int r) { return int(h[size_t(std::clamp(r, 0, N - 1)) * N + std::clamp(c, 0, N - 1)]); };
    {   // the lowest and highest of each patch with its far edge, and of four patches together, the largest first
        std::vector<std::vector<std::array<int, 2>>> level(8);
        level[7].resize(size_t(P) * P);
        for (int r = 0; r < P; ++r)
            for (int c = 0; c < P; ++c)
            {
                std::array<int, 2> m{65535, 0};
                for (int j = 0; j <= 16; ++j) for (int k = 0; k <= 16; ++k) { const int v = H(c * 16 + k, r * 16 + j); m[0] = std::min(m[0], v), m[1] = std::max(m[1], v); }
                level[7][size_t(r) * P + c] = m;
            }
        for (int l = 6; l >= 0; --l)
        {
            const int n = 1 << l;
            level[l].resize(size_t(n) * n);
            for (int r = 0; r < n; ++r)
                for (int c = 0; c < n; ++c)
                {
                    std::array<int, 2> m{65535, 0};
                    for (int q = 0; q < 4; ++q) { const auto &v = level[l + 1][size_t(r * 2 + q / 2) * (n * 2) + c * 2 + q % 2]; m[0] = std::min(m[0], v[0]), m[1] = std::max(m[1], v[1]); }
                    level[l][size_t(r) * n + c] = m;
                }
        }
        for (const auto &l : level) for (const auto &m : l) put16(field, uint32_t(m[0])), put16(field, uint32_t(m[1]));
    }
    return field;
}
// The materials' file: `matter` is a number in the frame's list of names for each half metre.
inline Bytes write_matter(const Ground &frame, const std::vector<uint8_t> &matter)
{
    constexpr int M = Ground::M;
    Bytes material(frame.material.begin(), frame.material.begin() + 6);
    for (int k = 0; k < 128; ++k)
    {
        Bytes data, lengths;
        for (int r = 0; r < 256; ++r)
        {
            const uint8_t *row = &matter[size_t(k / 8 * 256 + r) * M + size_t(k % 8) * 512];
            auto two = [&](int c) { return uint8_t(row[c * 2] << 4 | row[c * 2 + 1]); };
            const size_t start = data.size();
            for (int c = 0; c < 256;)
            {
                int n = 1;
                while (c + n < 256 && two(c + n) == two(c)) ++n;
                data.push_back(two(c));
                if (n > 1) data.push_back(two(c)), data.push_back(uint8_t(n - 1));
                c += n;
            }
            put16(lengths, uint32_t(data.size() - start));
        }
        put32(material, uint32_t(data.size()));
        material.insert(material.end(), data.begin(), data.end()), material.insert(material.end(), lengths.begin(), lengths.end());
    }
    Bytes list;
    for (const std::string &n : frame.names) list.insert(list.end(), n.begin(), n.end()), list.push_back(0);
    put32(material, uint32_t(list.size())), material.insert(material.end(), list.begin(), list.end());
    return material;
}
// The archive: the first island's with our four files in the place of its own.
inline void write_ground(const lvl::Archive &base, const std::filesystem::path &out, const Bytes &field, const Bytes &visual, const Bytes &material, const Bytes &atlas, const Bytes &water = {})
{
    std::vector<lvl::OutEntry> entries;
    for (const lvl::Entry &e : base.entries)
    {
        const std::string n = lvl::Lower(e.name);
        auto ends = [&](const char *x) { const std::string s(x); return n.size() >= s.size() && n.compare(n.size() - s.size(), s.size(), s) == 0; };
        entries.push_back({e.name, e.type, ends("heightfield-000.res") ? field : ends(".visual.res") ? visual : ends("-materialmap.res") ? material : ends(".masktileatlas.res") ? atlas : !water.empty() && ends(".water.res") ? water : base.Bytes(e)});
    }
    need(lvl::WriteArchive(out, entries), "the ground could not be written");
}

// The ground of all three: written as the first island's terrain-00.fbrb, whose sea mesh reaches far beyond them all.
inline void build_ground(Sea &sea, const std::filesystem::path &out, Report &said)
{
    if (sea.places.land) return sea.places.land->build(sea, out, said);
    constexpr int N = Ground::N, P = Ground::P, M = Ground::M;
    std::vector<Ground> &g = sea.g;
    const std::vector<Sea::Part> &part = sea.part;
    const std::vector<uint16_t> &h = sea.h;
    const std::vector<uint8_t> &owner = sea.owner;
    auto inside = [](int v, int n) { return v >= 0 && v < n; };
    std::vector<uint8_t> crater(size_t(N) * N, 255);
    for (int r = 0; r < N; ++r)
        for (int c = 0; c < N; ++c)
            if (const int o = owner[size_t(r) * N + c]; o != 255 && inside(c - part[o].x, N) && inside(r - part[o].z, N))
                crater[size_t(r) * N + c] = g[part[o].of].crater[size_t(r - part[o].z) * N + c - part[o].x];
    Bytes field = write_field(g[0], h, crater);
    auto H = [&](int c, int r) { return int(h[size_t(std::clamp(r, 0, N - 1)) * N + std::clamp(c, 0, N - 1)]); };
    {   // the coarse heights: an island's own, moved by what the blending changed there
        // The coarsest, from 256 m on, are the lowest within reach: the game draws them for a moment while ground is on its way, and a
        // plane between a hill and the sea would stand out of the water. In the game's own levels they too lie under the ground.
        std::vector<int> lowest(size_t(P) * P);
        for (int r = 0; r < P; ++r)
            for (int c = 0; c < P; ++c)
            {
                int m = 65535;
                for (int j = 0; j <= 16; ++j) for (int k = 0; k <= 16; ++k) m = std::min(m, H(c * 16 + k, r * 16 + j));
                lowest[size_t(r) * P + c] = m;
            }
        size_t from = 0;
        for (int n : {2, 3, 5, 9, 17, 33, 65, 129, 257})
        {
            const int step = N / (n - 1);
            for (int r = 0; r < n; ++r)
                for (int c = 0; c < n; ++c)
                {
                    int v = H(c * step, r * step);
                    if (const int o = owner[size_t(std::min(r * step, N - 1)) * N + std::min(c * step, N - 1)]; o != 255 && step <= kStep)
                    {
                        const int sc = c * step - part[o].x, sr = r * step - part[o].z;
                        const Ground &of = g[part[o].of];
                        if (inside(sc, N + 1) && inside(sr, N + 1))
                            v += int(be16(&of.field[of.coarse_at() + (from + size_t(sr / step) * n + sc / step) * 2])) - of.height(std::min(sc, N - 1), std::min(sr, N - 1));
                    }
                    if (step > kStep)
                        for (int j = std::max(0, (r - 1) * step / 16); j < std::min(P, (r + 1) * step / 16); ++j)
                            for (int k = std::max(0, (c - 1) * step / 16); k < std::min(P, (c + 1) * step / 16); ++k) v = std::min(v, lowest[size_t(j) * P + k]);
                    put16(field, uint32_t(std::clamp(v, 0, 65535)));
                }
            from += size_t(n) * n;
        }
    }

    // The decals (roads, tracks, yards).
    Bytes visual;
    put32(visual, 1);
    for (int p = 0; p < 2; ++p)
    {
        Ground::Decals all;
        for (const Sea::Part &here : part)
        {
            if (sea.places.alone && !here.small_one) continue;
            Ground::Decals d = g[here.of].part[p];
            if (here.small_one) // what lies on it alone, with the corners that this needs
            {
                Ground::Decals few;
                std::unordered_map<uint32_t, uint32_t> kept;
                for (Ground::Decal x : d.list)
                {
                    const double mid_x = (x.box[0] + x.box[3]) / 2 + here.x + 1024, mid_z = (x.box[2] + x.box[5]) / 2 + here.z + 1024;
                    if (mid_x < 0 || mid_z < 0 || mid_x > N || mid_z > N || here.shore.at(mid_x, mid_z) > 4) continue;
                    const uint32_t at = x.first, faces = x.count / 3;
                    x.first = uint32_t(few.indices.size());
                    auto corner = [&](uint32_t k) { return d.indices.at(at + k); };
                    auto place = [&](uint32_t v) { const uint8_t *e = &d.vertices.at(size_t(v) * 28); return uint64_t(be32(e)) << 32 | be32(e + 8); };
                    // Which strip each face belongs to: faces with a corner at the same place are one.
                    std::unordered_map<uint64_t, uint32_t> first_at;
                    std::vector<uint32_t> strip(faces);
                    auto whole = [&](uint32_t f) { while (strip[f] != f) f = strip[f] = strip[strip[f]]; return f; };
                    for (uint32_t f = 0; f < faces; ++f)
                    {
                        strip[f] = f;
                        for (uint32_t q = 0; q < 3; ++q)
                            if (const auto [it, fresh] = first_at.try_emplace(place(corner(f * 3 + q)), f); !fresh) strip[whole(f)] = whole(it->second);
                    }
                    // A strip that goes on beyond the cut is left out as a whole: what stays of it ends hard on the sand, and hangs in
                    // the air where the ground is ours (the wheel tracks at the Supply Depot's landing).
                    std::vector<char> cut(faces, 0);
                    if (here.round > 0)
                        for (uint32_t f = 0; f < faces; ++f)
                            for (uint32_t q = 0; q < 3; ++q)
                            {
                                const uint8_t *e = &d.vertices[size_t(corner(f * 3 + q)) * 28];
                                if (here.shore.at(bef(e) + here.x + 1024, bef(e + 8) + here.z + 1024) > 2 || sea.height(bef(e) + here.x, bef(e + 8) + here.z) < kWater + .3) cut[whole(f)] = 1;
                            }
                    for (uint32_t k = 0; k < faces * 3; ++k)
                    {
                        if (cut[whole(k / 3)]) continue;
                        const uint32_t v = corner(k);
                        const auto [it, fresh] = kept.try_emplace(v, uint32_t(few.vertices.size() / 28));
                        if (fresh) few.vertices.insert(few.vertices.end(), d.vertices.begin() + ptrdiff_t(v) * 28, d.vertices.begin() + ptrdiff_t(v) * 28 + 28);
                        few.indices.push_back(it->second);
                    }
                    x.count = uint32_t(few.indices.size()) - x.first;
                    if (x.count) few.list.push_back(std::move(x));
                }
                d = std::move(few);
            }
            const uint32_t corners = uint32_t(all.vertices.size() / 28), first = uint32_t(all.indices.size());
            const float by[3] = {float(here.x), float(up_of(kLayout[here.of])), float(here.z)};
            if (here.small_one)
                for (size_t v = 0; v < d.vertices.size(); v += 28)
                {
                    const double x = bef(&d.vertices[v]), z = bef(&d.vertices[v + 8]);
                    const int c = std::clamp(int(x) + 1024, 0, N - 2), r = std::clamp(int(z) + 1024, 0, N - 2);
                    const double fx = x + 1024 - c, fz = z + 1024 - r;
                    const Ground &of = g[here.of];
                    const double was = ((of.height(c, r) * (1 - fx) + of.height(c + 1, r) * fx) * (1 - fz) + (of.height(c, r + 1) * (1 - fx) + of.height(c + 1, r + 1) * fx) * fz + kLayout[here.of].up) * kUnit;
                    setf(&d.vertices[v + 4], float(bef(&d.vertices[v + 4]) + sea.height(x + here.x, z + here.z) - was));
                }
            for (size_t v = 0; v < d.vertices.size(); v += 28) for (int k = 0; k < 3; ++k) setf(&d.vertices[v + size_t(k) * 4], bef(&d.vertices[v + size_t(k) * 4]) + by[k]);
            for (Ground::Decal &x : d.list) { x.first += first; for (int k = 0; k < 6; ++k) x.box[k] += by[k % 3]; all.list.push_back(x); }
            for (uint32_t x : d.indices) all.indices.push_back(x + corners);
            all.vertices.insert(all.vertices.end(), d.vertices.begin(), d.vertices.end());
        }
        lay_strips(sea, part, p, all);
        if (sea.places.alone) wear_wake(sea.g[0], all);
        Ground::write_decals(all, visual);
    }

    // The mixes of ground, and which island each patch of 16 m is taken from.
    std::array<int, kIslands> first_mix{};
    std::vector<Bytes> mixes;
    // (small islands wear Wake Island's ground, whatever they are made of: a sea of them alone needs no other)
    for (int i = 0; i < (sea.places.alone ? 1 : kIslands); ++i) { first_mix[i] = int(mixes.size()); for (const auto &m : g[i].mixes) mixes.push_back(m.raw); }
    need(mixes.size() <= 255, "too many mixes of ground");
    said.mixes = int(mixes.size());
    std::vector<int> from(size_t(P) * P, -1); // island * P * P + its patch
    std::vector<int> whose(size_t(P) * P, -1); // the part of the sea that it belongs to
    for (int r = 0; r < P; ++r)
        for (int c = 0; c < P; ++c)
        {
            double nearest = 1;
            for (int i = 0; i < int(part.size()); ++i)
            {
                double d = 1e9;
                for (int j = 0; j <= 16; j += 4) for (int k = 0; k <= 16; k += 4) d = std::min(d, part[size_t(i)].shore.at(c * 16 + k, r * 16 + j));
                const int sc = c - part[size_t(i)].x / 16, sr = r - part[size_t(i)].z / 16;
                d = part[size_t(i)].small_one ? d < 90 ? d / 90 : 1 : d / 160;
                if (d < nearest && inside(sc, P) && inside(sr, P)) nearest = d, from[size_t(r) * P + c] = part[size_t(i)].of * P * P + sr * P + sc, whose[size_t(r) * P + c] = i;
            }
        }
    // Guadalcanal and Iwo Jima keep their floor as far as Sea::part_floors says, and nothing of it lies on the other side of that line.
    std::vector<uint8_t> kept(size_t(P) * P, 0);
    for (int r = 0; r < P; ++r)
        for (int c = 0; c < P; ++c)
        {
            const size_t k = size_t(r) * P + size_t(c);
            int big;
            double off;
            const bool theirs = sea.whose_floor(c * 16 + 8 - 1024, r * 16 + 8 - 1024, big, off) < 0;
            const int sc = c - part[size_t(big)].x / 16, sr = r - part[size_t(big)].z / 16;
            if (theirs && off < 160 && inside(sc, P) && inside(sr, P)) kept[k] = 1, from[k] = big * P * P + sr * P + sc, whose[k] = big;
            else if (whose[k] == 1 || whose[k] == 2)
            {
                from[k] = whose[k] = -1;
                double nearest = 90;
                for (int i = kIslands; i < int(part.size()); ++i)
                {
                    const double d = part[size_t(i)].shore.at(c * 16 + 8, r * 16 + 8);
                    const int u = c - part[size_t(i)].x / 16, v = r - part[size_t(i)].z / 16;
                    if (d < nearest && inside(u, P) && inside(v, P)) nearest = d, from[k] = part[size_t(i)].of * P * P + v * P + u, whose[k] = i;
                }
            }
        }
    // Raised ground was the bottom of the sea, which is black: it gets Wake Island's beach, painted as sand in the shallows.
    // Its kind is that of the sea round it, whose floor it runs out on: the nearest raised place decides.
    std::vector<uint8_t> shoal(size_t(P) * P, 0); // 0, or 1 and the island
    // Raised places that touch are one shoal and have one kind, that of the largest: two kinds side by side show as a straight line.
    std::vector<int> joined(sea.places.shapes.size()), kind(sea.places.shapes.size(), 0);
    {
        const auto &all = sea.places.shapes;
        auto counts = [&](const Shape &q) { return q.kind == 'r' && sea.shore(q.x, q.z) > 20; };
        for (size_t i = 0; i < all.size(); ++i) joined[i] = int(i);
        for (bool more = true; more;)
        {
            more = false;
            for (size_t i = 0; i < all.size(); ++i) for (size_t j = 0; j < i; ++j)
                if (counts(all[i]) && counts(all[j]) && joined[i] != joined[j] && std::hypot(all[i].x - all[j].x, all[i].z - all[j].z) < all[i].half_x + all[i].blend + all[j].half_x + all[j].blend + 16)
                    joined[i] = joined[j] = std::min(joined[i], joined[j]), more = true;
        }
        std::vector<double> best(all.size(), -1);
        for (size_t i = 0; i < all.size(); ++i) if (const double size = all[i].half_x + all[i].blend; counts(all[i]) && size > best[size_t(joined[i])])
        {
            const int at = from[size_t(std::clamp(int((all[i].x + 1024) / 16), 0, P - 1) + std::clamp(int((all[i].z + 1024) / 16), 0, P - 1) * P)];
            best[size_t(joined[i])] = size, kind[size_t(joined[i])] = at < 0 ? 0 : at / (P * P);
        }
    }
    // How far a place is from the foot of the nearest raised ground. Only as far as 12 m it matters (below), so each patch asks those alone
    // that come so near to it: millions of places asked all of them before.
    std::vector<std::vector<const Shape *>> raised_near(size_t(P) * P);
    for (const Shape &q : sea.places.shapes)
        if (q.kind == 'r')
        {
            const double wide = double(q.half_x) + q.blend + 13;
            auto patch = [](double v) { return std::clamp(int(std::floor((v + 1024) / 16)), 0, P - 1); };
            for (int r = patch(q.z - wide); r <= patch(q.z + wide); ++r) for (int c = patch(q.x - wide); c <= patch(q.x + wide); ++c) raised_near[size_t(r) * P + size_t(c)].push_back(&q);
        }
    auto raised = [&](double x, double z, size_t patch) { double d = 1e9; for (const Shape *q : raised_near[patch]) d = std::min(d, std::hypot(q->x - x, q->z - z) - q->half_x - q->blend); return d; };
    for (int r = 0; r < P; ++r)
        for (int c = 0; c < P; ++c)
        {
            const double x = c * 16 + 8 - 1024, z = r * 16 + 8 - 1024;
            double top = -1e9, land = 1e9;
            for (int j = 0; j <= 16; j += 4) for (int k = 0; k <= 16; k += 4) top = std::max(top, sea.height(x - 8 + k, z - 8 + j) - kWater);
            land = part[0].shore.at(x + 1024, z + 1024);
            if (land < 60 || kept[size_t(r) * P + c]) continue;
            const int own = whose[size_t(r) * P + c];
            int sand = 0; // (a beach or the foot of a dock at a small island keeps that island's own ground)
            if (own < 0 || !part[size_t(own)].small_one || part[size_t(own)].shore.at(x + 1024, z + 1024) > 40)
            {
                double best = 24;
                for (size_t i = 0; i < sea.places.shapes.size(); ++i)
                    if (const Shape &q = sea.places.shapes[i]; q.kind == 'r')
                        if (const double d = std::hypot(q.x - x, q.z - z) - q.half_x - q.blend; top > -kDeep && d < best && sea.shore(q.x, q.z) > 20)
                            best = d, sand = 1 + kind[size_t(joined[i])];
            }
            // Away from the three islands all that lies under water has one floor, Wake Island's: two kinds side by side show as a
            // straight line, in a strait as well as in the blue.
            if (top < .5) sand = 1;
            shoal[size_t(r) * P + c] = uint8_t(sand);
        }

    // The small islands and the raised ground are painted anew. The land that a cut island comes from went on where the sea is now, so its
    // grass and roads would go on under the water and end at the edge of a patch. Grass, rock and sea floor follow the height and the
    // slope by themselves; only sand and yards are painted (and grass on Iwo Jima). A mask of ours covers 64 m, 1 m a texel.
    auto layers_of = [&](int i, int m) { // the layers of a mix that have a mask, by their first letters
        const Bytes &raw = g[i].mixes[size_t(m)].raw;
        std::string name = lvl::Lower(reinterpret_cast<const char *>(raw.data())), o;
        name = name.substr(name.rfind('/') + 1);
        std::vector<std::pair<size_t, char>> at;
        for (const auto &[word, letter] : {std::pair{"_sand", 's'}, {"dirtyard", 'd'}, {"_conc", 'c'}, {"_grass", 'g'}})
            if (const size_t k = name.find(word); k != std::string::npos && (letter != 'g' || i == 2)) at.push_back({k, letter});
        std::sort(at.begin(), at.end());
        for (const auto &a : at) o += a.second;
        return o;
    };
    auto mix_called = [&](int i, const std::string &end) {
        for (size_t m = 0; m < g[i].mixes.size(); ++m)
        {
            const std::string name = lvl::Lower(reinterpret_cast<const char *>(g[i].mixes[m].raw.data()));
            if (name.substr(name.rfind('/') + 1) == end) return int(m);
        }
        need(false, "a mix of ground is not as known");
        return 0;
    };
    const int beach_mix[kIslands] = {mix_called(0, "wake_grey_wake_grass_wake_cliffs_wake_sand_wake_destr_wake_seafloor"),
                                     mix_called(1, "gc_grey_cg_grass1_gc_cliffs_gc_sand_guadal_canal_seafloor_gc_destr"),
                                     mix_called(2, "ij_grey_iwo_jima_grass_iwo_jima_sand_iwo_jima_seafloor_ij_cliffs_ij_destr")};
    const int land_mix[kIslands] = {mix_called(0, "wake_grey_wake_grass_wake_cliffs_wake_sand_wake_dirtyard_wake_destr"),
                                    mix_called(1, "gc_grey_cg_grass1_gc_cliffs_gc_sand_gc_dirtyard_gc_destr"),
                                    mix_called(2, "ij_grey_iwo_jima_grass_iwo_jima_sand_ij_cliffs_ij_dirtyard_ij_destr")};
    auto step = [](double v, double a, double b) { const double t = std::clamp((v - a) / (b - a), 0.0, 1.0); return t * t * (3 - 2 * t); };
    std::vector<uint8_t> painted(size_t(P) * P, 0), beach(size_t(P) * P, 0); // painted: 1 a small island's, 2 a shoal
    for (int r = 0; r < P; ++r)
        for (int c = 0; c < P; ++c)
        {
            const size_t k = size_t(r) * P + size_t(c);
            const bool mine = whose[k] >= 0 && part[size_t(whose[k])].small_one && from[k] >= 0;
            if (!mine && !shoal[k]) continue;
            painted[k] = shoal[k] ? 2 : 1;
            double low = 1e9;
            for (int j = 0; j <= 16; j += 2) for (int i = 0; i <= 16; i += 2) low = std::min(low, sea.height(c * 16 - 1024 + i, r * 16 - 1024 + j) - kWater);
            beach[k] = shoal[k] || low < 1;
        }

    // The masks: patches of several tiles that use other parts of their tile share one. First only those that do not touch, so that
    // no edge takes from its neighbour, then, when the places run out, any that do not overlap.
    struct Item { int island, tile, scale; uint64_t used = 0; int into = -1; };
    std::map<std::array<int, 3>, Item> items;
    for (size_t at = 0; at < from.size(); ++at)
    {
        const int k = from[at];
        if (k < 0) continue;
        const int i = k / (P * P), s = k % (P * P);
        if (painted[at]) continue;
        for (int q = 0; q < 4; ++q)
            if (const int t = g[i].tile[s][q], w = g[i].scale[s][q]; t > 1)
            {
                need(w == 4 || w == 8, "a mask of an unknown size");
                Item &it = items[{i, t, w}];
                it.island = i, it.tile = t, it.scale = w, it.used |= uint64_t(1) << ((s / P % w) * w + s % P % w);
            }
    }
    auto grown = [](uint64_t m, int w) {
        uint64_t o = 0;
        for (int r = 0; r < w; ++r) for (int c = 0; c < w; ++c) if (m >> (r * w + c) & 1)
            for (int j = -1; j <= 1; ++j) for (int k = -1; k <= 1; ++k) if (r + j >= 0 && r + j < w && c + k >= 0 && c + k < w) o |= uint64_t(1) << ((r + j) * w + c + k);
        return o;
    };
    std::vector<Item *> order;
    for (auto &[key, it] : items) order.push_back(&it);
    std::stable_sort(order.begin(), order.end(), [](const Item *a, const Item *b) { return std::popcount(a->used) * (a->scale == 4 ? 4 : 1) > std::popcount(b->used) * (b->scale == 4 ? 4 : 1); });
    constexpr int kRows = 31, kMost = Mask::kCols * 15 - 2; // (ours come behind the islands' own, in a picture twice as high)
    struct Bin { int scale; uint64_t used; };
    std::vector<Bin> bins;
    for (int loose = 0; loose < 2; ++loose)
    {
        bins.clear();
        for (Item *it : order)
        {
            it->into = -1;
            for (size_t b = 0; b < bins.size() && it->into < 0; ++b)
                if (bins[b].scale == it->scale && !(bins[b].used & (loose ? it->used : grown(it->used, it->scale)))) it->into = int(b);
            if (it->into < 0) it->into = int(bins.size()), bins.push_back({it->scale, 0});
            bins[size_t(it->into)].used |= it->used;
        }
        if (int(bins.size()) <= kMost) break;
    }
    need(int(bins.size()) <= kMost, "the grounds' masks do not fit into one picture");
    said.tiles = int(bins.size()), said.tiles_before = int(items.size());
    Bytes atlas;
    for (const Ground &x : g) if (x.atlas.size() > atlas.size()) atlas = x.atlas; // the full height one is the frame
    Mask to(atlas);
    need(to.h == 1024, "no island has a full masks' picture");
    to.h = 2048, to.px.assign(size_t(to.w) * to.h, 0);
    set32(&atlas[20], 2048), set32(&atlas[32], 2048 * 1024 / 2), atlas.resize(Mask::kData + 2048 * 1024 / 2);
    std::vector<Mask> has;
    for (int i = 0; i < kIslands; ++i) has.emplace_back(g[i].atlas), has.back().turn(kLayout[i].turn);
    for (int y = 0; y < Mask::kTile; ++y) for (int x = 0; x < Mask::kTile; ++x) for (int t = 0; t < 2; ++t) to.at(t, x, y) = has[0].at(t, x, y);
    for (int edge = 1; edge >= 0; --edge) // the edges first: a neighbour's own part is written over them
        for (const auto &[key, it] : items)
        {
            const int w = it.scale, n = 64 / w;
            for (int j = 0; j < w * w; ++j)
                if (it.used >> j & 1)
                    for (int y = -edge; y < n + edge; ++y) for (int x = -edge; x < n + edge; ++x)
                        to.at(it.into + 2, 1 + j % w * n + x, 1 + j / w * n + y) = has[size_t(it.island)].at(it.tile, 1 + j % w * n + x, 1 + j / w * n + y);
        }
    // What the ground that a place comes from has there: one of its painted layers.
    auto was = [&](double x, double z, char layer) {
        const int c = std::clamp(int((x + 1024) / 16), 0, P - 1), r = std::clamp(int((z + 1024) / 16), 0, P - 1);
        const size_t at = size_t(r) * P + size_t(c);
        const int k = from[at];
        if (k < 0 || painted[at] != 1) return 0.0;
        const int i = k / (P * P), s = k % (P * P);
        const size_t q = layers_of(i, g[i].mix[size_t(s)]).find(layer);
        if (q == std::string::npos || q > 3) return 0.0;
        const int t = g[i].tile[size_t(s)][q], w = g[i].scale[size_t(s)][q];
        if (t < 2) return double(t);
        const int n = 64 / w;
        const double u = ((x + 1024) / 16 - c) * n - .5, v = ((z + 1024) / 16 - r) * n - .5;
        const int a = int(std::floor(u)), b = int(std::floor(v));
        double sum = 0;
        for (int j = 0; j < 2; ++j) for (int e = 0; e < 2; ++e) sum += has[size_t(i)].at(t, 1 + s % P % w * n + a + e, 1 + s / P % w * n + b + j) * (e ? u - a : 1 - u + a) * (j ? v - b : 1 - v + b);
        return sum / 255;
    };
    struct Layers { double sand, yard, green; };
    // Millions of places ask for every painted piece: what of it stays the same is worked out once, with how far it can reach (the line
    // wanders by .6 of its own measure at most). Without this the ground took a minute.
    struct Far { const Painted *of; double x, z, sin_, cos_, reach2; };
    std::vector<Far> painted_far;
    for (const Painted &q : sea.places.paints)
    {
        const double a = q.heading * 3.14159265358979 / 180, reach = std::hypot(q.half_x, q.half_z) + std::max(.5, double(q.blend)) + (q.blend > 1 ? .6 * std::min(1.5, q.blend * .3) : 0) + .01;
        painted_far.push_back({&q, double(q.x), double(q.z), std::sin(a), std::cos(a), reach * reach});
    }
    auto paint_at = [&](double x, double z) {
        const int qc = std::clamp(int((x + 1024) / 16), 0, P - 1), qr = std::clamp(int((z + 1024) / 16), 0, P - 1);
        const double y = sea.height(x, z) - kWater;
        const double tilt = std::hypot(sea.height(x + 1.5, z) - sea.height(x - 1.5, z), sea.height(x, z + 1.5) - sea.height(x, z - 1.5)) / 3, steep = step(tilt, .75, 1.1);
        // The line between sand and grass is no line of one height: it wanders a little.
        const double wander = .35 * std::sin(x * .21 + 1.3 * std::sin(z * .13)) + .25 * std::sin(z * .33 + 1.7 * std::sin(x * .17));
        Layers o{(1 - step(y + wander, .9, 2.4)) * (1 - steep * step(y, -1.5, .3)), was(x, z, 'd') * step(y, .6, 1.4), was(x, z, 'g')};
        o.sand = std::max(o.sand, was(x, z, 's') * step(y, 0, 1));
        for (const Far &f : painted_far)
        {
            const double dx = x - f.x, dz = z - f.z;
            if (dx * dx + dz * dz > f.reach2) continue;
            const Painted &q = *f.of;
            const double along = std::abs(dx * f.sin_ + dz * f.cos_) - q.half_z, across = std::abs(dx * f.cos_ - dz * f.sin_) - q.half_x;
            const double off = std::hypot(std::max(0.0, along), std::max(0.0, across)) + (q.blend > 1 ? wander * std::min(1.5, q.blend * .3) : 0);
            const double t = 1 - step(off, 0, std::max(.5, q.blend));
            if (t <= 0) continue;
            if (q.kind == 'd') o.yard = std::max(o.yard, t), o.sand *= 1 - t;
            else if (q.kind == 's') o.sand = std::max(o.sand, t), o.yard *= 1 - t;
            else o.sand *= 1 - t, o.yard *= 1 - t;
        }
        o.sand *= 1 - step(-y, 5, kDeep);
        if (painted[size_t(qr) * P + size_t(qc)] != 1)
        {
            double off = raised(x, z, size_t(qr) * P + size_t(qc));
            for (const Sea::Part &v : part) if (v.small_one) off = std::min(off, double(v.shore.at(x + 1024, z + 1024)) - 40);
            o.sand *= 1 - step(off, 0, 12);
        }
        double free = 1; // a yard fades out before a patch of the beach, which has no place for it
        const double fx = (x + 1024) / 16 - qc, fz = (z + 1024) / 16 - qr;
        for (int b = -1; b <= 1; ++b)
            for (int a = -1; a <= 1; ++a)
                if (qc + a >= 0 && qr + b >= 0 && qc + a < P && qr + b < P && beach[size_t(qr + b) * P + size_t(qc + a)])
                    free = std::min(free, std::hypot(a < 0 ? fx : a > 0 ? 1 - fx : 0, b < 0 ? fz : b > 0 ? 1 - fz : 0) * 16 / 3);
        if (free < 1) { const double lost = o.yard * (1 - step(free, .05, 1)); o.yard -= lost, o.sand = std::max(o.sand, lost); }
        return o;
    };
    std::vector<std::array<int, 3>> own_tiles(size_t(P / 4) * (P / 4), {0, 0, 0}); // each 64 m: sand, yard, Iwo Jima's grass; 0 none, 1 full
    int next_tile = int(bins.size()) + 2;
    for (int br = 0; br < P / 4; ++br)
        for (int bc = 0; bc < P / 4; ++bc)
        {
            bool any = false;
            for (int r = 0; r < 4; ++r) for (int c = 0; c < 4; ++c) { const size_t at = size_t(br * 4 + r) * P + size_t(bc * 4 + c); any |= painted[at] > 0; }
            if (!any) continue;
            std::vector<uint8_t> v(size_t(Mask::kTile) * Mask::kTile * 3);
            int lo[3] = {255, 255, 255}, hi[3] = {0, 0, 0};
            for (int j = 0; j < Mask::kTile; ++j)
                for (int i = 0; i < Mask::kTile; ++i)
                {
                    const Layers l = paint_at(bc * 64 - 1024 + i - .5, br * 64 - 1024 + j - .5);
                    const double of[3] = {l.sand, l.yard, l.green};
                    for (size_t q = 0; q < 3; ++q) { const int t = int(std::lround(std::clamp(of[q], 0.0, 1.0) * 255)); v[(size_t(j) * Mask::kTile + size_t(i)) * 3 + q] = uint8_t(t), lo[q] = std::min(lo[q], t), hi[q] = std::max(hi[q], t); }
                }
            for (int q = 0; q < 2; ++q)
            {
                int &t = own_tiles[size_t(br) * (P / 4) + size_t(bc)][size_t(q)];
                if (hi[q] < 6 || lo[q] == 255) { t = lo[q] == 255; continue; }
                need(next_tile < Mask::kCols * kRows, "the small islands' masks do not fit into the picture");
                t = next_tile++;
                for (int j = 0; j < Mask::kTile; ++j) for (int i = 0; i < Mask::kTile; ++i) to.at(t, i, j) = v[(size_t(j) * Mask::kTile + size_t(i)) * 3 + size_t(q)];
            }
        }
    said.own_tiles = next_tile - int(bins.size()) - 2;
    to.write(atlas);

    put32(visual, uint32_t(mixes.size()));
    for (const Bytes &m : mixes) visual.insert(visual.end(), m.begin(), m.end());
    visual.insert(visual.end(), g[0].visual.begin() + ptrdiff_t(g[0].head - 28), g[0].visual.begin() + ptrdiff_t(g[0].head + 20));
    set32(&visual[visual.size() - 8], kRows); // the picture's rows of masks
    Bytes tiles, scales, kinds;
    for (size_t at = 0; at < from.size(); ++at)
    {
        const int k = from[at];
        const int i = k < 0 ? 0 : k / (P * P), s = k < 0 ? 0 : k % (P * P); // far from land: the first island's open sea
        if (painted[at])
        {
            // The small islands wear Wake Island's ground too, wherever their shape is from: else its edge shows round each of them.
            const int of = 0, m = beach[at] ? beach_mix[of] : land_mix[of];
            const auto &own = own_tiles[at / P / 4 * (P / 4) + at % P / 4];
            const std::string here = layers_of(of, m);
            for (size_t q = 0; q < 4; ++q)
            {
                const char what = q < here.size() ? here[q] : 0;
                put16(tiles, uint32_t(what == 's' ? own[0] : what == 'd' ? own[1] : what == 'g' ? own[2] : 0)), scales.push_back(uint8_t(what ? 4 : g[0].scale[0][q]));
            }
            kinds.push_back(uint8_t(first_mix[size_t(of)] + m));
            continue;
        }
        for (int q = 0; q < 4; ++q)
        {
            const int t = g[i].tile[s][q], w = g[i].scale[s][q];
            put16(tiles, uint32_t(t > 1 ? items.at({i, t, w}).into + 2 : t)), scales.push_back(uint8_t(w));
        }
        kinds.push_back(uint8_t(first_mix[i] + g[i].mix[s]));
    }
    for (const Bytes *b : {&tiles, &scales}) visual.insert(visual.end(), b->begin(), b->end());
    put32(visual, 128);
    visual.insert(visual.end(), kinds.begin(), kinds.end());
    visual.insert(visual.end(), g[0].visual.begin() + ptrdiff_t(g[0].head + 20 + 196608 + 4 + 16384), g[0].visual.end());

    // The materials (steps, bullets' marks): by the first island's list, which has all of them.
    std::array<std::array<uint8_t, 16>, kIslands> mean{};
    auto index_of = [&](const std::string &n) { for (size_t k = 0; k < g[0].names.size(); ++k) if (g[0].names[k] == n) return int(k); return 0; };
    for (int i = 0; i < kIslands; ++i) for (size_t k = 0; k < std::min<size_t>(16, g[i].names.size()); ++k) mean[i][k] = uint8_t(index_of(g[i].names[k]));
    std::vector<uint8_t> matter(size_t(M) * M, uint8_t(index_of("Water")));
    for (int r = 0; r < M; ++r)
        for (int c = 0; c < M; ++c)
            if (const int o = owner[size_t(r / 2) * N + c / 2]; o != 255)
                if (const int sc = c - part[o].x * 2, sr = r - part[o].z * 2, i = part[o].of; inside(sc, M) && inside(sr, M)) matter[size_t(r) * M + c] = mean[size_t(i)][g[size_t(i)].matter[size_t(sr) * M + sc]];
    if (const int sand = index_of("Sand"); sand)
        for (int r = 0; r < M; ++r)
            for (int c = 0; c < M; ++c)
                if (uint8_t &v = matter[size_t(r) * M + c]; v == index_of("Water") && h[size_t(r / 2) * N + c / 2] > uint16_t((kWater + .1) / kUnit)) v = uint8_t(sand);
    write_ground(sea.base, out, field, visual, write_matter(g[0], matter), atlas);
}

} // namespace bf::reborn::large
