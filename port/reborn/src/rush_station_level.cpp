// The M-COM Station put into a level's archive (rush_station.h, docs/r2d/rush.md). No game memory in here.
//
// Four objects of the game at each station's place, each with one part and three states (rush_station.h): the crate, the glasses of
// its lamps, the charge and the wreck. Their models, pictures and the surfaces of their collision are ours and come packed with
// the program. What only the game's files can give is made here from the player's own, so none of it is shipped:
//
//   the partitions     copies of the explosive oil drum's (common archive), with ids, names and numbers of our own
//   the collision      the drum's packed file of Havok 4.6 with our triangles, our trees and our material in it
//   the drawing        the programs of the kit bags that lie on the ground, under our names and with our pictures: a small
//                      database of shaders that the game joins with the level's own
//   the lamps          a soft light that every level has, made red and small: one flash for each pace of the alarm, a quick one
//                      for its end, and an ember for as long as the station is armed
//   the fire           the fire and the smoke of the level's own burning places, made smaller
//
// All steps are copies and whole numbers, so every PC makes the same bytes.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

#include <bf/reborn/game/large_vehicles.h> // Packed: a packed file of Havok, taken apart
#include <bf/reborn/rush_station.h>
#include <bf/reborn/unpack.h>

#include "level_build.h"

namespace bf::reborn::rush::station
{
namespace
{

using namespace std::string_literals;
namespace lvl = bf1943::lvl;
using large::be16, large::be32, large::bef, large::Bytes, large::need, large::put32, large::set32, large::setf;
using lvl::Lower, lvl::Node, lvl::OutEntry;

// ---- names ----

const std::string kFolder = "Objects/Rush/Station/", kPictures = kFolder + "Textures/Station_", kShaders = "Levels/Rush_Station/Shaders/Single";
const std::string kDrum = "objects/street_objects/oildrumexplosive_t01v01_br_dy/oildrumexplosive_t01v01_br_dy";
// What our lights and fires are made from, each in every one of our levels: the light at an airfield, a soft round picture; the fire
// and the two smokes of burning places. These four stand under a level's own folder. And a burning place, with the fire's sound.
const std::string kSoft = "emitters/gameplay/positionlight/emitter_poslight_big", kFire = "emitters/firesmoke/heavyfire/m/emitter_heavyfire_m_fire_01";
const std::string kThick = "emitters/firesmoke/smokepillardense/emitter_smokepillardense_m_01", kThin = "emitters/firesmoke/smokepillarsoft/emitter_smokepillarsoft_m_01";
const std::string kBurningPlace = "effects/firesmoke/heavyfire/effect_heavyfire_m_01";
const std::string kLods = "systems/mesh/objectslodsettings_1/30f14f56-6d6c-4158-99d1-52467972a47f"; // 80, 140, 200, 300 and 500 m
// What each object is to a bullet: how a hit on it looks and sounds. The radios' cases belong to the glasses and to the charge, one of
// which is always there with the crate.
const std::string kMaterials[kObjects] = {"Wood_Furniture", "Metal_Light", "Metal_Light", "Wood_Furniture"};
const std::string kModels[kObjects] = {"Station", "Station_Glass", "Station_Charge", "Station_Wreck"};
// What is seen and heard when the crate goes: all in the common archive, and every level loads them.
const std::string kBlast = "effects/detonations/gasexplosionground/effect_gasexplosionground_xl_01/2ce94f94-972f-4336-b58a-37f7105e8a77";
const std::string kSoot = "Decals/ExplosionSootTemplate", kBlastMaterial = "Large_explosion";
const std::string kWood = "effects/destruction/generic/object/debris/wood/";
const std::string kBroken[4] = {"effects/destruction/generic/object/effect_destruction_object_l_01/1d57ed73-0f75-4084-a826-b52169e066d2",
                                kWood + "effect_woodenboard_grey_01/04f1c44a-40eb-4661-9a4f-5f8e4b0c3311",
                                kWood + "effect_woodenboard_grey_01/04f1c44a-40eb-4661-9a4f-5f8e4b0c3311",
                                kWood + "effect_woodensplinter_grey_01/3eba1aeb-6d75-42e8-a2e0-128477bc1180"};
// The kit bags' three materials differ in one word: which colour of the mask they read. So one set of pictures has three looks.
struct Look
{
    const char *surface, *kit;
};
constexpr Look kLooks[] = {{"Station_A", "US_Infantry"}, {"Station_B", "US_Rifleman"}, {"Station_Burnt", "US_Scout"}};
const std::string kKit = "Characters/Beach/3P/Kitbags/US_Pickup_Mesh/Characters/Beach/3P/Kitbags/shaders/";
// The kit bags' pictures and ours in their place: normal, colour, mask, specular.
const std::array<std::string, 2> kSwap[] = {{"Characters/Beach/3P/Us_Shared/US_Items_Normal", kPictures + "N"},
                                            {"Characters/Beach/3P/Us_Shared/US_Items_Color", kPictures + "C"},
                                            {"Characters/Beach/3P/Kitbags/Kit_Symbols", kPictures + "M"},
                                            {"Characters/Beach/3P/Us_Shared/US_Items_Spec", kPictures + "S"}};
using Key = std::array<std::uint8_t, 16>;
constexpr Key kMainCorner = {0x99, 0xea, 0x64, 0xa1, 0xab, 0xf2, 0x53, 0x12, 0x79, 0x2f, 0xf4, 0x05, 0x5a, 0xd3, 0x9e, 0x21};
constexpr Key kDepthCorner = {0xcf, 0x43, 0x50, 0xf7, 0xb8, 0x7c, 0x66, 0x54, 0xb5, 0xcb, 0xbe, 0x91, 0x7f, 0xac, 0x5c, 0x9b};

std::string id(const std::string &label) { return lvl::Guid("rush station", label); } // small letters, as a reference has it
std::string last(const std::string &name) { return name.substr(name.rfind('/') + 1); }
Key key_of(std::string_view text) // sixteen bytes that go by the text
{
    Key k;
    const std::string s = lvl::Guid("rush station key", std::string(text));
    size_t n = 0;
    const auto digit = [](char c) { return std::uint8_t(c <= '9' ? c - '0' : c - 'a' + 10); };
    for (size_t i = 0; i < s.size() && n < 32; ++i)
        if (s[i] != '-')
        {
            k[n / 2] = n % 2 == 0 ? std::uint8_t(digit(s[i]) << 4) : std::uint8_t(k[n / 2] | digit(s[i]));
            ++n;
        }
    return k;
}
std::uint32_t hash_of(const std::string &name) // as the game writes a part's and a material's name into a collision file
{
    std::uint32_t n = 5381;
    for (const char c : Lower(name)) n = n * 33 ^ std::uint8_t(c);
    return n;
}

// ---- reading a file from its beginning ----

struct Reader
{
    const Bytes &b;
    size_t at = 0;
    const std::uint8_t *raw(size_t n)
    {
        need(n <= b.size() && at <= b.size() - n, "a file ends early");
        at += n;
        return b.data() + (at - n);
    }
    Bytes bytes(size_t n)
    {
        const std::uint8_t *p = raw(n);
        return Bytes(p, p + n);
    }
    Key key()
    {
        Key k;
        std::memcpy(k.data(), raw(16), 16);
        return k;
    }
    std::uint8_t u8() { return *raw(1); }
    std::uint16_t u16() { return be16(raw(2)); }
    std::uint32_t u32() { return be32(raw(4)); }
    float number() { return bef(raw(4)); }
    std::string text()
    {
        const size_t from = at;
        while (u8() != 0) {}
        return std::string(reinterpret_cast<const char *>(b.data() + from), at - 1 - from);
    }
};
void put_text(Bytes &b, const std::string &s) { b.insert(b.end(), s.begin(), s.end()), b.push_back(0); }
void put_bytes(Bytes &b, const auto &more) { b.insert(b.end(), more.begin(), more.end()); }

// ---- the pack ----

struct Shape // one body's surface and the tree that finds its triangles
{
    float at[3], scale, lo[3], hi[3], far; // `far`: from the model's middle to its farthest corner
    std::uint32_t points, triangles;
    Bytes corners, faces, code; // 3 numbers, 3 whole numbers of 16 bits, Havok's code
};
struct Model
{
    std::string name; // "Station", also its only part's
    int levels = 0;   // of detail
    struct Set { std::string id, surface; };
    std::vector<Set> sets; // the looks that the mesh set names
    Shape h, e;            // what soldiers, vehicles and grenades meet, and what bullets meet
};
struct Pack
{
    std::vector<OutEntry> files; // ready as they are
    std::array<Model, kObjects> models;
    std::vector<std::array<float, 3>> lamps; // the middle of each glass: the large one on the lid, the small one, the one at the antenna's tip

