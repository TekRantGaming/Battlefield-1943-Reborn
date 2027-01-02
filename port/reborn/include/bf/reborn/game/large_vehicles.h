// New ways to get about on the large map (docs/r2d/large-map.md): a rowing boat to steer, a bomber of each side to fly
// and an aircraft carrier to drive. A trial.
//
// A vehicle of the game is data alone: a partition with its parts, seats, engine, floats, wings and cameras, a model and a
// physics file. So a new one is a copy of one that is there, with another model: the two boats are made from the landing craft,
// the bombers from the Corsair. The models are the game's own, and each is read from the player's files on the player's PC.
// The rowing boat and the carrier are scenery there, whose physics file has a body that never moves: they get the landing
// craft's with their own surface in it and a plain hull that floats. Their models are of a kind that no vehicle can draw (the
// game stops). So such a boat has the model that the game made for its air raid, a cube of ten centimetres, and the real one
// is a gas bottle that shows a boat, which carried_models.cpp keeps where the boat is.
#pragma once

#include <optional>

#include "large_models.h"
#include "large_physics.h"

namespace bf::reborn::large
{

using Point = std::array<double, 3>;

// A packed file of Havok 4.6 as the console has it, taken apart: its data, and its three lists of what points where.
struct Packed
{
    Bytes file;
    size_t pack = 0;
    Bytes data;
    std::vector<std::array<uint32_t, 2>> local;  // from, to
    std::vector<std::array<uint32_t, 3>> global; // from, section, to
    std::vector<std::array<uint32_t, 3>> kinds;  // object, section, its name's place

    explicit Packed(const Bytes &f) : file(f)
    {
        const uint8_t magic[8] = {0x57, 0xE0, 0xE0, 0x57, 0x10, 0xC0, 0xC0, 0x10};
        pack = size_t(std::search(f.begin(), f.end(), std::begin(magic), std::end(magic)) - f.begin());
        need(pack + 64 + 144 < f.size(), "a vehicle's physics file has no packed file");
        const size_t at = pack + in(1, 0);
        need(at + in(1, 4) <= f.size() && in(1, 1) <= in(1, 2) && in(1, 2) <= in(1, 3) && in(1, 3) <= in(1, 4), "a vehicle's packed file is not as known");
        data.assign(f.begin() + ptrdiff_t(at), f.begin() + ptrdiff_t(at + in(1, 1)));
        for (size_t k = at + in(1, 1); k + 8 <= at + in(1, 2); k += 8) if (be32(&f[k]) != ~0u) local.push_back({be32(&f[k]), be32(&f[k + 4])});
        for (size_t k = at + in(1, 2); k + 12 <= at + in(1, 3); k += 12) if (be32(&f[k]) != ~0u) global.push_back({be32(&f[k]), be32(&f[k + 4]), be32(&f[k + 8])});
        for (size_t k = at + in(1, 3); k + 12 <= at + in(1, 4); k += 12) if (be32(&f[k]) != ~0u) kinds.push_back({be32(&f[k]), be32(&f[k + 4]), be32(&f[k + 8])});
    }
    size_t in(int section, int word) const { return size_t(be32(&file[pack + 64 + size_t(section) * 48 + 20 + size_t(word) * 4])); }
    std::string name(size_t at) const { return reinterpret_cast<const char *>(&file.at(pack + in(0, 0) + at)); }
    std::vector<uint32_t> of(const std::string &kind) const
    {
        std::vector<uint32_t> out;
        for (const auto &k : kinds) if (name(k[2]) == kind) out.push_back(k[0]);
        std::sort(out.begin(), out.end());
        return out;
    }
    uint32_t to(uint32_t from) const
    {
        for (const auto &g : global) if (g[0] == from) return g[2];
        for (const auto &l : local) if (l[0] == from) return l[1];
        throw std::runtime_error("a vehicle's physics file is not as known");
    }
    void point(uint32_t from, uint32_t at)
    {
        for (auto &g : global) if (g[0] == from) { g[2] = at; return; }
        throw std::runtime_error("a vehicle's physics file is not as known");
    }
    uint32_t name_of(const std::string &kind) const // the place of a class's name in this file's list
    {
        for (size_t k = in(0, 0), end = in(0, 0) + in(0, 1); k + 5 < end;)
        {
            const char *s = reinterpret_cast<const char *>(&file[pack + k + 5]);
            if (kind == s) return uint32_t(k + 5 - in(0, 0));
            k += 5 + std::strlen(s) + 1;
        }
        throw std::runtime_error("a vehicle's physics file does not know a " + kind);
    }
    // Another file's objects between two places, put behind these: how far they moved.
    uint32_t take(const Packed &from, uint32_t a, uint32_t b)
    {
        data.resize((data.size() + 15) & ~size_t(15));
        const uint32_t by = uint32_t(data.size()) - a;
        data.insert(data.end(), from.data.begin() + a, from.data.begin() + b);
        auto inside = [&](uint32_t v) { return v >= a && v < b; };
        for (const auto &l : from.local) if (inside(l[0])) need(inside(l[1]), "a vehicle's physics points outside"), local.push_back({l[0] + by, l[1] + by});
        for (const auto &g : from.global) if (inside(g[0])) need(inside(g[2]), "a vehicle's physics points outside"), global.push_back({g[0] + by, g[1], g[2] + by});
        for (const auto &k : from.kinds) if (inside(k[0])) kinds.push_back({k[0] + by, k[1], name_of(from.name(k[2]))});
        return by;
    }
    // The packed file again, behind `head`.
    Bytes write(const Bytes &head)
    {
        std::sort(local.begin(), local.end()), std::sort(global.begin(), global.end()), std::sort(kinds.begin(), kinds.end());
        Bytes d = data;
        const auto even = [&] { while (d.size() & 15) d.push_back(0xFF); };
        while (d.size() & 15) d.push_back(0);
        uint32_t places[6];
        places[0] = uint32_t(d.size());
        for (const auto &l : local) for (uint32_t v : l) put32(d, v);
        even(), places[1] = uint32_t(d.size());
        for (const auto &g : global) for (uint32_t v : g) put32(d, v);
        even(), places[2] = uint32_t(d.size());
        for (const auto &k : kinds) for (uint32_t v : k) put32(d, v);
        even(), places[3] = places[4] = places[5] = uint32_t(d.size());
        Bytes out = head;
        out.insert(out.end(), file.begin() + ptrdiff_t(pack), file.begin() + ptrdiff_t(pack + in(1, 0)));
        uint8_t *sections = out.data() + head.size() + 64;
        for (int w = 0; w < 6; ++w) set32(sections + 48 + 24 + w * 4, places[w]);
        set32(sections + 96 + 20, uint32_t(in(1, 0)) + places[5]);
        out.insert(out.end(), d.begin(), d.end());
        return out;
    }
};

// A plain hull: a box whose floor may be smaller than its deck. Its corners and its six sides.
struct Hull
{
    double x, back, front, top;                      // half as wide as, and from where to where, the deck; its height
    double floor_x, floor_back, floor_front, bottom; // the same of the floor
};

// The convex shape at `at` becomes the hull.
inline void write_hull(Packed &p, uint32_t at, const Hull &h)
{
    constexpr double r = .05; // the shape's skin
    std::array<Point, 8> v{{{-h.x + r, h.top - r, h.back + r}, {h.x - r, h.top - r, h.back + r}, {h.x - r, h.top - r, h.front - r}, {-h.x + r, h.top - r, h.front - r},
                            {-h.floor_x + r, h.bottom + r, h.floor_back + r}, {h.floor_x - r, h.bottom + r, h.floor_back + r}, {h.floor_x - r, h.bottom + r, h.floor_front - r}, {-h.floor_x + r, h.bottom + r, h.floor_front - r}}};
    uint8_t *s = &p.data.at(at), *corners = &p.data.at(p.to(at + 64)), *sides = &p.data.at(p.to(at + 80));
    need(be32(s + 68) >= 2 && be32(s + 84) >= 6, "a vehicle's hull is not as known");
    Point lo = v[0], hi = v[0], mid{};
    for (size_t k = 0; k < 8; ++k)
        for (size_t q = 0; q < 3; ++q)
        {
            lo[q] = std::min(lo[q], v[k][q]), hi[q] = std::max(hi[q], v[k][q]), mid[q] += v[k][q] / 8;
            setf(corners + (k / 4) * 48 + q * 16 + (k & 3) * 4, float(v[k][q]));
        }
    const int face[6][3] = {{0, 1, 2}, {4, 5, 6}, {0, 1, 5}, {3, 2, 6}, {0, 3, 7}, {1, 2, 6}};
    for (size_t k = 0; k < 6; ++k)
    {
        const Point &a = v[size_t(face[k][0])], &b = v[size_t(face[k][1])], &c = v[size_t(face[k][2])];
        const Point u{b[0] - a[0], b[1] - a[1], b[2] - a[2]}, w{c[0] - a[0], c[1] - a[1], c[2] - a[2]};
        Point n{u[1] * w[2] - u[2] * w[1], u[2] * w[0] - u[0] * w[2], u[0] * w[1] - u[1] * w[0]};
        const double l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]), out = n[0] * (a[0] - mid[0]) + n[1] * (a[1] - mid[1]) + n[2] * (a[2] - mid[2]);
        for (double &q : n) q /= out < 0 ? -l : l;
        for (size_t q = 0; q < 3; ++q) setf(sides + k * 16 + q * 4, float(n[q]));
        setf(sides + k * 16 + 12, float(-(n[0] * a[0] + n[1] * a[1] + n[2] * a[2]) - r));
    }
    for (size_t q = 0; q < 3; ++q) setf(s + 32 + q * 4, float((hi[q] - lo[q]) / 2)), setf(s + 48 + q * 4, float((hi[q] + lo[q]) / 2));
    set32(s + 68, 2), set32(s + 72, 0xC0000002u), set32(s + 76, 8), set32(s + 84, 6), set32(s + 88, 0xC0000006u);
}

