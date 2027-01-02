// The plants of the Isle of Arran (docs/r2d/arran.md): Scots pines, birches, burnt trees, gorse and what else grows there, made on the
// player's PC out of the game's own trees and bushes.
//
// A plant of ours is new clothes for a plant of the game. Its mesh, its pictures and its far pictures are our own work. It keeps the
// template's collision, and breaks and falls as the template does: our trunk was grown along the template's and cut at the same heights.
// The game's own programs draw it. So nothing about a level's groups changes, where every tree is a member with a place in a baked
// physics file: an entry of members only names another object and another mesh, and is cut in two where a kind takes some of the trees.
//
// What is ours lies packed in the program (port/reborn/data/arran/plants.pack). What is the game's, the partitions and the programs of
// the surfaces, is copied here from the player's own files. Nothing of the game is in the pack.
#pragma once

#include <bf/reborn/unpack.h>

#include <optional>
#include <sstream>

#include "own_things.h"

#include "../../../../data/arran/plants.h" // its text changes with the pack, so this is compiled again

#if !defined(BF_ARRAN_PACK_ELSEWHERE)
// As the land's pack (arran_pack.h): the assembler reads it from the checkout's own folder, where every compiler run of the build stands.
#if defined(_WIN32)
#define BF_ARRAN_SECTION ".section .rdata,\"dr\"\n"
#else
#define BF_ARRAN_SECTION ".section .rodata,\"a\"\n"
#endif
__asm__(BF_ARRAN_SECTION ".balign 16\n.globl bf_arran_plants_pack\nbf_arran_plants_pack:\n"
                         ".incbin \"port/reborn/data/arran/plants.pack\" # " BF_ARRAN_PLANTS_MADE "\n"
                         ".globl bf_arran_plants_pack_end\nbf_arran_plants_pack_end:\n.byte 0\n.balign 4\n.text\n");
#undef BF_ARRAN_SECTION
#endif
extern "C" const std::uint8_t bf_arran_plants_pack[], bf_arran_plants_pack_end[];

namespace bf::reborn::large::arran::plants
{

inline constexpr int kRecipe = 5; // counts up whenever this file makes something else of the same pack
inline constexpr const char *kSpace = "arran plants", *kPrograms = "Levels/Arran_Plants/Shaders/Single";
// The palms' steps of detail: the near mesh up to 50 m, then the far pictures.
inline constexpr const char *kSteps = "objects/vegetation/_lod/lod_palmtrees/09f33a37-913d-4369-9933-d4b436f8ac2d";

// The pack: a text that says what is what, and our files. Read only while a level is made.
struct Pack
{
    struct Plant
    {
        std::string name, like;          // ours, and the game's: the path of its object
        std::string object, mesh, fallen; // ours: names; `fallen` the mesh of the falling tree, none for a bush
        std::string far, crown;          // the surface of its far pictures, and what flies when the crown goes (none: as the template)
        std::vector<own::Pair> surfaces;
    };
    // `count` members of a kind of the game's, from number `from` on in that level's group, are called `put` in a layout and look like `plant`.
    struct Wear { std::string put, plant, folder, kind; int from, count; };

    std::vector<Plant> plants;
    std::vector<Wear> wears;
    std::vector<own::Look> looks;
    std::vector<own::Pair> forms;
    std::vector<lvl::OutEntry> files;

