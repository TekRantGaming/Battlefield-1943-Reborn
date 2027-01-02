// The hand weapons on the Isle of Arran (docs/r2d/sides.md): German ones in the place of Japan's, British ones in the place of some of
// the United States'. Models and pictures are our own (port/reborn/data/sides/make_guns.py).
//
// A gun keeps its file's name, its parts' names and surfaces and its pieces' numbers, so the game moves, fires and reloads it as
// before. Damage, rate, magazine and range stand elsewhere and are not touched.
#pragma once

// level(): the Gewehr 43 needs a picture of its own, and the level says which ones a surface has

#include <iterator>
#include <set>

#include "sides_files.h"
#include "sides_mesh.h"
#include "sides_picture.h"

#include "own_things.h"

#include "../../../../data/sides/guns.h" // its text changes with the pack, so this is compiled again

BF_SIDES_PACK(guns, BF_SIDES_GUNS_MADE)

namespace bf::reborn::sides::guns
{

inline constexpr int kRecipe = 3; // counts up whenever this file makes something else of the same pack
inline std::string word() { return std::to_string(kRecipe) + " " BF_SIDES_GUNS_MADE; }

inline const Pack &ours()
{
    static const Pack pack(bf_sides_guns_pack, bf_sides_guns_pack_end);
    return pack;
}

inline const std::string kHand = "objects/weapons/handheld/beach/";

// ---------------------------------------------------------------------------------------------------- models

// In the game's file every piece of a gun lies as if it stood at this place, which is where the soldier's bones rest.
inline constexpr std::array<float, 3> kBones = {0, 1.097f, -.096f};

struct Model // one surface of one of ours at one distance
{
    struct Corner { std::array<float, 3> at, normal, a, b; float u, v; std::uint8_t piece; }; // at: on the gun
    std::unordered_map<std::uint32_t, std::array<float, 3>> rest;
    std::vector<Corner> corners;
    std::vector<std::uint32_t> faces;

    explicit Model(const Bytes &b)
    {
        std::size_t at = 0;
        const auto take = [&](std::size_t n) { need(at + n <= b.size(), "a gun of ours is broken"); at += n; return b.data() + at - n; };
        for (int k = *take(1); k > 0; --k)
        {
            const std::uint8_t *p = take(13);
            rest[p[0]] = {float_at(p + 1), float_at(p + 5), float_at(p + 9)};
        }
        const std::uint8_t *h = take(28);
        corners.resize(be16(h)), faces.resize(std::size_t(be16(h + 2)) * 3);
        for (Corner &c : corners)
        {
            const std::uint8_t *p = take(20);
            const auto small = [&](int k) { return float(std::int8_t(p[k])) / 127; };
            for (std::size_t q = 0; q < 3; ++q)
                c.at[q] = float_at(h + 4 + q * 4) + float(be16(p + q * 2)) * float_at(h + 16 + q * 4), c.normal[q] = small(6 + int(q)), c.a[q] = small(9 + int(q)), c.b[q] = small(12 + int(q));
            c.u = float(be16(p + 15)) / 65535, c.v = float(be16(p + 17)) / 65535, c.piece = p[19];
            need(rest.count(c.piece), "a gun of ours is broken");
        }
        for (std::uint32_t &f : faces) f = be16(take(2)), need(f < corners.size(), "a gun of ours is broken");
    }
};

inline std::uint32_t direction(std::array<float, 3> n) // 11, 11 and 10 bits
{
    const float l = std::max(1e-6f, std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]));
    const auto bits = [&](float v, int many) { const int top = (1 << (many - 1)) - 1; return std::uint32_t(int(std::lround(std::clamp(v / l, -1.f, 1.f) * float(top)))) & ((1u << many) - 1); };
    return bits(n[0], 11) | bits(n[1], 11) << 11 | bits(n[2], 10) << 22;
}

inline std::uint8_t piece_in(Mesh::Part &p, std::uint32_t bone, bool may_add = false)
{
    for (std::size_t k = 0; k < p.pieces.size(); ++k) if (p.pieces[k] == bone) return std::uint8_t(k);
    need(may_add, "a gun has not the pieces that it should have");
    p.pieces.push_back(std::uint16_t(bone));
    return std::uint8_t(p.pieces.size() - 1);
}

