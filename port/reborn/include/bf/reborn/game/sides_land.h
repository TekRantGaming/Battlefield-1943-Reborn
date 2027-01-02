// The two sides on the Isle of Arran (docs/r2d/sides.md): what drives. A Panzer IV stands in the place of the Chi-Ha and a
// Kuebelwagen in the place of the Kurogane, both modelled for Reborn (data/sides/make_land.py), and the Sherman and the Willys are
// the player's own, painted over.
//
// A vehicle's pieces keep their numbers and sit at the game's own joints, and its collision, seats and weapons are not touched: so
// each new body was built into the shape of the old one.
#pragma once

#include "sides_files.h"
#include "sides_mesh.h"
#include "sides_picture.h"

#include "arran_war.h"
#include "own_things.h"

#include "../../../../data/sides/land.h" // its text changes with the pack, so this is compiled again

BF_SIDES_PACK(land, BF_SIDES_LAND_MADE)

namespace bf::reborn::sides::land
{

inline std::string word() { return std::string("3 ") + BF_SIDES_LAND_MADE; } // counts up when this file makes something else

// The sizes that a model's list holds (CompositeMeshSet): of every level its box and its bytes, of every piece its box. `now` has
// the same of ours, a level after the other: six numbers, the bytes, how many pieces, six numbers each. `level`: whose of ours.
inline Bytes sized(const Bytes &list, const Bytes &now, const std::vector<std::uint32_t> &level)
{
    Bytes out = list;
    std::size_t at = 5;
    const auto room = [&](std::size_t n) { need(at + n <= out.size(), "a list of a model ends too early"); };
    const auto text = [&] {
        while (room(1), out[at]) ++at;
        ++at;
    };
    need(out.size() > 16 && be32(&out[0]) == 0x2a && now.size() >= 4, "a list of a model is of another kind");
    text();
    room(4);
    const std::uint32_t levels = be32(&out[at]), ours = be32(&now[0]);
    need(levels == level.size(), "a model has another count of distances");
    at += 4;
    for (const std::uint32_t k : level)
    {
        room(3);
        const unsigned parts = out[at + 1], sets = out[at + 2];
        at += 3;
        for (unsigned s = 0; s < sets * (parts + 1); ++s) text();
        room(37);
        const std::uint32_t pieces = be32(&out[at + 33]), size = 32 + pieces * 24;
        need(k < ours && (now.size() - 4) % size == 0 && (now.size() - 4) / size == ours, "a model has another count of pieces");
        const std::uint8_t *from = &now[4 + std::size_t(k) * size];
        need(be32(from + 28) == pieces, "a model has another count of pieces");
        std::copy_n(from, 28, out.begin() + std::ptrdiff_t(at));
        at += 37;
        for (std::uint32_t p = 0; p < pieces; ++p)
        {
            room(4), at += 4;
            text();
            room(72);
            std::copy_n(from + 32 + 24 * std::size_t(p), 24, out.begin() + std::ptrdiff_t(at));
            at += 72;
        }
        room(24 * std::size_t(parts)), at += 24 * std::size_t(parts);
    }
    return out;
}

// A model of ours for a nearer distance than it was made for: its parts are named after the distance.
inline Bytes nearer(Bytes model, std::uint32_t from, std::uint32_t to)
{
    const std::string was = "lod" + std::to_string(from) + "|", now = "lod" + std::to_string(to) + "|";
    const auto names = model.begin() + std::ptrdiff_t(std::min<std::size_t>(model.size(), 400)); // the parts' list is at the beginning
    for (auto it = model.begin(); (it = std::search(it, names, was.begin(), was.end())) != names;) it = std::copy(now.begin(), now.end(), it);
    return model;
}

// The army's olive green of the player's own picture turned into the khaki brown of 1942 with its dark patches. Only what is
// olive is painted: wood, iron, rubber and leather stay. `patches`: where the dark ones lie, ours.
struct Box { int x0, y0, x1, y1; bool has(int x, int y) const { return x >= x0 && x < x1 && y >= y0 && y < y1; } };
inline void khaki(Picture &p, const Map &patches, const Box &keep)
{
    constexpr float kBrown[] = {95, 85, 57}, kDark[] = {47.5f, 50, 40}, kLight = 46; // the light of the original's plain paint
    picture::rows(p.h, [&](int y) {
        for (int x = 0; x < p.w; ++x)
        {
            if (keep.has(x, y)) continue;
            std::uint8_t *to = p.at(x, y);
            const float r = to[0], g = to[1], b = to[2];
            const float olive = std::clamp((g - b - 1.5f) / 4, 0.f, 1.f) * std::clamp((g * 1.12f + 2 - r) / 4, 0.f, 1.f);
            if (olive <= 0) continue;
            float light = (r * .3f + g * .59f + b * .11f) / kLight;
            if (light > 1.25f) light = 1.25f + (light - 1.25f) * .45f;
            const float dark = patches.at((float(x) + .5f) / float(p.w), (float(y) + .5f) / float(p.h), 0) / 255;
            for (int c = 0; c < 3; ++c) to[c] = std::uint8_t(std::clamp(float(to[c]) * (1 - olive) + (kBrown[c] * (1 - dark) + kDark[c] * dark) * light * olive + .5f, 0.f, 255.f));
        }
    });
}

// A sign of ours: u16 x, u16 y, then a Map with 4 numbers a point. `before`: the picture as it was, whose dirt it takes, or null.
inline void sign(Picture &p, const Bytes &ours, const Picture *before)
{
    need(ours.size() > 10, "a sign is broken");
    const int x0 = int(be16(&ours[0])), y0 = int(be16(&ours[2]));
    const Bytes rest(ours.begin() + 4, ours.end());
    const Map m(rest);
    need(m.channels == 4 && x0 + m.w <= p.w && y0 + m.h <= p.h, "a sign does not fit");
    for (int y = 0; y < m.h; ++y)
        for (int x = 0; x < m.w; ++x)
        {
            const std::uint8_t *from = m.data + (std::size_t(y) * std::size_t(m.w) + std::size_t(x)) * 4;
            std::uint8_t *to = p.at(x0 + x, y0 + y);
            float light = 1;
            if (before)
            {
                const std::uint8_t *b = before->at(x0 + x, y0 + y);
                light = std::clamp((float(b[0]) * .3f + float(b[1]) * .59f + float(b[2]) * .11f) / 46, .35f, 1.3f);
            }
            const float full = float(from[3]) / 255;
            for (int c = 0; c < 3; ++c) to[c] = std::uint8_t(std::clamp(float(to[c]) * (1 - full) + float(from[c]) * light * full + .5f, 0.f, 255.f));
        }
}

// The white stars, "U.S.A." and the American numbers go. What is written on boxes and on the fire extinguisher stays, and on the tank
// `number` too: a T and six figures is a British tank's number as well. They lie in a picture that other vehicles use as well, so each
// triangle that shows one of them gets the black corner of that picture instead, and what hangs together with it there too: else a
// triangle that shares a corner would be drawn across the whole picture. `at`: where a corner has its place in it.
inline Bytes without_stars(const Bytes &model, unsigned stride, std::size_t at, bool number)
{
    struct Area { float u0, v0, u1, v1; };
    const Area gone[] = {{.03f, .02f, .50f, .48f}, {.72f, .76f, .94f, .97f}, {.55f, .375f, .95f, .46f}, // star in its ring, star, U.S.A. A-3
                         {.66f, .285f, .83f, .335f}, {.60f, .51f, .91f, .565f}, {.11f, .745f, .35f, .795f}, // TP-35 (the jeep's bumper), R3L1C 47W (its bonnet), PA 33-21
                         {.63f, .64f, number ? .63f : .90f, .69f}}; // T 232274
    Mesh m(model);
    for (Mesh::Part &p : m.parts)
    {
        if (p.stride != stride || p.name.ends_with("_ZOnly") || p.name.ends_with("_HMG") || p.name.ends_with("_Glass")) continue;
        std::vector<char> off(p.corners.size() / stride);
        for (std::size_t f = 0; f < p.faces.size(); f += 3)
        {
            float u0 = 9, u1 = -9, v0 = 9, v1 = -9;
            for (std::size_t k = 0; k < 3; ++k)
            {
                const std::uint8_t *c = &p.corners[std::size_t(p.faces[f + k]) * stride + at];
                const float u = half_of(be16(c)), v = half_of(be16(c + 2));
                u0 = std::min(u0, u), u1 = std::max(u1, u), v0 = std::min(v0, v), v1 = std::max(v1, v);
            }
            const float down = std::floor((v0 + v1) / 2), side = std::floor((u0 + u1) / 2); // the picture repeats
            const bool seen = std::any_of(std::begin(gone), std::end(gone), [&](const Area &a) { return a.u0 < a.u1 && u0 - side < a.u1 && u1 - side > a.u0 && v0 - down < a.v1 && v1 - down > a.v0; });
            if (!seen || (u1 - u0) * (v1 - v0) < .0004f) continue;
            for (std::size_t k = 0; k < 3; ++k) off[std::size_t(p.faces[f + k])] = 1;
        }
        for (bool more = true; more;)
        {
            more = false;
            for (std::size_t f = 0; f < p.faces.size(); f += 3)
            {
                char &a = off[std::size_t(p.faces[f])], &b = off[std::size_t(p.faces[f + 1])], &c = off[std::size_t(p.faces[f + 2])];
                if ((a || b || c) && !(a && b && c)) a = b = c = 1, more = true;
            }
        }
        for (std::size_t c = 0; c < off.size(); ++c)
            if (off[c]) put16(&p.corners[c * stride + at], to_half(.01f)), put16(&p.corners[c * stride + at + 2], to_half(.01f));
    }
    return m.write();
}

// The flash of the Panzer's gun, as the others see it, stands at the end of its barrel: the Chi-Ha's is two metres shorter. The barrel
// (model/panzer, piece 26) ends 2.537 in front of its joint, and the gun of the game starts .309 behind that joint, on the same line.
// Shot, damage and time are other things of the same file and stay.
inline Bytes flash(const Bytes &file)
{
    namespace own = large::own;
    namespace lvl = bf1943::lvl;
    constexpr float kMuzzle = 2.537f + .309f;
    std::vector<lvl::Node> roots;
    need(lvl::ParseDbx(file, roots) && !roots.empty(), "the tank's gun could not be read");
    int set = 0;
    for (lvl::Node &root : roots) own::each(root, [&](lvl::Node &n) {
        if (n.tag != "instance" || own::kind(n) != "FiringFunctionData") return;
        lvl::Node &all = own::field(n, "FireEffects3p");
        need(all.children.size() == 1, "the tank's gun has other flashes than known");
        lvl::Node &place = own::field(all.children[0], "Offset");
        need(place.bytes.size() == 16 && std::all_of(place.bytes.begin(), place.bytes.begin() + 12, [](std::uint8_t b) { return b == 0; }), "the flash of the tank's gun is not where it was");
        put_float(&place.bytes[8], kMuzzle), ++set;
    });
    need(set == 1, "the tank's gun is not as known");
    return lvl::WriteDbx(roots);
}

inline void level(Files &files)
{
    const Pack pack(bf_sides_land_pack, bf_sides_land_pack_end);
    const std::string beach = "objects/vehicles/beach/";
    std::vector<std::pair<std::string, Bytes>> made;
    const auto model = [&](const std::string &to, const std::string &ours, const std::vector<std::uint32_t> &levels) {
        for (std::uint32_t k = 0; k < levels.size(); ++k)
        {
            const std::string file = to + "_lod" + std::to_string(k) + "_data.res";
            need(files.has(file), file + " is missing");
            made.emplace_back(file, nearer(pack[ours + "/lod" + std::to_string(levels[k])], levels[k], k));
        }
        made.emplace_back(to + ".res", sized(files.read(to + ".res"), pack[ours + "/sizes"], levels));
    };
    const auto picture = [&](const std::string &to, const std::string &ours) {
        need(files.read(to).size() == pack[ours].size(), to + " has another size");
        made.emplace_back(to, pack[ours]);
    };
    model(beach + "type97-chiha/chiha_mb_mesh", "panzer", {0, 1, 2, 3});
    picture(beach + "type97-chiha/textures/chiha_cm.res", "panzer/colour");
    picture(beach + "type97-chiha/textures/chiha_nm.res", "panzer/normal");
    // The island's own wrecks of it are copies of its model. They stand about burnt: the second distance is near enough.
    if (const std::string wreck = "objects/arran/wreck_type97/wreck_type97_mesh"; files.has(wreck + ".res")) model(wreck, "panzer", {1, 2, 3, 3});
    const std::string gun = beach + "type97-chiha/type97-chiha_cannon_firing.dbx";
    made.emplace_back(gun, flash(files.read(gun)));
    // The Kuebelwagen.
    model(beach + "kurogane/kurogane_mesh_mesh", "kubel", {0, 1, 2, 3});
    picture(beach + "kurogane/textures/kurogane_d.res", "kubel/colour");
    picture(beach + "kurogane/textures/kurogane_n.res", "kubel/normal");
    // The island's wrecks of that one too, in our own paint after the fire (as arran_war.h burns the others).
    if (const std::string wreck = "objects/arran/wreck_kurogane/wreck_kurogane_mesh", paint = "objects/arran/burnt/kurogane_d.res"; files.has(wreck + ".res") && files.has(paint))
    {
        model(wreck, "kubel", {1, 2, 3, 3});
        Bytes now = large::arran::war::burnt(pack["kubel/colour"], .6, 7, false);
        need(now.size() == files.read(paint).size(), paint + " has another size");
        made.emplace_back(paint, std::move(now));
    }
    // The Sherman with the red, white and red sign of 1942, and the Willys with the Union Jack in the place of the other flag.
    {
        const std::string file = beach + "m4-sherman/textures/us_sherman_1_cm_fb.res";
        const Picture before = read_picture(files.read(file));
        need(before.w == 2048 && before.h == 1024, file + " has another size");
        Picture now = before;
        khaki(now, Map(pack["sherman/patches"]), {150, 665, 255, 910});
        sign(now, pack["sherman/sign"], &before);
        made.emplace_back(file, write_picture(files.read(file), std::move(now)));
    }
    {
        const std::string file = beach + "willys-mb/textures/willys_dm.res";
        const Picture before = read_picture(files.read(file));
        need(before.w == 1024 && before.h == 1024, file + " has another size");
        Picture now = before;
        khaki(now, Map(pack["willys/patches"]), {});
        for (int y = 0; y < 228; ++y) // the spare wheel's rubber beside its rim keeps its grey
            for (int x = 753; x < now.w; ++x)
                if ((x - 847) * (x - 847) + (y - 133) * (y - 133) > 56 * 56)
                {
                    const std::uint8_t *b = before.at(x, y);
                    const float grey = float(b[0]) * .3f + float(b[1]) * .59f + float(b[2]) * .11f;
                    std::uint8_t *to = now.at(x, y);
                    to[0] = std::uint8_t(grey * .98f), to[1] = std::uint8_t(grey), to[2] = std::uint8_t(grey * .94f);
                }
        sign(now, pack["willys/sign"], nullptr);
        for (int y = 284; y < 338; ++y) // the red of the old flag's edge below it
            for (int x = 443; x < 500; ++x)
                if (std::uint8_t *to = now.at(x, y); to[0] > 60 && float(to[0]) > float(to[2]) * 1.6f) to[0] = std::uint8_t(to[0] * .85f), to[1] = std::uint8_t(to[1] * .25f), to[2] = std::uint8_t(to[2] * .3f);
        made.emplace_back(file, write_picture(files.read(file), std::move(now)));
    }
    for (int k = 0; k < 4; ++k)
    {
        const std::string lod = "_lod" + std::to_string(k) + "_data.res";
        for (const std::string &name : {beach + "m4-sherman/us_shermanm4_tank_mesh", std::string("objects/arran/wreck_sherman/wreck_sherman_mesh")})
            if (files.has(name + lod)) made.emplace_back(name + lod, without_stars(files.read(name + lod), 28, 20, true));
        made.emplace_back(beach + "willys-mb/willys-mb_mesh" + lod, without_stars(files.read(beach + "willys-mb/willys-mb_mesh" + lod), 44, 32, false));
    }
    for (auto &[name, bytes] : made) files.put(name, std::move(bytes));
}

} // namespace bf::reborn::sides::land
