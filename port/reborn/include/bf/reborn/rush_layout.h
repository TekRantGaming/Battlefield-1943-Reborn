// The maps of the game mode Rush, read from texts (game/rush/*.inc): a file for each map, a line for each thing. The words are
// explained in docs/r2d/rush.md. The level's builder, the server's rules, the borders, the bots and the HUD all go by the same text,
// so nothing can stand in one of them and not in the others. The program has the texts built in; a build for developers reads a
// file of the same name from the folder BF_RUSH_LAYOUT first, on the server and in the players' games alike.
//
// No game memory in here (tests/rush_layout_test.cpp reads it as well).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace bf::reborn::rush
{

// The names that a map of this mode goes by. `base`: the game's level whose ground, sky and rules it has. `menu`: the map's own key,
// whatever the mode: its pictures are data/loading/maps/<menu>-day.jpg and so on, and the menus' lists know it by that.
struct Map
{
    const char *folder, *base, *level, *title, *key, *menu;
    int attackers;        // 1 the US, 2 Japan: by history, in both rounds on the map
    bool own_sea = false; // no island of the game's, but a land of ours in a sea of its own: its ground is made beside its level
};
inline constexpr Map kMaps[] = {
    {"wake_island_rush", "wake_island_s", "Levels/Wake_island_rush", "Wake Island", "wake-rush", "wake", 2},
    {"guadal_canal_rush", "guadal_canal", "Levels/Guadal_Canal_rush", "Guadalcanal", "guadalcanal-rush", "guadalcanal", 1},
    {"iwo_jima_rush", "iwo_jima_s", "Levels/Iwo_Jima_rush", "Iwo Jima", "iwo-rush", "iwo", 1},
    {"sea_rush", "wake_island_s", "Levels/Sea_rush", "Gilbert Islands", "sea-rush", "sea-rush", 1, true},
    {"isle_of_arran_rush", "wake_island_s", "Levels/Isle_of_Arran_rush", "Isle of Arran", "arran-rush", "arran", 1, true}, // (bf/reborn/arran.h has its other modes)
};
// The first version that has these levels. A match with Rush in its rotation says it (gm_host.cpp, server/manager.py), so an older
// game is told to update instead of waiting for a level it does not have. scripts/r2d/test_version_gate.py compares the two.
inline constexpr const char *kNeedsVersion = "0.4.9.2";
inline constexpr int kTickets = 75; // the attackers' at the start and after each base (docs/r2d/rush.md has the source)
// Of a side's places to start at a base the first six are for every match. Those behind them are for a match with more than 32
// places, where twice as many come back at once (rush_server.inc, KeepStarts).
inline constexpr size_t kStartsFor32 = 6;

// The name of a base's place to start from, as the level has it for the program: the game's capture point is known by it on the
// server and in every player's game. What players read is the base's own name.
inline std::string point_name(size_t base, bool attack)
{
    return "RUSH_" + std::to_string(base + 1) + (attack ? "_ATTACK" : "_DEFEND");
}
// And back: the base from 0 and the side, or -1 for a point of another kind.
inline int base_of_point(std::string_view name, bool *attack = nullptr)
{
    if (name.size() != 13 || name.substr(0, 5) != "RUSH_" || name[5] < '1' || name[5] > '9' || (name.substr(6) != "_ATTACK" && name.substr(6) != "_DEFEND"))
        return -1;
    if (attack)
        *attack = name[7] == 'A';
    return name[5] - '1';
}
constexpr const Map *map_of(std::string_view folder)
{
    for (const Map &m : kMaps)
        if (folder == m.folder)
            return &m;
    return nullptr;
}
// The folder of a map in a sea of its own: it has its own picture and its own lamps, where the others have those of the game's island.
constexpr bool own_sea(std::string_view folder)
{
    const Map *m = map_of(folder);
    return m && m->own_sea;
}
constexpr const Map *map_of_level(std::string_view level) // as a server loads it, whatever the case of the letters
{
    const auto same = [](std::string_view a, std::string_view b) {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); ++i)
        {
            const auto low = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
            if (low(a[i]) != low(b[i]))
                return false;
        }
        return true;
    };
    for (const Map &m : kMaps)
        if (same(level, m.level))
            return &m;
    return nullptr;
}

