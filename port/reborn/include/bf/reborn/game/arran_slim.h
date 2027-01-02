// A level of the island is put together out of four of the game's own (large_objects.h) and brings along whatever these hold: houses that
// do not stand here with their pictures, palms, the sirens of an air raid, a whole list of programs of each. The game keeps every file of a
// level in its 512 MB of memory for as long as that level is played, named or not, and the island had filled them nearly to the last
// (docs/r2d/arran.md, "The game's own memory"). So at the very end, when nothing more is put in, everything goes that nothing names any
// more. Knows archives alone and no game memory, as own_things.h.
#pragma once

#include "own_things.h"

#include <set>

namespace bf::reborn::large::slim
{

inline constexpr int kRecipe = 1; // counts up whenever this file leaves something else out

// The most that a level of the island may hold, unpacked and in MB. When such a level is loaded the game has 272 MB and 1.05 times this in its
// memory, up to 10 MB more when many men fight and a few more while one level goes and the next comes: 470. 512 is all there is.
inline constexpr double kMost = 175;

struct Said
{
    size_t files = 0, things = 0;        // left out: files, and things in the level's own file that the level does not make
    double was = 0, now = 0;             // the whole level unpacked, in MB
    double lists_were = 0, lists = 0;    // of it the lists of programs
    std::vector<std::string> names;      // what went, as the files were called, in small letters
};

using own::Key, own::Shaders;
constexpr double kMB = 1048576;

inline std::string stem_of(const std::string &file) // a file's name in small letters, without its ending
{
    std::string s = lvl::Lower(file);
    const size_t dot = s.rfind('.'), slash = s.rfind('/');
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) s.resize(dot);
    return s;
}
// A file that the game finds by a model's name with something behind it: that model's name, or nothing.
inline std::string model_of(const std::string &stem)
{
    for (const std::string end : {"_occludermesh", "_irradiance"}) if (stem.ends_with(end)) return stem.substr(0, stem.size() - end.size());
    const size_t at = stem.rfind("_lod");
    if (at == std::string::npos) return {};
    size_t k = at + 4;
    while (k < stem.size() && stem[k] >= '0' && stem[k] <= '9') ++k;
    const std::string rest = stem.substr(k);
    return k > at + 4 && (rest == "_data" || rest == "_soot") ? stem.substr(0, at) : std::string();
}
// The model of a surface by the surface's name, `<the model>/<the shader>`, out of the models given. Nothing: it is of none of them.
inline std::string model_in(const std::string &surface, const std::unordered_set<std::string> &models)
{
    for (size_t cut = surface.find('/'); cut != std::string::npos; cut = surface.find('/', cut + 1))
        if (const std::string m = surface.substr(0, cut); models.count(m)) return m;
    return {};
}
// Pictures, corners, sounds and shapes name nothing.
inline bool tells(const std::string &type)
{
    for (const char *mute : {"XenonTexture", "MeshData", "Dx9ShaderDatabase", "HavokPhysicsData", "Wave", "ImpulseResponse", "GrannyAnimation", "SootMesh", "TerrainHeightfield", "MaterialMap"})
        if (type == mute) return false;
    return true;
}
// Only things, pictures and sounds of the game's may go: what an effect, a figure or the level itself needs is found in other ways than by
// name too. Rush asks for its own while it is played, the surfaces' pictures belong to the surfaces, and the game's common files name one rock.
inline bool may_go(const std::string &low)
{
    for (const char *stays : {"textures/ui/", "objects/vegetation/middlegrowth/cliff_01/cliff_01"}) if (low.starts_with(stays)) return false;
    if (low.find("rush") != std::string::npos) return false;
    for (const char *may : {"objects/", "textures/", "terrains/", "sound/"}) if (low.starts_with(may)) return true;
    return false;
}