inline bool shadow(const Mesh::Part &p) { return p.name.size() > 6 && p.name.ends_with("_ZOnly"); }

// Ours in the place of a part: same name, same form of a corner. `has`: the pieces that the game moves at this distance, what is
// another one goes with the gun's body.
inline void fill(Mesh::Part &p, const Model &m, const std::set<std::uint32_t> &has)
{
    const bool wide = p.stride == 36;
    need(wide || p.stride == 28, "a gun's corners are not as known");
    Bytes out(m.corners.size() * p.stride);
    for (std::size_t k = 0; k < m.corners.size(); ++k)
    {
        const Model::Corner &c = m.corners[k];
        const std::uint32_t bone = has.count(c.piece) ? c.piece : 9;
        const std::array<float, 3> &r = bone == c.piece ? m.rest.at(bone) : std::array<float, 3>{0, 0, 0};
        std::uint8_t *v = &out[k * p.stride];
        for (std::size_t q = 0; q < 3; ++q)
        {
            const float at = c.at[q] - r[q] + kBones[q];
            wide ? put_float(v + q * 4, at) : put16(v + q * 2, to_half(at));
        }
        if (!wide) put16(v + 6, to_half(1));
        std::uint8_t *w = v + (wide ? 12 : 8);
        w[0] = w[1] = w[2] = w[3] = piece_in(p, bone, true), w[4] = 255;
        put32(w + 8, direction(c.normal)), put32(w + 12, direction(c.a));
        if (wide) put32(w + 16, direction(c.b));
        put16(v + p.stride - 4, to_half(c.u)), put16(v + p.stride - 2, to_half(c.v));
    }
    p.corners = std::move(out), p.faces = m.faces;
}

// The second copy that every model has for depth and shadows: places and pieces alone, made anew of all the others.
inline void redo_shadow(Mesh &m)
{
    Mesh::Part *to = nullptr;
    for (Mesh::Part &p : m.parts) if (shadow(p)) to = &p;
    need(to && (to->stride == 20 || to->stride == 16), "a gun has no second copy");
    const std::size_t place = to->stride == 20 ? 12 : 8;
    to->corners.clear(), to->faces.clear();
    std::unordered_map<std::string, std::uint32_t> known;
    for (const Mesh::Part &p : m.parts)
    {
        if (&p == to || p.faces.empty()) continue;
        need((p.stride >= 36) == (to->stride == 20), "a gun's second copy is not as known");
        std::vector<std::uint32_t> where(p.many());
        for (std::uint32_t k = 0; k < p.many(); ++k)
        {
            const std::uint8_t *v = &p.corners[std::size_t(k) * p.stride];
            std::string c(reinterpret_cast<const char *>(v), place + 8);
            for (std::size_t q = 0; q < 4; ++q)
            {
                const std::uint8_t local = v[place + q];
                need(local < p.pieces.size() || v[place + 4 + q] == 0, "a gun's corner names a piece that is not there");
                c[place + q] = char(piece_in(*to, p.pieces[std::min<std::size_t>(local, p.pieces.size() - 1)], true));
            }
            const auto [it, fresh] = known.try_emplace(c, to->many());
            if (fresh) to->corners.insert(to->corners.end(), c.begin(), c.end());
            where[k] = it->second;
        }
        for (std::uint32_t f : p.faces) to->faces.push_back(where[f]);
    }
}

