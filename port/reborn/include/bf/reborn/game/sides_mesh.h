// The game's models taken apart and written again (docs/r2d/sides.md): one file is one distance of a model.
//
//   u32 0, u8 instanced, u8 swapped, u8 parts, parts x (text, u32 triangles, u32 corners, u32 first index, u32 where its corners begin,
//   u8 bytes a corner, u8 kind, u8, u8, u16 n + n x u16 the pieces it has), 4 x (u32 n + n x u8 parts), u32 bytes of corners, u32 bytes
//   of indices, u32 form of the indices, corners, indices
#pragma once

#include <cmath>

#include "sides_files.h"

namespace bf::reborn::sides
{

inline float half_of(std::uint32_t h)
{
    const int e = int(h >> 10 & 31), m = int(h & 1023);
    const float v = e ? std::ldexp(1024.f + float(m), e - 25) : std::ldexp(float(m), -24);
    return h & 0x8000 ? -v : v;
}
inline std::uint32_t to_half(float v)
{
    const std::uint32_t sign = std::signbit(v) ? 0x8000 : 0;
    int e = 0;
    const float f = std::frexp(std::fabs(v), &e); // in [.5, 1)
    const long bits = e + 14 > 0 ? std::lround((f * 2 - 1) * 1024) + (long(e + 14) << 10) : std::lround(std::ldexp(std::fabs(v), 24));
    need(bits < 31744, "a model's value is too large");
    return sign | std::uint32_t(bits);
}
inline float float_at(const std::uint8_t *p) { return std::bit_cast<float>(be32(p)); }
inline void put_float(std::uint8_t *p, float v) { put32(p, std::bit_cast<std::uint32_t>(v)); }

struct Mesh
{
    struct Part
    {
        std::string name; // with its distance: "lod0|Body_body"
        std::uint8_t stride = 0, kind = 0, a = 0, b = 0;
        std::vector<std::uint16_t> pieces;
        Bytes corners;                     // stride bytes each
        std::vector<std::uint32_t> faces;  // three corners of this part each
        std::uint32_t many() const { return stride ? std::uint32_t(corners.size() / stride) : 0; }
        bool wide() const { return stride >= 36; } // places as whole floats, else as halves
        std::array<float, 3> place(std::uint32_t k) const
        {
            const std::uint8_t *v = &corners[std::size_t(k) * stride];
            return wide() ? std::array<float, 3>{float_at(v), float_at(v + 4), float_at(v + 8)} : std::array<float, 3>{half_of(be16(v)), half_of(be16(v + 2)), half_of(be16(v + 4))};
        }
        void place(std::uint32_t k, const std::array<float, 3> &p)
        {
            std::uint8_t *v = &corners[std::size_t(k) * stride];
            for (std::size_t q = 0; q < 3; ++q) wide() ? put_float(v + q * 4, p[q]) : put16(v + q * 2, to_half(p[q]));
        }
    };
    std::uint32_t head = 0, form = 0;
    std::uint8_t instanced = 0, swapped = 0;
    std::vector<Part> parts;
    std::array<Bytes, 4> groups; // numbers of parts
    Bytes rest;

    explicit Mesh(const Bytes &b)
    {
        std::size_t at = 0;
        const auto take = [&](std::size_t n) { need(at + n <= b.size(), "a model is not as known"); at += n; return b.data() + at - n; };
        struct Raw { std::uint32_t triangles, corners, first, from; };
        std::vector<Raw> raw;
        head = be32(take(4)), instanced = *take(1), swapped = *take(1);
        for (int k = *take(1); k > 0; --k)
        {
            Part p;
            for (std::uint8_t c; (c = *take(1)) != 0;) p.name += char(c);
            const std::uint8_t *r = take(20);
            raw.push_back({be32(r), be32(r + 4), be32(r + 8), be32(r + 12)});
            p.stride = r[16], p.kind = r[17], p.a = r[18], p.b = r[19];
            for (std::uint32_t n = be16(take(2)); n > 0; --n) p.pieces.push_back(std::uint16_t(be16(take(2))));
            parts.push_back(std::move(p));
        }
        for (Bytes &g : groups)
        {
            const std::uint32_t n = be32(take(4));
            const std::uint8_t *r = take(n);
            g.assign(r, r + n);
        }
        const std::uint32_t nv = be32(take(4)), nx = be32(take(4));
        form = be32(take(4));
        const std::uint8_t *v = take(nv), *x = take(nx);
        rest.assign(b.begin() + std::ptrdiff_t(at), b.end());
        std::size_t all = 0;
        for (const Raw &r : raw) all = std::max(all, (std::size_t(r.first) + std::size_t(r.triangles) * 3));
        const std::size_t size = all * 4 <= nx && form != 0 ? 4 : 2;
        need(all * size <= nx, "a model is not as known");
        index_ = size;
        for (std::size_t k = 0; k < parts.size(); ++k)
        {
            Part &p = parts[k];
            const Raw &r = raw[k];
            need(std::size_t(r.from) + std::size_t(r.corners) * p.stride <= nv, "a model is not as known");
            p.corners.assign(v + r.from, v + r.from + std::size_t(r.corners) * p.stride);
            p.faces.resize(std::size_t(r.triangles) * 3);
            for (std::size_t q = 0; q < p.faces.size(); ++q)
            {
                const std::uint8_t *i = x + (std::size_t(r.first) + q) * size;
                p.faces[q] = size == 4 ? be32(i) : be16(i);
                need(p.faces[q] < r.corners, "a model is not as known");
            }
        }
    }
    Part *find(const std::string &name)
    {
        for (Part &p : parts) if (p.name == name) return &p;
        return nullptr;
    }
    Bytes write() const
    {
        Bytes out, v, x;
        const auto add32 = [](Bytes &to, std::uint32_t n) { to.resize(to.size() + 4), put32(&to[to.size() - 4], n); };
        const auto add16 = [](Bytes &to, std::uint32_t n) { to.resize(to.size() + 2), put16(&to[to.size() - 2], n); };
        add32(out, head), out.insert(out.end(), {instanced, swapped, std::uint8_t(parts.size())});
        std::uint32_t first = 0;
        for (const Part &p : parts)
        {
            out.insert(out.end(), p.name.begin(), p.name.end()), out.push_back(0);
            need(p.stride > 0 && p.corners.size() % p.stride == 0 && p.faces.size() % 3 == 0, "a model's part is not whole");
            add32(out, std::uint32_t(p.faces.size() / 3)), add32(out, p.many()), add32(out, first), add32(out, std::uint32_t(v.size()));
            out.insert(out.end(), {p.stride, p.kind, p.a, p.b});
            add16(out, std::uint32_t(p.pieces.size()));
            for (std::uint16_t n : p.pieces) add16(out, n);
            v.insert(v.end(), p.corners.begin(), p.corners.end());
            for (std::uint32_t i : p.faces)
            {
                need(i < p.many() && (index_ == 4 || i < 65536), "a model's part names a corner that is not there");
                index_ == 4 ? add32(x, i) : add16(x, i);
            }
            first += std::uint32_t(p.faces.size());
        }
        for (const Bytes &g : groups) add32(out, std::uint32_t(g.size())), out.insert(out.end(), g.begin(), g.end());
        add32(out, std::uint32_t(v.size())), add32(out, std::uint32_t(x.size())), add32(out, form);
        out.insert(out.end(), v.begin(), v.end()), out.insert(out.end(), x.begin(), x.end()), out.insert(out.end(), rest.begin(), rest.end());
        return out;
    }

  private:
    std::size_t index_ = 2;
};

} // namespace bf::reborn::sides
