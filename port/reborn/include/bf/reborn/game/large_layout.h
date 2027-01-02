// What Large Conquest has beyond its three islands, read from texts: a file for each part of the sea (game/large/*.inc), a line
// for each thing. The words are explained in docs/r2d/large-map.md. The program has the texts built in; with BF_LARGE_LAYOUT the
// level tool reads them from a folder.
//
// The sea map of Rush (docs/r2d/rush.md) is made of the same five small islands, nearer to each other: it reads the same files, each
// moved as a whole, and a file of its own behind them (game/rush/4-gilbert-ground.inc).
#pragma once

#include "level_build.h"
#include "large_places.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

namespace bf::reborn::map_picture
{
struct Picture;
}

namespace bf::reborn::large
{

// A body of land of one of the three islands, set down once more: its ground, its beach and its light. By whole steps of 128 m
// and never turned, so everything baked for it stays right. `cut`: a round piece out of a larger island; `bare`: nothing that
// stands there comes along.
struct Piece { int of; double x, z; int by_x, by_z; double reach; bool cut, bare; };
// The ground of the small islands and of the open sea shaped: 'f' level inside a box, 'r' raised to at least that height.
// 's' smoothed in a circle, `top` times; 'b' the bed of a way, level across and without steps along it (`way`: its corners).
struct Shape { char kind; double x, z, half_x, half_z, heading, top, blend; bool here; std::vector<std::array<double, 2>> way; };
struct Berth { bool us; int slot; double x, z, bow; };                // a carrier: its middle, and where its bow looks
struct Start { double x, z, heading; };
// `along`: the way its start places lie, when none are given. `rides`: tanks and jeeps for the side that holds it.
struct Ride { std::string what; double x, z, heading; };
struct NewFlag { std::string name; double x, z, along, radius; int from; std::vector<Start> starts; std::vector<Ride> rides; };
struct Put { std::string what; double x, z, heading, up; bool lean, sea; int from; }; // `up`: over the ground, or over the sea
struct Scene { double ox, oz, reach, x, z, heading; int from; };      // what stands round a place of an island, once more
struct Dock { double x, z, heading; int parts, boats; int from; };    // x, z: its beginning on dry land
struct Boat { double x, z, heading; int from; };
struct Gun { std::string what; double x, z, heading, up; int from; };
struct Keep { double x, z, reach; };                                  // no rock of the sea there
// What lies flat on the ground, as the game's roads do: no grass grows on it. A road follows its corners; a mark is a box.
struct Road { std::string kind; double wide; std::vector<std::array<double, 2>> way; int from; };
struct Mark { std::string kind; double x, z, half_x, half_z, heading; int from; };
struct Painted { char kind; double x, z, half_x, half_z, heading, blend; }; // the ground itself: 'd' dirt, 's' sand, 'g' neither
struct Wires { std::vector<std::array<double, 2>> way; int from; };       // a line of poles with wires between them
struct Without { std::string what; double x, z, reach; };                // nothing of that kind there ("": nothing at all), whatever a file read before says

struct Sea;
struct Report;
// A land of our own in the place of the game's islands (arran_land.h), for a layout that is `alone`: its heights come with the program,
// and its ground's file is made by its own maker.
struct OwnLand
{
    std::vector<uint16_t> (*heights)();                            // 2,048 x 2,048 places of 1 m, in the ground's units, the northern row first
    void (*build)(Sea &, const std::filesystem::path &, Report &); // writes the ground's file
    void (*programs)(std::vector<uint8_t> &);                      // changes Wake Island's ground programs in the level's list of them
    void (*picture)(std::vector<uint8_t> &, const Sea &);          // paints the picture that they all read, the baked light of the island
    void (*names)(const bf1943::lvl::Partition &, const std::string &, std::unordered_map<int, std::string> &) = nullptr; // what a layout calls the members of a level's groups
    void (*plants)(std::vector<bf1943::lvl::OutEntry> &, const bf1943::lvl::Archive &) = nullptr;                        // one of the last steps, out of the levels' common files: our plants
    void (*light)(bf1943::lvl::Partition &, std::unordered_set<std::string> &) = nullptr;                                // the sky, the weather and the sounds that the level names, and what Iwo Jima's files give for them
    void (*light_files)(std::vector<bf1943::lvl::OutEntry> &, const bf1943::lvl::Archive &, const bf1943::lvl::Archive &) = nullptr; // the last step: our weather, out of Iwo Jima's files and the common ones
    void (*chart)(map_picture::Picture &, const Sea &, const std::vector<std::array<double, 7>> &) = nullptr;            // draws the land on the map picture's sea, with the docks
};

struct Layout
{
    std::vector<Piece> pieces;
    std::vector<Shape> shapes;
    std::vector<Berth> berths;
    std::vector<NewFlag> flags;
    std::vector<Put> puts;
    std::vector<Scene> scenes;
    std::vector<Dock> docks;
    std::vector<Boat> boats;
    std::vector<Gun> guns;
    std::vector<Keep> keeps;
    std::vector<Road> roads, burns; // burns: running water, on a land of our own (arran_burns.h)
    std::vector<Mark> marks;
    std::vector<Painted> paints;
    std::vector<Wires> wires;
    std::vector<Without> withouts;
    std::vector<std::string> files;
    std::array<double, 3> view{0, 0, 10400}; // the deploy screen's map: its middle and how far off its camera is
    std::array<double, 6> eye{0, 90, -300, 0, 0, 0}; // where the level's own camera is, and what it looks at (above the sea's level)
    std::string text;   // all of it as it was read, for a stamp
    bool alone = false; // the three islands lend their ground and their things to the small ones, and none of them is there
    const OwnLand *land = nullptr; // not small islands, but a land of our own

