// A group's physics file on the large map (large_objects.h): its members' numbers, places and turns, and the tree that finds
// them.
//
// The file: how many parts (twice), the number of the member that each part belongs to, a few tables that nothing here changes,
// and then a packed file of Havok 4.6 as the console has it. Its first shape holds one member after the other, 64 bytes each,
// with place, turn and convex shapes, and over all parts lies a tree in Havok's own small code ("MOPP"). The tree knows only
// boxes along the axes, so after a turn it is made again: smaller than the game's own, so it fits in its place.
#pragma once

#include "large_level.h"

namespace bf::reborn::large
{

struct Mopp
{
    struct Part { uint32_t key; std::array<double, 3> lo, hi; };
    struct Box { int64_t lo[3], hi[3]; };
    std::vector<Part> parts;
    std::array<double, 3> at{};
    double scale = 0;
    int cuts = 3; // the axes along which a single part is cut to its size: fewer when there is no room

    // In the finest steps: 2^24 of them over the largest side, and one byte is 2^shift.
    Box box(size_t a, size_t b) const
    {
        Box o{{INT64_MAX, INT64_MAX, INT64_MAX}, {INT64_MIN, INT64_MIN, INT64_MIN}};
        for (; a < b; ++a) for (int k = 0; k < 3; ++k)
            o.lo[k] = std::min(o.lo[k], int64_t(std::floor((parts[a].lo[k] - at[size_t(k)]) * scale))), o.hi[k] = std::max(o.hi[k], int64_t(std::ceil((parts[a].hi[k] - at[size_t(k)]) * scale)));
        return o;
    }
    static uint8_t down(int64_t v, int64_t base, int s) { return uint8_t(std::clamp<int64_t>((v - base) >> s, 0, 255)); }
    static uint8_t up(int64_t v, int64_t base, int s) { return uint8_t(std::clamp<int64_t>((v - base + (int64_t(1) << s) - 1) >> s, 0, 255)); }
    Bytes make(size_t a, size_t b, std::array<int64_t, 3> base, int s)
    {
        Bytes out;
        const Box o = box(a, b);
        if (b - a > 1 || s == 16) // closer: the same byte for a smaller step
            for (int k = 4; k >= (b - a > 3 ? 2 : 4); --k)
            {
                if (s - k < 8) continue;
                std::array<int64_t, 3> to{};
                bool fits = true;
                uint8_t step[3];
                for (int q = 0; q < 3; ++q)
                {
                    const int64_t c = std::max<int64_t>(0, (o.lo[q] - base[size_t(q)] - (int64_t(1) << (s - k))) >> s);
                    step[q] = uint8_t(c), to[size_t(q)] = base[size_t(q)] + (c << s);
                    fits &= c < 256 && o.hi[q] <= to[size_t(q)] + (int64_t(254) << (s - k));
                }
                if (!fits) continue;
                out = {uint8_t(k), step[0], step[1], step[2]};
                base = to, s -= k;
                break;
            }
        if (cuts < 3 && b - a > 8 && b - a <= 16) out.insert(out.end(), {0x27, down(o.lo[1], base[1], s), up(o.hi[1], base[1], s)}); // so a plane above asks for none of them
        if (b - a == 1)
        {
            for (int q : {0, 2, 1}) if (q == 0 ? cuts > 0 : q == 2 ? cuts > 1 : cuts > 2) out.insert(out.end(), {uint8_t(0x26 + q), down(o.lo[q], base[size_t(q)], s), up(o.hi[q], base[size_t(q)], s)});
            const uint32_t key = parts[a].key;
            out.insert(out.end(), {0x53, uint8_t(key >> 24), uint8_t(key >> 16), uint8_t(key >> 8), uint8_t(key)});
            return out;
        }
        int axis = 0;
        double most = -1;
        for (int q = 0; q < 3; ++q)
        {
            double lo = 1e30, hi = -1e30;
            for (size_t k = a; k < b; ++k) { const double m = parts[k].lo[size_t(q)] + parts[k].hi[size_t(q)]; lo = std::min(lo, m), hi = std::max(hi, m); }
            if (hi - lo > most) most = hi - lo, axis = q;
        }
        const size_t half = (a + b) / 2, ax = size_t(axis);
        std::nth_element(parts.begin() + ptrdiff_t(a), parts.begin() + ptrdiff_t(half), parts.begin() + ptrdiff_t(b), [&](const Part &x, const Part &y) {
            const double u = x.lo[ax] + x.hi[ax], v = y.lo[ax] + y.hi[ax];
            return u != v ? u < v : x.key < y.key; });
        const uint8_t first = up(box(a, half).hi[axis], base[ax], s), second = down(box(half, b).lo[axis], base[ax], s);
        const Bytes l = make(a, half, base, s), r = make(half, b, base, s);
        if (l.size() < 256) out.insert(out.end(), {uint8_t(0x10 + axis), first, second, uint8_t(l.size())});
        else
        {
            need(l.size() < 65536, "a physics file's tree is too large");
            out.insert(out.end(), {uint8_t(0x23 + axis), first, second, 0, 0, uint8_t(l.size() >> 8), uint8_t(l.size())});
        }
        out.insert(out.end(), l.begin(), l.end()), out.insert(out.end(), r.begin(), r.end());
        return out;
    }
};

// The turn of a thing's transform (its rows are its axes) as x, y, z, w.
inline std::array<double, 4> turn_of(const lvl::Tf &m)
{
    const double a = m[0], b = m[5], c = m[10], t = a + b + c;
    std::array<double, 4> q{};
    if (t > 0) { const double s = std::sqrt(t + 1) * 2; q = {(m[6] - m[9]) / s, (m[8] - m[2]) / s, (m[1] - m[4]) / s, s / 4}; }
    else if (a > b && a > c) { const double s = std::sqrt(1 + a - b - c) * 2; q = {s / 4, (m[4] + m[1]) / s, (m[8] + m[2]) / s, (m[6] - m[9]) / s}; }
    else if (b > c) { const double s = std::sqrt(1 + b - a - c) * 2; q = {(m[4] + m[1]) / s, s / 4, (m[9] + m[6]) / s, (m[8] - m[2]) / s}; }
    else { const double s = std::sqrt(1 + c - a - b) * 2; q = {(m[8] + m[2]) / s, (m[9] + m[6]) / s, s / 4, (m[1] - m[4]) / s}; }
    const double l = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (double &v : q) v /= l;
    return q;
}

// How many members were set down: each from where it was to where it is now.
inline int place_physics(Bytes &f, const std::vector<lvl::Tf> &was, const std::vector<lvl::Tf> &now, const std::function<int(int)> &number)
{
    const size_t parts = be32(&f.at(4)), members = was.size();
    need(be32(f.data()) == parts && f.size() > 8 + parts * 4, "a physics file is not as known");
    for (size_t k = 0; k < parts; ++k) set32(&f[8 + k * 4], uint32_t(number(int(be32(&f[8 + k * 4])))));
    const uint8_t magic[8] = {0x57, 0xE0, 0xE0, 0x57, 0x10, 0xC0, 0xC0, 0x10};
    const size_t pack = size_t(std::search(f.begin(), f.end(), std::begin(magic), std::end(magic)) - f.begin());
    need(pack + 64 + 144 < f.size(), "a physics file has no packed file");
    auto section = [&](int s, int w) { return size_t(be32(&f[pack + 64 + size_t(s) * 48 + 20 + size_t(w) * 4])); };
    const size_t names = pack + section(0, 0), data = pack + section(1, 0), local = data + section(1, 1), global = data + section(1, 2), kinds = data + section(1, 3), end = data + section(1, 4);
    need(local <= global && global <= kinds && kinds <= end && end <= f.size(), "a packed file is not as known");
    std::unordered_map<uint32_t, uint32_t> near_by, other;
    for (size_t k = local; k + 8 <= global; k += 8) if (be32(&f[k]) != ~0u) near_by[be32(&f[k])] = be32(&f[k + 4]);
    for (size_t k = global; k + 12 <= kinds; k += 12) if (be32(&f[k]) != ~0u) other[be32(&f[k])] = be32(&f[k + 8]);
    std::unordered_map<uint32_t, std::string> kind;
    for (size_t k = kinds; k + 12 <= end; k += 12) if (be32(&f[k]) != ~0u) kind[be32(&f[k])] = reinterpret_cast<const char *>(&f.at(names + be32(&f[k + 8])));
    uint32_t tree = ~0u;
    for (const auto &[at, n] : kind) if (n == "hkMoppBvTreeShape" && kind[other.at(at + 20)] == "hkExtendedMeshShape") tree = std::min(tree, at);
    need(tree != ~0u, "a physics file has no list of members");
    const uint32_t shape = other.at(tree + 20), code = other.at(tree + 24), list = near_by.at(shape + 88);
    auto num = [&](size_t o) { return double(bef(&f.at(data + o))); };

    Mopp m;
    for (size_t k = 0; k < members; ++k)
    {
        const size_t at = list + k * 64;
        const std::array<double, 4> old = turn_of(was[k]), q = turn_of(now[k]);
        const double x = now[k][12], y = now[k][13], z = now[k][14];
        need(std::abs(std::abs(num(at + 48) * old[0] + num(at + 52) * old[1] + num(at + 56) * old[2] + num(at + 60) * old[3]) - 1) < .01 &&
                 std::abs(num(at + 32) - was[k][12]) + std::abs(num(at + 36) - was[k][13]) + std::abs(num(at + 40) - was[k][14]) < .1, "a member's turn is not as known");
        setf(&f[data + at + 32], float(x)), setf(&f[data + at + 36], float(y)), setf(&f[data + at + 40], float(z));
        for (int w = 0; w < 4; ++w) setf(&f[data + at + 48 + size_t(w) * 4], float(q[w]));
        const double R[3][3] = {{1 - 2 * (q[1] * q[1] + q[2] * q[2]), 2 * (q[0] * q[1] - q[2] * q[3]), 2 * (q[0] * q[2] + q[1] * q[3])},
                                {2 * (q[0] * q[1] + q[2] * q[3]), 1 - 2 * (q[0] * q[0] + q[2] * q[2]), 2 * (q[1] * q[2] - q[0] * q[3])},
                                {2 * (q[0] * q[2] - q[1] * q[3]), 2 * (q[1] * q[2] + q[0] * q[3]), 1 - 2 * (q[0] * q[0] + q[1] * q[1])}};
        const uint32_t shapes = near_by.at(uint32_t(at + 16)), count = be32(&f[data + at + 20]);
        for (uint32_t j = 0; j < count; ++j)
        {
            const uint32_t v = other.at(shapes + j * 4);
            need(kind[v] == "hkConvexVerticesShape", "a member has a shape of an unknown kind");
            Mopp::Part p{uint32_t(0x80000000u | uint32_t(k) << 16 | j), {}, {}};
            const double place[3] = {x, y, z};
            for (int r = 0; r < 3; ++r)
            {
                double mid = place[r], half = num(v + 16) + .01;
                for (int w = 0; w < 3; ++w) mid += R[r][w] * num(v + 48 + size_t(w) * 4), half += std::abs(R[r][w]) * num(v + 32 + size_t(w) * 4);
                p.lo[size_t(r)] = mid - half, p.hi[size_t(r)] = mid + half;
            }
            m.parts.push_back(p);
        }
    }
    need(m.parts.size() == parts, "a physics file's parts are not as many as it says");
    std::array<double, 3> lo{1e30, 1e30, 1e30}, hi{-1e30, -1e30, -1e30};
    for (const Mopp::Part &p : m.parts) for (size_t k = 0; k < 3; ++k) lo[k] = std::min(lo[k], p.lo[k]), hi[k] = std::max(hi[k], p.hi[k]);
    m.at = lo, m.scale = 254.0 * 65536 / std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]});
    const size_t room = be32(&f[data + code + 36]), to = data + near_by.at(code + 32);
    Bytes b;
    for (m.cuts = 3; m.cuts >= 0; --m.cuts) if (b = m.make(0, m.parts.size(), {0, 0, 0}, 16); b.size() <= room) break;
    need(m.cuts >= 0, "a physics file has no room for its tree");
    std::fill_n(f.begin() + ptrdiff_t(to), room, uint8_t(0));
    std::copy(b.begin(), b.end(), f.begin() + ptrdiff_t(to));
    for (size_t k = 0; k < 3; ++k)
        setf(&f[data + code + 16 + k * 4], float(lo[k])), setf(&f[data + shape + 48 + k * 4], float((hi[k] - lo[k]) / 2)), setf(&f[data + shape + 64 + k * 4], float((hi[k] + lo[k]) / 2));
    setf(&f[data + code + 28], float(m.scale));
    return int(members);
}

} // namespace bf::reborn::large