    static Shape shape(const Bytes &b)
    {
        Shape s;
        Reader r{b};
        for (float &v : s.at) v = r.number();
        s.scale = r.number();
        for (float &v : s.lo) v = r.number();
        for (float &v : s.hi) v = r.number();
        s.far = r.number(), s.points = r.u32(), s.triangles = r.u32();
        const std::uint32_t code = r.u32();
        s.corners = r.bytes(size_t(s.points) * 12), s.faces = r.bytes(size_t(s.triangles) * 6), s.code = r.bytes(code);
        need(r.at == b.size(), "a surface in the pack is not as it should be");
        return s;
    }
    // A mesh set: the settings of its levels, then for each level its looks, a box and its size.
    static std::vector<Model::Set> looks(const Bytes &b, const std::string &mesh)
    {
        Reader r{b};
        need(r.u32() == 0x2A, "a mesh set in the pack is not as it should be");
        r.u8(), r.text(), r.u32(), r.u8();
        const int parts = r.u8(), sets = r.u8();
        std::vector<Model::Set> out;
        for (int s = 0; s < sets; ++s)
        {
            const std::string name = r.text();
            need(name.size() == mesh.size() + 37 && name.compare(0, mesh.size() + 1, mesh + "/") == 0, "a look in the pack is not as it should be");
            Model::Set set{Lower(name.substr(mesh.size() + 1)), ""};
            for (int p = 0; p < parts; ++p) set.surface = r.text();
            out.push_back(std::move(set));
        }
        return out;
    }
    explicit Pack(bool japanese)
    {
        Bytes raw;
        const auto packed = pack();
        need(unpack_gzip(packed.data(), packed.size(), raw), "the pack cannot be unpacked");
        Reader r{raw};
        std::map<std::string, Bytes> other;
        for (std::uint32_t left = r.u32(); left; --left)
        {
            const std::string name = r.text(), type = r.text();
            const std::uint32_t size = r.u32();
            Bytes b = r.bytes(size);
            if (type != "shape" && type != "lamps" && type != "difference") files.push_back({name, type, std::move(b)});
            else other[name] = std::move(b);
        }
        if (japanese) // the same picture with other words and another green: what differs goes into it
        {
            const auto picture = std::find_if(files.begin(), files.end(), [](const OutEntry &f) { return f.name == kPictures + "C.res"; });
            const Bytes &pieces = other["Station/japanese"];
            need(picture != files.end() && !pieces.empty(), "the Japanese words are not in the pack");
            Reader p{pieces};
            for (std::uint32_t left = p.u32(); left; --left)
            {
                const std::uint32_t at = p.u32(), size = p.u32();
                need(at <= picture->bytes.size() && size <= picture->bytes.size() - at, "the Japanese words are not as they should be");
                std::memcpy(picture->bytes.data() + at, p.raw(size), size);
            }
        }
        for (int o = 0; o < kObjects; ++o)
        {
            Model &m = models[size_t(o)];
            m.name = kModels[o];
            const std::string mesh = kFolder + m.name + "_Mesh";
            for (const OutEntry &f : files)
                if (f.name == mesh + ".res") m.sets = looks(f.bytes, mesh);
                else if (f.name.rfind(mesh + "_lod", 0) == 0 && f.type == "MeshData") ++m.levels;
            need(m.levels > 0 && m.sets.size() == (o == kCrate || o == kWreck ? 2u : 1u), "a model is not in the pack");
            m.h = shape(other[m.name + "/h"]), m.e = shape(other[m.name + "/e"]);
        }
        const Bytes &l = other["Station/lamps"];
        need(l.size() == 3 * 12, "the lamps are not in the pack");
        Reader places{l};
        for (size_t k = 0; k < l.size() / 12; ++k)
        {
            std::array<float, 3> p;
            for (float &v : p) v = places.number();
            lamps.push_back(p);
        }
    }
};

// ---- partitions ----

// A copy of one of the game's partitions whose things have ids of our own.
struct Copy
{
    std::vector<Node> roots;
    std::map<std::string, std::vector<Node>> of; // its instances by kind, as copies: what is wanted goes back in by `write`

