// The M-COM Station (bf/reborn/rush_station.h): the pack in the program, and levels that get stations, are written, read back
// and looked at as the game will read them. Run by rush_station.py.
//
//   rush_station_test                                          the pack alone
//   rush_station_test COMMON TERRAIN LEVEL WRITE_TO            one level: its archive and its ground's, and the game's common one
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>

#include <bf/reborn/game/large_vehicles.h>
#include <bf/reborn/level_making.h>
#include <bf/reborn/player_file.h>
#include <bf/reborn/rush_layout.h>
#include <bf/reborn/rush_station.h>
#include <bf/reborn/start_parts.h>
#include <bf/reborn/unpack.h>

// The start of the program is not looked at here.
bf::reborn::ReadUnderWay::ReadUnderWay(const std::filesystem::path &, std::size_t) { (void)place_; }
bf::reborn::ReadUnderWay::~ReadUnderWay() {}

// The archives' builder asks these for the levels that a program keeps (level_making.cpp). Here none is kept: what is written goes
// to the disk, and no level is made on any thread.
namespace bf::reborn
{
bool put_in_place(const std::filesystem::path &fresh, const std::filesystem::path &file, std::error_code &error)
{
    std::filesystem::rename(fresh, file, error);
    return !error;
}
namespace level_making
{
Reads::Reads(const std::filesystem::path &) {}
Reads::~Reads() = default;
void Reads::entry(std::string_view, const std::uint8_t *, std::size_t) {}
Pace pace() { return {}; }
void keep_pace(const Pace &) {}
bool serves() { return false; }
bool memory_only() { return false; }
void keep(const std::filesystem::path &, std::vector<std::uint8_t>) {}
Kept kept(const std::filesystem::path &) { return nullptr; }
void forget(const std::filesystem::path &) {}
} // namespace level_making
} // namespace bf::reborn