// The list of a model's distances beside it (SkinnedMeshSet): for each the box round it, how many bytes, and the pieces that move.
struct Distances
{
    struct One { std::size_t box, size; std::set<std::uint32_t> pieces; };
    Bytes bytes;
    std::vector<One> all;
    explicit Distances(Bytes b) : bytes(std::move(b))
    {
        std::size_t at = 5;
        const auto take = [&](std::size_t n) { need(at + n <= bytes.size(), "a gun's list of distances is not as known"); at += n; return &bytes[at - n]; };
        const auto word = [&] { while (*take(1)) {} };
        word();
        for (std::uint32_t n = be32(take(4)); n > 0; --n)
        {
            const std::uint8_t *h = take(3);
            const int per = h[1], sets = h[2];
            for (int k = 0; k < sets * (1 + per); ++k) word();
            One o;
            o.box = at, take(24), o.size = at, take(8);
            const std::uint32_t pieces = be32(take(4));
            for (std::uint32_t k = 0; k < pieces; ++k) o.pieces.insert(be32(take(4)));
            take(std::size_t(pieces) * 4);
            all.push_back(std::move(o));
        }
    }
};

// What takes the place of which part: the part's number in the file, and the name and surface of ours ("" empties it).
// `glass`: a part that only the nearest distances have.
struct Use { std::size_t part; const char *model; int surface; bool glass = false; };

inline void remodel(Files &list, Files &data, const std::string &mesh, const std::vector<Use> &uses, std::size_t first = 0)
{
    Distances set(list.read(mesh + ".res"));
    std::vector<std::pair<std::string, Bytes>> done;
    for (std::size_t n = 0; n < set.all.size(); ++n)
    {
        const std::string name = mesh + "_lod" + std::to_string(n) + "_data.res";
        Mesh m(data.read(name));
        for (const Use &u : uses)
        {
            const bool there = u.part < m.parts.size() && !shadow(m.parts[u.part]);
            if (!there && u.glass) continue;
            need(there, name + " is not as known");
            const std::string key = std::string(u.model) + "/" + std::to_string(std::min<std::size_t>(n + first, 3)) + "/" + std::to_string(u.surface);
            if (*u.model && ours().has(key)) fill(m.parts[u.part], Model(ours()[key]), set.all[n].pieces);
            else m.parts[u.part].corners.clear(), m.parts[u.part].faces.clear();
        }
        redo_shadow(m);
        std::array<float, 3> lo = {9, 9, 9}, hi = {-9, -9, -9};
        std::size_t bytes = 12;
        for (const Mesh::Part &p : m.parts)
        {
            bytes += p.corners.size() + p.faces.size() * 2;
            for (std::uint32_t k = 0; k < p.many(); ++k)
                for (std::size_t q = 0; q < 3; ++q) lo[q] = std::min(lo[q], p.place(k)[q]), hi[q] = std::max(hi[q], p.place(k)[q]);
        }
        for (std::size_t q = 0; q < 3; ++q) put_float(&set.bytes[set.all[n].box + q * 4], lo[q]), put_float(&set.bytes[set.all[n].box + 12 + q * 4], hi[q]);
        put32(&set.bytes[set.all[n].size], std::uint32_t(bytes));
        done.emplace_back(name, m.write());
    }
    for (auto &[name, bytes] : done) data.put(name, std::move(bytes));
    list.put(mesh + ".res", std::move(set.bytes));
}

