// The houses, field walls, bridges and small things of the Isle of Arran (docs/r2d/arran.md), put into its level on the player's PC.
//
// They break as the game's own houses do, because to the game they are such: a static model with parts, each part with its health, the
// parts that it leans on, and what it leaves behind when it goes. Walls are shot out panel by panel, a roof falls with the walls that
// carry it, the game's own dust, stones, boards and sounds come with it, and what stands for ever stays as a ruin.
//
// What is ours lies packed in the program (port/reborn/data/arran/models.pack, made by make_models.py): meshes, pictures, shapes and the
// trees over them, all finished. What is the game's is copied here from the player's own Wake Island: the partitions, the frame of the
// collision and the programs of the surfaces, all of them those of its beach house and its air tower. Nothing of the game is in the pack.
#pragma once

#include <bf/reborn/unpack.h>

#include <optional>
#include <set>
#include <sstream>

#include "large_vehicles.h"
#include "own_things.h"

#include "../../../../data/arran/models.h" // its text changes with the pack, so this is compiled again

#if !defined(BF_ARRAN_PACK_ELSEWHERE)
// As the land's pack (arran_pack.h): the assembler reads it from the checkout's own folder, where every compiler run of the build stands.
#if defined(_WIN32)
#define BF_ARRAN_SECTION ".section .rdata,\"dr\"\n"
#else
#define BF_ARRAN_SECTION ".section .rodata,\"a\"\n"
#endif
__asm__(BF_ARRAN_SECTION ".balign 16\n.globl bf_arran_models_pack\nbf_arran_models_pack:\n"
                         ".incbin \"port/reborn/data/arran/models.pack\" # " BF_ARRAN_MODELS_MADE "\n"
                         ".globl bf_arran_models_pack_end\nbf_arran_models_pack_end:\n.byte 0\n.balign 4\n.text\n");
#undef BF_ARRAN_SECTION
#endif
extern "C" const std::uint8_t bf_arran_models_pack[], bf_arran_models_pack_end[];

namespace bf::reborn::large::arran::models
{

inline constexpr int kRecipe = 4; // counts up whenever this file makes something else of the same pack
inline std::string word() { return std::to_string(kRecipe) + " " BF_ARRAN_MODELS_MADE; }

inline constexpr const char *kPrograms = "Levels/Arran_Buildings/Shaders/Single", *kSurfaces = "Objects/Arran/Shaders/";
inline constexpr const char *kHouse = "objects/architecture/beach/beachhouse_t01/beachhouse_t01"; // whose partitions are the patterns
// One of the game's loose stones, whose partitions and programs ours follow.
inline constexpr const char *kStone = "objects/edge_models/stone_t02v01/stone_t02v01";
// How a corner of a mesh is kept: close by, far away, and for the depth alone.
inline constexpr const char *kCorners[3] = {"3358b9bd", "07f7533c", "1d74442f"};

inline std::string id(const std::string &label) { return lvl::Guid("arran building", label); } // in small letters

// What the game shows and plays when a part goes, by its kind: the order of make_models.py.
#define BF_ARRAN_DUST "effects/destruction/generic/house/smoke/effect_destructionsmoke_"
#define BF_ARRAN_DEBRIS "effects/destruction/generic/house/debris/"
inline constexpr std::array<std::array<const char *, 3>, 9> kEffects{{
    {BF_ARRAN_DUST "heavy_01", BF_ARRAN_DEBRIS "effect_mec_brickblocks_gray", nullptr},                                                // wall
    {BF_ARRAN_DUST "heavy_01", BF_ARRAN_DEBRIS "effect_mec_brickblocks_gray", nullptr},                                                // gable
    {BF_ARRAN_DUST "light_01", BF_ARRAN_DEBRIS "effect_brickblocks_gray", nullptr},                                                    // stone
    {BF_ARRAN_DUST "light_01", BF_ARRAN_DEBRIS "effect_brickblocks_gray", nullptr},                                                    // chimney
    {BF_ARRAN_DUST "heavy_01", BF_ARRAN_DEBRIS "effect_woodbeams_brown_01", BF_ARRAN_DEBRIS "wood/effect_woodensplinter_brown_01"},     // roof
    {BF_ARRAN_DUST "light_01", BF_ARRAN_DEBRIS "wood/effect_woodenboard_brown_01", BF_ARRAN_DEBRIS "wood/effect_woodensplinter_brown_01"}, // floor
    {BF_ARRAN_DUST "light_01", BF_ARRAN_DEBRIS "wood/effect_woodenboard_brown_01", BF_ARRAN_DEBRIS "wood/effect_woodensplinter_brown_01"}, // wood
    {"effects/destruction/generic/glass/effect_glassbreakwindow_01", nullptr, nullptr},                                                // glass
    {"effects/destruction/specific/street_objects/barriersandbag_t01v01_br/effect_destruction_01", nullptr, nullptr},                     // cloth: scraps and sand
}};
#undef BF_ARRAN_DUST
#undef BF_ARRAN_DEBRIS
inline constexpr const char *kRoom = "sound/beach_sfx/ambiences/objects/bsfx_amb_smallroom"; // how it sounds in a house

// The pack taken apart (its form stands in make_models.py). Only while a level is made: nobody keeps its 20 MB.
struct Pack
{
    struct Surface { std::string name, like; std::vector<std::pair<int, std::string>> pictures; }; // the sampler, and our picture there
    struct Part { std::string name, made_of; int kind, number; bool stands; float health; std::array<float, 6> box; std::vector<int> links; };
    struct Stone { int which; std::array<float, 15> at; }; // number in the thing's list of bunches; right, up, out, its place, the way it looks
    struct Edge { int larger, smaller; std::vector<Stone> stones; };
    struct Piece { uint32_t part, material; Bytes points, faces; };
    struct Body { uint8_t letter; std::array<float, 4> from; Bytes tree; std::vector<Piece> pieces; };
    struct Bunch // loose stones that lie together at the edge of a hole: a mesh of its own, drawn many times
    {
        std::string name, set;
        std::vector<std::pair<std::string, int>> draws;
        std::vector<lvl::OutEntry> files;
        std::string path() const { return "Objects/Arran/Edges/" + name + "/" + name; }
    };
    struct Thing
    {
        std::string name, set, steps, away; // `set`: of surfaces; `steps`: of detail; `away`: the surface of its far mesh
        std::array<float, 6> box;
        std::vector<int> surfaces;
        bool glass_away;
        std::vector<std::pair<std::string, int>> draws;
        std::vector<std::string> materials;
        int main;
        std::vector<Part> parts;
        std::vector<int> bunches; // the kinds of loose stones that its edges use
        std::vector<Edge> edges;
        std::vector<Body> bodies;
        std::vector<lvl::OutEntry> files;
        std::string path() const { return "Objects/Arran/" + name + "/" + name; }
    };
    std::vector<lvl::OutEntry> pictures;
    std::vector<Surface> surfaces; // the last one is that of everything far away
    std::vector<Thing> things;
    Surface loose; // that of all bunches
    std::vector<Bunch> bunches;