// Every name in a file, in small letters. The game writes them out: alone, with an ending, with the number of a thing behind them, or several
// in one text. `f` gets each as it stands, without its ending and without its last part.
template <class F> void each_name(const Bytes &b, const F &f)
{
    std::string run;
    const auto say = [&](const std::string &s) {
        const size_t slash = s.rfind('/'), dot = s.rfind('.');
        if (slash == std::string::npos) return;
        f(s), f(s.substr(0, slash));
        if (dot != std::string::npos && dot > slash) f(s.substr(0, dot));
    };
    for (size_t at = 0; at < b.size(); ++at)
    {
        run.clear();
        bool path = false, more = false;
        for (; at < b.size() && b[at] >= 32 && b[at] < 127; ++at)
        {
            const char c = char(b[at]);
            path = path || c == '/', more = more || c == '|' || c == ';' || c == ',' || c == ' ' || c == '"';
            run += c >= 'A' && c <= 'Z' ? char(c + 32) : c;
        }
        if (!path || run.size() < 4) continue;
        say(run);
        for (const char *top : {"objects/", "textures/", "terrains/", "sound/"}) // (a letter before it that is none)
            if (const size_t from = run.find(top); from != std::string::npos && from > 0) say(run.substr(from));
        if (!more) continue;
        for (size_t from = 0; from < run.size();)
        {
            const size_t to = std::min(run.find_first_of("|;, \"", from), run.size());
            if (to - from >= 4) say(run.substr(from, to - from));
            from = to + 1;
        }
    }
}

inline std::vector<std::string> pictures_in(const Bytes &b) // the pictures' names in a block of bindings (own::with_pictures)
{
    std::vector<std::string> out;
    need(b.size() > 24 && be32(&b[4]) >= 4, "a surface's programs are not as known");
    const size_t from = be32(&b[4]) - 4, n = b[23];
    need(from + n * 140 <= b.size(), "a surface's programs are not as known");
    for (size_t k = 0; k < n; ++k)
    {
        const char *name = reinterpret_cast<const char *>(&b[from + k * 140 + 4]);
        out.push_back(lvl::Lower(std::string(name, strnlen(name, 128))));
    }
    return out;
}

// What is reached by names, from whatever is let in first. A surface of a model is reached with the model, and its pictures with it.
struct Walk
{
    struct Surface { const Shaders *list = nullptr; const Shaders::Owner *owner = nullptr; std::string name, model; };
    const std::vector<lvl::OutEntry> &files;
    std::vector<std::string> stems;                                              // of each file
    std::unordered_map<std::string, std::vector<int>> by, baked, drawn;          // by a name: what answers to it (a file, or a surface from -1 down); a model's baked files; its surfaces
    std::vector<Surface> surfaces;
    std::vector<uint8_t> file_in, surface_in;
    std::vector<int> todo;
    std::unordered_map<int, Bytes> instead;                                      // what a file says, where that is not what it holds