// A grenade that flies or lies: one distance, no pieces, and it lies along its flight. `back`: how far its middle is from the hand's.
inline void thrown(Files &f, const std::string &mesh, const std::string &model, float back)
{
    const std::string name = mesh + "_lod0_data.res";
    Mesh m(f.read(name));
    const Model ours_(ours()[model]);
    need(m.parts.size() == 2 && m.parts[0].stride == 20 && m.parts[1].stride == 8, name + " is not as known");
    const auto turned = [](const std::array<float, 3> &v) { return std::array<float, 3>{v[0], -v[2], v[1]}; };
    Mesh::Part &p = m.parts[0], &s = m.parts[1];
    p.corners.assign(ours_.corners.size() * 20, 0), s.corners.assign(ours_.corners.size() * 8, 0), p.faces = s.faces = ours_.faces;
    std::array<float, 3> lo = {9, 9, 9}, hi = {-9, -9, -9};
    for (std::size_t k = 0; k < ours_.corners.size(); ++k)
    {
        const Model::Corner &c = ours_.corners[k];
        std::array<float, 3> at = turned(c.at);
        at[2] += back;
        std::uint8_t *v = &p.corners[k * 20];
        for (std::size_t q = 0; q < 3; ++q) put16(v + q * 2, to_half(at[q])), lo[q] = std::min(lo[q], at[q]), hi[q] = std::max(hi[q], at[q]);
        put16(v + 6, to_half(1)), put32(v + 8, direction(turned(c.normal))), put32(v + 12, direction(turned(c.a))), put16(v + 16, to_half(c.u)), put16(v + 18, to_half(c.v));
        std::copy_n(v, 8, &s.corners[k * 8]);
    }
    Bytes set = f.read(mesh + ".res");
    const std::size_t box = set.size() - 32; // the box round it, how many bytes, 0
    const Mesh was(f.read(name));
    std::size_t old = 12, now = 12;
    for (const Mesh::Part &q : was.parts) old += q.corners.size() + q.faces.size() * 2;
    for (const Mesh::Part &q : m.parts) now += q.corners.size() + q.faces.size() * 2;
    need(set.size() > 40 && be32(&set[box + 24]) == old, mesh + " is not as known");
    for (std::size_t q = 0; q < 3; ++q) put_float(&set[box + q * 4], lo[q]), put_float(&set[box + 12 + q * 4], hi[q]);
    put32(&set[box + 24], std::uint32_t(now));
    f.put(name, m.write()), f.put(mesh + ".res", std::move(set));
}

// ---------------------------------------------------------------------------------------------------- pictures

// The Kar98k is the Japanese scout's rifle as it is, with the darker wood of a German one: the player's own picture, recoloured where
// the small picture of its surfaces says wood.
inline Bytes darker_wood(const Bytes &file, const Bytes &masks, std::size_t colour)
{
    Picture p = read_picture(file);
    const Picture m = read_picture(masks);
    const auto wood = [&](float u, float v) {
        const float x = std::clamp(u * float(m.w) - .5f, 0.f, float(m.w - 1)), y = std::clamp(v * float(m.h) - .5f, 0.f, float(m.h - 1));
        const int x0 = int(x), y0 = int(y), x1 = std::min(x0 + 1, m.w - 1), y1 = std::min(y0 + 1, m.h - 1);
        const auto a = [&](int i, int j) { return float(m.at(i, j)[colour]); };
        const float s = (a(x0, y0) * (1 - x + float(x0)) + a(x1, y0) * (x - float(x0))) * (1 - y + float(y0)) + (a(x0, y1) * (1 - x + float(x0)) + a(x1, y1) * (x - float(x0))) * (y - float(y0));
        return std::clamp((170 - s) / 85, 0.f, 1.f);
    };
    for (int y = 0; y < p.h; ++y)
        for (int x = 0; x < p.w; ++x)
        {
            const float w = wood((float(x) + .5f) / float(p.w), (float(y) + .5f) / float(p.h));
            if (w <= 0) continue;
            auto *c = &p.at(x, y)[0];
            const float light = (.3f * float(c[0]) + .59f * float(c[1]) + .11f * float(c[2])) / 142, deep = light * std::sqrt(std::max(light, 0.f)); // deeper grain than the light wood has
            const std::array<float, 3> to = {122, 80, 50};
            for (std::size_t q = 0; q < 3; ++q) c[q] = std::uint8_t(std::clamp(float(c[q]) * (1 - w) + to[q] * deep * w, 0.f, 255.f) + .5f);
        }
    return write_picture(file, std::move(p));
}

// One of the three colours of a shared small picture says for one gun where it is metal (255) and where wood (0).
inline void metal(Files &f, const std::string &name, std::size_t colour, const std::string &map)
{
    Picture p = read_picture(f.read(name));
    const Map m(ours()[map]);
    for (int y = 0; y < p.h; ++y)
        for (int x = 0; x < p.w; ++x) p.at(x, y)[colour] = std::uint8_t(m.at((float(x) + .5f) / float(p.w), (float(y) + .5f) / float(p.h), 0) + .5f);
    f.put(name, write_picture(f.read(name), std::move(p)));
}

// ---------------------------------------------------------------------------------------------------- movements

