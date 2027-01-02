// What the weapons, planes and cars of the two sides sound like on the Isle of Arran (docs/r2d/sides.md). The sounds are our own,
// out of free recordings (port/reborn/data/sides/make_sounds.py); who made these stands in port/app/notices/arran_sounds.txt.
//
// The game starts the sound of a reload or a bolt together with the movement and knows nothing of its clicks. Ours have each click
// at the moment at which that piece of the gun stops, so nothing here waits or counts.
//
// The pack holds whole wave files with plain samples, which the game's mixer reads as they are (rush_sound.h), and the orders:
//   new|A|B       a sound A that the game has not: its entry is a copy of B's
//   copy|A|B      a recipe B (when which sound plays how loud): a copy of A
//   use|R|A|B     the recipe R plays B where it played A
//   map|M|A|B     the movements whose names begin with M start the recipe B where they started A (the level's own list)
#pragma once

#include "own_things.h"
#include "sides_files.h"

#include "../../../../data/sides/sounds.h" // its text changes with the pack, so this is compiled again

BF_SIDES_PACK(sounds, BF_SIDES_SOUNDS_MADE)

namespace bf::reborn::sides::sounds
{

namespace own = large::own;
namespace lvl = bf1943::lvl;
using Node = large::Node;

inline constexpr int kRecipe = 1; // counts up whenever this file makes something else of the same pack
inline std::string word() { return std::to_string(kRecipe) + " " BF_SIDES_SOUNDS_MADE; }

inline const Pack &ours()
{
    static const Pack pack(bf_sides_sounds_pack, bf_sides_sounds_pack_end);
    return pack;
}

inline std::vector<std::vector<std::string>> orders()
{
    std::vector<std::vector<std::string>> out(1, {""});
    for (const std::uint8_t c : ours()["orders"])
        if (c == '\n') out.push_back({""});
        else if (c == '|') out.back().push_back("");
        else out.back().back() += char(c);
    for (const auto &o : out) need((o[0] == "map" || o[0] == "use") ? o.size() == 4 : (o[0] == "new" || o[0] == "copy") && o.size() == 3, "the sounds' orders are broken");
    return out;
}

// One partition of the game's or of ours, by its name without an ending.
struct Entry
{
    std::string file;
    std::vector<Node> roots;
    Entry(const Files &files, const std::string &name) : file(lvl::Lower(name) + ".dbx")
    {
        need(lvl::ParseDbx(files.read(file), roots) && !roots.empty(), name + " could not be read");
    }
    std::string ref() const { return file.substr(0, file.size() - 4) + "/" + lvl::Lower(lvl::AttrOr(roots[0], "primaryInstance")); }
    void write(Files &files) const { files.put(file, lvl::WriteDbx(roots)); }
    int turn(const std::string &was, const std::string &now) // every reference to the one goes to the other
    {
        int many = 0;
        own::each(roots[0], [&](Node &n) { if (lvl::Lower(lvl::AttrOr(n, "ref")) == was) lvl::SetAttr(n, "ref", now), ++many; });
        return many;
    }
};

// How long a sound is, which its entry says too.
inline float seconds(const Bytes &wave)
{
    need(wave.size() > 28, "a sound of ours is broken");
    return float(be32(&wave[12])) / std::bit_cast<float>(be32(&wave[0]));
}

inline constexpr const char *kSpace = "the sides' sounds"; // our ids are made out of this and a name, so the level knows them too
inline std::string made_id(const std::string &name, const char *kind) { return lvl::Lower(lvl::Guid(kSpace, lvl::Lower(name) + "/" + kind + " 1")); }

inline Bytes copy(const Files &from, const std::string &old, const std::string &name, const Bytes *wave = nullptr)
{
    own::Copy c(from.read(lvl::Lower(old) + ".dbx"), kSpace, lvl::Lower(name));
    Node &asset = c.one(wave ? "WaveAsset" : "SoundTemplate");
    own::set_text(asset, "Name", name);
    if (wave) own::field(asset, "LengthInSeconds"), lvl::SetFloat(asset, "LengthInSeconds", seconds(*wave));
    return c.write();
}

// Ours in the place of the game's, each of which must be there: those of the pack whose names begin with `which`.
inline void replace(Files &files, const std::string &which)
{
    for (const auto &[name, wave] : ours().all())
    {
        if (!name.starts_with(which)) continue;
        const std::string mine = name.substr(which.size());
        files.put(lvl::Lower(mine) + ".res", wave);
        Entry entry(files, mine);
        for (Node &n : entry.roots[0].children)
            if (n.tag == "instance" && own::kind(n) == "WaveAsset") own::field(n, "LengthInSeconds"), lvl::SetFloat(n, "LengthInSeconds", seconds(wave));
        entry.write(files);
    }
}

// The file that all levels share. What is new comes first: if anything after it goes wrong, what the level's own list names is there.
inline void common(Files &files)
{
    const auto all = orders();
    for (const auto &o : all)
        if (o[0] == "new") files.add(lvl::Lower(o[1]) + ".dbx", "<non-resource>", copy(files, o[2], o[1], &ours()["wave/" + o[1]])), files.add(o[1] + ".res", "Wave", ours()["wave/" + o[1]]);
        else if (o[0] == "copy") files.add(lvl::Lower(o[2]) + ".dbx", "<non-resource>", copy(files, o[1], o[2]));
    for (const auto &o : all)
    {
        if (o[0] != "use") continue;
        Entry recipe(files, o[1]);
        need(recipe.turn(Entry(files, o[2]).ref(), Entry(files, o[3]).ref()) > 0, o[1] + " does not play " + o[2]);
        recipe.write(files);
    }
    replace(files, "wave/");
}

// The level's own: the list that says which recipe a movement starts, and the cars' sounds.
inline void level(Files &files)
{
    Entry list(files, "levels/wake_island_s/animationsoundmap");
    for (const auto &o : orders())
    {
        if (o[0] != "map") continue;
        const std::string was = lvl::Lower(o[2]) + "/", now = lvl::Lower(o[3]) + "/" + made_id(o[3], "SoundTemplate");
        int many = 0;
        own::each(list.roots[0], [&](Node &n) {
            Node *move = lvl::Field(n, "Animation"), *sound = lvl::Field(n, "Sound");
            if (!move || !sound || !lvl::Lower(lvl::AttrOr(*move, "ref")).starts_with(o[1]) || !lvl::Lower(lvl::AttrOr(*sound, "ref")).starts_with(was)) return;
            lvl::SetAttr(*sound, "ref", now), ++many;
        });
        need(many > 0, "no movement of " + o[1] + " starts " + o[2]);
    }
    list.write(files);
    replace(files, "level/");
}

} // namespace bf::reborn::sides::sounds