    Pack()
    {
        Bytes raw;
        need(unpack_gzip(bf_arran_models_pack, size_t(bf_arran_models_pack_end - bf_arran_models_pack), raw) && raw.size() > 16, "the pack of our houses is broken");
        size_t at = 0;
        const auto take = [&](size_t n) { need(n <= raw.size() - at, "the pack of our houses ends early"); at += n; return raw.data() + (at - n); };
        const auto u8 = [&] { return int(*take(1)); };
        const auto u16 = [&] { return int(be16(take(2))); };
        const auto u32 = [&] { return be32(take(4)); };
        const auto f32 = [&] { return bef(take(4)); };
        const auto text = [&] { const size_t n = size_t(u8()); const char *p = reinterpret_cast<const char *>(take(n)); return std::string(p, n); };
        const auto bytes = [&](size_t n) { const uint8_t *p = take(n); return Bytes(p, p + n); };
        const auto blob = [&] { return bytes(u32()); };
        const auto times = [](int n, const auto &f) { for (int k = 0; k < n; ++k) f(); };
        need(u32() == 0x4D4F444C && u32() == 2, "the pack of our houses is not as known");
        times(int(u32()), [&] { lvl::OutEntry f{text() + ".res", "XenonTexture", {}}; f.bytes = blob(), pictures.push_back(std::move(f)); });
        const auto surface = [&] {
            Surface s;
            s.name = text(), s.like = text();
            times(u8(), [&] { const int k = u8(); s.pictures.push_back({k, text()}); });
            return s;
        };
        times(int(u32()), [&] { surfaces.push_back(surface()); });
        times(int(u32()), [&] {
            Thing t;
            t.name = text();
            for (float &v : t.box) v = f32();
            t.set = text(), t.steps = text(), t.away = text();
            times(u8(), [&] { t.surfaces.push_back(u16()); });
            t.glass_away = u8() != 0;
            times(u16(), [&] { std::string n = text(); t.draws.push_back({std::move(n), u8()}); });
            times(u8(), [&] { t.materials.push_back(text()); });
            t.main = u8();
            times(u16(), [&] {
                Part p;
                p.name = text(), p.kind = u8(), p.stands = u8() != 0, p.health = f32(), p.made_of = text(), p.number = u8();
                for (float &v : p.box) v = f32();
                times(u16(), [&] { p.links.push_back(u16()); });
                need(size_t(p.kind) < kEffects.size(), "the pack of our houses has a kind of part that nobody knows");
                t.parts.push_back(std::move(p));
            });
            times(u8(), [&] { t.bunches.push_back(u8()); });
            times(u16(), [&] {
                Edge e;
                e.larger = u16(), e.smaller = u16();
                times(u16(), [&] { Stone s; s.which = u8(); for (float &v : s.at) v = f32(); e.stones.push_back(s); });
                t.edges.push_back(std::move(e));
            });
            times(u8(), [&] {
                Body b;
                b.letter = uint8_t(u8());
                for (float &v : b.from) v = f32();
                b.tree = blob();
                times(u16(), [&] {
                    Piece p;
                    p.part = uint32_t(u16()), p.material = uint32_t(u8());
                    p.points = bytes(size_t(u32()) * 12), p.faces = bytes(size_t(u32()) * 6);
                    b.pieces.push_back(std::move(p));
                });
                need(!b.pieces.empty(), "the pack of our houses has an empty shape");
                t.bodies.push_back(std::move(b));
            });
            times(u8(), [&] { std::string n = text(), type = text(); t.files.push_back({t.path() + n, std::move(type), blob()}); });
            need(!t.parts.empty() && !t.bodies.empty() && !t.surfaces.empty(), "the pack of our houses has an empty thing");
            things.push_back(std::move(t));
        });
        loose = surface();
        times(u8(), [&] {
            Bunch b;
            b.name = text(), b.set = text();
            times(u8(), [&] { std::string n = text(); b.draws.push_back({std::move(n), u8()}); });
            times(u8(), [&] { std::string n = text(), type = text(); b.files.push_back({b.path() + n, std::move(type), blob()}); });
            bunches.push_back(std::move(b));
        });
        for (const Thing &t : things)
        {
            for (const int k : t.bunches) need(size_t(k) < bunches.size(), "the pack of our houses has stones that nobody knows");
            for (const Edge &e : t.edges) for (const Stone &q : e.stones) need(size_t(q.which) < (t.bunches.empty() ? 2 : t.bunches.size()), "the pack of our houses has stones that nobody knows");
        }
        need(at == raw.size() && !surfaces.empty(), "the pack of our houses is not as known");
    }
};

// ---- the partitions

// One of the game's partitions as a pattern: the first instance of each kind, and the partition with nothing in it.
struct Pattern
{
    std::vector<Node> roots;
    std::map<std::string, Node> first;

    explicit Pattern(const Bytes &file)
    {
        need(!file.empty() && lvl::ParseDbx(file, roots) && !roots.empty(), "a pattern for our houses was not found");
        for (Node &n : roots[0].children)
            if (n.tag == "instance") { const std::string k = own::kind(n); first.try_emplace(k, std::move(n)); }
        roots[0].children.clear();
    }
    Node make(const char *kind, const std::string &label) const
    {
        const auto it = first.find(kind);
        need(it != first.end(), "a pattern for our houses has other things than known");
        Node n = it->second;
        lvl::SetAttr(n, "guid", lvl::Upper(id(label)));
        return n;
    }
    Bytes write(const std::string &label, std::vector<Node> all) const // the first of them is the one that others name
    {
        std::vector<Node> out{roots[0]};
        lvl::SetAttr(out[0], "guid", lvl::Upper(id(label + " partition"))), lvl::SetAttr(out[0], "primaryInstance", lvl::AttrOr(all.at(0), "guid"));
        out[0].children = std::move(all);
        return lvl::WriteDbx(out);
    }
};
inline Node item(Node like, const std::string &to) { lvl::SetAttr(like, "ref", to); return like; }
inline const Node &first_of(Node &n, const char *list)
{
    const Node &f = own::field(n, list);
    need(!f.children.empty(), "a list of a pattern for our houses is empty");
    return f.children[0];
}
inline void set_refs(Node &n, const char *list, const Node &like, const std::vector<std::string> &to)
{
    std::vector<Node> all;
    for (const std::string &r : to) all.push_back(item(like, r));
    own::field(n, list).children = std::move(all);
}
inline void set_flag(Node &n, const char *name, bool v) { own::field(n, name), lvl::SetByte(n, name, v); }
inline void set_float(Node &n, const char *name, float v) { own::field(n, name), lvl::SetFloat(n, name, v); }
inline void set_numbers(Node &f, const int32_t *v, size_t n) // an array of numbers, whatever it was
{
    f.kind = 7, f.array_size = 4, f.children.clear(), f.text.clear(), f.bytes.assign(n * 4, 0);
    for (size_t k = 0; k < n; ++k) set32(&f.bytes[k * 4], uint32_t(v[k]));
}
inline void set_vectors(Node &n, const char *name, const float *v, size_t rows) // rows of three, each with a nought behind it
{
    Node &f = own::field(n, name);
    need(f.bytes.size() == rows * 16, "a place in a pattern for our houses is not as known");
    for (size_t r = 0; r < rows; ++r) for (size_t c = 0; c < 4; ++c) setf(&f.bytes[r * 16 + c * 4], c < 3 ? v[r * 3 + c] : 0.f);
}

struct Patterns
{
    Pattern object, mesh, havok, stone, stone_mesh;
    Bytes frame; // the collision
    std::map<std::string, std::string> effects;
    explicit Patterns(const lvl::Archive &base)
        : object(base.Bytes(std::string(kHouse) + ".dbx")), mesh(base.Bytes(std::string(kHouse) + "_mesh.dbx")), havok(base.Bytes(std::string(kHouse) + "_havok.dbx")),
          stone(base.Bytes(std::string(kStone) + ".dbx")), stone_mesh(base.Bytes(std::string(kStone) + "_mesh.dbx")), frame(base.Bytes(std::string(kHouse) + "_havok.res"))
    {
        need(!frame.empty(), "the frame of our houses' collision was not found");
        const auto look = [&](const char *name) {
            std::vector<Node> roots;
            if (name && !effects.count(name) && lvl::ParseDbx(base.Bytes(std::string(name) + ".dbx"), roots) && !roots.empty())
                for (const Node &n : roots[0].children)
                    if (n.tag == "instance" && own::kind(n) == "EffectAsset") { effects[name] = std::string(name) + "/" + lvl::IdOf(n); break; }
        };
        for (const auto &row : kEffects) for (const char *e : row) look(e);
        look(kRoom);
    }
};

// Houses that the war hit before the match began: one of the things above with some of its parts gone from the start, and with them whatever
// they held up. Such a one has a list of parts and a shape of its own, mesh and pictures it shares with the whole one.
struct Hit
{
    const char *name, *like, *gone;