// The body that moves: where its middle is, how far it reaches and how hard it is to turn, for a mass of one as the game has it.
inline void write_body(Packed &p, uint32_t body, const Hull &h)
{
    uint8_t *b = &p.data.at(body);
    const Point size{2 * h.x, h.top - h.bottom, h.front - h.back}, mid{0, (h.top + h.bottom) / 2, (h.front + h.back) / 2};
    for (size_t w : {size_t(0xF0), size_t(0x100), size_t(0x130)}) for (size_t q = 0; q < 3; ++q) setf(b + w + q * 4, float(mid[q]));
    setf(b + 0x150, float(std::sqrt(size[0] * size[0] + size[1] * size[1] + size[2] * size[2]) / 2));
    for (size_t q = 0; q < 3; ++q) setf(b + 0x170 + q * 4, float(12 / (size[(q + 1) % 3] * size[(q + 1) % 3] + size[(q + 2) % 3] * size[(q + 2) % 3])));
}

// Over a list of one thing: the tree that finds it.
inline void write_tree(Packed &p, uint32_t code, const Point &lo, const Point &hi)
{
    Mopp m;
    m.parts.push_back({0, lo, hi});
    m.at = lo, m.scale = 254.0 * 65536 / std::max({hi[0] - lo[0], hi[1] - lo[1], hi[2] - lo[2]});
    const Bytes b = m.make(0, 1, {0, 0, 0}, 16);
    const uint32_t to = p.to(code + 32), room = be32(&p.data.at(code + 36));
    need(b.size() <= room, "a vehicle's physics file has no room for its tree");
    std::fill_n(p.data.begin() + to, room, uint8_t(0)), std::copy(b.begin(), b.end(), p.data.begin() + to);
    for (size_t q = 0; q < 3; ++q) setf(&p.data[code + 16 + q * 4], float(lo[q]));
    setf(&p.data[code + 28], float(m.scale));
}
inline void write_list(Packed &p, uint32_t list, const Point &lo, const Point &hi) // of one shape
{
    set32(&p.data.at(list + 28), 1), set32(&p.data[list + 32], 0xC0000001u);
    for (size_t q = 0; q < 3; ++q) setf(&p.data[list + 48 + q * 4], float((hi[q] - lo[q]) / 2)), setf(&p.data[list + 64 + q * 4], float((hi[q] + lo[q]) / 2));
}

// The Mitchell's two tail guns are drawn on its hull, below the little window. They become a piece of their own, which turns
// with the gunner's aim (TekRantGaming, 30 December 2026). The piece looks along z from where the two barrels leave the window.
inline constexpr const char *kTailGuns = "Main7";
inline constexpr uint8_t kTailPiece = uint8_t(kFirstLeg + kLegs);
inline constexpr Point kTailWindow{0, -.225, -7.95};  // where the guns turn
inline constexpr double kTailApart = .138;            // from the middle to each barrel
inline constexpr std::array<double, 2> kTailEye{.35, .3}; // the gunner's eye over the guns: outside the glass also when it looks up, the flashes under its crosshair
inline constexpr float kTailBox[6] = {-.3f, -.3f, -.2f, .3f, .3f, 1};

// One distance of the Mitchell, behind bomber_model.
inline Bytes with_tail_guns(Bytes data)
{
    Model m(std::move(data));
    constexpr double root = -7.984, tilt = .267; // where the barrels leave the hull, and how far they hang, in radians
    for (Model::Part &p : m.parts)
    {
        const size_t piece = Model::piece_at(p, false);
        std::unordered_set<uint32_t> barrels;
        auto place = [&](uint32_t k) { const uint8_t *v = m.corner(p, k); return Point{of_half(v), of_half(v + 2), of_half(v + 4)}; };
        for (uint32_t t = 0; t < p.triangles; ++t)
        {
            bool tip = false, slim = true;
            for (uint32_t q = 0; q < 3; ++q)
            {
                const uint32_t k = m.index(p, t * 3 + q);
                const Point a = place(k);
                slim = slim && m.corner(p, k)[piece] == kBody && std::abs(std::abs(a[0]) - kTailApart) < .05 && a[2] < root + .02, tip = tip || a[2] < -8.4;
            }
            if (slim && tip) for (uint32_t q = 0; q < 3; ++q) barrels.insert(m.index(p, t * 3 + q));
        }
        for (uint32_t k : barrels)
        {
            uint8_t *v = m.corner(p, k);
            const Point a = place(k);
            const double y = a[1] - kTailWindow[1], z = root - a[2];
            set_half(v, -a[0]), set_half(v + 2, y * std::cos(tilt) + z * std::sin(tilt)), set_half(v + 4, z * std::cos(tilt) - y * std::sin(tilt) + kTailWindow[2] - root);
            std::fill_n(v + piece, 4, kTailPiece);
        }
    }
    for (auto p = m.parts.rbegin(); p != m.parts.rend(); ++p)
    {
        const size_t many = p->head + 19;
        need(m.file[many] == kTailPiece && be16(&m.file[many + 1]) == kTailPiece, "a bomber's pieces are not as known");
        m.file[many] = kTailPiece + 1, set16(&m.file[many + 1], kTailPiece + 1);
        const uint8_t more[2] = {0, kTailPiece};
        m.file.insert(m.file.begin() + ptrdiff_t(many + 3 + kTailPiece * 2), std::begin(more), std::end(more));
    }
    return std::move(m.file);
}