namespace
{
namespace lvl = bf1943::lvl;
namespace rush = bf::reborn::rush;
namespace station = bf::reborn::rush::station;
using bf::reborn::large::be16, bf::reborn::large::be32, bf::reborn::large::bef;
using Bytes = std::vector<std::uint8_t>;
using namespace std::string_literals;

int bad = 0;
[[gnu::format(printf, 2, 3)]] void check(bool ok, const char *what, ...)
{
    if (ok || ++bad > 40) return;
    std::va_list a;
    va_start(a, what);
    std::printf("  WRONG: "), std::vprintf(what, a), std::printf("\n");
    va_end(a);
}
const std::string kOurs = "Objects/Rush/Station/";

// ---- the pack ----

struct Surface
{
    float at[3], scale, lo[3], hi[3], far;
    std::vector<std::array<float, 3>> points;
    std::vector<std::array<std::uint16_t, 3>> triangles;
    Bytes code;
};
std::map<std::string, std::pair<std::string, Bytes>> unpacked()
{
    Bytes raw;
    const auto packed = station::pack();
    check(bf::reborn::unpack_gzip(packed.data(), packed.size(), raw), "the pack cannot be unpacked");
    std::map<std::string, std::pair<std::string, Bytes>> files;
    size_t at = 4;
    const auto text = [&] { std::string s(reinterpret_cast<const char *>(&raw[at])); at += s.size() + 1; return s; };
    for (std::uint32_t left = be32(raw.data()); left; --left)
    {
        const std::string name = text(), type = text();
        const std::uint32_t n = be32(&raw.at(at));
        at += 4;
        check(files.emplace(name, std::pair(type, Bytes(raw.begin() + at, raw.begin() + at + n))).second, "%s is in the pack twice", name.c_str());
        at += n;
    }
    check(at == raw.size(), "the pack has more than it says");
    return files;
}
Surface surface(const Bytes &b)
{
    Surface s;
    const std::uint8_t *p = b.data();
    for (float &v : s.at) v = bef(p), p += 4;
    s.scale = bef(p), p += 4;
    for (float &v : s.lo) v = bef(p), p += 4;
    for (float &v : s.hi) v = bef(p), p += 4;
    s.far = bef(p);
    s.points.resize(be32(p + 4)), s.triangles.resize(be32(p + 8)), s.code.resize(be32(p + 12)), p += 16;
    for (auto &q : s.points) for (float &v : q) v = bef(p), p += 4;
    for (auto &q : s.triangles) for (auto &v : q) v = be16(p), p += 2;
    std::copy(p, p + s.code.size(), s.code.begin());
    check(p + s.code.size() == b.data() + b.size(), "a surface has another length");
    return s;
}
// What Havok's small code finds in a box: numbers of 24 bits from `at`, as its own walk reads them.
void find(const Bytes &c, size_t pc, std::array<long, 3> base, int s, const std::array<long, 3> &lo, const std::array<long, 3> &hi, std::set<int> &out)
{
    for (;;)
    {
        const int k = c.at(pc);
        const auto from = [&](int q, int v) { return base[size_t(q)] + (long(v) << s); };
        if (k >= 1 && k <= 4)
        {
            for (int q = 0; q < 3; ++q) base[size_t(q)] += long(c.at(pc + 1 + size_t(q))) << s;
            s -= k, pc += 4;
        }
        else if ((k >= 0x10 && k <= 0x12) || (k >= 0x23 && k <= 0x25))
        {
            const bool wide = k >= 0x23;
            const int q = k - (wide ? 0x23 : 0x10);
            const size_t to = pc + (wide ? 7 : 4), first = wide ? size_t(c.at(pc + 3)) << 8 | c.at(pc + 4) : 0, second = wide ? size_t(c.at(pc + 5)) << 8 | c.at(pc + 6) : c.at(pc + 3);
            if (hi[size_t(q)] >= from(q, c.at(pc + 2))) find(c, to + second, base, s, lo, hi, out);
            if (lo[size_t(q)] > from(q, c.at(pc + 1))) return;
            pc = to + first;
        }
        else if (k >= 0x26 && k <= 0x28)
        {
            const int q = k - 0x26;
            if (hi[size_t(q)] < from(q, c.at(pc + 1)) || lo[size_t(q)] > from(q, c.at(pc + 2))) return;
            pc += 3;
        }
        else
        {
            if (k >= 0x30 && k < 0x50) out.insert(k - 0x30);
            else if (k == 0x50) out.insert(c.at(pc + 1));
            else if (k == 0x51) out.insert(c.at(pc + 1) << 8 | c.at(pc + 2));
            else check(false, "an order %02x in a tree that nobody knows", k);
            return;
        }
    }
}
void look_at_surface(const std::string &name, const Surface &s)
{
    std::set<int> all;
    size_t most = 0;
    for (size_t t = 0; t < s.triangles.size(); ++t)
    {
        std::array<long, 3> lo, hi;
        for (size_t q = 0; q < 3; ++q)
        {
            float a = 1e9f, b = -1e9f;
            for (const std::uint16_t k : s.triangles[t]) a = std::min(a, s.points.at(k)[q]), b = std::max(b, s.points.at(k)[q]);
            check(a >= s.lo[q] - 1e-4f && b <= s.hi[q] + 1e-4f, "%s: triangle %zu is outside of its box", name.c_str(), t);
            lo[q] = std::lround((double(a) - s.at[q]) * s.scale), hi[q] = std::lround((double(b) - s.at[q]) * s.scale);
        }
        std::set<int> found;
        find(s.code, 0, {}, 16, lo, hi, found);
        check(found.count(int(t)) == 1, "%s: the tree does not find triangle %zu", name.c_str(), t);
        all.insert(found.begin(), found.end()), most = std::max(most, found.size());
    }
    check(all.size() == s.triangles.size() && *all.rbegin() == int(s.triangles.size()) - 1, "%s: the tree finds %zu of %zu triangles", name.c_str(), all.size(), s.triangles.size());
    std::printf("  %-16s %4zu points, %4zu triangles, tree of %5zu bytes, at most %3zu triangles for one of them\n", name.c_str(), s.points.size(), s.triangles.size(), s.code.size(), most);
}

// ---- a level ----

struct Level
{
    std::vector<lvl::OutEntry> files;
    std::map<std::string, size_t> by;
    std::string folder; // "wake_island_rush"
    lvl::Partition main;
    const Bytes *get(const std::string &name) const
    {
        const auto it = by.find(lvl::Lower(name));
        return it == by.end() ? nullptr : &files[it->second].bytes;
    }
};
bool load(Level &l, const std::filesystem::path &path)
{
    lvl::Archive a;
    if (!a.Load(path)) return false;
    for (const lvl::Entry &e : a.entries)
    {
        check(l.by.emplace(lvl::Lower(e.name), l.files.size()).second, "%s is there twice", e.name.c_str());
        l.files.push_back({e.name, e.type, a.Bytes(e)});
    }
    for (const lvl::OutEntry &f : l.files)
    {
        const std::string n = lvl::Lower(f.name);
        if (n.rfind("levels/", 0) != 0 || n.find('/', 7) != std::string::npos || !n.ends_with(".dbx")) continue;
        lvl::Partition p;
        if (p.Load(f.bytes) && p.level) l.folder = n.substr(7, n.size() - 11);
    }
    if (l.folder.empty()) return false;
    return l.main.Load(*l.get("levels/" + l.folder + ".dbx"));
}
double number(lvl::Node &n, const char *name)
{
    lvl::Node *f = lvl::Field(n, name);
    return f && f->bytes.size() == 4 ? double(bef(f->bytes.data())) : -12345;
}
// Every link of our files leads to a thing that is there, in our files, the level's or the common ones.
void look_at_links(const Level &l, const lvl::Archive &common)
{
    std::map<std::string, std::set<std::string>> things;
    const auto known = [&](const std::string &file) -> const std::set<std::string> * {
        const auto had = things.find(file);
        if (had != things.end()) return had->second.empty() ? nullptr : &had->second;
        std::set<std::string> &ids = things[file];
        const Bytes *own = l.get((file.rfind("emitters/", 0) == 0 ? "levels/" + l.folder + "/" : ""s) + file + ".dbx"); // a level has its emitters in its own folder
        lvl::Partition p;
        if (p.Load(own ? *own : common.Bytes(file + ".dbx"))) for (const auto &[id, k] : p.by) ids.insert(id);
        return ids.empty() ? nullptr : &ids;
    };
    int links = 0;
    std::set<std::string> ids;
    for (const lvl::OutEntry &f : l.files)
    {
        const std::string name = lvl::Lower(f.name);
        if (f.type != "<non-resource>" || name.find("rush/station/") == std::string::npos) continue;
        lvl::Partition p;
        check(p.Load(f.bytes) && !p.roots.empty() && !p.roots[0].children.empty(), "%s cannot be read", name.c_str());
        check(name == lvl::Lower(lvl::TextOf(p.roots[0].children[0], "Name")) + ".dbx" || name.find("emitters/") != std::string::npos, "%s has another name inside", name.c_str());
        check(p.by.count(lvl::Lower(lvl::AttrOr(p.roots[0], "primaryInstance"))) == 1, "%s has no first thing", name.c_str());
        for (const auto &[id, k] : p.by) check(ids.insert(id).second, "%s: the id %s is there twice", name.c_str(), id.c_str());
        const auto walk = [&](const auto &self, const lvl::Node &n) -> void {
            const std::string ref = lvl::Lower(lvl::AttrOr(n, "ref"));
            if (!ref.empty() && ref != "null" && lvl::AttrOr(n, "name") != "Shader")
            {
                ++links;
                const size_t cut = ref.rfind('/');
                if (cut == std::string::npos) check(p.by.count(ref) == 1, "%s: nothing at %s", name.c_str(), ref.c_str());
                else
                {
                    const auto *to = known(ref.substr(0, cut));
                    check(to && to->count(ref.substr(cut + 1)), "%s: nothing at %s", name.c_str(), ref.c_str());
                }
            }
            for (const lvl::Node &c : n.children) self(self, c);
        };
        walk(walk, p.roots[0]);
    }
    check(links > 40, "only %d links", links);
}
const std::string kNames[station::kObjects] = {"Station", "Station_Glass", "Station_Charge", "Station_Wreck"};
// The objects' data: three states each with numbers of its own, seen in those that rush_station.h says. The crate's embers begin
// when it is armed, and it alone blows up.
void look_at_states(const Level &l)
{
    std::set<float> healths;
    for (int o = 0; o < station::kObjects; ++o)
    {
        const char *name = kNames[o].c_str();
        const bool crate = o == station::kCrate;
        lvl::Partition p;
        if (const Bytes *b = l.get(kOurs + name + ".dbx"); !b || !p.Load(*b)) { check(false, "there is no %s", name); continue; }
        const auto parts = p.OfType("PartComponentData"), states = p.OfType("HealthStateData"), blasts = p.OfType("ExplosionEntityData");
        check(parts.size() == 1 && states.size() == station::kStates && blasts.size() == size_t(crate), "%s has %zu parts, %zu states, %zu blasts", name, parts.size(), states.size(), blasts.size());
        if (parts.size() != 1 || states.size() != station::kStates || blasts.size() != size_t(crate)) continue;
        std::vector<lvl::Node> &list = lvl::Field(*parts[0], "HealthStates")->children;
        check(list.size() == station::kStates, "the part of %s lists %zu states", name, list.size());
        for (int k = 0; k < int(list.size()); ++k)
        {
            lvl::Node &s = *p.Get(lvl::Lower(lvl::AttrOr(list[size_t(k)], "ref")));
            check(number(s, "Health") == float(station::health(o, k)), "%s: state %d begins at %g", name, k, number(s, "Health"));
            check(k == 0 || healths.insert(float(station::health(o, k))).second, "%s: state %d has a health that another one has", name, k);
            check(lvl::TextOf(s, "MeshName") == (station::shown(o, k) ? kNames[o] : ""), "%s: state %d shows '%s'", name, k, lvl::TextOf(s, "MeshName").c_str());
            check(lvl::Field(s, "Effects")->children.size() == (!crate ? 0 : k == station::kGone ? 4 : k == station::kLit ? 1 : 0), "%s: state %d starts %zu effects", name, k, lvl::Field(s, "Effects")->children.size());
            check((lvl::RefOf(s, "Explosion") == "null") == !(crate && k == station::kGone), "%s: state %d: %s", name, k, lvl::RefOf(s, "Explosion").c_str());
        }
        if (!crate) continue;
        lvl::Node &blast = *blasts[0];
        check(number(blast, "BlastDamage") == station::kBlastDamage && number(blast, "InnerBlastRadius") == station::kBlastInner && number(blast, "BlastRadius") == station::kBlastOuter &&
                  number(blast, "ShockwaveRadius") >= station::kBlastOuter && number(blast, "ShockwaveDamage") == 0,
              "the blast has other numbers");
        check(lvl::TextOf(blast, "Material") == "Large_explosion", "the blast is made of %s", lvl::TextOf(blast, "Material").c_str());
    }
    // In each state the crate or its wreck is there, never both, and the radios' steel with the crate.
    for (int k = 0; k < station::kStates; ++k)
        check(station::shown(station::kCrate, k) != station::shown(station::kWreck, k) && station::shown(station::kCrate, k) == (station::shown(station::kGlass, k) != station::shown(station::kCharge, k)), "state %d shows other things", k);
    // What a player's game starts by its name.
    std::vector<std::string> names = {station::kBurning, station::kSmoking};
    for (const int far : station::kFrom)
        for (const char *what : {"1", "2", "3", "4", ""}) names.push_back(station::seen_from(*what ? station::kFlash + std::string(what) : station::kFlicker, far));
    check(names.back() == station::seen_from(station::kFlicker, 1000) && names[2] == station::seen_from(station::kFlash + "1"s, 11.9) && names[7] == station::seen_from(station::kFlash + "1"s, 12), "the lamps for a distance are others");
    for (const std::string &name : names)
    {
        lvl::Partition p;
        const Bytes *b = l.get(name + ".dbx");
        check(b && p.Load(*b) && !p.OfType("EmitterEntityData").empty() && lvl::Lower(lvl::AttrOr(p.roots[0], "primaryInstance")) == lvl::IdOf(p.roots[0].children[0]) && lvl::AttrOr(p.roots[0].children[0], "type") == "Entity.EffectAsset",
              "there is no effect %s", name.c_str());
    }
}
// The collision's file as Havok reads it: our triangles and our trees at the ends of its links.
void look_at_collision(const Bytes *file, const Surface &h, const Surface &e, const std::string &name)
{
    if (!file) return check(false, "%s has no collision", name.c_str());
    check(be32(&(*file)[0]) == 1 && be32(&(*file)[4]) == 1 && be32(&(*file)[12]) == 1, "%s: the collision begins otherwise", name.c_str());
    for (size_t q = 0; q < 3; ++q) check(bef(&(*file)[16 + q * 4]) == e.lo[q] && bef(&(*file)[28 + q * 4]) == e.hi[q], "%s: the box is another", name.c_str());
    bf::reborn::large::Packed p(*file);
    const auto systems = p.of("hkPhysicsSystem");
    check(systems.size() == 1, "%s: %zu systems", name.c_str(), systems.size());
    const std::uint32_t bodies = p.to(systems.at(0) + 8);
    for (std::uint32_t b : {0u, 1u})
    {
        const Surface &s = b == 0 ? h : e;
        const std::uint32_t body = p.to(bodies + b * 4), tree = p.to(body + 16), mesh = p.to(tree + 20), code = p.to(tree + 24), storage = p.to(p.to(mesh + 0xC0));
        const auto is = [&](std::uint32_t at, const char *kind) {
            const auto of = p.of(kind);
            check(std::find(of.begin(), of.end(), at) != of.end(), "%s: body %u has no %s where it should be", name.c_str(), b, kind);
        };
        is(body, "hkRigidBody"), is(tree, "hkMoppBvTreeShape"), is(code, "hkMoppCode");
        const std::uint32_t points = p.to(storage + 8), faces = p.to(storage + 20);
        check(be32(&p.data[storage + 12]) == s.points.size() && be32(&p.data[storage + 24]) == 4 * s.triangles.size(), "%s: body %u has other numbers", name.c_str(), b);
        for (size_t k = 0; k < s.points.size(); ++k) for (size_t q = 0; q < 3; ++q) check(bef(&p.data[points + k * 16 + q * 4]) == s.points[k][q], "%s: a corner is wrong", name.c_str());
        for (size_t k = 0; k < s.triangles.size(); ++k) for (size_t q = 0; q < 3; ++q) check(be16(&p.data[faces + k * 8 + q * 2]) == s.triangles[k][q], "%s: a triangle is wrong", name.c_str());
        check(be32(&p.data[code + 36]) == s.code.size() && std::equal(s.code.begin(), s.code.end(), p.data.begin() + p.to(code + 32)), "%s: a tree is wrong", name.c_str());
        // The mesh's own two links into the storage lead to the same.
        for (const std::uint32_t o : {0x70u, 0xE0u}) check(be32(&p.data[mesh + o + 16]) == s.triangles.size() && be32(&p.data[mesh + o + 28]) == s.points.size(), "%s: a mesh counts otherwise", name.c_str());
    }
}
// Our own database of shaders: its lists end where the file ends, and all pictures that it names are there or the game's.
void look_at_shaders(const Level &l)
{
    const Bytes *b = l.get("Levels/Rush_Station/Shaders/Single.res");
    if (!b) return check(false, "there are no shaders of ours");
    int pictures = 0;
    for (const char *c : {"C", "N", "S", "M"})
    {
        const std::string name = kOurs + "Textures/Station_" + c;
        const auto at = std::search(b->begin(), b->end(), name.begin(), name.end());
        check(at != b->end() && l.get(name + ".res"), "the picture %s is not drawn or not there", name.c_str());
        pictures += at != b->end();
    }
    check(pictures == 4, "%d pictures", pictures);
    for (const char *old : {"Us_Shared/US_Items_", "Kitbags/Kit_Symbols"}) check(std::search(b->begin(), b->end(), old, old + std::strlen(old)) == b->end(), "a picture of the kit bags is still in our shaders");
    lvl::Partition groups;
    check(groups.Load(*l.get("levels/" + l.folder + "/shaders.dbx")), "the level's list of shaders cannot be read");
    int ours = 0;
    for (lvl::Node &g : lvl::Field(groups.roots[0].children[0], "Groups")->children) ours += lvl::TextOf(g, "Name") == "Levels/Rush_Station/Shaders/Single";
    check(ours == 1, "our shaders are listed %d times", ours);
}
void look_at_list(const Level &l)
{
    std::map<std::string, int> listed;
    for (const lvl::OutEntry &f : l.files)
        if (lvl::Lower(f.name).ends_with("/levelreferencedassetsdata.dbx"))
        {
            lvl::Partition p;
            check(p.Load(f.bytes), "the list of what the level loads cannot be read");
            for (const lvl::Node &n : lvl::Field(p.roots[0].children[0], "ReferencedAssets")->children) ++listed[lvl::Lower(n.text)];
        }
    for (const lvl::OutEntry &f : l.files)
    {
        std::string n = lvl::Lower(f.name);
        if (n.find("rush/station/") == std::string::npos || (f.type != "<non-resource>" && f.type != "XenonTexture")) continue;
        n = n.substr(0, n.rfind('.'));
        if (const size_t at = n.find("/emitters/"); at != std::string::npos) n = n.substr(at + 1);
        check(listed[n] == (n.ends_with("_mesh") ? 2 : 1), "%s is listed %d times", n.c_str(), listed[n]);
    }
}
struct Spot
{
    station::Place place;
    lvl::Tf at;
};
// The things in the world: the right model with the right letter at the right place, each with a number of its own.
std::vector<Spot> look_at_places(Level &l, const std::vector<station::Place> &want)
{
    std::map<std::int32_t, int> numbers;
    std::int32_t top = 0;
    std::vector<lvl::Node *> things[station::kObjects];
    std::set<std::string> objects;
    for (const lvl::Node &n : lvl::Field(*l.main.level, "Objects")->children) objects.insert(lvl::Lower(lvl::AttrOr(n, "ref")));
    for (lvl::Node *n : l.main.OfType("Entity.ReferenceObjectData"))
    {
        std::int32_t k = 0;
        lvl::IntOf(*n, "Enumeration", k);
        if (k != 0) ++numbers[k];
        top = std::max(top, k);
        const std::string to = lvl::RefOf(*n, "ReferencedObject");
        for (int o = 0; o < station::kObjects; ++o)
            if (to.rfind(lvl::Lower(kOurs + kNames[o]) + "/", 0) == 0) things[o].push_back(n);
    }
    for (int o = 0; o < station::kObjects; ++o)
        if (things[o].size() != want.size()) return check(false, "%s is there %zu times for %zu stations", kNames[o].c_str(), things[o].size(), want.size()), std::vector<Spot>{};
    for (const auto &[k, many] : numbers) check(many == 1, "the number %d is there %d times", k, many);
    check(top < 20000, "the highest number is %d", top);
    std::vector<Spot> out;
    for (size_t k = 0; k < want.size(); ++k)
    {
        const lvl::Tf at = lvl::GetTf(*things[station::kCrate][k]);
        for (int o = 0; o < station::kObjects; ++o)
        {
            lvl::Node *n = things[o][k];
            check(lvl::GetTf(*n) == at, "%s stands elsewhere than its crate", kNames[o].c_str());
            std::int32_t number = 0;
            lvl::IntOf(*n, "Enumeration", number);
            check(number > 0 && !numbers.count(number - 1) && !numbers.count(number + 1), "a station has the number %d", number); // its part has the next one
            check(objects.count(lvl::IdOf(*n)) == 1, "a station is not among the level's objects");
        }
        check(std::abs(at[12] - want[k].x) < .01 && std::abs(at[14] - want[k].z) < .01 && std::abs(at[13] - want[k].y) < 1.5, "station %zu is at %.2f %.2f %.2f", k, at[12], at[13], at[14]);
        for (int r = 0; r < 3; ++r)
            for (int s = 0; s <= r; ++s)
            {
                double d = 0;
                for (int q = 0; q < 3; ++q) d += at[size_t(r * 4 + q)] * at[size_t(s * 4 + q)];
                check(std::abs(d - (r == s)) < 1e-5, "station %zu is bent", k);
            }
        check(at[5] > std::cos(6.01 * 3.14159265 / 180), "station %zu leans %.1f degrees", k, std::acos(at[5]) * 180 / 3.14159265);
        // Its front looks where the plan says: forward is +z of the model at heading 0 and +x at 90.
        const double turn = std::atan2(at[8], at[10]) * 180 / 3.14159265, off = std::remainder(turn - want[k].heading, 360);
        check(std::abs(off) < 1, "station %zu looks to %.1f and not to %.1f", k, turn, want[k].heading);
        for (const int o : {station::kCrate, station::kWreck})
        {
            lvl::Partition mesh;
            check(mesh.Load(*l.get(kOurs + kNames[o] + "_Mesh.dbx")), "the mesh of %s cannot be read", kNames[o].c_str());
            const std::string look = lvl::RefOf(*things[o][k], "MeshShaderSet"), letter = want[k].b ? "station_b/" : "station_a/";
            lvl::Node *set = mesh.Get(look.substr(look.rfind('/') + 1));
            check(set && lvl::Field(*set, "SurfaceShaders")->children.size() == 1 && lvl::RefOf(lvl::Field(*set, "SurfaceShaders")->children[0], "Shader").find(letter) != std::string::npos,
                  "%s %zu has another letter", kNames[o].c_str(), k);
        }
        out.push_back({want[k], at});
    }
    return out;
}
} // namespace