    // Its shape for the collision. The game leaves out what is gone by itself. Who reads the shape alone (the bots' walking map) does not know
    // that, so it is pressed flat to the bottom of the foundation here, where nothing comes: the bounds and the tree over the triangles stay right.
    Pack::Thing shape(const Pack::Thing &t) const
    {
        Pack::Thing out;
        out.name = name, out.parts = t.parts, out.bodies = t.bodies, out.materials = t.materials, out.main = t.main;
        const std::vector<bool> lost = parts_gone(t);
        const float foot = t.box[1];
        for (Pack::Body &b : out.bodies)
            for (Pack::Piece &p : b.pieces)
                if (lost.at(p.part)) for (size_t k = 4; k + 4 <= p.points.size(); k += 12) setf(&p.points[k], foot + .002f * (bef(&p.points[k]) - foot));
        return out;
    }

    std::vector<bool> parts_gone(const Pack::Thing &t) const
    {
        std::vector<bool> out(t.parts.size(), false), held(t.parts.size(), false);
        std::istringstream names(gone);
        for (std::string n; names >> n;)
        {
            const auto x = std::find_if(t.parts.begin(), t.parts.end(), [&](const Pack::Part &q) { return q.name == n; });
            need(x != t.parts.end() && !x->stands, "a house that was hit names a part that it does not have");
            out[size_t(x - t.parts.begin())] = true;
        }
        std::vector<size_t> todo;
        for (size_t k = 0; k < t.parts.size(); ++k) if (t.parts[k].stands) held[k] = true, todo.push_back(k);
        while (!todo.empty())
        {
            const size_t k = todo.back();
            todo.pop_back();
            for (size_t n = 0; n < t.parts.size(); ++n)
            {
                const auto &a = t.parts[k].links, &b = t.parts[n].links;
                const bool linked = std::find(a.begin(), a.end(), int(n)) != a.end() || std::find(b.begin(), b.end(), int(k)) != b.end();
                if (linked && !held[n] && !out[n]) held[n] = true, todo.push_back(n);
            }
        }
        for (size_t k = 0; k < held.size(); ++k) out[k] = !held[k];
        return out;
    }
};
inline constexpr Hit kHits[] = {
    {"cottage_a_hit1", "cottage_a", "gable_right roof_right"},
    {"cottage_a_hit2", "cottage_a", "front_left roof_left"},
    {"cottage_a_hit3", "cottage_a", "roof_left roof_right back_middle"},
    {"cottage_b_hit1", "cottage_b", "up_front_right up_gable_right"},
    {"cottage_b_hit2", "cottage_b", "low_front_left up_back_left roof_left"},
    {"barn_hit1", "barn", "gable_left roof_left"},
    {"church_hit1", "church", "right_2 roof_2 tower_top_front tower_top_right"},
};

inline std::string blueprint(const std::string &thing) { return "objects/arran/" + thing + "/" + thing + "/" + id(thing + " ObjectBlueprint"); }

inline void mesh_of(const Patterns &of, const Pack &pack, const Pack::Thing &t, std::vector<lvl::OutEntry> &out)
{
    const std::string name = t.path() + "_Mesh";
    Node a = of.mesh.make("CompositeMeshAsset", t.name + " mesh"), s = of.mesh.make("MeshShaderSetAsset", t.name + " set");
    lvl::SetAttr(s, "guid", t.set), lvl::SetAttr(a, "id", own::last(name));
    own::set_text(a, "Name", name), own::set_text(a, "SourceFile", t.path() + ".mb"), own::set_int(a, "LodCount", 2), own::set_ref(a, "LodSettings", t.steps);
    own::set_ref(a, "OcclusionTexture", "null"), set_flag(a, "OccluderMeshEnable", false), own::set_text(a, "SootType", "StDisabled"), set_float(a, "SootVoxelSize", 3);
    set_refs(a, "ShaderSets", Node(first_of(a, "ShaderSets")), {lvl::Lower(t.set)});
    own::set_text(s, "Name", name);
    const Node like = first_of(s, "SurfaceShaders");
    std::vector<Node> all;
    const auto add = [&](const std::string &draw, const std::string &surface) {
        all.push_back(like), own::set_text(all.back(), "Name", draw), own::set_ref(all.back(), "Shader", lvl::Lower(surface) + "/" + id("shader " + surface));
    };
    for (const int k : t.surfaces) { const std::string &n = pack.surfaces.at(size_t(k)).name; add(own::last(n), n); }
    add("Bake", t.away);
    own::field(s, "SurfaceShaders").children = std::move(all);
    std::vector<Node> both;
    both.push_back(std::move(a)), both.push_back(std::move(s));
    out.push_back({lvl::Lower(name) + ".dbx", "<non-resource>", of.mesh.write(t.name + " mesh", std::move(both))});
}

// One kind of loose stones: its mesh, as the game keeps its own, and the name by which the edges know it.
inline std::string bunch_id(const std::string &name) { return "objects/arran/edges/" + lvl::Lower(name + "/" + name) + "/" + id("edges " + name + " data"); }
inline void bunch_of(const Patterns &of, const Pack &pack, const Pack::Bunch &b, std::vector<lvl::OutEntry> &out)
{
    const std::string path = b.path(), name = path + "_Mesh", label = "edges " + b.name;
    Node a = of.stone_mesh.make("RigidMeshAsset", label + " mesh"), s = of.stone_mesh.make("MeshShaderSetAsset", label + " set"), m = of.stone.make("EdgeModelMeshData", label + " data");
    lvl::SetAttr(s, "guid", b.set), lvl::SetAttr(a, "id", own::last(name)), lvl::SetAttr(m, "id", b.name);
    own::set_text(a, "Name", name), own::set_text(a, "SourceFile", path + ".mb"), own::set_ref(a, "OcclusionTexture", "null");
    set_refs(a, "ShaderSets", Node(first_of(a, "ShaderSets")), {lvl::Lower(b.set)});
    own::set_text(s, "Name", name);
    Node draw = first_of(s, "SurfaceShaders");
    own::set_text(draw, "Name", own::last(pack.loose.name)), own::set_ref(draw, "Shader", lvl::Lower(pack.loose.name) + "/" + id("shader " + pack.loose.name));
    own::field(s, "SurfaceShaders").children = {std::move(draw)};
    own::set_text(m, "Name", path), own::set_ref(m, "Mesh", lvl::Lower(name) + "/" + id(label + " mesh"));
    std::vector<Node> both, only;
    both.push_back(std::move(a)), both.push_back(std::move(s)), only.push_back(std::move(m));
    out.push_back({lvl::Lower(name) + ".dbx", "<non-resource>", of.stone_mesh.write(label + " mesh", std::move(both))});
    out.push_back({lvl::Lower(path) + ".dbx", "<non-resource>", of.stone.write(label, std::move(only))});
}

inline void object_of(const Patterns &of, const Pack &pack, const Pack::Thing &t, std::vector<lvl::OutEntry> &out, const Hit *hit = nullptr)
{
    const std::string name = hit ? hit->name : t.name, path = "Objects/Arran/" + name + "/" + name, low = lvl::Lower(path), whole_one = lvl::Lower(t.path());
    const std::vector<bool> gone = hit ? hit->parts_gone(t) : std::vector<bool>(t.parts.size(), false);
    const auto ref = [](const Node &n) { return lvl::IdOf(n); };
    Node b = of.object.make("ObjectBlueprint", name + " ObjectBlueprint"), p = of.object.make("PhysicsEntityData", name + " PhysicsEntityData"), s = of.object.make("StaticModelEntityData", name + " StaticModelEntityData");
    lvl::SetAttr(b, "id", name), own::set_text(b, "Name", path), own::field(b, "Objects").children.clear(), own::set_ref(b, "Object", ref(s));
    own::set_text(s, "Name", path), own::set_ref(p, "Asset", low + "_havok/" + id(name + " havok")), own::set_ref(s, "PhysicsData", ref(p)), own::set_ref(s, "Mesh", whole_one + "_mesh/" + id(t.name + " mesh"));
    own::set_ref(s, "EdgeModelGenerationSettings", "null"), own::set_ref(s, "EdgeModels", "null"), own::field(s, "ObjectSets").children.clear();
    // Which parts lean on each other.
    std::vector<std::array<int32_t, 2>> pairs;
    for (size_t k = 0; k < t.parts.size(); ++k)
        for (const int l : t.parts[k].links) pairs.push_back({std::max(int32_t(k), int32_t(l)), std::min(int32_t(k), int32_t(l))});
    std::sort(pairs.begin(), pairs.end()), pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
    std::vector<Node> links, parts, states, more;
    for (size_t k = 0; k < pairs.size(); ++k) links.push_back(of.object.make("PartLinkData", name + " link " + std::to_string(k))), own::set_int(links.back(), "PartComponentIndex1", pairs[k][0]), own::set_int(links.back(), "PartComponentIndex2", pairs[k][1]);
    const Node component = first_of(s, "Components");
    const bool house = t.parts.size() > 8; // one sounds like a room inside
    bool heard = false;
    for (size_t k = 0; k < t.parts.size(); ++k)
    {
        const Pack::Part &x = t.parts[k];
        const std::string label = name + " part " + std::to_string(k);
        Node q = of.object.make("PartComponentData", label);
        own::set_text(q, "Name", x.name);
        // First how it is when it is gone, then how it stands. What stays for ever has one state alone: to the game it can not break.
        // What is gone from the start begins in a third one, without health and without a mesh, for the game begins with the last state
        // (fn_822B8250). Mesh and collision are found by the name that a state gives, and at the start the game hides all that the states name
        // but the last one's (fn_821E2CC8, fn_822B5BC0). So the second names them and is never seen: a hit goes past it to the first one.
        std::vector<std::string> mine;
        for (int whole = x.stands ? 1 : 0; whole < (gone[k] ? 3 : 2); ++whole)
        {
            const bool there = whole == 1 && !gone[k];
            const float health = there && !x.stands ? x.health : 0.f;
            char number[32];
            std::snprintf(number, sizeof(number), " health %g", double(health));
            Node w = of.object.make("HealthStateData", label + (gone[k] ? " gone " + std::to_string(whole) : number));
            set_float(w, "Health", health), own::set_text(w, "MeshName", whole == 1 ? x.name : ""), own::set_ref(w, "Explosion", "null");
            std::vector<std::string> seen;
            const auto with = [&](const char *name) { if (const auto it = of.effects.find(name); it != of.effects.end()) seen.push_back(it->second); };
            if (!whole && !gone[k]) { for (const char *e : kEffects[size_t(x.kind)]) if (e) with(e); }
            else if (there && !x.stands && house && !heard && x.kind < 2) with(kRoom);
            if (x.kind < 2 && there) heard = true;
            set_refs(w, "Effects", component, seen);
            mine.push_back(ref(w)), states.push_back(std::move(w));
        }
        set_refs(q, "HealthStates", Node(first_of(q, "HealthStates")), mine);
        std::vector<int32_t> near_by;
        for (size_t n = 0; n < pairs.size(); ++n) if (pairs[n][0] == int32_t(k) || pairs[n][1] == int32_t(k)) near_by.push_back(int32_t(n));
        set_numbers(own::field(q, "NeighbourLinks"), near_by.data(), near_by.size());
        set_flag(q, "IsSupported", x.stands), set_flag(q, "IsFragile", false);
        parts.push_back(std::move(q));
    }
    const auto ids = [&](const std::vector<Node> &list) { std::vector<std::string> v; for (const Node &n : list) v.push_back(ref(n)); return v; };
    set_refs(s, "Components", component, ids(parts)), set_refs(s, "PartLinks", Node(first_of(s, "PartLinks")), ids(links));
    if (!t.edges.empty())
    {   // loose stones along the edges that stay when a part is gone: a list for each link, in the same order, and one for each line between two parts
        // that do not hold each other (two walls of an upper floor), by their numbers. Ours, or the game's where a thing has none of its own
        Node e = of.object.make("EdgeModelInstances", name + " edges"), g = of.object.make("EdgeModelGenerationSettings", name + " edge settings");
        own::set_ref(s, "EdgeModels", ref(e)), own::set_ref(s, "EdgeModelGenerationSettings", ref(g));
        std::vector<std::string> kinds;
        for (const int k : t.bunches) kinds.push_back(bunch_id(pack.bunches[size_t(k)].name));
        if (!kinds.empty()) set_refs(e, "Meshes", Node(first_of(e, "Meshes")), kinds);
        Node like = first_of(e, "Links"), other = first_of(e, "MultiLinks");
        const Node one = first_of(like, "Instances");
        own::field(like, "Instances").children.clear(), own::field(other, "Instances").children.clear();
        const auto lay = [&](Node &on, const Pack::Edge &x) {
            for (const Pack::Stone &q : x.stones)
            {
                Node i = one;
                set_vectors(i, "Transform", q.at.data(), 4), set_vectors(i, "Normal", &q.at[12], 1);
                own::set_int(i, "EdgeModelIndex", q.which), own::set_int(i, "InstanceSetIndex", 0);
                own::field(on, "Instances").children.push_back(std::move(i));
            }
        };
        std::vector<Node> held, loose;
        for (size_t k = 0; k < pairs.size(); ++k)
        {
            held.push_back(like), own::set_ref(held.back(), "Link", ref(links[k]));
            for (const Pack::Edge &x : t.edges) if (x.larger == pairs[k][0] && x.smaller == pairs[k][1]) lay(held.back(), x);
        }
        for (const Pack::Edge &x : t.edges)
        {
            if (std::binary_search(pairs.begin(), pairs.end(), std::array<int32_t, 2>{x.larger, x.smaller})) continue;
            const std::array<int32_t, 2> two{x.smaller, x.larger};
            loose.push_back(other), set_numbers(own::field(loose.back(), "PartComponentIndices"), two.data(), two.size()), lay(loose.back(), x);
        }
        own::field(e, "Links").children = std::move(held), own::field(e, "MultiLinks").children = std::move(loose);
        more.push_back(std::move(g)), more.push_back(std::move(e));
    }
    std::vector<Node> whole;
    whole.push_back(std::move(b)), whole.push_back(std::move(s)), whole.push_back(std::move(p));
    for (auto *list : {&more, &links, &parts, &states}) for (Node &n : *list) whole.push_back(std::move(n));
    out.push_back({low + ".dbx", "<non-resource>", of.object.write(name + " object", std::move(whole))});
}

// ---- the collision

inline uint32_t hash_of(const std::string &s)
{
    uint32_t n = 5381;
    for (const char c : lvl::Lower(s)) n = (n * 33) ^ uint8_t(c);
    return n;
}

// The file of the game's house with our bodies in it. A body is one list of shapes, a shape for each part and what it is made of, and a
// tree over the triangles of all of them: a hit says which part it was by the shape, and what flies by the shape's material.
inline Bytes collision(const Bytes &frame, const Pack::Thing &t)
{
    constexpr uint32_t kMany = 0xC0000000u;
    Packed p(frame);
    struct Object { Bytes data; std::map<uint32_t, uint32_t> inside; std::map<uint32_t, size_t> outside; uint32_t kind; };
    std::vector<Object> out;
    std::vector<uint32_t> at;
    std::map<uint32_t, uint32_t> kind;
    for (const auto &k : p.kinds) at.push_back(k[0]), kind[k[0]] = k[2];
    std::sort(at.begin(), at.end());
    const auto end = [&](uint32_t o) { const auto it = std::upper_bound(at.begin(), at.end(), o); return it == at.end() ? uint32_t(p.data.size()) : *it; };
    const auto raw = [&](uint32_t a, uint32_t b) { need(a <= b && b <= p.data.size(), "the frame of our houses' collision is not as known"); return Bytes(p.data.begin() + a, p.data.begin() + b); };
    const auto number = [&](uint32_t a) { need(size_t(a) + 4 <= p.data.size(), "the frame of our houses' collision is not as known"); return be32(&p.data[a]); };
    const auto even = [](size_t n) { return (n + 15) & ~size_t(15); };
    const auto inner = [&](uint32_t o) { std::map<uint32_t, uint32_t> m; for (const auto &l : p.local) if (l[0] >= o && l[0] < end(o)) m[l[0] - o] = l[1] - o; return m; };
    const auto add = [&](Bytes b, std::map<uint32_t, uint32_t> inside, uint32_t like) { b.resize(even(b.size())), out.push_back({std::move(b), std::move(inside), {}, kind.at(like)}); return out.size() - 1; };
    const auto one = [&](const char *name) { const auto v = p.of(name); need(!v.empty(), "the frame of our houses' collision is not as known"); return v[0]; };
    const uint32_t root = one("hkRootLevelContainer"), data = one("hkPhysicsData"), system = one("hkPhysicsSystem"), list_of = one("HavokMaterials"), material = one("HavokMaterial");
    std::map<uint32_t, size_t> now; // where the game's went
    now[root] = add(raw(root, end(root)), inner(root), root);
    now[data] = add(raw(data, end(data)), inner(data), data);
    const uint32_t list = p.to(system + 8) - system, old = number(system + 12), n = uint32_t(t.bodies.size());
    {   // the list of the bodies lies in the system
        Bytes b = raw(system, end(system));
        const size_t was = even(size_t(old) * 4), room = even(size_t(n) * 4);
        need(list + was <= b.size(), "the frame of our houses' collision is not as known");
        b.erase(b.begin() + list, b.begin() + ptrdiff_t(list + was)), b.insert(b.begin() + list, room, uint8_t(0));
        auto m = inner(system);
        for (auto &[f, to] : m) if (to > list) to = uint32_t(to + room - was);
        set32(&b[12], n), set32(&b[16], kMany | n);
        now[system] = add(std::move(b), std::move(m), system);
    }
    std::map<uint8_t, uint32_t> letters;
    for (uint32_t k = 0; k < old; ++k) { const uint32_t o = p.to(p.to(system + 8) + 4 * k); letters[p.data.at(p.to(o + 0x48))] = o; }
    need(letters.count('h') > 0, "the frame of our houses' collision is not as known");
    std::vector<size_t> bodies;
    for (const Pack::Body &y : t.bodies)
    {
        const uint32_t body = letters.count(y.letter) ? letters.at(y.letter) : letters.at('h'), tree = p.to(body + 16), mesh = p.to(tree + 20), code = p.to(tree + 24), ns = uint32_t(y.pieces.size());
        double lo[3] = {1e9, 1e9, 1e9}, hi[3] = {-1e9, -1e9, -1e9}, reach = 0;
        for (const Pack::Piece &q : y.pieces)
            for (size_t k = 0; k + 12 <= q.points.size(); k += 12)
            {
                double v[3];
                for (size_t c = 0; c < 3; ++c) v[c] = bef(&q.points[k + c * 4]), lo[c] = std::min(lo[c], v[c]), hi[c] = std::max(hi[c], v[c]);
                reach = std::max(reach, std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]));
            }
        Bytes b = raw(body, end(body));
        need(b.size() >= 0x202, "the frame of our houses' collision is not as known");
        b[0x200] = y.letter, b[0x201] = 0, setf(&b[0x150], float(reach * 1.12));
        if (y.letter == 'c') set32(&b[0x164], 0x10000); // the ramps that a soldier walks over steps
        const size_t made = add(std::move(b), inner(body), body), over = add(raw(tree, end(tree)), inner(tree), tree);
        out[made].outside[16] = over, bodies.push_back(made);
        // The list of shapes. One alone has no empty one behind it.
        Bytes m = raw(mesh, mesh + 0xE0);
        const uint32_t subs = p.to(mesh + 0x50), many = number(mesh + 0x54), shape = p.to(p.to(mesh + 0xC0));
        const Bytes first = raw(subs, subs + 64), last = ns > 1 ? raw(subs + 64 * (many - 1), subs + 64 * many) : Bytes();
        for (size_t c = 0; c < 3; ++c) setf(&m[0x30 + c * 4], float((hi[c] - lo[c]) / 2)), setf(&m[0x40 + c * 4], float((hi[c] + lo[c]) / 2));
        for (size_t k = 0; k < ns; ++k)
        {
            const Pack::Piece &q = y.pieces[k];
            Bytes s = first;
            set32(&s[16], uint32_t(q.faces.size() / 6)), set32(&s[28], uint32_t(q.points.size() / 12)), set32(&s[32], q.part);
            if (k == 0) std::copy(s.begin(), s.end(), m.begin() + 0x70);
            m.insert(m.end(), s.begin(), s.end());
        }
        set32(&m[0x54], ns + (ns > 1)), set32(&m[0x94], ns > 1), set32(&m[0xC4], ns), set32(&m[0xC8], kMany | ns);
        m.insert(m.end(), last.begin(), last.end());
        const uint32_t stores = uint32_t(m.size());
        m.resize(m.size() + size_t(ns) * 4);
        const size_t whole = add(std::move(m), {{0x50, 0xE0}, {0xC0, stores}}, mesh);
        out[over].outside[20] = whole;
        for (size_t k = 0; k < ns; ++k)
        {
            const Pack::Piece &q = y.pieces[k];
            const uint32_t points = uint32_t(q.points.size() / 12), faces = uint32_t(q.faces.size() / 6);
            Bytes s = raw(shape, shape + 0x50);
            set32(&s[12], points), set32(&s[16], kMany | points), set32(&s[24], faces * 4), set32(&s[28], kMany | faces * 4);
            for (uint32_t v = 0; v < points; ++v) s.insert(s.end(), q.points.begin() + v * 12, q.points.begin() + v * 12 + 12), put32(s, 0);
            const uint32_t from = uint32_t(s.size());
            for (uint32_t v = 0; v < faces; ++v) s.insert(s.end(), q.faces.begin() + v * 6, q.faces.begin() + v * 6 + 6), put16(s, 0);
            s.resize(even(s.size()));
            const uint32_t rooms = uint32_t(s.size());
            s.resize(s.size() + 32), set32(&s[rooms + 16], q.material);
            const size_t store = add(std::move(s), {{8, 0x50}, {20, from}, {44, rooms}, {56, rooms + 16}}, shape);
            out[whole].outside[stores + uint32_t(k) * 4] = store;
        }
        Bytes c = raw(code, code + 0x30);
        for (size_t k = 0; k < 4; ++k) setf(&c[16 + k * 4], y.from[k]);
        set32(&c[36], uint32_t(y.tree.size())), set32(&c[40], kMany | uint32_t(y.tree.size()));
        c.insert(c.end(), y.tree.begin(), y.tree.end());
        const size_t finds = add(std::move(c), {{32, 0x30}}, code);
        out[over].outside[24] = finds;
    }
    for (size_t k = 0; k < bodies.size(); ++k) out[now.at(system)].outside[list + uint32_t(k) * 4] = bodies[k];
    {   // what it is made of
        Bytes b = raw(list_of, list_of + 16);
        set32(&b[4], uint32_t(t.materials.size())), b.resize(16 + t.materials.size() * 4);
        const size_t all = now[list_of] = add(std::move(b), {{0, 16}}, list_of);
        for (size_t k = 0; k < t.materials.size(); ++k)
        {
            Bytes m(16);
            set32(&m[4], int(k) == t.main), m.insert(m.end(), t.materials[k].begin(), t.materials[k].end()), m.push_back(0);
            const size_t made = add(std::move(m), {{0, 16}}, material);
            out[all].outside[16 + uint32_t(k) * 4] = made;
        }
    }
    for (const uint32_t o : {root, data})
        for (const auto &g : p.global)
            if (g[0] >= o && g[0] < end(o)) { const auto it = now.find(g[2]); need(it != now.end(), "the frame of our houses' collision is not as known"); out[now.at(o)].outside[g[0] - o] = it->second; }
    // Everything behind each other.
    std::vector<uint32_t> places;
    Bytes blob;
    for (const Object &o : out) places.push_back(uint32_t(blob.size())), blob.insert(blob.end(), o.data.begin(), o.data.end());
    p.data = std::move(blob), p.local.clear(), p.global.clear(), p.kinds.clear();
    for (size_t k = 0; k < out.size(); ++k)
    {
        for (const auto &[f, to] : out[k].inside) p.local.push_back({places[k] + f, places[k] + to});
        for (const auto &[f, to] : out[k].outside) p.global.push_back({places[k] + f, 1, places[to]});
        p.kinds.push_back({places[k], 0, out[k].kind});
    }
    // How the file begins: the parts' names, their boxes and what each is made of, then all materials.
    Bytes head;
    const uint32_t parts = uint32_t(t.parts.size());
    put32(head, parts), put32(head, parts);
    for (const Pack::Part &x : t.parts) put32(head, hash_of(x.name));
    put16(head, 0), put16(head, parts);
    for (const Pack::Part &x : t.parts) for (const float v : x.box) put32(head, std::bit_cast<uint32_t>(v));
    std::unordered_set<int> different;
    int largest = 0;
    for (const Pack::Part &x : t.parts) different.insert(x.number), largest = std::max(largest, x.number);
    put16(head, 0), head.push_back(uint8_t(different.size())), head.push_back(uint8_t(largest));
    if (different.size() > 1) for (const Pack::Part &x : t.parts) head.push_back(uint8_t(x.number));
    put32(head, 1), put32(head, uint32_t(t.materials.size()));
    for (const std::string &m : t.materials) put32(head, hash_of(m));
    return p.write(head);
}

