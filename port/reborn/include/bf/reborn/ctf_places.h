// Capture the Flag on Wake Island and Iwo Jima: what each capture point of the level is in this mode (docs/r2d/ctf.md has the
// sources and the reasons). Guadalcanal has no table: its two airfields are bases of the level's own, as Reborn plays it.
//
// Both islands give both teams an aircraft carrier in Conquest. A flag on a carrier's deck could only be fetched with a plane or
// a boat, so here each team has its base on land, at a point of the level:
//
//   Wake Island  as in Battlefield 1942: Japan at the South Base, the US at the North Base, the Airfield between them free for
//                whoever takes it; the Village and the Landing Beach are no points, and nobody comes from a carrier
//   Iwo Jima     Battlefield 1942 had no Capture the Flag there. The two ends of the island, 550 m on foot from each other:
//                Japan on Mount Suribachi, the US at the airfield; the two bunker posts between them are free. Planes and
//                boats come from the carriers, two and four for each team, as in Conquest
//
// No game memory in here (tests/ctf_rules_test.cpp reads it as well).
#pragma once

#include <array>
#include <cmath>
#include <span>
#include <string_view>

namespace bf::reborn::ctf_places
{

enum class Role : unsigned char
{
    kNone,    // not in the table: the point stays as the level has it
    kBase,    // a team's base: its flag's pole, its soldiers and its vehicles. It never changes hands
    kFree,    // can be taken, as in Conquest: soldiers and vehicles for the team that holds it
    kCarrier, // a team's carrier with its soldiers, planes and boats, as in Conquest, and no flag of this mode
    kClosed,  // no point in this mode: no pole, no soldiers, no vehicles, not on the maps
};

struct Point
{
    std::string_view name; // the level file's ControlPointName
    Role role = Role::kNone;
    int team = 0;       // 1 the US, 2 Japan: whose base or carrier it is
    int loose_pole = 0; // this point's pole goes with that team's flag while it is away from its base
    float empty = 0;    // no vehicle comes within so many metres of it: a carrier's planes and boats belong to no point
};

// A vehicle's place in the level: the point that brings it in Conquest and where it stands there.
struct Vehicle
{
    std::string_view point;
    std::array<float, 3> at;
    int team = 0;                 // who has it in this mode, whoever holds the point (0: nobody)
    std::array<float, 3> to = {}; // and where it stands then (all 0: where it always does)
    float facing = 0;             // the way it looks there, in degrees from north (+z) to east (+x)
    bool moves() const
    {
        return to[0] != 0 || to[1] != 0 || to[2] != 0;
    }
};

struct Level
{
    std::string_view folder; // the level's folder, a variant's by the one it was made from
    std::string_view title;
    std::span<const Point> points;
    std::span<const Vehicle> vehicles;
};

inline constexpr Point kWakePoints[] = {
    {"CQ_MP_BASE_WAKE_NORTH_BASE", Role::kBase, 1},
    {"CQ_MP_BASE_WAKE_SOUTH_BASE", Role::kBase, 2},
    {"CQ_MP_BASE_WAKE_AIRFIELD", Role::kFree},
    {"CQ_MP_BASE_WAKE_NORTH_VILLAGE", Role::kClosed, 0, 1},
    {"CQ_MP_BASE_WAKE_BEACH", Role::kClosed, 0, 2},
    {"CQ_MP_BASE_ALLIED_CARRIER", Role::kClosed, 0, 0, 170},
    {"CQ_MP_BASE_AXIS_CARRIER", Role::kClosed, 0, 0, 170},
};
// The South Base has a tank, a jeep and a landing craft, the North Base a jeep alone. Battlefield 1942 gave each side a tank, so
// the Village's stands at the North Base, and its landing craft stays where it is, on the lagoon, across from the South Base's.
inline constexpr Vehicle kWakeVehicles[] = {
    {"CQ_MP_BASE_WAKE_NORTH_VILLAGE", {34.194F, 225.605F, -176.209F}, 1, {249.0F, 226.2F, -153.0F}, 270},
    {"CQ_MP_BASE_WAKE_NORTH_VILLAGE", {-19.819F, 215.183F, -92.224F}, 1},
};

inline constexpr Point kIwoPoints[] = {
    {"CQ_MP_BASE_WAKE_AIRFIELD", Role::kBase, 1}, // (its name in the level file; it is Iwo Jima's)
    {"CQ_MP_BASE_IWO_MOUNTAIN", Role::kBase, 2},
    {"CQ_MP_BASE_IWO_BUNKERS", Role::kFree},
    {"CQ_MP_BASE_IWO_LIGHT", Role::kFree},
    {"CQ_MP_BASE_IWO_HUT", Role::kClosed, 0, 1},
    {"CQ_MP_BASE_ALLIED_CARRIER", Role::kCarrier, 1, 2}, // (its deck's pole; the other carrier has none)
    {"CQ_MP_BASE_AXIS_CARRIER", Role::kCarrier, 2},
};
// The airfield has two tanks, three jeeps, a plane and the air raid's bunker, the mountain a tank and a jeep. Each side has a tank
// and a jeep at its base.
inline constexpr Vehicle kIwoVehicles[] = {
    {"CQ_MP_BASE_WAKE_AIRFIELD", {23, 21, 81}, 0},
    {"CQ_MP_BASE_WAKE_AIRFIELD", {3, 21, 73}, 0},
    {"CQ_MP_BASE_WAKE_AIRFIELD", {-15, 23, 71}, 0},
    {"CQ_MP_BASE_WAKE_AIRFIELD", {-47, 22, 70}, 0},
};

inline constexpr Level kLevels[] = {
    {"wake_island_s", "Wake Island", kWakePoints, kWakeVehicles},
    {"iwo_jima_s", "Iwo Jima", kIwoPoints, kIwoVehicles},
};

inline const Level *level_of(std::string_view folder)
{
    for (const Level &level : kLevels)
        if (level.folder == folder)
            return &level;
    return nullptr;
}

inline const Point *point_of(const Level *level, std::string_view name)
{
    if (level)
        for (const Point &point : level->points)
            if (point.name == name)
                return &point;
    return nullptr;
}

// The table's vehicle that stands within 1.5 m of a place in Conquest, or that was moved there.
inline const Vehicle *vehicle_at(const Level *level, const float at[3])
{
    if (level)
        for (const Vehicle &vehicle : level->vehicles)
            if ((std::fabs(vehicle.at[0] - at[0]) < 1.5F && std::fabs(vehicle.at[2] - at[2]) < 1.5F) ||
                (vehicle.moves() && std::fabs(vehicle.to[0] - at[0]) < 0.1F && std::fabs(vehicle.to[2] - at[2]) < 0.1F))
                return &vehicle;
    return nullptr;
}

// ---- in the running game (ctf_places.cpp)

// A capture point's data as this mode has it, written before the game makes the point from it: on the server and in each
// player's game. The point's line of the table, or nothing: no such level, no such match, or the way back
// (--bf_ctf_places=false on the server) is taken.
const Point *prepare(unsigned char *base, unsigned data);
// The table by which the level's points were made last; nothing for a level without one.
const Level *made();
// A marker in the world (guest address, its place at +0x40) that stands over a base of the table.
bool marks_base(const unsigned char *base, unsigned marker);
// The table for the level that is loaded, if this match goes by it.
const Level *wanted();

} // namespace bf::reborn::ctf_places