    // A file whose places all lie so much further, by whole steps of 128 m: an island where another map has it.
    void read_at(const std::string &name, const std::string &text, int by_x, int by_z)
    {
        this->text += std::to_string(by_x) + " " + std::to_string(by_z) + " ";
        const std::array<size_t, 15> had{pieces.size(), shapes.size(), flags.size(), puts.size(), scenes.size(), docks.size(), boats.size(), guns.size(), keeps.size(), roads.size(), marks.size(), paints.size(), wires.size(), berths.size(), burns.size()};
        read(name, text);
        auto each = [](auto &list, size_t from, auto go) { for (; from < list.size(); ++from) go(list[from]); };
        auto move = [&](auto &q) { q.x += by_x, q.z += by_z; };
        auto way = [&](auto &q) { for (auto &w : q.way) w[0] += by_x, w[1] += by_z; };
        each(pieces, had[0], [&](Piece &q) { q.by_x += by_x, q.by_z += by_z; });
        each(shapes, had[1], [&](Shape &q) { move(q), way(q); });
        each(flags, had[2], [&](NewFlag &q) { move(q); for (Start &v : q.starts) move(v); for (Ride &v : q.rides) move(v); });
        each(puts, had[3], move), each(scenes, had[4], move), each(docks, had[5], move), each(boats, had[6], move), each(guns, had[7], move), each(keeps, had[8], move);
        each(roads, had[9], way), each(marks, had[10], move), each(paints, had[11], move), each(wires, had[12], way), each(berths, had[13], move), each(burns, had[14], way);
    }
    // What the words `without` take out again.
    void leave_out()
    {
        for (const Without &w : withouts)
        {
            auto there = [&](double x, double z) { return std::hypot(x - w.x, z - w.z) <= w.reach; };
            auto kind = [&](const char *k) { return w.what.empty() || w.what == k; };
            std::erase_if(puts, [&](const Put &q) { return (w.what.empty() || q.what == w.what) && there(q.x, q.z); });
            std::erase_if(guns, [&](const Gun &q) { return (w.what.empty() || q.what == w.what) && there(q.x, q.z); });
            if (kind("scene")) std::erase_if(scenes, [&](const Scene &q) { return there(q.x, q.z); });
            if (kind("dock")) std::erase_if(docks, [&](const Dock &q) { return there(q.x, q.z); });
            if (kind("mark")) std::erase_if(marks, [&](const Mark &q) { return there(q.x, q.z); });
            if (kind("road")) std::erase_if(roads, [&](const Road &q) { return there(q.way[0][0], q.way[0][1]) || there(q.way.back()[0], q.way.back()[1]); });
            if (kind("burn")) std::erase_if(burns, [&](const Road &q) { return there(q.way[0][0], q.way[0][1]) || there(q.way.back()[0], q.way.back()[1]); });
            if (kind("wires")) std::erase_if(wires, [&](const Wires &q) { return there(q.way[0][0], q.way[0][1]) || there(q.way.back()[0], q.way.back()[1]); });
            if (kind("keep")) std::erase_if(keeps, [&](const Keep &q) { return there(q.x, q.z); });
        }
    }