inline void havok_of(const Patterns &of, const Pack::Thing &t, std::vector<lvl::OutEntry> &out)
{
    const std::string name = t.path() + "_Havok";
    Node h = of.havok.make("HavokAsset", t.name + " havok");
    lvl::SetAttr(h, "id", own::last(name)), own::set_text(h, "Name", name), own::set_text(h, "SourceFile", t.path() + ".mb");
    for (const char *f : {"MaterialMappings", "FaceMaterials"})
    {
        Node like = first_of(h, f);
        std::vector<Node> all;
        for (const std::string &m : t.materials) like.text = m, all.push_back(like);
        own::field(h, f).children = std::move(all);
    }
    const Node like = first_of(h, "PartMaterialDatas");
    std::vector<Node> all;
    for (const Pack::Part &x : t.parts) all.push_back(like), own::set_text(all.back(), "Name", x.name), own::set_text(all.back(), "MaterialName", x.made_of);
    own::field(h, "PartMaterialDatas").children = std::move(all);
    std::vector<Node> only;
    only.push_back(std::move(h));
    out.push_back({lvl::Lower(name) + ".dbx", "<non-resource>", of.havok.write(t.name + " havok", std::move(only))});
    out.push_back({name + ".res", "HavokPhysicsData", collision(of.frame, t)});
}