struct Spot
{
    float x = 0, y = 0, z = 0, heading = 0; // degrees from north (+z) to east (+x)
};
struct Point2
{
    float x = 0, z = 0;
};
using Ring = std::vector<Point2>;
struct Ride // a vehicle's place: it comes for the side while the base is fought for
{
    std::string what; // tank, jeep, boat, plane, aa, gun
    bool attack = false;
    Spot at;
    std::string own; // one of the island's own places instead, by the first eight letters of its id
};
struct Put // one of the game's objects set down for cover or to mark the place
{
    std::string what; // its blueprint, as the game names it, or a short name of a `kind` line
    Spot at;
};
struct Base
{
    std::string name;                // the place, as our word files or the game's own text know it
    std::array<Spot, 2> station;     // A and B: the ground they stand on, the way their front looks
    std::vector<Spot> attack, defend; // where soldiers start; the first of each is where the point itself is, the first six are for every match
    std::vector<Ride> rides;
    std::vector<Put> puts;
    Ring attack_zone, defend_zone; // where each side may be while the base is fought for
    float retreat = 0;             // the defenders' time to fall back to this base, where the usual one is too short for the way
    float odds = 0.4F;             // how much better the attackers' bots aim and react here than usual, and the defenders' worse: 0 even
};
struct Plan
{
    const Map *map = nullptr;
    std::vector<Base> bases;
    std::vector<std::string> keep;   // what of the island's Conquest stays: a carrier's point, a vehicle's place
    std::vector<std::string> gone;   // what of the island goes in this mode alone: an air raid's bunker
    Ring sea_zone;                   // where planes and boats of both sides may be (empty: as the level has it)
    bool has_ship = false;           // the attackers' carrier comes along: its middle, the way it looks
    Spot ship;
    bool has_their_ship = false;     // the defenders' carrier too, where the sea has room for both
    Spot their_ship;
    std::array<double, 3> view{};    // a sea of its own: the deploy map's middle and its camera's distance, 0 as the sea has it
    int defenders() const { return map && map->attackers == 1 ? 2 : 1; }
};

inline bool inside(const Ring &ring, float x, float z)
{
    bool in = false;
    for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++)
        if ((ring[i].z > z) != (ring[j].z > z) && x < (ring[j].x - ring[i].x) * (z - ring[i].z) / (ring[j].z - ring[i].z) + ring[i].x)
            in = !in;
    return in;
}
// Where a side starts now, by the base whose place it is. The attackers have the next one as soon as a base has fallen if it lies
// on the ground that is theirs already. Else it opens together with the ground around it (`open`), so nobody comes back in the
// middle of the defenders who are falling back.
inline bool starts_at_once(const Plan &plan, int base)
{
    if (base <= 0 || base >= int(plan.bases.size()))
        return true;
    const Ring &old = plan.bases[size_t(base) - 1].attack_zone;
    const std::vector<Spot> &next = plan.bases[size_t(base)].attack;
    return std::all_of(next.begin(), next.end(), [&](const Spot &s) { return inside(old, s.x, s.z); });
}
inline int start_base(const Plan &plan, int base, bool attacks, bool open)
{
    return attacks && !open && !starts_at_once(plan, base) ? base - 1 : base;
}
// How far a place is from the ring's line, in metres.
inline float off_ring(const Ring &ring, float x, float z)
{
    float best = 1e9F;
    for (size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++)
    {
        const float dx = ring[i].x - ring[j].x, dz = ring[i].z - ring[j].z, length = dx * dx + dz * dz;
        const float t = length > 0 ? std::fmin(1.0F, std::fmax(0.0F, ((x - ring[j].x) * dx + (z - ring[j].z) * dz) / length)) : 0;
        best = std::fmin(best, std::hypot(x - ring[j].x - t * dx, z - ring[j].z - t * dz));
    }
    return best;
}

