// Air Superiority on Wake Island, Guadalcanal and Iwo Jima (docs/r2d/air.md): the layout of each. The original game has the mode
// on the Coral Sea alone: two carriers for each team, planes and guns on their decks, and one flag in the middle whose ring
// reaches into the air. That whole group is laid over the island by game/air_levels.inc, on the player's PC and from the
// player's own files, and the island's Conquest goes.
//
// No game memory and no game file in here: places and sizes alone.
#pragma once

#include <array>
#include <string_view>

namespace bf::reborn::air_levels
{

struct Island
{
    const char *folder; // the level's own folder, beside the four of the game
    const char *base;   // the island it is made from: its ground, its trees and buildings, its pictures
    const char *level;  // the name a server loads
    const char *title;  // as players read it: the island's
    const char *key;    // in a server's rotation
    float middle_x, middle_z; // the ring's middle, and the flag's place
    float ground;             // how high the ground is there
    float radius;             // the ring's. The Coral Sea's 449 m would hold a whole island
    float turn;               // the group's turn about the middle, in degrees from north (+z) to east (+x)
    float nearer;             // how much nearer to the middle the carriers stand than on the Coral Sea (1: as there)
    float water;              // the sea's height
};

// The US carriers at the map picture's top right, the Japanese ones at its bottom left, as on the Coral Sea, in water without shoals and
// within the map's picture (1,024 m each way). The way from a deck to the ring is about 700 to 800 m.
inline constexpr std::array<Island, 3> kIslands{{
    {"wake_island_air", "wake_island_s", "Levels/Wake_island_air", "Wake Island", "wake-air", 253, -18, 234.7F, 250, 0, 0.9F, 215.0F},
    {"guadal_canal_air", "guadal_canal", "Levels/Guadal_Canal_air", "Guadalcanal", "guadalcanal-air", -80, 54, 204.2F, 230, 355, 1, 173.0F},
    {"iwo_jima_air", "iwo_jima_s", "Levels/Iwo_Jima_air", "Iwo Jima", "iwo-air", -104, -8, 19.3F, 200, 355, 1, 5.3F},
}};

// The island of a level's folder; null: it is none of these.
constexpr const Island *of_folder(std::string_view folder)
{
    for (const Island &island : kIslands)
        if (folder == island.folder)
            return &island;
    return nullptr;
}
constexpr const Island *of_key(std::string_view key)
{
    for (const Island &island : kIslands)
        if (key == island.key)
            return &island;
    return nullptr;
}

} // namespace bf::reborn::air_levels