// ---- the programs

// The level's list of programs once more, with our things' surfaces alone: each drawn as the game's surface that it follows, with our pictures.
inline Bytes programs(const own::Shaders &level, const Pack &pack, const std::vector<const Pack::Thing *> &things, const std::set<int> &bunches)
{
    using own::Key;
    using own::Shaders;
    const auto hex = [](const uint8_t *k) { char x[9]; std::snprintf(x, sizeof(x), "%02x%02x%02x%02x", k[0], k[1], k[2], k[3]); return std::string(x); };
    // The corners of our meshes, and the four of a loose stone: one alone and many at once, in the light and for the depth.
    std::array<const std::pair<Key, Bytes> *, 7> corner{};
    for (const auto &c : level.corners) for (size_t k = 0; k < 3; ++k) if (hex(c.first.data()) == kCorners[k]) corner[k] = &c;
    need(corner[0] && corner[1] && corner[2], "the level does not know the corners of our houses");
    if (!bunches.empty())
        for (size_t k = 0; k < 4; ++k)
        {
            const std::string name = std::string(kStone) + "_mesh_lod0/export|lod0|bricks8_bricks" + (k < 2 ? "" : "_zonly") + (k % 2 ? "/streaminstancinghalf" : "/standard");
            const auto n = std::find_if(level.names[2].begin(), level.names[2].end(), [&](const Shaders::Name &x) { return lvl::Lower(x.text) == name; });
            need(n != level.names[2].end(), "the level does not know the corners of a loose stone");
            for (const auto &c : level.corners) if (c.first == n->key) corner[3 + k] = &c;
            need(corner[3 + k] != nullptr, "the level does not know the corners of a loose stone");
        }
    Shaders s;
    s.version = level.version, s.flag = level.flag;
    std::map<std::string, uint32_t> had;
    const auto once = [&](const char *what, uint32_t of, const std::string &tag, const auto &make) {
        const std::string key = what + std::to_string(of) + "|" + tag;
        if (const auto it = had.find(key); it != had.end()) return it->second;
        const uint32_t v = make();
        had[key] = v;
        return v;
    };
    const auto put = [](auto &list, auto x) { list.push_back(std::move(x)); return uint32_t(list.size() - 1); };
    const auto binding = [&](uint32_t i) { return i >= level.bindings.size() ? i : once("b", i, "", [&] { return put(s.bindings, level.bindings[i]); }); };
    const auto program = [&](const char *what, const std::vector<Shaders::Program> &from, std::vector<Shaders::Program> &to, uint32_t i) {
        if (i >= from.size()) return i;
        return once(what, i, "", [&] {
            Shaders::Program p = from[i];
            p.binding = binding(p.binding);
            p.half = once("h", p.half, "", [&] { return put(s.halves, level.halves.at(p.half)); });
            p.word = once("w", p.word, "", [&] { return put(s.words, level.words.at(p.word)); });
            return put(to, std::move(p));
        });
    };
    const auto entries_like = [&](const std::string &surface) -> const std::vector<uint16_t> & {
        const Shaders::Owner *o = level.owner_of(surface);
        need(o != nullptr, "the level does not know a surface of the game's that our houses follow");
        return o->entries;
    };
    const auto deep = [&](uint16_t e) { return std::equal(corner[2]->first.begin(), corner[2]->first.end(), level.records.at(e).begin() + 32); };
    std::unordered_map<std::string, const std::vector<uint16_t> *> known;
    enum class Depth { none, too, as_it_is };
    const auto material = [&](const std::string &path, const std::string &surface, const Pack::Surface &like, Depth depth) {
        if (!known.count(like.like)) known[like.like] = &entries_like(like.like);
        std::vector<uint16_t> mine = *known.at(like.like);
        // The pictures of the one that draws it in the light, by their samplers.
        const auto shown = std::find_if(mine.begin(), mine.end(), [&](uint16_t e) { const Bytes &r = level.records.at(e); return r[48] == 0 && be32(&r[56]) == 0x600; });
        need(shown != mine.end(), "a surface of the game's that our houses follow is not as known");
        std::vector<own::Pair> pictures;
        std::string tag;
        if (!like.pictures.empty())
        {
            const Bytes &b = level.bindings.at(be32(&level.entries.at(*shown)[44]));
            need(b.size() > 24 && be32(&b[4]) >= 4, "a surface's programs are not as known");
            const size_t from = be32(&b[4]) - 4, n = b[23];
            need(from + n * 140 <= b.size(), "a surface's programs are not as known");
            for (const auto &[sampler, name] : like.pictures)
            {
                const std::string ours = name[0] == '*' ? path + name.substr(1) : name;
                bool found = false;
                for (size_t k = 0; k < n && !found; ++k)
                    if (b[from + k * 140] == sampler) { const char *was = reinterpret_cast<const char *>(&b[from + k * 140 + 4]); pictures.push_back({std::string(was, strnlen(was, 128)), ours}), found = true; }
                need(found, "a surface's programs have other pictures than known");
                tag += "|" + ours;
            }
        }
        if (depth == Depth::none) std::erase_if(mine, deep);
        else if (depth == Depth::too && std::none_of(mine.begin(), mine.end(), deep)) { for (const uint16_t e : entries_like(pack.surfaces.back().like)) if (deep(e)) mine.push_back(e); }
        const std::string name = path + "_Mesh/" + surface;
        const Key key = own::key_of(lvl::Lower(name));
        Shaders::Owner owner{key, {}};
        for (const uint16_t e : mine)
        {
            Bytes entry = level.entries.at(e), record = level.records.at(e);
            std::copy(key.begin(), key.end(), record.begin());
            uint32_t of[4]; // vertex program, pixel program, their two blocks of bindings
            for (size_t k = 0; k < 4; ++k) of[k] = be32(&entry[32 + k * 4]);
            of[0] = program("v", level.vertex, s.vertex, of[0]), of[1] = program("f", level.pixel, s.pixel, of[1]), of[2] = binding(of[2]);
            if (of[3] < level.bindings.size()) of[3] = pictures.empty() ? binding(of[3]) : once("b", of[3], tag, [&] { return put(s.bindings, own::with_pictures(level.bindings[of[3]], pictures)); });
            for (size_t k = 0; k < 4; ++k) set32(&entry[32 + k * 4], of[k]);
            const Key own_ = own::key_of(std::string(reinterpret_cast<const char *>(record.data()), record.size()));
            std::copy(own_.begin(), own_.end(), entry.begin());
            need(s.entries.size() < 0xFFFF, "our houses have too many surfaces");
            owner.entries.push_back(uint16_t(s.entries.size()));
            s.entries.push_back(std::move(entry)), s.records.push_back(std::move(record));
        }
        s.names[0].push_back({name, key}), s.owners.push_back(std::move(owner));
    };
    for (const Pack::Thing *t : things)
    {
        for (size_t k = 0; k < t->surfaces.size(); ++k) { const Pack::Surface &x = pack.surfaces.at(size_t(t->surfaces[k])); material(t->path(), x.name, x, k == 0 ? Depth::too : Depth::none); }
        material(t->path(), t->away, pack.surfaces.back(), Depth::too);
        for (const auto &[name, form] : t->draws) s.names[2].push_back({name, corner.at(size_t(form))->first});
    }
    for (const int k : bunches)
    {
        const Pack::Bunch &b = pack.bunches[size_t(k)];
        material(b.path(), pack.loose.name, pack.loose, Depth::as_it_is);
        for (const auto &[name, form] : b.draws) s.names[2].push_back({name, corner.at(size_t(form))->first});
    }
    for (const auto &c : level.corners) for (const auto *k : corner) if (k == &c) s.corners.push_back(c);
    for (auto &list : s.names) std::stable_sort(list.begin(), list.end(), [](const Shaders::Name &a, const Shaders::Name &b) { return lvl::Lower(a.text) < lvl::Lower(b.text); });
    return s.write();
}