inline std::uint32_t sum(const std::uint8_t *p, std::size_t n) // the same that Granny and zip files have
{
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t k = 0; k < 256; ++k)
        {
            std::uint32_t c = k;
            for (int b = 0; b < 8; ++b) c = c & 1 ? 0xedb88320u ^ c >> 1 : c >> 1;
            t[k] = c;
        }
        return t;
    }();
    std::uint32_t c = ~0u;
    for (std::size_t k = 0; k < n; ++k) c = table[(c ^ p[k]) & 255] ^ c >> 8;
    return ~c;
}

// A file of the game with our list of places and numbers worked in (make_guns.py, "Moves").
inline Bytes moved(Bytes b, const Bytes &list)
{
    need(list.size() >= 12 && be32(&list[0]) == sum(b.data(), b.size()), "a movement is not as known");
    const std::size_t granny = be32(&list[4]), many = be32(&list[8]);
    need(list.size() >= 12 + many * 12, "a movement of ours is broken");
    for (std::size_t k = 0; k < many; ++k)
    {
        const std::uint8_t *o = &list[12 + k * 12];
        const std::size_t at = be32(o);
        need(at + 4 <= b.size(), "a movement of ours is broken");
        be32(o + 4) ? put_float(&b[at], float_at(&b[at]) + float_at(o + 8)) : put32(&b[at], be32(o + 8));
    }
    b.insert(b.end(), list.begin() + std::ptrdiff_t(12 + many * 12), list.end());
    if (granny) put32(&b[granny + 0x28], sum(&b[granny + 0x68], b.size() - granny - 0x68));
    return b;
}

// How a soldier seen from outside holds something is also in its tree of movements: where the weapon's bone is from the shoulder, for each
// direction he aims in. `name` lists which numbers of the other tree go where (make_guns.py, "stance"). Same lengths, nothing else changes.
inline Bytes stance(Bytes to, const Bytes &from, const std::string &name)
{
    const Bytes &list = ours()[name];
    need(list.size() >= 12 && be32(&list[0]) == sum(to.data(), to.size()) && be32(&list[4]) == sum(from.data(), from.size()), "a tree of movements is not as known");
    const std::size_t many = be32(&list[8]);
    need(list.size() == 12 + many * 12, "a stance of ours is broken");
    for (std::size_t k = 0; k < many; ++k)
    {
        const std::uint8_t *o = &list[12 + k * 12];
        const std::size_t at = be32(o), source = be32(o + 4), n = be32(o + 8);
        need(at + n <= to.size() && source + n <= from.size(), "a stance of ours is broken");
        std::copy_n(&from[source], n, &to[at]);
    }
    return to;
}

// A gun whose hands belong elsewhere than its forerunner's takes the movements of one that is held as it is, under the forerunner's
// names: the MP40 the Thompson's, with the left hand, the magazine and the flash where the MP40 has them, the P38 the M1911's, the German
// knife the long knife's. Each pair has the same times.
inline void movements(const std::string &folder, const Files &from, Files &to)
{
    std::vector<std::pair<std::string, Bytes>> done;
    for (const auto &[name, list] : ours().all())
        if (name.starts_with("moves/" + folder))
        {
            need(!list.empty() && list.size() > list[0], "a movement of ours is broken");
            const std::string other(list.begin() + 1, list.begin() + 1 + list[0]);
            done.emplace_back(name.substr(6), moved(from.read(other), Bytes(list.begin() + 1 + list[0], list.end())));
        }
    need(!done.empty(), "the movements of ours are missing");
    for (auto &[name, bytes] : done) to.put(name, std::move(bytes));
}

// ---------------------------------------------------------------------------------------------------- what the lead calls

// The files that are opened when somebody takes a gun: what he sees of it and his arms' movements.
struct ArmsOf { const char *gun; std::array<const char *, 2> others; };
inline constexpr ArmsOf kArms[] = {{"nambu100", {"thompson"}}, {"nambu_pistol", {"m1911a1"}}, {"jap_shingunto_knife", {"us_longknife_knife"}}, {"jap_type97_gren", {}}};
inline const std::string kMoves = "animations/weapons/handheld/";

