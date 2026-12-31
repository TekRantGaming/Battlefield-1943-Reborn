// The Christmas boss mode on the dedicated server (xmas_boss.cpp; docs/CHRISTMAS-BOSS.md): what it needs from the
// rest of the server (bots.cpp reads the world for it) and what the other hooks ask of it.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct PPCContext;

namespace bf1943::xmas_boss {

// The world as the mode reads it (bots.cpp, which already reads players, spawns, vehicles and flags).
struct WorldPlayer {
  uint32_t player = 0, soldier = 0, controlled = 0;  // controlled: the vehicle it drives or mans (0 on foot)
  int team = 0;
  bool bot = false;
  bool firing = false;  // the trigger is down now (a human's input; a bot's last shot within 0.15 s)
  bool aim = false;     // yaw and pitch known
  float pos[3] = {}, yaw = 0, pitch = 0;
  // Santa's Air Raid (xmas_coral.cpp): a plane's pilot (seat 0 of a Corsair or Zero), its nose (the plane's forward
  // axis, unit; its guns fire along it) and its bomb button (input 8, the right bumper) down now (a human's).
  bool pilot = false, bomb = false;
  float fwd[3] = {0, 0, 1};
  std::string vehicle;  // the controlled vehicle's name ("" on foot)
  std::string name;
};
struct WorldSpawn {
  uint32_t entity = 0;
  int team = 0;
  bool vehicle = false;  // seats its soldier in a vehicle
  float pos[3] = {};
};
struct WorldVehicle {
  uint32_t vehicle = 0;
  std::string name;
  bool boat = false, plane = false, occupied = false;
  float pos[3] = {};
};
struct WorldFlag {
  uint32_t entity = 0;
  std::string name;
  bool takeable = false;
  int owner = 0;  // 1 the US, 2 Japan, 0 nobody (or being taken)
  float pos[3] = {};
};
std::vector<WorldPlayer> WorldPlayers(PPCContext& ctx, uint8_t* base);
std::vector<WorldSpawn> WorldSpawns(PPCContext& ctx, uint8_t* base);
std::vector<WorldVehicle> WorldVehicles(PPCContext& ctx, uint8_t* base);
// The level's flags with their holders; false until they are known (the bots' scan, or the mode's own without bots).
bool WorldFlags(uint8_t* base, std::vector<WorldFlag>& out);
// A boat or a plane (by its data's name and class).
bool LockedVehicle(const uint8_t* base, uint32_t vehicle, std::string* name);
// The level's ground under (x, z): the game's own ray test against the level's collision (terrain, bunkers, rocks,
// decks; not the sea) from `top` down to `bottom`, through any soldier's physics world: 1 hit (*y set), 0 nothing hit,
// -1 no soldier to cast through yet (try again later). Server thread only (Present Run, polish pass 14 Dec 2026).
int GroundAt(PPCContext& ctx, uint8_t* base, float x, float z, float top, float bottom, float* y);
// D427: the 4-aligned guest addresses (outside the image) where `count` words (big endian) stand in a row as `words`
// has them, at most `max`. It reads all guest memory (about half a second): on a thread of its own.
std::vector<uint32_t> FindGuestWords(const uint8_t* base, const uint32_t* words, size_t count, size_t max);

// match_rules.cpp: the round's ticket counters (counter, team).
struct Counter {
  uint32_t counter = 0;
  int team = 0;
  float tickets = 0;
  bool out = false;
};
std::vector<Counter> RoundCounters(uint8_t* base);
uint32_t RoundNumber();  // counts the rounds started

// xmas_boss.cpp.
void ServerTick(PPCContext& ctx, uint8_t* base);  // server_rotation.cpp: every server tick
void RoundOver();                                  // server_rotation.cpp: the game's end of round
bool FightOn();  // the carriers are locked (phase 2 to the round's end)
bool SkipRound(PPCContext& ctx, uint8_t* base);  // ours: a match's admin skips it; false: no such round runs
// game_fixes.cpp, the spawn hook: the spawn point to use for `player` instead of `entity` (entity itself if no
// change).
uint32_t SpawnInstead(PPCContext& ctx, uint8_t* base, uint32_t entity, uint32_t player);
// The seat hook: refuse `player` the vehicle (a boat or plane while the carriers are locked).
bool RefuseSeat(const uint8_t* base, uint32_t player, uint32_t vehicle);
// bots.cpp: a bot's aim and trigger in the fight (true: use them; it stays where it is).
bool BotAim(int team, const float eye[3], float* yaw, float* pitch, bool* fire);
// The ticket setter's hook: the tickets to set instead (the round must not end while the mode holds it).
float HoldTickets(uint8_t* base, uint32_t counter, float tickets);

}  // namespace bf1943::xmas_boss