// The list of the Mitchell's pieces, behind bomber_pieces: what is said of the last leg is said of the guns too.
inline Bytes with_tail_piece(Bytes b)
{
    size_t at = 0;
    for (int distance = 0; distance < 4; ++distance)
    {
        const std::string head = "lod" + std::to_string(distance) + "|", last = head + kLegNames[kLegs - 1];
        const auto first = std::search(b.begin() + ptrdiff_t(at), b.end(), head.begin(), head.end());
        const auto leg = std::search(first, b.end(), last.begin(), last.end());
        need(leg != b.end() && first - b.begin() > 8 && be32(&*(first - 8)) == kTailPiece, "a bomber's pieces are not as known");
        set32(&*(first - 8), kTailPiece + 1);
        const size_t from = size_t(leg - b.begin()) - 4, size = 4 + last.size() + 1 + 24 + 36 + 12;
        need(from + size < b.size(), "a bomber's pieces are not as known");
        Bytes more(b.begin() + ptrdiff_t(from), b.begin() + ptrdiff_t(from + size));
        set32(more.data(), piece_number(kTailGuns)), std::copy(kTailGuns, kTailGuns + std::strlen(kTailGuns), &more[4 + head.size()]);
        for (size_t k = 0; k < 6; ++k) setf(&more[4 + last.size() + 1 + k * 4], kTailBox[k]);
        b.insert(b.begin() + ptrdiff_t(from + size), more.begin(), more.end());
        at = from + 2 * size;
        for (; at + 24 <= b.size() && be32(&b[at]) == 0 && be32(&b[at + 4]) == (1u << kTailPiece) - 1; at += 24) set32(&b[at + 4], (2u << kTailPiece) - 1);
    }
    return b;
}

// A piece of a model that moves: its name, where it turns and a box round it.
struct Moving
{
    const char *name;
    Point joint;
    const float *box;
};

// How a physics file begins: how many parts (twice), their names, where each turns, their boxes, and what they are made of.
struct Head
{
    uint32_t name = 0;
    Point lo{}, hi{};
    Bytes rest;
    Head(const Bytes &f, size_t pack)
    {
        const size_t n = be32(f.data());
        need(n > 0 && n < 64 && be32(&f.at(4)) == n, "a vehicle's physics file begins otherwise");
        name = be32(&f.at(8));
        size_t at = 8 + n * 4;
        const size_t turns = size_t(f.at(at)) << 8 | f.at(at + 1);
        at += 2 + turns * 12;
        const size_t boxes = size_t(f.at(at)) << 8 | f.at(at + 1);
        at += 2;
        need(boxes == n && at + n * 24 <= pack, "a vehicle's physics file begins otherwise");
        for (size_t q = 0; q < 3; ++q) lo[q] = bef(&f[at + q * 4]), hi[q] = bef(&f[at + 12 + q * 4]);
        rest.assign(f.begin() + ptrdiff_t(at + n * 24), f.begin() + ptrdiff_t(pack));
    }
    Bytes of_one(uint32_t called = 0) const // the first part alone, under its own or another name
    {
        Bytes b;
        put32(b, 1), put32(b, 1), put32(b, called ? called : name), put32(b, 1); // (no place to turn, one box)
        for (double v : lo) b.resize(b.size() + 4), setf(&b[b.size() - 4], float(v));
        for (double v : hi) b.resize(b.size() + 4), setf(&b[b.size() - 4], float(v));
        b.insert(b.end(), rest.begin(), rest.end());
        return b;
    }
    // The first part and those of a bomber that move: a part of the model that is not named here is not drawn.
    Bytes with_moving(const std::vector<Moving> &moving) const
    {
        const uint32_t n = uint32_t(1 + moving.size());
        Bytes b;
        auto number = [&](double v) { b.resize(b.size() + 4), setf(&b[b.size() - 4], float(v)); };
        put32(b, n), put32(b, n), put32(b, name);
        for (const Moving &m : moving) put32(b, piece_number(m.name));
        b.push_back(0), b.push_back(uint8_t(n));
        for (int q = 0; q < 3; ++q) number(0);
        for (const Moving &m : moving) for (double v : m.joint) number(v);
        b.push_back(0), b.push_back(uint8_t(n));
        for (double v : lo) number(v);
        for (double v : hi) number(v);
        for (const Moving &m : moving) for (int k = 0; k < 6; ++k) number(m.box[k]);
        b.insert(b.end(), rest.begin(), rest.end());
        return b;
    }
};

// The rowing boat's model lies along x. A vehicle goes along z, so its surface is turned a quarter: x to z, z to minus x.
inline void turn_surface(Packed &p, uint32_t from, uint32_t to, std::array<double, 3> &lo, std::array<double, 3> &hi)
{
    auto turn = [&](uint32_t at) {
        const float x = bef(&p.data[at]), z = bef(&p.data[at + 8]);
        setf(&p.data[at], -z), setf(&p.data[at + 8], x);
    };
    // The shape's box: half its size with a hundredth more, then its middle.
    uint32_t box = 0;
    for (uint32_t at = from; !box && at + 32 <= to; at += 4)
    {
        bool it = true;
        for (uint32_t k = 0; k < 3; ++k) it = it && std::abs(bef(&p.data[at + k * 4]) - (hi[k] - lo[k]) / 2) < .03 && std::abs(bef(&p.data[at + 16 + k * 4]) - (hi[k] + lo[k]) / 2) < .03;
        if (it) box = at;
    }
    need(box != 0, "a boat's surface is not as known");
    turn(box), setf(&p.data[box], -bef(&p.data[box])), turn(box + 16);
    size_t turned = 0;
    for (const uint32_t part : p.of("hkStorageExtendedMeshShapeMeshSubpartStorage"))
    {
        if (part < from || part >= to) continue;
        const uint32_t points = p.to(part + 8), many = be32(&p.data[part + 12]);
        need(points >= from && points + many * 16 <= to && many < 100000, "a boat's surface is not as known");
        for (uint32_t k = 0; k < many; ++k) turn(points + k * 16), ++turned;
    }
    need(turned > 0, "a boat's surface is not as known");
    const auto a = lo, b = hi;
    lo[0] = -b[2], hi[0] = -a[2], lo[2] = a[0], hi[2] = b[0];
}

// The landing craft's physics with the surface of a piece of scenery and a hull of its own.
inline Bytes boat_physics(const Bytes &craft, const Bytes &scenery, const Hull &hull, uint32_t called, bool turned)
{
    Packed p(craft);
    const Packed s(scenery);
    Head head(scenery, s.pack);
    const std::vector<uint32_t> bodies = p.of("hkRigidBody"), theirs = s.of("hkRigidBody"), lists = p.of("hkListShape"), hulls = p.of("hkConvexVerticesShape");
    need(bodies.size() == 2 && theirs.size() == 2 && lists.size() == 1 && hulls.size() == 1, "a boat's physics file is not as known");
    const uint32_t tree = p.to(bodies[0] + 16), list = p.to(tree + 20), code = p.to(tree + 24), first = s.to(theirs[0] + 16);
    need(list == lists[0] && first < theirs[1], "a boat's physics file is not as known");
    const uint32_t surface = first + p.take(s, first, theirs[1]);
    p.point(p.to(list + 24), surface);
    if (turned) turn_surface(p, surface, surface + (theirs[1] - first), head.lo, head.hi);
    write_list(p, list, head.lo, head.hi), write_tree(p, code, head.lo, head.hi);
    setf(&p.data[bodies[0] + 0x150], bef(&s.data[theirs[0] + 0x150]));
    const std::vector<uint32_t> made_of = s.of("HavokMaterials"), roots = p.of("hkRootLevelContainer");
    need(made_of.size() == 1 && roots.size() == 1, "a boat's physics file is not as known");
    p.point(roots[0] + 0x28, made_of[0] + p.take(s, made_of[0], uint32_t(s.data.size())));
    write_hull(p, hulls[0], hull), write_body(p, bodies[1], hull);
    return p.write(head.of_one(called));
}