    Walk(const std::vector<lvl::OutEntry> &entries, const std::vector<std::pair<size_t, Shaders>> &lists, const std::string &home) : files(entries), file_in(entries.size())
    {
        std::unordered_set<std::string> models;
        for (size_t i = 0; i < files.size(); ++i)
        {
            stems.push_back(stem_of(files[i].name));
            const std::string &s = stems.back();
            by[s].push_back(int(i));
            if (s.starts_with(home)) by[s.substr(home.size())].push_back(int(i)); // what lies in the level's own folder is called without it too
            if (const std::string m = model_of(s); !m.empty()) baked[m].push_back(int(i)), models.insert(m);
            if (files[i].type.ends_with("MeshSet")) models.insert(s);
        }
        for (const auto &[at, list] : lists)
        {
            std::map<Key, const Shaders::Owner *> owner;
            for (const Shaders::Owner &o : list.owners) owner[o.key] = &o;
            for (const Shaders::Name &n : list.names[0])
            {
                Surface x{&list, owner.at(n.key), lvl::Lower(n.text), {}};
                x.model = model_in(x.name, models);
                const int number = -1 - int(surfaces.size());
                (x.model.empty() ? by[x.name] : drawn[x.model]).push_back(number);
                surfaces.push_back(std::move(x));
            }
        }
        surface_in.resize(surfaces.size());
    }
    void go(int what)
    {
        uint8_t &in = what < 0 ? surface_in[size_t(-1 - what)] : file_in[size_t(what)];
        if (!in) in = 1, todo.push_back(what);
    }
    void all(const std::unordered_map<std::string, std::vector<int>> &of, const std::string &name)
    {
        if (const auto it = of.find(name); it != of.end()) for (const int i : it->second) go(i);
    }
    void named_in(const Bytes &b) { each_name(b, [&](const std::string &name) { all(by, name); }); }
    void run()
    {
        while (!todo.empty())
        {
            const int i = todo.back();
            todo.pop_back();
            if (i < 0)
            {
                const Surface &x = surfaces[size_t(-1 - i)];
                for (const uint16_t e : x.owner->entries)
                    for (const size_t word : {40u, 44u})
                        if (const uint32_t k = be32(&x.list->entries.at(e)[word]); k < x.list->bindings.size())
                            for (const std::string &picture : pictures_in(x.list->bindings[k])) all(by, picture);
                continue;
            }
            const lvl::OutEntry &f = files[size_t(i)];
            const std::string &s = stems[size_t(i)];
            if (f.type.ends_with("MeshSet")) all(baked, s), all(drawn, s);
            if (const std::string m = model_of(s); !m.empty()) all(by, m), all(baked, m), all(drawn, m);
            if (const auto it = instead.find(i); it != instead.end()) named_in(it->second);
            else if (tells(f.type)) named_in(f.bytes);
        }
    }
};

// A list of programs with the surfaces alone that `surface` lets stay, and the names of models' parts that `part` does. With all of them it
// is the list as it was, to the byte.
template <class F, class G> Bytes only(const Shaders &from, const F &surface, const G &part)
{
    Shaders s;
    s.version = from.version, s.flag = from.flag;
    std::set<Key> stay, corners;
    for (const Shaders::Name &n : from.names[0]) if (surface(n)) stay.insert(n.key), s.names[0].push_back(n);
    s.names[1] = from.names[1];
    for (const Shaders::Name &n : from.names[2]) if (part(n)) corners.insert(n.key), s.names[2].push_back(n);
    using Marks = std::vector<uint8_t>;
    Marks entry(from.entries.size()), vertex(from.vertex.size()), pixel(from.pixel.size()), binding(from.bindings.size()), half(from.halves.size()), word(from.words.size());
    for (const Shaders::Owner &o : from.owners) if (stay.count(o.key)) for (const uint16_t e : o.entries) entry.at(e) = 1;
    for (size_t e = 0; e < entry.size(); ++e)
    {
        if (!entry[e]) continue;
        const uint8_t *of = &from.entries[e][32];
        vertex.at(be32(of)) = 1, pixel.at(be32(of + 4)) = 1, binding.at(be32(of + 8)) = 1, binding.at(be32(of + 12)) = 1;
        Key k;
        std::memcpy(k.data(), &from.records.at(e)[32], 16);
        corners.insert(k);
    }
    for (const auto &[marks, programs] : {std::pair{&vertex, &from.vertex}, std::pair{&pixel, &from.pixel}})
        for (size_t k = 0; k < marks->size(); ++k)
            if (const Shaders::Program &p = (*programs)[k]; (*marks)[k]) binding.at(p.binding) = 1, half.at(p.half) = 1, word.at(p.word) = 1;
    const auto numbers = [](const Marks &m) { std::vector<uint32_t> now(m.size()); uint32_t k = 0; for (size_t i = 0; i < m.size(); ++i) if (m[i]) now[i] = k++; return now; };
    const auto pick = [](const Marks &m, const auto &all, auto &to) { for (size_t i = 0; i < m.size(); ++i) if (m[i]) to.push_back(all[i]); };
    const std::vector<uint32_t> e_now = numbers(entry), v_now = numbers(vertex), p_now = numbers(pixel), b_now = numbers(binding), h_now = numbers(half), w_now = numbers(word);
    pick(binding, from.bindings, s.bindings), pick(half, from.halves, s.halves), pick(word, from.words, s.words), pick(vertex, from.vertex, s.vertex), pick(pixel, from.pixel, s.pixel);
    for (auto *programs : {&s.vertex, &s.pixel}) for (Shaders::Program &p : *programs) p.binding = b_now[p.binding], p.half = h_now[p.half], p.word = w_now[p.word];
    pick(entry, from.entries, s.entries), pick(entry, from.records, s.records);
    for (Bytes &b : s.entries) set32(&b[32], v_now[be32(&b[32])]), set32(&b[36], p_now[be32(&b[36])]), set32(&b[40], b_now[be32(&b[40])]), set32(&b[44], b_now[be32(&b[44])]);
    for (const auto &c : from.corners) if (corners.count(c.first)) s.corners.push_back(c);
    for (const Shaders::Owner &o : from.owners)
        if (stay.count(o.key)) { Shaders::Owner now = o; for (uint16_t &e : now.entries) e = uint16_t(e_now[e]); s.owners.push_back(std::move(now)); }
    return s.write();
}