int main(int argc, char **argv)
{
    std::printf("the pack %s, %zu bytes\n", station::pack_word(), station::pack().size());
    const auto files = unpacked();
    std::map<std::string, Surface> surfaces;
    for (const auto &[name, f] : files)
        if (f.first == "shape") surfaces[name] = surface(f.second), look_at_surface(name, surfaces[name]);
    check(surfaces.size() == 2 * station::kObjects && files.count("Station/lamps") == 1 && files.count("Station/japanese") == 1, "the pack has %zu surfaces", surfaces.size());
    if (argc < 5) return std::printf(bad ? "%d WRONG\n" : "all is well\n", bad), bad != 0;

    lvl::Archive common;
    if (!common.Load(argv[1])) return std::printf("%s cannot be read\n", argv[1]), 1;
    const station::Ground ground = station::ground_of(argv[2]);
    check(bool(ground), "the ground cannot be read");
    Level before;
    if (!ground || !load(before, argv[3])) return std::printf("%s cannot be read\n", argv[3]), 1;
    // Ten stations over the level, and one on something that is not the ground; then those of the mode's own plan.
    std::vector<station::Place> places;
    for (int k = 0; places.size() < 10 && k < 4000; ++k)
    {
        const double x = std::fmod(k * 137.5, 900) - 450, z = std::fmod(k * 211.3, 900) - 450, y = ground(x, z);
        if (std::hypot(ground(x + 1, z) - ground(x - 1, z), ground(x, z + 1) - ground(x, z - 1)) > .6) continue; // no cliffs
        places.push_back({x, y, z, std::fmod(k * 73.0, 360), places.size() % 2 == 1});
    }
    places.push_back({places[0].x + 5, places[0].y + 7, places[0].z, 90, false});
    const size_t made_up = places.size();
    for (const auto &[level, name] : {std::pair{"wake_island_s", "wake_island_rush"}, {"guadal_canal", "guadal_canal_rush"}, {"iwo_jima_s", "iwo_jima_rush"}})
        if (const rush::Plan *plan = before.folder == level ? rush::plan_of(name) : nullptr)
            for (const rush::Base &b : plan->bases)
                for (int k = 0; k < 2; ++k) places.push_back({b.station[size_t(k)].x, b.station[size_t(k)].y, b.station[size_t(k)].z, b.station[size_t(k)].heading, k == 1});
    // Three to five bases of two each, as rush_layout_test.cpp asks of every plan.
    const size_t planned = places.size() - made_up;
    check(planned >= 6 && planned <= 10 && planned % 2 == 0, "the plan has %zu stations", planned);

    std::vector<lvl::OutEntry> entries = before.files;
    std::string why;
    const auto now = [] { return std::chrono::steady_clock::now(); };
    const auto t0 = now();
    const bool done = station::put(entries, before.folder, places, common, ground, false, why);
    const double ms = std::chrono::duration<double, std::milli>(now() - t0).count();
    check(done, "not put in: %s", why.c_str());
    if (!done) return 1;
    size_t more = 0, was = 0;
    for (const lvl::OutEntry &e : entries) more += e.bytes.size();
    for (const lvl::OutEntry &e : before.files) was += e.bytes.size();
    std::printf("  %s: %zu files more, %.2f MB more, in %.0f ms\n", before.folder.c_str(), entries.size() - before.files.size(), double(more - was) / 1e6, ms);
    // A second time nothing is changed.
    std::vector<lvl::OutEntry> again = entries;
    check(!station::put(again, before.folder, places, common, ground, false, why) && again.size() == entries.size(), "stations were put in twice");
    // The same comes out each time.
    std::vector<lvl::OutEntry> twice = before.files;
    check(station::put(twice, before.folder, places, common, ground, false, why) && twice.size() == entries.size(), "not a second time: %s", why.c_str());
    for (size_t k = 0; k < std::min(twice.size(), entries.size()); ++k) check(twice[k].name == entries[k].name && twice[k].bytes == entries[k].bytes, "%s comes out different", entries[k].name.c_str());
    // Where Japan defends, one picture is another, and nothing else.
    std::vector<lvl::OutEntry> theirs = before.files;
    check(station::put(theirs, before.folder, places, common, ground, true, why) && theirs.size() == entries.size(), "not with Japanese words: %s", why.c_str());
    size_t other = 0;
    for (size_t k = 0; k < std::min(theirs.size(), entries.size()); ++k)
        if (theirs[k].bytes != entries[k].bytes) ++other, check(theirs[k].name == kOurs + "Textures/Station_C.res" && theirs[k].bytes.size() == entries[k].bytes.size(), "with Japanese words %s is another", theirs[k].name.c_str());
    check(other == 1, "with Japanese words %zu files are others", other);

    const std::filesystem::path out = argv[4];
    if (!lvl::WriteArchive(out, entries)) return std::printf("%s cannot be written\n", argv[4]), 1;
    Level l;
    if (!load(l, out)) return std::printf("what was written cannot be read\n"), 1;
    check(l.files.size() == entries.size() && l.folder == before.folder, "the archive came back otherwise");
    size_t same = 0;
    for (const lvl::OutEntry &f : before.files) same += l.get(f.name) && *l.get(f.name) == f.bytes;
    check(same == before.files.size() - 3, "%zu of the level's %zu files are as they were", same, before.files.size());
    look_at_links(l, common), look_at_list(l), look_at_shaders(l);
    look_at_states(l);
    for (const std::string &one : kNames) look_at_collision(l.get(kOurs + one + "_Havok.res"), surfaces[one + "/h"], surfaces[one + "/e"], one);
    double deepest = 0, highest = -9, wire[3][2] = {{9, -9}, {9, -9}, {9, -9}};
    size_t looked = 0;
    for (const Spot &s : look_at_places(l, places))
    {
        const bool planned = looked++ >= made_up;
        // On a house's floor or a bridge it stands level at the height it was given, and not as the ground lies.
        const double raised = s.place.y - ground(s.place.x, s.place.z);
        const bool lifted = raised > .036 || raised < -1;
        // The reel beside the crate, and two places of the wire that runs from it into the ground: how far over the ground.
        constexpr float kWire[3][2] = {{1.13F, .235F}, {1.42F, .52F}, {1.69F, .91F}};
        for (int k = 0; k < 3; ++k)
        {
            const double u = kWire[k][0], v = kWire[k][1], over = s.at[13] + u * s.at[1] + v * s.at[9] - ground(s.at[12] + u * s.at[0] + v * s.at[8], s.at[14] + u * s.at[2] + v * s.at[10]);
            if (planned && !lifted) wire[k][0] = std::min(wire[k][0], over), wire[k][1] = std::max(wire[k][1], over);
        }
        // No corner of the crate's floor over what it stands on.
        const Surface &h = surfaces["Station/h"];
        for (const float u : {h.lo[0], 0.f, h.hi[0]})
            for (const float v : {h.lo[2], 0.f, h.hi[2]})
            {
                const double x = s.at[12] + u * s.at[0] + v * s.at[8], y = s.at[13] + u * s.at[1] + v * s.at[9], z = s.at[14] + u * s.at[2] + v * s.at[10], over = y - ground(x, z);
                if (lifted) check(std::abs(y - s.place.y) < .01, "a station that is not on the ground is not level");
                else highest = std::max(highest, over), deepest = std::min(deepest, over);
            }
    }
    check(highest < .03, "a crate's floor is %.2f m over the ground", highest);
    std::printf("  on the plan's places the reel is %.2f to %.2f m over the ground, its wire %.2f to %.2f and %.2f to %.2f\n", wire[0][0], wire[0][1], wire[1][0], wire[1][1], wire[2][0], wire[2][1]);
    std::printf("  the crates' floors are between %.2f m under the ground and %.2f m over it\n", -deepest, highest);
    std::printf(bad ? "%d WRONG\n" : "all is well\n", bad);
    return bad != 0;
}