inline Plan read_plan(const Map &map, const std::string &text)
{
    Plan plan;
    plan.map = &map;
    std::istringstream all(text);
    std::string line;
    std::vector<std::array<std::string, 2>> kinds;
    for (int row = 1; std::getline(all, line); ++row)
    {
        if (const size_t hash = line.find('#'); hash != std::string::npos)
            line.resize(hash);
        std::vector<std::string> w;
        for (size_t k = 0; k < line.size();)
        {
            if (line[k] == ' ' || line[k] == '\t' || line[k] == '\r')
            {
                ++k;
                continue;
            }
            const bool quoted = line[k] == '"';
            const size_t end = quoted ? line.find('"', k + 1) : line.find_first_of(" \t\r", k);
            w.push_back(line.substr(k + quoted, end == std::string::npos ? end : end - k - quoted));
            k = end == std::string::npos ? line.size() : end + quoted;
        }
        if (w.empty())
            continue;
        const auto wrong = [&](const std::string &why) { throw std::runtime_error(std::string(map.folder) + ", line " + std::to_string(row) + ": " + why); };
        const auto num = [&](size_t k) {
            if (k >= w.size())
                wrong("a number is missing");
            char *end = nullptr;
            const double v = std::strtod(w[k].c_str(), &end);
            if (!end || *end || !std::isfinite(v))
                wrong("not a number: " + w[k]);
            return float(v);
        };
        const auto spot = [&](size_t k) { return Spot{num(k), num(k + 1), num(k + 2), num(k + 3)}; };
        const auto ring = [&](size_t k) {
            Ring o;
            for (; k + 1 < w.size(); k += 2)
                o.push_back({num(k), num(k + 1)});
            if (o.size() < 3 || k != w.size())
                wrong("a zone needs three or more corners, x and z each");
            return o;
        };
        const auto here = [&]() -> Base & {
            if (plan.bases.empty())
                wrong("comes behind a base");
            return plan.bases.back();
        };
        const auto side = [&](size_t k) {
            if (k >= w.size() || (w[k] != "attack" && w[k] != "defend"))
                wrong("attack or defend");
            return w[k] == "attack";
        };
        if (w[0] == "kind" && w.size() == 3)
            kinds.push_back({w[1], w[2]});
        else if (w[0] == "keep" && w.size() == 2)
            plan.keep.push_back(w[1]);
        else if (w[0] == "gone" && w.size() == 2)
            plan.gone.push_back(w[1]);
        else if (w[0] == "sea")
            plan.sea_zone = ring(1);
        else if (w[0] == "ship" && w.size() > 1 && w[1] == "defend")
            plan.has_their_ship = true, plan.their_ship = spot(2);
        else if (w[0] == "ship")
            plan.has_ship = true, plan.ship = spot(1);
        else if (w[0] == "view" && w.size() == 4)
        {
            plan.view = {num(1), num(2), num(3)};
            if (!map.own_sea || plan.view[2] < 2000 || plan.view[2] > 12000)
                wrong("view X Z DISTANCE, 2000 to 12000, on a map with a sea of its own");
        }
        else if (w[0] == "base" && w.size() == 2)
            plan.bases.push_back({}), plan.bases.back().name = w[1];
        else if (w[0] == "a" || w[0] == "b")
            here().station[w[0] == "b"] = spot(1);
        else if (w[0] == "attack")
            here().attack.push_back(spot(1));
        else if (w[0] == "defend")
            here().defend.push_back(spot(1));
        else if (w[0] == "ride")
        {
            static constexpr std::string_view known[] = {"tank", "jeep", "boat", "plane", "aa", "gun"};
            bool is = false;
            for (const std::string_view k : known)
                is = is || (w.size() > 1 && w[1] == k);
            if (!is)
                wrong("ride tank, jeep, boat, plane, aa or gun");
            here().rides.push_back({w[1], side(2), spot(3), {}});
        }
        else if (w[0] == "retreat" && w.size() == 2)
        {
            here().retreat = num(1);
            if (here().retreat < 10 || here().retreat > 90)
                wrong("retreat SECONDS, 10 to 90");
        }
        else if (w[0] == "odds" && w.size() == 2)
        {
            here().odds = num(1);
            if (here().odds < -0.5F || here().odds > 1.5F)
                wrong("odds NUMBER, -0.5 to 1.5");
        }
        else if (w[0] == "own" && w.size() == 3)
            here().rides.push_back({"own", side(2), {}, w[1]});
        else if (w[0] == "put")
        {
            if (w.size() < 6)
                wrong("put WHAT x y z heading");
            std::string what = w[1];
            for (const auto &k : kinds)
                if (k[0] == what)
                    what = k[1];
            here().puts.push_back({what, spot(2)});
        }
        else if (w[0] == "zone")
            (side(1) ? here().attack_zone : here().defend_zone) = ring(2);
        else
            wrong("an unknown word: " + w[0]);
    }
    if (plan.bases.empty() || plan.bases.size() > 5)
        throw std::runtime_error(std::string(map.folder) + ": one to five bases");
    for (const Base &b : plan.bases)
        if (b.attack.empty() || b.defend.empty() || b.attack_zone.empty() || b.defend_zone.empty())
            throw std::runtime_error(std::string(map.folder) + ": a base without a start or a zone");
    return plan;
}

