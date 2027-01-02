// The two sides on the Isle of Arran (docs/r2d/sides.md): what flies and floats. A Spitfire stands in the place of the Corsair and a
// Bf 109 in the place of the Zero, both modelled for Reborn (data/sides/make_air.py). HMS Illustrious is the player's own American
// carrier painted over, with a White Ensign at the stern, and Graf Zeppelin the Japanese one with a tower of ours. The landing boat is the
// game's, once in British and once in German paint.
//
// A plane's pieces keep their numbers and sit at the game's own joints, and its collision, seats and weapons are not touched: so each
// was built into the shape of the old one.
#pragma once

#include <unordered_map>

#include "arran_war.h"
#include "own_things.h"
#include "sides_files.h"
#include "sides_mesh.h"
#include "sides_picture.h"

#include "../../../../data/sides/air.h" // its text changes with the pack, so this is compiled again

BF_SIDES_PACK(air, BF_SIDES_AIR_MADE)

namespace bf::reborn::sides::air
{

inline std::string word() { return std::string("2 ") + BF_SIDES_AIR_MADE; } // counts up when this file makes something else

inline constexpr const char *kBeach = "objects/vehicles/beach/";

// The sizes that a model's list holds (CompositeMeshSet): of every distance its box and its bytes, of every piece its box. `now` has
// the same of ours, a distance after the other: six numbers, the bytes, how many pieces, six numbers each.
inline Bytes sized(Bytes out, const Bytes &now)
{
    std::size_t at = 5, from = 0;
    const auto room = [&](std::size_t n) { need(at + n <= out.size(), "a list of a model ends too early"); };
    const auto text = [&] {
        while (room(1), out[at]) ++at;
        ++at;
    };
    need(out.size() > 16 && be32(&out[0]) == 0x2a, "a list of a model is of another kind");
    text(), room(4);
    for (std::uint32_t k = be32(&out[(at += 4) - 4]); k > 0; --k)
    {
        room(3);
        const unsigned parts = out[at + 1], sets = out[at + 2];
        at += 3;
        for (unsigned s = 0; s < sets * (parts + 1); ++s) text();
        room(37);
        const std::uint32_t pieces = be32(&out[at + 33]);
        need(from + 32 + pieces * std::size_t(24) <= now.size() && be32(&now[from + 28]) == pieces, "a model has another count of pieces");
        std::copy_n(&now[from], 28, &out[at]);
        at += 37, from += 32;
        for (std::uint32_t p = 0; p < pieces; ++p, from += 24)
        {
            room(4), at += 4;
            text(), room(72);
            std::copy_n(&now[from], 24, &out[at]);
            at += 72;
        }
        room(24 * std::size_t(parts)), at += 24 * std::size_t(parts);
    }
    need(from == now.size(), "a model has another count of distances");
    return out;
}

inline void common(Files &files)
{
    const Pack pack(bf_sides_air_pack, bf_sides_air_pack_end);
    std::vector<std::pair<std::string, Bytes>> made;
    const auto plane = [&](const std::string &model, const std::string &picture, const std::string &ours) {
        for (int k = 0; k < 4; ++k) made.emplace_back(model + "_lod" + std::to_string(k) + "_data.res", pack[ours + "/lod" + std::to_string(k)]);
        made.emplace_back(model + ".res", sized(files.read(model + ".res"), pack[ours + "/sizes"]));
        made.emplace_back(picture + "_cm.res", pack[ours + "/colour"]), made.emplace_back(picture + "_nm.res", pack[ours + "/normal"]);
    };
    const std::string beach = kBeach;
    plane(beach + "us_corsair/us_corsair_mesh", beach + "us_corsair/textures/corsair", "spit");
    plane(beach + "jap_zero_fighter/zero_fighter_mesh", beach + "jap_zero_fighter/textures/zero", "bf");
    for (const auto &[name, bytes] : made) need(files.has(name), name + " is missing");
    for (auto &[name, bytes] : made) files.put(name, std::move(bytes));
}

// ---- the carriers
//
// A carrier's surface is a stripe of plain colour, by the third place of a corner, times metal or wood and the baked shade, by the other
// two. Our picture stands in the place of the stripes, and each face gets its place in it by what colour it had and where it is:
//   points 0 to 300 from above the right side as it is seen from the side, 300 to 600 the left one (z from -125 to 125, y from 50 to -10)
//   604 to 988, 0 to 448 across the deck at the stern with the sign (x from 14 to -14, z from -89.2 to -113.2)
//   988 to 1024 plain colours, 36 points each, in the order of Role
struct Carrier
{
    bool us;
    float deck;                         // how high it lies
    std::array<std::uint8_t, 3> bottom, wood, line; // the game's own colours that tell what a face is
};
inline constexpr Carrier kUs{true, 13.2f, {166, 76, 49}, {123, 127, 128}, {243, 239, 222}}, kJapan{false, 16.15f, {205, 157, 106}, {210, 176, 115}, {249, 247, 240}};
enum class Role { grey, deck, line, edge, bottom, boot, dark, black, deck_edge };
inline constexpr float kSheet = 1024;

inline void place_of(const Carrier &ship, const std::array<std::array<float, 3>, 3> &p, const std::array<float, 3> &across, const std::uint8_t *colour, bool wooden, std::array<std::array<float, 2>, 3> &to)
{
    const auto near = [&](const std::array<std::uint8_t, 3> &c) { return std::abs(colour[0] - c[0]) < 9 && std::abs(colour[1] - c[1]) < 9 && std::abs(colour[2] - c[2]) < 9; };
    const float y = (p[0][1] + p[1][1] + p[2][1]) / 3, z = (p[0][2] + p[1][2] + p[2][2]) / 3, far = std::max({p[0][2], p[1][2], p[2][2]});
    const bool up = across[1] > .9f, top = up && std::fabs(y - ship.deck) < .2f;
    Role is = Role::grey;
    if (near(ship.bottom)) is = Role::bottom;
    else if (std::max({colour[0], colour[1], colour[2]}) < 70) is = Role::boot;
    else if (near(ship.wood)) is = Role::deck;
    else if (ship.us ? near(ship.line) : (near(ship.line) && top) || near({227, 0, 0})) is = Role::line;
    else if (!ship.us && near({109, 102, 92}) && up) is = Role::edge;
    // No numbers and no rising sun: at both ends the lines are deck.
    if (is == Role::line && top && (ship.us ? z < -84 || z > 94 : z < -94)) is = Role::deck;
    if (!ship.us && top && z < -94) is = Role::deck;
    if (top && is == Role::deck && far < -89)
    {
        for (std::size_t k = 0; k < 3; ++k) to[k] = {(14 - p[k][0]) / 28 * 448 / kSheet, (604 + (-89.2f - p[k][2]) / 24 * 384) / kSheet};
        return;
    }
    if (!up && is != Role::deck && is != Role::line && is != Role::edge)
    {
        const float from = p[0][0] + p[1][0] + p[2][0] > 0 ? 300 : 0;
        for (std::size_t k = 0; k < 3; ++k) to[k] = {std::clamp((p[k][2] + 125) / 250, 0.f, 1.f), (from + std::clamp((50 - p[k][1]) * 5, 1.f, 299.f)) / kSheet};
        return;
    }
    if (up && is == Role::grey) is = Role::edge;
    if (is == Role::edge && wooden) is = Role::deck_edge;
    to.fill({(float(is) * 36 + 18) / kSheet, 1006 / kSheet});
}

// A model of the game's with every face at its place in our picture. A corner that two faces now want at two places is made twice.
inline Bytes painted(const Bytes &model, const Carrier &ship, const Picture &stripes, const Bytes *more)
{
    Mesh m(model);
    Mesh::Part *fittings = nullptr;
    for (Mesh::Part &p : m.parts)
    {
        if (p.name.ends_with("_ZOnly")) continue;
        need(p.stride == 36, "a carrier's model is not as known");
        const char letter = p.name.back();
        if (letter == 'F') fittings = &p;
        Bytes corners;
        std::unordered_map<std::uint64_t, std::uint32_t> had;
        for (std::size_t f = 0; f < p.faces.size(); f += 3)
        {
            std::array<std::array<float, 3>, 3> at;
            float u = 0;
            for (std::size_t k = 0; k < 3; ++k) at[k] = p.place(p.faces[f + k]), u += half_of(be16(&p.corners[std::size_t(p.faces[f + k]) * 36 + 32])) / 3;
            std::array<float, 3> a, b, n;
            for (std::size_t q = 0; q < 3; ++q) a[q] = at[1][q] - at[0][q], b[q] = at[2][q] - at[0][q];
            n = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
            if (const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]); l > 0) for (float &v : n) v /= l;
            std::array<std::array<float, 2>, 3> to;
            place_of(ship, at, n, stripes.at(std::min(int((u - std::floor(u)) * float(stripes.w)), stripes.w - 1), stripes.h / 2), !ship.us && (letter == 'C' || letter == 'D'), to);
            for (std::size_t k = 0; k < 3; ++k)
            {
                const std::uint32_t place = to_half(to[k][0]) << 16 | to_half(to[k][1]), was = p.faces[f + k];
                const auto [it, fresh] = had.try_emplace(std::uint64_t(was) << 32 | place, std::uint32_t(corners.size() / 36));
                if (fresh) corners.insert(corners.end(), p.corners.begin() + std::ptrdiff_t(was) * 36, p.corners.begin() + std::ptrdiff_t(was) * 36 + 36), put32(&corners[corners.size() - 4], place);
                p.faces[f + k] = it->second;
            }
        }
        p.corners = std::move(corners);
    }
    if (more)
    {
        need(fittings != nullptr && more->size() > 4, "a carrier's model has no fittings");
        const std::uint32_t many = be32(&(*more)[0]), from = fittings->many();
        const std::size_t end = 4 + std::size_t(many) * 36;
        need(end <= more->size() && (more->size() - end) % 6 == 0, "a part of a ship is broken");
        fittings->corners.insert(fittings->corners.end(), more->begin() + 4, more->begin() + std::ptrdiff_t(end));
        for (std::size_t k = end; k < more->size(); k += 2) fittings->faces.push_back(from + be16(&(*more)[k]));
    }
    return m.write();
}