    explicit Pack(bool text_only = false)
    {
        Bytes raw;
        need(unpack_gzip(bf_arran_plants_pack, size_t(bf_arran_plants_pack_end - bf_arran_plants_pack), raw) && raw.size() > 12, "the plants' pack is broken");
        size_t at = 0;
        const auto u32 = [&] { need(at + 4 <= raw.size(), "the plants' pack ends early"); at += 4; return be32(&raw[at - 4]); };
        const auto text = [&] { return Ground::text(raw, at); };
        need(u32() == 0x504C4E54 && u32() == 1, "the plants' pack is not as known");
        std::string recipe;
        for (uint32_t k = u32(); k > 0; --k)
        {
            lvl::OutEntry f{text(), text(), {}};
            const size_t size = u32();
            need(at + size <= raw.size(), "the plants' pack ends early");
            const auto from = raw.begin() + ptrdiff_t(at);
            at += size;
            if (f.type == "recipe") recipe.assign(from, from + ptrdiff_t(size));
            else if (!text_only) f.bytes.assign(from, from + ptrdiff_t(size)), files.push_back(std::move(f));
        }
        std::istringstream lines(recipe);
        for (std::string line, word; std::getline(lines, line);)
        {
            std::istringstream w(line);
            if (!(w >> word) || word == "#") continue;
            const auto one = [&] { std::string s; need(bool(w >> s), "the plants' recipe is not as known"); return s == "-" ? std::string() : s; };
            if (word == "plant") { Plant p; p.name = one(), p.like = one(), p.object = one(), p.mesh = one(), p.fallen = one(), p.far = one(), p.crown = one(); plants.push_back(std::move(p)); }
            else if (word == "surface") need(!plants.empty(), "the plants' recipe is not as known"), plants.back().surfaces.push_back({one(), one()});
            else if (word == "form") forms.push_back({one(), one()});
            else if (word == "look") { own::Look l{one(), one(), {}}; for (std::string a, b; w >> a >> b;) l.pictures.push_back({a, b}); looks.push_back(std::move(l)); }
            else if (word == "own") need(!looks.empty(), "the plants' recipe is not as known"), looks.back().bright = std::stoi(one());
            else if (word == "behind") need(!looks.empty(), "the plants' recipe is not as known"), looks.back().behind = std::stoi(one());
            else if (word == "sun") need(!looks.empty(), "the plants' recipe is not as known"), looks.back().sun = std::stoi(one());
            else if (word == "wear") { Wear q; q.put = one(), q.plant = one(), q.folder = one(), q.kind = one(), q.from = std::stoi(one()), q.count = std::stoi(one()); wears.push_back(std::move(q)); }
            else need(false, "the plants' recipe has a word that nobody knows");
        }
    }
    const Plant &plant(const std::string &name) const
    {
        for (const Plant &p : plants) if (p.name == name) return p;
        throw std::runtime_error("the plants' recipe lacks " + name);
    }
};
inline std::string word() { return std::to_string(kRecipe) + " " BF_ARRAN_PLANTS_MADE; }

inline std::string kind_of_member(const Node &m) // palmtree_01
{
    std::string k = lvl::RefOf(m, "MemberType");
    k = k.substr(0, k.rfind('/'));
    return k.substr(k.rfind('/') + 1);
}
// The pieces of an entry of members: how many trees, and which plant they become (none: they stay as they are).
struct Piece { int from, count; const Pack::Wear *wear; };
inline std::vector<Piece> pieces(const Pack &pack, const std::string &folder, const std::string &kind, int all)
{
    std::vector<const Pack::Wear *> mine;
    for (const Pack::Wear &w : pack.wears) if (w.folder == folder && w.kind == kind) mine.push_back(&w);
    std::sort(mine.begin(), mine.end(), [](const Pack::Wear *a, const Pack::Wear *b) { return a->from < b->from; });
    std::vector<Piece> out;
    int at = 0;
    for (const Pack::Wear *w : mine)
    {
        const int from = w->from, to = w->count ? from + w->count : all;
        need(from >= at && to <= all && from < to, "the level has fewer trees of a kind than known");
        if (from > at) out.push_back({at, from - at, nullptr});
        out.push_back({from, to - from, w}), at = to;
    }
    if (at < all) out.push_back({at, all - at, nullptr});
    return out;
}

// What a layout calls the members of a level's groups: ours by their own names. `level`: one of the game's levels as its file has it,
// `kind_of`: the kind of each member by its number.
inline void names(const lvl::Partition &level, const std::string &folder, std::unordered_map<int, std::string> &kind_of)
{
    static const Pack pack(true);
    for (const Node &n : level.part->children)
        if (const Node *d = n.Field("SpawnDatas"); d && n.Field("MemberType"))
            for (const Piece &p : pieces(pack, folder, kind_of_member(n), int(d->children.size())))
                if (p.wear) for (int k = p.from; k < p.from + p.count; ++k) kind_of[own::number_of(d->children[size_t(k)], "Enumeration")] = p.wear->put;
}

// The partitions of one plant: its object, its mesh, and of a tree the falling one and its mesh. Adds what a member has to name.
struct Names { std::string entity, mesh; };
template <class Find> Names partitions(const Pack::Plant &p, const Find &find, std::vector<lvl::OutEntry> &out)
{
    const std::string low = lvl::Lower(p.object);
    const auto mesh = [&](const std::string &like, const std::string &name, const std::string &label, bool near_) {
        own::Copy c(find(like), kSpace, label);
        Node &a = c.one("TreeMeshAsset");
        lvl::SetAttr(a, "id", own::last(name)), own::set_text(a, "Name", name), own::set_text(a, "SourceFile", p.object + ".mb"), own::set_int(a, "CutMaterialCount", 0);
        if (near_ && !p.far.empty()) own::set_text(c.one("ShaderAsset"), "Name", p.far), own::set_ref(a, "LodSettings", kSteps);
        Node &set = c.one("MeshShaderSetAsset");
        own::set_text(set, "Name", name);
        std::vector<Node> &list = own::field(set, "SurfaceShaders").children;
        need(!list.empty(), "a tree of the game's has no surfaces");
        const Node pattern = list[0];
        list.clear();
        for (const auto &[n, shader] : p.surfaces) list.push_back(pattern), own::set_text(list.back(), "Name", n), own::set_ref(list.back(), "Shader", lvl::Lower(shader) + "/" + lvl::Guid(kSpace, "shader " + shader));
        out.push_back({lvl::Lower(name) + ".dbx", "<non-resource>", c.write()});
        return lvl::Lower(name) + "/" + c.first();
    };
    Names made;
    made.mesh = mesh(p.like + "_mesh.dbx", p.mesh, p.name + "_mesh", true);
    own::Copy object(find(p.like + ".dbx"), kSpace, p.name);
    if (!p.fallen.empty())
    {
        const std::string fallen = mesh(p.like + "_banger_mesh.dbx", p.fallen, p.name + "_banger_mesh", false);
        own::Copy banger(find(p.like + "_banger.dbx"), kSpace, p.name + " banger");
        Node &b = banger.one("ObjectBlueprint"), &e = banger.one("DetailedTreeBangerEntityData");
        lvl::SetAttr(b, "id", own::last(p.object) + "_Banger"), own::set_text(b, "Name", p.object + "_Banger"), own::set_text(e, "Name", p.object + "_Banger"), own::set_ref(e, "Mesh", fallen);
        out.push_back({low + "_banger.dbx", "<non-resource>", banger.write()});
        for (const char *f : {"DetailedTreeBanger", "TreeBanger"})
            if (const std::string was = lvl::RefOf(object.one("StaticModelEntityData"), f); !was.empty() && was != "null")
            {
                const auto it = banger.now.find(was.substr(was.rfind('/') + 1));
                need(it != banger.now.end(), "a tree of the game's falls as another one");
                own::set_ref(object.one("StaticModelEntityData"), f, low + "_banger/" + it->second);
            }
    }
    Node &b = object.one("ObjectBlueprint"), &e = object.one(p.fallen.empty() ? "MiddlegrowthModelEntityData" : "StaticModelEntityData");
    lvl::SetAttr(b, "id", own::last(p.object)), own::set_text(b, "Name", p.object), own::set_text(e, "Name", p.object), own::set_ref(e, "Mesh", made.mesh);
    if (!p.crown.empty())
    {   // no palm's leaves fly out of a pine
        std::vector<Node> fx;
        need(lvl::ParseDbx(find(p.crown + ".dbx"), fx) && !fx.empty(), "a tree's effect was not found");
        const std::string to = p.crown + "/" + lvl::Lower(lvl::AttrOr(fx[0], "primaryInstance"));
        own::each(object.roots[0], [&](Node &x) {
            if (const std::string r = lvl::Lower(lvl::AttrOr(x, "ref")); r.find("/vegetation/trees/") != std::string::npos && r.rfind("effects/", 0) == 0) lvl::SetAttr(x, "ref", to); });
    }
    made.entity = low + "/" + lvl::IdOf(e);
    out.push_back({low + ".dbx", "<non-resource>", object.write()});
    return made;
}

// The plants go into a level whose groups hold the game's trees and bushes: the last step of its making.
inline void grow(std::vector<lvl::OutEntry> &entries, const lvl::Archive &common)
{
    Pack pack;
    std::unordered_map<std::string, size_t> by;
    for (size_t k = 0; k < entries.size(); ++k) by[lvl::Lower(entries[k].name)] = k;
    const auto find = [&](const std::string &name) -> Bytes {
        if (const auto it = by.find(name); it != by.end()) return entries[it->second].bytes;
        return common.Bytes(name);
    };
    std::vector<lvl::OutEntry> made;
    std::unordered_map<std::string, Names> of;
    for (const Pack::Plant &p : pack.plants) of[p.name] = partitions(p, find, made);
    for (lvl::OutEntry &f : pack.files) made.push_back(std::move(f));
    // The first of the level's lists that knows all the game's surfaces that ours follow.
    Bytes ours;
    for (const lvl::OutEntry &e : entries)
    {
        if (e.type != "Dx9ShaderDatabase") continue;
        const own::Shaders s(e.bytes);
        if (!std::all_of(pack.looks.begin(), pack.looks.end(), [&](const own::Look &l) { return s.owner_of(l.like) != nullptr; })) continue;
        ours = own::programs(s, pack.looks, pack.forms);
        break;
    }
    need(!ours.empty(), "the level has no programs for our plants");
    made.push_back({std::string(kPrograms) + ".res", "Dx9ShaderDatabase", std::move(ours)});

    // The members. A group's name says whose level it came from: Levels/Wake_island_s/ForestEntity.
    lvl::OutEntry *main = nullptr;
    for (lvl::OutEntry &e : entries)
        if (const std::string n = lvl::Lower(e.name); n.rfind("levels/", 0) == 0 && n.find('/', 7) == std::string::npos && n.ends_with(".dbx") && n.find("_description") == std::string::npos) main = &e;
    lvl::Partition P;
    need(main && P.Load(main->bytes) && P.level, "the level is not as known");
    std::vector<std::string> groups;
    for (const Node &n : P.part->children) if (n.tag == "instance" && n.Field("MemberDatas")) groups.push_back(lvl::IdOf(n));
    for (const std::string &g : groups)
    {
        const std::string name = lvl::Lower(lvl::TextOf(*P.Get(g), "Name"));
        const size_t a = name.find('/'), b = name.rfind('/');
        if (a == std::string::npos || a == b) continue;
        const std::string folder = name.substr(a + 1, b - a - 1);
        std::vector<std::string> list, now;
        for (const Node &r : own::field(*P.Get(g), "MemberDatas").children) list.push_back(lvl::Lower(lvl::AttrOr(r, "ref")));
        for (const std::string &id : list)
        {
            now.push_back(id);
            const Node was = *P.Get(id);
            const Node *rows = was.Field("SpawnDatas");
            if (!rows) continue;
            const std::string kind = kind_of_member(was);
            const std::vector<Piece> cut = pieces(pack, folder, kind, int(rows->children.size()));
            if (cut.size() == 1 && !cut[0].wear) continue;
            const int first = own::number_of(was, "FirstPhysicsPart"), each = own::number_of(was, "PhysicsPartCountPerInstance");
            need(own::number_of(was, "InstanceCount") == int(rows->children.size()), "a group's members are not as many as it says");
            for (size_t k = 0; k < cut.size(); ++k)
            {
                const Piece &c = cut[k];
                const std::string label = folder + "/" + kind + " " + std::to_string(k);
                Node m = was;
                if (k) lvl::SetAttr(m, "guid", lvl::Upper(lvl::Guid(kSpace, "member " + label)));
                const auto from = rows->children.begin() + c.from;
                own::field(m, "SpawnDatas").children.assign(from, from + c.count);
                own::set_int(m, "FirstPhysicsPart", first + each * c.from), own::set_int(m, "PhysicsPartCount", first + each * (c.from + c.count)), own::set_int(m, "InstanceCount", c.count); // (the count is where the run ends)
                if (c.wear)
                {
                    const Names &to = of.at(c.wear->plant);
                    const Node *e = P.Get(lvl::RefOf(was, "MeshEntityType"));
                    need(e != nullptr, "a group's members have no mesh");
                    Node mesh = *e;
                    lvl::SetAttr(mesh, "guid", lvl::Upper(lvl::Guid(kSpace, "mesh " + label))), own::set_ref(mesh, "Mesh", to.mesh);
                    own::set_ref(m, "MeshEntityType", lvl::IdOf(mesh)), own::set_ref(m, "MemberType", to.entity), own::set_text(m, "Name", pack.plant(c.wear->plant).object);
                    P.Add(std::move(mesh), false);
                }
                if (k) now.push_back(lvl::IdOf(m)), P.Add(std::move(m), false);
                else *P.Get(id) = std::move(m);
            }
        }
        std::vector<Node> &refs = own::field(*P.Get(g), "MemberDatas").children;
        const Node pattern = refs.empty() ? Node{} : refs[0];
        refs.clear();
        for (const std::string &id : now) refs.push_back(pattern), lvl::SetAttr(refs.back(), "ref", id);
    }
    main->bytes = lvl::WriteDbx(P.roots);
    own::put_in(entries, std::move(made), kPrograms);
}

} // namespace bf::reborn::large::arran::plants
