// What Conquest and Large Conquest have on the Isle of Arran (docs/r2d/arran.md): homes, flags, their starts and vehicles, the border.
// Read from a text for each (game/arran/conquest.inc, large.inc), a line for each thing. The land and what stands on it are not in
// here. The program has the texts built in; a build for developers reads a file of the same name from the folder BF_ARRAN_LAYOUT
// first, on the server and in the players' games alike.
//
//   tickets N                          each team's, where it is not the way's own
//   home us|japan ship X Z BOW         a side's carrier: its middle, the way its bow looks. A second line: a second carrier. The US
//                                      has one in every text: both sides stand on it at the end of a round.
//   home us|japan land X Z             a camp on land. Nobody can take it.
//   flag "NAME" X Z RADIUS [UP]        a flag. The first is A.
//   start X Z HEADING [UP]             where soldiers start, 2 to 12: of the flag or the camp on land before it
//   tank|jeep|plane|boat|aa|gun X Z HEADING [UP]   comes for the side that holds the flag, or that lives at the home
//   airraid X Z HEADING                behind a flag, one at most: whoever holds it can call the bombers. Stands in the middle of the land's
//                                      house radarbunker_t01 there. HEADING is the way the bombers fly, 175 m over it.
//   repair X Z X Z X Z ...             a ring in which that side's vehicles are repaired
//   safe X Z X Z X Z ...               the ring round a camp on land that the other side has no business in, as the carriers have one
//   edge X Z X Z X Z ...               where everybody may be on the ground. Without it the whole square of the sea.
//   view X Z DISTANCE                  what the deploy map shows: its middle, and how far off its camera is. From north to south that is 1,060 m
//                                      at 4300, 1,310 at 5000 to 7500, 1,580 at 8900 and 1,870 at 10400, the farthest; from west to east half as
//                                      much again. Without it the whole sea (0 0 10400).
//
// X east, Z south, in metres from the middle. HEADING in degrees from south (+z) to east (+x): 0 south, 90 east, 180 north, 270 west.
// UP: how far over the ground, or over the sea where the ground is below it: for a floor, a pier, a bridge.
//
// No game memory in here (tests/arran_layout_test.cpp reads it as well).
#pragma once

#include <bf/reborn/arran.h>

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

namespace bf::reborn::arran
{

struct Spot
{
    double x = 0, z = 0, heading = 0, up = 0;
};
struct Ride
{
    std::string what; // tank, jeep, plane, boat, aa, gun, airraid
    Spot at;
};
using Ring = std::vector<std::array<double, 2>>;
struct Place // what a flag and a home have in common
{
    Spot at;
    std::vector<Spot> starts;
    std::vector<Ride> rides;
    std::vector<Ring> repairs;
};
struct Home : Place
{
    int team = 1;      // 1 the US, 2 Japan
    bool ship = false; // a carrier, with everything that the game's own has aboard
    Ring safe;
};
struct Flag : Place
{
    std::string name; // as players read it, and the key of our word files (menu/arran_words.inc)
    double radius = 20;
};
struct Plan
{
    const Way *way = nullptr;
    int tickets = 0;
    std::vector<Home> homes;
    std::vector<Flag> flags;
    Ring edge;
    std::array<double, 3> view{}; // the deploy map's middle and its camera's distance: 0 as the land has it

