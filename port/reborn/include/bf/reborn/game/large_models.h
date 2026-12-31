// The bombers' models for the large map (docs/r2d/large-map.md), made on the player's PC from the player's own files.
//
// The game's Mitchell and Sally are the air raid's: one model is a formation of three planes, and their propellers are discs
// that a shader turns without end. Here the first plane stays whole. Its discs become a piece of their own, and in the place of
// the third plane come propellers that stand still: the Corsair's, made as large as the disc. So the game can show the one or
// the other, as it does with its fighters. The raid's planes have no wheels, for they never land: three legs of the Corsair
// become three more pieces, which the game folds as it folds the Corsair's. What is not used of the other two planes is not
// drawn, and their corners are the room for all that is new.
#pragma once

#include "large_level.h"

namespace bf::reborn::large
{

inline double of_half(const uint8_t *p)
{
    const uint32_t h = be16(p), e = h >> 10 & 31, m = h & 1023;
    const double v = e ? std::ldexp(1024.0 + m, int(e) - 25) : std::ldexp(double(m), -24);
    return h & 0x8000 ? -v : v;
}
inline void set_half(uint8_t *p, double v)
{
    const uint32_t sign = v < 0 ? 0x8000 : 0;
    int e = 0;
    const double f = std::frexp(std::abs(v), &e); // f in [.5, 1)
    long bits = 0;
    if (e + 14 > 0) bits = std::lround((f * 2 - 1) * 1024) + (long(e + 14) << 10);
    else bits = std::lround(std::ldexp(std::abs(v), 24));
    need(bits < 31744, "a model's value is too large");
    set16(p, sign | uint32_t(bits));
}

// The corners and triangles of a model at one distance: a list of parts by material, all corners, then all indices.
struct Model
{
    struct Part
    {
        std::string name; // the piece and the material
        size_t head;
        uint32_t triangles, corners, first, from, stride;
        bool only_depth() const { return name.size() > 6 && name.compare(name.size() - 6, 6, "_ZOnly") == 0; }
    };
    Bytes file;
    std::vector<Part> parts;
    size_t corners = 0, indices = 0; // where they begin