    static std::string kind(const Node &n)
    {
        const std::string type = lvl::AttrOr(n, "type");
        return type.substr(type.rfind('.') + 1);
    }
    template <class F> static void each(Node &n, const F &f)
    {
        f(n);
        for (Node &c : n.children) each(c, f);
    }
    Copy(const Bytes &file, const std::string &label)
    {
        need(!file.empty() && lvl::ParseDbx(file, roots) && !roots.empty(), "a pattern of the game's was not found");
        std::unordered_map<std::string, std::string> now;
        std::map<std::string, int> many;
        Node &part = roots[0];
        for (const Node &n : part.children)
            if (n.tag == "instance") now[lvl::IdOf(n)] = id(label + "/" + kind(n) + " " + std::to_string(++many[kind(n)]));
        const auto first = now.find(Lower(lvl::AttrOr(part, "primaryInstance")));
        need(first != now.end(), "a pattern of the game's is not as known");
        lvl::SetAttr(part, "guid", lvl::Upper(id(label + "/partition"))), lvl::SetAttr(part, "primaryInstance", lvl::Upper(first->second));
        for (Node &n : part.children)
        {
            each(n, [&](Node &x) {
                if (const auto it = now.find(Lower(lvl::AttrOr(x, "ref"))); it != now.end()) lvl::SetAttr(x, "ref", it->second);
            });
            if (n.tag == "instance") lvl::SetAttr(n, "guid", lvl::Upper(now[lvl::IdOf(n)])), of[kind(n)].push_back(n);
        }
    }
    Node &one(const std::string &kind)
    {
        const auto it = of.find(kind);
        need(it != of.end(), "a pattern of the game's has other things than known");
        return it->second[0];
    }
    std::string first() const { return Lower(lvl::AttrOr(roots[0], "primaryInstance")); }
    std::vector<Node> in_order() // the things as they are now, in the order in which the file has them
    {
        std::vector<Node> things;
        std::map<std::string, size_t> next;
        for (const Node &n : roots[0].children) things.push_back(n.tag == "instance" ? of[kind(n)][next[kind(n)]++] : n);
        return things;
    }
    Bytes write(std::vector<Node> things)
    {
        roots[0].children = std::move(things);
        return lvl::WriteDbx(roots);
    }
};
Node &field(Node &n, const char *name)
{
    Node *f = lvl::Field(n, name);
    need(f != nullptr, "a thing of the game's has other fields than known");
    return *f;
}
Node &first_item(Node &n, const char *name)
{
    Node &f = field(n, name);
    need(!f.children.empty(), "a list of the game's is empty");
    return f.children[0];
}
// Fields that must be there: the level's helpers pass over a name that is not.
void set_text(Node &n, const char *name, const std::string &v) { field(n, name), lvl::SetText(n, name, v); }
void set_int(Node &n, const char *name, int v) { field(n, name), lvl::SetInt(n, name, v); }
void set_float(Node &n, const char *name, double v) { field(n, name), lvl::SetFloat(n, name, float(v)); }
void set_flag(Node &n, const char *name, bool v) { field(n, name), lvl::SetByte(n, name, v); }
void set_ref(Node &n, const char *name, const std::string &to) { lvl::SetAttr(field(n, name), "ref", to); }
void set_refs(Node &n, const char *name, const std::vector<std::string> &to) // each item a copy of the first
{
    const Node like = first_item(n, name);
    std::vector<Node> items;
    for (const std::string &r : to) items.push_back(like), lvl::SetAttr(items.back(), "ref", r);
    field(n, name).children = std::move(items);
}
void set_floats(Node &n, const char *name, std::initializer_list<double> v) // the first of them, the others stay
{
    Node &f = field(n, name);
    need(f.bytes.size() >= v.size() * 4, "a number of the game's is shorter than known");
    size_t at = 0;
    for (const double x : v) setf(&f.bytes[at], float(x)), at += 4;
}

struct Files // what goes into the level, and what its lists must know of it
{
    std::vector<OutEntry> list;
    std::map<std::string, std::string> looks; // "Station/Station_A" -> the reference that a placed crate chooses it by
    std::map<std::string, std::string> blueprints; // "Station" -> the reference to the object
    void add(const std::string &name, const std::string &type, Bytes b) { list.push_back({name, type, std::move(b)}); }
};

// ---- the collision ----

Bytes collision(const Bytes &drum, const std::string &part, const std::string &made_of, const Shape &h, const Shape &e)
{
    large::Packed p(drum);
    // The file's objects one after the other, each with the places in it that point at others of its own.
    struct Piece { std::uint32_t was; Bytes data; std::vector<std::array<std::uint32_t, 2>> inside; };
    std::vector<Piece> pieces;
    std::vector<std::uint32_t> starts;
    for (const auto &k : p.kinds) starts.push_back(k[0]);
    std::sort(starts.begin(), starts.end());
    need(!starts.empty() && starts[0] == 0, "the drum's collision is not as known");
    for (size_t k = 0; k < starts.size(); ++k)
    {
        const std::uint32_t from = starts[k], to = k + 1 < starts.size() ? starts[k + 1] : std::uint32_t(p.data.size());
        Piece piece{from, Bytes(p.data.begin() + from, p.data.begin() + to), {}};
        for (const auto &l : p.local) if (l[0] >= from && l[0] < to) piece.inside.push_back({l[0] - from, l[1] - from});
        pieces.push_back(std::move(piece));
    }
    const auto piece = [&](std::uint32_t at) -> Piece & {
        for (Piece &x : pieces) if (x.was == at) return x;
        throw std::runtime_error("the drum's collision is not as known");
    };
    const auto fill16 = [](Bytes &b) { while (b.size() & 15) b.push_back(0); };
    const auto systems = p.of("hkPhysicsSystem"), materials = p.of("HavokMaterial");
    need(systems.size() == 1 && materials.size() == 1, "the drum's collision is not as known");
    const std::uint32_t bodies = p.to(systems[0] + 8);
    for (const int b : {0, 1})
    {
        const Shape &s = b == 0 ? h : e;
        const std::uint32_t body = p.to(bodies + std::uint32_t(b) * 4), tree = p.to(body + 16), mesh = p.to(tree + 20), code = p.to(tree + 24),
                            storage = p.to(p.to(mesh + 0xC0));
        setf(&piece(body).data.at(0x150), s.far);
        Bytes &m = piece(mesh).data;
        need(m.size() >= 0x100 && piece(storage).data.size() >= 0x50 && piece(code).data.size() >= 0x30, "the drum's collision is not as known");
        for (size_t q = 0; q < 3; ++q) setf(&m[0x30 + q * 4], float((double(s.hi[q]) - s.lo[q]) / 2)), setf(&m[0x40 + q * 4], float((double(s.hi[q]) + s.lo[q]) / 2));
        for (const size_t o : {size_t(0x70), size_t(0xE0)}) set32(&m[o + 16], s.triangles), set32(&m[o + 28], s.points);
        Piece &st = piece(storage);
        st.data.resize(0x50);
        set32(&st.data[12], s.points), set32(&st.data[16], 0xC0000000u | s.points);
        set32(&st.data[24], 4 * s.triangles), set32(&st.data[28], 0xC0000000u | 4 * s.triangles);
        for (std::uint32_t k = 0; k < s.points; ++k) st.data.insert(st.data.end(), s.corners.begin() + k * 12, s.corners.begin() + k * 12 + 12), put32(st.data, 0);
        const std::uint32_t faces = std::uint32_t(st.data.size());
        for (std::uint32_t k = 0; k < s.triangles; ++k) st.data.insert(st.data.end(), s.faces.begin() + k * 6, s.faces.begin() + k * 6 + 6), st.data.push_back(0), st.data.push_back(0);
        fill16(st.data);
        const std::uint32_t rooms = std::uint32_t(st.data.size());
        st.data.resize(st.data.size() + 32);
        st.inside = {{8, 0x50}, {20, faces}, {44, rooms}, {56, rooms + 16}};
        Piece &c = piece(code);
        c.data.resize(0x30);
        for (size_t q = 0; q < 3; ++q) setf(&c.data[16 + q * 4], s.at[q]);
        setf(&c.data[28], s.scale);
        set32(&c.data[36], std::uint32_t(s.code.size())), set32(&c.data[40], 0xC0000000u | std::uint32_t(s.code.size()));
        put_bytes(c.data, s.code), fill16(c.data);
        c.inside = {{32, 0x30}};
    }
    Bytes &material = piece(materials[0]).data;
    material.resize(16), put_text(material, Lower(made_of)), fill16(material);
    // Everything at its new place.
    std::map<std::uint32_t, std::uint32_t> now;
    Bytes data;
    p.local.clear();
    for (Piece &x : pieces)
    {
        const std::uint32_t at = std::uint32_t(data.size());
        now[x.was] = at;
        for (const auto &l : x.inside) p.local.push_back({at + l[0], at + l[1]});
        put_bytes(data, x.data), fill16(data);
    }
    p.data = std::move(data);
    for (auto &g : p.global)
    {
        const auto in = std::prev(now.upper_bound(g[0])), to = now.find(g[2]);
        need(to != now.end(), "the drum's collision is not as known");
        g[0] = in->second + (g[0] - in->first), g[2] = to->second;
    }
    for (auto &k : p.kinds) k[0] = now.at(k[0]);
    // How the file begins: one part with its name, no joint, one box, what it is made of.
    Bytes head;
    put32(head, 1), put32(head, 1), put32(head, hash_of(part)), put32(head, 1);
    for (const float *v : {e.lo, e.hi}) for (size_t q = 0; q < 3; ++q) head.resize(head.size() + 4), setf(&head[head.size() - 4], v[q]);
    put32(head, 0x00000100), put32(head, 1), put32(head, 1), put32(head, hash_of(made_of));
    return p.write(head);
}

// ---- the shaders ----

// The whole of a database of shaders, as the game's levels have it.
struct Shaders
{
    struct Half { std::uint16_t n; Bytes b; };
    struct Program { Key key; Bytes code; std::uint32_t binding, half, word; Bytes corners; Bytes strides; }; // the last two of vertex programs
    struct Name { std::string text; Key key; };
    struct Owner { Key key; std::vector<std::uint16_t> entries; };
    std::uint32_t version = 0;
    std::uint8_t flag = 0;
    std::vector<Bytes> bindings, words, entries, records;
    std::vector<Half> halves;
    std::vector<Program> vertex, pixel;
    std::vector<std::pair<Key, Bytes>> corners;
    std::vector<Name> names[3];
    std::vector<Owner> owners;