// ---- into the level

class Things
{
  public:
    explicit Things(const lvl::Archive &level) : base(level) {}

    // Makes a pattern of each thing known to a layout's `put`, by its name, as if the islands had one. With it the spheres by which the
    // game knows whether the camera can see it: round the middle of the mesh, two for each thing as the game's own have.
    template <class Leaf> void known(std::vector<Node> &stock, std::unordered_map<int, Leaf> &leaf_of) const
    {
        const auto like = std::find_if(stock.begin(), stock.end(), [](const Node &n) { return lvl::RefOf(n, "ReferencedObject").rfind("objects/", 0) == 0; });
        need(like != stock.end(), "the level has no thing that ours could follow");
        const Node one = *like;
        int number = 0x10000001; // over every number of the level's: they are only patterns
        const auto know = [&](const std::string &name, const Pack::Thing &t) {
            Node n = one;
            lvl::SetAttr(n, "guid", lvl::Upper(id(name + " pattern")));
            own::set_ref(n, "ReferencedObject", blueprint(name)), own::set_ref(n, "MeshShaderSet", "null"), own::set_ref(n, "PhysicsMaterialSet", "null");
            own::set_int(n, "Enumeration", number), lvl::SetTf(n, lvl::TfAt(0, 0, 0));
            if (Node *f = lvl::Field(n, "ObjectSets")) f->children.clear();
            double size = 0, middle[3];
            for (size_t c = 0; c < 3; ++c) { const double lo = t.box[c], hi = t.box[c + 3]; middle[c] = (lo + hi) / 2, size += (hi - lo) * (hi - lo); }
            for (const int k : {0, 1}) leaf_of[number + k] = Leaf{number + k, middle[0], middle[1], middle[2], std::sqrt(size) / 2};
            stock.push_back(std::move(n)), number += 2;
        };
        for (const Pack::Thing &t : pack.things) know(t.name, t);
        for (const Hit &h : kHits) know(h.name, thing(h.like));
    }
    // The files of all things that a layout puts somewhere, into the finished level. Says how many kinds of things there are.
    int put(std::vector<lvl::OutEntry> &entries, const std::vector<Put> &puts) const
    {
        std::unordered_set<std::string> wanted;
        for (const Put &q : puts) wanted.insert(q.what);
        std::vector<const Hit *> hits;
        for (const Hit &h : kHits) if (wanted.count(h.name)) hits.push_back(&h), wanted.insert(h.like); // what it shares comes with the whole one
        std::vector<const Pack::Thing *> things;
        for (const Pack::Thing &t : pack.things) if (wanted.count(t.name)) things.push_back(&t);
        if (things.empty()) return 0;
        const Patterns of(base);
        std::vector<lvl::OutEntry> made;
        std::unordered_set<std::string> shared;
        std::set<int> bunches;
        for (const Pack::Thing *t : things)
        {
            for (const lvl::OutEntry &f : t->files) made.push_back(f);
            mesh_of(of, pack, *t, made), havok_of(of, *t, made), object_of(of, pack, *t, made);
            bunches.insert(t->bunches.begin(), t->bunches.end());
            for (const int k : t->surfaces) for (const auto &[sampler, name] : pack.surfaces.at(size_t(k)).pictures) shared.insert(name + ".res");
        }
        for (const Hit *h : hits) havok_of(of, h->shape(thing(h->like)), made), object_of(of, pack, thing(h->like), made, h);
        for (const int k : bunches)
        {
            for (const lvl::OutEntry &f : pack.bunches[size_t(k)].files) made.push_back(f);
            bunch_of(of, pack, pack.bunches[size_t(k)], made);
        }
        if (!bunches.empty()) for (const auto &[sampler, name] : pack.loose.pictures) shared.insert(name + ".res");
        for (const lvl::OutEntry &f : pack.pictures) if (shared.count(f.name)) made.push_back(f);
        // The level's own list that knows the surfaces which ours follow.
        for (const lvl::Entry &e : base.entries)
        {
            if (e.type != "Dx9ShaderDatabase" || lvl::Lower(e.name).rfind("levels/", 0) != 0) continue;
            made.push_back({std::string(kPrograms) + ".res", "Dx9ShaderDatabase", programs(own::Shaders(base.Bytes(e)), pack, things, bunches)});
            own::put_in(entries, std::move(made), kPrograms);
            return int(things.size() + hits.size());
        }
        throw std::runtime_error("the level has no programs for our houses");
    }

  private:
    const Pack::Thing &thing(const std::string &name) const
    {
        const auto x = std::find_if(pack.things.begin(), pack.things.end(), [&](const Pack::Thing &t) { return t.name == name; });
        need(x != pack.things.end(), "a house that was hit is like none that is known");
        return *x;
    }

    const lvl::Archive &base;
    Pack pack;
};

} // namespace bf::reborn::large::arran::models
