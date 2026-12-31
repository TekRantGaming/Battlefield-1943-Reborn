// What Large Conquest has beyond its three islands, read from texts: a file for each part of the sea (game/large/*.inc), a line
// for each thing. The words are explained in docs/r2d/large-map.md. The program has the texts built in; with BF_LARGE_LAYOUT the
// level tool reads them from a folder.
#pragma once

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
#include <vector>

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
    std::vector<Road> roads;
    std::vector<Mark> marks;
    std::vector<Painted> paints;
    std::vector<Wires> wires;
    std::vector<std::string> files;

    void read(const std::string &name, const std::string &text)
    {
        const int from = int(files.size());
        files.push_back(name);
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
                if (w.size() < 2 || (w[1] != "dirt" && w[1] != "track" && w[1] != "path")) wrong("road dirt, track or path");
                roads.push_back({w[1], num(2), corners(3), from});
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
            else if (w[0] != "way" && w[0] != "note") wrong("an unknown word: " + w[0]); // (a way on foot: for the checker alone)
            if (w[0] == "island" && (pieces.back().of < 0 || pieces.back().of >= kIslands || pieces.back().by_x % kStep || pieces.back().by_z % kStep)) wrong("an island goes by whole steps of 128 m");
        }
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
        const char *const built[][2] = {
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
        };
        for (const auto &f : built) l.read(f[0], f[1]);
        return l;
    }
    static const Layout &the() { static const Layout l = make(); return l; }
};

} // namespace bf::reborn::large
