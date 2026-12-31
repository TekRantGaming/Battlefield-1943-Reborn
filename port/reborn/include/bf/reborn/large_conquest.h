// Large Conquest: Wake Island, Guadalcanal and Iwo Jima in one sea, for 64 players (docs/r2d/large-map.md). The level is made on the
// player's PC from the player's own files when a match first loads it (game/large_conquest.inc). Its names alone in here.
#pragma once

#include <string_view>

namespace bf::reborn::large_conquest
{

inline constexpr const char *kFolder = "large_conquest";       // the level's own, beside the four of the game
inline constexpr const char *kBase = "wake_island_s";          // whose sky, rules and shared pictures it has
inline constexpr const char *kLevel = "Levels/Large_Conquest"; // the name a server loads
inline constexpr const char *kTitle = "Large Conquest";        // as players read it
inline constexpr const char *kKey = "large";                   // in a server's rotation
inline constexpr int kPlayers = 64;
inline constexpr float kWater = 215;
inline constexpr int kOwnTickets = 260; // each team's, in the level (large_places.h kTickets)

constexpr bool is_folder(std::string_view folder) { return folder == kFolder; }

} // namespace bf::reborn::large_conquest
