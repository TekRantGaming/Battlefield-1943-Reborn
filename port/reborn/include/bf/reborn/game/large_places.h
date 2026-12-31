// Where everything of Large Conquest goes (docs/r2d/large-map.md): the small islands in the open water, the carriers, the docks
// with their boats and what stands on the small islands. Places alone, in metres on the joined map: +x is east on our plans and
// +z is south there, the middle is 0, 0.
#pragma once

#include <array>
#include <cstdint>

namespace bf::reborn::large
{

struct Island
{
    const char *folder;  // the level's folder
    const char *terrain; // its ground's name
    double water;        // its sea's height
    int x, z;            // where its middle goes: steps of 128 m
    int up;              // its heights' change, in the ground's units (1000 m / 65535)
    int turn;            // quarters to the left as seen on the map (north is up): once takes (x, z) to (z, -x)
};
inline constexpr double kUnit = 1000.0 / 65535.0;
inline constexpr int kIslands = 3, kStep = 128;
inline constexpr double kWater = 215.0, kFloor = 166.0; // the common sea's height, and its floor's between the islands
inline constexpr std::array<Island, kIslands> kLayout{{
    {"wake_island_s", "Wake_island_s", 215.0, -256, 256, 0, 3},
    {"guadal_canal", "Guadal_Canal", 173.0, 512, -384, 2752, 2},  // 41.99 m up
    {"iwo_jima_s", "Iwo_Jima_s", 5.3, -512, -384, 13743, 3},      // 209.70 m up
}};
inline double up_of(const Island &i) { return i.up * kUnit; }

// The carriers as the islands have them. `bow`: in degrees from +z to +x. A side's slot 0 is Wake Island's, 1 Iwo Jima's, 2 its first
// once more: where they go is in the layout (large/8-sea.inc).
struct Ship { int island; bool us; double x, z, bow; int slot; };
inline constexpr std::array<Ship, 4> kShips{{
    {0, true, -621, 19, 266, 0}, {0, false, -184, -634, 200, 0}, {2, true, -431, 137, 44, 1}, {2, false, 174, -395, 43, 1}, // on their island's own map
}};

// The flags in the order of their letters, two on each large island since 30 December 2026 (TekRantGaming's word: eleven in all, with
// Wake Island's and Iwo Jima's airfields and Guadalcanal's outpost). The layout's own flags come behind them.
struct Flag { int island; const char *name, *shown; };
inline constexpr std::array<Flag, 6> kFlags{{
    {0, "CQ_MP_BASE_WAKE_AIRFIELD", nullptr}, {0, "CQ_MP_BASE_WAKE_NORTH_VILLAGE", nullptr}, {1, "CQ_MP_BASE_CANAL_OUTPOST", nullptr}, {1, "CQ_MP_BASE_CANAL_VILLAGE", nullptr},
    {2, "CQ_MP_BASE_WAKE_AIRFIELD", "Iwo Airfield"}, // (the original calls this one as Wake Island's)
    {2, "CQ_MP_BASE_IWO_LIGHT", nullptr},
}};
inline constexpr int kFlagIwoAirfield = 4, kFlagVillage = 3;
// The other flags of the islands are none here. What stands there stays, and its vehicles come for whoever holds the nearest flag
// that is left, by land (by its place in kFlags).
struct Dropped { int island; const char *name; int heir; };
inline constexpr std::array<Dropped, 9> kDropped{{
    {0, "CQ_MP_BASE_WAKE_BEACH", 0}, {0, "CQ_MP_BASE_WAKE_SOUTH_BASE", 0}, {0, "CQ_MP_BASE_WAKE_NORTH_BASE", 1},
    {1, "CQ_MP_BASE_CANAL_HILL", 3}, {1, "CQ_MP_BASE_CANAL_ALLIED_BUNKER", 2}, {1, "CQ_MP_BASE_CANAL_AXIS_BUNKER", 3},
    {2, "CQ_MP_BASE_IWO_BUNKERS", 4}, {2, "CQ_MP_BASE_IWO_HUT", 5}, {2, "CQ_MP_BASE_IWO_MOUNTAIN", 5},
}};
inline constexpr int kTickets = 260; // each team: twice the 130 of the game's own Conquest (TekRantGaming, 30 December 2026)

// The floors of what has a roof or walls: no grass may grow in them. In metres from the point that is placed, across and along its
// heading, measured on the models' walls 1.3 m up and a little more, since grass beside a wall leans in. Curved trenches have several.
struct Floor { const char *kind; double mid_x, mid_z, half_x, half_z; };
inline constexpr std::array<Floor, 33> kFloors{{
    {"beachhouse_t01", 0, 0.005, 7.32, 4.325}, {"beachhouse_t02", 0, -4.36, 7.35, 8.69}, {"bunker_1", 0, 0, 4.8, 4.3},
    {"mil_bunker_t01v01", 0.405, 0.385, 4.575, 5.105}, {"pillboxbunker", -0.01, 0.05, 3.26, 3.44}, {"radarbunker_t01", -0.045, 0, 4.475, 3.96},
    {"factory_t01", 3.29, 5.16, 11.31, 10.09}, {"storeroom_t01", -0.9, -1.485, 8.26, 6.345}, {"warehouse_t01", -0.005, 0, 13.32, 10.3},
    {"hangar_t01", 0, 0.5, 13.53, 13.39}, {"boat_house", 0, -0.5, 3.37, 2.87}, {"shed_t01v01", 0.16, -0.09, 1.42, 1.94},
    {"ind_vehicle_shed_t01v01", -0.005, 0.41, 5.055, 3.11}, {"repairplatform_t01", 0, -0.505, 7.88, 4.165},
    {"airtower_t01", -0.02, 0.045, 3.72, 3.895}, {"guardtower_t01", -0.02, 0.525, 3.72, 3.895}, {"mil_watchtower_t01v01", -0.035, -0.33, 2.705, 2.62},
    {"watertower_t01v01_br", 0, -0.2, 1.11, 1.3}, {"lighthouse_t01", -0.005, -0.08, 4.545, 4.6}, {"marketstand_table", 0, 1.015, 2.38, 0.855},
    {"straight_18m", 0, 0, 9.3, 1.61}, {"trenchwall_t01v01", 0, -0.01, 3.3, 1.55}, {"bend_90", -1.48, 1.02, 1.68, 3.18},
    {"bend_90", 1.5, -0.63, 1.7, 1.53}, {"t_cross", -1.005, 0, 1.505, 4.2}, {"t_cross", 1.66, 0, 1.56, 1.51}, {"bend_22_5", -5.25, -2.58, 3.95, 2.58},
    {"bend_22_5", 2.25, 0.005, 6.95, 1.515}, {"curved_90", 6.75, -9.7, 2.55, 5.4}, {"curved_90", 5.1, -2.15, 3.3, 2.55},
    {"curved_90", 2.05, 2.4, 3.85, 2.6}, {"curved_90", -1.3, 6.2, 4.7, 2}, {"curved_90", -7.9, 7.15, 5.3, 2.35},
}};

// The trial of 29 December 2026: new ways to get about. A bomber on Iwo Jima's runway and one on the airstrip of Guadalcanal's
// village, the USMC's or Japan's by who holds the flag there. By Iwo Jima two rowing boats at the jetty in the north and one at
// the beach in the west, and off that beach a carrier that sails, with nothing on it.
// The boats and the carrier are out of the game since the same day, on TekRantGaming's word. All that makes them stays, and
// `kNewBoats` puts them back.
inline constexpr bool kNewBoats = false;
// b: a bomber, r: a rowing boat, c: the carrier; the flag that lets it come (kFlags), or -1; whether it comes in the place of the
// fighter that the flag has there. The village's strip is 25 m wide, a bomber fills it. On Iwo Jima the fighter stands in the
// hangar right behind the bomber and could not get out.
struct New { char what; double x, z, heading; int flag; bool instead = false; };
inline constexpr std::array<New, 6> kNew{{
    {'b', -563, -402, 90, kFlagIwoAirfield, true}, {'b', 428.3, -456, 0, kFlagVillage, true}, {'r', -440, -590, 150, -1}, {'r', -470, -596, 150, -1}, {'r', -748, -440, 190, -1}, {'c', -904, -460, 180, -1},
}};

} // namespace bf::reborn::large