    Shaders() = default;
    explicit Shaders(const Bytes &b)
    {
        Reader r{b};
        const auto each = [&](const auto &f) {
            const std::uint32_t n = r.u32();
            need(n < 200000, "the level's shaders are not as known");
            for (std::uint32_t k = 0; k < n; ++k) f();
        };
        version = r.u32(), flag = r.u8();
        need(version == 117, "the level's shaders have another version");
        const auto sized = [&](std::uint32_t with) {
            const std::uint32_t n = r.u32();
            need(n >= with, "the level's shaders are not as known");
            return r.bytes(n - with);
        };
        each([&] { bindings.push_back(sized(4)); });
        each([&] { const std::uint16_t n = r.u16(); halves.push_back({n, r.bytes((size_t(n) + 1) * 4 - 2)}); });
        each([&] { const std::uint32_t n = r.u32(); words.push_back(r.bytes(size_t(n) * 4)); });
        const auto program = [&] {
            Program p;
            p.key = r.key(), p.code = sized(0), p.binding = r.u32(), p.half = r.u32(), p.word = r.u32();
            return p;
        };
        each([&] {
            Program p = program();
            const std::uint32_t n = r.u32();
            p.corners = r.bytes(size_t(n) * 12), p.strides = r.bytes(16);
            vertex.push_back(std::move(p));
        });
        each([&] { pixel.push_back(program()); });
        each([&] { entries.push_back(r.bytes(48)); });
        each([&] { records.push_back(r.bytes(92)); });
        each([&] { const Key k = r.key(); corners.push_back({k, r.bytes(73)}); });
        for (auto &list : names) each([&] { std::string t = r.text(); list.push_back({std::move(t), r.key()}); });
        each([&] {
            Owner o{r.key(), {}};
            each([&] { o.entries.push_back(r.u16()); });
            owners.push_back(std::move(o));
        });
    }
    Bytes write() const
    {
        Bytes o;
        const auto many = [&](const auto &list) { put32(o, std::uint32_t(list.size())); };
        put32(o, version), o.push_back(flag);
        many(bindings);
        for (const Bytes &b : bindings) put32(o, std::uint32_t(b.size() + 4)), put_bytes(o, b);
        many(halves);
        for (const Half &h : halves) large::put16(o, h.n), put_bytes(o, h.b);
        many(words);
        for (const Bytes &b : words) put32(o, std::uint32_t(b.size() / 4)), put_bytes(o, b);
        const auto program = [&](const Program &p) { put_bytes(o, p.key), put32(o, std::uint32_t(p.code.size())), put_bytes(o, p.code), put32(o, p.binding), put32(o, p.half), put32(o, p.word); };
        many(vertex);
        for (const Program &p : vertex) program(p), put32(o, std::uint32_t(p.corners.size() / 12)), put_bytes(o, p.corners), put_bytes(o, p.strides);
        many(pixel);
        for (const Program &p : pixel) program(p);
        many(entries);
        for (const Bytes &b : entries) put_bytes(o, b);
        many(records);
        for (const Bytes &b : records) put_bytes(o, b);
        many(corners);
        for (const auto &[k, b] : corners) put_bytes(o, k), put_bytes(o, b);
        for (const auto &list : names)
        {
            many(list);
            for (const Name &n : list) put_text(o, n.text), put_bytes(o, n.key);
        }
        many(owners);
        for (const Owner &w : owners)
        {
            put_bytes(o, w.key), many(w.entries);
            for (const std::uint16_t e : w.entries) large::put16(o, e);
        }
        return o;
    }
    const Key *key_of_name(const std::string &name) const
    {
        for (const Name &n : names[0]) if (Lower(n.text) == Lower(name)) return &n.key;
        return nullptr;
    }
};
// The pictures' names in a block of bindings, ours for the kit bags'. (The block without the word of its size.)
Bytes with_our_pictures(Bytes b)
{
    need(b.size() > 24 && be32(&b[4]) >= 4, "the kit bags' shaders are not as known");
    const size_t from = be32(&b[4]) - 4, n = b[23];
    need(from + n * 140 <= b.size(), "the kit bags' shaders are not as known");
    for (size_t k = 0; k < n; ++k)
    {
        char *name = reinterpret_cast<char *>(&b[from + k * 140 + 4]);
        const std::string was(name, strnlen(name, 128));
        for (const auto &[old, ours] : kSwap)
            if (Lower(was) == Lower(old)) std::memset(name, 0, 128), std::memcpy(name, ours.data(), ours.size());
    }
    return b;
}
// The four ways in which a thing that stands still is drawn, of each of the three looks: depth of its copy for the depth,
// depth, light, light with a lamp near.
Bytes shaders_of_ours(const Shaders &level, const Pack &pack)
{
    Shaders s;
    s.version = level.version, s.flag = level.flag;
    std::map<std::pair<int, std::uint32_t>, std::uint32_t> had;
    const auto once = [&](int kind, std::uint32_t of, const auto &add) {
        const auto [it, fresh] = had.try_emplace({kind, of}, 0u);
        if (fresh) it->second = add();
        return it->second;
    };
    const auto put = [](auto &list, auto x) { list.push_back(std::move(x)); return std::uint32_t(list.size() - 1); };
    const auto binding = [&](std::uint32_t i) { return once(0, i, [&] { return put(s.bindings, level.bindings.at(i)); }); };
    const auto program = [&](int kind, const std::vector<Shaders::Program> &from, std::vector<Shaders::Program> &to, std::uint32_t i) {
        return once(kind, i, [&] {
            Shaders::Program p = from.at(i);
            p.binding = binding(p.binding), p.half = once(1, p.half, [&] { return put(s.halves, level.halves.at(p.half)); });
            p.word = once(2, p.word, [&] { return put(s.words, level.words.at(p.word)); });
            return put(to, std::move(p));
        });
    };
    for (const Model &m : pack.models)
        for (const Model::Set &set : m.sets)
        {
            const auto look = std::find_if(std::begin(kLooks), std::end(kLooks), [&](const Look &l) { return last(set.surface) == l.surface; });
            need(look != std::end(kLooks), "a look in the pack has a name that nobody knows");
            const Key *kit = level.key_of_name(kKit + look->kit);
            need(kit != nullptr, "the level does not know the kit bags");
            const auto owner = std::find_if(level.owners.begin(), level.owners.end(), [&](const Shaders::Owner &o) { return o.key == *kit; });
            need(owner != level.owners.end() && owner->entries.size() == 4, "the kit bags are drawn otherwise than known");
            const std::string name = kFolder + m.name + "_Mesh/" + set.surface;
            const Key key = key_of(Lower(name));
            Shaders::Owner mine{key, {}};
            for (const std::uint16_t e : owner->entries)
            {
                Bytes entry = level.entries.at(e), record = level.records.at(e);
                std::copy(key.begin(), key.end(), record.begin());
                std::uint32_t of[4]; // vertex program, pixel program, their two blocks of bindings
                for (size_t k = 0; k < 4; ++k) of[k] = be32(&entry[32 + k * 4]);
                of[0] = program(3, level.vertex, s.vertex, of[0]), of[1] = program(4, level.pixel, s.pixel, of[1]), of[2] = binding(of[2]);
                of[3] = once(5, of[3], [&] { return put(s.bindings, with_our_pictures(level.bindings.at(of[3]))); });
                for (size_t k = 0; k < 4; ++k) set32(&entry[32 + k * 4], of[k]);
                const Key own = key_of(std::string_view(reinterpret_cast<const char *>(record.data()), record.size()));
                std::copy(own.begin(), own.end(), entry.begin());
                mine.entries.push_back(std::uint16_t(s.entries.size()));
                s.entries.push_back(std::move(entry)), s.records.push_back(std::move(record));
            }
            s.names[0].push_back({name, key}), s.owners.push_back(std::move(mine));
        }
    for (const Model &m : pack.models)
        for (int k = 0; k < m.levels; ++k)
            for (const bool depth : {false, true})
                s.names[2].push_back({kFolder + m.name + "_Mesh_lod" + std::to_string(k) + "/" + m.name + (depth ? "_ZOnly" : "") + "/Standard", depth ? kDepthCorner : kMainCorner});
    for (auto &list : s.names) std::sort(list.begin(), list.end(), [](const Shaders::Name &a, const Shaders::Name &b) { return Lower(a.text) < Lower(b.text); });
    for (const auto &c : level.corners) if (c.first == kMainCorner || c.first == kDepthCorner) s.corners.push_back(c);
    need(s.corners.size() == 2, "the level does not know the corners of our models");
    return s.write();
}

// ---- its lights, its fire and its smoke ----

// One of the level's own emitters under a name of ours, with other numbers.
struct Emitter
{
    Copy c;
    std::string name;
    Emitter(const Bytes &like, const std::string &what) : c(like, "emitter " + what), name("Emitters/Rush/Station/" + what)
    {
        lvl::SetAttr(all(), "id", what), set_text(c.one("EmitterDocument"), "Name", name), set_text(all(), "Name", name);
    }
    Node &all() { return c.one("EmitterTemplateData"); }
    // What shapes a number over the life of a particle stands before the thing that sets it.
    Node &shape(const char *of)
    {
        const std::string r = lvl::RefOf(c.one(of), "Pre");
        for (auto &[kind, list] : c.of) for (Node &n : list) if (lvl::IdOf(n) == r) return n;
        throw std::runtime_error("an emitter of the game's is not as known");
    }
    // a x^3 + b x^2 + c x + d over its life, times a scale, and never more than `most`
    void curve(const char *of, std::initializer_list<double> k, double scale, double most)
    {
        Node &n = shape(of);
        set_floats(n, "Coefficients", k), set_float(n, "ScaleValue", scale), set_float(n, "MinClamp", 0), set_float(n, "MaxClamp", most);
    }
    // How many there are at the most, how many come in a second, how long each lives (seconds) and how large it is (metres).
    void amount(int most, double rate, double life, double size)
    {
        set_int(all(), "MaxCount", most), set_float(c.one("SpawnRateData"), "SpawnRate", rate);
        set_float(c.one("UpdateAgeData"), "Lifetime", life), set_float(c.one("SpawnSizeData"), "Size", size);
    }
    std::string add(Files &out, const std::string &folder) // returns its address
    {
        const std::string address = Lower(name) + "/" + lvl::IdOf(c.one("EmitterDocument"));
        out.add("levels/" + folder + "/" + Lower(name) + ".dbx", "<non-resource>", c.write(c.in_order()));
        return address;
    }
};

// A soft round light. One that flashes is full for three quarters of its life and then goes out, and what it throws on things
// near goes with it. One that glows is many that rise and fall one after the other.
struct Light
{
    std::string name;
    double size; // metres
    std::array<double, 3> colour;
    double most;       // how much it covers what is behind it, 1 is all
    double life;       // seconds
    double rate = 0;   // how many in a second. 0: one flash and no more
    double shines = 0; // on what is near
    bool steady = false;
};
std::string light(Files &out, const Bytes &soft, const std::string &folder, const Light &l)
{
    Emitter e(soft, l.name);
    Node &all = e.all();
    const bool once = l.rate == 0;
    e.amount(once ? 1 : 6, once ? 200 : l.rate, l.life, l.size);
    set_float(all, "Lifetime", once ? .1 : 0), set_int(all, "LifetimeFrameCount", 0), set_float(all, "AmbientLightBlendFactor", 0), set_float(all, "MinScreenArea", 0);
    set_flag(all, "ActAsPointLight", l.shines > 0), set_floats(all, "PointLightColor", {l.shines, .13 * l.shines, .1 * l.shines});
    set_float(all, "PointLightRadius", 4), set_floats(all, "PointLightIntensity", {0, -2.3, 0, 2.3});
    set_float(e.shape("SpawnSizeData"), "Min", 1), set_float(e.shape("SpawnSizeData"), "Max", 1);
    if (e.c.of.count("SpawnSpeedData")) for (Node &n : e.c.of["SpawnSpeedData"]) set_float(n, "Speed", 0);
    e.curve("UpdateSizeData", {0, 0, 0, 1}, 1, 1);
    Node &colour = e.shape("UpdateColorData");
    for (const char *end : {"Color0", "Color1"}) set_floats(colour, end, {l.colour[0], l.colour[1], l.colour[2]});
    set_floats(colour, "Coefficients", {0, 0, 0, 1});
    if (l.steady) e.curve("UpdateTransparencyData", {0, -4, 4, 0}, l.most / 2.6, l.most);
    else e.curve("UpdateTransparencyData", {0, -1, 0, 1}, 2.3 * l.most, l.most);
    return e.add(out, folder);
}

struct Source // of light, fire or smoke in an effect
{
    std::string emitter;
    std::array<double, 3> at;
};
std::string effect(Files &out, const Bytes &like, const std::string &name, const std::vector<Source> &sources, double far, bool sound) // returns its address
{
    Copy e(like, name);
    Node &asset = e.one("EffectAsset"), &entity = e.one("EffectEntityData");
    set_text(asset, "Name", name), lvl::SetAttr(entity, "id", last(name)), set_int(entity, "MaxInstanceCount", 12), set_float(entity, "CullDistance", far);
    lvl::SetAttr(e.roots[0], "primaryInstance", lvl::Upper(lvl::IdOf(asset))); // what the game finds by the file's name: this it can start
    std::vector<Node> things = {asset, entity};
    std::vector<std::string> parts;
    for (const Source &s : sources)
    {
        Node n = e.one("EmitterEntityData");
        lvl::SetAttr(n, "guid", lvl::Upper(id(name + "/source " + std::to_string(parts.size() + 1))));
        set_ref(n, "Emitter", s.emitter), lvl::SetTf(n, lvl::TfAt(s.at[0], s.at[1], s.at[2]));
        parts.push_back(lvl::IdOf(n)), things.push_back(std::move(n));
    }
    if (sound) parts.push_back(lvl::IdOf(e.one("SoundEntityData"))), things.push_back(e.one("SoundEntityData"));
    set_refs(things[1], "Components", parts);
    const std::string address = Lower(name) + "/" + lvl::IdOf(asset);
    out.add(Lower(name) + ".dbx", "<non-resource>", e.write(std::move(things)));
    return address;
}

std::array<double, 3> lamp_at(const Pack &pack, size_t k) { return {pack.lamps[k][0], pack.lamps[k][1], pack.lamps[k][2]}; }

// All effects that a player's game starts by their names (rush_station.h). They stand as the station does. Returns the one that the
// armed state starts by itself: its places count from the middle of the box that soldiers meet.
template <class Find> std::string effects(Files &out, const Find &of_level, const std::string &folder, const Pack &pack)
{
    const std::string own = "levels/" + folder + "/";
    const Bytes &soft = of_level(own + kSoft), &like = of_level(kBurningPlace);
    // A lamp is a small core as bright as its glass was large, and round it a wider halo, purely red, so that it never adds up to
    // white. The one at the tip is one size larger, to be seen over walls, and all are larger for those who are far away
    // (rush_station.h). A flash is a little longer than half of a turn of the alarm.
    constexpr std::array<double, 3> kCore = {2.4, .32, .16}, kHalo = {.9, .03, .01}, kEmber = {.3, .02, .01};
    constexpr double kCores[] = {.062, .1, .17, .27, .42}, kHalos[] = {.28, .36, .5, .9}, kGlare[] = {.36, .4, .36, .3};
    std::map<std::string, std::string> made; // each once, however many effects have it
    const auto lamp = [&](const std::string &what, const std::string &pace, double size, const std::array<double, 3> &colour, double most, double life, double rate, double shines = 0) {
        std::string &at = made[what + "_" + std::to_string(int(size * 1000 + .5)) + "_" + pace];
        if (at.empty()) at = light(out, soft, folder, {what + "_" + std::to_string(int(size * 1000 + .5)) + "_" + pace, size, colour, most, life, rate, shines});
        return at;
    };
    constexpr double kLives[4] = {.66, .50, .33, .20};
    for (size_t far = 0; far < kFrom.size(); ++far)
    {
        const std::array<double, 3> first = lamp_at(pack, 0), second = lamp_at(pack, 1), tip = lamp_at(pack, 2);
        for (size_t k = 0; k < 4; ++k)
        {
            const std::string pace = std::to_string(k + 1);
            const std::string core = lamp("Core", pace, kCores[far], kCore, 1, kLives[k], 0), halo = lamp("Halo", pace, kHalos[far], kHalo, kGlare[far], kLives[k], 0);
            std::vector<Source> all = {{halo, tip}, {lamp("Core", pace, kCores[far + 1], kCore, 1, kLives[k], 0), tip}};
            if (far < 3) all.insert(all.end(), {{lamp("Shine", pace, kHalos[far], kHalo, kGlare[far], kLives[k], 0, .35), first}, {halo, second}}); // the first one's light falls on what is near
            all.insert(all.end(), {{core, first}, {core, second}});
            effect(out, like, seen_from(kFlash + pace, kFrom[far]), all, 250, false);
        }
        effect(out, like, seen_from(kFlicker, kFrom[far]), {{lamp("Halo", "Quick", kHalos[far], kHalo, kGlare[far], .07, 8), tip}, {lamp("Core", "Quick", kCores[far + 1], kCore, 1, .07, 8), tip}}, 250, false);
    }
    const std::string coal = light(out, soft, folder, {"Coal", .09, {.9, .22, .03}, .7, .6, 7, 0, true});
    const std::vector<Source> coals = {{coal, {.24, .16, .12}}, {coal, {-.31, .12, -.08}}, {coal, {.02, .2, -.2}}, {coal, {-.12, .1, .3}}};
    {
        Emitter fire(of_level(own + kFire), "Fire"), smoke(of_level(own + kThick), "Smoke_Thick");
        fire.amount(32, 14, 1.4, .68), set_floats(fire.c.one("BoxEvaluatorData"), "Dimensions", {1, .1, .6});
        smoke.amount(50, 3.5, 12, 3.3), set_floats(smoke.c.one("BoxEvaluatorData"), "Dimensions", {1, .2, .8});
        std::vector<Source> all = {{fire.add(out, folder), {0, .1, 0}}, {smoke.add(out, folder), {0, .5, 0}}};
        all.insert(all.end(), coals.begin(), coals.end());
        effect(out, like, kBurning, all, 350, true);
    }
    {
        Emitter smoke(of_level(own + kThin), "Smoke_Thin");
        smoke.amount(30, 2.2, 10, 1.6);
        std::vector<Source> all = {{smoke.add(out, folder), {0, .2, 0}}};
        all.insert(all.end(), coals.begin(), coals.end());
        effect(out, like, kSmoking, all, 350, false);
    }
    const std::string ember = light(out, soft, folder, {"Ember", .055, kEmber, .8, .4, 10, 0, true});
    std::vector<Source> all;
    const Shape &box = pack.models[kCrate].h;
    for (size_t k = 0; k < pack.lamps.size(); ++k)
    {
        std::array<double, 3> p = lamp_at(pack, k);
        for (size_t q = 0; q < 3; ++q) p[q] -= (double(box.lo[q]) + box.hi[q]) / 2;
        all.push_back({ember, p});
    }
    return effect(out, like, "Effects/Rush/Station/Ember", all, 80, false);
}

// ---- the four objects ----

// `armed`: the effect that the crate starts by itself when it is armed.
void object(Files &out, int which, const Model &m, const lvl::Archive &common, const std::string &armed)
{
    const std::string name = kFolder + m.name, mesh = name + "_Mesh", havok = name + "_Havok", &made_of = kMaterials[which];
    out.add(havok + ".res", "HavokPhysicsData", collision(common.Bytes(kDrum + "_havok.res"), m.name, made_of, m.h, m.e));

    Copy a(common.Bytes(kDrum + "_mesh.dbx"), m.name + " mesh");
    Node asset = a.one("RigidMeshAsset");
    const Node like = a.one("MeshShaderSetAsset");
    lvl::SetAttr(asset, "id", last(mesh)), set_text(asset, "Name", mesh), set_text(asset, "SourceFile", name + ".mb");
    set_int(asset, "LodCount", m.levels), set_ref(asset, "LodSettings", kLods);
    std::vector<std::string> ids;
    std::vector<Node> things = {{}};
    for (const Model::Set &set : m.sets)
    {
        Node n = like;
        lvl::SetAttr(n, "guid", lvl::Upper(set.id)), set_text(n, "Name", mesh);
        first_item(n, "SurfaceShaders"), field(n, "SurfaceShaders").children.resize(1);
        Node &surface = first_item(n, "SurfaceShaders");
        // The game's own point at a partition that is not there either.
        set_text(surface, "Name", m.name), set_ref(surface, "Shader", Lower(set.surface) + "/" + id("shader " + last(set.surface)));
        things.push_back(std::move(n)), ids.push_back(set.id);
        out.looks[m.name + "/" + last(set.surface)] = Lower(mesh) + "/" + set.id;
    }
    set_refs(asset, "ShaderSets", ids);
    const std::string mesh_ref = Lower(mesh) + "/" + a.first();
    things[0] = std::move(asset);
    out.add(Lower(mesh) + ".dbx", "<non-resource>", a.write(std::move(things)));

    Copy c(common.Bytes(kDrum + "_havok.dbx"), m.name + " havok");
    Node body = c.one("HavokAsset");
    lvl::SetAttr(body, "id", last(havok)), set_text(body, "Name", havok), set_text(body, "SourceFile", name + ".mb");
    for (const char *list : {"MaterialMappings", "FaceMaterials"}) first_item(body, list).text = Lower(made_of);
    set_text(first_item(body, "PartMaterialDatas"), "Name", m.name), set_text(first_item(body, "PartMaterialDatas"), "MaterialName", made_of);
    const std::string havok_ref = Lower(havok) + "/" + c.first();
    out.add(Lower(havok) + ".dbx", "<non-resource>", c.write({std::move(body)}));

    Copy o(common.Bytes(kDrum + ".dbx"), m.name + " object");
    Node blueprint = o.one("ObjectBlueprint"), physics = o.one("PhysicsEntityData"), entity = o.one("StaticModelEntityData");
    lvl::SetAttr(blueprint, "id", m.name), set_text(blueprint, "Name", name), set_text(entity, "Name", name), set_text(entity, "Material", made_of);
    set_ref(physics, "Asset", havok_ref), set_ref(entity, "Mesh", mesh_ref);
    set_flag(entity, "NeedsDetailedPathfinding", true), set_flag(entity, "ForbidPathfinding", true), set_flag(entity, "AllowExplosiveTracking", false);
    out.blueprints[m.name] = Lower(name) + "/" + lvl::IdOf(blueprint);
    Node part = o.one("PartComponentData"), blast = o.one("ExplosionEntityData");
    const Node pattern = o.one("HealthStateData"), item = first_item(entity, "Components");
    set_text(part, "Name", m.name);
    std::vector<Node> states;
    std::vector<std::string> list;
    for (int k = 0; k < kStates; ++k) // the last one is the state at the start
    {
        Node n = pattern;
        const std::string own = id(m.name + " state " + std::to_string(k));
        const bool goes = which == kCrate && k == kGone;
        lvl::SetAttr(n, "guid", lvl::Upper(own)), set_float(n, "Health", health(which, k)), set_text(n, "MeshName", shown(which, k) ? m.name : "");
        set_ref(n, "Explosion", goes ? lvl::IdOf(blast) : "null"s);
        std::vector<Node> effects;
        const auto start = [&](const std::string &effect) { effects.push_back(item), lvl::SetAttr(effects.back(), "ref", effect); };
        if (goes) for (const std::string &e : kBroken) start(e);
        if (which == kCrate && k == kLit) start(armed);
        field(n, "Effects").children = std::move(effects);
        states.push_back(std::move(n)), list.push_back(own);
    }
    set_refs(part, "HealthStates", list);
    std::vector<Node> all = {std::move(blueprint), std::move(physics), std::move(entity), std::move(part)};
    for (Node &n : states) all.push_back(std::move(n));
    if (which == kCrate)
    {
        set_ref(blast, "DetonationEffect", kBlast), set_text(blast, "SootDecal", kSoot), set_text(blast, "Material", kBlastMaterial);
        set_float(blast, "InnerBlastRadius", kBlastInner), set_float(blast, "BlastRadius", kBlastOuter), set_float(blast, "BlastDamage", kBlastDamage);
        set_float(blast, "ShockwaveRadius", kBlastSearch), set_float(blast, "ShockwaveDamage", 0); // all of the harm is the blast's
        set_float(blast, "BlastImpulse", 3500), set_float(blast, "ShockwaveImpulse", 200), set_float(blast, "ShockwaveTime", .4); // the game's gas tank
        all.push_back(std::move(blast));
    }
    out.add(Lower(name) + ".dbx", "<non-resource>", o.write(std::move(all)));
}

// ---- where they stand ----

// As the ground lies, up to 6 degrees, and with no part of the crate's floor over it. A station that does not stand on the
// ground itself (on a house's floor, on a bridge) stands level at the height it was given. A floor may lie only a few centimetres
// over the ground: a hangar's concrete, the boards of a beach house.
lvl::Tf stand(const Place &p, const Shape &crate, const Ground &ground)
{
    const double k = 3.14159265358979323846 / 180, c = std::cos(p.heading * k), s = std::sin(p.heading * k); // right is (c, 0, -s), forward (s, 0, c)
    double y = p.y, along = 0, ahead = 0; // how much it rises over a metre to the right, and forward
    if (ground)
    {
        std::vector<std::array<double, 3>> at;
        double middle = 0;
        for (int i = 0; i < 5; ++i)
            for (int j = 0; j < 3; ++j)
            {
                const double u = crate.lo[0] + (double(crate.hi[0]) - crate.lo[0]) * i / 4, v = crate.lo[2] + (double(crate.hi[2]) - crate.lo[2]) * j / 2;
                at.push_back({u, v, ground(p.x + u * c + v * s, p.z - u * s + v * c)});
                middle += at.back()[2] / 15;
            }
        if (std::abs(middle - p.y) < .5 && p.y - ground(p.x, p.z) < .035)
        {
            double uu = 0, vv = 0, uy = 0, vy = 0, mu = 0, mv = 0;
            for (const auto &q : at) mu += q[0] / 15, mv += q[1] / 15;
            for (const auto &q : at) uu += (q[0] - mu) * (q[0] - mu), vv += (q[1] - mv) * (q[1] - mv), uy += (q[0] - mu) * q[2], vy += (q[1] - mv) * q[2];
            along = uy / uu, ahead = vy / vv;
            if (const double steep = std::hypot(along, ahead), most = std::tan(6 * k); steep > most) along *= most / steep, ahead *= most / steep;
            y = 1e9;
            for (const auto &q : at) y = std::min(y, q[2] - along * q[0] - ahead * q[1]);
            y = std::max(y, middle - .5); // on a cliff rather a corner in the air than all of it in the ground
        }
    }
    const auto unit = [](double (&v)[3]) { const double l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); for (double &q : v) q /= l; };
    double r[3] = {c, along, -s}, f[3] = {s, ahead, c};
    unit(r), unit(f);
    double u[3] = {f[1] * r[2] - f[2] * r[1], f[2] * r[0] - f[0] * r[2], f[0] * r[1] - f[1] * r[0]};
    unit(u);
    f[0] = r[1] * u[2] - r[2] * u[1], f[1] = r[2] * u[0] - r[0] * u[2], f[2] = r[0] * u[1] - r[1] * u[0];
    return {r[0], r[1], r[2], 0, u[0], u[1], u[2], 0, f[0], f[1], f[2], 0, p.x, y, p.z, 0};
}

} // namespace