// The level's own file keeps the patterns from which the makers copied, and what they took off the level's list: the game makes none of it,
// but its names keep a whole carrier in the memory. What is a thing in the world goes if neither the list nor anything on it names it.
inline size_t without_leftovers(lvl::Partition &p)
{
    std::unordered_map<std::string, const Node *> by;
    for (const Node &n : p.part->children) if (n.tag == "instance") by[lvl::IdOf(n)] = &n;
    std::unordered_set<std::string> made{lvl::IdOf(*p.level)};
    std::vector<std::string> todo{lvl::IdOf(*p.level)};
    const auto refs = [&](const auto &self, const Node &n) -> void {
        if (const std::string *r = n.Attr("ref"); r && r->find('/') == std::string::npos)
            if (const std::string id = lvl::Lower(*r); by.count(id) && made.insert(id).second) todo.push_back(id);
        for (const Node &c : n.children) self(self, c);
    };
    while (!todo.empty())
    {
        const Node *n = by.at(todo.back());
        todo.pop_back(), refs(refs, *n);
    }
    by.clear();
    return std::erase_if(p.part->children, [&](const Node &n) {
        if (n.tag != "instance" || made.count(lvl::IdOf(n))) return false;
        const std::string k = own::kind(n);
        return k.ends_with("EntityData") || k == "ReferenceObjectData";
    });
}