// The bytes of corners and faces that a model's file holds, as its list counts them.
inline std::uint32_t counted(const Bytes &model)
{
    const Mesh m(model);
    std::size_t n = 12;
    for (const Mesh::Part &p : m.parts) n += p.corners.size() + p.faces.size() * 2;
    return std::uint32_t(n);
}

// ---- the landing boats
//
// Both sides have the same boat, in the game too. (Its model knows two more sets of surfaces, one for each side, but the game never takes
// them: tried.) The British boat is the boat as it is, with its picture painted over. The German one is a copy of it, the vehicle, its
// wreck and its model, as the large map's bombers are: every number in them is the same, and the model's surface is drawn with a second
// picture. It lies where the second team gets its boat, and on the Japanese carrier's sides.
inline constexpr const char *kBoat = "Objects/Vehicles/Beach/LCVP-LandingCraft/";
inline constexpr const char *kGermanBoat = "Objects/Vehicles/Large/LCVP-Kriegsmarine";
inline constexpr const char *kBoatSet = "2cba0586-944b-11dd-9245-9ba26306f198";

// The boat's picture in another colour (`gain`, of the light itself), with a sign on the ramp and on both sides of the hull.
inline Bytes boat_picture(const Bytes &file, const std::array<float, 3> &gain, const Map &sign, float wide)
{
    Picture p = read_picture(file);
    need(p.w == 1024 && p.h == 1024, "the boat's picture is not as known");
    struct Spot { float u, v, high, least; }; // its middle, how much of the picture's height it takes, and how light the deepest shade leaves it
    constexpr std::array<Spot, 2> kSpots{{{.4f, .604f, .078f, .65f}, {.4405f, .203f, .05f, .3f}}};
    const auto light = [](float v) { return std::pow(v / 255, 2.2f); };
    std::array<float, 256> lit;
    for (std::size_t k = 0; k < 256; ++k) lit[k] = light(float(k));
    picture::rows(p.h, [&](int y) {
        for (int x = 0; x < p.w; ++x)
        {
            std::uint8_t *to = p.at(x, y);
            const float u = (float(x) + .5f) / 1024, v = (float(y) + .5f) / 1024, was = lit[to[1]];
            std::array<float, 3> c;
            for (std::size_t q = 0; q < 3; ++q) c[q] = lit[to[q]] * gain[q];
            for (const Spot &s : kSpots)
            {
                const float a = (u - s.u) / (s.high * wide) + .5f, b = (v - s.v) / s.high + .5f;
                if (a < 0 || a > 1 || b < 0 || b > 1) continue;
                const float full = sign.at(a, b, 3) / 255, worn = std::clamp(s.least + (1 - s.least) * was / .02f, s.least, 1.25f); // the ribs' shade and the dirt go on over it
                for (std::size_t q = 0; q < 3; ++q) c[q] = c[q] * (1 - full) + light(sign.at(a, b, int(q))) * worn * full;
            }
            for (std::size_t q = 0; q < 3; ++q) to[q] = std::uint8_t(std::clamp(std::pow(c[q], 1 / 2.2f) * 255 + .5f, 0.f, 255.f));
        }
    });
    return write_picture(file, std::move(p));
}