    std::vector<const Home *> of(int team) const
    {
        std::vector<const Home *> out;
        for (const Home &h : homes)
            if (h.team == team)
                out.push_back(&h);
        return out;
    }
};
inline constexpr int kMostFlags = 11; // letters that the game's pictures have (flag_letters.h)
inline constexpr double kBorder = 1015; // the square of the sea, half its side

inline Plan read_plan(const Way &way, const std::string &text)
{
    Plan plan;
    plan.way = &way, plan.tickets = way.tickets;
    std::istringstream all(text);
    std::string line;
    Place *here = nullptr;
    Home *home = nullptr;
    plan.homes.reserve(8), plan.flags.reserve(size_t(kMostFlags) + 1); // `here` goes on pointing at the last one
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
        const auto wrong = [&](const std::string &why) { throw std::runtime_error(std::string(way.folder) + ", line " + std::to_string(row) + ": " + why); };
        const auto num = [&](size_t k) {
            if (k >= w.size())
                wrong("a number is missing");
            char *end = nullptr;
            const double v = std::strtod(w[k].c_str(), &end);
            if (!end || *end || !std::isfinite(v))
                wrong("not a number: " + w[k]);
            return v;
        };
        const auto place = [&](size_t k) {
            const Spot s{num(k), num(k + 1), 0, 0};
            if (std::fabs(s.x) > kBorder || std::fabs(s.z) > kBorder)
                wrong("outside the sea");
            return s;
        };
        const auto spot = [&](size_t k) {
            Spot s = place(k);
            s.heading = num(k + 2), s.up = w.size() > k + 3 ? num(k + 3) : 0;
            if (w.size() > k + 4)
                wrong("too many numbers");
            return s;
        };
        const auto ring = [&](size_t k) {
            Ring o;
            for (; k + 1 < w.size(); k += 2)
                o.push_back({place(k).x, place(k).z});
            if (o.size() < 3 || k != w.size())
                wrong("a ring needs three or more corners, x and z each");
            return o;
        };
        const auto behind = [&]() -> Place & {
            if (!here)
                wrong("comes behind a home or a flag");
            return *here;
        };
        static constexpr std::string_view rides[] = {"tank", "jeep", "plane", "boat", "aa", "gun", "airraid"};
        bool ride = false;
        for (const std::string_view k : rides)
            ride = ride || w[0] == k;
        if (ride)
        {
            Place &of = behind();
            bool second = home != nullptr;
            for (const Ride &r : of.rides)
                second = second || r.what == w[0];
            if (w[0] == "airraid" && second)
                wrong("one air raid for a flag, and none at a home");
            of.rides.push_back({w[0], spot(1)});
        }
        else if (w[0] == "start")
            behind().starts.push_back(spot(1));
        else if (w[0] == "repair")
            behind().repairs.push_back(ring(1));
        else if (w[0] == "safe")
        {
            if (!home || home->ship)
                wrong("comes behind a home on land");
            home->safe = ring(1);
        }
        else if (w[0] == "home")
        {
            if (w.size() < 5 || (w[1] != "us" && w[1] != "japan") || (w[2] != "ship" && w[2] != "land") || w.size() != (w[2] == "ship" ? 6u : 5u))
                wrong("home us|japan ship X Z BOW, or home us|japan land X Z");
            if (plan.homes.size() >= 8)
                wrong("too many homes");
            Home h;
            h.team = w[1] == "us" ? 1 : 2, h.ship = w[2] == "ship", h.at = place(3);
            if (h.ship)
                h.at.heading = num(5);
            plan.homes.push_back(h), home = &plan.homes.back(), here = home;
        }
        else if (w[0] == "flag")
        {
            if (w.size() < 5 || w.size() > 6 || w[1].empty())
                wrong("flag \"NAME\" X Z RADIUS [UP]");
            if (int(plan.flags.size()) >= kMostFlags)
                wrong("more flags than there are letters");
            Flag f;
            f.name = w[1], f.at = place(2), f.radius = num(4), f.at.up = w.size() > 5 ? num(5) : 0;
            if (f.radius < 3 || f.radius > 60)
                wrong("a flag's radius is 3 to 60 metres");
            plan.flags.push_back(f), here = &plan.flags.back(), home = nullptr;
        }
        else if (w[0] == "edge")
            plan.edge = ring(1);
        else if (w[0] == "view" && w.size() == 4)
        {
            plan.view = {place(1).x, place(1).z, num(3)};
            if (plan.view[2] < 2000 || plan.view[2] > 12000)
                wrong("view X Z DISTANCE, 2000 to 12000");
        }
        else if (w[0] == "tickets" && w.size() == 2)
        {
            plan.tickets = int(num(1));
            if (plan.tickets < 1 || plan.tickets > 9999)
                wrong("tickets 1 to 9999");
        }
        else
            wrong("an unknown word: " + w[0]);
    }
    const auto need = [&](bool is, const std::string &why) {
        if (!is)
            throw std::runtime_error(std::string(way.folder) + ": " + why);
    };
    need(!plan.flags.empty(), "no flag");
    for (const int team : {1, 2})
    {
        const std::vector<const Home *> homes = plan.of(team);
        need(!homes.empty(), "each side needs a home");
        need(team == 2 || homes[0]->ship, "the US needs a carrier: everybody stands on it at the end of a round");
        for (const Home *h : homes)
        {
            need(h->ship == homes[0]->ship && (h->ship || homes.size() == 1), "a side has carriers, or one camp on land");
            need(h->ship || (h->starts.size() >= 2 && h->starts.size() <= 12), "a camp on land needs 2 to 12 starts");
            need(!h->ship || h->starts.empty(), "a carrier has its own starts");
        }
    }
    for (const Flag &f : plan.flags)
        need(f.starts.size() >= 2 && f.starts.size() <= 12, f.name + " needs 2 to 12 starts");
    return plan;
}

// The text of a way: the built in one, or a developer's file.
inline std::string plan_text(const Way &way)
{
    static constexpr const char *built[][2] = {
        {"isle_of_arran",
#include "game/arran/conquest.inc"
        },
        {"isle_of_arran_large",
#include "game/arran/large.inc"
        },
    };
    std::string text;
    for (const auto &b : built)
        if (std::string_view(b[0]) == way.folder)
            text = b[1];
#if defined(BF_DEV_TOOLS)
    if (const char *folder = std::getenv("BF_ARRAN_LAYOUT"); folder && *folder)
        for (const char *tail : {".txt", ".inc"})
            if (std::ifstream f(std::filesystem::path(folder) / (std::string(way.folder) + tail), std::ios::binary); f)
            {
                std::string t((std::istreambuf_iterator<char>(f)), {});
                const size_t a = t.find("R\"places("), b = t.rfind(")places\"");
                return a == std::string::npos || b == std::string::npos ? t : t.substr(a + 9, b - a - 9);
            }
#endif
    return text;
}

} // namespace bf::reborn::arran