// `base`: the level whose files it began with, `ground`: the file with its ground, `common`: the one with what all levels share. Throws when a
// file is not as known, and has changed nothing then.
inline Said leave_out(std::vector<lvl::OutEntry> &entries, const std::string &folder, const std::string &base, const std::filesystem::path &ground, const std::filesystem::path &common)
{
    Said said;
    const std::string home = "levels/" + folder + "/", first = "levels/" + base + "/";
    size_t own_file = entries.size(), loaded_file = entries.size();
    std::vector<std::pair<size_t, Shaders>> lists; // in the order in which the game has them: the base's first
    for (size_t i = 0; i < entries.size(); ++i)
    {
        const std::string low = lvl::Lower(entries[i].name);
        said.was += double(entries[i].bytes.size()) / kMB;
        if (low == "levels/" + folder + ".dbx") own_file = i;
        if (low == first + "levelreferencedassetsdata.dbx") loaded_file = i;
        if (entries[i].type == "Dx9ShaderDatabase") lists.emplace_back(i, Shaders(entries[i].bytes)), said.lists_were += double(entries[i].bytes.size()) / kMB;
    }
    need(own_file < entries.size() && loaded_file < entries.size() && !lists.empty() && lvl::Lower(entries[lists[0].first].name) == first + "shaders/single.res", "the level is not put together as known");

    // The level's own file, without what it does not make. What the map's picture leaves out counts for no name: Wake Island's sky stands there.
    lvl::Partition level;
    need(level.Load(entries[own_file].bytes) && level.level, "the level's own file is not as known");
    said.things = without_leftovers(level);
    Node &map = own::field(*level.level, "MinimapSettings");
    std::vector<Node> &replaced = own::field(map, "ObjectsToReplace").children, &instead = own::field(map, "MinimapObjects").children;
    need(replaced.size() == instead.size(), "the level's map has other lists than known");
    std::vector<Node> left_out_was, instead_was;
    left_out_was.swap(replaced), instead_was.swap(instead);

    Walk walk(entries, lists, home);
    walk.instead[int(own_file)] = lvl::WriteDbx(level.roots);
    // The sheet of all smoke and fire lies there twice: the game asks for it by the level's name.
    std::unordered_set<std::string> twice;
    for (const char *f : {"emittertexturealpha", "emittertexturenormals"}) if (walk.by.count(home + f) && walk.by.count(first + f)) twice.insert(first + f);
    std::map<size_t, Bytes> changed;
    const std::string level_name = lvl::TextOf(*level.level, "Name");
    for (const std::string &was : twice)
        for (const int i : walk.by.at(home + was.substr(first.size())))
            if (entries[size_t(i)].type == "<non-resource>")
            {
                std::vector<Node> roots;
                need(lvl::ParseDbx(entries[size_t(i)].bytes, roots) && !roots.empty() && !roots[0].children.empty() && !level_name.empty(), "the sheet of the smoke is not as known");
                const std::string name = lvl::TextOf(roots[0].children[0], "Name");
                own::set_text(roots[0].children[0], "Name", level_name + name.substr(std::min(name.rfind('/'), name.size())));
                walk.instead[i] = changed[size_t(i)] = lvl::WriteDbx(roots);
            }
    for (size_t i = 0; i < entries.size(); ++i)
        if (!may_go(lvl::Lower(entries[i].name)) && i != loaded_file && entries[i].type != "Dx9ShaderDatabase" && !twice.count(walk.stems[i])) walk.go(int(i));
    // What the soldiers and their weapons are drawn with is not of this level's models but of what all levels share: it stays, all of it, for
    // nobody has counted under which light of ours they need it.
    std::unordered_set<std::string> shared;
    {
        lvl::Archive all;
        need(all.Load(common, false), "what all levels share could not be read");
        for (const lvl::Entry &e : all.entries) if (e.type.ends_with("MeshSet")) shared.insert(stem_of(e.name));
    }
    for (size_t k = 0; k < walk.surfaces.size(); ++k)
    {
        const Walk::Surface &x = walk.surfaces[k];
        bool stays = x.model.empty() && !model_in(x.name, shared).empty();
        for (const char *of : {"shaders/", "systems/", "characters/", "objects/weapons/handheld/"}) stays = stays || x.name.starts_with(of);
        if (stays) walk.go(-1 - int(k));
    }
    {
        lvl::Archive land;
        need(land.Load(ground), "the level's ground could not be read");
        for (const lvl::Entry &e : land.entries) if (tells(e.type)) walk.named_in(land.Bytes(e));
    }
    walk.run();

    std::vector<uint8_t> goes(entries.size());
    std::unordered_set<std::string> stay, gone, models_gone;
    for (size_t i = 0; i < entries.size(); ++i)
    {
        goes[i] = !walk.file_in[i] && i != loaded_file && entries[i].type != "Dx9ShaderDatabase";
        (goes[i] ? gone : stay).insert(walk.stems[i]);
        if (!goes[i]) continue;
        said.names.push_back(lvl::Lower(entries[i].name));
        if (entries[i].type.ends_with("MeshSet")) models_gone.insert(walk.stems[i]);
    }
    for (size_t k = 0; k < left_out_was.size(); ++k)
        if (const std::string r = lvl::Lower(lvl::AttrOr(left_out_was[k], "ref")); stay.count(r.substr(0, r.rfind('/')))) replaced.push_back(left_out_was[k]), instead.push_back(instead_was[k]);
    changed[own_file] = lvl::WriteDbx(level.roots);
    {
        std::vector<Node> roots;
        need(lvl::ParseDbx(entries[loaded_file].bytes, roots) && !roots.empty() && !roots[0].children.empty(), "the list of what the level loads is not as known");
        std::erase_if(own::field(roots[0].children[0], "ReferencedAssets").children, [&](const Node &n) { const std::string s = lvl::Lower(n.text); return gone.count(s) && !stay.count(s); });
        changed[loaded_file] = lvl::WriteDbx(roots);
    }

    // The lists of programs: the base's without the surfaces of what went, and of the game's other ones only the surfaces that are drawn here
    // and that no list before has whole. Ours stay as they are.
    std::set<Key> had;
    std::unordered_set<std::string> parts;
    size_t number = 0;
    for (const auto &[at, list] : lists)
    {
        const size_t from = number;
        number += list.names[0].size();
        const std::string name = lvl::Lower(entries[at].name);
        const auto of = {"wake_island_s", "guadal_canal", "iwo_jima_s", "wake_island_tutorial"};
        const bool the_games = std::any_of(of.begin(), of.end(), [&](const char *f) { return name == std::string("levels/") + f + "/shaders/single.res"; });
        if (!the_games) { said.lists += double(entries[at].bytes.size()) / kMB; continue; }
        const auto key_of_entry = [&list = list](uint16_t e) { Key k; std::memcpy(k.data(), list.entries.at(e).data(), 16); return k; };
        const auto lacks = [&](const Walk::Surface &x) { // one of its pictures went
            for (const uint16_t e : x.owner->entries)
                for (const size_t word : {40u, 44u})
                    for (const std::string &picture : pictures_in(list.bindings.at(be32(&list.entries.at(e)[word])))) if (gone.count(picture) && !stay.count(picture)) return true;
            return false;
        };
        std::map<Key, bool> lets; // by the surface's key
        for (size_t k = 0; k < list.names[0].size(); ++k)
        {
            const Walk::Surface &x = walk.surfaces[from + k];
            bool let = walk.surface_in[from + k] != 0 || (at == lists[0].first && !models_gone.count(x.model) && !lacks(x));
            if (let && at != lists[0].first) let = std::any_of(x.owner->entries.begin(), x.owner->entries.end(), [&](uint16_t e) { return !had.count(key_of_entry(e)); });
            lets[list.names[0][k].key] = let;
        }
        changed[at] = only(list, [&](const Shaders::Name &n) { return lets.at(n.key); }, [&](const Shaders::Name &n) {
            const std::string part = lvl::Lower(n.text);
            const size_t lod = part.find("_lod");
            const std::string model = part.substr(0, std::min(lod, part.size()));
            if (at == lists[0].first ? models_gone.count(model) > 0 : !stay.count(model) && !shared.count(model)) return false;
            return parts.insert(part).second;
        });
        for (const Shaders::Owner &o : list.owners) if (const auto it = lets.find(o.key); it != lets.end() && it->second) for (const uint16_t e : o.entries) had.insert(key_of_entry(e));
        said.lists += double(changed[at].size()) / kMB;
    }

    for (auto &[at, bytes] : changed) entries[at].bytes = std::move(bytes);
    size_t to = 0;
    for (size_t i = 0; i < entries.size(); ++i)
    {
        if (goes[i]) continue;
        if (to != i) entries[to] = std::move(entries[i]);
        said.now += double(entries[to++].bytes.size()) / kMB;
    }
    said.files = entries.size() - to;
    entries.resize(to);
    return said;
}

} // namespace bf::reborn::large::slim