inline void boats(Files &files, const Pack &pack, std::vector<std::pair<std::string, Bytes>> &made, std::vector<bf1943::lvl::OutEntry> &more)
{
    namespace lvl = bf1943::lvl;
    namespace own = large::own;
    using lvl::Node;
    const std::string boat = kBoat, low = lvl::Lower(boat), surface = boat + "shaders/LCVP", mesh = boat + "gen_Landingcraft_Mesh", path = kGermanBoat, model = path + "_Mesh";
    const std::string picture = boat + "textures/Landingcraft_CM", second = std::string(kGermanBoat) + "_CM", old = low + "lcvp-landingcraft/";
    const Bytes &was = files.read(lvl::Lower(picture) + ".res");
    more.push_back({second + ".res", "XenonTexture", boat_picture(was, {1.5f, 1.56f, 1.68f}, Map(pack["boat/cross"]), 1)});
    made.emplace_back(lvl::Lower(picture) + ".res", boat_picture(was, {2.1f, 2.55f, 2.75f}, Map(pack["boat/jack"]), 1.75f));
    // The model.
    own::Copy shape(files.read(lvl::Lower(mesh) + ".dbx"), "the two sides", "german boat's model");
    Node &entry = shape.one("CompositeMeshAsset");
    own::set_text(entry, "Name", model), lvl::SetItems(entry, "ShaderSets", {lvl::Lower(mesh) + "/" + kBoatSet});
    std::erase_if(shape.roots[0].children, [&](const Node &n) { return n.tag == "instance" && own::kind(n) == "MeshShaderSetAsset"; });
    more.push_back({lvl::Lower(model) + ".dbx", "<non-resource>", shape.write()});
    const auto same = [&](const std::string &end) { const std::string from = lvl::Lower(mesh + end); more.push_back({model + end, files.type(from), files.read(from)}); };
    same(".res");
    for (int k = 0; k < 4; ++k) same("_lod" + std::to_string(k) + "_data.res"), same("_lod" + std::to_string(k) + "_Soot.res");
    // The level's programs draw it as the other one.
    std::size_t drawn = 0;
    for (const std::string &name : files.names("levels/", "/shaders/single.res"))
    {
        const auto before = std::find_if(made.begin(), made.end(), [&](const auto &m) { return m.first == name; }); // (the carriers' deck)
        own::Shaders s(before != made.end() ? before->second : files.read(name));
        const auto *like = s.owner_of(mesh + "/" + surface);
        if (!like) continue;
        own::Shaders::Owner mine{own::key_of(lvl::Lower(model + "/" + surface)), {}};
        for (const std::uint16_t e : std::vector<std::uint16_t>(like->entries))
        {
            Bytes entry = s.entries.at(e);
            if (const std::uint32_t b = be32(&entry[44]); b < s.bindings.size())
                s.bindings.push_back(own::with_pictures(s.bindings[b], {{picture, second}})), put32(&entry[44], std::uint32_t(s.bindings.size() - 1));
            need(s.entries.size() == s.records.size() && s.entries.size() < 65535, "the level's list of programs is not as known");
            Bytes record = s.records.at(e); // it begins with its surface's key, and its own key is made of it all
            std::copy(mine.key.begin(), mine.key.end(), record.begin());
            const own::Key key = own::key_of(std::string(reinterpret_cast<const char *>(record.data()), record.size()));
            std::copy(key.begin(), key.end(), entry.begin());
            s.entries.push_back(std::move(entry)), s.records.push_back(std::move(record)), mine.entries.push_back(std::uint16_t(s.entries.size() - 1));
        }
        for (auto &names : s.names) // the surfaces and the pieces, in the order of the letters, as the game has them
        {
            std::vector<own::Shaders::Name> fresh;
            for (const auto &n : names)
                if (const std::string l = lvl::Lower(n.text); l.starts_with(lvl::Lower(mesh) + "/") || l.starts_with(lvl::Lower(mesh) + "_lod"))
                    fresh.push_back({model + n.text.substr(mesh.size()), &names == &s.names[0] ? mine.key : n.key});
            for (auto &n : fresh) names.insert(std::find_if(names.begin(), names.end(), [&](const auto &o) { return lvl::Lower(o.text) > lvl::Lower(n.text); }), n);
        }
        s.owners.push_back(std::move(mine)), ++drawn;
        if (before != made.end()) before->second = s.write();
        else made.emplace_back(name, s.write());
    }
    need(drawn > 0, "the level does not draw the boat");
    // The vehicle and its wreck.
    const std::string shown = lvl::Lower(model) + "/" + lvl::IdOf(shape.one("CompositeMeshAsset")), lost = path + "_Wreck";
    own::Copy wreck(files.read(old.substr(0, old.size() - 1) + "_wreck.dbx"), "the two sides", "german boat's wreck"), craft(files.read(old.substr(0, old.size() - 1) + ".dbx"), "the two sides", "german boat");
    own::set_text(wreck.one("ObjectBlueprint"), "Name", lost), own::set_text(wreck.one("BangerEntityData"), "Name", lost), own::set_ref(wreck.one("BangerEntityData"), "Mesh", shown);
    own::set_text(craft.one("VehicleAsset"), "Name", path), own::set_ref(craft.one("VehicleEntityData"), "Mesh", shown);
    const std::string gone = old.substr(0, old.size() - 1) + "_wreck/", stays = lvl::Lower(lost) + "/";
    int wrecks = 0;
    own::each(craft.roots[0], [&](Node &n) {
        if (const std::string r = lvl::Lower(lvl::AttrOr(n, "ref")); r.starts_with(gone)) lvl::SetAttr(n, "ref", stays + wreck.now.at(r.substr(gone.size()))), ++wrecks;
    });
    need(wrecks > 0, "the boat's wreck is not as known");
    const std::string german_boat = lvl::Lower(path) + "/" + lvl::IdOf(craft.one("VehicleAsset"));
    more.push_back({lvl::Lower(path) + ".dbx", "<non-resource>", craft.write()}), more.push_back({lvl::Lower(lost) + ".dbx", "<non-resource>", wreck.write()});
    // Where it lies.
    int lie = 0;
    for (const std::string &name : files.names("levels/", ".dbx"))
    {
        if (name.find('/', 7) != std::string::npos) continue; // the levels themselves
        std::vector<Node> roots;
        need(lvl::ParseDbx(files.read(name), roots) && !roots.empty(), "the level could not be read");
        std::vector<std::array<double, 2>> ships;
        own::each(roots[0], [&](Node &n) {
            if (n.tag != "instance" || lvl::RefOf(n, "ReferencedObject").find("aircraftcarrier/jap_carrier/") == std::string::npos) return;
            const lvl::Tf m = lvl::GetTf(n);
            ships.push_back({m[12], m[14]});
        });
        int here = 0;
        own::each(roots[0], [&](Node &n) {
            if (n.tag != "instance" || own::kind(n) != "VehicleSpawnEntityData") return;
            Node &teams = own::field(n, "Vehicles");
            for (Node &t : teams.children)
                if (lvl::TextOf(t, "Team") == "Team2" && lvl::Lower(lvl::RefOf(t, "Vehicle")).starts_with(old)) own::set_ref(t, "Vehicle", german_boat), ++here;
            if (!teams.children.empty() || !lvl::Lower(lvl::RefOf(n, "Vehicle")).starts_with(old)) return;
            const lvl::Tf m = lvl::GetTf(n);
            for (const auto &at : ships)
                if (std::hypot(m[12] - at[0], m[14] - at[1]) < 140) { own::set_ref(n, "Vehicle", german_boat), ++here; break; }
        });
        if (here) made.emplace_back(name, lvl::WriteDbx(roots)), lie += here;
    }
    need(lie > 0, "the level has no boat for the Germans");
    int lists = 0;
    for (const std::string &name : files.names("levels/", "/levelreferencedassetsdata.dbx"))
    {
        std::vector<Node> roots;
        need(lvl::ParseDbx(files.read(name), roots) && !roots.empty() && !roots[0].children.empty(), "the list of what the level loads is not as known");
        for (const std::string &ours : {second, model, model, path, lost}) { Node x; x.tag = "item", x.kind = 2, x.text = ours, own::field(roots[0].children[0], "ReferencedAssets").children.push_back(std::move(x)); }
        made.emplace_back(name, lvl::WriteDbx(roots)), ++lists;
    }
    need(lists == 1, "the list of what the level loads is not as known");
}