// The bomber's physics is a formation of three: here the first one alone, round its own middle.
// Its legs and guns are parts too, but nothing touches them: the tree, by which the game finds what is touched, knows the first alone.
// The wheels that carry the plane are the vehicle's own.
inline Bytes bomber_physics(const Bytes &formation, const Hull &hull, const std::vector<Moving> &moving)
{
    Packed p(formation);
    const Head head(formation, p.pack);
    const std::vector<uint32_t> bodies = p.of("hkRigidBody"), hulls = p.of("hkConvexVerticesShape");
    need(bodies.size() == 2 && hulls.size() == 3, "the bomber's physics file is not as known");
    const uint32_t tree = p.to(bodies[0] + 16), list = p.to(tree + 20), code = p.to(tree + 24);
    write_list(p, list, head.lo, head.hi), write_tree(p, code, head.lo, head.hi);
    write_hull(p, hulls[0], hull), write_body(p, bodies[1], hull);
    p.point(bodies[1] + 16, hulls[0]);
    // The list has room for three. A longer one goes behind all else: the plane, and for the parts that move the other two planes'
    // shapes and copies of the last one. Each says which part it is, and a part without a shape of its own is not drawn either.
    const auto here = [&](auto &all, uint32_t at) -> auto & {
        const auto i = std::find_if(all.begin(), all.end(), [&](const auto &x) { return x[0] == at; });
        need(i != all.end(), "the bomber's physics file is not as known");
        return *i;
    };
    constexpr uint32_t kTree = 48; // how large such a shape is
    const uint32_t many = uint32_t(moving.size()), old = p.to(list + 24), fresh = uint32_t((p.data.size() + 15) & ~size_t(15)), copies = fresh + (1 + many) * 16, last = p.to(old + 32);
    need(many >= 2 && be32(&p.data[last + 8]) == 2, "the bomber's physics file is not as known");
    p.data.resize(copies + (many - 2) * kTree);
    const size_t locals = p.local.size(), globals = p.global.size();
    for (uint32_t part = 3, copy = copies; part <= many; ++part, copy += kTree)
    {
        std::copy_n(p.data.begin() + last, kTree, p.data.begin() + copy);
        set32(&p.data[copy + 8], part);
        const auto kind = here(p.kinds, last);
        p.kinds.push_back({copy, kind[1], kind[2]});
        for (size_t k = 0; k < locals; ++k) if (const auto l = p.local[k]; l[0] >= last && l[0] < last + kTree) p.local.push_back({l[0] - last + copy, l[1]});
        for (size_t k = 0; k < globals; ++k) if (const auto g = p.global[k]; g[0] >= last && g[0] < last + kTree) p.global.push_back({g[0] - last + copy, g[1], g[2]});
    }
    for (uint32_t k = 0; k <= many; ++k)
    {
        const uint32_t from = old + std::min(k, 2u) * 16;
        std::copy_n(p.data.begin() + from, 16, p.data.begin() + fresh + k * 16);
        const auto was = here(p.global, from);
        p.global.push_back({fresh + k * 16, was[1], k < 3 ? was[2] : copies + (k - 3) * kTree});
    }
    here(p.local, list + 24)[1] = fresh;
    set32(&p.data.at(list + 28), 1 + many), set32(&p.data[list + 32], 0xC0000000u | (1 + many));
    return p.write(head.with_moving(moving));
}

// A copy of a vehicle's partition to change, with ids of its own at the end.
struct Copy
{
    lvl::Partition p;
    std::unordered_set<std::string> pieces; // of the model that it gets: a propeller may name these
    explicit Copy(const Bytes &from) { need(p.Load(from), "a vehicle could not be read"); }
    Node &at(const char *id)
    {
        Node *n = p.FindPrefix(id);
        need(n != nullptr, "a vehicle's part is missing");
        return *n;
    }
    Node &of(const char *type)
    {
        const auto v = p.OfType(type);
        need(v.size() == 1, "a vehicle is not as known");
        return *v[0];
    }
    static void place(Node &n, double x, double y, double z)
    {
        lvl::Tf m = lvl::GetTf(n);
        Node *f = lvl::Field(n, "Transform");
        need(f && f->bytes.size() == 64, "a vehicle's part has no place");
        const double v[3] = {x, y, z};
        for (size_t q = 0; q < 3; ++q) setf(&f->bytes[48 + q * 4], float(v[q]));
        (void)m;
    }
    static void three(Node &n, const char *field, double x, double y, double z)
    {
        Node *f = lvl::Field(n, field);
        need(f && f->bytes.size() >= 12, "a vehicle's value is missing");
        setf(&f->bytes[0], float(x)), setf(&f->bytes[4], float(y)), setf(&f->bytes[8], float(z));
    }
    void number(const char *id, const char *field, double v)
    {
        Node &n = at(id);
        need(lvl::Field(n, field) != nullptr, "a vehicle's value is missing");
        lvl::SetFloat(n, field, float(v));
    }
    void parts(const char *id, const std::function<bool(const std::string &)> &keep) // which parts of a part stay
    {
        Node *f = lvl::Field(at(id), "Components");
        need(f != nullptr, "a vehicle's part has no parts");
        std::erase_if(f->children, [&](const Node &n) { return !keep(lvl::Lower(lvl::AttrOr(n, "ref")).substr(0, 8)); });
    }
    // A part of another vehicle with all that belongs to it, as the last part of `id`, or where the part `instead` was.
    // Pieces of the other's model are none of this one's: a part whose piece is not found writes over other memory.
    void graft(const char *id, const Bytes &from, const char *what, const char *instead = nullptr)
    {
        Copy other(from);
        const std::string first = lvl::IdOf(other.at(what));
        std::unordered_set<std::string> had;
        std::vector<std::string> todo{first};
        std::function<void(const Node &)> follow = [&](const Node &n) {
            if (const std::string *r = n.Attr("ref"); r && *r != "null" && !r->empty() && r->find('/') == std::string::npos) todo.push_back(lvl::Lower(*r));
            for (const Node &c : n.children) follow(c);
        };
        while (!todo.empty())
        {
            const std::string next = todo.back();
            todo.pop_back();
            Node *n = had.insert(next).second ? other.p.Get(next) : nullptr;
            if (!n) continue;
            if (Node *states = lvl::Field(*n, "HealthStates")) states->children.clear();
            follow(*n);
            need(p.Get(next) == nullptr, "a vehicle has that part already");
            p.Add(*n, false);
        }
        Node *parts = lvl::Field(at(id), "Components");
        need(parts != nullptr, "a vehicle's part has no parts");
        if (!instead) { parts->children.push_back(lvl::Item(first)); return; }
        for (Node &n : parts->children)
            if (lvl::Lower(lvl::AttrOr(n, "ref")).rfind(instead, 0) == 0) { lvl::SetAttr(n, "ref", first); return; }
        throw std::runtime_error("a vehicle's part is missing");
    }
    static void turn_about(Node &n) // to look the other way
    {
        Node *f = lvl::Field(n, "Transform");
        need(f && f->bytes.size() == 64, "a vehicle's part has no place");
        for (size_t row : {0u, 2u})
            for (size_t q = 0; q < 3; ++q) setf(&f->bytes[row * 16 + q * 4], -bef(&f->bytes[row * 16 + q * 4]));
    }
    // Everything that the vehicle still reaches (or `all` there is), under new ids. The name is the path without .dbx; back comes what a spawn refers to.
    std::string finish(const std::string &name, lvl::OutEntry &out, const char *kind = "VehicleAsset", bool all = false)
    {
        Node &asset = of(kind);
        // A propeller of the old model is none of the new one: a part whose piece is not found writes over other memory.
        std::function<void(Node &)> bare = [&](Node &n) {
            if (const std::string *k = n.Attr("name"); k && *k == "MeshName" && !pieces.count(n.text)) n.text.clear();
            for (Node &c : n.children) bare(c);
        };
        for (Node *n : p.OfType("RotorComponentData")) bare(*n);
        lvl::SetText(asset, "Name", name);
        std::unordered_set<std::string> used;
        std::vector<std::string> todo{lvl::IdOf(asset)};
        std::function<void(const Node &)> follow = [&](const Node &n) {
            if (const std::string *r = n.Attr("ref"); r && *r != "null" && !r->empty() && r->find('/') == std::string::npos) todo.push_back(lvl::Lower(*r));
            for (const Node &c : n.children) follow(c);
        };
        while (!todo.empty())
        {
            const std::string id = todo.back();
            todo.pop_back();
            if (!used.insert(id).second) continue;
            if (const Node *n = p.Get(id)) follow(*n);
        }
        if (!all) std::erase_if(p.part->children, [&](const Node &n) { return n.tag == "instance" && !used.count(lvl::IdOf(n)); });
        const std::string mine = lvl::Lower(name);
        auto fresh = [&](const std::string &id) { return lvl::Guid(mine, lvl::Lower(id)); };
        std::function<void(Node &)> change = [&](Node &n) {
            if (const std::string *r = n.Attr("ref"); r && *r != "null" && !r->empty() && r->find('/') == std::string::npos) lvl::SetAttr(n, "ref", lvl::Lower(fresh(*r)));
            for (Node &c : n.children) change(c);
        };
        std::string back;
        for (Node &n : p.part->children)
        {
            const bool it = lvl::AttrOr(n, "type").find(kind) != std::string::npos;
            if (n.tag == "instance") lvl::SetAttr(n, "guid", lvl::Upper(fresh(lvl::AttrOr(n, "guid"))));
            if (it) back = mine + "/" + lvl::IdOf(n);
            change(n);
        }
        lvl::SetAttr(*p.part, "guid", lvl::Upper(fresh(lvl::AttrOr(*p.part, "guid"))));
        lvl::SetAttr(*p.part, "primaryInstance", lvl::Upper(fresh(lvl::AttrOr(*p.part, "primaryInstance"))));
        out = {mine + ".dbx", "<non-resource>", lvl::WriteDbx(p.roots)};
        return back;
    }
};