    void read(const std::string &name, const std::string &text)
    {
        const int from = int(files.size());
        files.push_back(name);
        this->text += name + "\n" + text;
        std::istringstream all(text);
        std::string line;
        for (int row = 1; std::getline(all, line); ++row)
        {
            if (const size_t hash = line.find('#'); hash != std::string::npos) line.resize(hash);
            std::vector<std::string> w;
            for (size_t k = 0; k < line.size();)
            {
                if (line[k] == ' ' || line[k] == '\t' || line[k] == '\r') { ++k; continue; }
                const bool quoted = line[k] == '"';
                const size_t end = quoted ? line.find('"', k + 1) : line.find_first_of(" \t\r", k);
                w.push_back(line.substr(k + quoted, end == std::string::npos ? end : end - k - quoted));
                k = end == std::string::npos ? line.size() : end + quoted;
            }
            if (w.empty()) continue;
            auto wrong = [&](const std::string &why) { throw std::runtime_error(name + ", line " + std::to_string(row) + ": " + why); };
            auto num = [&](size_t k) {
                if (k >= w.size()) wrong("a number is missing");
                char *end = nullptr;
                const double v = std::strtod(w[k].c_str(), &end);
                if (!end || *end) wrong("not a number: " + w[k]);
                return v;
            };
            auto has = [&](const char *what) { for (size_t k = 1; k < w.size(); ++k) if (w[k] == what) return true; return false; };
            auto corners = [&](size_t k) { // x z x z ...
                std::vector<std::array<double, 2>> o;
                for (; k + 1 < w.size(); k += 2) o.push_back({num(k), num(k + 1)});
                if (o.size() < 2 || k != w.size()) wrong("a way needs two or more corners, x and z each");
                return o;
            };
            auto flag_here = [&]() -> NewFlag & { if (flags.empty() || flags.back().from != from) wrong("comes behind its file's flag"); return flags.back(); };
            auto side = [&](size_t k) { if (k >= w.size() || (w[k] != "us" && w[k] != "japan")) wrong("us or japan"); return w[k] == "us"; };
            if (w[0] == "island") pieces.push_back({int(num(1)), num(2), num(3), int(num(4)), int(num(5)), num(6), has("cut"), has("bare")});
            else if (w[0] == "flat") { if (w.size() < 8) wrong("flat x z half_x half_z heading over blend"); const bool here = w[6] == "-"; shapes.push_back({'f', num(1), num(2), num(3), num(4), num(5), here ? 0 : num(6), num(7), here, {}}); }
            else if (w[0] == "raise") shapes.push_back({'r', num(1), num(2), num(3), num(3), 0, num(4), num(5), false, {}});
            else if (w[0] == "smooth") shapes.push_back({'s', num(1), num(2), num(3), num(3), 0, num(4), num(3) * .4, false, {}});
            else if (w[0] == "bed") shapes.push_back({'b', 0, 0, num(1) / 2, 0, 0, 0, num(2), false, corners(3)});
            else if (w[0] == "carrier") berths.push_back({side(1), int(num(2)), num(3), num(4), num(5)});
            else if (w[0] == "flag") flags.push_back({w.size() > 1 ? w[1] : "", num(2), num(3), num(4), num(5), from, {}, {}});
            else if (w[0] == "start") flag_here().starts.push_back({num(1), num(2), num(3)});
            else if (w[0] == "tank" || w[0] == "jeep") flag_here().rides.push_back({w[0], num(1), num(2), num(3)});
            else if (w[0] == "road")
            {
                if (w.size() < 2 || (w[1] != "dirt" && w[1] != "track" && w[1] != "path" && w[1] != "burn")) wrong("road dirt, track, path or burn");
                (w[1] == "burn" ? burns : roads).push_back({w[1], num(2), corners(3), from});
            }
            else if (w[0] == "mark")
            {
                static const char *const known[] = {"oil", "tires", "leaves", "trash", "wet", "bare"};
                if (w.size() < 2 || std::find(std::begin(known), std::end(known), w[1]) == std::end(known)) wrong("mark oil, tires, leaves, trash, wet or bare");
                marks.push_back({w[1], num(2), num(3), num(4), num(5), num(6), from});
            }
            else if (w[0] == "paint")
            {
                if (w.size() < 2 || (w[1] != "dirt" && w[1] != "sand" && w[1] != "green")) wrong("paint dirt, sand or green");
                paints.push_back({w[1][0], num(2), num(3), num(4), num(5), num(6), num(7)});
            }
            else if (w[0] == "wires") wires.push_back({corners(1), from});
            else if (w[0] == "put") puts.push_back({w.size() > 1 ? w[1] : "", num(2), num(3), num(4), w.size() > 5 && w[5] != "lean" ? num(5) : 0, has("lean"), has("sea"), from});
            else if (w[0] == "scene") scenes.push_back({num(1), num(2), num(3), num(4), num(5), num(6), from});
            else if (w[0] == "dock") docks.push_back({num(1), num(2), num(3), int(num(4)), int(num(5)), from});
            else if (w[0] == "boat") boats.push_back({num(1), num(2), num(3), from});
            else if (w[0] == "gun") guns.push_back({w.size() > 1 ? w[1] : "", num(2), num(3), num(4), w.size() > 5 ? num(5) : 0, from});
            else if (w[0] == "keep") keeps.push_back({num(1), num(2), num(3)});
            else if (w[0] == "view") view = {num(1), num(2), num(3)};
            else if (w[0] == "eye") eye = {num(1), num(2) + kWater, num(3), num(4), num(5) + kWater, num(6)};
            else if (w[0] == "without") withouts.push_back({w.size() > 4 ? w[4] : "", num(1), num(2), num(3)});
            else if (w[0] != "way" && w[0] != "note") wrong("an unknown word: " + w[0]); // (a way on foot: for the checker alone)
            if (w[0] == "island" && (pieces.back().of < 0 || pieces.back().of >= kIslands || pieces.back().by_x % kStep || pieces.back().by_z % kStep)) wrong("an island goes by whole steps of 128 m");
        }
    }