// The shot down planes that lie on the island (arran_war.h) are copies of the game's model in a burnt paint, with its star and its sun.
// They are ours too, as burnt as they were. Each has the same pieces, so how they lie stays.
inline void shot_down(Files &files, const Pack &pack, std::vector<std::pair<std::string, Bytes>> &made)
{
    struct Plane { const char *wreck, *picture, *ours; };
    for (const Plane &p : {Plane{"wreck_corsair", "corsair_cm", "spit"}, Plane{"wreck_zero", "zero_cm", "bf"}})
    {
        const std::string model = std::string("objects/arran/") + p.wreck + "/" + p.wreck + "_mesh", picture = std::string("objects/arran/burnt/") + p.picture + ".res", ours = p.ours;
        if (!files.has(model + ".res")) continue; // (a layout without one)
        for (int k = 0; k < 4; ++k) made.emplace_back(model + "_lod" + std::to_string(k) + "_data.res", pack[ours + "/lod" + std::to_string(k)]);
        made.emplace_back(model + ".res", sized(files.read(model + ".res"), pack[ours + "/sizes"]));
        made.emplace_back(picture, large::arran::war::burnt(pack[ours + "/colour"], .5, 7, false));
    }
    // No burnt car or tank shows a star, a rising sun or the American flag: the burnt copies of the pictures of signs are empty, and a piece of
    // the burnt paint below it lies over the flag.
    const std::string burnt = "objects/arran/burnt/";
    for (const char *name : {"chiha_decals.res", "vehicledecals.res", "willys_decals.res"})
        if (files.has(burnt + name))
        {
            Bytes none = files.read(burnt + name);
            need(none.size() > 92 && be32(&none[8]) == 0, "a burnt picture of signs is not as known");
            std::fill(none.begin() + 92, none.end(), std::uint8_t(0));
            made.emplace_back(burnt + name, std::move(none));
        }
    if (const std::string jeep = burnt + "willys_dm.res"; files.has(jeep))
    {
        Picture now = read_picture(files.read(jeep));
        need(now.w == 512 && now.h == 512, jeep + " has another size");
        for (int y = 121; y < 145; ++y)
            for (int x = 210; x < 250; ++x) std::copy_n(now.at(225 + (x - 210) % 21, 147 + (y - 121) % 18), 4, now.at(x, y));
        made.emplace_back(jeep, write_picture(files.read(jeep), std::move(now)));
    }
}

