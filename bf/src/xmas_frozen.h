// Wake Island Frozen (xmas_frozen.cpp, docs/CHRISTMAS-FROZEN.md): a Christmas Conquest round on Wake Island with its
// lagoon frozen, walkable and slippery. The event server's switch (events.json "frozen") plays it in place of Wake
// Island; nothing else ever does.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace bf1943::frozen {

// level_variants.cpp's build of the level (its reduced-level-00.fbrb at `out`, its terrain-00.fbrb beside it).
bool BuildLevel(const std::filesystem::path& game, const std::filesystem::path& out);

// The level now loaded is Wake Island Frozen (on a server and in a player's game alike: the level archive opened last).
bool LevelLoaded();

// The server: the level to load for `level` (server_rotation.cpp, at each level change it makes): Wake Island Frozen in
// place of Wake Island while the event server's switch is on (<user data>/frozen_mode.txt, server/xmas_frozen.py).
std::string LevelFor(const std::string& level);
bool ModeOn();

// The soldiers' slip (tick_rate.cpp): each soldier's position as the character physics' deep water test sees it each
// tick, and a ground state's speed share for the soldier moving now (the share unchanged off the ice).
void NoteSoldier(const uint8_t* base, uint32_t physics, uint32_t position);
bool SlipNow();
float SlipShare(float share);

}  // namespace bf1943::frozen