inline void arms(const std::string &gun, Files &own, std::vector<Files> &others)
{
    const auto other = [&]() -> Files & { need(!others.empty(), "another gun's movements are missing"); return others[0]; };
    if (gun == "nambu100") remodel(own, own, kHand + "nambu100/nambu100_mesh", {{0, "mp40", 0}}), movements(kMoves + "nambu100/1p/", other(), own);
    if (gun == "nambu_pistol") movements(kMoves + "beach/jap_nambu_pistol/1p/", other(), own);
    if (gun == "jap_shingunto_knife") movements(kMoves + "beach/jap_shingunto_knife/1p/", other(), own);
    if (gun == "jap_type97_gren") remodel(own, own, kHand + "jap_type97_gren/jap_type97_gren_mesh", {{0, "stick", 0}});
}

inline void common(Files &f)
{
    const auto both = [&](const std::string &colour, const std::string &normal, const std::string &name) { f.put(kHand + colour + ".res", ours()[name + "/c"]), f.put(kHand + normal + ".res", ours()[name + "/n"]); };
    const auto places = [&](const std::string &file, const std::string &name) { f.put(kHand + file, moved(f.read(kHand + file), ours()["places/" + name])); }; // where its pieces lie when nobody holds it
    const std::string masks = kHand + "sharedtextures/materialmasks_";

    // MP40, for the Nambu 100
    remodel(f, f, kHand + "nambu100/nambu100_mesh3p", {{0, "mp40", 0}});
    movements(kMoves + "nambu100/3p/", f, f), places("nambu100/nambu100.dbx", "nambu100");
    both("nambu100/textures/t_jap_nambu100_smg_d", "nambu100/textures/t_jap_nambu100_smg_n", "mp40"), metal(f, masks + "c.res", 1, "mp40/m");

    // Gewehr 43 with bayonet and rifle grenade, for the Type 5. Its picture of bumps lies under a name that no surface asks for (level).
    remodel(f, f, kHand + "jap_type5/jap_type5_mesh", {{0, "g43", 0}, {1, "stickhead", 0}, {2, "blades", 2}});
    both("jap_type5/textures/jap_type5_d", "us_longknife_knife/textures/longknife_n", "g43"), metal(f, masks + "a.res", 2, "g43/m");

    // Kar98k: the same rifle, darker wood
    const std::string k98 = kHand + "k98/textures/k98_cm.res";
    f.put(k98, darker_wood(f.read(k98), f.read(masks + "b.res"), 0));

    // Lee Enfield No.4 for the Garand, and with a telescope for the Springfield
    remodel(f, f, kHand + "m1garand/m1garand_mesh", {{0, "blades", 1}, {1, "no4", 0}, {2, "no4", 1}});
    both("m1garand/textures/us_garand_cm", "m1garand/textures/us_garand_nm", "no4"), metal(f, masks + "b.res", 1, "no4/m");
    remodel(f, f, kHand + "us_springfield1903/springfield_mesh", {{0, "no4t", 0}, {1, "no4t", 1, true}});
    both("us_springfield1903/textures/springfield_cm", "us_springfield1903/textures/springfield_nm", "no4t"), metal(f, masks + "b.res", 2, "no4t/m");

    // Walther P38 for the Nambu pistol
    remodel(f, f, kHand + "jap_nambu_pistol/jap_nambu_pistol_mesh_mesh", {{0, "p38", 0}});
    movements(kMoves + "beach/jap_nambu_pistol/3p/", f, f), places("jap_nambu_pistol/nambu_pistol.dbx", "nambu_pistol");
    both("jap_nambu_pistol/textures/pistol_d", "jap_nambu_pistol/textures/pistol_n", "p38");

    // The commando knife, whose picture serves the bayonets too, and the German close combat knife
    remodel(f, f, kHand + "us_longknife_knife/us_longknife_knife_mesh", {{0, "blades", 0}});
    f.put(kHand + "us_longknife_knife/textures/longknife_d.res", ours()["blades/c"]);
    remodel(f, f, kHand + "jap_shingunto_knife/jap_shingunto_knife_mesh", {{0, "knife", 0}});
    const std::string sword = kHand + "jap_shingunto_knife/jap_shingunto_knife_animtree3p.dbx"; // held before him in one hand, not over the head in both
    f.put(sword, stance(f.read(sword), f.read(kHand + "us_longknife_knife/us_longknife_knife_animtree3p.dbx"), "stance/knife"));
    movements(kMoves + "beach/jap_shingunto_knife/3p/", f, f), both("jap_shingunto_knife/textures/jap_shingunto_knife_dm", "jap_shingunto_knife/textures/jap_shingunto_knife_nm", "knife");

    // Hand grenades: the Mills bomb for the pineapple, the stick grenade for the Type 97
    const std::string flying = "objects/weapons/projectiles/handgrenade_beach/";
    remodel(f, f, kHand + "us_pineapple_gren/us_pineapple_mesh", {{0, "mills", 0}}), thrown(f, flying + "us_pineapple_projectile_mesh", "mills/0/0", .0145f);
    both("us_pineapple_gren/textures/pinapple_cm", "us_pineapple_gren/textures/pinapple_nm", "mills");
    remodel(f, f, kHand + "jap_type97_gren/jap_type97_gren_mesh3p", {{0, "stick", 0}}), thrown(f, flying + "jap_type97_gren_projectile_mesh", "stick/0/0", -.030f);
    both("jap_type97_gren/textures/t_jap_type97_grenade_d", "jap_type97_gren/textures/t_jap_type97_grenade_n", "stick");
}