    static const std::array<std::array<const char *, 2>, 9> &texts()
    {
        static constexpr std::array<std::array<const char *, 2>, 9> built{{
            {"1-middle",
#include "large/1-middle.inc"
            },
            {"2-lighthouse",
#include "large/2-lighthouse.inc"
            },
            {"3-strait",
#include "large/3-strait.inc"
            },
            {"4-north",
#include "large/4-north.inc"
            },
            {"5-west",
#include "large/5-west.inc"
            },
            {"6-shoals",
#include "large/6-shoals.inc"
            },
            {"7-docks",
#include "large/7-docks.inc"
            },
            {"8-sea",
#include "large/8-sea.inc"
            },
            {"9-bridge",
#include "large/9-bridge.inc"
            },
        }};
        return built;
    }
    static Layout make()
    {
        Layout l;
        if (const char *folder = std::getenv("BF_LARGE_LAYOUT"); folder && *folder)
        {
            std::vector<std::filesystem::path> all;
            for (const auto &e : std::filesystem::directory_iterator(folder)) if (e.path().extension() == ".inc") all.push_back(e.path());
            std::sort(all.begin(), all.end());
            for (const auto &p : all)
            {
                std::ifstream f(p, std::ios::binary);
                std::string t((std::istreambuf_iterator<char>(f)), {});
                const size_t a = t.find("R\"places("), b = t.rfind(")places\"");
                if (a == std::string::npos || b == std::string::npos) throw std::runtime_error(p.filename().string() + " is not framed by R\"places( and )places\"");
                l.read(p.filename().string(), t.substr(a + 9, b - a - 9));
            }
            return l;
        }
        for (const auto &f : texts()) l.read(f[0], f[1]);
        return l;
    }
    static const Layout &the() { static const Layout l = make(); return l; }

    // The sea map of Rush: a chain from the west to the east that bends like the reef of an atoll. The water between two islands is
    // 60 to 100 m wide.
    static Layout make_gilbert()
    {
        Layout l;
        l.alone = true;
        struct At { int file, x, z; };
        static constexpr At kAt[] = {{0, 0, 128}, {1, 0, -256}, {2, 0, 128}, {3, -256, 768}, {4, 128, 128}, {8, 0, 128}}; // (the bridge goes with its two islands)
        for (const At &a : kAt) l.read_at(texts()[size_t(a.file)][0], texts()[size_t(a.file)][1], a.x, a.z);
        std::string text =
#include "rush/4-gilbert-ground.inc"
            ;
#if defined(BF_DEV_TOOLS) || defined(BF_LEVEL_TOOL)
        if (const char *folder = std::getenv("BF_RUSH_LAYOUT"); folder && *folder) // a developer's file of that name goes first, as with the maps' other texts
            if (std::ifstream f(std::filesystem::path(folder) / "sea_rush-ground.inc", std::ios::binary); f)
            {
                const std::string t((std::istreambuf_iterator<char>(f)), {});
                const size_t a = t.find("R\"places("), b = t.rfind(")places\"");
                text = a == std::string::npos || b == std::string::npos ? t : t.substr(a + 9, b - a - 9);
            }
#endif
        l.read("4-gilbert-ground", text);
        l.leave_out();
        return l;
    }
    static const Layout &gilbert()
    {
#if defined(BF_DEV_TOOLS) || defined(BF_LEVEL_TOOL)
        // A developer's look at a land of our own in the place of this map: BF_DEV_LAND is the name that it has there.
        if (const char *name = std::getenv("BF_DEV_LAND"); name && *name && other_land())
            if (const Layout *l = other_land()(name)) return *l;
#endif
        static const Layout l = make_gilbert();
        return l;
    }
    using Lands = const Layout *(*)(const std::string &);
    static Lands &other_land() { static Lands is = nullptr; return is; } // (a land of our own sets it)
};

} // namespace bf::reborn::large