// A physics file of its own: the original's list entry under a new name and id. Back comes the reference to it.
inline std::string own_physics(const Bytes &list, const std::string &name, Bytes data, std::vector<lvl::OutEntry> &out)
{
    lvl::Partition p;
    need(p.Load(list) && p.part->children.size() == 1, "a vehicle's physics entry is not as known");
    Node &n = p.part->children[0];
    const std::string mine = lvl::Lower(name), id = lvl::Guid(mine, "asset");
    lvl::SetText(n, "Name", name);
    if (lvl::AttrOr(n, "id") != "") lvl::SetAttr(n, "id", name.substr(name.rfind('/') + 1));
    Node *materials = lvl::Field(n, "PartMaterialDatas");
    if (materials && materials->children.size() > 1) materials->children.resize(1);
    lvl::SetAttr(n, "guid", lvl::Upper(id));
    lvl::SetAttr(*p.part, "primaryInstance", lvl::Upper(id)), lvl::SetAttr(*p.part, "guid", lvl::Upper(lvl::Guid(mine, "part")));
    out.push_back({mine + ".dbx", "<non-resource>", lvl::WriteDbx(p.roots)});
    out.push_back({name + ".res", "HavokPhysicsData", std::move(data)});
    return mine + "/" + lvl::Lower(id);
}

struct NewVehicles
{
    std::array<std::string, 2> rowing_boat, carrier; // what a spawn refers to, and the model that is carried
    std::array<std::string, 2> bomber; // the USMC's and Japan's
    std::vector<lvl::OutEntry> files;
    std::vector<std::array<std::string, 2>> models; // whose shaders (large_models.h), and the new name
};

inline constexpr double kBombsWait = 30; // seconds until the bomber has its bombs again: five times two, side by side
inline constexpr double kBombsApart = 4;  // metres from the middle to each, as the air raid has them