    explicit Model(Bytes f) : file(std::move(f))
    {
        size_t end = 0, c = 0, i = 0;
        for (size_t k = 0; k + 32 < file.size() && k < end + 256; ++k)
        {
            if (std::memcmp(&file[k], "lod", 3) != 0 || file[k + 4] != '|') continue;
            Part p;
            for (k += 5; k < file.size() && file[k]; ++k) p.name += char(file[k]);
            need(k + 32 < file.size(), "a model is not as known");
            p.head = ++k;
            p.triangles = be32(&file[k]), p.corners = be32(&file[k + 4]), p.first = be32(&file[k + 8]), p.from = be32(&file[k + 12]), p.stride = file[k + 16];
            need(p.stride >= 12 && p.stride <= 64 && p.corners < 65536 && p.triangles < 200000, "a model is not as known");
            c = std::max(c, size_t(p.from) + size_t(p.corners) * p.stride), i = std::max(i, (size_t(p.first) + size_t(p.triangles) * 3) * 2);
            end = k += 20;
            parts.push_back(p);
        }
        need(!parts.empty() && c + i + end < file.size(), "a model is not as known");
        corners = file.size() - c - i, indices = file.size() - i;
    }
    uint8_t *corner(const Part &p, uint32_t k) { return &file[corners + p.from + size_t(k) * p.stride]; }
    uint32_t index(const Part &p, uint32_t k) const { return be16(&file[indices + (size_t(p.first) + k) * 2]); }
    // Where a corner's piece stands: at the end, but in the Corsair's file with four more bytes behind it.
    static size_t piece_at(const Part &p, bool corsair) { return p.stride - (corsair && p.stride == 32 ? 8 : 4); }
    Part &named(const std::string &end)
    {
        for (Part &p : parts) if (p.name.size() >= end.size() && lvl::Lower(p.name).compare(p.name.size() - end.size(), end.size(), end) == 0) return p;
        throw std::runtime_error("a model's part is missing");
    }
};

inline constexpr uint8_t kBody = 0, kDiscs = 1, kBlades = 2; // the pieces of our bombers, in the places of the three planes
inline constexpr uint8_t kCorsairPropeller = 13;             // its number in the Corsair's model

// The legs with their wheels are the pieces behind those, by these names.
inline constexpr size_t kLegs = 3;
inline constexpr uint8_t kFirstLeg = 3;
inline constexpr const char *kLegNames[kLegs] = {"Main4", "Main5", "Main6"};
inline constexpr float kLegBox[6] = {-1, -2.5f, -2, 1, .5f, 2}; // a box round any of them
inline uint32_t piece_number(const char *name) // what the game knows a piece by
{
    uint32_t n = 5381;
    for (; *name; ++name) n = n * 33 ^ uint32_t(*name >= 'A' && *name <= 'Z' ? *name + 32 : *name);
    return n;
}
struct Leg
{
    uint8_t from;       // its number in the Corsair's model: 10 the left, 19 the right, 2 the tail's
    double scale, drop; // how much larger, and how many metres longer its strut
    // Where a corner of the Corsair's leg is in this one, from the joint.
    std::array<double, 3> at(const uint8_t *v) const
    {
        const double y = of_half(v + 2);
        return {of_half(v) * scale, y * scale - drop * std::clamp(-y / .45, 0., 1.), of_half(v + 4) * scale};
    }
    // The tyre, by a triangle's middle in the Corsair's leg. The rest is metal.
    bool tyre(const std::array<double, 3> &p) const
    {
        if (from == 2) return std::abs(p[0]) < .07 && p[1] < -.53 && p[2] < -.5;
        return std::abs(p[0]) > .075 && std::hypot(p[1] + .95, p[2]) > .3;
    }
};
// Plain places in a bomber's picture: a dark one for blades and tyres, and one like metal for the struts.
struct Paint
{
    std::array<double, 2> dark, metal;
};

// One distance of a bomber.
inline Bytes bomber_model(Bytes raid, const Bytes &fighter, const Paint &paint, const std::array<Leg, kLegs> &legs)
{
    Model m(std::move(raid)), c(fighter);
    // The first plane's discs: the middle of each, and how large.
    Model::Part &rotor = m.named("blurredrotor");
    const bool floats = rotor.stride == 36;
    need(floats || rotor.stride == 32, "a bomber's model is not as known");
    auto place = [&](const uint8_t *v) { return floats ? std::array<double, 3>{bef(v), bef(v + 4), bef(v + 8)} : std::array<double, 3>{of_half(v), of_half(v + 2), of_half(v + 4)}; };
    std::array<std::array<double, 3>, 2> middle{};
    std::array<int, 2> seen{};
    double reach = 0;
    for (uint32_t k = 0; k < rotor.corners; ++k)
    {
        const uint8_t *v = m.corner(rotor, k);
        if (v[Model::piece_at(rotor, false)] != kBody) continue;
        const auto p = place(v);
        const size_t side = p[0] > 0;
        for (size_t q = 0; q < 3; ++q) middle[side][q] += p[q] / 4;
        ++seen[side];
        reach = std::max(reach, std::abs(p[0]));
    }
    need(seen[0] == 4 && seen[1] == 4, "a bomber's propellers are not as known");
    reach -= std::abs(middle[1][0]);
    const Model::Part &disc = c.named("blurredrotor");
    double wide = 0, deep = 0;
    for (uint32_t k = 0; k < disc.corners; ++k) wide = std::max(wide, std::abs(of_half(c.corner(disc, k)))), deep = of_half(c.corner(disc, k) + 4);
    need(reach > .5 && reach < 4 && wide > .5 && wide < 4, "a bomber's propellers are not as known");
    const double scale = reach / wide;

    for (Model::Part &p : m.parts)
    {
        const size_t piece = Model::piece_at(p, false);
        std::vector<std::array<uint32_t, 3>> keep;
        std::vector<uint32_t> spare;
        for (uint32_t t = 0; t < p.triangles; ++t)
        {
            const std::array<uint32_t, 3> v{m.index(p, t * 3), m.index(p, t * 3 + 1), m.index(p, t * 3 + 2)};
            for (uint32_t q : v) need(q < p.corners, "a bomber's model is not as known");
            if (m.corner(p, v[0])[piece] == kBody) keep.push_back(v);
        }
        for (uint32_t k = 0; k < p.corners; ++k) if (m.corner(p, k)[piece] != kBody) spare.push_back(k);
        const std::string low = lvl::Lower(p.name);
        const bool turns = low.find("blurredrotor") != std::string::npos, body = &p == &m.named(p.only_depth() ? "_main_zonly" : "_main");
        if (turns)
            for (uint32_t k = 0; k < p.corners; ++k)
                if (uint8_t *v = m.corner(p, k); v[piece] == kBody) std::fill_n(v + piece, 4, kDiscs);
        if (body)
        {
            const Model::Part &from = c.named(p.only_depth() ? "_main_zonly" : "mainframe_main");
            const size_t theirs = Model::piece_at(from, true);
            size_t next = 0;
            // One of the Corsair's pieces as a piece of this model: where each corner goes, and which triangles are dark.
            auto take = [&](uint8_t what, uint8_t as, const std::function<std::array<double, 3>(const uint8_t *)> &to_place, const std::function<bool(const std::array<double, 3> &)> &is_dark) {
                std::unordered_map<uint32_t, uint32_t> mine; // a corner between two paints is there twice
                for (uint32_t t = 0; t < from.triangles; ++t)
                {
                    std::array<uint32_t, 3> tri{};
                    if (c.corner(from, c.index(from, t * 3))[theirs] != what) continue;
                    std::array<double, 3> centre{};
                    for (uint32_t q = 0; q < 3; ++q)
                        for (size_t w = 0; w < 3; ++w) centre[w] += of_half(c.corner(from, c.index(from, t * 3 + q)) + w * 2) / 3;
                    const bool black = is_dark(centre);
                    const std::array<double, 2> &spot = black ? paint.dark : paint.metal;
                    for (uint32_t q = 0; q < 3; ++q)
                    {
                        const uint32_t was = c.index(from, t * 3 + q);
                        const auto [it, fresh] = mine.try_emplace(was * 2 + black, 0);
                        if (fresh)
                        {
                            need(next < spare.size(), "a bomber's model has no room for its propellers and wheels");
                            it->second = spare[next++];
                            const uint8_t *a = c.corner(from, was);
                            uint8_t *v = m.corner(p, it->second);
                            const std::array<double, 3> to = to_place(a);
                            for (size_t w = 0; w < 3; ++w) floats ? setf(v + w * 4, float(to[w])) : set_half(v + w * 2, to[w]);
                            if (!floats) std::memcpy(v + 6, a + 6, 2);
                            if (!p.only_depth())
                            {   // which way it faces: as in the Corsair. The Sally's file has a third direction, which a plain place needs none of
                                std::memcpy(v + (floats ? 12 : 8), a + 8, 8);
                                if (floats) std::memcpy(v + 20, a + 12, 4);
                                for (size_t w : {floats ? 24u : 16u, floats ? 28u : 20u}) set_half(v + w, spot[0]), set_half(v + w + 2, spot[1]);
                                if (!floats) set_half(v + 24, spot[0]);
                            }
                            std::fill_n(v + piece, 4, as);
                        }
                        tri[q] = it->second;
                    }
                    keep.push_back(tri);
                }
                need(!mine.empty(), "the Corsair's propeller or wheels are not as known");
            };
            for (const auto &at : middle)
                take(kCorsairPropeller, kBlades, [&](const uint8_t *a) { return std::array<double, 3>{at[0] + of_half(a) * scale, at[1] + of_half(a + 2) * scale, at[2] + (of_half(a + 4) - deep) * scale}; },
                     [](const auto &) { return true; });
            for (size_t k = 0; k < kLegs; ++k)
                take(legs[k].from, uint8_t(kFirstLeg + k), [&](const uint8_t *a) { return legs[k].at(a); }, [&](const auto &centre) { return legs[k].tyre(centre); });
        }
        need(!keep.empty() && keep.size() <= p.triangles, "a bomber's model has no room for its propellers");
        for (uint32_t t = 0; t < p.triangles; ++t)
            for (uint32_t q = 0; q < 3; ++q) set16(&m.file[m.indices + (size_t(p.first) + t * 3 + q) * 2], t < keep.size() ? keep[t][q] : keep[0][0]);
        set32(&m.file[p.head], uint32_t(keep.size()));
    }
    // Each part says which pieces it has: how many, twice, and their numbers. From the last to the first, for the file grows.
    for (auto p = m.parts.rbegin(); p != m.parts.rend(); ++p)
    {
        const size_t many = p->head + 19;
        const uint8_t three[9] = {3, 0, 3, 0, 0, 0, 1, 0, 2};
        need(std::equal(std::begin(three), std::end(three), &m.file[many]), "a bomber's pieces are not as known");
        m.file[many] = uint8_t(kFirstLeg + kLegs), set16(&m.file[many + 1], uint32_t(kFirstLeg + kLegs));
        Bytes more;
        for (size_t k = 0; k < kLegs; ++k) more.push_back(0), more.push_back(uint8_t(kFirstLeg + k));
        m.file.insert(m.file.begin() + ptrdiff_t(many + 9), more.begin(), more.end());
    }
    return std::move(m.file);
}

// The list of a model's pieces, for each of the four distances: how many, and of each its name behind the name's number, a box
// round it, how it is turned and where it was in the picture's scene. Then follows, for each part, a mask of its pieces.
inline Bytes bomber_pieces(Bytes b)
{
    constexpr size_t kOf = 24 + 36 + 12; // the box, the turn and the place
    size_t at = 0;
    for (int distance = 0; distance < 4; ++distance)
    {
        const std::string head = "lod" + std::to_string(distance) + "|";
        const auto hit = std::search(b.begin() + ptrdiff_t(at), b.end(), head.begin(), head.end());
        need(hit != b.end() && hit - b.begin() > 8, "a bomber's pieces are not as known");
        at = size_t(hit - b.begin()) - 4;
        need(be32(&b[at - 4]) == kFirstLeg, "a bomber's pieces are not as known");
        set32(&b[at - 4], uint32_t(kFirstLeg + kLegs));
        for (int k = 0; k < kFirstLeg; ++k)
        {
            at = size_t(std::find(b.begin() + ptrdiff_t(at + 4), b.end(), 0) - b.begin()) + 1 + kOf;
            need(at + 24 < b.size(), "a bomber's pieces are not as known");
        }
        Bytes more;
        for (const char *name : kLegNames)
        {
            const size_t from = more.size(), end = from + 4 + head.size() + std::strlen(name) + 1;
            more.resize(end + kOf);
            set32(&more[from], piece_number(name)), std::copy(head.begin(), head.end(), &more[from + 4]), std::copy(name, name + std::strlen(name), &more[from + 4 + head.size()]);
            for (size_t k = 0; k < 6; ++k) setf(&more[end + k * 4], kLegBox[k]);
            for (size_t k = 0; k < 3; ++k) setf(&more[end + 24 + k * 16], 1);
        }
        b.insert(b.begin() + ptrdiff_t(at), more.begin(), more.end());
        at += more.size();
        int parts = 0;
        for (; at + 24 <= b.size() && be32(&b[at]) == 0 && be32(&b[at + 4]) == (1u << kFirstLeg) - 1; at += 24, ++parts) set32(&b[at + 4], (1u << (kFirstLeg + kLegs)) - 1);
        need(parts >= 3, "a bomber's pieces are not as known");
    }
    return b;
}

// A level's shaders are found by the model's name: the file has two lists in the order of the alphabet, of what each model's
// materials and each of its parts take. A model under a new name is not drawn until it stands there too. `names` are pairs of
// a model that is there and the new one that takes the same.
inline void name_models(Bytes &b, const std::vector<std::array<std::string, 2>> &names)
{
    // One item: a name, its end, and sixteen bytes.
    auto after = [&](size_t p) -> size_t {
        size_t z = p;
        while (z < b.size() && z < p + 500 && b[z] >= 32 && b[z] < 127) ++z;
        return z > p + 3 && z + 17 <= b.size() && b[z] == 0 ? z + 17 : 0;
    };
    auto text = [&](size_t p) { return std::string(reinterpret_cast<const char *>(&b[p])); };
    need(!names.empty(), "no model to name");
    for (const char *kind : {"/", "_lod0/"}) // the list of materials, then that of parts
    {
        const std::string known = lvl::Lower(names[0][0]) + kind;
        const auto hit = std::search(b.begin(), b.end(), known.begin(), known.end(), [](uint8_t x, char y) { return (x >= 'A' && x <= 'Z' ? x + 32 : x) == uint8_t(y); });
        need(hit != b.end(), "the level's shaders do not know the bomber");
        const size_t inside = size_t(hit - b.begin());
        // Back to where the list begins: there stands how many it has, and so many lead over the known one to its end.
        size_t from = 0, to = 0;
        for (size_t s = inside; s > 4 && !from; --s)
        {
            const uint32_t many = be32(&b[s - 4]);
            if (many < 2 || many > 20000) continue;
            size_t p = s;
            bool over = false;
            uint32_t k = 0;
            for (; k < many && p; ++k) over |= p == inside, p = after(p);
            if (k == many && p && over) from = s, to = p;
        }
        need(from != 0, "the level's shaders are not as known");
        std::vector<std::pair<std::string, Bytes>> list; // by the name in small letters
        for (size_t p = from; p < to;)
        {
            const size_t end = after(p);
            const std::string name = text(p), low = lvl::Lower(name);
            list.push_back({low, Bytes(b.begin() + ptrdiff_t(p), b.begin() + ptrdiff_t(end))});
            for (const auto &[was, now] : names)
            {
                if (low.rfind(lvl::Lower(was), 0) != 0 || (low[was.size()] != '/' && low.compare(was.size(), 4, "_lod") != 0)) continue;
                const std::string fresh = now + name.substr(was.size());
                Bytes item(fresh.begin(), fresh.end());
                item.insert(item.end(), b.begin() + ptrdiff_t(p + name.size()), b.begin() + ptrdiff_t(end));
                list.push_back({lvl::Lower(fresh), std::move(item)});
            }
            p = end;
        }
        std::stable_sort(list.begin(), list.end(), [](const auto &x, const auto &y) { return x.first < y.first; });
        Bytes made(b.begin(), b.begin() + ptrdiff_t(from));
        set32(&made[from - 4], uint32_t(list.size()));
        for (const auto &item : list) made.insert(made.end(), item.second.begin(), item.second.end());
        made.insert(made.end(), b.begin() + ptrdiff_t(to), b.end());
        b = std::move(made);
    }
}

} // namespace bf::reborn::large