// The Type 5 borrows its picture of bumps from the Garand. Both rifles are others here, so the German one's surface gets its own, which
// lies where the long knife's was: no surface of the game asks for that one.
inline void level(Files &files)
{
    namespace own = bf::reborn::large::own;
    const std::string rifle = kHand + "jap_type5/jap_type5_mesh", from = "us_garand_nm", to = "Objects/Weapons/Handheld/Beach/US_LongKnife_knife/Textures/longknife_N";
    std::vector<std::pair<std::string, Bytes>> put;
    for (const std::string &n : files.names("levels/", "/shaders/single.res"))
    {
        own::Shaders all(files.read(n));
        std::map<own::Key, const own::Shaders::Owner *> owner;
        for (const auto &o : all.owners) owner[o.key] = &o;
        std::map<std::uint32_t, std::uint32_t> made;
        int changed = 0;
        for (const auto &name : all.names[0])
        {
            const auto o = owner.find(name.key);
            if (o == owner.end() || !bf1943::lvl::Lower(name.text).starts_with(rifle)) continue;
            for (const std::uint16_t e : o->second->entries)
            {
                need(e < all.entries.size(), "the level's surfaces are not as known");
                Bytes &entry = all.entries[e];
                const std::uint32_t was = be32(&entry[44]);
                need(was < all.bindings.size() && all.bindings[was].size() > 24, "the level's surfaces are not as known");
                Bytes b = all.bindings[was];
                const std::size_t first = be32(&b[4]) - 4, many = b[23];
                need(first + many * 140 <= b.size(), "the level's surfaces are not as known");
                bool other = false;
                for (std::size_t k = 0; k < many; ++k)
                {
                    std::uint8_t *at = &b[first + k * 140 + 4];
                    const std::string has = bf1943::lvl::Lower(std::string(reinterpret_cast<const char *>(at), strnlen(reinterpret_cast<const char *>(at), 127)));
                    if (has.ends_with(from)) std::memset(at, 0, 128), std::memcpy(at, to.data(), to.size()), other = true;
                }
                if (!other) continue;
                const auto [it, fresh] = made.emplace(was, std::uint32_t(all.bindings.size()));
                if (fresh) all.bindings.push_back(std::move(b));
                put32(&entry[44], it->second), ++changed;
            }
        }
        if (changed) put.emplace_back(n, all.write());
    }
    need(!put.empty(), "the level has no surface of the Type 5");
    for (auto &[name, bytes] : put) files.put(name, std::move(bytes));
}

} // namespace bf::reborn::sides::guns