inline NewVehicles make_vehicles(const lvl::Archive &wake, const lvl::Archive &iwo, const lvl::Archive &common)
{
    NewVehicles out;
    auto bytes = [](const lvl::Archive &a, const std::string &n) { Bytes b = a.Bytes(n); need(!b.empty(), "a vehicle's file is missing"); return b; };
    const std::string beach = "objects/vehicles/beach/", mine = "Objects/Vehicles/Large/";
    const std::string craft = beach + "lcvp-landingcraft/";
    const Bytes craft_data = bytes(wake, craft + "lcvp-landingcraft.dbx"), craft_physics = bytes(wake, craft + "gen_landingcraft_havok.res");

    // The cube, and what its part is called in a physics file.
    const std::string raid = beach + "bombingraid_prototype/airraiddummy_";
    std::string cube;
    {
        lvl::Partition p;
        need(p.Load(bytes(wake, raid + "mesh.dbx")), "the air raid's model could not be read");
        cube = raid + "mesh/" + lvl::Lower(lvl::AttrOr(*p.part, "primaryInstance"));
    }
    const Bytes of_cube = bytes(wake, raid + "havok.res");
    const uint32_t called = Head(of_cube, Packed(of_cube).pack).name;
    const std::string rower = "objects/street_objects/rowing_boat_t01v01/rowing_boat_t01v01";
    const Bytes bottle = bytes(wake, "objects/objects/gascylinder_large/gascylinder_large.dbx");
    Packed small_body(of_cube);
    const std::string cube_body = own_physics(bytes(wake, raid + "havok.dbx"), mine + "Model_Havok",
                                              small_body.write(Head(of_cube, small_body.pack).of_one(called)), out.files);

    // A boat from the landing craft: its hull, wheel, engine and two cameras, without the guns, the seats and the ramp.
    struct Boat
    {
        const char *name, *shown, *mesh;
        Hull hull;
        Point seat, eye, look, engine;
        bool rower;
        double reach, distance, push, mass, density;
        Point turn; // how hard it is to turn, about x, y and z
        double side, stern; // where one gets out
        double high;
    };
    auto boat = [&](const Boat &b, const lvl::Archive &a, const std::string &model) {
        const std::string physics = model + "_havok";
        Copy c(craft_data);
        c.parts("146ea6f3", [](const std::string &id) {
            for (const char *k : {"24c6b481", "16bfd866", "9e06cb09", "323f3639", "96fd7b6d", "abbb56a4", "a5c5eccc", "22c60ea2", "6207e6e5", "d5226b0e", "69446748", "35615abd", "ce4b9d35", "2c8f069e", "f3d64db8", "fef01986", "8c79c886"})
                if (id == k) return true;
            return false;
        });
        const char *exits[10] = {"9e06cb09", "323f3639", "96fd7b6d", "abbb56a4", "a5c5eccc", "22c60ea2", "6207e6e5", "d5226b0e", "69446748", "35615abd"};
        for (int k = 0; k < 10; ++k) c.place(c.at(exits[k]), (k & 1 ? -1 : 1) * b.side, b.high, b.stern * (1 - k / 2 * .5));
        Node &whole = c.of("VehicleEntityData");
        lvl::SetText(whole, "Name", mine + b.name), lvl::SetText(whole, "NameSid", b.shown);
        lvl::SetRef(whole, "Mesh", cube), lvl::SetRef(whole, "MeshShaderSet", "null");
        c.place(whole, 0, 0, 0);
        lvl::SetText(c.at("8bb7cf25"), "MeshName", "AirRaidDummy");
        lvl::SetRef(c.at("003e5cdf"), "Asset", own_physics(bytes(a, physics + ".dbx"), mine + b.name + "_Havok", boat_physics(craft_physics, bytes(a, physics + ".res"), b.hull, called, b.rower), out.files));
        Node &seat = c.at("24c6b481");
        c.place(seat, b.seat[0], b.seat[1], b.seat[2]);
        lvl::SetFloat(seat, "EntryRadius", float(b.reach)), lvl::SetByte(seat, "ShowSoldierInEntry", b.rower);
        c.place(c.at("16bfd866"), b.engine[0], b.engine[1], b.engine[2]);
        c.number("152e0c17", "ForceMagnitudeMultiplier", b.push);
        c.place(c.at("2c8f069e"), b.eye[0], b.eye[1], b.eye[2]), c.place(c.at("f3d64db8"), b.look[0], b.look[1], b.look[2]), c.place(c.at("fef01986"), b.look[0], b.look[1], b.look[2]);
        for (Node *n : c.p.OfType("ChaseCameraData"))
            lvl::SetFloat(*n, "WantedDistance", float(b.distance)), lvl::SetFloat(*n, "MaxDistance", float(b.distance * 1.5)), lvl::SetFloat(*n, "SnapDistance", float(b.distance * 2));
        Node &drive = c.at("9256338d");
        lvl::SetFloat(drive, "BodyMass", float(b.mass)), c.three(drive, "InertiaModifier", b.turn[0], b.turn[1], b.turn[2]);
        c.number("137f8ff4", "Density", b.density);
        lvl::OutEntry e;
        const std::string ref = c.finish(mine + b.name, e);
        out.files.push_back(std::move(e));
        // The model that is carried. The level's scenery is drawn all in one and cannot be moved, but a gas bottle has a model of
        // its own that goes where the bottle goes. So the models are gas bottles that show a boat, with the cube as body.
        Copy m(bottle);
        Node &thing = m.of("BangerEntityData");
        lvl::SetText(thing, "Name", mine + b.name + "_Model"), lvl::SetRef(thing, "Mesh", b.mesh);
        lvl::SetFloat(thing, "MaxHealth", 1e9f);
        lvl::SetRef(m.of("PhysicsEntityData"), "Asset", cube_body);
        lvl::OutEntry f;
        const std::string shown = m.finish(mine + b.name + "_Model", f, "ObjectBlueprint");
        out.files.push_back(std::move(f));
        return std::array<std::string, 2>{ref, shown};
    };
    {
        Boat b{"Rowing_Boat", "Rowing Boat", "objects/street_objects/rowing_boat_t01v01/rowing_boat_t01v01_mesh/e0b204e1-e8ff-11db-9db0-b4d95b8dda15",
               {.76, -2.05, 2.05, 1.05, .5, -1.6, 1.6, .3}, {0, 1.0, -.6}, {0, 1.9, -1.1}, {0, 1, 0}, {0, .5, -1.5}, true, 5, 6, 6, 400, .5, {1, 1, 5}, 1.6, 1.5, 1};
        out.rowing_boat = boat(b, iwo, "objects/street_objects/rowing_boat_t01v01/rowing_boat_t01v01");
    }
    {
        Boat b{"Carrier", "Aircraft Carrier", "objects/vehicles/beach/aircraftcarrier/us_carrier_mesh/f77f791a-6a5f-438a-a09f-c2a3e71edf38",
               {17, -112, 112, 13, 8, -95, 104, -7}, {0, 10, 0}, {0, 34, -30}, {0, 20, 0}, {0, 0, -100}, false, 60, 170, 13, 1000, .5, {1, 1, 1}, 6, 60, 15.5};
        out.carrier = boat(b, wake, "objects/vehicles/beach/aircraftcarrier/us_carrier");
    }
    std::array<std::string, 2> pair; // what lies on the left and on the right
    std::string drone;
    {
        // Its load falls as in the air raid: five times two bombs side by side on one press, and then a long wait. The file is
        // the Corsair's, for the air raid's own drops nothing from a plane that a player flies; the numbers are the air raid's.
        // Each side has a file of its own, for the sound of the drop is wanted once. They are the pilot's only weapon and hang
        // on the trigger (TekRantGaming, 29 December 2026), so no "countermeasure" as under the Corsair, which has guns there.
        for (size_t side = 0; side < pair.size(); ++side)
        {
        Copy load(bytes(common, beach + "us_corsair/corsair_bombs_firing.dbx"));
        int filled = 0;
        std::function<void(Node &)> fill = [&](Node &n) {
            // (each stands in a part of its own)
            for (const char *five : {"NumberOfBulletsPerShot", "MagazineCapacity"}) if (lvl::Field(n, five)) lvl::SetInt(n, five, 5), ++filled;
            for (const auto &[name, value] : {std::pair{"InheritWeaponSpeedAmount", .75f}, {"RateOfFire", 180.f}, {"ReloadTime", float(kBombsWait)}})
                if (lvl::Field(n, name)) lvl::SetFloat(n, name, value), ++filled;
            for (Node &k : n.children) fill(k);
        };
        fill(load.of("FiringFunctionData"));
        need(filled == 5, "the Corsair's bombs are not as known");
        lvl::SetByte(load.of("FiringFunctionData"), "IsCounterMeasureWeapon", false);
        lvl::SetRef(load.of("FiringFunctionData"), "FireSoundEffect", side ? "null" : "sound/beach_sfx/vehicles/bomber/bomberlaunchbombsfx001/88665269-6f87-47d8-9073-914abd2c46df");
        lvl::SetFloat(load.of("MissileEntityData"), "TimeToLive", 10); // from high up they fall for more than the Corsair's 5 s
        Node &blast = load.of("ExplosionEntityData");
        lvl::SetRef(blast, "DetonationEffect", "effects/detonations/gasexplosionground/effect_gasexplosionground_xl_01/2ce94f94-972f-4336-b58a-37f7105e8a77");
        lvl::SetText(blast, "Material", "BombingRaid_Bomb_explosion"), lvl::SetByte(blast, "DisableOcclusion", true);
        for (const auto &[name, value] : {std::pair{"InnerBlastRadius", 2.f}, {"BlastDamage", 250.f}, {"BlastRadius", 20.f}, {"BlastImpulse", 500.f}, {"ShockwaveRadius", 20.1f}, {"ShockwaveImpulse", 50.f},
                                          {"ShockwaveTime", .1f}})
            lvl::SetFloat(blast, name, value);
        lvl::OutEntry bombs;
        pair[side] = load.finish(mine + (side ? "Bomber_Bombs_Right" : "Bomber_Bombs"), bombs, "WeaponFiringData");
        out.files.push_back(std::move(bombs));
        }

        // Its engines sound like the air raid's. That sound is meant for a formation high above and for a plane that nobody gets out
        // of, so two things change (TekRantGaming, 31 December 2026):
        // - The game plays a sound at its full strength up to MinDistance and lets it fall from there. That was 400 m, here it is
        //   35 m, where the camera behind the plane is, then steeper than a fighter's, and without the 5 dB on top.
        // - The two loops of the cabin began and ended with the view into it, and the engine's Stop ended the drone alone. If the game
        //   ends the engine's sound while someone is in the bomb sight, those two went on at full strength until the match was over.
        //   Here they begin and end with the engine like the drone, and the view is their strength: InteriorCam is 0 or 1.
        Copy hum(bytes(common, "sound/beach_sfx/vehicles/bomber/bomberextdrone001.dbx"));
        constexpr int32_t start = 3, stop = 4, inside = 6; // the sound's own wires
        size_t drones = 0, cabin = 0, far = 0;
        for (Node *n : hum.p.OfType("SamplerGroup"))
        {
            auto wire = [&](const char *port) -> Node & { return hum.at(lvl::RefOf(*n, port).substr(0, 8).c_str()); };
            auto on = [&](const char *port) { int32_t v = -2; const Node *f = wire(port).Field("WireIndex"); return f && f->Int(v) ? v : -2; };
            if (on("Trigger") == start && on("Release") == stop) { ++drones; continue; }
            lvl::SetInt(wire("Trigger"), "WireIndex", start), lvl::SetInt(wire("Release"), "WireIndex", stop), lvl::SetInt(wire("Amplitude"), "WireIndex", inside), ++cabin;
        }
        for (const char *type : {"SoundSourceConeEmitter", "SoundSourceFlatEmitter"})
            for (Node *n : hum.p.OfType(type))
            {
                float d = 0;
                if (const Node *f = n->Field("MinDistance"); !f || !f->Float(d) || d < 100) continue;
                lvl::SetFloat(*n, "MinDistance", 35), lvl::SetFloat(*n, "DistanceSlope", .9f), lvl::SetText(*n, "AttenuationType", "DatLogarithmic"), lvl::SetFloat(*n, "Gain", 0), ++far;
            }
        need(drones == 1 && cabin == 2 && far == 2, "the air raid's sound is not as known");
        lvl::OutEntry sound;
        drone = hum.finish(mine + "Bomber_Engine", sound, "SoundTemplate", true);
        out.files.push_back(std::move(sound));
    }
    // The tail guns fire as the Sherman's gun does, with a flash at each of the two barrels. The gunner's own flash is made for an
    // eye far behind it, and his is right over the barrels: he gets one, further out and below his crosshair.
    std::string tail_guns;
    {
        Copy twin(bytes(wake, beach + "stationary_hmg_30cal/30cal_firing.dbx"));
        Node *own = lvl::Field(twin.of("FiringFunctionData"), "FireEffects1p"), *seen = lvl::Field(twin.of("FiringFunctionData"), "FireEffects3p");
        need(own && seen && own->children.size() == 2 && seen->children.size() == 2, "the Sherman's gun is not as known");
        Copy::three(own->children[0], "Offset", 0, -.2, 1.7);
        Node other = seen->children[0];
        Copy::three(seen->children[0], "Offset", -kTailApart, 0, .75), Copy::three(other, "Offset", kTailApart, 0, .75);
        seen->children.push_back(std::move(other));
        lvl::OutEntry e;
        tail_guns = twin.finish(mine + "Bomber_Tail_Guns", e, "WeaponFiringData");
        out.files.push_back(std::move(e));
    }
    // A bomber: the Corsair's flight with another body, longer legs and the seat in its nose.
    struct Bomber
    {
        const char *name, *shown, *folder, *model, *model_id, *shaders, *physics;
        std::array<const char *, 3> pieces; // the three planes of the formation in its model
        Paint paint;
        std::array<Leg, kLegs> legs; // the left, the right and the one of the nose or the tail (large_models.h)
        std::array<Point, kLegs> joints;
        bool forward;                // the two under the wings fold to the front
        double third;                // how many degrees the third folds
        std::array<Point, kLegs> wheels; // where the plane stands on the ground: the right, the left and the one behind
        bool tail;                       // the gunner sits at the tail window, else on the back
    };
    const Bomber both[2] = {
        {"Bomber", "Mitchell Bomber", "mitchell_bomber/", "mitchell_bomber_mesh_mesh", "f0314f62-ab1c-11dd-bf45-9ccaa3a20e02", "f0317672-ab1c-11dd-bf45-9ccaa3a20e02",
         "mitchell_bomber_mesh_havok", {"Main1", "Main2", "Main3"}, {{.72, .055}, {.561, .934}},
         {{{10, 1.4, .3}, {19, 1.4, .3}, {10, 1.1, .69}}}, {{{2.82, -.6, 2.2}, {-2.82, -.6, 2.2}, {-.18, -.9, 5.9}}}, false, 97,
         {{{-2.82, -2.57, 1.6}, {2.82, -2.57, 1.6}, {0, -2.43, -5.5}}}, true},
        {"Bomber_Japan", "Sally Bomber", "sally_bomber/", "sally_bomber_mesh", "a5291a19-af11-11dd-b2c0-bb41549daa62", "a529412a-af11-11dd-b2c0-bb41549daa62",
         "sally_bomber_havok", {"Main1_Mainframe", "Main2_Mainframe", "Main3_Mainframe"}, {{.07, .02}, {.279, .848}},
         {{{19, 1.4, .05}, {10, 1.4, .05}, {2, 1.2, 0}}}, {{{2.55, -.85, 2}, {-2.55, -.85, 2}, {0, -.7, -5.2}}}, true, 60,
         {{{-2.55, -2.57, 2}, {2.55, -2.57, 2}, {0, -1.6, -6}}}, false},
    };
    for (size_t side = 0; side < 2; ++side)
    {
        const Bomber &b = both[side];
        const std::string from = beach + b.folder, model = from + b.model, shaders = model + "/" + b.shaders;
        // The model of its own: its entry, the list of its pieces, and at each of four distances the pieces.
        const std::string own = mine + b.name + "_Mesh";
        Copy shape(bytes(common, model + ".dbx"));
        Node &entry = shape.of("CompositeMeshAsset");
        need(lvl::IdOf(entry) == b.model_id, "a bomber's model is not as known");
        lvl::SetItems(entry, "ShaderSets", {shaders});
        lvl::OutEntry listed;
        out.models.push_back({model, own});
        const std::string shown = shape.finish(own, listed, "CompositeMeshAsset");
        out.files.push_back(std::move(listed));
        Bytes pieces = bomber_pieces(bytes(common, model + ".res"));
        if (b.tail) pieces = with_tail_piece(std::move(pieces));
        out.files.push_back({own + ".res", "CompositeMeshSet", std::move(pieces)});
        for (int k = 0; k < 4; ++k)
        {
            const std::string at = "_lod" + std::to_string(k);
            Bytes shape_data = bomber_model(bytes(common, model + at + "_data.res"), bytes(common, beach + "us_corsair/us_corsair_mesh" + at + "_data.res"), b.paint, b.legs);
            if (b.tail) shape_data = with_tail_guns(std::move(shape_data));
            out.files.push_back({own + at + "_data.res", "MeshData", std::move(shape_data)});
            out.files.push_back({own + at + "_Soot.res", "SootMesh", bytes(common, model + at + "_soot.res")});
        }

        Copy c(bytes(common, beach + "us_corsair/corsair.dbx"));
        // The pilot's own view is the air raid's bomb sight (the same in the Mitchell and the Sally), and the gunner's seat with its gun is the Sherman's.
        c.graft("e678442b", bytes(common, beach + "mitchell_bomber/mitchell_bomber.dbx"), "4dd0a953", "c5a963fb");
        c.graft("e678442b", bytes(wake, beach + "m4-sherman/m4-sherman.dbx"), "a95c0468");
        const std::unordered_set<std::string> stay{"e980a833", "49f932a8", "0f89c5e3", "9922db50", "b60351b8", "076a0661", "75bd9211", "d38ff920", "58246269",
                                                   "783eafb5", "c812edeb", "600a0687", "f679061a", "87d118ca", "bffcf305", "e9dae45f", "6eaeeee2", "5bf3e42e", "259f6ae6", "81538170", "6d9ddc37", "4dd0a953", "c1e00db1", "f4f16791", "a95c0468"};
        c.parts("e678442b", [&](const std::string &id) { return stay.count(id) > 0; });
        {   // as in the air raid it begins with the view from behind, which is the first of the two then
            std::vector<Node> &parts = lvl::Field(c.at("e678442b"), "Components")->children;
            auto which = [&](const char *id) { return std::find_if(parts.begin(), parts.end(), [&](const Node &n) { return lvl::Lower(lvl::AttrOr(n, "ref")).rfind(id, 0) == 0; }); };
            const auto sight = which("4dd0a953"), behind = which("f4f16791");
            need(sight != parts.end() && behind != parts.end(), "the bomber's views are missing");
            if (sight < behind) std::rotate(sight, behind, behind + 1);
        }
        Node &whole = c.of("VehicleEntityData");
        lvl::SetText(whole, "Name", b.name), lvl::SetText(whole, "NameSid", b.shown);
        lvl::SetRef(whole, "Mesh", shown), lvl::SetRef(whole, "MeshShaderSet", shaders);
        for (Node *n : c.p.OfType("HealthStateData")) if (lvl::TextOf(*n, "MeshName") == "mainframe") lvl::SetText(*n, "MeshName", b.pieces[kBody]);
        // The engines of the bomber, and none of the Corsair's sounds nor its wreck.
        Node &engine = c.at("58246269");
        lvl::SetRef(engine, "SoundEffect", drone), lvl::SetRef(engine, "SimpleEngineSoundEffect", drone);
        for (Node *n : c.p.OfType("HealthStateData")) if (lvl::RefOf(*n, "SpawnedBanger").find("corsair") != std::string::npos) lvl::SetRef(*n, "SpawnedBanger", "null");
        // The propellers stand until the engines run, and are discs then, which the picture itself turns.
        Node &rotor = c.at("d8c43511");
        c.place(rotor, 0, 0, 0);
        for (const auto &[which, piece] : {std::pair{"LowRpmModel", kBlades}, {"HighRpmModel", kDiscs}})
        {
            Node *f = lvl::Field(rotor, which);
            need(f != nullptr, "the Corsair's propeller is not as known");
            lvl::SetFloat(*f, "RotationRpm", 0), lvl::SetText(*f, "MeshName", b.pieces[piece]), c.pieces.insert(b.pieces[piece]);
        }
        lvl::SetFloat(rotor, "ChangeModelRpm", 300), lvl::SetFloat(rotor, "RotationMultiplier", 0); // (both hang on one piece: any turn would swing them round the hull)
        // The legs fold and come out by the Corsair's own rule. Its wheels also turn flat into the wing, which these need not.
        const char *joints[kLegs] = {"259f6ae6", "5bf3e42e", "81538170"}, *shows[kLegs] = {"fc029a25", "77027773", "7330041a"};
        for (size_t k = 0; k < kLegs; ++k)
        {
            Node &joint = c.at(joints[k]);
            c.parts(joints[k], [](const std::string &) { return false; });
            Node *states = lvl::Field(joint, "HealthStates");
            need(states != nullptr, "the Corsair's wheels are not as known");
            states->children = {lvl::Item(lvl::IdOf(c.at(shows[k])))};
            lvl::SetText(c.at(shows[k]), "MeshName", kLegNames[k]);
            c.place(joint, b.joints[k][0], b.joints[k][1], b.joints[k][2]);
            if (b.forward && k < 2) c.turn_about(joint);
        }
        c.number("ac9cc5ae", "AngularConstraintMax", b.third);
        const std::string physics = from + b.physics;
        std::vector<Moving> moving;
        for (size_t k = 0; k < kLegs; ++k) moving.push_back({kLegNames[k], b.joints[k], kLegBox});
        if (b.tail) moving.push_back({kTailGuns, kTailWindow, kTailBox});
        lvl::SetRef(c.at("1c387fc2"), "Asset", own_physics(bytes(common, physics + ".dbx"), mine + b.name + "_Havok", bomber_physics(bytes(common, physics + ".res"), {3, -7.5, 7.5, 1.4, 1.5, -6, 6.5, -1.2}, moving), out.files));
        const char *wheels[kLegs] = {"e980a833", "49f932a8", "0f89c5e3"};
        for (size_t k = 0; k < kLegs; ++k) c.place(c.at(wheels[k]), b.wheels[k][0], b.wheels[k][1], b.wheels[k][2]);
        c.place(c.at("9922db50"), -3, .5, -5), c.place(c.at("076a0661"), 3, .5, -5), c.place(c.at("b60351b8"), -2, .5, -10), c.place(c.at("75bd9211"), 2, .5, -10);
        // No gun for the pilot: of the Corsair's four the first is the second bomb rack now, and the others are gone.
        const char *racks[2] = {"f679061a", "d38ff920"};
        for (size_t k = 0; k < 2; ++k)
        {
            Node &rack = c.at(racks[k]);
            c.place(rack, k ? kBombsApart : -kBombsApart, -1.9, .5), lvl::SetRef(rack, "WeaponFiring", pair[k]);
            lvl::SetText(rack, "Name", "plane-bombs-corsair"), lvl::SetRef(rack, "AIData", lvl::RefOf(c.at(racks[0]), "AIData"));
        }
        c.parts("58246269", [](const std::string &id) { return id != "2158e476"; });
        c.place(c.at("4dd0a953"), 0, -1.7, 6.5);
        int named = 0;
        std::function<void(Node &)> hint = [&](Node &n) { // every view of the pilot's says that the bombs are on the trigger
            if (lvl::Field(n, "HintAction2") && lvl::Field(n, "HintLine2") && lvl::TextOf(n, "HintLine2") == "VH_BOMBRAID_FIRE")
                lvl::SetText(n, "HintAction2", "EIAFire"), ++named;
            for (Node &k : n.children) hint(k);
        };
        for (Node &n : c.p.part->children) hint(n);
        need(named > 1, "the plane's and the air raid's views are not as known");
        Node &gunner = c.at("a95c0468");
        c.turn_about(gunner);
        if (!b.tail) c.place(gunner, 0, .75, -1.6);
        else
        {   // At the tail window. The Sherman's gun stands half a metre before the ring that turns it: here all turns in one point.
            c.place(gunner, kTailWindow[0], kTailWindow[1], kTailWindow[2]);
            for (const char *part : {"d6d9ce7d", "475a278c", "5144b753"}) c.place(c.at(part), 0, 0, 0);
            // It covers the free half behind the plane: 70 degrees to each side, so no shot meets the two fins.
            Node &ring = c.at("ca539f4f");
            lvl::SetFloat(ring, "AngularConstraintMin", -70), lvl::SetFloat(ring, "AngularConstraintMax", 70), lvl::SetByte(ring, "UseAngularConstraint", true);
            // The two barrels of the plane's own model are the gun, and turn with it. The Sherman's is not drawn, and nobody
            // stands in a tail that is too low for that.
            Node *states = lvl::Field(c.at("5144b753"), "HealthStates");
            need(states != nullptr, "the Sherman's gun is not as known");
            states->children = {lvl::Item(lvl::IdOf(c.at("26b52196")))};
            lvl::SetText(c.at("26b52196"), "MeshName", kTailGuns);
            Node &gun = c.at("2a9886d6");
            for (const char *none : {"WeaponMesh", "AnimTree", "Skeleton"}) lvl::SetRef(gun, none, "null");
            c.parts("2a9886d6", [](const std::string &) { return false; });
            lvl::SetRef(gun, "WeaponFiring", tail_guns);
            c.place(c.at("d56fe470"), 0, kTailEye[0], kTailEye[1]);
            lvl::SetByte(c.at("7d360f57"), "ShowSoldierInEntry", false);
        }
        // Off the ground before Iwo Jima's runway ends, and round in a circle of about 340 m instead of 530 (FlapLift 23 and Lift 9
        // gave 400 m; TekRantGaming asked for a little less, 1 January 2027).
        c.number("51ea5716", "ForceMagnitudeMultiplier", 14);
        c.number("d8c382ae", "FlapLift", 27);
        for (const char *w : {"0125ed51", "905315bd"}) c.number(w, "Lift", 10.5f);
        for (Node *n : c.p.OfType("MotionDampingData")) lvl::SetFloat(*n, "Pitch", .2f);
        Node &seat = c.at("6eaeeee2");
        c.place(seat, 0, 0, 2);
        lvl::SetFloat(seat, "EntryRadius", 11), lvl::SetByte(seat, "ShowSoldierInEntry", false);
        for (Node *n : c.p.OfType("ChaseCameraData"))
        {
            float d = 0;
            if (const Node *f = n->Field("WantedDistance"); !f || !f->Float(d)) continue;
            lvl::SetFloat(*n, "WantedDistance", d + 12), lvl::SetFloat(*n, "MaxDistance", d * 1.5f + 12), lvl::SetFloat(*n, "SnapDistance", d * 2 + 20);
        }
        lvl::OutEntry e;
        out.bomber[side] = c.finish(mine + b.name, e);
        out.files.push_back(std::move(e));
    }
    return out;
}

} // namespace bf::reborn::large