// The game's two fighters are not hurt alike: a shell of an aircraft's cannon does .85 of its damage to the Corsair and all of it to the
// Zero. Here they are. (What a Corsair gets for touching the water, 20 and not the Zero's 15, stays.)
inline void same_damage(Files &files, std::vector<std::pair<std::string, Bytes>> &made)
{
    namespace own = large::own;
    namespace lvl = bf1943::lvl;
    using lvl::Node;
    constexpr const char *kShellOnCorsair = "1CC784DF-187F-424B-9DBE-78C59F75D4DE";
    int lists = 0;
    for (const std::string &name : files.names("levels/", "/materials_xenon.dbx"))
    {
        std::vector<Node> roots;
        need(lvl::ParseDbx(files.read(name), roots), "the level's table of damage is not as known");
        int here = 0;
        for (Node &root : roots) own::each(root, [&](Node &n) {
            const std::string *id = n.Attr("guid");
            Node *by = id && lvl::Lower(*id) == lvl::Lower(kShellOnCorsair) ? lvl::Field(n, "DamageProtectionMultiplier") : nullptr;
            if (!by) return;
            need(by->bytes.size() == 4 && std::abs(float_at(by->bytes.data()) - .85f) < .001f, "what a shell does to the Corsair is not as known");
            put_float(by->bytes.data(), 1), ++here;
        });
        if (here) made.emplace_back(name, lvl::WriteDbx(roots)), lists += here;
    }
    need(lists == 1, "the level's table of damage does not know the Corsair");
}