// The text of a map: the built in one, or a developer's file.
inline std::string plan_text(const Map &map)
{
    static constexpr const char *built[][2] = {
        {"wake_island_rush",
#include "game/rush/1-wake.inc"
        },
        {"guadal_canal_rush",
#include "game/rush/2-guadalcanal.inc"
        },
        {"iwo_jima_rush",
#include "game/rush/3-iwo.inc"
        },
        {"sea_rush",
#include "game/rush/4-gilbert.inc"
        },
        {"isle_of_arran_rush",
#include "game/rush/5-arran.inc"
        },
    };
    std::string text;
    for (const auto &b : built)
        if (std::string_view(b[0]) == map.folder)
            text = b[1];
#if defined(BF_DEV_TOOLS)
    if (const char *folder = std::getenv("BF_RUSH_LAYOUT"); folder && *folder)
        for (const char *tail : {".txt", ".inc"})
            if (std::ifstream f(std::filesystem::path(folder) / (std::string(map.folder) + tail), std::ios::binary); f)
            {
                std::string t((std::istreambuf_iterator<char>(f)), {});
                const size_t a = t.find("R\"places("), b = t.rfind(")places\"");
                return a == std::string::npos || b == std::string::npos ? t : t.substr(a + 9, b - a - 9);
            }
#endif
    return text;
}

// The plan of a level's folder, read once; nothing for a level that is none of this mode's.
inline const Plan *plan_of(std::string_view folder)
{
    static const std::vector<Plan> all = [] {
        std::vector<Plan> o;
        for (const Map &m : kMaps)
            try
            {
                o.push_back(read_plan(m, plan_text(m)));
            }
            catch (const std::exception &e) // a text of BF_RUSH_LAYOUT; ours are read by the tests
            {
                std::fprintf(stderr, "BF rush: the plan of %s cannot be read: %s\n", std::string(m.folder).c_str(), e.what());
            }
        return o;
    }();
    for (const Plan &p : all)
        if (folder == p.map->folder)
            return &p;
    return nullptr;
}

} // namespace bf::reborn::rush