Ground ground_of(const std::filesystem::path &terrain)
{
    constexpr size_t n = 2048, head = 45; // one height for each metre, from -1024 to 1023
    lvl::Archive a;
    if (!a.Load(terrain)) return {};
    const auto field = std::make_shared<Bytes>();
    for (const lvl::Entry &e : a.entries)
        if (const std::string name = Lower(e.name), end = "heightfield-000.res"; name.size() > end.size() && name.compare(name.size() - end.size(), end.size(), end) == 0) *field = a.Bytes(e);
    if (field->size() < head + n * n * 2) return {};
    return [field](double x, double z) {
        const double c = std::clamp(x + 1024, 0.0, double(n) - 1.001), r = std::clamp(z + 1024, 0.0, double(n) - 1.001);
        const size_t c0 = size_t(c), r0 = size_t(r);
        const auto at = [&](size_t col, size_t row) { return be16(&(*field)[head + (row * n + col) * 2]) * (1000.0 / 65535); };
        const double u = c - double(c0), v = r - double(r0);
        return (at(c0, r0) * (1 - u) + at(c0 + 1, r0) * u) * (1 - v) + (at(c0, r0 + 1) * (1 - u) + at(c0 + 1, r0 + 1) * u) * v;
    };
}

bool put(std::vector<OutEntry> &entries, const std::string &folder, const std::vector<Place> &places, const lvl::Archive &common, const Ground &ground, bool japanese, std::string &why)
try
{
    const std::string own = "levels/" + folder + "/";
    std::unordered_map<std::string, size_t> by;
    for (size_t k = 0; k < entries.size(); ++k) by[Lower(entries[k].name)] = k;
    const auto find = [&](const std::string &name) -> OutEntry & {
        const auto it = by.find(name);
        if (it == by.end()) throw std::runtime_error("the level has no " + name);
        return entries[it->second];
    };
    const Pack pack(japanese);
    Files made;

    // Our files.
    const std::string armed = effects(made, [&](const std::string &name) -> const Bytes & { return find(name + ".dbx").bytes; }, folder, pack);
    for (int o = 0; o < kObjects; ++o) object(made, o, pack.models[size_t(o)], common, armed);
    for (const OutEntry &f : pack.files) made.list.push_back(f);
    {
        const std::string kit = Lower(kKit + kLooks[0].kit);
        Bytes ours;
        for (const OutEntry &e : entries)
        {
            if (e.type != "Dx9ShaderDatabase") continue;
            const Shaders level(e.bytes);
            if (!level.key_of_name(kit)) continue;
            ours = shaders_of_ours(level, pack);
            break;
        }
        need(!ours.empty(), "no shaders of the level know the kit bags");
        made.add(kShaders + ".res", "Dx9ShaderDatabase", std::move(ours));
    }
    for (const OutEntry &f : made.list) if (by.count(Lower(f.name))) throw std::runtime_error("the level has a " + f.name + " already");

    // The list of what the game loads: names without their endings, a mesh twice as the game's own list has them.
    const auto list = std::find_if(entries.begin(), entries.end(), [](const OutEntry &e) { return Lower(e.name).ends_with("/levelreferencedassetsdata.dbx"); });
    need(list != entries.end(), "the level has no list of what it loads");
    std::vector<Node> loaded;
    need(lvl::ParseDbx(list->bytes, loaded) && !loaded.empty() && !loaded[0].children.empty(), "the list of what the level loads is not as known");
    {
        std::vector<Node> &names = field(loaded[0].children[0], "ReferencedAssets").children;
        const auto say = [&](const std::string &name) {
            Node n;
            n.tag = "item", n.kind = 2, n.text = name;
            names.push_back(std::move(n));
        };
        for (const OutEntry &f : made.list) if (f.type == "XenonTexture") say(f.name.substr(0, f.name.size() - 4));
        for (const OutEntry &f : made.list)
        {
            if (f.type != "<non-resource>") continue;
            std::vector<Node> roots;
            need(lvl::ParseDbx(f.bytes, roots) && !roots.empty(), "a file of ours is broken");
            const std::string name = lvl::TextOf(roots[0].children[0], "Name");
            say(name);
            if (name.ends_with("_Mesh")) say(name);
        }
    }
    // One more group of shaders.
    OutEntry &groups = find(own + "shaders.dbx");
    std::vector<Node> shaders;
    need(lvl::ParseDbx(groups.bytes, shaders) && !shaders.empty() && !shaders[0].children.empty(), "the list of the level's shaders is not as known");
    {
        Node group = first_item(shaders[0].children[0], "Groups");
        set_text(group, "Name", kShaders);
        field(shaders[0].children[0], "Groups").children.push_back(std::move(group));
    }
    // The things themselves. Each has a number of its own, by which its state goes over the network: two apart, over all others.
    OutEntry &main = find("levels/" + folder + ".dbx");
    lvl::Partition level;
    need(level.Load(main.bytes) && level.level && lvl::Field(*level.level, "Objects"), "the level is not as known");
    {
        const Node *like = nullptr;
        std::int32_t top = 0;
        for (Node *n : level.OfType("Entity.ReferenceObjectData"))
        {
            std::int32_t number = 0;
            if (!lvl::IntOf(*n, "Enumeration", number)) continue;
            top = std::max(top, number);
            if (!like && number != 0 && lvl::RefOf(*n, "ReferencedObject").rfind("objects/", 0) == 0) like = n;
        }
        need(like != nullptr && top + std::int32_t(places.size()) * 2 * kObjects < 20000, "the level has no room for the stations");
        const Node pattern = *like;
        size_t many = 0;
        const auto place = [&](const std::string &what, const std::string &look, const lvl::Tf &at) {
            Node n = pattern;
            lvl::SetAttr(n, "guid", lvl::Upper(lvl::Guid(folder, "station object " + std::to_string(many++))));
            set_int(n, "Enumeration", top += 2), lvl::SetTf(n, at);
            set_ref(n, "ReferencedObject", made.blueprints.at(what)), set_ref(n, "MeshShaderSet", look), set_ref(n, "PhysicsMaterialSet", "null");
            field(n, "ObjectSets").children.clear();
            level.Add(std::move(n));
        };
        for (const Place &p : places)
        {
            const lvl::Tf at = stand(p, pack.models[kCrate].h, ground);
            for (const Model &m : pack.models) place(m.name, m.sets.size() > 1 ? made.looks.at(m.name + (p.b ? "/Station_B" : "/Station_A")) : "null", at);
        }
    }
    // Nothing failed: now into the level.
    list->bytes = lvl::WriteDbx(loaded), groups.bytes = lvl::WriteDbx(shaders), main.bytes = lvl::WriteDbx(level.roots);
    for (OutEntry &f : made.list) entries.push_back(std::move(f));
    return true;
}
catch (const std::exception &e)
{
    why = e.what();
    return false;
}

} // namespace bf::reborn::rush::station