inline void level(Files &files)
{
    const Pack pack(bf_sides_air_pack, bf_sides_air_pack_end);
    std::vector<std::pair<std::string, Bytes>> made;
    std::vector<bf1943::lvl::OutEntry> more;
    const std::string dock = std::string(kBeach) + "aircraftcarrier/";
    const auto carrier = [&](const std::string &name, const std::string &picture, const Carrier &ship, const std::string &ours) {
        const std::string model = dock + name;
        const Picture stripes = read_picture(files.read(dock + "textures/" + picture));
        Bytes list = files.read(model + ".res");
        std::size_t at = 0;
        for (int k = 0; k < 3; ++k)
        {
            const std::string file = model + "_lod" + std::to_string(k) + "_data.res";
            const Bytes &was = files.read(file);
            const Bytes *more = ship.us ? k < 2 ? &pack["ensign"] : nullptr : &pack["tower/lod" + std::to_string(k)];
            Bytes now = painted(was, ship, stripes, more);
            std::array<std::uint8_t, 4> old;
            put32(old.data(), counted(was));
            const auto it = std::search(list.begin() + std::ptrdiff_t(at), list.end(), old.begin(), old.end());
            need(it != list.end() && it - list.begin() >= 24, "a carrier's list of models is not as known");
            at = std::size_t(it - list.begin());
            put32(&list[at], counted(now));
            if (more) // the box holds what came to it
                for (std::uint32_t c = be32(&(*more)[0]), i = 0; i < c; ++i)
                    for (std::size_t q = 0; q < 3; ++q)
                    {
                        const float v = float_at(&(*more)[4 + std::size_t(i) * 36 + q * 4]);
                        std::uint8_t *lo = &list[at - 24 + q * 4], *hi = &list[at - 12 + q * 4];
                        if (v < float_at(lo)) put_float(lo, v);
                        if (v > float_at(hi)) put_float(hi, v);
                    }
            at += 4, made.emplace_back(file, std::move(now));
        }
        made.emplace_back(model + ".res", std::move(list)), made.emplace_back(dock + "textures/" + picture, pack["ship/" + ours]);
    };
    carrier("us_carrier_mesh", "colorpick_02.res", kUs, "gb");
    carrier("jap_carrier_mesh", "colorpick_01.res", kJapan, "de");
    // The British deck is steel: its surfaces take the picture of the hull's metal in the place of the wood.
    const std::string textures = "Objects/Vehicles/Beach/AircraftCarrier/Textures/";
    const std::vector<large::own::Pair> steel_for_wood{{textures + "wood", textures + "Hull_Metal_02"}, {"Objects/Beach_Objects/Trenches/Textures/Trench_wood_01_N", "Textures/Metal/MetalPaint_t02_Nm"}};
    std::size_t steel = 0;
    for (const std::string &name : files.names("levels/", "/shaders/single.res"))
    {
        bool here = false;
        large::own::Shaders s(files.read(name));
        for (const char letter : {'C', 'D', 'G'})
        {
            const auto *deck = s.owner_of(std::string("Objects/Vehicles/Beach/AircraftCarrier/US_Carrier_Mesh/Objects/Vehicles/Beach/AircraftCarrier/Shaders/US_") + letter);
            if (!deck) continue;
            std::unordered_map<std::uint32_t, std::uint32_t> had;
            for (const std::uint16_t e : deck->entries)
            {
                std::uint8_t *block = &s.entries.at(e)[44];
                const std::uint32_t was = be32(block);
                if (was >= s.bindings.size()) continue;
                here = true;
                if (const auto it = had.find(was); it != had.end()) { put32(block, it->second); continue; }
                s.bindings.push_back(large::own::with_pictures(s.bindings[be32(block)], steel_for_wood));
                put32(block, had[was] = std::uint32_t(s.bindings.size() - 1));
            }
        }
        if (here) made.emplace_back(name, s.write()), ++steel;
    }
    need(steel > 0, "the level does not know the American carrier's deck");
    boats(files, pack, made, more);
    shot_down(files, pack, made);
    same_damage(files, made);
    for (const auto &[name, bytes] : made) need(files.has(name), name + " is missing");
    for (const auto &f : more) need(!files.has(bf1943::lvl::Lower(f.name)), f.name + " is there already");
    for (auto &[name, bytes] : made) files.put(name, std::move(bytes));
    for (auto &f : more) files.add(f.name, f.type, std::move(f.bytes));
}

} // namespace bf::reborn::sides::air
