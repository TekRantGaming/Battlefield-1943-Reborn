// Bots (TekRantGaming, 18 Nov 2026: "add bots ... for offline play, and servers back-filling empty player slots").
//
// Step 0 (D198): a dedicated server holds players of its own, with no game behind them, spawns their soldiers and
// moves them with input it makes itself. The study and the plan: side-session note bots-findings.md.
//
// What the game has: no AI. The engine's AI data types are still in the image (AISettingsData, PathfindingSettings,
// BotPriorityConfigData, the spawn point's PlayerType SSHumanPlayer / SSAiPlayer), but no code that thinks for a
// soldier. What it does have, all on the server, and what a bot uses of it:
//   - ServerPlayer (vtable 0x8201A990, 640 bytes) made by the player manager's factory sub_82387EF0(manager, flag),
//     named and listed by sub_8238EFD8(manager, player, eastl string* name). A connection does both through
//     sub_82392658; the spawn point's SSAiPlayer branch (sub_8236BC98) does them for a player with no connection.
//   - Its input: the EntryInput at player+280 (sub_8236F230 sets it). A connection makes one (360 bytes, sub_822C1478)
//     and fills it from each client message (sub_823AF4A0: sub_822C15D0(input, state)), then calls the soldier's
//     input step, vtable +260 (sub_822F05C8: the entry's player's input into the soldier). A bot gets its own input,
//     filled once a server tick, and the same call. The state as a client sends it (run bots_s0k, a human's): the
//     analog concepts (0 forward, 1 strafe...), digital bits 40 (aim valid) and 43 (from the client), byte +122 =
//     0x09, the absolute aim yaw +136 and pitch +140 in radians (forward = (-sin yaw, 0, cos yaw)), the tick +152.
//     The copy into the input keeps the analog values only, so the rest goes into its current state (+352) after it.
//   - The kit: the player's soldier data at +500, set before the spawn (a human's comes from its deploy screen). The
//     level's TeamData objects (vtable 0x82062498; +0x0C its path, Objects/Teams/Us or Objects/Teams/RU (Japan),
//     +0x34 the team, +0x30 its kits, 3 objects of vtable 0x820631D4: Support, Assault, Specialist) give a kit's
//     soldier data at kit+0x3C (run bots_s0u: Objects/Soldiers/US/Support's is the human's +500).
//   - ServerSoldierSpawnEntity (vtable 0x82019CB0, made by sub_82362A40; team at +52, data at +20) spawns a player's
//     soldier there: sub_8236B688(entity, player, 1, 1, 0), as its event handler sub_8236D558 does for a human. Without
//     a kit it reads the null page (run bots_s0c). The round's start (sub_8238EB68) also spawns every listed player.
//   - NOT the game's AI player flag (player+532, sub_8236F768): with it a soldier takes its facing from the input but
//     never moves (runs bots_s0h..w: its own update feeds it for the removed AI's movement). Without it the bots
//     walk (run bots_s0x: 4.5 m/s, the heading as sent). It also spared a player the idle kick (sub_8237F1F8), which
//     the hook below does for the bots instead.
//
// BF_BOTS=<n> (or bf_bots) on a server: n bots, each on the side with fewer players as it joins, never more than the
// server has room for besides its human players (bf_gm_max_players). Everything here runs on the server thread, from the server's tick (server_rotation.cpp).

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <array>
#include <cctype>
#include <deque>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <queue>
#include <random>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <set>
#include <string>
#include <vector>

#include "bf1943_pch.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include "bot_brain.h"
#include "benchmark_script.h"
#include "bot_nav.h"
#include "dev_guest_memory.h"
#include "diagnostics.h"
#include "guest_readable.h"
#include "guest_resident.h"
#include "player_limits.h"
#include "squads.h"
#include "server_stats.h"
#include "careers.h"
#include "text_filter.h"  // (ours: PickName)
#include "xmas_boss.h"
#include "xmas_coral.h"
#include "xmas_presents.h"
#include "level_variants.h"     // LastLevelFolder (Wake Island Frozen)
#include "xmas_frozen_shared.h"  // its ice
#include "camera_path.h"
#include "ctf.h"  // ours: the bots play Capture the Flag
#include <bf/reborn/air_levels.h>  // ours
#include <bf/reborn/arran.h>  // ours
#include <bf/reborn/large_conquest.h>  // ours
#include <bf/reborn/game/large_places.h>  // ours
#include <bf/reborn/host.h>  // ours
#include <bf/reborn/menu_scene.h>  // ours
#include <bf/reborn/rush.h>  // ours
#include <bf/reborn/tick_files.h>  // ours: the small files, off the server's tick
#include <bf/reborn/vehicle_guns.h>  // ours: where a gun's barrel points
#include <array>

REXCVAR_DECLARE(bool, server);  // server_mode.cpp
REXCVAR_DECLARE(std::string, bf_benchmark_dir);  // server_rotation.cpp: the built-in benchmark's own match

namespace bf1943::botchat {  // bot_chat.cpp: the bots' text chat
struct Who {
  std::string name;
  int team = 0, squad = 0;
  bool bot = false;
  bool leader = false;
  std::string goal;
};
enum class StationWord { kCover, kOursArmed, kTheirsArmed, kSaved, kUndone, kOursGone, kTheirsGone, kMany };  // (ours: Rush)
void Station(int side, StationWord what, const std::string& station, const std::string& other, const std::string& speaker, const std::string& by,
             const std::vector<Who>& bots);
void Kill(const Who& killer, const Who& victim, float distance, bool from_vehicle, const std::vector<Who>& bots);
void Flags(const std::vector<std::pair<std::string, int>>& flags, const std::vector<Who>& bots);
void Tick(const std::vector<Who>& bots, bool rush);
void Bail(const Who& who, bool plane);
void Rally(const Who& leader);
}  // namespace bf1943::botchat
namespace bf1943 {
std::string CapturePointTitle(const std::string& name);  // capture_points.cpp: "Village" for CQ_MP_BASE_CANAL_VILLAGE
int TickRate();                                          // tick_rate.cpp
double ServerTickWorkAverage(uint64_t* window);          // server_rotation.cpp: the last 30 s window's tick work, ms
#if defined(__APPLE__)
std::filesystem::path ExecutableDir();                     // shader_prep.cpp: the program's own folder
#endif
}
REXCVAR_DECLARE(std::string, user_data_root);
REXCVAR_DECLARE(int32_t, bf_gm_max_players);  // gm_host.cpp: the most players a match holds
REXCVAR_DEFINE_BOOL(bf_menu_scene, false, "BF1943/Server",
                    "Ours: this server is the main menu's scene: its bots stand and fly for the picture (docs/r2d/main-menu.md)");
REXCVAR_DEFINE_STRING(bf_menu_scene_stands, "", "BF1943/Server", "The main menu's scene: the file that says that its soldier stands");
REXCVAR_DEFINE_INT32(bf_menu_scene_kit, 1, "BF1943/Server", "Ours: the class of the soldier in the main menu's scene: 0 infantry, 1 rifleman, 2 scout");
REXCVAR_DEFINE_INT32(bf_bots, 0, "BF1943/Server", "Bots: how many bots play on this server (0: none)");
// The benchmark (docs/BENCHMARK.md "Repeatability"): the bots' random choices (names, Rand01) from this seed, so they
// make the same choices from the same start in every run. 0: a new seed each start (every other server).
REXCVAR_DEFINE_INT32(bf_bots_seed, 0, "BF1943/Server", "Bots: a fixed seed for their random choices (0: random)");
namespace {
uint32_t BotsSeed(uint32_t salt) {
  const int seed = REXCVAR_GET(bf_bots_seed);
  return seed ? uint32_t(seed) * 2654435761u + salt : std::random_device{}();
}
}  // namespace
// Community Night 1 (TekRantGaming, 4 Dec 2026: a 64 player server, "I only want 32 bots ... if we end up with 32
// players online, there's 0 bots. But if we end up with half of that, we still have half bots up to the 32 cap"):
// players and bots together at most this many while bots play; past it the players alone, up to the server's size.
REXCVAR_DEFINE_INT32(bf_bots_total, 0, "BF1943/Server",
                     "Bots: players and bots together at most this many (0: the bots fill up to the server's size)");
REXCVAR_DEFINE_BOOL(bf_bots_log_detail, false, "BF1943/Server",
                    "Bots: log each bot's moves, sights, flags, deaths and spawns (tests; off, the log keeps joins and "
                    "what they learn)");
// Off by default since 20 Nov 2026 (the user: "Humans shouldn't automatically be forced into a squad, but bots should
// join if a human creates a squad on their own. Humans joining a bot-created squad should automatically promote them to
// squad leader").
REXCVAR_DEFINE_BOOL(bf_bots_dynamic_aggression, true, "BF1943/Server",
                    "Bots: losing to the players (kills and flags), they press harder: squads attack together, flank, "
                    "share what they see, regroup before an attack, aim a little better");
// The bots' wait while no human is on the server (BotsTickImpl): off for a test server that must run as a full one around
// the clock (the Linux server optimisation of 27 Nov 2026, US Central at 64 bots: TekRantGaming, "Ensure bots remain
// active even when no human players are connected"). Also BF_BOTS_PLAY_ALONE=1 in the server's environment.
REXCVAR_DEFINE_BOOL(bf_bots_play_alone, false, "BF1943/Server",
                    "Bots: play on while no human is on the server (tests of a full server; off: they wait until a "
                    "player joins)");
// The navigation mesh (bots2-0486, bot_nav.h): bots on foot route over data/bots/navmesh/<map>.nav where the map has
// one (off: the 2 m grid for every route, as before 0.4.8.6; an A/B switch for tests).
REXCVAR_DEFINE_BOOL(bf_bots_navmesh, true, "BF1943/Server",
                    "Bots: routes on foot over the level's navigation mesh where it has one (off: the 2 m grid only)");
// Holding on in a damaged vehicle (BailCheck, bot-bailout-04861): off is the 0.4.8.6 rule (out at once); an A/B switch
// for tests, also BF_AB_BAIL_HOLD=0 in the server's environment.
REXCVAR_DEFINE_BOOL(bf_bots_bail_hold, true, "BF1943/Server",
                    "Bots: stay in a doomed tank, jeep or boat while the enemy keeps hitting it, and a few seconds in "
                    "any case, so the player wearing it down gets the kill (off: out at once)");
REXCVAR_DEFINE_BOOL(bf_bots_give_seats, true, "BF1943/Server",
                    "Bots: a player gets the seat a bot of their side holds (enter, change seat); the bot moves over or gets out");
REXCVAR_DEFINE_BOOL(bf_bots_squad_humans, false, "BF1943/Server",
                    "Bots: a human in no squad is put into a squad with bots (off: players choose their own; bots fill "
                    "theirs)");
// The shared bot data (TekRantGaming, 26 Nov 2026: "we do this for the official servers only, and then we can, when we
// do like hot fixes and releases, also include updated bot information for community servers"). The official servers
// hand what their bots learn to the main backend (bots/outbox/, sent by server/gmhost.py), which merges it
// (server/botdata.py) and sends the merged set back to them (bots/network/); every release carries the latest set
// beside the program (data/bots/). The bots use the newer of the two over this server's own learning.
REXCVAR_DEFINE_BOOL(bf_bots_shared_data, true, "BF1943/Server",
                    "Bots: start from the shared bot data (the official servers' merged learning: the set shipped with "
                    "the game, or on an official server the latest one); off: this server's own learning only");
REXCVAR_DEFINE_BOOL(bf_bots_share, false, "BF1943/Server",
                    "Bots (official servers; the server manager sets it): hand what is learned here to the shared set");
REXCVAR_DEFINE_INT32(bf_bots_share_minutes, 15, "BF1943/Server",
                     "Bots: minutes between two hand-offs of what was learned to the shared set");
REXCVAR_DEFINE_INT32(bf_bots_share_min_players, 3, "BF1943/Server",
                     "Bots: a hand-off to the shared set waits until this many different human players have played the "
                     "map since the last one (never one player's routes alone)");
// The bots' skill and senses (TekRantGaming, 29 Nov 2026: "expose configurable AI parameters ... Difficulty should
// influence these parameters in a balanced way. Higher difficulty should make bots better at decision making and
// combat, not grant them the ability to see through walls"). The level sets them all (bot_brain.h ForDifficulty); each
// other cvar left at its default keeps the level's value.
REXCVAR_DEFINE_INT32(bf_bots_difficulty, 1, "BF1943/Server",
                     "Bots: skill, 0 recruit, 1 regular, 2 veteran, 3 elite (how soon they notice, react, aim and decide)");
REXCVAR_DEFINE_DOUBLE(bf_bots_fov, 0.0, "BF1943/Server",
                      "Bots: the focused field of view, degrees across (0: the difficulty's, 90 to 110)");
REXCVAR_DEFINE_DOUBLE(bf_bots_fov_vertical, 0.0, "BF1943/Server",
                      "Bots: the field of view's height, degrees above plus below the view (0: the difficulty's, 105)");
REXCVAR_DEFINE_DOUBLE(bf_bots_view_distance, 0.0, "BF1943/Server",
                      "Bots: the furthest a soldier on foot is noticed, metres (0: the difficulty's, 85 to 140)");
REXCVAR_DEFINE_DOUBLE(bf_bots_detect_time, 0.0, "BF1943/Server",
                      "Bots: seconds to spot a still soldier in the middle of the view up close (0: the difficulty's)");
REXCVAR_DEFINE_INT32(bf_bots_reaction_ms, 0, "BF1943/Server",
                     "Bots: the shortest time from spotting an enemy to the first shot, ms (0: the difficulty's)");
REXCVAR_DEFINE_DOUBLE(bf_bots_accuracy, 1.0, "BF1943/Server",
                      "Bots: aim, as a scale on the difficulty's (2: half the error, 0.5: twice)");
REXCVAR_DEFINE_DOUBLE(bf_bots_turn_rate, 0.0, "BF1943/Server",
                      "Bots: how fast they turn and track, radians a second (0: the difficulty's)");
REXCVAR_DEFINE_DOUBLE(bf_bots_memory, 0.0, "BF1943/Server",
                      "Bots: seconds a lost enemy's last seen place is remembered (0: the difficulty's)");
REXCVAR_DEFINE_DOUBLE(bf_bots_hearing, 1.0, "BF1943/Server", "Bots: the hearing ranges' scale (0: deaf)");
REXCVAR_DEFINE_DOUBLE(bf_bots_aggression, -1.0, "BF1943/Server",
                      "Bots: 0 careful to 1 reckless: pursuit, retreat and cover (-1: the difficulty's)");
REXCVAR_DEFINE_DOUBLE(bf_bots_cover, -1.0, "BF1943/Server",
                      "Bots: 0 to 1, how readily a pressed bot takes cover (-1: the difficulty's)");
REXCVAR_DEFINE_DOUBLE(bf_bots_engage_range, 1.0, "BF1943/Server", "Bots: the preferred fighting range's scale");
REXCVAR_DEFINE_BOOL(bf_bots_equipment, true, "BF1943/Server",
                    "Bots: use their kit's equipment (rocket launchers, rifle grenades, grenades, explosive packs)");
REXCVAR_DEFINE_BOOL(bf_bots_log_perception, false, "BF1943/Server",
                    "Bots: log what each bot notices and why (sight, sound, fire, callouts), its plans and weapon picks "
                    "(tests)");

namespace bf1943 {
std::string CurrentMapTitle();  // server_rotation.cpp: the map now ("" without a rotation)
}  // namespace bf1943
using bf1943::CurrentMapTitle;

REX_EXTERN(sub_82387EF0);  // the player manager's factory (manager, flag): a new ServerPlayer, or 0 when full
// The player manager's removal (manager, player): a player out of its list (+84), its id and slot freed, and the
// player deleted (its vtable +4). What the server does to a player who left, about 30 s after (run bfstudy3: a
// human's ServerPlayer deleted from 82388114, inside it). Backfill's way out for a bot.
REX_EXTERN(sub_82387FA0);
// The scoring's "player left" (scoring, player): its record of the player gone. A connection's teardown
// (sub_823A9EF0) calls it just before sub_82387FA0; a bot left without it kept a record of a deleted player, and the
// next round's scoring walk crashed the server (run levelchg3: sub_82402F00 > sub_82391098, a read past the heap).
REX_EXTERN(sub_82410950);
// The game's own release of a player's soldier (sub_8238EFC8, a jump to sub_8238BE18): the soldier told it is left
// (its vtable +148 with 1: out of a vehicle seat), then taken off the player (sub_8238BB50(player, 0): the soldier's
// player pointer, +512, cleared), and the player out of its squad and team lists (+220, +224). The soldier's own death
// runs it for an AI player just before sub_82387FA0 (sub_8231B1E0). The player's destructor does none of this, so a
// bot taken out alive left a soldier, and the vehicle it sat in, pointing at the deleted player: offline (5 Dec 2026,
// tests b0 and b1) a bot removed while flying a Corsair gave thousands of calls through a null method table
// (from 82303C94, 8236F1CC, 822E454C) within 15 ms, as the 12:13:52 removal on Community Night #1 did.
REX_EXTERN(sub_8238EFC8);
// The game's assignment of a counted pointer (slot, object): the old object's Release (its vtable +4), the new one
// stored and its AddRef (vtable +0). How the game sets a player's kit (+500, sub_8237B1E8) and takes it off
// (sub_8238BE18). D1801.
REX_EXTERN(sub_82373A28);
REX_EXTERN(__imp__sub_822E6310);  // ours: a player gets into a seat (r3 the seat, r4 the player), and its view is chosen
REX_EXTERN(sub_82303A68);  // a soldier's death by its own hand (the game's suicide, sub_8239DDA0, calls it)
REX_EXTERN(sub_821D51C8);  // the game's string assign (string, C text)
REX_EXTERN(sub_8238EFD8);  // the player manager's add (manager, player, eastl string* name)
REX_EXTERN(sub_822C1478);  // EntryInput's constructor (360 bytes)
REX_EXTERN(sub_822BD4A8);  // EntryInputState's reset (176 bytes)
REX_EXTERN(sub_822BD518);  // EntryInputState: set analog concept r4 to f1, clamped
REX_EXTERN(sub_822C15D0);  // EntryInput: take this state (input, state)
REX_EXTERN(sub_8240DFE0);  // the scoring's join (scoring, player): the player's record and its replicated score
REX_EXTERN(sub_82399AE8);  // the game's team pick (player, team, find a squad, keep the team's cap)
REX_EXTERN(sub_8236B688);  // ServerSoldierSpawnEntity: spawn this player's soldier here (entity, player, 1, 1, 0)
REX_EXTERN(sub_82398B98);  // a player into a vehicle's seat (player, vehicle, seat): free seats only, as a client's
REX_EXTERN(sub_822A7BB0);  // an entity's transform (4 x 4 floats, the position at +48)
REX_EXTERN(sub_822EE5C0);  // the first seat of a vehicle a player may have (vehicle, player), -1 none
REX_EXTERN(sub_8238EE60);  // the game's change of seat (player): the next seat it may have, swapped with who holds it
REX_EXTERN(sub_8237B320);  // a player's squad (player, squad; 24: none): the first into an empty squad leads it
REX_EXTERN(sub_82375280);  // a player made squad leader or not (player, leader, r5 the player's +132 bit 0x10)

namespace {
using Clock = std::chrono::steady_clock;
namespace brain = bf1943::botbrain;  // (bot_brain.h; again below where the perception begins)
namespace botnav = bf1943::botnav;   // (bot_nav.h: the navigation mesh)

// What the bots cost the server's tick (TekRantGaming, 20 Nov 2026: "These bots are quite heavy on the CPU"): the time
// in BotsTick and its parts, logged every 30 s while bots play.
struct BotCost {
  double total = 0, worst = 0, learn = 0, scan = 0, think = 0, drive = 0, save = 0, input_step = 0;
  int ticks = 0, searches = 0, cut_short = 0;  // cut_short: searches the ray budget stopped (FindPath's starved)
  Clock::time_point since{};
} cost;
// What the bots did to get on (bots2-0486), counted since the level began and logged beside the cost line: stuck checks
// by the step they took, knife swings at something low and what came of them, walks back along a trail, pinned bots,
// squares whose closed steps were cleared (a bot walled in by its own closures), paths over the navigation mesh and
// over the grid, grenades thrown.
struct UnstickStats {
  int stuck = 0, side_steps = 0, back_offs = 0, replans = 0, backtracks = 0, pinned = 0;
  int melee = 0, melee_planned = 0, broke = 0, no_break = 0, walls_cleared = 0;
  int mesh_paths = 0, grid_paths = 0, mesh_misses = 0, grenades = 0, grenade_looks = 0, frozen = 0;
  int miss[botnav::kMissKinds] = {};  // the mesh's misses by why (botnav::Miss): start off it, goal, no route, here
  int trail_routes = 0;  // off the mesh, walking back: routes along its own trail
  int falls = 0;         // walks back whose trail climbed a fall (brain::TrailClimbable): cut there
  int onto_mesh = 0;     // stuck off the mesh: steps for its nearest point (3 m at most)
  int drops = 0;         // drops off the mesh, 1.5 m or more down (Think)
} unstick_stats;
// Getting out of a damaged vehicle (BailCheck, bot-bailout-04861), counted since the server started and logged beside
// the cost line: how often the old rule's moment came (doomed), what came of it (got out, died aboard and whether an
// enemy got that kill, or the vehicle came through), the seconds from that moment to the end, and the hits on vehicles
// the damage handler saw (whose side known or not).
struct BailStats {
  int doomed[2] = {}, bailed[2] = {}, died[2] = {}, died_enemy[2] = {}, died_getting_out[2] = {}, recovered[2] = {};
  int died_sudden[2] = {}, died_sudden_enemy[2] = {};  // died aboard before the old rule's moment came (one big hit)
  double to_bail[2] = {}, to_death[2] = {};  // summed seconds from the old rule's moment
  double to_death_max[2] = {};
  int hits_enemy = 0, hits_own = 0, hits_unknown = 0;
  // The vehicles bots bailed out of that went up within 30 s, empty (the kill nobody got), and of those, the ones the
  // other side had hit in the last 15 s (the kill a player had earned).
  int left_up[2] = {}, left_up_enemy[2] = {};
} bail_stats;
// The vehicles bots bailed out of, watched 30 s for going up (bail_stats.left_up): when, and the bot's side.
struct LeftVehicle {
  uint32_t vehicle = 0;
  Clock::time_point at{};
  int team = 0;
  bool plane = false;
};
std::vector<LeftVehicle> left_vehicles;  // (under vehicle_hits_mutex)
// The hits on each vehicle (the damage handler, sub_82316018): when the other side last hit it, by the shooter's team.
struct VehicleHit {
  Clock::time_point at[3]{};  // by the shooter's team: 0 not known, 1 the US, 2 Japan
};
std::mutex vehicle_hits_mutex;
std::unordered_map<uint32_t, VehicleHit> vehicle_hits;
// Santa's Air Raid: the last hit by the other side on each vehicle's driver (by the driver's player), and who gave it:
// a plane that then crashes is that shooter's kill (LastEnemyHitOn).
struct DriverHit {
  Clock::time_point at{};
  uint32_t shooter = 0;
};
std::unordered_map<uint32_t, DriverHit> driver_hits;  // (under vehicle_hits_mutex)
bool BailHoldOn() {
  static const bool ab_off = [] {
    const char* v = std::getenv("BF_AB_BAIL_HOLD");
    return v && *v == '0';
  }();
  return !ab_off && REXCVAR_GET(bf_bots_bail_hold);
}
struct CostTimer {
  double* into;
  Clock::time_point t0 = Clock::now();
  explicit CostTimer(double* d) : into(d) {}
  ~CostTimer() { *into += std::chrono::duration<double, std::milli>(Clock::now() - t0).count(); }
};


constexpr uint32_t kGameContext = 0x82AF56F0;
constexpr uint32_t kServerPlayerVtable = 0x8201A990;
constexpr uint32_t kSoldierSpawnVtable = 0x82019CB0;
constexpr uint32_t kTeamDataVtable = 0x82062498;
constexpr uint32_t kKitVtable = 0x820631D4;

uint32_t Load32(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
void Store32(uint8_t* base, uint32_t a, uint32_t v) {
  uint8_t* p = base + a;
  p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
}
float LoadF(const uint8_t* base, uint32_t a) {
  const uint32_t v = Load32(base, a);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
void StoreF(uint8_t* base, uint32_t a, float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  Store32(base, a, v);
}
bool InImage(uint32_t a) { return a >= 0x82000000u && a < 0x82DB0000u; }

// Guest memory of the game's heaps that is there to read (team_balance.cpp's check).
bool Readable(uint32_t address, uint32_t size) {
  if (address < 0x00100000u || address >= 0xFFF00000u || (address & 3) || address + size < address) return false;
  auto* state = rex::system::kernel_state();
  rex::memory::Memory* memory = state ? state->memory() : nullptr;
  if (!memory) return false;
  return bf1943::GuestCommittedReadable(memory, address, size);  // guest_readable.h (was a QueryRegionInfo walk)
}

#if !defined(_WIN32)
// Linux: the guest's 4 GB as the process maps it (/proc/self/maps), readable ranges only, in guest addresses (read at
// each call: the level's scans and its kits' checks, a few times a level).
std::vector<std::pair<uint64_t, uint64_t>> GuestHostRanges(const uint8_t* base) {
  std::vector<std::pair<uint64_t, uint64_t>> ranges;
  std::ifstream maps("/proc/self/maps");
  std::string line;
  const uint64_t b = reinterpret_cast<uint64_t>(base);
  while (std::getline(maps, line)) {
    uint64_t lo = 0, hi = 0;
    char perms[8] = {};
    if (std::sscanf(line.c_str(), "%llx-%llx %7s", reinterpret_cast<unsigned long long*>(&lo),
                    reinterpret_cast<unsigned long long*>(&hi), perms) != 3 || perms[0] != 'r')
      continue;
    if (hi <= b || lo >= b + 0x100000000ull) continue;
    ranges.push_back({std::max<uint64_t>(lo, b) - b, std::min<uint64_t>(hi, b + 0x100000000ull) - b});
  }
  return ranges;
}
#endif

// Guest memory committed in the host's view (the level's data, outside the heaps Readable knows).
bool Mapped(const uint8_t* base, uint32_t address, uint32_t size) {
#if defined(_WIN32)
  // One byte of each page copied through the kernel (dev_guest_memory.h: ReadProcessMemory, about 0.35 us), as
  // squad_colors.cpp since 20 Nov 2026: VirtualQuery measures the whole region the address lies in, up to 100 us in the
  // game's large committed regions, and the bots' name reads run every tick (27 Nov 2026, from the Linux server
  // optimisation's twin finding on Linux).
  return address >= 0x10000 && bf1943::dev::GuestReadable(base, address, size);
#else
  // One byte of each page read through the kernel (dev_guest_memory.h: process_vm_readv fails on memory that is not
  // mapped or not readable), about a microsecond. Until 27 Nov 2026 every call read and parsed the whole of
  // /proc/self/maps (GuestHostRanges, 250+ lines): the player and flag names of each tick made it 3 to 5 ms of the
  // server's tick with the bots waiting and the most of its main thread with them playing (US Central, perf: 81% of
  // the thread in GuestHostRanges). Windows had the same fix for its VirtualQuery on 20 Nov (squad_colors.cpp).
  // (From the Linux server optimisation, branch linux-server-optim b30ae988.)
  if (address < 0x10000) return false;
  return bf1943::dev::GuestReadable(base, address, size);
#endif
}

void CallGuest(PPCContext& ctx, uint8_t* base, uint32_t target);

uint32_t Alloc(uint32_t size) {
  const uint32_t a = REX_KERNEL_MEMORY()->SystemHeapAlloc(size);
  if (a) std::memset(rex::system::kernel_state()->memory()->TranslateVirtual(a), 0, size);
  return a;
}

// The bots' names: a first and a last name of the bot's side, common names of the 1940s (our own lists, no real
// person meant), at most 15 characters as a player's name (server/plasma.py), different from every name on the
// server. Marines: given name first; Japanese soldiers: family name first, as their names were written then.
constexpr const char* kUsFirst[] = {
    "James", "John",  "Robert", "William", "Charles", "George", "Joseph", "Edward", "Frank",  "Thomas", "Harold",
    "Walter", "Henry", "Paul",  "Richard", "Raymond", "Donald", "Jack",   "Albert", "Ralph",  "Eugene", "Carl",
    "Louis", "Earl",  "Fred",   "Roy",     "Leo",     "Joe",    "Bill",   "Hank",   "Gus",    "Lou",    "Ed",
    "Al",    "Bud",   "Tom",    "Sam",     "Vic",     "Ernie",  "Stan",   "Mike",   "Pete",   "Dan",    "Ray"};
constexpr const char* kUsLast[] = {
    "Smith",   "Johnson", "Miller",  "Davis",  "Wilson",   "Anderson", "Taylor",  "Moore",   "Jackson", "Martin",
    "Clark",   "Lewis",   "Walker",  "Hall",   "Young",    "King",     "Wright",  "Hill",    "Scott",   "Green",
    "Baker",   "Adams",   "Nelson",  "Carter", "Mitchell", "Roberts",  "Turner",  "Parker",  "Evans",   "Collins",
    "Stewart", "Murphy",  "Cook",    "Rogers", "Morgan",   "Bell",     "Kelly",   "Howard",  "Ward",    "Brooks",
    "Gray",    "Hughes",  "Price",   "Barnes", "Ross",     "Kowalski", "Russo",   "Sullivan", "Schmidt", "Novak",
    "Garcia",  "Lopez",   "Flynn",   "Doyle",  "Becker",   "Larson",   "Olsen",   "Burke",   "Hayes",   "Fisher"};
constexpr const char* kJpFamily[] = {
    "Sato",     "Suzuki",  "Takahashi", "Tanaka",  "Watanabe", "Ito",      "Yamamoto", "Nakamura", "Kobayashi",
    "Kato",     "Yoshida", "Yamada",    "Sasaki",  "Yamaguchi", "Matsumoto", "Inoue",   "Kimura",   "Hayashi",
    "Shimizu",  "Mori",    "Abe",       "Ikeda",   "Hashimoto", "Ishikawa", "Ogawa",    "Okada",    "Goto",
    "Hasegawa", "Murata",  "Endo",      "Aoki",    "Fujita",    "Nishimura", "Fukuda",  "Ota",      "Miura",
    "Okamoto",  "Matsuda", "Nakagawa",  "Harada",  "Ono",       "Takeda",   "Ueda",     "Sugiyama", "Kondo"};
constexpr const char* kJpGiven[] = {
    "Hiroshi", "Takeshi", "Kenji",  "Saburo", "Ichiro", "Jiro",   "Shiro",  "Isamu",  "Minoru", "Kiyoshi",
    "Masao",   "Tadashi", "Yoshio", "Haruo",  "Shigeru", "Osamu", "Noboru", "Akira",  "Katsuo", "Fumio",
    "Makoto",  "Toshio",  "Yukio",  "Kazuo",  "Hideo",  "Teruo",  "Sadao",  "Goro",   "Isao",   "Mitsuo",
    "Tetsuo",  "Yasuo",   "Masaru", "Susumu", "Takashi", "Hajime", "Tomio", "Kunio",  "Shoji",  "Eiji"};
// Ours: the Germans on the Isle of Arran (docs/r2d/sides.md), in the letters that every name here has.
constexpr const char* kDeFirst[] = {
    "Hans",   "Karl",   "Heinz", "Werner", "Kurt",  "Helmut", "Walter", "Otto",   "Fritz",  "Erich",  "Paul",
    "Willi",  "Ernst",  "Georg", "Franz",  "Josef", "Rudi",   "Max",    "Emil",   "Bruno",  "Gustav", "Alfred",
    "Anton",  "Arno",   "Dieter", "Egon",  "Horst", "Jakob",  "Klaus",  "Konrad", "Ludwig", "Martin", "Oskar",
    "Peter",  "Rolf",   "Theo",  "Uwe",    "Viktor", "Gerd",  "Lothar"};
constexpr const char* kDeLast[] = {
    "Mueller", "Schmidt", "Schneider", "Fischer", "Weber",  "Meyer",   "Wagner", "Becker",  "Schulz", "Hoffmann",
    "Koch",    "Bauer",   "Richter",   "Klein",   "Wolf",   "Schroeder", "Neumann", "Braun", "Zimmer", "Krueger",
    "Hofmann", "Lange",   "Werner",    "Krause",  "Lehmann", "Maier",  "Huber",  "Kaiser",  "Fuchs",  "Peters",
    "Lang",    "Scholz",  "Weiss",     "Jung",    "Hahn",   "Vogel",   "Keller", "Berger",  "Winkler", "Roth",
    "Beck",    "Lorenz",  "Baumann",   "Franke",  "Albrecht", "Simon", "Ludwig", "Winter",  "Kraus",  "Martens"};
struct Bot {
  uint32_t player = 0, input = 0, state = 0;
  int index = 0;
  int team = 0;  // the bot's side, kept through the round's start (the team pick hook below)
  std::string name;
  Clock::time_point died{}, next_log{};
  uint32_t last_soldier = 0;
  int spawn_tries = 0;
  bool kit_warned = false;  // "no live kit" logged (once until it has one again)
  float yaw = 0, pitch = 0;
  uint32_t tick = 0;
  // Its own share of the game's input step over the cost line's 30 s, and where it was at the line before (the census
  // beside the cost line: which soldiers make the step dear).
  double step_ms = 0;
  float census_at[3] = {};
  bool census_set = false;
  bool was_following = false, was_at_flag = false;  // its last plan (the census)
  // The brain (Think, 4 times a second) and what it asks of the next ticks (Drive).
  Clock::time_point next_think{}, next_look{}, detour_until{}, burst_until{}, burst_pause_until{};
  float forward = 0, strafe = 0, want_yaw = 0, want_pitch = 0;
  bool fire = false;
  uint32_t enemy = 0;                 // the enemy soldier it fights (0 none)
  float enemy_pos[3] = {};            // where it was last seen
  Clock::time_point enemy_seen_at{};
  int goal = -1;                      // the flag it goes for (index in g.flags)
  float goal_pos[3] = {};
  float detour_yaw = 0;
  Clock::time_point melee_until{};  // hitting something in its way with the knife (a breakable fence) until then
  // Driving a tank (TankTick): its waypoint, when it last checked it was moving, the gun's next shot.
  float tank_way[3] = {}, tank_check_pos[3] = {};
  Clock::time_point tank_think{}, tank_check_at{}, tank_fire_at{}, tank_turn_until{}, tank_reverse_until{};
  Clock::time_point tank_held_at{}, tank_rest_until{};  // ours
  float vault_from[3] = {}, vault_dir[2] = {}, vault_len = 0;  // ours: its last jump over something low, and when to look whether it got over
  Clock::time_point vault_look{};
  float tank_spot[2] = {};  // ours: where it was held last, and how often there
  int tank_spot_held = 0;
  float tank_check_yaw = 0;  // ours: its heading at the last look whether it moves, and how often running it only turned
  int tank_turns = 0;
  uint32_t tank_last = 0;  // ours: the tank of its last step
  float tank_turn = 0;
  int tank_goal = -1;
  // Flying a plane (PlaneTick): where it was a moment ago (its speed), whether it has left the ground.
  float plane_last[3] = {};
  float plane_start_y = 0;  // its height where it got in (the take-off's reference when the ground ray finds nothing)
  Clock::time_point plane_last_at{};
  float plane_speed = 0;
  bool plane_flying = false;
  // Santa's Air Raid: flying straight on, away from a target too near to turn onto (a turn is ~250 m across), until
  // then; it comes round once far enough out.
  Clock::time_point plane_extend_until{};
  // Issue 82: whether land is near its boat (ShoreNear), looked at once a second while it would get off.
  bool shore_near = true;
  Clock::time_point shore_at{};
  bool deck_waiting = false;  // waiting on its carrier's deck for a boat (logged once a wait)
  float check_pos[3] = {};
  Clock::time_point check_at{};
  float aim_error_yaw = 0, aim_error_pitch = 0;
  // Its own take on the players' style: each trait times 0.75 to 1.25 (sprint, range, burst, sights, attack, flank).
  float jitter[6] = {1, 1, 1, 1, 1, 1};
  int kit_choice = -1;     // its kit for the next spawn (the players' kits by how often they took them)
  bool ads = false;        // aiming down the sights in this fight
  bool sprinter = true;    // sprints on its way to this goal
  Clock::time_point next_ride{};  // when it looks for a vehicle to ride in next
  // Riding (Ride): the vehicle it sits in, where it got on, where the vehicle last moved and when, when its driver's
  // seat went empty, and the enter/exit button (digital concept 13, B: run boatbtn2) held until press_until.
  uint32_t ride = 0;
  // A place in a vehicle where the soldier keeps its own weapon (a landing craft's standing places): the game leaves
  // the soldier as what the player controls (+312), so it is found by the vehicle's seats instead (StandingIn).
  uint32_t standing = 0;
  int standing_seat = -1, standing_tries = 0;
  Clock::time_point standing_check{};
  float ride_from[3] = {}, ride_last[3] = {};
  // Where the vehicle was 5 and 10 s ago (its way over 10 s): a boat grinding in the surf moves a little all the
  // time, so "not moved 0.75 m" never came for it (27 Nov 2026).
  float ride_was5[3] = {}, ride_was10[3] = {};
  Clock::time_point ride_win_at{};
  bool ride_slow = false;  // under 4 m in the last 10 s
  Clock::time_point ride_at{}, ride_moved{}, no_driver_since{}, press_until{}, next_press{};
  uint32_t off_vehicle = 0;          // the vehicle it just got off: not boarded again until off_until
  Clock::time_point off_until{};
  // Boats (TekRantGaming, 20 Nov 2026: "id like them to use the boats and also know how to get in and out of them"):
  // the boat it walks to (to drive it, or ride in it with a bot of its side driving), until boat_until; a driver's
  // way to the beach (BoatRoute), how long it waits for passengers, and its backing off something it ran into.
  uint32_t boat = 0;
  Clock::time_point boat_until{}, boat_check{}, boat_wait_until{}, reverse_until{}, boat_log{};
  std::vector<std::array<float, 3>> boat_path;
  int reverses = 0;
  int presses = 0;  // enter presses at the boat it walks to (the game refusing it: given up after 4)
  Clock::time_point life_at{};  // when its soldier spawned: boats are for the first 45 s of a life, once
  bool boated = false;
  Clock::time_point no_boat_since{}, no_boat_until{};  // ours, Large Conquest: a flag over the sea and no boat: it stays on its island
  bool paused = false;            // waiting: no human on the server (BotsTick)
  uint64_t test_bits = 0;         // digital concepts a test sets this tick (BF_BOT_WEAPONTEST), bit c for concept c
  // Its weapons (Weapons): the slot in its hands (0 the first, as it spawns), a slot asked for (SelectWeapon1 to 4,
  // concepts 30 to 33) until select_until, no shot before switch_done (the swap takes a moment), its heavy weapon's next
  // shot (its shots left by kind: heavy_left below).
  int swap_rounds = 0;  // ours: how often in a row it did not get its gun back
  int slot_refused = -1;  // ours: a weapon it did not get, left alone until then
  Clock::time_point slot_refused_until{};
  int weapon_slot = 0, select_slot = -1;
  Clock::time_point select_until{}, switch_done{}, heavy_next{}, heavy_fire_until{};
  // The weapon in its hands as the server has it (HeldWeapon; 30 Nov 2026: SelectWeapon1 to 4 never switched a bot's
  // weapon): the name its life began with (its gun), the presses that switch (UpdateWeapon: 17 the secondary, 18 the
  // grenade or explosive pack, 9 and 19 the tool or blade) held until swap_until, the next try not before swap_next.
  std::string primary_name;
  uint64_t swap_bits = 0;
  Clock::time_point swap_until{}, swap_next{};
  bool held_ok = false;  // its held weapon is the one it wants (switch_done set when it got there)
  int swap_tries = 0;     // presses for the switch it wants now (given up after 6: back to its gun)
  bool leaving = false;           // backfill: a player needs its slot; it leaves when dead (now, or when it next dies)
  Clock::time_point made_at{};    // when MakeBot made it (never taken out at once in its first 2 s: the bal1 note)
  bool evening = false;           // leaving to even the teams (with leaving): a bot joins the other side in its place
  Clock::time_point leave_seen{};  // first seen leaving and alive (kLeaveAliveSeconds)
  bool leave_ended = false;         // its life ended for it to leave
  bool defending = false;  // its goal is a flag its side holds
  std::vector<std::array<float, 3>> path;  // the way to its goal (cell centres), the next first
  float path_goal[3] = {};
  Clock::time_point replan_at{};
  bool sprint = false;
  Clock::time_point goal_until{}, wander_at{}, no_path_log{};
  Clock::time_point no_way_until{};  // its last search found no way: the next not before this (2 s; bots2-0486)
  bool was_in_area = false;
  bool watching = false;  // at a flag, facing where the enemy came from
  float watch_yaw = 0;
  int no_reach = 0;  // plans in a row that ended short of the goal
  // Pinned (Guadalcanal, 27 Nov 2026): asked to move, off its flag, and come less than 3 m in 20 s, pressed against
  // something it cannot get past. Where it was when it last came 3 m, since when, and what it has done about it: its
  // flag given up for a while (shun_flag until shun_until), and a walk back along its trail (bots2-0486).
  float pin_at[3] = {};
  Clock::time_point pin_since{}, shun_until{};
  int pin_level = 0, shun_flag = -1, stucks = 0;  // stucks: 2 s checks without progress in a row (bot_brain.h Unstick)
  // Getting unstuck (bots2-0486): where it walked (a point every 2 m, the last 80 m), and a point back along it that is
  // its goal until backtrack_until (it never stands still to "rest" any more).
  std::deque<std::array<float, 3>> trail;
  // The walk back itself: the trail's points from where it started back to backtrack_pos, the newest first. Off the
  // mesh, this is its route (film_jptrap11: a bot behind Guadalcanal's Japanese base fence, off the mesh, walked at the
  // mesh's nearest point, which lay through the fence; the way it came in was the way out).
  std::vector<std::array<float, 3>> back_route;
  // Dropping off the mesh (2 Dec 2026, diagnostics): where it last stood on the mesh and when, whether its drop was
  // logged, and what steered it at its last think (the log names it: the cause of falls into pockets such as the one
  // behind Guadalcanal's Japanese base fence, which no mesh route leads into).
  float mesh_last[3] = {};
  Clock::time_point mesh_last_at{};
  bool drop_logged = false;
  const char* steer_why = "nothing yet";
  float backtrack_pos[3] = {};
  Clock::time_point backtrack_until{};
  // Melee at something low in its way (a fence): where it last tried (tries count again 3 m from there), the way it
  // faced, and whether to look once the swing is over if the way is clear now (the fence broke).
  float melee_at[3] = {};
  float melee_yaw = 0;
  // Frozen (bots2-0486): not a centimetre in 6 s while asking to move (run ab1_guadalcanal_mesh: two bots at
  // Guadalcanal's Japanese pier, 121.4 190.6 363.6, stood exactly there 6 minutes turning on the spot). Where and since
  // when, and its last try to get off whatever holds it (B, a player's enter/exit button).
  float frozen_at[3] = {};
  Clock::time_point frozen_since{}, frozen_try{};
  int frozen_tries = 0;
  int progress_flag = -1;          // the flag whose distance it watches (no nearer in 45 s: given up)
  float progress_d = 0;
  Clock::time_point progress_at{};
  Clock::time_point crouch_press_until{}, crouch_again_at{};  // ChangePose (concept 15, a toggle): down, then up again
  bool melee_check = false;
  bool melee_swing = false;  // its melee weapon in hand: Drive taps the trigger (a swing about every 0.4 s)
  // Grenades (bots2-0486, bot_brain.h GrenadeScore): a throw under way at gren_pos until gren_until, the next look for
  // one not before gren_look, and its own cool-down after a throw (gren_ready).
  float gren_pos[3] = {};
  Clock::time_point gren_until{}, gren_look{}, gren_ready{};
  int kit_class = -1;  // its class this life (bot_brain.h kInfantry, kRifleman, kScout; -1 none yet)
  // A path over the navigation mesh (bot_nav.h; bots2-0486): its points where the way crosses a fence's line (the
  // knife first), by index into path.
  bool path_mesh = false;
  float path_from[3] = {};  // where its path's current leg begins (its position at the plan, then each point reached)
  std::vector<uint8_t> path_fence;
  bool plan_starved = false;  // its last search was cut short by the ray budget and left it no path
  // Bailing out (BailCheck): the vehicle whose health it watches, its health then and when, how fast it falls (a
  // second), whether it is getting out (since when), and when it opens its parachute (out of a plane).
  uint32_t hp_vehicle = 0;
  float hp_last = 0, hp_rate = 0;
  Clock::time_point hp_at{}, hp_since{}, bail_since{}, stay_log{};
  // Out of a plane: watched 20 s (until chute_until) for its fall; a press (chute_press, which buttons) while it
  // still falls fast, until chute_press_until; its height and when, for the speed.
  Clock::time_point chute_until{}, chute_next{}, chute_press_until{}, chute_y_at{}, chute_log{};
  float chute_y = 0, fall_speed = 0;
  int chute_tries = 0;
  bool bailing = false;
  // Holding on (BailCheck, bot-bailout-04861): since when the old rule would have had it out of this vehicle (none
  // while that rule does not), when its own short wait ends, and whether the vehicle is a plane.
  Clock::time_point doomed_since{}, doomed_last{}, hold_until{};
  bool doomed_plane = false;
  uint32_t target_vehicle = 0;  // the enemy vehicle its tank's gun is on (TankTick), 0 none
  // Pressing on (its side's aggression, Pressure): a flank point on the way to its flag, a leader's regroup short of
  // the flag it attacks, its last word of an enemy seen, and whether its goal's place was moved off its flag.
  float flank_pos[3] = {};
  int flank_goal = -1, regroup_goal = -1;
  bool flank_done = false, goal_moved_off = false;
  Clock::time_point regroup_until{}, contact_at{};
  // Perception (29 Nov 2026, Perceive): what it knows of each enemy, only from what it could see, hear or be told.
  struct Contact {
    uint32_t player = 0, soldier = 0, vehicle = 0;
    float awareness = 0;  // 0..1.2: spotted at 1 (bot_brain.h)
    bool visible = false, spotted = false, partial = false;
    float seen_pos[3] = {}, heard_pos[3] = {};
    float seen_yaw = 0;        // a vehicle's heading when last seen
    Clock::time_point seen_at{}, heard_at{}, spotted_at{}, react_at{}, first_in_sight{};
    uint8_t kind = 0;          // botbrain::Kind
    const char* cause = "";    // what first drew its eye or ear
    bool told = false;         // its place came from a team mate
    bool still_seen = false;   // hardly moving for 3 s when last in sight (grenades: dug in)
  };
  std::vector<Contact> contacts;
  Clock::time_point perceived_at{};
  float under_fire = 0;               // 0..1, fading: fire coming its way
  float fire_from[3] = {};            // where it came from, roughly
  Clock::time_point under_fire_at{};
  // The fight (Think): its target (a player), the aim's error, its plan and the place the plan moves it to.
  uint32_t target = 0;
  float aim_err_yaw = 0, aim_err_pitch = 0;
  uint8_t plan = 0;                   // botbrain::Plan
  float plan_pos[3] = {};
  bool plan_move = false;
  Clock::time_point plan_until{}, cover_at{}, exposed_since{}, look_until{}, fired_at{}, pursue_until{};
  float look_at[3] = {};
  int heavy_left[4] = {5, 6, 3, 2};   // shots left this life: anti-tank, rifle grenade, grenade, explosive pack
  // An explosive pack thrown at a tank: set off once it is far enough (Think's equipment step).
  uint32_t pack_vehicle = 0;
  Clock::time_point pack_at{};
  float pack_pos[3] = {};
  float fire_tol = 0;  // the trigger only while its aim is this close to the point it aims at (radians; 0: no check)
  // LT (digital concept 11, aim down the sights) held to throw its explosive pack: with the pack in hand LT throws and
  // the trigger sets the packs off (the game's own prompt, "LT throw charges, RT detonate charges", run pack6_human).
  Clock::time_point throw_until{};
  Clock::time_point setoff_until{};  // the trigger held to set its thrown pack off (whatever the fight's trigger says)
  uint32_t face_player = 0;  // the sound it looks toward, kept until face_until
  Clock::time_point face_until{};
  // Peeking (Think): where it last fought from in the open before it took cover, and when it went to cover; it steps
  // back out there to fight on while its enemy is still remembered.
  float peek_from[3] = {};
  bool peek_set = false, peek_logged = false;
  Clock::time_point cover_since{};
  float peek_wait = 2.5f;
  // Ours (docs/r2d/bots.md). The walk between two thoughts (bots_walk.inc): on or not, how fast, whether the body faces
  // something else meanwhile, and the turn round what stands in the way.
  bool walk = false, walk_faces = false, walk_tight = false, path_whole = true;
  Clock::time_point corner_at{};
  Clock::time_point pin_seen{};  // when it was last asked whether it is pinned: not while it stood in a fight or waited
  bool wedged = false;  // a minute in one spot in spite of all it tried
  bool meets_real = false, fire_real = false;  // ours, Rush: whom it fights or looks for, and whose fire it is under, is a real player
  float walk_speed = 0, walk_dodge = 0;
  // An errand: a place it goes to before its flag (a tank, a plane, a boat it means to take), set each tick.
  bool errand = false;
  float errand_at[3] = {};
  uint32_t errand_vehicle = 0;
  uint32_t mount = 0;  // the tank or plane it walks to
  Clock::time_point mount_until{};
  bool held_spot = false;  // at its flag: it has reached its spot and holds it
  const char* doing = "";  // what it does without thinking (the watch's log)
};

// A capture point: its data (CapturePointEntityData, vtable 0x8205CF60: the position at +0x60, the name at +0x11C,
// ShowOnMinimap +0x12E, UnableToChangeTeam +0x135) and the server's entity for it (the object whose +0x14 is the
// data, vtable 0x820190D0). Its fields (run bots_s1c, watched while bots took flags): +0x80 the team capturing it,
// +0x88..+0x90 the players in its area, +0x9C the capture's rate (+10 a second while its team is in the area, -10
// when it is left), +0xA0 the capture's progress (100: taken), +0xA8 set for a moment as a capture starts. A flag
// is held by +0x80's team once +0xA0 is 100 (run bots_s1e: the player's HUD showed them so).
struct Flag {
  uint32_t data = 0, entity = 0;
  float pos[3] = {};
  std::string name;
  bool takeable = true;
};

struct State {
  std::mutex mutex;  // the spawn points are noted while the level loads; the rest is the server thread's
  std::set<uint32_t> spawns;
  std::set<uint32_t> team_data;  // the live TeamData objects (their constructors and destructor), for the bots' kits
  std::vector<Bot> bots;
  Clock::time_point level_at{};
  bool level_seen = false;
  uint32_t manager = 0, scanned_manager = 0;
  std::map<uint32_t, std::vector<uint32_t>> team_kits;  // team (1 US, 2 Japan) -> its kit objects
  std::vector<Flag> flags;
  bool sit_out = false;  // a level bots cannot play (SitsOut): none of them on it
  std::set<uint32_t> vehicle_spawns;  // spawn points that seat their soldier in a vehicle
  // The level's vehicles (ServerVehicleEntity, vtable 0x82013068: its constructor sub_8230A580 and destructor
  // sub_822FF5B0 hooked below). Every tank, jeep, boat, plane and fixed gun the game treats as a vehicle
  // (sub_822F1CF8, the game's own "is a vehicle" test, compares its type with 0x82D55EF0, that class's).
  std::set<uint32_t> vehicles;
  std::set<uint32_t> ended_vehicles;  // vehicles destroyed since (their addresses), until one is made there again
  std::map<uint32_t, Clock::time_point> vehicle_born;  // when each of `vehicles` was made (PlanesFirst: new planes)
  // Squads (the user, 19 Nov 2026: "All bot squad-leaders should be able to issue commands and play the map tactically,
  // moving with their squad to capture objectives"): each squad's leader by (side, squad), and a bot leader's order
  // for its squad: the flag, whether to hold it, and until when (made in BotsTick's squads every 2 s).
  struct Order {
    int flag = -1;
    bool defend = false;
    Clock::time_point until{};
  };
  std::map<std::pair<int, uint32_t>, uint32_t> leaders;
  std::map<std::pair<int, uint32_t>, Order> orders;
  std::set<std::string> boat_names;  // the level's boats by name (IsBoat: "LCVP"), for the routes learned in them
  std::map<uint32_t, Clock::time_point> stranded;  // boats a bot left stuck (a reef, the lagoon): not taken until then
  uint32_t ray_scratch = 0;  // guest memory for the ray test's vectors (16 byte aligned)
  int searches_left = 0;     // path searches this tick may still make (kSearchesPerTick)
  uint8_t* base = nullptr;   // guest memory (BotsTick), for BotsLevelChange
  int humans = 0;            // human players on the server
  bool making = false;       // MakeBot is seating a new bot (its team pick is the bot's, not a real player's)
  Clock::time_point evened_at{};  // the last bot sent to even the teams (one every 10 s at most)
  uint32_t soldier_data_vtable = 0;  // the kits' soldier data's class (LiveKit), from the first level's kits
  uint64_t rays = 0;         // ray tests made, and the time they took (logged every 10 s)
  double ray_ms = 0;
} g;

// The pressure on each side's bots (the user, 22 Nov 2026: "if players against the bots are doing much better, bots
// ramp up their aggression and tactics, working with other bots to try and win against the players"): the humans'
// kills of a side's bots against that side's bots' kills of humans, and the flags each side holds, as they stand over
// the last few minutes (the kills fade: half gone in 2 minutes). A side's aggression (0 to 1) follows it, full in
// 90 s at the most, down again over 3 minutes: with the humans ahead by about 0.15 or less (in kills, (theirs - ours) /
// (theirs + ours + 4), and flags, (theirs - ours) / flags, weighted 0.6 each) it is 0; it is 1 at 0.75. Only against
// sides with humans on them (bf_bots_dynamic_aggression). What it does is in Think, TankTick's boarding and the
// squads' orders: at 0.25 the bots tell each other where they saw an enemy (Contacts, for 5 s), and they attack more
// than they defend; at 0.5 bot-led squads share an attack flag, a leader waits short of it for its squad (12 s at
// most), two in three bots come at a flag from the side, a third tank may be taken; at 0.6 a bot hunts an enemy
// another saw within 45 m. All along it fights closer, aims up to 30% better, sprints more and pauses less.
struct Pressure {
  double human_kills[3] = {}, bot_kills[3] = {};  // by the bots' side (1 US, 2 Japan)
  float level[3] = {}, target[3] = {};
  int quarter[3] = {};    // the level's last logged quarter
  bool rallied[3] = {};   // a leader called the push (at 0.5), until it falls to 0.25
  Clock::time_point at{};
  struct Contact {
    float pos[3];
    Clock::time_point at;
  };
  std::vector<Contact> contacts[3];
} pressure;
float Aggression(int side) { return side == 1 || side == 2 ? pressure.level[side] : 0.0f; }

// Air Superiority (Coral Sea) is fought in planes, and bots play on foot: they spawned on the carriers, found no way
// and died there, at 3 ms a tick for 10 of them (run coral_red, 22 Nov 2026). They sit such a level out and come back
// on the next. Told by the rotation's title; without a rotation by the mode's own flag (only then: the scan of guest
// memory can still find the last level's).
#include <bf/reborn/game/bots_new.inc>  // ours: the new parts and their ways back
bool SitsOut(const std::string& title, const std::vector<Flag>& flags) {
  if (bf::reborn::air_levels::of_folder(bf1943::LastLevelFolder())) return true;  // ours: the mode on an island
  if (!title.empty()) return title == "Coral Sea";
  for (const Flag& f : flags)
    if (f.name == "CQ_MP_AIRSUPERIORITY") return true;
  return false;
}
// Santa's Air Raid (xmas_coral.cpp, the event server's switch): bots play Coral Sea in planes, at its targets.
bool Airborne() { return g.sit_out && (bf1943::xmas_coral::BotsFly() || fresh::On(fresh::kFly)); }  // (ours: on any day)
bool SitOutNow() { return g.sit_out && !Airborne(); }

int WantedBots() {
  static const int env = [] {
    const char* v = std::getenv("BF_BOTS");
    return v && *v ? std::atoi(v) : -1;
  }();
  return std::clamp(env >= 0 ? env : REXCVAR_GET(bf_bots), 0, bf1943::kMaxServerSize);  // (the room is the server size's)
}

bool IsBot(uint32_t player) {
  for (const Bot& b : g.bots)
    if (b.player == player) return true;
  return false;
}

uint32_t Manager(const uint8_t* base) {
  if (!(Load32(base, 0x82AF574C) & 1)) return 0;  // the game context not made yet (sub_82349D78's guard)
  const uint32_t manager = Load32(base, kGameContext + 40);
  if (!Readable(manager, 128) || !InImage(Load32(base, manager))) return 0;
  return manager;
}

// The players in the manager's list (+84..+88), as team_balance.cpp reads them.
std::vector<uint32_t> ListedPlayers(const uint8_t* base, uint32_t manager) {
  std::vector<uint32_t> out;
  const uint32_t begin = Load32(base, manager + 84), end = Load32(base, manager + 88);
  if (begin == end || end < begin || end - begin > uint32_t(bf1943::kPlayerListLimit) * 4 || !Readable(begin, end - begin))
    return out;
  for (uint32_t at = begin; at < end; at += 4) out.push_back(Load32(base, at));
  return out;
}

// An eastl string {begin, end, capacity end} with its text after it, in memory of ours (kept: the game copies it).
uint32_t GuestString(uint8_t* base, const std::string& text) {
  const uint32_t size = uint32_t(std::min<size_t>(text.size(), 60));
  const uint32_t s = Alloc(16 + 64);
  if (!s) return 0;
  std::memcpy(base + s + 16, text.data(), size);
  Store32(base, s, s + 16), Store32(base, s + 4, s + 16 + size), Store32(base, s + 8, s + 16 + size + 1);
  return s;
}

std::string GuestText(const uint8_t* base, uint32_t begin, uint32_t end) {
  if (end <= begin || end - begin > 96 || !Mapped(base, begin, end - begin)) return "?";
  return std::string(reinterpret_cast<const char*>(base + begin), end - begin);
}
std::string DataText(const uint8_t* base, uint32_t s);
// The name of the weapon a soldier holds, as the server keeps it (30 Nov 2026, run weap4): the object at the
// soldier's +0x200 holds a string (begin +0x13C, end +0x140) that each weapon change rewrites ("M18_US" after the
// secondary's press, concept 17); "-" while the string is empty (a life's first weapon, its gun, until the first
// switch: run dmg4_guad24, where no bot ever switched for it), "" when not readable.
std::string HeldWeapon(const uint8_t* base, uint32_t soldier) {
  if (!soldier || !Readable(soldier, 0x204)) return "";
  const uint32_t w = Load32(base, soldier + 0x200);
  if (!Readable(w, 0x144)) return "";
  const uint32_t b = Load32(base, w + 0x13C), e = Load32(base, w + 0x140);
  if (b == e) return "-";
  const std::string t = GuestText(base, b, e);
  return t == "?" ? "" : t;
}

// A data object's name: its asset path (+0xC..+0x10, as a kit's), else a C string at +0xC (as a vehicle's data's).
std::string DataName(const uint8_t* base, uint32_t obj) {
  if (!Readable(obj, 0x14)) return {};
  std::string n = GuestText(base, Load32(base, obj + 0xC), Load32(base, obj + 0x10));
  if (n == "?" || n.empty()) n = DataText(base, Load32(base, obj + 0xC));
  for (char c : n)
    if (static_cast<unsigned char>(c) < 32 || static_cast<unsigned char>(c) > 126) return {};
  return n;
}

// A kit's weapons (the user, 23 Nov 2026: "bots should be able to use grenades and switch weapons too, such as using
// the bazooka to shoot at tanks or low flying planes, or the rifle grenade launch to hit infantry at far"): its
// soldier data's (SoldierEntityData, vtable 0x8205AD34) Weapons list at +0x1B8 (26 Nov 2026; the class's field
// table at 0x82D3F198; MeleeWeaponIndex +0x13C), in slot order, each weapon's kind told by its name. A slot is picked with SelectWeapon1 to
// 4 (concepts 30 to 33: run weap1, the game took 31 and 32 at once; Y, the pad's swap, is 9 and 19).
struct KitWeapons {
  int at = -1, gl = -1, thrown = -1;  // the slots of its anti-tank weapon, rifle grenade and thrown explosive (-1 none)
  // 29 Nov 2026: the rest of the kit. The Specialist's explosive pack (Expack, Expack_Jap) was never told apart, so no
  // bot used it; its pistol and the Support's wrench neither. The primary's kind: a bolt-action rifle (Springfield1903,
  // K98) or an automatic weapon (Thompson, Nambu100).
  int pistol = -1, expack = -1, repair = -1;
  int melee = -1;  // its melee weapon's slot (the wrench, bayonet or knife: MeleeWeaponIndex, +0x13C; bots2-0486)
  bool sniper = false, automatic = false;
  std::string text;                    // for the log
};
std::unordered_map<uint32_t, KitWeapons> kit_weapons;  // by soldier data; forgotten at a level change
const KitWeapons& WeaponsOf(const uint8_t* base, uint32_t data) {
  static const KitWeapons none;
  if (!Readable(data, 0x1C0)) return none;
  if (const auto it = kit_weapons.find(data); it != kit_weapons.end()) return it->second;
  KitWeapons k;
  // The list is at +0x1B8 (26 Nov 2026, run fx_wakeB's probe of every kit's soldier data: "+1B8 counted 3: Thompson,
  // US_Pineapple_Gren, M18"). +0x1A8, read until then, held the same six words for
  // every kit and a count of 2191647088, so no bot ever found its anti-tank weapon (TekRantGaming, 26 Nov 2026: "if I
  // am in a tank bots shoot at me rather than using their class equipment correctly").
  // Its count is the word at +0x1B0 (+0x1B4 the room for them): 4 on every kit, the knife last (run fx_kits1). The word
  // before the list held 3 by chance on three kits and garbage on the others.
  const uint32_t list = Load32(base, data + 0x1B8);
  const uint32_t count = Load32(base, data + 0x1B0);
  const uint32_t n = count >= 1 && count <= 8 && Readable(list, 4 * count) ? count : 0;
  for (uint32_t i = 0; i < n && Readable(list + 4 * i, 4); ++i) {
    const uint32_t w = Load32(base, list + 4 * i);
    std::string name = DataName(base, w);
    if (name.empty() && Readable(w, 0x18)) name = DataName(base, Load32(base, w + 0x14));
    std::string low = name;
    for (char& c : low) c = char(std::tolower(static_cast<unsigned char>(c)));
    const std::string leaf = low.substr(low.rfind('/') == std::string::npos ? 0 : low.rfind('/') + 1);
    const char* kind = "";
    const bool rifle_grenade = leaf.find("_rgl") != std::string::npos || leaf.find("riflegrenade") != std::string::npos ||
                               leaf.find("rifle_grenade") != std::string::npos || leaf.find("grenadelauncher") != std::string::npos;
    if (leaf.find("bazooka") != std::string::npos || leaf.find("rocket") != std::string::npos || leaf == "m18" ||
        leaf.rfind("m18_", 0) == 0 || leaf.find("type4") != std::string::npos || leaf.find("antitank") != std::string::npos ||
        leaf.find("type99_at") != std::string::npos) {
      if (k.at < 0 && i < 4) k.at = int(i);
      kind = " (anti-tank)";
    } else if (rifle_grenade) {
      if (k.gl < 0 && i < 4) k.gl = int(i);
      kind = " (rifle grenade)";
    } else if (leaf.find("expack") != std::string::npos || leaf.find("dynamite") != std::string::npos ||
               leaf.find("tnt") != std::string::npos || leaf.find("c4") != std::string::npos) {
      if (k.expack < 0 && i < 4) k.expack = int(i);
      kind = " (explosive pack)";
    } else if (leaf.find("gren") != std::string::npos) {
      if (k.thrown < 0 && i < 4) k.thrown = int(i);
      kind = " (thrown)";
    } else if (leaf.find("pistol") != std::string::npos || leaf.find("m1911") != std::string::npos) {
      if (k.pistol < 0 && i < 4) k.pistol = int(i);
      kind = " (pistol)";
    } else if (leaf.find("wrench") != std::string::npos) {
      if (k.repair < 0 && i < 4) k.repair = int(i);
      kind = " (repair tool)";
    } else if (i == 0) {
      k.sniper = leaf.find("springfield") != std::string::npos || leaf.find("k98") != std::string::npos ||
                 leaf.find("kar98") != std::string::npos || leaf.find("arisaka") != std::string::npos;
      k.automatic = leaf.find("thompson") != std::string::npos || leaf.find("nambu100") != std::string::npos ||
                    leaf.find("type100") != std::string::npos || leaf.find("bar") == 0 || leaf.find("mg") == 0;
      kind = k.sniper ? " (bolt-action rifle)" : k.automatic ? " (automatic)" : " (rifle)";
    }
    k.text += fmt::format(" {} '{}'{}", i, name.empty() ? fmt::format("{:08X}", w) : name, kind);
  }
  k.text += fmt::format("; {} listed, melee index {}", count, int32_t(Load32(base, data + 0x13C)));
  if (const int32_t mi = int32_t(Load32(base, data + 0x13C)); mi >= 1 && mi < int32_t(count)) k.melee = mi;
  // A list not readable yet (three of Wake's six kits at the level's start, run fx_tank1) is read again later: kept
  // as known only once it holds weapons, each soldier data logged once either way.
  static std::unordered_map<uint32_t, int> logged;  // data -> 1 empty logged, 2 weapons logged
  int& said = logged[data];
  if (n == 0) {
    if (said == 0) {
      said = 1;
      REXLOG_INFO("BF bots: weapons of soldier data {:08X} not readable yet:{}", data, k.text);
#if defined(BF_DEV_TOOLS)
      std::string dump;
      for (uint32_t o = 0x180; o < 0x1E0; o += 4) dump += fmt::format(" +{:X}:{:08X}", o, Load32(base, data + o));
      REXLOG_INFO("BF bots: soldier data {:08X} words:{}", data, dump);
      if (Readable(list - 8, 32)) {
        std::string at;
        for (int o = -8; o < 24; o += 4) {
          const uint32_t w = Load32(base, uint32_t(int64_t(list) + o));
          std::string nm = DataName(base, w);
          if (nm.empty() && Readable(w, 0x18)) nm = DataName(base, Load32(base, w + 0x14));
          at += fmt::format(" {:+d}:{:08X}{}", o, w, nm.empty() ? "" : "'" + nm + "'");
        }
        REXLOG_INFO("BF bots: soldier data {:08X} +1B8 -> {:08X}:{}", data, list, at);
      }
#endif
    }
    static KitWeapons empty;
    empty = k;
    return empty;
  }
  if (said < 2) {
    said = 2;
    REXLOG_INFO("BF bots: weapons of soldier data {:08X}:{}", data, k.text);
  }
  return kit_weapons.emplace(data, k).first->second;
}

// The vehicle a player sits in, and its seat: its controlled entity (+312) when that is not its soldier; the vehicle's
// name from its data object (+0x14, its name at +0xC: native_input.cpp, run kb_probe_g2), the seat the entry the
// player holds (+292: 0 the driver's). "" on foot.
std::string VehicleName(const uint8_t* base, uint32_t vehicle);
bool IsTank(const std::string& name);  // the Sherman and the Japanese tanks, by name (below)
std::string VehicleKey(const uint8_t* base, uint32_t player, uint32_t* vehicle_out = nullptr) {
  const uint32_t so = Load32(base, player + 288), ctl = Load32(base, player + 312);
  if (!ctl || ctl == so || !Readable(ctl, 0x20)) return {};
  // The vehicle's name as KindOf has it (read once per vehicle type: a character at a time through Mapped read the
  // process's memory map 40 times a sample on Linux, and some names came out as their first letter, "C|driver").
  std::string name = VehicleName(base, ctl);
  if (name.empty()) name = "vehicle";
  const uint32_t seat = Load32(base, player + 292);
  if (vehicle_out) *vehicle_out = ctl;
  return name + (seat == 0 ? "|driver" : "|seat" + std::to_string(seat < 16 ? seat : 15));
}

// A player's name: the eastl string at +0x18 (team_balance.cpp's NameOf).
// Each name read here goes to the log's anonymizer first (29 Nov 2026, the pull request 92 review: "BF bots: <name>
// killed ..." kept the names of players it had not been told), so the line that prints it gets [player N].
std::string PlayerName(const uint8_t* base, uint32_t player) {
  std::string name = GuestText(base, Load32(base, player + 0x18), Load32(base, player + 0x1C));
  bf1943::diagnostics::NotePlayerName(name);
  return name;
}

// A bot's name is its own, with no tag (TekRantGaming, 20 Nov 2026, after the scoreboards' ping: "update all bots to no
// longer use the bot tag, because we'll just be showing your version of the bot tag within the ping window"; until then
// every bot wore "[BOT]"). Players' games tell a bot from a player by the match host's list of its joined players
// (world_sync.cpp IsBot): a scoreboard row not on it is a bot, and its ping cell says BOT.

// A new name for a bot of this team (up to 15 letters), none of the names taken.
bool GermanSide() { return bf::reborn::arran::is_folder(bf1943::LastLevelFolder()); }  // ours: in Japan's place
std::string PickName(int team, const std::set<std::string>& taken) {
  static std::mt19937 rng{BotsSeed(1)};
  for (int tries = 0; tries < 400; ++tries) {
    std::string name;
    if (team == 2 && GermanSide()) {  // ours
      name = std::string(kDeFirst[rng() % std::size(kDeFirst)]) + " " + kDeLast[rng() % std::size(kDeLast)];
    } else if (team == 2) {
      name = std::string(kJpFamily[rng() % std::size(kJpFamily)]) + " " + kJpGiven[rng() % std::size(kJpGiven)];
    } else {
      name = std::string(kUsFirst[rng() % std::size(kUsFirst)]) + " " + kUsLast[rng() % std::size(kUsLast)];
    }
    if (name.size() <= 15 && !taken.count(name) && bf1943::text_filter::NameAllowed(name)) return name;  // (ours: none that the word filter shows as stars, "Hayashi T...")
  }
  return std::string(team == 2 ? (GermanSide() ? "Soldat " : "Heitai ") : "Private ") + std::to_string(taken.size() + 1);
}

bool Position(PPCContext& outer, uint8_t* base, uint32_t entity, float out[3]) {
  PPCContext call = outer;
  call.r3.u64 = entity;
  sub_822A7BB0(call, base);
  const uint32_t m = call.r3.u32;
  if (!Readable(m, 64)) return false;
  for (int i = 0; i < 3; ++i) out[i] = LoadF(base, m + 48 + 4 * i);
  return true;
}
// An entity's heading (the way its forward axis, the transform's third row, points), as a bot's yaw: forward =
// (-sin yaw, 0, cos yaw).
bool Heading(PPCContext& outer, uint8_t* base, uint32_t entity, float* yaw) {
  PPCContext call = outer;
  call.r3.u64 = entity;
  sub_822A7BB0(call, base);
  const uint32_t m = call.r3.u32;
  if (!Readable(m, 64)) return false;
  const float fx = LoadF(base, m + 32), fz = LoadF(base, m + 40);
  if (fx * fx + fz * fz < 1e-4f) return false;
  *yaw = std::atan2(-fx, fz);
  return true;
}
// The same, read once a server tick (the optimization pass: every bot's think read every soldier's and vehicle's
// place again through the game, thousands of calls a second); TickPositions() empties it each tick.
std::unordered_map<uint32_t, std::array<float, 3>> tick_positions;
void TickPositions() { tick_positions.clear(); }
bool CachedPosition(PPCContext& outer, uint8_t* base, uint32_t entity, float out[3]) {
  if (const auto it = tick_positions.find(entity); it != tick_positions.end()) {
    std::memcpy(out, it->second.data(), 12);
    return true;
  }
  if (!Position(outer, base, entity, out)) return false;
  tick_positions[entity] = {out[0], out[1], out[2]};
  return true;
}

// A vehicle's seats (ServerVehicleEntity): its entries at +144, their count from vtable +236 (sub_822F1F48 counts the
// taken ones so), each entry's player at +284 (0: free).
uint32_t SeatCount(PPCContext& outer, uint8_t* base, uint32_t vehicle) {
  const uint32_t vt = Load32(base, vehicle);
  if (!InImage(vt)) return 0;
  PPCContext call = outer;
  call.r3.u64 = vehicle;
  CallGuest(call, base, Load32(base, vt + 236));
  return std::min<uint32_t>(call.r3.u32, 16);
}
uint32_t SeatPlayer(const uint8_t* base, uint32_t vehicle, uint32_t seat) {
  const uint32_t entries = Load32(base, vehicle + 144);
  if (!Readable(entries + 4 * seat, 4)) return 0;
  const uint32_t entry = Load32(base, entries + 4 * seat);
  return Readable(entry, 288) ? Load32(base, entry + 284) : 0;
}
// Whether any seat of the vehicle holds a player of the other side (the user, 28 Nov 2026: "Bots should not be able to
// jump into a vehicle that has any seat occupied by an enemy faction"). `side`: the bot's (player+48, 1 the US, 2 Japan).
// Every entry of the seat list (+144 to +148), the gun seats and passengers' as well as the driver's.
bool EnemyAboard(const uint8_t* base, uint32_t vehicle, uint32_t side) {
  const uint32_t entries = Load32(base, vehicle + 144);
  if (!Readable(entries, 4)) return false;
  const uint32_t count = std::min<uint32_t>((Load32(base, vehicle + 148) - entries) / 4, 16);
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t p = SeatPlayer(base, vehicle, i);
    if (!p || !Readable(p, 0x40)) continue;
    const uint32_t t = Load32(base, p + 48);
    if ((t == 1 || t == 2) && t != side) return true;
  }
  return false;
}
// A C string of the game's data, 40 characters at most. Readable takes 4 byte aligned addresses only (a name read a
// character at a time stopped at its first: "L" for the LCVP, US Central 20 Nov), so the aligned span is checked once;
// a string outside the heaps (the level's data) is checked as mapped.
std::string DataText(const uint8_t* base, uint32_t s) {
  std::string out;
  if (!Readable(s & ~3u, 48) && !Mapped(base, s, 40)) return out;
  for (uint32_t i = 0; i < 40; ++i) {
    const char c = char(base[s + i]);
    if (!c) break;
    out += c;
  }
  return out;
}
// A vehicle's name and whether it is a boat, by its data (+0x14; its name at +0xC, VehicleKey's; its class at +0x80,
// an object whose name comes first: "Light_Boat" for the landing craft, run vach_scan1 of 18 Nov 2026). Kept by the
// data object; forgotten at a level change.
struct VehicleKind {
  std::string name;
  bool boat = false;
};
std::unordered_map<uint32_t, VehicleKind> vehicle_kinds;
const VehicleKind& KindOf(const uint8_t* base, uint32_t vehicle) {
  static const VehicleKind none;
  const uint32_t data = Readable(vehicle, 0x18) ? Load32(base, vehicle + 0x14) : 0;
  if (!Readable(data, 0x84)) return none;
  const auto it = vehicle_kinds.find(data);
  if (it != vehicle_kinds.end()) return it->second;
  VehicleKind k;
  for (char c : DataText(base, Load32(base, data + 0xC))) k.name += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
  const std::string cls = DataText(base, Load32(base, data + 0x80));
  k.boat = cls.find("Boat") != std::string::npos || cls.find("boat") != std::string::npos;
  REXLOG_INFO("BF bots: vehicle '{}', class '{}'{}", k.name, cls, k.boat ? ": a boat" : "");
  return vehicle_kinds.emplace(data, k).first->second;
}
std::string VehicleName(const uint8_t* base, uint32_t vehicle) { return KindOf(base, vehicle).name; }
bool IsBoat(const uint8_t* base, uint32_t vehicle) {
  const VehicleKind& k = KindOf(base, vehicle);
  if (k.boat) g.boat_names.insert(k.name);
  return k.boat;
}
// A vehicle's health: the least of its zones' (0 to 1; -1 not known). A ServerVehicleEntity keeps it at +244, made in
// its vtable +136 (sub_82315A58) from its data's (+20) front, rear, left and right VehicleHealthZoneData (+0x160,
// +0x1A0, +0x1E0, +0x200; the class's own field table, VehicleEntityData's at 0x82D3F900) and its parts': a vector
// at +20..+24 of 12 byte zones, each its health now (+0) and its zone data (+4: MaxHealth at +16, the field table at
// 0x82D3F6C0). A hit or a repair changes +0 (sub_822F2988: clamped to 0 and MaxHealth). Found by reading the code,
// 22 Nov 2026.
float VehicleHealth(const uint8_t* base, uint32_t vehicle) {
  if (!vehicle || !Readable(vehicle, 248)) return -1.0f;
  const uint32_t h = Load32(base, vehicle + 244);
  if (!Readable(h, 32)) return -1.0f;
  const uint32_t b = Load32(base, h + 20), e = Load32(base, h + 24);
  if (!b || e <= b || (e - b) % 12 || e - b > 16 * 12 || !Readable(b, e - b)) return -1.0f;
  float least = 2.0f;
  for (uint32_t z = b; z < e; z += 12) {
    const uint32_t data = Load32(base, z + 4);
    if (!Readable(data, 20)) continue;
    const float now = LoadF(base, z), most = LoadF(base, data + 16);
    if (!std::isfinite(now) || !std::isfinite(most) || most <= 0.0f) continue;
    least = std::min(least, std::clamp(now / most, 0.0f, 1.0f));
  }
  return least > 1.5f ? -1.0f : least;
}

// Every guest range the title has committed and may read, outside the image: the guest heaps' own page tables (1 Dec
// 2026). The host's view of committed memory is far larger: on Windows VirtualQuery called ~1.6 GB more committed
// than the title had (a server's working set 1.9 GB after the level's scans, its private memory 0.3 GB; the kits found
// in 805 ms); on Linux every readable page of the views (guest_resident.h). On Linux only the pages in memory of those
// ranges are read (a committed page never touched holds only zeros, and reading it would give it memory).
template <typename Fn>
bool ForEachTitleRange(const uint8_t* base, Fn&& fn) {
  auto* state = rex::system::kernel_state();
  rex::memory::Memory* memory = state ? state->memory() : nullptr;
  if (!memory) return false;
  const auto give = [&](uint64_t s, uint64_t e) {
#if defined(_WIN32)
    fn(s, e);
#else
    bf1943::ForEachResidentRun(base, s, e, fn);
#endif
  };
  // Each committed, readable region of the heap that holds `probe`: f(start, end) in guest addresses.
  const auto committed = [&](uint32_t probe, auto&& f) {
    rex::memory::BaseHeap* heap = memory->LookupHeap(probe);
    if (!heap) return false;
    const uint64_t page = std::max<uint32_t>(heap->GetPageSize(), 0x1000);
    const uint64_t hi = uint64_t(heap->GetHeapBase()) + heap->GetHeapSize();
    for (uint64_t a = std::max<uint64_t>(heap->GetHeapBase(), 0x10000); a < hi;) {
      rex::memory::HeapAllocationInfo info{};
      const bool known = heap->QueryRegionInfo(uint32_t(a), &info) && info.region_size > 0;
      const uint64_t end = known ? std::min<uint64_t>(hi, uint64_t(info.base_address) + info.region_size) : a + page;
      if (known && (info.state & rex::memory::kMemoryAllocationCommit) &&
          (info.protect & (rex::memory::kMemoryProtectRead | rex::memory::kMemoryProtectWrite)) && end > a)
        f(a, end);
      a = std::max(end, a + page);
    }
    return true;
  };
  bool any = false;
  // The virtual heaps (4 KB and 64 KB pages). 0x80000000-0x9FFFFFFF is the image.
  for (uint32_t probe : {0x00010000u, 0x40000000u}) any = committed(probe, give) || any;
  // The physical memory: its three views (0xA0000000 64 KB pages, 0xC0000000 16 MB, 0xE0000000 4 KB, which starts
  // 4 KB into it) are the same memory, and each heap's table has only what was committed through it. What any of them
  // committed is given in all three, as the host's map gave it before (the game's pointers may name any view).
  constexpr uint32_t kViews[3] = {0xA0000000u, 0xC0000000u, 0xE0000000u};
  constexpr uint64_t kShift[3] = {0, 0, 0x1000};  // a view's address - its base + this = the physical offset
  std::vector<std::pair<uint64_t, uint64_t>> physical;
  for (int v = 0; v < 3; ++v)
    any = committed(kViews[v] + 0x10000, [&](uint64_t s, uint64_t e) {
            physical.push_back({s - kViews[v] + kShift[v], e - kViews[v] + kShift[v]});
          }) || any;
  std::sort(physical.begin(), physical.end());
  std::vector<std::pair<uint64_t, uint64_t>> merged;
  for (const auto& r : physical) {
    if (!merged.empty() && r.first <= merged.back().second) merged.back().second = std::max(merged.back().second, r.second);
    else merged.push_back(r);
  }
  for (int v = 0; v < 3; ++v)
    for (const auto& [s, e] : merged) {
      const uint64_t from = std::max(s, kShift[v]), to = std::min<uint64_t>(e, 0x20000000ull + kShift[v]);
      if (to > from) give(kViews[v] + from - kShift[v], kViews[v] + to - kShift[v]);
    }
  return any;
}

// Every committed guest range outside the image (modern_mode.cpp's walk): the title's (above); the host's map only when
// the guest heaps cannot be read.
template <typename Fn>
void ForEachGuestRange(const uint8_t* base, Fn&& fn) {
  if (ForEachTitleRange(base, fn)) return;
#if defined(_WIN32)
  for (uint64_t a = 0x00010000; a < 0x100000000ull;) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(base + a, &mbi, sizeof(mbi))) break;
    const uint64_t start = std::max<uint64_t>(uint64_t(static_cast<const uint8_t*>(mbi.BaseAddress) - base), a);
    const uint64_t end = std::min<uint64_t>(uint64_t(static_cast<const uint8_t*>(mbi.BaseAddress) - base) + mbi.RegionSize,
                                            0x100000000ull);
    const bool image = start >= 0x80000000ull && start < 0xA0000000ull;
    if (mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) && !image && end > start)
      fn(start, end);
    if (end <= a) break;
    a = end;
  }
#else
  // Linux (US Central's test of 20 Nov 2026: every bot joined with no kit and never spawned, the scan having found
  // nothing): the process's own map of committed, readable memory within the guest's 4 GB (GuestHostRanges).
  // Only the pages in memory (guest_resident.h, 1 Dec 2026): reading the others gave a server ~2 GB it never used.
  for (const auto& [start, end] : GuestHostRanges(base)) {
    const bool image = start >= 0x80000000ull && start < 0xA0000000ull;
    if (!image && end > start) bf1943::ForEachResidentRun(base, start, end, fn);
  }
#endif
}

// The teams' kits, from the level's TeamData objects (a scan of guest memory: about half a second, once a level; on a
// thread of its own since the optimization pass, LevelScan).
void ScanTeams(const uint8_t* base, std::map<uint32_t, std::vector<uint32_t>>& team_kits) {
  team_kits.clear();
  const auto t0 = Clock::now();
  ForEachGuestRange(base, [&](uint64_t start, uint64_t end) {
    for (uint64_t a64 = start; a64 + 0x38 <= end; a64 += 4) {
      const uint32_t a = uint32_t(a64);
      if (Load32(base, a) != kTeamDataVtable) continue;
      const uint32_t team = Load32(base, a + 0x34);
      const std::string path = GuestText(base, Load32(base, a + 0x0C), Load32(base, a + 0x10));
      if (team < 1 || team > 2) continue;
      std::vector<uint32_t> kits;
      std::string names;
      const uint32_t list = Load32(base, a + 0x30);
      for (int k = 0; k < 3 && Mapped(base, list, 12); ++k) {
        const uint32_t kit = Load32(base, list + 4 * k);
        if (!Mapped(base, kit, 0x40) || Load32(base, kit) != kKitVtable) continue;
        kits.push_back(kit);
        names += " " + GuestText(base, Load32(base, kit + 0x0C), Load32(base, kit + 0x10));
      }
      REXLOG_INFO("BF bots: team {} ({}) kits:{}", team, path, names);
      team_kits[team] = kits;
    }
  });
  REXLOG_INFO("BF bots: kits found in {:.0f} ms", std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
}

// The level's capture points: their data objects, then the server's entities that point at them.
constexpr uint32_t kFlagDataVtable = 0x8205CF60;
void ScanFlags(const uint8_t* base, std::vector<Flag>& flags) {
  flags.clear();
  std::set<uint32_t> datas;
  ForEachGuestRange(base, [&](uint64_t start, uint64_t end) {
    for (uint64_t a64 = start; a64 + 0x140 <= end; a64 += 4) {
      const uint32_t a = uint32_t(a64);
      if (Load32(base, a) != kFlagDataVtable) continue;
      Flag f;
      f.data = a;
      for (int i = 0; i < 3; ++i) f.pos[i] = LoadF(base, a + 0x60 + 4 * i);
      f.name = GuestText(base, Load32(base, a + 0x11C), Load32(base, a + 0x120));
      f.takeable = base[a + 0x135] == 0 && base[a + 0x12E] != 0;
      flags.push_back(f);
      datas.insert(a);
    }
  });
  if (datas.empty()) return;
  ForEachGuestRange(base, [&](uint64_t start, uint64_t end) {
    for (uint64_t a64 = start; a64 + 0x100 <= end; a64 += 4) {
      const uint32_t a = uint32_t(a64);
      const uint32_t d = Load32(base, a + 0x14);
      if (!datas.count(d) || !InImage(Load32(base, a))) continue;
      for (Flag& f : flags)
        if (f.data == d && !f.entity) f.entity = a;
    }
  });
  // The level's data is in memory more than once (run bots_s1a: three copies); the server's entities point at one.
  flags.erase(std::remove_if(flags.begin(), flags.end(), [](const Flag& f) { return !f.entity; }), flags.end());
  for (const Flag& f : flags) {
    std::string w;
    for (uint32_t o = 0x60; o < 0xA0 && f.entity; o += 4) w += fmt::format(" {:08X}", Load32(base, f.entity + o));
    REXLOG_INFO("BF bots: flag '{}' at {:.1f} {:.1f} {:.1f} {} entity {:08X} (vtable {:08X}) +60..:{}", f.name, f.pos[0],
                f.pos[1], f.pos[2], f.takeable ? "takeable" : "fixed", f.entity, f.entity ? Load32(base, f.entity) : 0, w);
  }
}

int FlagOwner(const uint8_t* base, const Flag& f) {
  if (!f.entity || !Readable(f.entity, 0x80)) return 0;
  const uint32_t team = Load32(base, f.entity + 0x80);
  if (team < 1 || team > 2 || !(LoadF(base, f.entity + 0xA0) >= 99.9f)) return 0;
  return int(team);
}

// Whether the bot stands in the flag's capture area: the server's list of who is in it (+0x88..+0x8C, 8 bytes each)
// names its player or its soldier.
bool InCaptureArea(const uint8_t* base, const Flag& f, uint32_t player, uint32_t soldier) {
  if (!f.entity || !Readable(f.entity, 0x90)) return false;
  const uint32_t b = Load32(base, f.entity + 0x88), e = Load32(base, f.entity + 0x8C);
  if (!b || e <= b || e - b > 64 * 8 || !Readable(b, e - b)) return false;
  for (uint32_t a = b; a < e; a += 4) {
    const uint32_t v = Load32(base, a);
    if (v == player || v == soldier) return true;
  }
  return false;
}

// The path searches' ray time left this tick (ms): the grid's rays' own time comes off it (GridRay); set where the
// tick's thinking starts (BotsTickImpl). Until 27 Nov 2026 their 0.6 ms was a clock deadline set before the bots' loop,
// which then spent ~5 ms in the game's input steps: a bot whose search came later found the time gone and was cut
// short at its first step not yet known (two searches in three on Guadalcanal), whatever its rays had cost.
double g_path_ray_ms_left = 0;

// The game's ray test against the level (the deep water test's, sub_8252FB10): the physics world of a soldier's
// character physics (soldier+304, its +104), its ray caster (vtable +144), cast (vtable +0: from, to, result, 2,
// filter {ignored physics, 0}); the result's fraction at +44 (1: nothing hit), the hit point at +0.
// `failed` (when given) is set when no ray could be cast at all (no physics world for this soldier): false then means
// "not known", not "nothing in the way". Until 29 Nov 2026 the bots' sight took any false as a clear view.
bool PhysicsRay(PPCContext& outer, uint8_t* base, uint32_t phys, const float from[3], const float to[3], float* fraction,
                float hit[3], bool* failed);  // ours: the same from the character physics itself
bool Ray(PPCContext& outer, uint8_t* base, uint32_t soldier, const float from[3], const float to[3], float* fraction,
         float hit[3] = nullptr, bool* failed = nullptr) {
  return PhysicsRay(outer, base, Load32(base, soldier + 304), from, to, fraction, hit, failed);
}
bool PhysicsRay(PPCContext& outer, uint8_t* base, uint32_t phys, const float from[3], const float to[3], float* fraction,
                float hit[3], bool* failed) {
  *fraction = 1.0f;
  if (failed) *failed = true;
  if (!Readable(phys, 0x120)) return false;
  const uint32_t world = Load32(base, phys + 104);
  if (!Readable(world, 16) || !InImage(Load32(base, world))) return false;
  if (!g.ray_scratch) g.ray_scratch = (Alloc(256 + 16) + 15) & ~15u;
  const uint32_t s = g.ray_scratch;
  if (!s) return false;
  std::memset(base + s, 0, 128);
  for (int i = 0; i < 3; ++i) StoreF(base, s + 4 * i, from[i]), StoreF(base, s + 16 + 4 * i, to[i]);
  Store32(base, s + 32 + 36, 0xFFFFFFFFu), Store32(base, s + 32 + 40, 0xFFFFFFFFu);
  StoreF(base, s + 32 + 44, 1.0f);
  Store32(base, s + 96, phys);
  PPCContext call = outer;
  call.r3.u64 = world;
  CallGuest(call, base, Load32(base, Load32(base, world) + 144));
  const uint32_t caster = call.r3.u32;
  if (!Readable(caster, 8) || !InImage(Load32(base, caster))) return false;
  if (failed) *failed = false;
  call = outer;
  call.r3.u64 = caster, call.r4.u64 = s, call.r5.u64 = s + 16, call.r6.u64 = s + 32, call.r7.u64 = 2,
  call.r8.u64 = s + 96;
  const auto t0 = Clock::now();
  CallGuest(call, base, Load32(base, Load32(base, caster)));
  ++g.rays, g.ray_ms += std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
  const bool got = (call.r3.u32 & 0xFF) != 0;
  if (got) {
    *fraction = std::clamp(LoadF(base, s + 32 + 44), 0.0f, 1.0f);
    if (hit)
      for (int i = 0; i < 3; ++i) hit[i] = LoadF(base, s + 32 + 4 * i);
  }
  return got;
}

// Navigation: a grid of 2 m cells over the level, learned by ray tests as the bots need it and shared by all of
// them (no navigation data ships with the game: its AI's pathfinding is gone). A cell holds its ground height, found
// by a ray down near the height of the cell it was reached from (so slopes, steps and decks are followed); it is not
// walkable without ground, or with its ground under the water (the character physics' water height, physics+304).
// A step between neighbours is open when the heights differ by at most kMaxStep and a ray at knee and chest height
// between them hits nothing. A* over it, a budget of new rays per server tick so a long search spreads over ticks.
constexpr float kCell = 2.0f, kMaxStep = 1.4f;
constexpr int kRaysPerTick = 300, kExpandPerSearch = 4000, kScanRaysPerTick = 250;
// The optimization pass (TekRantGaming, 20 Nov 2026: "make sure they don't hammer the system whilst they're in use"):
// the rays' time budgets a server tick (60 a second): the level's scan 0.5 ms while people play (a full scan of Wake
// takes several minutes then, once a map: it is saved), 2 ms on an empty server; the path searches' rays 0.6 ms; and
// at most kSearchesPerTick path searches a tick.
constexpr double kScanMsPlayed = 0.5, kScanMsAlone = 2.0, kPathRayMs = 0.6;
constexpr int kSearchesPerTick = 2;
constexpr int kBackfillSpare = 2;  // slots the bots leave free for joining players (backfill)

// Each cell keeps its own 8 steps (the optimization pass, 20 Nov 2026: the steps' own map held 2.8 million entries
// on Wake, about 100 MB, and its growth stalled the server's tick by up to 250 ms): a bit a direction for open and
// for closed, and for a step a ray found closed (a soldier may have stood there) the time it is tried again from.
struct NavCell {
  float y = 0;
  uint8_t state = 0;  // 0 not known, 1 walkable, 2 not walkable, 3 swimmable (water; y its surface)
  uint8_t open = 0, closed = 0, retry = 0;  // steps by direction (bit d): open, closed, closed by a ray (tried again)
  float retry_at = 0;  // Nav seconds from which its ray closed steps are tried again
};
struct Nav {
  std::unordered_map<uint64_t, NavCell> cells;
  Clock::time_point epoch = Clock::now();
  Clock::time_point ray_deadline{};  // the rays' time budget: none after it this tick
  int rays_left = 0;                            // this tick's budget
  // The level's scan (the user, 18 Nov 2026: "Pretty much all ground is walkable, just feed them the data on objects
  // you can't walk through ... and the water swimmable"): from the spawn points and flags outward over every step the
  // collision allows, a budget of rays a tick, until the whole reachable level is known; kept per map (bots/<map>.grid).
  std::deque<uint64_t> scan;
  std::unordered_set<uint64_t> scanned;
  bool scan_started = false, scan_done = false;
  float scan_min[2] = {1e9f, 1e9f}, scan_max[2] = {-1e9f, -1e9f};  // the area: the spawns' and flags', 120 m round
  Clock::time_point scan_began{};
  int scan_rays_left = 0;
  float water = -1e9f;
  uint64_t rays = 0;
  double ray_ms = 0;
  // Steps a stuck bot could not take (StepKey -> Nav seconds until which they stay shut), out of its own cell as well:
  // a step out of the searching bot's own cell goes by the ground alone (Step), so without this the next search sent
  // the bot the same way into the same wall, every 2 s for the whole round (27 Nov 2026, Guadalcanal: the dearest
  // soldiers in the game's input step, 0.3 to 0.5 ms a tick each, were bots pressed against the Japanese base's walls).
  std::unordered_map<uint64_t, float> stuck;
  // Melee at something low (bots2-0486): squares where a swing cleared the way (a fence broke: knifed first next time,
  // before pushing at it) and squares where two swings did not (never swung at again this level; the plans go round).
  std::unordered_set<uint64_t> breakable, no_break;
  // Melee swings at each square this level, by any bot (bots2-0486, film_mid8: one bot's own count started again
  // whenever it swung 3 m from its last place, so a bot going between two rocks swung at the same one again and again).
  std::unordered_map<uint64_t, int> knife_tries;
} nav;

uint64_t CellKey(int ix, int iz) { return (uint64_t(uint32_t(ix)) << 32) | uint32_t(iz); }
// Wake Island Frozen (docs/CHRISTMAS-FROZEN.md): the level's data in memory is Wake Island's (its title, its learned
// routes, its grid and its mesh) with the lagoon made ground (FreezeLagoon). None of it is ever written back or shared:
// Wake Island's own files must keep the lagoon as water.
bool g_learn_frozen = false;
float NavNow() { return std::chrono::duration<float>(Clock::now() - nav.epoch).count(); }
bool RaysSpent() { return nav.rays_left <= 0 || Clock::now() > nav.ray_deadline || g_path_ray_ms_left <= 0; }
// A step's key (StepKey: the cell's key shifted by 3, the direction in the low 3) back to its cell: x keeps 29 bits.
int StepCellX(uint64_t k) { return int32_t(uint32_t(k >> 35) << 3) >> 3; }
int StepCellZ(uint64_t k) { return int(uint32_t(k >> 3)); }
void SetStep(int ix, int iz, int d, bool open, float retry_at = -1.0f) {
  NavCell& c = nav.cells[CellKey(ix, iz)];
  const uint8_t bit = uint8_t(1 << d);
  if (open) {
    c.open |= bit, c.closed &= uint8_t(~bit), c.retry &= uint8_t(~bit);
  } else {
    c.closed |= bit, c.open &= uint8_t(~bit);
    if (retry_at >= 0) c.retry |= bit, c.retry_at = std::max(c.retry_at, retry_at);
  }
}
int CellOf(float v) { return int(std::floor(v / kCell)); }
float CellCenter(int i) { return (float(i) + 0.5f) * kCell; }
constexpr int kDx[8] = {1, -1, 0, 0, 1, 1, -1, -1}, kDz[8] = {0, 0, 1, -1, 1, -1, 1, -1};
constexpr int kBack[8] = {1, 0, 3, 2, 7, 6, 5, 4};  // the opposite direction

// A ray for the grid (ProbeCell, Step): its time off the path searches' budget (g_path_ray_ms_left).
bool GridRay(PPCContext& ctx, uint8_t* base, uint32_t soldier, const float from[3], const float to[3], float* fraction,
             float hit[3] = nullptr) {
  const double before = g.ray_ms;
  const bool r = Ray(ctx, base, soldier, from, to, fraction, hit);
  g_path_ray_ms_left -= g.ray_ms - before;
  return r;
}

// The cell's ground near the height y_ref: a ray from 1.6 m above (over the highest step, under a shelter's roof:
// from 3 m, run bots_s1e's spawns under a roof found the roof) down to 5 m below. False: out of this tick's budget.
bool ProbeCell(PPCContext& ctx, uint8_t* base, uint32_t soldier, int ix, int iz, float y_ref, NavCell* out) {
  auto it = nav.cells.find(CellKey(ix, iz));
  if (it != nav.cells.end() && it->second.state != 0) {
    *out = it->second;
    return true;
  }
  if (RaysSpent()) return false;
  --nav.rays_left;
  const float cx = CellCenter(ix), cz = CellCenter(iz);
  const float from[3] = {cx, y_ref + 1.6f, cz}, to[3] = {cx, y_ref - 5.0f, cz};
  float frac = 1.0f, hit[3] = {};
  NavCell c;
  if (GridRay(ctx, base, soldier, from, to, &frac, hit) && frac < 1.0f) {
    c.y = from[1] + (to[1] - from[1]) * frac;
    // Headroom: a ray up from the ground; a ceiling under 1.7 m (a wall's top, a table) is no place to stand.
    const float up_from[3] = {cx, c.y + 0.3f, cz}, up_to[3] = {cx, c.y + 1.8f, cz};
    float uf = 1.0f;
    const bool low = GridRay(ctx, base, soldier, up_from, up_to, &uf) && uf < 1.0f;
    c.state = low ? 2 : 1;
    if (c.y < nav.water - 0.9f) c.state = 3, c.y = nav.water - 0.2f;  // under the water: a swimmer's, at its surface
  } else {
    c.state = to[1] < nav.water ? 3 : 2;  // no ground within reach: deep water, or a drop
    if (c.state == 3) c.y = nav.water - 0.2f;
  }
  NavCell& slot = nav.cells[CellKey(ix, iz)];  // (its steps, if any were known, kept)
  slot.y = c.y, slot.state = c.state;
  *out = slot;
  return true;
}

// The water's height: the character physics' +304, which holds it only near the water (0 elsewhere, run bots_learn3:
// "water at 0.0" on Guadalcanal, whose sea is at 173). The highest seen counts; until one is seen, no cell is water
// (a sea's cells have no ground in reach and are not walkable: the scan stops at the shore).
void NoteWater(const uint8_t* base, uint32_t phys) {
  if (!Readable(phys, 0x140)) return;
  const float w = LoadF(base, phys + 304);
  if (std::isfinite(w) && w != 0.0f && w > nav.water) nav.water = w;
}
// A cell a bot swims in: the sea's (state 3), or one walked as ground that is under the water. A swimmer's walk was
// learned as ground (LearnWalk before the water's height was known, and LoadLearned makes every walked cell ground):
// on Wake 1,310 such cells 1.3 m under the surface drew lines of "land" across the lagoon and out from the carriers,
// routes the bots took into the water (TekRantGaming, 26 Nov 2026: "a pool of bots in the middle of the map in the
// water"). Read when used, so it holds whenever the water's height becomes known.
// Each level's water height, as players' games read it from the level's water mesh (shader_prep.cpp), by the map's file
// name (MapFileName); -1e9 for one not known (found when a bot is first near the water, NoteWater).
float KnownWater(const std::string& map) {
  if (map == "Wake_Island") return 215.0f;
  if (map == "Guadalcanal") return 173.0f;
  if (map == "Iwo_Jima") return 5.3f;
  if (map == "Coral_Sea") return 61.5f;
  if (map == "Large_Conquest" || map == "Gilbert_Islands" || map == "Isle_of_Arran") return bf::reborn::large_conquest::kWater;  // ours
  return -1e9f;
}
bool SwimCell(const NavCell& c) { return c.state == 3 || (c.state == 1 && c.y < nav.water - 0.9f); }
// Issue 82: a "walk" at the water's surface (under 3 m over it) over a cell known as water is a soldier standing in a
// boat (a landing craft's standing places leave the soldier in control), not ground: learned as ground, those cells
// drew lines of "shore" out from both carriers (run bot86_3), and ShoreNear let the riders of a stuck boat off there.
bool BoatRiderOverWater(uint8_t water_state, float y) {
  return water_state == 3 && nav.water > -1e8f && y >= nav.water - 0.9f && y < nav.water + 3.0f;
}
// Whether a swimmer could walk out onto land within r metres of `at`: a walkable cell at most 2.5 m over the water (a
// beach, a jetty's foot; not a carrier's deck, 14 m over it). Issue 82 (bots "hanging out in large groups in the water
// on Wake Island"): bots got off boats stuck beside the carriers and swam 300 to 500 m to the island (run bot86_1: 18%
// of their positions swimming, most of it from the carriers). A shore is many such cells: on Wake's shipped grid each
// beach the boats landed on had 198 to 527 within 40 m, beside each carrier 49 to 65 (lines at 215 to 217 m: what
// boats' riders walked on, learned as ground; run bot86_2). True while the water's height is not known (as before).
bool ShoreNear(const float at[3], float r, int cells_needed = 120) {
  if (nav.water < -1e8f) return true;
  const int cx = CellOf(at[0]), cz = CellOf(at[2]), n = int(std::ceil(r / kCell));
  int found = 0;
  for (int dz = -n; dz <= n; ++dz)
    for (int dx = -n; dx <= n; ++dx) {
      if (dx * dx + dz * dz > n * n) continue;
      const auto it = nav.cells.find(CellKey(cx + dx, cz + dz));
      if (it != nav.cells.end() && it->second.state == 1 && it->second.y >= nav.water - 0.9f &&
          it->second.y <= nav.water + 2.5f && ++found >= cells_needed)
        return true;
    }
  return false;
}
// How much more a swum step costs than a walked one: swimming is slow, and a swimmer cannot shoot (TekRantGaming,
// 26 Nov 2026: bots "try to swim over to the other side of the island instead of correctly traveling the island or
// taking a boat"). At 3 the 160 m swim across Wake's lagoon beat its 612 m walk round; at 10 a swim wins only where the
// walk round is ten times longer (a short channel).
float kSwimCost = 10.0f;  // (ours: 30 on Large Conquest, where a bridge or a boat is the way)

// The step from cell a (ground ya) to its neighbour in direction d. 0: out of budget, 1 open, 2 closed.
// The ray test hits soldiers too (its filter keeps out no character: run bots_s1g, every step out of a bot's own cell
// closed), so a step out of the searching bot's own cell (own) goes by the ground alone and is not kept, and a
// closed step is tried again 20 s on (a soldier who stood there has moved).
uint64_t StepKey(int ix, int iz, int d);
int Step(PPCContext& ctx, uint8_t* base, uint32_t soldier, int ix, int iz, float ya, int d, bool own = false) {
  const uint8_t bit = uint8_t(1 << d);
  if (own && !nav.stuck.empty()) {
    const auto s = nav.stuck.find(StepKey(ix, iz, d));
    if (s != nav.stuck.end() && NavNow() < s->second) return 2;
  }
  if (!own) {
    const auto it = nav.cells.find(CellKey(ix, iz));
    if (it != nav.cells.end()) {
      const NavCell& a = it->second;
      if (a.open & bit) return 1;
      if ((a.closed & bit) && (!(a.retry & bit) || NavNow() < a.retry_at)) return 2;
    }
  }
  NavCell b;
  if (!ProbeCell(ctx, base, soldier, ix + kDx[d], iz + kDz[d], ya, &b)) return 0;
  int r = 2;
  const float rise = b.y - ya, limit = d < 4 ? kMaxStep : kMaxStep * 1.3f;
  const bool passable = b.state == 1 || b.state == 3;
  if (own) return passable && std::fabs(rise) <= limit ? 1 : 2;
  bool by_ray = false;
  if (passable && std::fabs(rise) <= limit) {
    if (RaysSpent()) return 0;
    const float ax = CellCenter(ix), az = CellCenter(iz), bx = CellCenter(ix + kDx[d]), bz = CellCenter(iz + kDz[d]);
    // A rise over what a soldier climbs: a slope or a ledge? The ground half way tells (bot_brain.h StepWalkable;
    // bots2-0486: a ray that landed on a sandbag wall's or a fence's top made it a 1.4 m "step", study cause D).
    bool ground_ok = true;
    if (rise > brain::kClimb && b.state == 1) {  // (a climb only: down a ledge is a step)
      --nav.rays_left;
      const float mx = 0.5f * (ax + bx), mz = 0.5f * (az + bz);
      const float top = std::max(ya, b.y) + 1.6f, from[3] = {mx, top, mz}, to[3] = {mx, std::min(ya, b.y) - 2.0f, mz};
      float frac = 1.0f;
      const float ymid = GridRay(ctx, base, soldier, from, to, &frac) && frac < 1.0f ? top + (to[1] - top) * frac : NAN;
      ground_ok = brain::StepWalkable(ya, b.y, ymid, d >= 4);
    }
    if (!ground_ok) {
      r = 2, by_ray = true;  // (a ledge; tried again 20 s on, as a ray's closure: the ray half way may have met a soldier)
    } else {
      --nav.rays_left;
      const float h = std::max(ya, b.y) + 0.9f;  // chest height over the higher end
      const float from[3] = {ax, h, az}, to[3] = {bx, h, bz};
      float frac = 1.0f;
      r = GridRay(ctx, base, soldier, from, to, &frac) && frac < 0.99f ? 2 : 1;
      // And at the knee along the ground (bots2-0486): a fence's lower rail, a low wall or a sandbag row the chest ray
      // passed over (31 of 139 pinned bots on Guadalcanal were held at the waist with nothing at 1.5 m).
      if (r == 1 && std::fabs(rise) <= brain::kClimb && b.state == 1) {
        if (RaysSpent()) return 0;
        --nav.rays_left;
        const float kf[3] = {ax, ya + 0.45f, az}, kt[3] = {bx, b.y + 0.45f, bz};
        float kfrac = 1.0f;
        if (GridRay(ctx, base, soldier, kf, kt, &kfrac) && kfrac < 0.99f) r = 2;
      }
      by_ray = r == 2;
    }
  }
  // Closed by the ground (too steep, no ground, a low roof) for good; closed by a ray (a wall, or a soldier who stood
  // there) tried again 20 s on.
  SetStep(ix, iz, d, r == 1, by_ray ? NavNow() + 20.0f : -1.0f);
  return r;
}

float Dist2D(const float a[3], const float b[3]);
float Rand01();

// What the bots learn from the matches played (the user, 18 Nov 2026: "every time I do a test play against them, we
// updated what they've learned ... making them better after every match"), per map, kept in a file in the server's
// user data (bots/<map>.txt) and added to by every match:
//   - the ground soldiers walked (cells and the steps between them: walkable for sure, whatever the rays say), and how
//     much each step was used (a human's walk counts 1, a bot's 0.5): the routes players take;
//   - where kills were made from and where soldiers died, by side;
//   - where human players waited (stood 3 s and more with an enemy within 60 m): their ambush and watch spots;
//   - the steps human players walked in the minute before they took a flag: the ways in that worked, by flag.
// The bots use it: popular steps and a flag's ways in cost less in their route search, cells where their side died
// cost more; at a flag they hold the spots their side fought and waited from; at rest they watch where the enemy's
// kills came from.
struct Learned {
  std::string map;  // its file's name; empty until a level is known
  std::unordered_map<uint64_t, float> walk_y;     // cell -> the ground's height a soldier walked at
  std::unordered_map<uint64_t, float> step_use;   // step -> how much soldiers used it
  std::unordered_map<uint64_t, float> kills[2];   // by the killer's side (0 US, 1 Japan): cell -> kills made from it
  std::unordered_map<uint64_t, float> deaths[2];  // by the victim's side: cell -> deaths there
  std::unordered_map<uint64_t, float> waits[2];   // by side: cell -> seconds a human waited there near an enemy
  std::map<std::string, std::unordered_map<uint64_t, float>> ways_in;  // flag -> step -> use before a capture
  // The human players' vehicles (the user, 18 Nov 2026: "I'll be using vehicles on them, so that should give them a
  // good stepping stone"), by vehicle and seat ("Sherman|driver", "Sherman|seat1"): the time spent in it, where it went
  // (each cell's height on average, for a plane its flying height) and where it killed from, and how far.
  struct VehicleUse {
    double time = 0, kills = 0, kill_dist = 0;
    std::unordered_map<uint64_t, std::pair<float, float>> cells;  // cell -> (heights' sum, samples)
    std::unordered_map<uint64_t, float> kills_at;
  };
  std::map<std::string, VehicleUse> vehicles;
  bool dirty = false;
  Clock::time_point saved_at{};
} learn;

// The layers (the shared bot data, 26 Nov 2026). `own` is this server's own learning, its file bots/<map>.txt as
// before. `learn`, what the bots use, is own + the shared set (the official servers' merged learning, SharedPick) -
// `sent`, what of own an official server already handed to the shared set (bots/sent/<map>.txt: in the shared set
// already, or soon), so nothing counts twice. Every new thing learned goes into both learn and own (Note).
Learned own, sent;
template <class F>
void Note(F&& f) {
  f(learn), f(own);
  learn.dirty = true;
}

std::string MapFileName(const std::string& map) {
  std::string name;
  for (char c : map) name += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
  return name;
}

std::filesystem::path BotsDir() {
  const std::filesystem::path root = REXCVAR_GET(user_data_root);
  return root.empty() ? std::filesystem::path() : root / "bots";
}

std::filesystem::path LearnedFile() {
  if (BotsDir().empty() || learn.map.empty()) return {};
  return BotsDir() / (MapFileName(learn.map) + ".txt");
}

// The program's own folder (the shipped set is in its data/bots/, as the packages lay it out).
std::filesystem::path ProgramDir() {
#if defined(_WIN32)
  wchar_t p[MAX_PATH * 2] = {};
  const DWORD n = GetModuleFileNameW(nullptr, p, DWORD(std::size(p)));
  return n ? std::filesystem::path(p).parent_path() : std::filesystem::path();
#elif defined(__APPLE__)
  return bf1943::ExecutableDir();  // macOS has no /proc
#else
  std::error_code ec;
  const std::filesystem::path p = std::filesystem::read_symlink("/proc/self/exe", ec);
  return ec ? std::filesystem::path() : p.parent_path();
#endif
}

// A shared set's version: its version.txt's "version <n>" (server/botdata.py writes it last), 0 without one.
int64_t SharedVersion(const std::filesystem::path& dir) {
  std::ifstream f(dir / "version.txt");
  std::string word;
  long long v = 0;
  if (!(f >> word >> v) || word != "version" || v < 0) return 0;
  return v;
}

// The shared set the bots start from: the network's (bots/network/, an official server's host keeps it up to date)
// or the one shipped with the program (data/bots/), the newer; none with bf_bots_shared_data off.
struct SharedPick {
  std::filesystem::path dir;
  int64_t version = 0;
  const char* from = "";
} shared_pick;
SharedPick PickShared() {
  SharedPick best;
  if (!REXCVAR_GET(bf_bots_shared_data)) return best;
  const std::filesystem::path program = ProgramDir();
  const std::pair<std::filesystem::path, const char*> places[] = {
      {BotsDir().empty() ? std::filesystem::path() : BotsDir() / "network", "the official servers' latest"},
      {program.empty() ? std::filesystem::path() : program / "data" / "bots", "shipped with the game"}};
  for (const auto& [dir, from] : places) {
    if (dir.empty()) continue;
    const int64_t v = SharedVersion(dir);
    if (v > best.version) best = SharedPick{dir, v, from};
  }
  return best;
}

int CellX(uint64_t key) { return int(uint32_t(key >> 32)); }
int CellZ(uint64_t key) { return int(uint32_t(key)); }

// Steps' keys hold the cell in their upper bits (the cell key shifted by 3, the direction in the low 3).
uint64_t StepKey(int ix, int iz, int d) { return (CellKey(ix, iz) << 3) ^ uint64_t(d); }

// One store in the files' text form (the header line, then a line per entry; read back by ReadLearned).
// A store laid flat for a save (30 Nov 2026, srv-0486): the save's copy is made on the server's tick, and a copy of
// `own` (on US Central after three days, 520,000 entries on Wake Island) allocated every entry again: 55 to 112 ms of
// the tick every 20 s, a hitch every player on a server with bots felt. Walked into arrays it is a few ms. The file is
// the same (WriteLearned takes either; the order of its lines was the maps' own anyway).
struct FlatLearned {
  using Pairs = std::vector<std::pair<uint64_t, float>>;
  std::string map;
  Pairs walk_y, step_use, kills[2], deaths[2], waits[2];
  std::vector<std::pair<std::string, Pairs>> ways_in;
  struct VehicleUse {
    double time = 0, kills = 0, kill_dist = 0;
    std::vector<std::pair<uint64_t, std::pair<float, float>>> cells;
    Pairs kills_at;
  };
  std::vector<std::pair<std::string, VehicleUse>> vehicles;
};
template <class Map, class Out>
void FlatInto(const Map& m, Out& out) {
  out.reserve(m.size());
  for (const auto& kv : m) out.emplace_back(kv.first, kv.second);
}
// The store's small parts (the flags' ways in, the vehicles: tens of thousands of entries at most).
void FlattenRest(const Learned& l, FlatLearned* f) {
  f->ways_in.clear(), f->vehicles.clear();
  f->ways_in.reserve(l.ways_in.size());
  for (const auto& [flag, steps] : l.ways_in) FlatInto(steps, f->ways_in.emplace_back(flag, FlatLearned::Pairs{}).second);
  f->vehicles.reserve(l.vehicles.size());
  for (const auto& [key, v] : l.vehicles) {
    FlatLearned::VehicleUse& o = f->vehicles.emplace_back(key, FlatLearned::VehicleUse{}).second;
    o.time = v.time, o.kills = v.kills, o.kill_dist = v.kill_dist;
    FlatInto(v.cells, o.cells), FlatInto(v.kills_at, o.kills_at);
  }
}
std::shared_ptr<const FlatLearned> Flatten(const Learned& l) {
  auto f = std::make_shared<FlatLearned>();
  f->map = l.map;
  FlatInto(l.walk_y, f->walk_y), FlatInto(l.step_use, f->step_use);
  for (int s = 0; s < 2; ++s) FlatInto(l.kills[s], f->kills[s]), FlatInto(l.deaths[s], f->deaths[s]), FlatInto(l.waits[s], f->waits[s]);
  FlattenRest(l, f.get());
  return f;
}

template <class L>  // Learned, or FlatLearned
void WriteLearned(std::ostream& f, const L& learn, const std::string& header) {
  f << header << '\n';
  for (const auto& [k, y] : learn.walk_y) f << "c " << CellX(k) << ' ' << CellZ(k) << ' ' << y << '\n';
  for (const auto& [k, w] : learn.step_use)
    f << "s " << CellX(k >> 3) << ' ' << CellZ(k >> 3) << ' ' << (k & 7) << ' ' << w << '\n';
  const char* kinds[3] = {"k", "d", "w"};
  const std::remove_cvref_t<decltype(learn.kills[0])>* maps[3][2] = {
      {&learn.kills[0], &learn.kills[1]}, {&learn.deaths[0], &learn.deaths[1]}, {&learn.waits[0], &learn.waits[1]}};
  for (int kind = 0; kind < 3; ++kind)
    for (int side = 0; side < 2; ++side)
      for (const auto& [k, w] : *maps[kind][side])
        f << kinds[kind] << ' ' << side + 1 << ' ' << CellX(k) << ' ' << CellZ(k) << ' ' << w << '\n';
  for (const auto& [flag, steps] : learn.ways_in)
    for (const auto& [k, w] : steps)
      f << "a " << flag << ' ' << CellX(k >> 3) << ' ' << CellZ(k >> 3) << ' ' << (k & 7) << ' ' << w << '\n';
  for (const auto& [key, v] : learn.vehicles) {
    f << "vt " << key << ' ' << v.time << ' ' << v.kills << ' ' << v.kill_dist << '\n';
    for (const auto& [k, c] : v.cells)
      if (c.second > 0)
        f << "vc " << key << ' ' << CellX(k) << ' ' << CellZ(k) << ' ' << c.first / c.second << ' ' << c.second << '\n';
    for (const auto& [k, w] : v.kills_at) f << "vk " << key << ' ' << CellX(k) << ' ' << CellZ(k) << ' ' << w << '\n';
  }
}

// One store from a file, every value checked (bots-learning.md, 26 Nov 2026: a weight of -1 or less, as a host's edit
// could leave, made the route search's costs -inf or NaN): finite and not negative, cells within 2 million metres,
// names short; anything else is left out. False when there is no such file.
bool ReadLearned(const std::filesystem::path& file, Learned& out) {
  if (file.empty()) return false;
  std::ifstream f(file);
  if (!f) return false;
  const auto fine = [](double v) { return std::isfinite(v) && v >= 0 && v < 1e9; };
  const auto cell_ok = [](int x, int z) { return std::abs(x) <= (1 << 20) && std::abs(z) <= (1 << 20); };
  const auto name_ok = [](const std::string& s) { return !s.empty() && s.size() <= 64; };
  // A step's x as WriteLearned writes it: CellX(key >> 3) keeps 29 bits, so a cell left of 0 comes out as x + 2^29
  // (StepKey of either gives the same key). Back to its own value, for the checks.
  const auto step_x = [](int x) {
    x &= 0x1FFFFFFF;
    return x >= (1 << 28) ? x - (1 << 29) : x;
  };
  std::string line;
  std::getline(f, line);
  size_t lines = 0;
  while (std::getline(f, line) && ++lines <= 8000000) {
    std::istringstream in(line);
    std::string kind;
    in >> kind;
    int x = 0, z = 0, d = 0, side = 0;
    float v = 0;
    if (kind == "c" && (in >> x >> z >> v)) {
      if (cell_ok(x, z) && std::isfinite(v) && std::fabs(v) < 1e5f) out.walk_y[CellKey(x, z)] = v;
    } else if (kind == "s" && (in >> x >> z >> d >> v) && d >= 0 && d < 8) {
      x = step_x(x);
      if (cell_ok(x, z) && fine(v)) out.step_use[StepKey(x, z, d)] = v;
    } else if ((kind == "k" || kind == "d" || kind == "w") && (in >> side >> x >> z >> v) && (side == 1 || side == 2)) {
      auto& m = kind == "k" ? out.kills[side - 1] : kind == "d" ? out.deaths[side - 1] : out.waits[side - 1];
      if (cell_ok(x, z) && fine(v)) m[CellKey(x, z)] = v;
    } else if (kind == "a") {
      std::string flag;
      if (in >> flag >> x >> z >> d >> v && d >= 0 && d < 8 && name_ok(flag) && cell_ok(x = step_x(x), z) && fine(v))
        out.ways_in[flag][StepKey(x, z, d)] = v;
    } else if (kind == "vt" || kind == "vc" || kind == "vk") {
      std::string key;
      double a = 0, b = 0, c = 0;
      if (!(in >> key) || !name_ok(key)) continue;
      if (kind == "vt" && (in >> a >> b >> c) && fine(a) && fine(b) && fine(c)) {
        auto& vu = out.vehicles[key];
        vu.time = a, vu.kills = b, vu.kill_dist = c;
      }
      if (kind == "vc" && (in >> x >> z >> a >> b) && cell_ok(x, z) && std::isfinite(a) && std::fabs(a) < 1e5 &&
          fine(b) && b > 0)
        out.vehicles[key].cells[CellKey(x, z)] = {float(a * b), float(b)};
      if (kind == "vk" && (in >> x >> z >> a) && cell_ok(x, z) && fine(a))
        out.vehicles[key].kills_at[CellKey(x, z)] = float(a);
    }
  }
  return true;
}

// dst += sign * src, entry by entry (the walked ground's heights are not counts: only added where dst has none).
void AddInto(std::unordered_map<uint64_t, float>& dst, const std::unordered_map<uint64_t, float>& src, float sign) {
  for (const auto& [k, w] : src) dst[k] += sign * w;
}
void Combine(Learned& dst, const Learned& src, float sign) {
  if (sign > 0)
    for (const auto& [k, y] : src.walk_y) dst.walk_y.emplace(k, y);
  AddInto(dst.step_use, src.step_use, sign);
  for (int s = 0; s < 2; ++s) {
    AddInto(dst.kills[s], src.kills[s], sign);
    AddInto(dst.deaths[s], src.deaths[s], sign);
    AddInto(dst.waits[s], src.waits[s], sign);
  }
  for (const auto& [flag, steps] : src.ways_in) AddInto(dst.ways_in[flag], steps, sign);
  for (const auto& [key, v] : src.vehicles) {
    auto& d = dst.vehicles[key];
    d.time += sign * v.time, d.kills += sign * v.kills, d.kill_dist += sign * v.kill_dist;
    for (const auto& [k, c] : v.cells) {
      auto& dc = d.cells[k];
      dc.first += sign * c.first, dc.second += sign * c.second;
    }
    AddInto(d.kills_at, v.kills_at, sign);
  }
}

// What is left after a subtraction: nothing below zero (float sums), no empty entries.
void Tidy(Learned& l) {
  const auto tidy = [](std::unordered_map<uint64_t, float>& m) {
    for (auto it = m.begin(); it != m.end();) it = it->second > 1e-4f ? std::next(it) : m.erase(it);
  };
  tidy(l.step_use);
  for (int s = 0; s < 2; ++s) tidy(l.kills[s]), tidy(l.deaths[s]), tidy(l.waits[s]);
  for (auto it = l.ways_in.begin(); it != l.ways_in.end();) {
    tidy(it->second);
    it = it->second.empty() ? l.ways_in.erase(it) : std::next(it);
  }
  for (auto it = l.vehicles.begin(); it != l.vehicles.end();) {
    auto& v = it->second;
    v.time = std::max(0.0, v.time), v.kills = std::max(0.0, v.kills), v.kill_dist = std::max(0.0, v.kill_dist);
    for (auto c = v.cells.begin(); c != v.cells.end();) c = c->second.second > 1e-4f ? std::next(c) : v.cells.erase(c);
    tidy(v.kills_at);
    it = v.time <= 1e-4 && v.cells.empty() && v.kills_at.empty() ? l.vehicles.erase(it) : std::next(it);
  }
}

// What `now` holds beyond `before`: the counts' differences, the walked cells `before` has not.
Learned Delta(const Learned& now, const Learned& before) {
  Learned d = now;
  d.walk_y.clear();
  for (const auto& [k, y] : now.walk_y)
    if (!before.walk_y.count(k)) d.walk_y.emplace(k, y);
  Combine(d, before, -1.0f);
  Tidy(d);
  return d;
}

size_t Entries(const Learned& l) {
  size_t n = l.walk_y.size() + l.step_use.size();
  for (int s = 0; s < 2; ++s) n += l.kills[s].size() + l.deaths[s].size() + l.waits[s].size();
  for (const auto& [f, steps] : l.ways_in) n += steps.size();
  for (const auto& [k, v] : l.vehicles) n += 1 + v.cells.size() + v.kills_at.size();
  return n;
}

void SaveStyle();
// The bots' files are written on a thread of their own (the optimization pass, 20 Nov 2026: a save on the server's
// tick wrote hundreds of thousands of lines and stalled it), one at a time; the tick only takes a copy (of own, this
// server's own learning: the shared set is never written into it).
std::mutex save_mutex;
// A snapshot written to its file on a thread of its own, one at a time.
void WriteLearnedFile(const std::filesystem::path& file, std::shared_ptr<const FlatLearned> snap) {
  std::thread([file, snap] {
    std::lock_guard lock(save_mutex);
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    const std::filesystem::path tmp = file.string() + ".new";
    {
      std::ofstream f(tmp, std::ios::trunc);
      if (!f) return;
      WriteLearned(f, *snap, "BF1943 Reborn bots, what they learned on " + snap->map + " (1)");
    }
    std::filesystem::rename(tmp, file, ec);
  }).detach();
}

// The periodic save spread over ticks (30 Nov 2026, srv-0486): even laid flat in one tick, `own` (523,000 entries on
// Wake Island from US Central) took 25 to 28 ms of a tick every 20 s (45 ms copied whole, 77 to 112 ms on US Central).
// The big maps are walked bucket by bucket, at most kSaveStepMs a tick, and the file is written once all is taken
// (about a dozen ticks). An entry learned meanwhile where the walk has been waits for the next save; a map that grew
// past its buckets meanwhile (rehashed) is walked again from its start. A level change finishes it at once.
constexpr double kSaveStepMs = 1.5;
struct SaveJob {
  std::shared_ptr<FlatLearned> flat;
  std::filesystem::path file;
  int part = 0;  // the map being walked: 0 walk_y, 1 step_use, 2-3 kills, 4-5 deaths, 6-7 waits; 8 done
  size_t bucket = 0, buckets = 0;
  int ticks = 0;
  double work_ms = 0, longest_ms = 0;
  bool active = false;
} save_job;
std::unordered_map<uint64_t, float>& SavePart(Learned& l, int part) {
  return part == 0 ? l.walk_y : part == 1 ? l.step_use : part < 4 ? l.kills[part - 2] : part < 6 ? l.deaths[part - 4] : l.waits[part - 6];
}
FlatLearned::Pairs& FlatPart(FlatLearned& f, int part) {
  return part == 0 ? f.walk_y : part == 1 ? f.step_use : part < 4 ? f.kills[part - 2] : part < 6 ? f.deaths[part - 4] : f.waits[part - 6];
}
double MsSince(Clock::time_point t0) { return std::chrono::duration<double, std::milli>(Clock::now() - t0).count(); }

// The save's work for this tick (all of it with `whole`); true once the file is on its way.
bool SaveStep(bool whole) {
  SaveJob& j = save_job;
  if (!j.active) return false;
  const auto t0 = Clock::now();
  bool walked = true;
  while (walked && j.part < 8) {
    auto& m = SavePart(own, j.part);
    auto& out = FlatPart(*j.flat, j.part);
    if (j.bucket == 0 || m.bucket_count() != j.buckets) {  // its start, or it rehashed: from its start
      out.clear(), out.reserve(m.size());
      j.bucket = 0, j.buckets = m.bucket_count();
    }
    while (j.bucket < j.buckets) {
      for (auto it = m.cbegin(j.bucket); it != m.cend(j.bucket); ++it) out.emplace_back(it->first, it->second);
      if ((++j.bucket & 255) == 0 && !whole && MsSince(t0) >= kSaveStepMs) {
        walked = false;
        break;
      }
    }
    if (walked) ++j.part, j.bucket = 0;
  }
  if (walked) FlattenRest(own, j.flat.get());
  const double ms = MsSince(t0);
  j.work_ms += ms, j.longest_ms = std::max(j.longest_ms, ms), ++j.ticks;
  if (!walked) return false;
  j.active = false;
#if defined(BF_DEV_TOOLS)
  static const bool save_check = std::getenv("BF_DEV_SAVE_CHECK") != nullptr;
  if (save_check)
    REXLOG_INFO("BF bots: save of {} ({} entries) over {} ticks: {:.2f} ms of work, {:.2f} ms the most in one tick{}",
                j.flat->map, j.flat->walk_y.size() + j.flat->step_use.size(), j.ticks, j.work_ms, j.longest_ms,
                whole ? " (finished at once)" : "");
#endif
  WriteLearnedFile(j.file, j.flat);
  return true;
}

// A periodic save begins (nothing taken yet; the ticks after it walk the store).
void StartSave() {
  if (save_job.active) return;
  if (g_learn_frozen) {  // (Wake Island Frozen: nothing written back)
    learn.dirty = false, learn.saved_at = Clock::now();
    return;
  }
  const std::filesystem::path file = LearnedFile();
  if (file.empty()) return;
  own.map = learn.map;
  save_job = SaveJob{};
  save_job.flat = std::make_shared<FlatLearned>();
  save_job.flat->map = own.map;
  save_job.file = file;
  save_job.active = true;
  learn.dirty = false, learn.saved_at = Clock::now();
#if defined(BF_DEV_TOOLS)
  // BF_DEV_SAVE_CHECK=1 (developer builds): each save's ticks and work in the log; the first also takes the old copy
  // (a whole Learned, timed) and writes it beside as <file>.oldway, for comparing the two files.
  static const bool save_check = std::getenv("BF_DEV_SAVE_CHECK") != nullptr;
  static bool old_written = false;
  if (save_check && !old_written) {
    old_written = true;
    const auto t0 = Clock::now();
    auto old = std::make_shared<Learned>(own);
    REXLOG_INFO("BF bots: the old whole copy of {} ({} entries) took {:.2f} ms", own.map, Entries(own), MsSince(t0));
    std::thread([file, old] {
      std::lock_guard lock(save_mutex);
      std::ofstream f(file.string() + ".oldway", std::ios::trunc);
      WriteLearned(f, *old, "BF1943 Reborn bots, what they learned on " + old->map + " (1)");
    }).detach();
  }
#endif
  SaveStyle();
}

// A save now, whole (a level change: `own` is about to be replaced); a periodic one under way is finished first.
void SaveLearned() {
  SaveStep(true);
  StartSave();
  SaveStep(true);
}

// A file written whole (beside, then renamed over the old: a reader never sees half of it).
void WriteWhole(const std::filesystem::path& file, const std::string& text) {
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  const std::filesystem::path tmp = file.string() + ".new";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return;
    f << text;
  }
  std::filesystem::rename(tmp, file, ec);
}

// "BGR3" from 0.4.8.6 (bots2-0486): steps tested for ledges (the ground half way) and at the knee as well as the chest.
// "BGR2" (0.4.8.1 to 0.4.8.5): its cells are good, its steps came from one chest-high ray (a fence's or a sandbag
// wall's top made a 1.4 m "step", study bot-research-0486 cause D): its cells are kept, its steps tested again.
// "BGR1" (0.4.8): its servers kept the last level's water height over a level change; until 0.4.8.6 every one but Wake
// Island's was left out and the level mapped again from nothing (the shipped Guadalcanal and Iwo Jima grids were
// refused on every server, study cause F). Now its land cells are kept (not its "water": 6,000 of the shipped
// Guadalcanal grid's 18,495 cells at 214.8 m on a map whose sea is at 173 m) and its steps tested again.
constexpr uint32_t kGridMagic = 0x42475233, kGridMagicV2 = 0x42475232, kGridMagicOld = 0x42475231;

// An official server's level grid for the shared set (a scan finished here, not yet handed): a copy into the outbox,
// once per grid (bots/sent/<map>.grid.txt keeps the size handed).
void ShareGrid(const std::string& map) {
  if (!REXCVAR_GET(bf_bots_share) || BotsDir().empty() || map.empty() || g_learn_frozen) return;
  const std::string name = MapFileName(map);
  const std::filesystem::path grid = BotsDir() / (name + ".grid"), marker = BotsDir() / "sent" / (name + ".grid.txt");
  std::thread([grid, marker, name] {
    std::lock_guard lock(save_mutex);
    std::error_code ec;
    const auto size = std::filesystem::file_size(grid, ec);
    if (ec || size < 16) return;
    uint32_t head[2] = {};
    {
      std::ifstream g(grid, std::ios::binary);
      if (!g.read(reinterpret_cast<char*>(head), 8) || head[0] != kGridMagic || head[1] != 1) return;  // finished, 0.4.8.1's only
    }
    std::string handed;
    {
      std::ifstream m(marker);
      std::getline(m, handed);
    }
    if (handed == std::to_string(size)) return;
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch()).count();
    const std::filesystem::path out = grid.parent_path() / "outbox" / (name + "." + std::to_string(ms) + ".grid");
    std::filesystem::create_directories(out.parent_path(), ec);
    std::filesystem::copy_file(grid, out.string() + ".new", std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) return;
    std::filesystem::rename(out.string() + ".new", out, ec);
    if (!ec) WriteWhole(marker, std::to_string(size) + "\n");
  }).detach();
}

// A grid file read (the server optimisation run of 14 Dec 2026: read whole and parsed from memory; seven stream reads a
// cell were most of the grid's time on the tick). Its records sorted by cell (a cell's record found again by LoadGrid's
// replay below); an older file's water cells of another level's height left out.
struct GridRec {
  uint64_t k;
  float y;
  uint8_t state, open, closed;
};
struct GridPart {
  bool ok = false, cells_only = false;
  uint32_t done = 0;
  uint64_t count = 0, dropped = 0;
  std::vector<GridRec> recs;
};
GridPart ParseGrid(const std::string& bytes) {
  GridPart g;
  if (bytes.size() < 16) return g;
  const char* at = bytes.data();
  const char* const end = at + bytes.size();
  uint32_t magic = 0;
  std::memcpy(&magic, at, 4), std::memcpy(&g.done, at + 4, 4), std::memcpy(&g.count, at + 8, 8);
  at += 16;
  if ((magic != kGridMagic && magic != kGridMagicV2 && magic != kGridMagicOld) || g.count > 20000000) return g;
  // An older grid: its cells (ground heights) only, its steps tested again by the scan (not "the whole level" yet).
  g.cells_only = magic != kGridMagic;
  const bool old_water = magic == kGridMagicOld;
  g.recs.reserve(size_t(std::min<uint64_t>(g.count, uint64_t(end - at) / 15)));
  for (uint64_t i = 0; i < g.count && end - at >= 15; ++i, at += 15) {
    int32_t x = 0, z = 0;
    GridRec r{};
    std::memcpy(&x, at, 4), std::memcpy(&z, at + 4, 4), std::memcpy(&r.y, at + 8, 4);
    std::memcpy(&r.state, at + 12, 1), std::memcpy(&r.open, at + 13, 1), std::memcpy(&r.closed, at + 14, 1);
    r.k = CellKey(x, z);
    if (old_water && r.state == 3) {  // (another level's water height: not this level's sea; found again)
      ++g.dropped;
      continue;
    }
    g.recs.push_back(r);
  }
  std::sort(g.recs.begin(), g.recs.end(), [](const GridRec& a, const GridRec& b) { return a.k < b.k; });
  g.ok = true;
  return g;
}
// One grid record onto its cell (`water`: the level's water height, nav.water's value).
void ApplyGridRec(NavCell& have, std::unordered_set<uint64_t>& scanned, const GridRec& r, bool cells_only, float water) {
  const bool boat_rider = r.state == 3 && water > -1e8f && have.y >= water - 0.9f && have.y < water + 3.0f;  // BoatRiderOverWater
  if (have.state == 0) have.y = r.y, have.state = r.state;  // what was walked (already in) stands over the scan's
  else if (have.state == 1 && boat_rider) have.y = r.y, have.state = 3;  // (a boat's rider)
  if (cells_only) return;  // (not marked scanned: the scan tests its steps again)
  scanned.insert(r.k);
  have.open |= r.open;
  have.closed |= uint8_t(r.closed & ~have.open);
}
void LogGrid(const GridPart& g, const char* what) {
  REXLOG_INFO("BF bots: the level's grid loaded ({}): {} cells{}{}", what, g.count - g.dropped,
              g.cells_only ? " (an older grid: its ground kept, its steps tested again"
                           : g.done != 0 ? " (the whole level" : " (a scan in part",
              g.dropped ? fmt::format("; {} water cells of another level's water height left out)", g.dropped)
                        : std::string(")"));
}
// A map's learning made ready from its files (no state of the bots touched: on the level scan's thread, or on the tick
// when its files were not read ahead). own: this server's own file; sent: what of own went to the shared set (official
// servers), never more than own holds (a file of own deleted); learn: own + the shared set - sent.
struct MergedLearned {
  Learned learn, own, sent;
  bool have_own = false, have_shared = false;
  size_t shared_entries = 0;
};
MergedLearned MergeLearned(const std::string& map, Learned own, bool have_own, Learned sent, bool have_sent,
                           const Learned& shared, bool have_shared) {
  MergedLearned m;
  m.have_own = have_own, m.have_shared = have_shared;
  own.map = map, sent.map = map;
  if (have_sent) {
    const Learned beyond = Delta(own, sent);
    Learned capped = own;
    Combine(capped, beyond, -1.0f);
    for (const auto& [k, y] : beyond.walk_y) capped.walk_y.erase(k);
    Tidy(capped);
    capped.map = map;
    sent = std::move(capped);
  }
  m.learn = own;
  m.learn.map = map;
  if (have_shared) {
    Combine(m.learn, shared, 1.0f);
    Combine(m.learn, sent, -1.0f);
    Tidy(m.learn);
    m.shared_entries = Entries(shared);
  }
  m.own = std::move(own), m.sent = std::move(sent);
  return m;
}

#include <bf/reborn/game/bots_sea.inc>  // ours: Large Conquest
// The next level's bot files, read and made ready ahead on the level scan's thread (the server optimisation run of 14 Dec
// 2026: read, parsed and merged on the tick, the learned stores and grids held the server's tick at each level change,
// on the EU test server 2251 ms at Wake Island's). The tick then only takes them (LoadLearned, LoadGrid).
struct LevelFiles {
  std::string map;  // the map they were read for (the load takes them only for the same map)
  SharedPick pick;
  MergedLearned merged;
  std::string grid_own, grid_shared;  // the grid files' bytes (empty: none)
  // The grid made ready (PreGrid): the learned cells and steps, then the grid files, as LoadLearned and LoadGrid
  // would put them into an empty grid, for the level's water height `water`; LoadGrid takes it in place of both.
  struct PreGrid {
    bool ok = false, scan_done = false, used_shared = false;
    float water = -1e9f;
    std::unordered_map<uint64_t, NavCell> cells;
    std::unordered_set<uint64_t> scanned;
    GridPart own, shared;
  } pre;
  // The navigation mesh (LoadNavMesh's places, read here): the one to use, its file, and those refused (file, why).
  bool mesh_looked = false;
  std::shared_ptr<botnav::ReadMesh> mesh;
  std::string mesh_file;
  std::vector<std::pair<std::string, std::string>> mesh_refused;
  std::shared_ptr<sea::Chart> chart;  // ours: Large Conquest
  double ms = 0;
};
std::vector<std::filesystem::path> NavMeshPlaces(const std::string& map, const std::filesystem::path& bots_dir);
std::string ReadAll(const std::filesystem::path& file) {
  std::string out;
  if (file.empty()) return out;
  std::ifstream f(file, std::ios::binary);
  if (!f) return out;
  std::error_code ec;
  const auto size = std::filesystem::file_size(file, ec);
  if (ec || size > (512u << 20)) return out;
  out.resize(size_t(size));
  if (!f.read(out.data(), std::streamsize(out.size()))) out.resize(size_t(f.gcount()));
  return out;
}
std::shared_ptr<LevelFiles> ReadLevelFiles(const std::string& map, const std::filesystem::path& bots_dir) {
  const auto t0 = Clock::now();
  auto f = std::make_shared<LevelFiles>();
  f->map = map;
  const std::string name = MapFileName(map);
  f->pick = PickShared();
  Learned own, sent, shared;
  bool have_own = false, have_sent = false, have_shared = false;
  if (!bots_dir.empty()) {
    have_own = ReadLearned(bots_dir / (name + ".txt"), own);
    have_sent = ReadLearned(bots_dir / "sent" / (name + ".txt"), sent);
    f->grid_own = ReadAll(bots_dir / (name + ".grid"));
  }
  // Ours: Large Conquest has the walking map first, and the three islands' shared files after it.
  const bool large = sea::Is(map);
  const auto read_mesh = [&] {
    if (!REXCVAR_GET(bf_bots_navmesh)) return;
    for (const auto& file : NavMeshPlaces(map, bots_dir)) {
      if (file.empty() || !std::filesystem::exists(file)) continue;
      std::string why;
      if ((f->mesh = botnav::Read(file.string(), &why))) {
        f->mesh_file = file.string();
        break;
      }
      f->mesh_refused.push_back({file.string(), why});
    }
  };
  if (large) {
    read_mesh();
    if (f->mesh) f->chart = sea::MakeChart(*f->mesh, map);
    f->grid_own.clear();
    if (!f->pick.dir.empty()) have_shared = sea::JoinLearned(map, f->pick.dir, f->chart.get(), shared);
  } else if (!f->pick.dir.empty()) {
    have_shared = ReadLearned(f->pick.dir / (name + ".txt"), shared);
    f->grid_shared = ReadAll(f->pick.dir / (name + ".grid"));
  }
  f->merged = MergeLearned(map, std::move(own), have_own, std::move(sent), have_sent, shared, have_shared);
  // The grid made ready (LevelFiles::PreGrid): what LoadLearned's cells and steps and LoadGrid's files would make of an
  // empty grid. The water height the load will have: nav.water is reset at the level change and set to the level's
  // known height just before the loads (BotsTickImpl); LoadGrid checks it is the same.
  {
    auto& pg = f->pre;
    pg.water = KnownWater(name);
    const Learned& l = f->merged.learn;
    pg.cells.reserve(l.walk_y.size() + f->grid_own.size() / 15 + f->grid_shared.size() / 15);
    for (const auto& [k, y] : l.walk_y) {
      NavCell& c = pg.cells[k];
      c.y = y, c.state = 1;
    }
    for (const auto& [k, w] : l.step_use) {  // SetStep(StepCellX(k), StepCellZ(k), k & 7, true)
      NavCell& c = pg.cells[CellKey(StepCellX(k), StepCellZ(k))];
      const uint8_t bit = uint8_t(1 << int(k & 7));
      c.open |= bit, c.closed &= uint8_t(~bit), c.retry &= uint8_t(~bit);
    }
    pg.own = ParseGrid(f->grid_own);
    if (pg.own.ok) {
      for (const GridRec& r : pg.own.recs) ApplyGridRec(pg.cells[r.k], pg.scanned, r, pg.own.cells_only, pg.water);
      if (!pg.own.cells_only) pg.scan_done = pg.own.done != 0;
    }
    if (!pg.scan_done && !f->pick.dir.empty()) {
      pg.used_shared = true;
      pg.shared = large ? sea::JoinGrids(map, f->pick.dir, f->chart.get()) : ParseGrid(f->grid_shared);
      if (pg.shared.ok) {
        for (const GridRec& r : pg.shared.recs) ApplyGridRec(pg.cells[r.k], pg.scanned, r, pg.shared.cells_only, pg.water);
        if (!pg.shared.cells_only) pg.scan_done = pg.scan_done || pg.shared.done != 0;
      }
    }
    std::string().swap(f->grid_own), std::string().swap(f->grid_shared);  // (parsed: the bytes not needed)
    pg.ok = true;
  }
  if (!large) read_mesh();
  f->mesh_looked = true;
  f->ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
  return f;
}

// What earlier matches learned on this map: this server's own, the shared set over it (less what of own is in it
// already), into the store, and the walked ground into the grid. `files`: read ahead for this map (else read here).
void LoadLearned(const std::string& map, LevelFiles* files) {
  SaveStep(true);  // a save under way finishes with the store it began on
  // The old map's stores freed on a thread of their own (the server optimisation run of 14 Dec 2026: hundreds of
  // thousands of entries on Wake Island, about 10 ms of the tick).
  {
    auto old = std::make_shared<std::array<Learned, 3>>();
    (*old)[0] = std::move(learn), (*old)[1] = std::move(own), (*old)[2] = std::move(sent);
    std::thread([old]() mutable { old.reset(); }).detach();
  }
  learn = Learned{}, own = Learned{}, sent = Learned{};
  learn.map = own.map = sent.map = map;
  const std::string name = MapFileName(map);
  if (files && files->map != map) files = nullptr;
  MergedLearned m;
  if (files) {
    shared_pick = files->pick;
    m = std::move(files->merged);
  } else {
    shared_pick = PickShared();
    Learned o, s, sh;
    const bool ho = ReadLearned(LearnedFile(), o);
    const bool hs = !BotsDir().empty() && ReadLearned(BotsDir() / "sent" / (name + ".txt"), s);
    const bool hsh = !shared_pick.dir.empty() && ReadLearned(shared_pick.dir / (name + ".txt"), sh);
    m = MergeLearned(map, std::move(o), ho, std::move(s), hs, sh, hsh);
  }
  learn = std::move(m.learn), own = std::move(m.own), sent = std::move(m.sent);
  learn.saved_at = Clock::now();
  if (!m.have_own)
    REXLOG_INFO("BF bots: nothing learned on {} yet ({})", map, LearnedFile().string());
  if (m.have_shared) {
    REXLOG_INFO("BF bots: the shared bot data {} ({}) on {}: {} entries (this server's own: {}, of it handed already: {})",
                shared_pick.version, shared_pick.from, map, m.shared_entries, Entries(own), Entries(sent));
  } else if (!shared_pick.dir.empty()) {
    REXLOG_INFO("BF bots: the shared bot data {} ({}) has nothing on {}", shared_pick.version, shared_pick.from, map);
  }
  if (!(files && files->pre.ok && files->pre.water == nav.water)) {  // (else the grid made ready has them: LoadGrid)
    nav.cells.reserve(nav.cells.size() + learn.walk_y.size());
    for (const auto& [k, y] : learn.walk_y) {
      NavCell& c = nav.cells[k];
      c.y = y, c.state = 1;
    }
    for (const auto& [k, w] : learn.step_use) SetStep(StepCellX(k), StepCellZ(k), int(k & 7), true);
  }
  float kills = 0, deaths = 0;
  for (int s = 0; s < 2; ++s) {
    for (const auto& [k, w] : learn.kills[s]) kills += w;
    for (const auto& [k, w] : learn.deaths[s]) deaths += w;
  }
  for (const auto& [key, vu] : learn.vehicles)
    REXLOG_INFO("BF bots: learned on {}: {} used {:.0f} s by the players, {} cells, {:.0f} kills at {:.0f} m", map, key,
                vu.time, vu.cells.size(), vu.kills, vu.kills > 0 ? vu.kill_dist / vu.kills : 0.0);
  REXLOG_INFO("BF bots: learned on {} so far: {} cells walked, {} steps, {:.0f} kills and {:.0f} deaths placed, {} wait "
              "spots, ways into {} flags",
              map, learn.walk_y.size(), learn.step_use.size(), kills, deaths,
              learn.waits[0].size() + learn.waits[1].size(), learn.ways_in.size());
  ShareGrid(map);
}

float Learnt(const std::unordered_map<uint64_t, float>& m, uint64_t key) {
  const auto it = m.find(key);
  return it == m.end() ? 0.0f : it->second;
}

// A soldier walked from a to b (weight 1 a human, 0.5 a bot): the cells and steps crossed, walkable for sure.
void LearnWalk(const float a[3], const float b[3], float weight, std::deque<std::pair<Clock::time_point, uint64_t>>* trail) {
  const float dist = Dist2D(a, b);
  int px = CellOf(a[0]), pz = CellOf(a[2]);
  const int n = int(dist / 0.7f) + 1;
  const auto now = Clock::now();
  for (int k = 1; k <= n; ++k) {
    const float t = float(k) / float(n);
    const float x = a[0] + (b[0] - a[0]) * t, y = a[1] + (b[1] - a[1]) * t, z = a[2] + (b[2] - a[2]) * t;
    const int cx = CellOf(x), cz = CellOf(z);
    const uint64_t cell = CellKey(cx, cz);
    NavCell& c = nav.cells[cell];
    if (BoatRiderOverWater(c.state, y)) {  // standing in a boat: nothing walked
      px = cx, pz = cz;
      continue;
    }
    if (y < nav.water - 0.9f) {
      if (c.state != 3) c.y = nav.water - 0.2f, c.state = 3;
    } else if (c.state != 1) {
      c.y = y, c.state = 1;
    }
    if (!own.walk_y.count(cell)) own.walk_y[cell] = y, learn.dirty = true;  // (own: this server's file, Note)
    if (!learn.walk_y.count(cell)) learn.walk_y[cell] = y;
    if (cx == px && cz == pz) continue;
    for (int d = 0; d < 8; ++d) {
      if (kDx[d] != cx - px || kDz[d] != cz - pz) continue;
      const uint64_t there = StepKey(px, pz, d);
      SetStep(px, pz, d, true), SetStep(cx, cz, kBack[d], true);
      Note([&](Learned& l) { l.step_use[there] += weight; });
      if (trail) trail->push_back({now, there});
    }
    px = cx, pz = cz;
  }
}

// A step's cost factor from what was learned: soldiers' routes cheaper (down to about 0.6), a flag's ways in cheaper
// still for a bot going there, cells where the bot's side died dearer.
struct Recent {
  float weight = 0;
  Clock::time_point at{};
};
float RecentDeaths(int side, uint64_t cell);
const std::unordered_map<uint64_t, Recent>& RecentFire(int side);
float RecentWeight(const std::unordered_map<uint64_t, Recent>& m, uint64_t cell);
float LearnedCost(uint64_t step, uint64_t cell, int side, const std::unordered_map<uint64_t, float>* ways) {
  float f = 1.0f / (1.0f + 0.12f * std::log2(1.0f + Learnt(learn.step_use, step)));
  if (ways) f *= 1.0f / (1.0f + 0.25f * std::log2(1.0f + Learnt(*ways, step)));
  if (side == 1 || side == 2) {
    f *= 1.0f + 0.35f * std::log2(1.0f + Learnt(learn.deaths[side - 1], cell));
    f *= 1.0f + 0.8f * RecentDeaths(side, cell);  // where its side died in the last minutes (this match)
  }
  return f;
}

// A spot near a flag its side fought or waited from (weighted by how much), or false when none is known.
bool LearnedSpot(const float flag[3], int side, float radius, float out[3]) {
  if (side != 1 && side != 2) return false;
  std::vector<std::pair<uint64_t, float>> spots;
  float total = 0;
  for (const auto* m : {&learn.kills[side - 1], &learn.waits[side - 1]})
    for (const auto& [k, w] : *m) {
      const float c[3] = {CellCenter(CellX(k)), 0, CellCenter(CellZ(k))};
      if (Dist2D(c, flag) > radius || w < 0.5f) continue;
      spots.push_back({k, w}), total += w;
    }
  if (spots.empty()) return false;
  float r = Rand01() * total;
  for (const auto& [k, w] : spots) {
    if ((r -= w) > 0) continue;
    out[0] = CellCenter(CellX(k)), out[2] = CellCenter(CellZ(k));
    const auto y = learn.walk_y.find(k);
    out[1] = y != learn.walk_y.end() ? y->second : flag[1];
    return true;
  }
  return false;
}

// Where the enemy's kills came from near a place (weighted pick): where a bot at rest there keeps watch.
bool LearnedThreat(const float at[3], int side, float radius, float out[3]) {
  if (side != 1 && side != 2) return false;
  const auto& m = learn.kills[2 - side];  // the other side's
  std::vector<std::pair<uint64_t, float>> spots;
  float total = 0;
  std::unordered_map<uint64_t, float> all(m.begin(), m.end());
  for (const auto& [k, r] : RecentFire(3 - side)) all[k] += 5.0f * RecentWeight(RecentFire(3 - side), k);
  for (const auto& [k, w] : all) {
    const float c[3] = {CellCenter(CellX(k)), 0, CellCenter(CellZ(k))};
    const float d = Dist2D(c, at);
    if (d > radius || d < 8.0f) continue;
    spots.push_back({k, w}), total += w;
  }
  if (spots.empty()) return false;
  float r = Rand01() * total;
  for (const auto& [k, w] : spots) {
    if ((r -= w) > 0) continue;
    out[0] = CellCenter(CellX(k)), out[1] = at[1], out[2] = CellCenter(CellZ(k));
    return true;
  }
  return false;
}

// The human players' style (the user, 18 Nov 2026: "We still need my play data so they learn from a player, and adapt
// that playstyle into the next match"; "Could bots learn on-the-fly live in a match?"): measured from every human's
// input and events while it plays, kept in the server's user data (bots/style.txt, all maps) and blended into the
// match as it is played. Older matches count less (their sums scaled by 0.7 at each load). The bots take it with a
// variety of their own (Bot::jitter), so they play the way the humans do without all playing alike.
struct Style {
  double time = 0;                      // seconds on foot, measured
  double sprint = 0, still = 0;         // seconds sprinting (faster than 5.5 m/s), standing still
  double fire = 0, ads = 0;             // seconds firing; of them, seconds aiming down the sights (LT, concept 11)
  double bursts = 0, burst_time = 0;    // bursts of fire and their total length
  double kills = 0, kill_dist = 0;      // kills and their total distance
  double flank_kills = 0;               // kills from the victim's side or back (more than 100 degrees off its facing)
  double attack = 0, defend = 0;        // seconds near a flag the side does not hold / holds
  double kit[3] = {0, 0, 0};            // spawns with each kit (the level's order: Support, Assault, Specialist)
} style_long, style_match;
// The shared set's style (the official servers' players, merged: SharedPick's style.txt), over this server's own;
// style_handed: what of this match's style an official server handed to the shared set already.
Style style_net, style_handed;

// A measure from all three: this server's long term, this match, the shared set.
double StyleSum(double Style::*f) { return style_long.*f + style_match.*f + style_net.*f; }

// A trait from the long term and this match together, with a prior (what a player does before anything is known)
// worth `prior_weight` of the measure's own unit.
double StyleRatio(double Style::*num, double Style::*den, double prior, double prior_weight) {
  const double n = StyleSum(num), d = StyleSum(den);
  return (n + prior * prior_weight) / (d + prior_weight);
}
double SprintShare() { return StyleRatio(&Style::sprint, &Style::time, 0.45, 120); }
double StillShare() { return StyleRatio(&Style::still, &Style::time, 0.2, 120); }
double AdsShare() { return StyleRatio(&Style::ads, &Style::fire, 0.5, 20); }
double BurstLength() { return StyleRatio(&Style::burst_time, &Style::bursts, 0.4, 10); }
double KillDistance() { return StyleRatio(&Style::kill_dist, &Style::kills, 35.0, 3); }
double FlankShare() { return StyleRatio(&Style::flank_kills, &Style::kills, 0.2, 5); }
double AttackShare() {
  const double a = StyleSum(&Style::attack), d = StyleSum(&Style::defend);
  return (a + 0.65 * 120) / (a + d + 120);
}

std::filesystem::path StyleFile() {
  const std::filesystem::path root = REXCVAR_GET(user_data_root);
  return root.empty() ? std::filesystem::path() : root / "bots" / "style.txt";
}

// The fields by name, for the file.
const std::pair<const char*, double Style::*> kStyleFields[] = {
    {"time", &Style::time},     {"sprint", &Style::sprint},       {"still", &Style::still},
    {"fire", &Style::fire},     {"ads", &Style::ads},             {"bursts", &Style::bursts},
    {"burst_time", &Style::burst_time}, {"kills", &Style::kills}, {"kill_dist", &Style::kill_dist},
    {"flank_kills", &Style::flank_kills}, {"attack", &Style::attack}, {"defend", &Style::defend}};

void SaveStyle() {
  const std::filesystem::path file = StyleFile();
  if (file.empty() || style_match.time < 5 || g_learn_frozen) return;
  std::ostringstream f;
  f << "BF1943 Reborn bots, the human players' style (1)\n";
  for (const auto& [name, field] : kStyleFields) f << name << ' ' << style_long.*field + style_match.*field << '\n';
  for (int k = 0; k < 3; ++k) f << "kit" << k << ' ' << style_long.kit[k] + style_match.kit[k] << '\n';
  bf::reborn::tick_files::write_text(file, f.str());
}

// A style file's fields into s, each times `scale`; false without the file. Values checked: finite, not negative.
bool ReadStyle(const std::filesystem::path& file, Style& s, double scale) {
  if (file.empty()) return false;
  std::ifstream f(file);
  if (!f) return false;
  std::string line;
  std::getline(f, line);
  while (std::getline(f, line)) {
    std::istringstream in(line);
    std::string name;
    double v = 0;
    if (!(in >> name >> v) || !std::isfinite(v) || v < 0 || v > 1e12) continue;
    v *= scale;
    for (const auto& [n, field] : kStyleFields)
      if (name == n) s.*field = v;
    for (int k = 0; k < 3; ++k)
      if (name == "kit" + std::to_string(k)) s.kit[k] = v;
  }
  return true;
}

void LoadStyle() {
  style_long = Style{}, style_match = Style{}, style_net = Style{}, style_handed = Style{};
  // The shared set's (SharedPick, chosen as the level's learning loaded): as merged, its own fading done there.
  if (!shared_pick.dir.empty() && ReadStyle(shared_pick.dir / "style.txt", style_net, 1.0))
    REXLOG_INFO("BF bots: the shared bot data's style: {:.0f} min of the official servers' players", style_net.time / 60);
  bf::reborn::tick_files::finish(StyleFile());  // what the level before left, SaveStyle
  const bool mine = ReadStyle(StyleFile(), style_long, 0.7);  // an older match counts less
  if (!mine && style_net.time <= 0) return;
  REXLOG_INFO("BF bots: the players' style so far ({:.0f} min measured): sprint {:.0f}%, still {:.0f}%, sights {:.0f}% of "
              "fire, bursts {:.2f} s, kills at {:.0f} m, {:.0f}% from the side or back, attacking {:.0f}% of the time",
              (style_long.time + style_net.time) / 60, SprintShare() * 100, StillShare() * 100, AdsShare() * 100,
              BurstLength(), KillDistance(), FlankShare() * 100, AttackShare() * 100);
}

// The hand-off to the shared set (official servers, bf_bots_share; the server manager sets it). Every
// bf_bots_share_minutes and at each level change: what this server learned on the map since the last hand-off
// (own - sent) into bots/outbox/<map>.<ms>.txt, and this match's style since the last one into
// bots/outbox/style.<ms>.txt; the host (server/gmhost.py) sends them to the main backend and deletes them. Only once
// bf_bots_share_min_players different human players have played the map since the last hand-off: a hand-off is never
// one player's routes (the privacy page). Their names are counted here in memory only (hashes), never written.
Clock::time_point shared_at{};
std::map<std::string, std::unordered_set<size_t>> share_players;  // map -> the humans who played it since a hand-off
std::set<std::pair<std::string, uint32_t>> share_noted;           // (map, player) counted already (each looked up once)
void NoteSharePlayer(const uint8_t* base, uint32_t player) {
  if (!REXCVAR_GET(bf_bots_share) || learn.map.empty() || !share_noted.insert({learn.map, player}).second) return;
  const std::string name = PlayerName(base, player);
  if (!name.empty()) share_players[learn.map].insert(std::hash<std::string>{}(name));
}

void ShareLearned(const std::string& why) {
  shared_at = Clock::now();
  if (!REXCVAR_GET(bf_bots_share) || learn.map.empty() || BotsDir().empty() || g_learn_frozen) return;
  auto& players = share_players[learn.map];
  const int need = std::max(0, REXCVAR_GET(bf_bots_share_min_players));
  if (int(players.size()) < need) {
    if (REXCVAR_GET(bf_bots_log_detail))
      REXLOG_INFO("BF bots: nothing handed to the shared set yet ({}): {} of {} players on {}", why, players.size(), need,
                  learn.map);
    return;
  }
  own.map = learn.map;
  auto delta = std::make_shared<Learned>(Delta(own, sent));
  Style sd;
  for (const auto& [n, field] : kStyleFields) sd.*field = std::max(0.0, style_match.*field - style_handed.*field);
  for (int k = 0; k < 3; ++k) sd.kit[k] = std::max(0.0, style_match.kit[k] - style_handed.kit[k]);
  const size_t entries = Entries(*delta);
  if (entries == 0 && sd.time < 1) return;
  players.clear();
  share_noted.clear();
  sent = own;
  style_handed = style_match;
  auto snap_sent = Flatten(sent);
  const std::string name = MapFileName(learn.map), map = learn.map;
  const std::filesystem::path dir = BotsDir();
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::system_clock::now().time_since_epoch()).count();
  std::thread([=] {
    std::lock_guard lock(save_mutex);
    if (Entries(*delta)) {
      std::ostringstream text;
      WriteLearned(text, *delta, "BF1943 Reborn bots, what they learned on " + map + " (1)");
      WriteWhole(dir / "outbox" / (name + "." + std::to_string(ms) + ".txt"), text.str());
    }
    if (sd.time >= 1) {
      std::ostringstream text;
      text << "BF1943 Reborn bots, the human players' style (1)\n";
      for (const auto& [n, field] : kStyleFields) text << n << ' ' << sd.*field << '\n';
      for (int k = 0; k < 3; ++k) text << "kit" << k << ' ' << sd.kit[k] << '\n';
      WriteWhole(dir / "outbox" / ("style." + std::to_string(ms) + ".txt"), text.str());
    }
    // What is handed now counts as sent: the next shared set holds it (bots/sent/, read at the next level load).
    std::ostringstream text;
    WriteLearned(text, *snap_sent, "BF1943 Reborn bots, handed to the shared set on " + map + " (1)");
    WriteWhole(dir / "sent" / (name + ".txt"), text.str());
  }).detach();
  REXLOG_INFO("BF bots: handed to the shared set ({}): {} entries learned on {}, {:.0f} s of the players' style", why,
              entries, map, sd.time);
}

// The match's own memory (on the fly): deaths and the enemy's firing spots of the last minutes, fading with a time of
// 120 s. A bot's routes keep away from where its side died lately; at a flag it watches where it was shot from.
std::unordered_map<uint64_t, Recent> recent_deaths[2], recent_fire[2];  // by the victim's side / the killer's side
float RecentWeight(const std::unordered_map<uint64_t, Recent>& m, uint64_t cell);
const std::unordered_map<uint64_t, Recent>& RecentFire(int side) { return recent_fire[std::clamp(side, 1, 2) - 1]; }
float RecentDeaths(int side, uint64_t cell) { return side == 1 || side == 2 ? RecentWeight(recent_deaths[side - 1], cell) : 0.0f; }
float RecentWeight(const std::unordered_map<uint64_t, Recent>& m, uint64_t cell) {
  const auto it = m.find(cell);
  if (it == m.end()) return 0;
  return it->second.weight * float(std::exp(-std::chrono::duration<double>(Clock::now() - it->second.at).count() / 120.0));
}
void NoteRecent(std::unordered_map<uint64_t, Recent>& m, uint64_t cell, float w) {
  // The cell and its eight neighbours: a death marks the ground about it.
  for (int d = -1; d < 8; ++d) {
    const uint64_t k = d < 0 ? cell : CellKey(CellX(cell) + kDx[d], CellZ(cell) + kDz[d]);
    const float before = RecentWeight(m, k);
    Recent& r = m[k];
    r.weight = before + (d < 0 ? w : w * 0.5f);
    r.at = Clock::now();
  }
}

// The level's grid, as scanned, in a binary file beside what was learned (bots/<map>.grid): its cells, each with its
// ground, its state and its steps (8 bits open, 8 bits closed), and whether the scan was finished.
std::filesystem::path GridFile() {
  std::filesystem::path f = LearnedFile();
  if (!f.empty()) f.replace_extension(".grid");
  return f;
}

void SaveGrid() {
  const std::filesystem::path file = GridFile();
  if (file.empty() || g_learn_frozen) return;
  struct Row {
    int32_t x, z;
    float y;
    uint8_t state, open, closed;
  };
  auto rows = std::make_shared<std::vector<Row>>();
  rows->reserve(nav.cells.size());
  for (const auto& [k, c] : nav.cells)
    if (c.state != 0) rows->push_back(Row{CellX(k), CellZ(k), c.y, c.state, c.open, uint8_t(c.closed & ~c.open)});
  const uint32_t done = nav.scan_done ? 1u : 0u;
  std::thread([file, rows, done] {
    std::lock_guard lock(save_mutex);
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    const std::filesystem::path tmp = file.string() + ".new";
    {
      std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
      if (!f) return;
      const uint32_t magic = kGridMagic;
      const uint64_t count = rows->size();
      f.write(reinterpret_cast<const char*>(&magic), 4);
      f.write(reinterpret_cast<const char*>(&done), 4);
      f.write(reinterpret_cast<const char*>(&count), 8);
      std::vector<char> out;
      out.reserve(rows->size() * 15);
      auto put = [&](const void* v, size_t n) { out.insert(out.end(), static_cast<const char*>(v), static_cast<const char*>(v) + n); };
      for (const Row& r : *rows) put(&r.x, 4), put(&r.z, 4), put(&r.y, 4), put(&r.state, 1), put(&r.open, 1), put(&r.closed, 1);
      f.write(out.data(), std::streamsize(out.size()));
    }
    std::filesystem::rename(tmp, file, ec);
  }).detach();
}

bool LoadGridBytes(const std::string& bytes, const char* what) {
  const GridPart g = ParseGrid(bytes);
  if (!g.ok) return false;
  nav.cells.reserve(nav.cells.size() + g.recs.size());
  for (const GridRec& r : g.recs) ApplyGridRec(nav.cells[r.k], nav.scanned, r, g.cells_only, nav.water);
  if (!g.cells_only) nav.scan_done = nav.scan_done || g.done != 0;
  LogGrid(g, what);
  return true;
}

bool LoadGridFile(const std::filesystem::path& file, const char* what) { return LoadGridBytes(ReadAll(file), what); }

// This server's own grid; when it has none, or only a scan in part, the shared set's finished one (the official
// servers mapped the level already: no scan of its own needed here). `files`: read ahead for this map (else read here).
void LoadGrid(LevelFiles* files) {
  if (files && files->map != learn.map) files = nullptr;
  if (files && files->pre.ok && files->pre.water == nav.water) {
    // The grid made ready on the level scan's thread in place of the grid; the cells walked on the tick since the level
    // change (players walking at the level's start) put back as the loads would have left them: the learned over them,
    // then the grid files' records under them.
    auto& pg = files->pre;
#if defined(BF_DEV_TOOLS)
    // BF_DEV_PREGRID_CHECK=1 (developer builds): the grid also made the old way (the walked cells, the learned over them,
    // the files' records under them, in the loads' order) and compared cell by cell with the one made ready. Walked
    // cells made up first (every 500th cell of the grid made ready, a little off, and 100 new ones), so the putting
    // back is tested without players walking at the level's start.
    static const bool pregrid_check = std::getenv("BF_DEV_PREGRID_CHECK") != nullptr;
    if (pregrid_check) {
      size_t i = 0;
      for (const auto& [k, c] : pg.cells)
        if (++i % 500 == 0) {
          NavCell& w = nav.cells[k];
          w.y = c.y + 0.3f, w.state = uint8_t(1 + i % 3), w.open = uint8_t(i * 37), w.closed = uint8_t(~(i * 37));
        }
      for (int n = 0; n < 100; ++n) nav.cells[CellKey(5000 + n, -5000 - n)] = NavCell{float(n), 1, 0x0F, 0xF0, 0, 0};
    }
#endif
    std::unordered_map<uint64_t, NavCell> walked = std::move(nav.cells);
    std::unordered_set<uint64_t> walked_scanned = std::move(nav.scanned);
#if defined(BF_DEV_TOOLS)
    std::unordered_map<uint64_t, NavCell> ref;
    std::unordered_set<uint64_t> ref_scanned;
    bool ref_done = nav.scan_done;
    if (pregrid_check) {
      ref = walked, ref_scanned = walked_scanned;
      for (const auto& [k, y] : learn.walk_y) {
        NavCell& c = ref[k];
        c.y = y, c.state = 1;
      }
      for (const auto& [k, w] : learn.step_use) {
        NavCell& c = ref[CellKey(StepCellX(k), StepCellZ(k))];
        const uint8_t bit = uint8_t(1 << int(k & 7));
        c.open |= bit, c.closed &= uint8_t(~bit), c.retry &= uint8_t(~bit);
      }
      if (pg.own.ok) {
        for (const GridRec& r : pg.own.recs) ApplyGridRec(ref[r.k], ref_scanned, r, pg.own.cells_only, nav.water);
        if (!pg.own.cells_only) ref_done = ref_done || pg.own.done != 0;
      }
      if (!ref_done && !shared_pick.dir.empty() && pg.shared.ok) {
        for (const GridRec& r : pg.shared.recs) ApplyGridRec(ref[r.k], ref_scanned, r, pg.shared.cells_only, nav.water);
        if (!pg.shared.cells_only) ref_done = ref_done || pg.shared.done != 0;
      }
    }
#endif
    nav.cells = std::move(pg.cells);
    nav.scanned = std::move(pg.scanned);
    nav.scan_done = nav.scan_done || pg.scan_done;
    const auto rec = [](const GridPart& g, uint64_t k) -> const GridRec* {
      const auto it = std::lower_bound(g.recs.begin(), g.recs.end(), k, [](const GridRec& r, uint64_t key) { return r.k < key; });
      return it != g.recs.end() && it->k == k ? &*it : nullptr;
    };
    for (const auto& [k, e] : walked) {
      NavCell c = e;
      if (const auto it = learn.walk_y.find(k); it != learn.walk_y.end()) c.y = it->second, c.state = 1;
      for (int d = 0; d < 8; ++d)
        if (learn.step_use.count(StepKey(CellX(k), CellZ(k), d))) {
          const uint8_t bit = uint8_t(1 << d);
          c.open |= bit, c.closed &= uint8_t(~bit), c.retry &= uint8_t(~bit);
        }
      if (pg.own.ok)
        if (const GridRec* r = rec(pg.own, k)) ApplyGridRec(c, nav.scanned, *r, pg.own.cells_only, nav.water);
      if (pg.used_shared && pg.shared.ok)
        if (const GridRec* r = rec(pg.shared, k)) ApplyGridRec(c, nav.scanned, *r, pg.shared.cells_only, nav.water);
      nav.cells[k] = c;
    }
    for (const uint64_t k : walked_scanned) nav.scanned.insert(k);
    if (pg.own.ok) LogGrid(pg.own, "this server's own");
    if (pg.used_shared && pg.shared.ok) LogGrid(pg.shared, shared_pick.from);
    if (!walked.empty())
      REXLOG_INFO("BF bots: the grid made ready ahead; {} cells walked since the level change put back", walked.size());
#if defined(BF_DEV_TOOLS)
    if (pregrid_check) {
      size_t differ = 0;
      for (const auto& [k, c] : ref) {
        const auto it = nav.cells.find(k);
        if (it == nav.cells.end() || it->second.y != c.y || it->second.state != c.state || it->second.open != c.open ||
            it->second.closed != c.closed || it->second.retry != c.retry || it->second.retry_at != c.retry_at)
          ++differ;
      }
      REXLOG_INFO("BF dev: the grid made ready against the old way: {} and {} cells, {} differ; scanned {} and {}{}; "
                  "whole level {} and {} ({} walked cells put back)",
                  nav.cells.size(), ref.size(), differ, nav.scanned.size(), ref_scanned.size(),
                  nav.scanned == ref_scanned ? " (the same)" : " (NOT the same)", nav.scan_done, ref_done, walked.size());
    }
#endif
    pg.own = GridPart{}, pg.shared = GridPart{};
    return;
  }
  if (files) LoadGridBytes(files->grid_own, "this server's own");
  else LoadGridFile(GridFile(), "this server's own");
  if (!nav.scan_done && !shared_pick.dir.empty() && !learn.map.empty()) {
    if (files) LoadGridBytes(files->grid_shared, shared_pick.from);
    else LoadGridFile(shared_pick.dir / (MapFileName(learn.map) + ".grid"), shared_pick.from);
  }
}

// Starts the scan from these places (each a cell and its ground's height).
void ScanFrom(const float at[3]) {
  nav.scan_min[0] = std::min(nav.scan_min[0], at[0] - 120.0f), nav.scan_max[0] = std::max(nav.scan_max[0], at[0] + 120.0f);
  nav.scan_min[1] = std::min(nav.scan_min[1], at[2] - 120.0f), nav.scan_max[1] = std::max(nav.scan_max[1], at[2] + 120.0f);
  const int x = CellOf(at[0]), z = CellOf(at[2]);
  const uint64_t k = CellKey(x, z);
  NavCell& c = nav.cells[k];
  if (c.state == 0) c.y = at[1], c.state = 1;
  if (nav.scanned.insert(k).second) nav.scan.push_back(k);
}

// One tick of the scan: cells taken from its queue, their 8 steps found (rays within its own budget), the new cells
// reached queued. False when there was nothing to do.
bool ScanTick(PPCContext& ctx, uint8_t* base, uint32_t soldier, double budget_ms) {
  if (nav.scan_done || nav.scan.empty() || !soldier) return false;
  nav.scan_rays_left = kScanRaysPerTick;
  // Its own time budget (the optimization pass: with players on the server a little each tick, alone more).
  const auto keep_deadline = nav.ray_deadline;
  const double keep_ray_ms = g_path_ray_ms_left;  // (the scan's rays go by its own deadline, not the searches' time)
  g_path_ray_ms_left = 1e9;
  nav.ray_deadline = Clock::now() + std::chrono::microseconds(int64_t(budget_ms * 1000));
  while (!nav.scan.empty() && Clock::now() <= nav.ray_deadline) {
    const uint64_t k = nav.scan.front();
    const auto c = nav.cells.find(k);
    if (c == nav.cells.end() || (c->second.state != 1 && c->second.state != 3)) {
      nav.scan.pop_front();
      continue;
    }
    const float cy = c->second.y;  // (Step may add cells and move the map's entries)
    // Step() spends the path budget: the scan lends it its own for the call.
    const int keep = nav.rays_left;
    nav.rays_left = nav.scan_rays_left;
    bool starved = false;
    for (int d = 0; d < 8; ++d) {
      const int st = Step(ctx, base, soldier, CellX(k), CellZ(k), cy, d);
      if (st == 0) {
        starved = true;
        break;
      }
      const uint64_t nk = CellKey(CellX(k) + kDx[d], CellZ(k) + kDz[d]);
      const float nx = CellCenter(CellX(nk)), nz = CellCenter(CellZ(nk));
      const bool inside = nx >= nav.scan_min[0] && nx <= nav.scan_max[0] && nz >= nav.scan_min[1] && nz <= nav.scan_max[1];
      if (st == 1 && inside && nav.scanned.insert(nk).second) nav.scan.push_back(nk);
    }
    nav.scan_rays_left = nav.rays_left;
    nav.rays_left = keep;
    if (starved) break;  // this cell again next tick, its steps found so far kept
    nav.scan.pop_front();
  }
  nav.ray_deadline = keep_deadline;
  g_path_ray_ms_left = keep_ray_ms;
  if (nav.scan.empty()) {
    nav.scan_done = true;
    REXLOG_INFO("BF bots: the level is mapped: {} cells in {:.0f} s", nav.cells.size(),
                std::chrono::duration<double>(Clock::now() - nav.scan_began).count());
    SaveGrid();
  }
  return true;
}

// Wake Island Frozen: the lagoon's ice walked as ground. The grid's cells whose middle is on the ice made ground at the
// ice's top (Wake Island's grid has them as water, and its scan is done: they would not be looked at again), the ones
// it lacks added; the mesh's water polygons there made ground (bot_nav.h WaterToGround).
void FreezeLagoon() {
  using namespace bf1943::frozen;
  size_t made = 0, added = 0;
  for (auto& [k, c] : nav.cells) {
    const int ix = int32_t(uint32_t(k >> 32)), iz = int32_t(uint32_t(k));
    if (!IceAt(CellCenter(ix), CellCenter(iz))) continue;
    if (c.state != 1 || std::fabs(c.y - kIceTop) > 0.05f) c.state = 1, c.y = kIceTop, ++made;
  }
  const double f = (kSide - 1) / kSpan;
  for (const auto& run : kIceRuns) {
    const float z = float(kMin + run[0] / f);
    for (int c = run[1]; c <= run[2]; ++c) {
      const float x = float(kMin + c / f);
      const int ix = CellOf(x), iz = CellOf(z);
      if (!IceAt(CellCenter(ix), CellCenter(iz))) continue;
      auto [it, fresh] = nav.cells.try_emplace(CellKey(ix, iz));
      if (fresh) it->second.state = 1, it->second.y = kIceTop, ++added;
    }
  }
  const int polys = botnav::WaterToGround([](float x, float z) { return IceAt(x, z); });
  REXLOG_INFO("BF bots: Wake Island Frozen: the lagoon is ground: {} grid cells made ground, {} added, {} mesh polygons; "
              "nothing learned here is kept",
              made, added, polys);
}

// ---- The navigation mesh (bots2-0486; bot_nav.h) ------------------------------------------------------------------
// The level's mesh, looked for at each level load: this server's own (bots/navmesh/<map>.nav, a developer build's), else
// the one shipped with the program (data/bots/navmesh/<map>.nav). Without one (or with bf_bots_navmesh off) every
// route is the grid's, as before.
std::vector<std::filesystem::path> NavMeshPlaces(const std::string& map, const std::filesystem::path& bots_dir) {
  const std::filesystem::path program = ProgramDir();
  std::vector<std::filesystem::path> places;
  // (Ours: Rush builds on the islands, and has a mesh of its own where one was made: "<map>_Rush.nav". The builder leaves it alone.)
  for (const char* tail : {"_Rush.nav", ".nav"}) {
    if (tail[0] == '_' && !bf::reborn::rush::on()) continue;
    const std::string name = MapFileName(map) + tail;
    places.push_back(bots_dir.empty() ? std::filesystem::path() : bots_dir / "navmesh" / name);
    places.push_back(program.empty() ? std::filesystem::path() : program / "data" / "bots" / "navmesh" / name);
  }
  return places;
}
// `files`: read ahead for this map (its mesh read on the level scan's thread, put in use here), else read here.
void LoadNavMesh(const std::string& map, LevelFiles* files) {
  botnav::FenceCost(fresh::On(fresh::kWalk) ? 40.0f : 4.0f);
  if (files && (files->map != map || !files->mesh_looked)) files = nullptr;
  if (files) {
    if (map.empty() || !REXCVAR_GET(bf_bots_navmesh)) {
      botnav::Unload();
      return;
    }
    for (const auto& [file, why] : files->mesh_refused)
      REXLOG_WARN("BF bots: the navigation mesh {} not used: {}", file, why);
    if (files->mesh) {
      botnav::Use(files->mesh);
      files->mesh.reset();
      REXLOG_INFO("BF bots: the navigation mesh loaded from {} ({}): routes on foot over it", files->mesh_file,
                  botnav::Describe());
      return;
    }
    botnav::Unload();
    REXLOG_INFO("BF bots: no navigation mesh for {}: routes over the grid", map);
    return;
  }
  botnav::Unload();
  if (map.empty() || !REXCVAR_GET(bf_bots_navmesh)) return;
  for (const auto& file : NavMeshPlaces(map, BotsDir())) {
    if (file.empty() || !std::filesystem::exists(file)) continue;
    std::string why;
    if (botnav::Load(file.string(), &why)) {
      REXLOG_INFO("BF bots: the navigation mesh loaded from {} ({}): routes on foot over it", file.string(),
                  botnav::Describe());
      return;
    }
    REXLOG_WARN("BF bots: the navigation mesh {} not used: {}", file.string(), why);
  }
  REXLOG_INFO("BF bots: no navigation mesh for {}: routes over the grid", map);
}

#if defined(BF_DEV_TOOLS)
// Making a level's mesh (developer builds: BF_BOT_NAVBUILD=1 on a server with one bot). Every 0.2 m column of the play
// area (the spawns' and flags' 120 m round, as the grid's scan) is sampled with the game's own ray test, a tile (25.6 m
// and its border) at a time, and the tile's columns go to Recast (botnav::Builder):
//   - down: a ray from over the level to its floor, then from under each surface found a short one on (6 m: the floor
//     under a roof, the ground under a deck), up to six surfaces: solid spans 0.3 m deep under each;
//   - across: from each floor with room over it, rays to the next column along x and along z at the knee (0.45 m) and
//     the waist (1.05 m), four columns at once first and column by column only where those hit (most of a level is
//     open): something across a column that no ray from above found the top of is thin (a fence, a rail, a thin wall).
//     Blocked at 1.75 m too: a wall (solid to 2.5 m). Lower: a fence's area (kAreaFence: routes cross it at a cost,
//     the bot swings its melee first);
//   - water: a column whose ground lies over 0.9 m under the level's water is swum (kAreaWater at the surface);
//   - vehicles and soldiers: the one bot (the ray's own soldier) is left out, and a hit within a vehicle's reach of a
//     vehicle standing there (its spawn) is looked through, as vehicles move: 7.5 m for a plane, 6.5 m for a boat, 4 m
//     for a tank, 3 m for a jeep. Fixed guns (HMG, Bofors) never move: they stay solid. (2 Dec 2026: every vehicle had
//     5 m, guns too, so a gun nest's sandbags and any wall beside a parked vehicle were left out of the mesh.)
// Its rays' time a tick: BF_BOT_NAVBUILD_MS (default 40). The mesh goes to bots/navmesh/<map>.nav in the user data;
// with BF_BOT_NAVBUILD_EXIT=1 the program ends when it is saved. Bots stand still meanwhile.
struct NavBuild {
  bool active = false, done = false, failed = false;
  botnav::Builder builder;
  botnav::Config cfg;
  int stride = 1;  // ours
  std::vector<int> only;  // ours: the numbers of the tiles to make (BF_BOT_NAVBUILD_TILES), empty: all
  int tile = 0, phase = 0, col = 0;  // phase 0: down rays, 1: across rays, 2: the tile to Recast
  float x0 = 0, z0 = 0;
  int w = 0, h = 0;
  float ytop = 0, ybot = 0, water = -1e9f;
  std::vector<std::vector<float>> surf;  // each column's surfaces, the highest first
  // Each column's thin obstacles: a floor's height, the highest blocked height over it, and which of the three rays met it (1 knee,
  // 2 waist, 4 head: the head alone is a door's lintel). (Ours: by floor. Before, one for the
  // column, put on its lowest surface: a wall whose foot reaches below the ground stood under the ground, and of a house's two
  // floors one had walls.)
  std::vector<std::vector<std::array<float, 3>>> obst;
  std::vector<std::array<float, 4>> vehicles;  // x, y, z, reach
  Clock::time_point began{};
  uint64_t rays = 0;
  int tiles_with_ground = 0;
} navbuild;

bool IsPlane(const std::string& name);  // (below)
bool NavBuildWanted() {
  static const bool on = [] {
    const char* v = std::getenv("BF_BOT_NAVBUILD");
    return v && *v == '1';
  }();
  return on;
}
bool NavBuildActive() { return NavBuildWanted() && !navbuild.done; }

bool NavRay(PPCContext& ctx, uint8_t* base, uint32_t soldier, const float a[3], const float b[3], float hit[3]) {
  float f = 1.0f;
  ++navbuild.rays;
  if (!Ray(ctx, base, soldier, a, b, &f, hit) || f >= 0.999f) return false;
  return true;
}
bool NearVehicle(const float p[3]) {
  for (const auto& v : navbuild.vehicles) {
    const float dx = p[0] - v[0], dz = p[2] - v[2];
    if (dx * dx + dz * dz < v[3] * v[3] && p[1] > v[1] - 2.0f && p[1] < v[1] + 6.0f) return true;
  }
  return false;
}

// Column (x, z)'s surfaces, the highest first.
void NavSampleDown(PPCContext& ctx, uint8_t* base, uint32_t soldier, float x, float z, std::vector<float>& out) {
  out.clear();
  float from[3] = {x, navbuild.ytop, z}, to[3] = {x, navbuild.ybot, z}, hit[3];
  // (Ours: 14, it was 6. The roof and the upper floor of a house on Guadalcanal are six, and its doorway below had no ground.)
  for (int n = 0; n < 28 && out.size() < 14; ++n) {
    if (!NavRay(ctx, base, soldier, from, to, hit)) break;
    if (NearVehicle(hit)) {  // (looked through)
      from[1] = hit[1] - 0.05f;
      continue;
    }
    out.push_back(hit[1]);
    from[1] = hit[1] - 0.05f;
    // (Ours: 20 m, it was 6, then 16: the lighthouse's gallery on Iwo Jima hangs 17 m over the way to its door. The airfield's hangar on Iwo Jima is higher: its hall had no floor on the map but for a strip by the wall.)
    to[1] = std::max(navbuild.ybot, hit[1] - 20.0f);  // the next surface within 20 m under it, if any
    if (from[1] <= to[1]) break;
  }
}

// The floor of column c nearest to height y (its surfaces with 1 m of room over them), or NAN.
float NavFloorNear(int c, float y) {
  const auto& s = navbuild.surf[size_t(c)];
  float best = NAN, bd = 1e9f;
  for (size_t k = 0; k < s.size(); ++k) {
    const float room = k == 0 ? 1e9f : s[k - 1] - s[k];
    if (room < 1.0f) continue;
    const float d = std::fabs(s[k] - y);
    if (d < bd) bd = d, best = s[k];
  }
  return bd < 0.8f ? best : NAN;
}

// A ray across from column a to column b at `rise` over a's floor fa: where it hits something that is not the ground of
// the column it is in (that column's floor under the hit, more than 0.1 m below it), that column's thin obstacle.
void NavAcross(PPCContext& ctx, uint8_t* base, uint32_t soldier, int a, int b, float fa, float rise) {
  const float fb = NavFloorNear(b, fa);
  const float yb = std::isfinite(fb) ? fb : fa;
  const int ax = a % navbuild.w, az = a / navbuild.w, bx = b % navbuild.w, bz = b / navbuild.w;
  const float from[3] = {navbuild.x0 + float(ax) * navbuild.cfg.cs, fa + rise, navbuild.z0 + float(az) * navbuild.cfg.cs};
  const float to[3] = {navbuild.x0 + float(bx) * navbuild.cfg.cs, yb + rise, navbuild.z0 + float(bz) * navbuild.cfg.cs};
  float hit[3];
  if (!NavRay(ctx, base, soldier, from, to, hit) || NearVehicle(hit)) return;
  const int cx = std::clamp(int(std::lround((hit[0] - navbuild.x0) / navbuild.cfg.cs)), 0, navbuild.w - 1);
  const int cz = std::clamp(int(std::lround((hit[2] - navbuild.z0) / navbuild.cfg.cs)), 0, navbuild.h - 1);
  const int c = cz * navbuild.w + cx;
  const float fc = NavFloorNear(c, hit[1] - rise);
  const float floor_c = std::isfinite(fc) ? fc : std::min(fa, yb);
  if (hit[1] - floor_c > 0.1f) {
    auto& all = navbuild.obst[size_t(c)];
    const auto it = std::find_if(all.begin(), all.end(), [&](const auto& o) { return std::fabs(o[0] - floor_c) < 0.3f; });
    const int met = rise > 1.5f ? 4 : rise > 0.8f ? 2 : 1;
    if (it == all.end()) all.push_back({floor_c, hit[1] - floor_c, float(met)});
    else (*it)[1] = std::max((*it)[1], hit[1] - floor_c), (*it)[2] = float(int((*it)[2]) | met);
  }
}

// The across rays from column c (to +x and +z), the coarse four-column ray first.
void NavSampleAcross(PPCContext& ctx, uint8_t* base, uint32_t soldier, int c) {
  const int cx = c % navbuild.w, cz = c / navbuild.w;
  const auto& s = navbuild.surf[size_t(c)];
  for (size_t k = 0; k < s.size(); ++k) {
    const float room = k == 0 ? 1e9f : s[k - 1] - s[k];
    if (room < 1.2f) continue;
    const float fa = s[k];
    if (fa < navbuild.water - 0.9f) continue;  // (under water: swum, nothing to walk into)
    for (int dir = 0; dir < 2; ++dir) {
      // Only from every fourth column along the ray's way: one ray over four columns, column by column where it hits.
      if ((dir == 0 ? cx : cz) % 4 != 0) continue;
      const int steps = std::min(4, (dir == 0 ? navbuild.w - 1 - cx : navbuild.h - 1 - cz));
      if (steps <= 0) continue;
      const int far_c = dir == 0 ? c + steps : c + steps * navbuild.w;
      for (float rise : {0.45f, 1.05f, 1.75f}) {  // (ours: 1.75 m, which the note above speaks of, was never tried: no thin wall was a wall)
        const float fb = NavFloorNear(far_c, fa);
        const float yb = std::isfinite(fb) ? fb : fa;
        const float from[3] = {navbuild.x0 + float(cx) * navbuild.cfg.cs, fa + rise, navbuild.z0 + float(cz) * navbuild.cfg.cs};
        const float to[3] = {navbuild.x0 + float(far_c % navbuild.w) * navbuild.cfg.cs, yb + rise,
                             navbuild.z0 + float(far_c / navbuild.w) * navbuild.cfg.cs};
        float hit[3];
        if (!NavRay(ctx, base, soldier, from, to, hit) || NearVehicle(hit)) continue;
        // Something on the way: column by column.
        int prev = c;
        float fprev = fa;
        for (int k2 = 1; k2 <= steps; ++k2) {
          const int nx = dir == 0 ? c + k2 : c + k2 * navbuild.w;
          NavAcross(ctx, base, soldier, prev, nx, fprev, rise);
          const float fn = NavFloorNear(nx, fprev);
          if (!std::isfinite(fn)) break;
          prev = nx, fprev = fn;
        }
      }
    }
  }
}

// The tile's columns as spans for Recast.
std::vector<botnav::Column> NavTileColumns() {
  std::vector<botnav::Column> cols(navbuild.surf.size());
  // Ours: BF_BOT_NAVBUILD_HOLES=x,y,z,r;...: places soldiers fall through although a ray meets something there (a ladder's hatch).
  static const std::vector<std::array<float, 4>> holes = [] {
    std::vector<std::array<float, 4>> all;
    const char* v = std::getenv("BF_BOT_NAVBUILD_HOLES");
    std::array<float, 4> h;
    for (int n = 0; v && std::sscanf(v, "%f,%f,%f,%f%n", &h[0], &h[1], &h[2], &h[3], &n) == 4; v += *v == ';') all.push_back(h), v += n, n = 0;
    return all;
  }();
  // Ours: BF_BOT_NAVBUILD_STEPS=x,y,z,x,y,z;...: a step that is too high to walk up and low enough to jump (0.55 to 1 m), from before it to
  // on top of it. The map leads over it as over a slope a metre wide, and the bots of Rush jump where they meet the real step (Jumps).
  static const std::vector<std::array<float, 6>> steps = [] {
    std::vector<std::array<float, 6>> all;
    const char* v = std::getenv("BF_BOT_NAVBUILD_STEPS");
    std::array<float, 6> s;
    for (int n = 0; v && std::sscanf(v, "%f,%f,%f,%f,%f,%f%n", &s[0], &s[1], &s[2], &s[3], &s[4], &s[5], &n) == 6; v += *v == ';') all.push_back(s), v += n, n = 0;
    return all;
  }();
  // Ours: BF_BOT_NAVBUILD_STAIRS=x,y,z,x,y,z,w;...: a flight of stairs w metres wide, from the middle of its foot to the middle of its head. Feet
  // walk up a slope over the steps, the rays meet the steps' body below it, and between a wall and an open edge the map had no room
  // for a soldier. Here the flight is that slope, a little wider than it is, and the floors over and under it stay as they are.
  static const std::vector<std::array<float, 7>> stairs = [] {
    std::vector<std::array<float, 7>> all;
    const char* v = std::getenv("BF_BOT_NAVBUILD_STAIRS");
    std::array<float, 7> s;
    for (int n = 0; v && std::sscanf(v, "%f,%f,%f,%f,%f,%f,%f%n", &s[0], &s[1], &s[2], &s[3], &s[4], &s[5], &s[6], &n) == 7; v += *v == ';') all.push_back(s), v += n, n = 0;
    return all;
  }();
  const auto flights = [&](size_t c, std::vector<float>* s, std::vector<std::array<float, 3>>* obst) {
    for (const std::array<float, 7>& f : stairs) {
      const float x = navbuild.x0 + float(int(c) % navbuild.w) * navbuild.cfg.cs - f[0], z = navbuild.z0 + float(int(c) / navbuild.w) * navbuild.cfg.cs - f[2];
      const float dx = f[3] - f[0], dz = f[5] - f[2], len = std::hypot(dx, dz), along = (x * dx + z * dz) / len;
      if (along < 0 || along > len || std::fabs(x * dz - z * dx) / len > f[6] / 2 + 0.3f) continue;
      const float y = f[1] + (f[4] - f[1]) * along / len;
      std::erase_if(*s, [&](float h) { return h > y - 0.5f && h < y + 0.3f; });
      std::erase_if(*obst, [&](const std::array<float, 3>& o) { return std::fabs(o[0] - y) < 0.5f; });
      s->insert(std::find_if(s->begin(), s->end(), [&](float h) { return h < y; }), y);
    }
  };
  const auto over_step = [&](size_t c) {  // the slope's height in this column, or nothing
    for (const std::array<float, 6>& s : steps) {
      const float x = navbuild.x0 + float(int(c) % navbuild.w) * navbuild.cfg.cs - s[0], z = navbuild.z0 + float(int(c) / navbuild.w) * navbuild.cfg.cs - s[2];
      const float dx = s[3] - s[0], dz = s[5] - s[2], len = std::hypot(dx, dz), along = (x * dx + z * dz) / len;
      if (along >= 0 && along <= len && std::fabs(x * dz - z * dx) / len <= 0.6f) return s[1] + (s[4] - s[1]) * along / len;
    }
    return -1e9f;
  };
  const auto floor_round = [&](int c, float y) {  // a floor at this height 0.4 m to every side, not only the top of a thin wall
    const int cx = c % navbuild.w, cz = c / navbuild.w;
    for (const auto& [dx, dz] : {std::pair{-2, 0}, std::pair{2, 0}, std::pair{0, -2}, std::pair{0, 2}}) {
      const int x = cx + dx, z = cz + dz;
      if (x < 0 || z < 0 || x >= navbuild.w || z >= navbuild.h) continue;
      const auto& s = navbuild.surf[size_t(z * navbuild.w + x)];
      if (std::none_of(s.begin(), s.end(), [&](float h) { return std::fabs(h - y) < 0.45f; })) return false;  // (a stair goes up 0.3 m in that)
    }
    return true;
  };
  for (size_t c = 0; c < cols.size(); ++c) {
    std::vector<float> s = navbuild.surf[c];
    std::vector<std::array<float, 3>> obst = navbuild.obst[c];
    if (!stairs.empty()) flights(c, &s, &obst);
    auto& col = cols[c];
    if (const float y = over_step(c); y > -1e8f) {
      col.push_back({y - 0.3f, y, botnav::kAreaGround});
      continue;
    }
    // Under water: its surface swum (kAreaWater), the bed left out.
    if (!s.empty() && s.back() < navbuild.water - 0.9f && s.front() < navbuild.water - 0.9f) {
      col.push_back({navbuild.water - 0.5f, navbuild.water, botnav::kAreaWater});
      continue;
    }
    if (s.empty()) continue;  // (nothing under it at all: a hole in the level's collision, or beyond its ground)
    // The surfaces, lowest first: solid 0.3 m under each (the column's lowest down to its floor's own depth).
    for (size_t k = s.size(); k-- > 0;) {
      const float y = s[k];
      if (y < navbuild.water - 0.9f) continue;  // (a bed under the water under something: left out)
      if (std::any_of(holes.begin(), holes.end(), [&](const std::array<float, 4>& h) {
            return std::fabs(h[1] - y) < 1.0f && std::hypot(navbuild.x0 + float(int(c) % navbuild.w) * navbuild.cfg.cs - h[0],
                                                            navbuild.z0 + float(int(c) / navbuild.w) * navbuild.cfg.cs - h[2]) < h[3];
          }))
        continue;
      // (Ours: what lies 1.9 to 2.6 m over the next surface is a door's lintel or a low ceiling. As 0.3 m of it 2 cm were missing
      // under a door of Iwo Jima's hut by the wrecks, and who was inside stayed there. The ray at 1.75 m tells what is too low.)
      const float under = k + 1 < s.size() ? y - s[k + 1] : 0.0f;
      col.push_back({y - (under > 1.9f && under < 2.6f ? 0.1f : 0.3f), y, botnav::kAreaGround});
    }
    if (col.empty()) {
      col.push_back({navbuild.water - 0.5f, navbuild.water, botnav::kAreaWater});
      continue;
    }
    // A thin obstacle over its lowest floor: a wall to 2.5 m (blocked at 1.75 m), else a fence's area.
    for (const auto& [at, ob, met] : obst) {
      // Ours: a wall that leans is met at the head in one column and at the knee in another beside it.
      const auto leans = [&](bool head) {
        const int cx = int(c) % navbuild.w, cz = int(c) / navbuild.w;
        for (int z = std::max(0, cz - 3); z <= std::min(navbuild.h - 1, cz + 3); ++z)
          for (int x = std::max(0, cx - 3); x <= std::min(navbuild.w - 1, cx + 3); ++x)
            for (const auto& o : navbuild.obst[size_t(z * navbuild.w + x)])
              if (std::fabs(o[0] - at) < 0.4f && (head ? o[2] == 4.0f : !(int(o[2]) & 4))) return true;
        return false;
      };
      const bool leaning = met == 4.0f ? leans(false) : !(int(met) & 4) && leans(true);
      if (met == 4.0f && !leaning) continue;  // (a lintel)
      size_t floor = col.size();
      for (size_t k = 0; k < col.size(); ++k)
        if (col[k].area && std::fabs(col[k].hi - at) < 0.4f && (floor == col.size() || std::fabs(col[k].hi - at) < std::fabs(col[floor].hi - at)))
          floor = k;
      if (floor == col.size()) continue;
      const float foot = col[floor].hi;
      if ((int(met) & 4) || leaning) {
        // (Ours: where a floor lies over it, it ends there. The parts of a stone bridge have faces inside of its solid, the rays took them
        // for walls 2.5 m high that stood on the vault's underside, and no way led along the road over them.)
        float top = foot + 2.5f;
        for (const botnav::Span& o : col)
          if (o.area && o.hi > foot + 1.0f && o.lo < top && floor_round(int(c), o.hi)) top = std::max(foot + 0.1f, o.lo);
        col.push_back({foot, top, 0});
        continue;
      }
      // (a surface above the floor within 2.2 m: the obstacle has a top a ray from above found: it is in the spans)
      bool topped = false;
      for (const botnav::Span& o : col)
        if (o.hi > foot + 0.25f && o.hi <= foot + 2.2f) topped = true;
      if (!topped && ob > brain::kClimb) col[floor].area = botnav::kAreaFence;
    }
    std::sort(col.begin(), col.end(), [](const botnav::Span& a, const botnav::Span& b) { return a.lo < b.lo; });
  }
  return cols;
}

void NavBuildTick(PPCContext& ctx, uint8_t* base, uint32_t soldier, Clock::time_point now) {
  if (!NavBuildActive() || !soldier || learn.map.empty() || navbuild.failed) return;
  if (!navbuild.active) {
    if (g.flags.empty()) return;
    // The area: 120 m round the spawns and flags, as the grid's scan has it. (Ours: worked out here too. With a finished grid beside
    // the program nothing is scanned, and the builder waited for the scan's bounds for good.)
    std::vector<uint32_t> spawns;
    {
      std::lock_guard lock(g.mutex);
      spawns.assign(g.spawns.begin(), g.spawns.end());
    }
    const auto within = [](const float at[3]) {
      for (int k = 0; k < 2; ++k) {
        nav.scan_min[k] = std::min(nav.scan_min[k], at[k * 2] - 120.0f);
        nav.scan_max[k] = std::max(nav.scan_max[k], at[k * 2] + 120.0f);
      }
    };
    for (uint32_t e : spawns) {
      float at[3];
      if (Readable(e, 0x100) && Load32(base, e) == kSoldierSpawnVtable && Position(ctx, base, e, at)) within(at);
    }
    for (const Flag& f : g.flags) within(f.pos);
    navbuild.cfg = botnav::Config{};
    navbuild.cfg.border = 5;
    // Ours: BF_BOT_NAVBUILD_SLOPE=42: the steepest ground of this level that counts as walkable (bot_holes.txt, "slope").
    if (const char* v = std::getenv("BF_BOT_NAVBUILD_SLOPE")) navbuild.cfg.max_slope_deg = std::clamp(float(std::atof(v)), 20.0f, 50.0f);
    float lo[2] = {nav.scan_min[0], nav.scan_min[1]}, hi[2] = {nav.scan_max[0], nav.scan_max[1]};
    // Ours: BF_BOT_NAVBUILD_AREA=x0,z0,x1,z1, a part of the level alone (a look at one place).
    if (const char* v = std::getenv("BF_BOT_NAVBUILD_AREA")) {
      float a[4];
      if (std::sscanf(v, "%f,%f,%f,%f", &a[0], &a[1], &a[2], &a[3]) == 4) lo[0] = a[0], lo[1] = a[1], hi[0] = a[2], hi[1] = a[3];
    }
    if (!navbuild.builder.Begin(lo, hi, navbuild.cfg)) {
      navbuild.failed = true;
      REXLOG_WARN("BF bots navbuild: the area {:.0f}..{:.0f} x {:.0f}..{:.0f} is too large", lo[0], hi[0], lo[1], hi[1]);
      return;
    }
    // The level's height range: the grid's cells known so far (the shipped grid's) and the flags, with margins.
    float ymin = 1e9f, ymax = -1e9f;
    for (const auto& [k, c] : nav.cells)
      if (c.state == 1) ymin = std::min(ymin, c.y), ymax = std::max(ymax, c.y);
    for (const Flag& f : g.flags) ymin = std::min(ymin, f.pos[1]), ymax = std::max(ymax, f.pos[1]);
    navbuild.water = KnownWater(MapFileName(learn.map));
    navbuild.ytop = ymax + 60.0f;
    navbuild.ybot = std::min(ymin, navbuild.water > -1e8f ? navbuild.water : ymin) - 160.0f;  // ours: 40 did not reach the bed of a deep sea, and the water over it was left out
    navbuild.vehicles.clear();
    {
      std::vector<uint32_t> vs;
      {
        std::lock_guard lock(g.mutex);
        vs.assign(g.vehicles.begin(), g.vehicles.end());
      }
      for (uint32_t v : vs) {
        float vp[3];
        if (!CachedPosition(ctx, base, v, vp)) continue;
        const std::string name = VehicleName(base, v);
        const float reach = IsPlane(name) ? 7.5f : IsBoat(base, v) ? 6.5f : IsTank(name) ? 4.0f
                            : (name == "Willys" || name == "Kurogane") ? 3.0f : 0.0f;
        REXLOG_INFO("BF bots navbuild: {} at {:.1f} {:.1f} {:.1f}: {}", name, vp[0], vp[1], vp[2],
                    reach > 0 ? fmt::format("looked through within {:.1f} m", reach) : std::string("solid (a fixed gun)"));
        if (reach > 0) navbuild.vehicles.push_back({vp[0], vp[1], vp[2], reach});
      }
    }
    navbuild.active = true, navbuild.began = now, navbuild.tile = 0, navbuild.phase = 0, navbuild.col = 0;
    // Ours: BF_BOT_NAVBUILD_PART=i/n: every n-th tile from the i-th, several servers side by side (bot_maps.py --parts joins them).
    if (const char* v = std::getenv("BF_BOT_NAVBUILD_PART")) {
      int i = 0, n = 1;
      if (std::sscanf(v, "%d/%d", &i, &n) == 2 && n > 0 && i >= 0 && i < n) navbuild.tile = i, navbuild.stride = n;
    }
    // Ours: BF_BOT_NAVBUILD_TILES=<file>: only the tiles whose numbers stand in it, counted along the rows (bot_maps.py --tiles), where
    // something of a level has changed since its map was made.
    if (const char* v = std::getenv("BF_BOT_NAVBUILD_TILES")) {
      std::ifstream in(v);
      for (int i; in >> i;)
        if (i >= 0 && i < navbuild.builder.Tiles()) navbuild.only.push_back(i);
      if (navbuild.only.empty()) {
        navbuild.failed = true;
        REXLOG_WARN("BF bots navbuild: no tile of this area in {}", v);
        return;
      }
    }
    REXLOG_INFO("BF bots navbuild: {} over {:.0f}..{:.0f} x {:.0f}..{:.0f} (heights {:.0f}..{:.0f}, water {:.1f}): {} tiles "
                "of {} columns, {} vehicles looked through",
                MapFileName(learn.map), lo[0], hi[0], lo[1], hi[1], navbuild.ybot, navbuild.ytop, navbuild.water,
                navbuild.builder.Tiles(), (navbuild.cfg.tile + 2 * navbuild.cfg.border) * (navbuild.cfg.tile + 2 * navbuild.cfg.border),
                navbuild.vehicles.size());
  }
  static const double budget_ms = [] {
    const char* v = std::getenv("BF_BOT_NAVBUILD_MS");
    return v ? std::clamp(std::atof(v), 5.0, 1000.0) : 40.0;
  }();
  const auto deadline = now + std::chrono::microseconds(int64_t(budget_ms * 1000));
  const int tiles = navbuild.only.empty() ? navbuild.builder.Tiles() : int(navbuild.only.size());
  while (Clock::now() < deadline && navbuild.tile < tiles) {
    const int tile = navbuild.only.empty() ? navbuild.tile : navbuild.only[size_t(navbuild.tile)];
    if (navbuild.phase == 0 && navbuild.col == 0) {
      navbuild.builder.TileColumns(tile, &navbuild.x0, &navbuild.z0, &navbuild.w, &navbuild.h);
      navbuild.surf.assign(size_t(navbuild.w) * size_t(navbuild.h), {});
      navbuild.obst.assign(navbuild.surf.size(), {});
    }
    const int n = navbuild.w * navbuild.h;
    if (navbuild.phase == 0) {
      for (int k = 0; k < 64 && navbuild.col < n; ++k, ++navbuild.col) {
        const int cx = navbuild.col % navbuild.w, cz = navbuild.col / navbuild.w;
        NavSampleDown(ctx, base, soldier, navbuild.x0 + float(cx) * navbuild.cfg.cs, navbuild.z0 + float(cz) * navbuild.cfg.cs,
                      navbuild.surf[size_t(navbuild.col)]);
      }
      if (navbuild.col >= n) navbuild.phase = 1, navbuild.col = 0;
    } else if (navbuild.phase == 1) {
      for (int k = 0; k < 64 && navbuild.col < n; ++k, ++navbuild.col) NavSampleAcross(ctx, base, soldier, navbuild.col);
      if (navbuild.col >= n) navbuild.phase = 2;
    } else {
      std::string why;
      // Ours: BF_BOT_NAVBUILD_SAY=x,z: what each column within 0.7 m of a place has.
      if (const char* v = std::getenv("BF_BOT_NAVBUILD_SAY")) {
        float at[2], r = 0.7f;
        if (std::sscanf(v, "%f,%f,%f", &at[0], &at[1], &r) >= 2)
          for (int c = 0; c < n; ++c) {
            const float x = navbuild.x0 + float(c % navbuild.w) * navbuild.cfg.cs, z = navbuild.z0 + float(c / navbuild.w) * navbuild.cfg.cs;
            if (std::fabs(x - at[0]) > r || std::fabs(z - at[1]) > r) continue;
            std::string all;
            for (float y : navbuild.surf[size_t(c)]) all += fmt::format(" {:.2f}", y);
            all += ", thin";
            for (const auto& o : navbuild.obst[size_t(c)]) all += fmt::format(" {:.2f} on {:.2f} ({})", o[1], o[0], int(o[2]));
            REXLOG_INFO("BF bots navbuild: column {:.2f} {:.2f}: surfaces{}", x, z, all);
          }
      }
      const int before = navbuild.builder.TilesAdded();
      if (!navbuild.builder.AddTile(tile, NavTileColumns(), &why))
        REXLOG_WARN("BF bots navbuild: tile {} not made: {}", tile, why);
      if (navbuild.builder.TilesAdded() > before) ++navbuild.tiles_with_ground;
      navbuild.tile = std::min(navbuild.tile + navbuild.stride, tiles), navbuild.phase = 0, navbuild.col = 0;
      if (navbuild.tile / navbuild.stride % 20 == 0 || navbuild.tile == tiles)
        REXLOG_INFO("BF bots navbuild: {} of {} tiles ({} with ground, {} polygons), {} rays, {:.0f} s", navbuild.tile,
                    tiles, navbuild.tiles_with_ground, navbuild.builder.Polys(), navbuild.rays,
                    std::chrono::duration<double>(Clock::now() - navbuild.began).count());
    }
  }
  if (navbuild.tile >= tiles) {
    navbuild.done = true;
    const std::filesystem::path file = BotsDir() / "navmesh" / (MapFileName(learn.map) + ".nav");
    const bool saved = navbuild.builder.Save(file.string(), MapFileName(learn.map));
    REXLOG_INFO("BF bots navbuild: {} {}: {} tiles, {} polygons, {} rays in {:.0f} s ({} ground columns too steep)",
                saved ? "saved" : "NOT saved", file.string(), navbuild.builder.TilesAdded(), navbuild.builder.Polys(), navbuild.rays,
                std::chrono::duration<double>(Clock::now() - navbuild.began).count(), navbuild.builder.SteepColumns());
    const char* quit = std::getenv("BF_BOT_NAVBUILD_EXIT");
    if (quit && *quit == '1') {
      rex::log::Flush();
      // (Windows: TerminateProcess, not _Exit. _Exit still unloads the DLLs, and the null GPU's teardown aborted in
      // one: nb3_iwo, 2 Dec 2026, its mesh saved, then a crash report and a hung process holding the server's port.)
#if defined(_WIN32)
      TerminateProcess(GetCurrentProcess(), saved ? 0u : 3u);
#endif
      std::_Exit(saved ? 0 : 3);
    }
  }
}
#else
bool NavBuildActive() { return false; }
#endif

// A* from pos toward goal over the grid. The path (cell centres at their ground heights, the first step first) to
// the goal, or, when the search ran out of budget or found no way, to the reached cell nearest it.
// `danger`: places to keep away from (x, z, radius, cost times): a tank the bot knows of and has nothing for (Think).
std::vector<std::array<float, 3>> FindPath(PPCContext& ctx, uint8_t* base, uint32_t soldier, const float pos[3],
                                           const float goal[3], bool* complete, bool* starved_out = nullptr,
                                           int side = 0, const std::unordered_map<uint64_t, float>* ways = nullptr,
                                           const std::vector<std::array<float, 4>>* danger = nullptr) {
  struct Node {
    float g, f;
    uint64_t parent;
    int ix, iz;
    float y;
  };
  const int sx = CellOf(pos[0]), sz = CellOf(pos[2]), gx = CellOf(goal[0]), gz = CellOf(goal[2]);
  auto h = [&](int ix, int iz) {
    const float dx = float(std::abs(ix - gx)), dz = float(std::abs(iz - gz));
    return kCell * (std::max(dx, dz) + 0.414f * std::min(dx, dz));
  };
  std::unordered_map<uint64_t, Node> nodes;
  using Open = std::pair<float, uint64_t>;
  std::priority_queue<Open, std::vector<Open>, std::greater<Open>> open;
  const uint64_t start = CellKey(sx, sz);
  nodes[start] = Node{0, h(sx, sz), start, sx, sz, pos[1]};
  open.push({nodes[start].f, start});
  std::unordered_set<uint64_t> closed;
  uint64_t best = start;
  float best_h = h(sx, sz);
  bool found = false, starved = false;
  int expanded = 0;
  while (!open.empty() && expanded < kExpandPerSearch) {
    const uint64_t k = open.top().second;
    open.pop();
    if (!closed.insert(k).second) continue;
    const Node n = nodes[k];
    ++expanded;
    const float hn = h(n.ix, n.iz);
    if (hn < best_h) best_h = hn, best = k;
    if (n.ix == gx && n.iz == gz) {
      found = true, best = k;
      break;
    }
    for (int d = 0; d < 8; ++d) {
      const int nx = n.ix + kDx[d], nz = n.iz + kDz[d];
      const uint64_t nk = CellKey(nx, nz);
      if (closed.count(nk)) continue;
      const int st = Step(ctx, base, soldier, n.ix, n.iz, n.y, d, k == start);
      if (st == 0) {
        starved = true;
        continue;
      }
      if (st != 1) continue;
      const NavCell& c = nav.cells[nk];
      const float swim = SwimCell(c) ? kSwimCost : 1.0f;  // swimming: slow, and no shooting
      float risk = 1.0f;
      if (danger)
        for (const auto& dz : *danger) {
          const float ex = CellCenter(nx) - dz[0], ez = CellCenter(nz) - dz[1];
          if (ex * ex + ez * ez < dz[2] * dz[2]) risk = std::max(risk, dz[3]);
        }
      const float cost = ((d < 4 ? kCell : kCell * 1.414f) + std::max(0.0f, c.y - n.y) * 1.5f) *
                         LearnedCost(StepKey(n.ix, n.iz, d), nk, side, ways) * swim * risk;
      const float g2 = n.g + cost;
      auto it = nodes.find(nk);
      if (it != nodes.end() && it->second.g <= g2) continue;
      nodes[nk] = Node{g2, g2 + h(nx, nz), k, nx, nz, c.y};
      open.push({g2 + h(nx, nz), nk});
    }
    if (starved) break;
  }
  *complete = found;
  if (starved_out) *starved_out = starved;
  std::vector<std::array<float, 3>> path;
  for (uint64_t k = best; k != start;) {
    const Node& n = nodes[k];
    path.push_back({CellCenter(n.ix), n.y, CellCenter(n.iz)});
    k = n.parent;
    if (path.size() > 4000) break;
  }
  std::reverse(path.begin(), path.end());
  return path;
}

// A kit a bot may spawn with: a live Kit object whose soldier data (+0x3C, what a player's +500 holds) is still that
// kind of object. US Central, 21 Nov 2026 (0.4.8-test13): after an hour, four restarts of Wake on the empty server
// (PreRound, "not enough players") and many players dropped, the US bots' spawns failed while the game built their
// soldier from that data (sub_8236B688 -> sub_82360E28 -> the soldier data's vtable +8, which was zero: the server's
// calls to 0 at 0x82354150); every game that joined then died at the load (a null call after sub_8220BA08) until the
// server restarted. A bot no longer spawns from it (and the refusal logs say what it held). The soldier data's vtable is
// learnt from the level's kits at its start (g.soldier_data_vtable).
// What freed it (D1801, 18 Dec 2026): the bots. A player's kit (+500) is the game's counted pointer to that data, and
// the bots wrote it with a plain store, so no reference was taken; the game's own releases of the player's kit (the old
// level's teardown, sub_8238E888 -> sub_8238BE18 for every player; a bot taken out, RemoveBotNow; the player's
// destructor) each dropped one that was never taken. The data's count (the low 16 bits at +8, sub_82617928) went down
// at each restart of the same level, whose data the game keeps, until it reached nothing and the game deleted the data
// while the team's kit still held it. Now SetPlayerKit below sets it as the game does.
bool LiveKit(const uint8_t* base, uint32_t kit) {
  if (!kit || !Readable(kit, 0x40) || Load32(base, kit) != kKitVtable) return false;
  const uint32_t soldier = Load32(base, kit + 0x3C);
  if (!soldier || !Readable(soldier, 0x10)) return false;
  const uint32_t vtable = Load32(base, soldier);
  return g.soldier_data_vtable ? vtable == g.soldier_data_vtable : InImage(vtable);
}

// Each kit, its soldier data and that data's vtable (the level's start, a refused spawn).
std::string KitsText(const uint8_t* base, const std::map<uint32_t, std::vector<uint32_t>>& team_kits) {
  std::string s;
  for (const auto& [team, kits] : team_kits) {
    s += fmt::format(" team {}:", team);
    for (uint32_t k : kits) {
      const uint32_t data = Readable(k, 0x40) ? Load32(base, k + 0x3C) : 0;
      // The soldier data's references (D1801: the same each level once the bots count theirs).
      const bool live = Readable(data, 12);
      s += fmt::format(" {:08X}->{:08X}({:08X}, {} refs)", k, data, live ? Load32(base, data) : 0,
                       live ? Load32(base, data + 8) & 0xFFFF : 0);
    }
  }
  return s;
}

// The kits of the live TeamData objects (their constructors' hooks below fill g.team_data, the destructor's empties
// it), by team: kits that are there for certain, where the scan of guest memory can also find a TeamData left in
// freed memory.
std::map<uint32_t, std::vector<uint32_t>> LiveTeamKits(const uint8_t* base, std::string* where) {
  std::vector<uint32_t> teams;
  {
    std::lock_guard lock(g.mutex);
    teams.assign(g.team_data.begin(), g.team_data.end());
  }
  std::map<uint32_t, std::vector<uint32_t>> kits;
  for (uint32_t a : teams) {
    if (!Readable(a, 0x38) || Load32(base, a) != kTeamDataVtable) continue;
    const uint32_t team = Load32(base, a + 0x34);
    if (team < 1 || team > 2) continue;
    const uint32_t list = Load32(base, a + 0x30);
    std::vector<uint32_t> found;
    for (int k = 0; k < 3 && Readable(list, 12); ++k)
      if (const uint32_t kit = Load32(base, list + 4 * k); LiveKit(base, kit)) found.push_back(kit);
    if (where) *where += fmt::format(" team {} {:08X}", team, a);
    if (!found.empty()) kits[team] = found;
  }
  return kits;
}

// The bot's kit for its team now (a bot the round's start moved to the other team gets that team's). False when the
// team has no live kit: nothing is written, and the bot does not spawn yet.
// The human players' classes as they spawn (the style's count below fills it): player -> class (bot_brain.h kInfantry
// ...), for the squads' mix. Forgotten at a level change.
std::unordered_map<uint32_t, int> human_class;
// Spawns by side and class since the level began (the class census beside the cost line).
int class_spawns[3][3] = {};

// The class for a bot's next life (bots2-0486, bot_brain.h ChooseClass): the side's quotas (a Scout for every five
// bots, no class above 45%), its squad's mix, the human players' picks for the rest.
int ChooseClassFor(uint8_t* base, const Bot& bot) {
  const uint32_t team = Load32(base, bot.player + 48), squad = Load32(base, bot.player + 52);
  brain::ClassCounts side, sq;
  for (const Bot& o : g.bots) {
    if (&o == &bot || !o.player || o.kit_class < 0 || o.kit_class > 2 || Load32(base, o.player + 48) != team) continue;
    ++side.n[o.kit_class];
    if (squad != 24 && Load32(base, o.player + 52) == squad) ++sq.n[o.kit_class];
  }
  if (squad != 24)
    for (const auto& [p, k] : human_class)
      if (k >= 0 && k <= 2 && Readable(p, 0x140) && Load32(base, p + 48) == team && Load32(base, p + 52) == squad) ++sq.n[k];
  double w[3];
  for (int k = 0; k < 3; ++k) w[k] = style_long.kit[k] + style_match.kit[k] + style_net.kit[k] + 1.0;
  return brain::ChooseClass(side, sq, w, Rand01());
}

// A player's kit (+500: the soldier data it spawns with, 0 for none) set as the game sets it (D1801): through its
// counted pointer's assignment, sub_82373A28, so the player holds a reference to the data while it is there and the
// game's own release of it later (sub_8238BE18, the player's destructor) gives back one it took.
#if defined(BF_DEV_TOOLS)
// BF_DEV_BOTS_RAW_KIT=1 (dev builds, the A/B of D1801): the plain stores of 0.4.8.12 instead, no reference counted.
bool RawKits() {
  static const bool raw = [] {
    const char* v = std::getenv("BF_DEV_BOTS_RAW_KIT");
    return v && *v == '1';
  }();
  return raw;
}
#else
constexpr bool RawKits() { return false; }
#endif
void SetPlayerKit(PPCContext& ctx, uint8_t* base, uint32_t player, uint32_t soldier_data) {
  if (RawKits()) {
    Store32(base, player + 500, soldier_data);
    return;
  }
  PPCContext call = ctx;
  call.r3.u64 = player + 500, call.r4.u64 = soldier_data;
  sub_82373A28(call, base);
}

bool ChooseKit(PPCContext& ctx, uint8_t* base, Bot& bot) {
  const auto it = g.team_kits.find(Load32(base, bot.player + 48));
  if (it == g.team_kits.end() || it->second.empty()) return false;
  if (bot.kit_choice < 0) {
    bot.kit_choice = ChooseClassFor(base, bot);
    if (REXCVAR_GET(bf_bots_log_detail)) {
      static const char* const kClass[] = {"Infantry", "Rifleman", "Scout"};
      REXLOG_INFO("BF bots: {} takes the {} class", bot.name, kClass[std::clamp(bot.kit_choice, 0, 2)]);
    }
  }
#if defined(BF_DEV_TOOLS)
  // The scenarios' observer's kit (BF_BOT_SCENARIO_KIT: 0 Support, 1 Assault, 2 Specialist).
  if (const char* k = std::getenv("BF_BOT_SCENARIO_KIT"); k && *k >= '0' && *k <= '2' && bot.index == 0) bot.kit_choice = *k - '0';
#endif
  const uint32_t kit = it->second[size_t(bot.kit_choice) % it->second.size()];
  if (!LiveKit(base, kit)) return false;
  SetPlayerKit(ctx, base, bot.player, Load32(base, kit + 0x3C));
  bot.kit_class = it->second.size() == 3 ? bot.kit_choice % 3 : -1;
  return true;
}

// The classes on each side now and spawned since the level began (bots2-0486), beside the cost line.
void ClassCensus(const uint8_t* base) {
  int now_n[3][3] = {};
  for (const Bot& b : g.bots) {
    if (!b.player || b.kit_class < 0 || b.kit_class > 2) continue;
    const uint32_t t = Load32(base, b.player + 48);
    if (t == 1 || t == 2) ++now_n[t][b.kit_class];
  }
  REXLOG_INFO("BF bots: classes (Infantry/Rifleman/Scout): side 1 now {}/{}/{}, spawned {}/{}/{}; side 2 now {}/{}/{}, "
              "spawned {}/{}/{}",
              now_n[1][0], now_n[1][1], now_n[1][2], class_spawns[1][0], class_spawns[1][1], class_spawns[1][2],
              now_n[2][0], now_n[2][1], now_n[2][2], class_spawns[2][0], class_spawns[2][1], class_spawns[2][2]);
}

bool MakeBot(PPCContext& outer, uint8_t* base, uint32_t manager, int index, int team,
             const std::vector<uint32_t>& listed) {
  Bot bot;
  bot.index = index;
  bot.team = team;
  std::set<std::string> taken;
  for (uint32_t p : listed)
    if (Readable(p, 0x20)) taken.insert(PlayerName(base, p));
  for (const Bot& b : g.bots) taken.insert(b.name);
  bot.name = PickName(bot.team, taken);
  for (float& j : bot.jitter) j = 0.75f + 0.5f * Rand01();
  PPCContext call = outer;
  call.r3.u64 = manager, call.r4.u64 = 0;
  sub_82387EF0(call, base);
  bot.player = call.r3.u32;
  if (!bot.player || !Readable(bot.player, 640) || Load32(base, bot.player) != kServerPlayerVtable) {
    REXLOG_INFO("BF bots: the player manager made no player for {} (full?)", bot.name);
    return false;
  }
  const uint32_t name = GuestString(base, bot.name);
  call = outer;
  call.r3.u64 = manager, call.r4.u64 = bot.player, call.r5.u64 = name;
  sub_8238EFD8(call, base);
  // Its name where a connection puts a human's too (+0x18, the online name): the clients' name tags over soldiers
  // read that one, and showed the game's placeholder ">>><<<" for a bot (the user, 19 Nov 2026, run names10: the
  // client's player held the name at +8 and ">>><<<" at +0x18).
  if (name) {
    call = outer;
    call.r3.u64 = bot.player + 0x18, call.r4.u64 = name + 16;
    sub_821D51C8(call, base);
  }
  // Its own user id: the online user at +0x18 (the name, then at +0x28 a 64 bit id; a connection's player gets its
  // signed in user, sub_8236F550, the test player's id was 11 in run endnames6). The end of round results find each
  // score record's player by that id (sub_823754B8 compares +0x28, sub_823C1648), so with every bot at 0 each bot's
  // row took the first bot's name ("[BOT]Joe Mitchell" for all eight, run endnames7; the user, 20 Nov 2026: "All the
  // bots on the end screen scoreboard had the same names"). Ids of their own before the score record is made below,
  // 0x00B07000 in the high word, which no account has (the backend's ids are small numbers).
  {
    static uint32_t next_id = 0;
    Store32(base, bot.player + 0x28, 0x00B07000u);
    Store32(base, bot.player + 0x2C, ++next_id);
#if defined(BF_DEV_TOOLS)
    // BF_DEV_SHARED_ID_TEST=1 (tests of the Community Night 1 fix, game_fixes.cpp bf_server_keep_shared_stats): the
    // second bot gets the first one's id, as a player who joins again inside the silent timeout has their old player's,
    // so the second's stats record takes the id's slot; the tick below then takes them out one after the other.
    if (std::getenv("BF_DEV_SHARED_ID_TEST") && index == 1) {
      Store32(base, bot.player + 0x2C, 1);
      REXLOG_INFO("BF dev: {} gets the first bot's id (BF_DEV_SHARED_ID_TEST)", bot.name);
    }
#endif
  }
  // Its own input, as a connection gives its player one.
  bot.input = Alloc(360 + 16);
  bot.state = Alloc(176 + 16);
  call = outer;
  call.r3.u64 = bot.input;
  sub_822C1478(call, base);
  call = outer;
  call.r3.u64 = bot.state;
  sub_822BD4A8(call, base);
  Store32(base, bot.player + 280, bot.input);
  // Its team, through the game's own pick (a squad, the team's cap).
  call = outer;
  call.r3.u64 = bot.player, call.r4.u64 = uint32_t(bot.team), call.r5.u64 = 1, call.r6.u64 = 1;
  sub_82399AE8(call, base);
  ChooseKit(outer, base, bot);
  // Its score, as a connection's player gets one when it joins (sub_823AEF90: sub_8240DFE0(the game context's scoring
  // at +68, player)): the scoring's record for its id and the SvPlayerScore the clients' scoreboards list (the user,
  // 19 Nov 2026: "none of the bots show up on the in-match scoreboard").
  if (const uint32_t scoring = Load32(base, kGameContext + 68); Readable(scoring, 16)) {
    call = outer;
    call.r3.u64 = scoring, call.r4.u64 = bot.player;
    sub_8240DFE0(call, base);
  }
  REXLOG_INFO("BF bots: {} joins: team {}, squad {}, kit {:08X}", bot.name, Load32(base, bot.player + 48),
              Load32(base, bot.player + 52), Load32(base, bot.player + 500));
  bot.died = Clock::now() - std::chrono::seconds(10);
  bot.made_at = Clock::now();
  // Its thinking spread over the ticks: each bot a little after the one before.
  bot.next_think = Clock::now() + std::chrono::milliseconds((index * 37) % 250);
  bot.next_ride = Clock::now() + std::chrono::milliseconds((index * 53) % 500);
  g.bots.push_back(bot);
  return true;
}

// Ours: the bots stay from map to map. Where Japan's side becomes the Germans, or the other way, they get names of their new side, before the
// players have loaded the level and are told of them.
void RenameForSides(PPCContext& outer, uint8_t* base, const std::vector<uint32_t>& listed) {
  static int was = -1;  // -1: no bot has a name yet
  const int now = GermanSide();
  if (std::exchange(was, now) == now || g.bots.empty()) return;
  std::set<std::string> taken;
  for (uint32_t p : listed)
    if (Readable(p, 0x20)) taken.insert(PlayerName(base, p));
  int many = 0;
  for (Bot& b : g.bots) {
    if (b.team != 2 || !Readable(b.player, 0x40)) continue;
    const std::string name = PickName(2, taken);
    const uint32_t text = GuestString(base, name);
    if (!text) return;
    for (const uint32_t at : {0x08u, 0x18u}) {  // the game's name and the online name, as MakeBot gives them
      PPCContext call = outer;
      call.r3.u64 = b.player + at, call.r4.u64 = text + 16;
      sub_821D51C8(call, base);
    }
    taken.insert(name), b.name = name, ++many;
  }
  REXLOG_INFO("BF bots: {} of the other side have {} names now", many, now ? "German" : "Japanese");
}

float Rand01() {
  static std::mt19937 rng{BotsSeed(2)};
  return std::uniform_real_distribution<float>(0.0f, 1.0f)(rng);
}
#include <bf/reborn/game/bots_spread.inc>  // ours: Large Conquest

struct Actor;
namespace fresh { bool IsFixedGun(const std::string& name); }
namespace fresh::rushing {  // ours: Rush (bots_rush.inc)
uint32_t Spawn(PPCContext& ctx, const uint8_t* base, const Bot& bot, int team, const std::vector<uint32_t>& places);
bool BesideMate(uint8_t* base, const Bot& bot, int team, float mark[3], float* yaw);
bool Among(brain::Tuning& t, int team);
bool Real(const Actor& a);
const brain::Tuning& For(const Bot& bot, uint32_t enemy);
const brain::Tuning& For(const Bot& bot);
bool On();
uint32_t Mends(const Bot& bot, const float pos[3]);
std::vector<std::array<float, 3>> Places();
int HandNear(const float at[3], uint32_t player, uint64_t* key);
bool OffFloor(const float p[3]);
void RoundHulls(PPCContext& ctx, uint8_t* base, Bot& bot, const float pos[3]);
bool Beside(PPCContext& ctx, uint8_t* base, uint32_t boat, const float at[3], const float pos[3]);
bool Hangs(const Bot& bot, const float at[3], const float pos[3], Clock::time_point now);
bool Swims(const float pos[3]);
int Waits(const Bot& bot);
bool Jumps(PPCContext& ctx, uint8_t* base, const Bot& bot, uint32_t soldier, const float pos[3]);
bool Uses(const Bot& bot, Clock::time_point now);
const float* Aim(const Bot& bot);
bool Sails(const Bot& bot, const float pos[3]);
}  // namespace fresh::rushing
// Ours: whether each boat lands at a place of its own, beside those that lie there: in Rush, and on the Isle of Arran, where every boat for a
// flag came to the same few metres of beach and two that lay in a corner held who had come with them.
namespace sea { bool Apart() { return chart && (fresh::rushing::On() || MapFileName(learn.map) == "Isle_of_Arran"); } }
// Ours: what a bot's way over the sea leads to: its flag, or its job's station in Rush. nullptr: nothing.
const float* SeaAim(const Bot& bot) {
  if (fresh::rushing::On()) return fresh::rushing::Aim(bot);
  return bot.goal >= 0 && bot.goal < int(g.flags.size()) ? g.flags[size_t(bot.goal)].pos : nullptr;
}

// A spawn point of the bot's team: the game's ServerSoldierSpawnEntity, team at +52.
// (Ours: with the bot itself the one that suits it best on Large Conquest, bots_spread.inc.)
uint32_t SpawnFor(const uint8_t* base, int team, int nth, PPCContext* ctx = nullptr, const Bot* bot = nullptr) {
  std::vector<uint32_t> ours;
  {
    std::lock_guard lock(g.mutex);
    for (uint32_t e : g.spawns)
      if (!g.vehicle_spawns.count(e) && Readable(e, 0x100) && Load32(base, e) == kSoldierSpawnVtable &&
          int(Load32(base, e + 52)) == team &&
          Readable(Load32(base, e + 20), 0x110))
        ours.push_back(e);
  }
  if (ours.empty()) return 0;
  if (bot)
    if (const uint32_t e = fresh::rushing::Spawn(*ctx, base, *bot, team, ours)) return e;
  if (nth == 0 && bot && sea::Spread() && !fresh::rushing::On())
    if (const uint32_t e = sea::Spawn(*ctx, base, *bot, team, ours)) return e;
  return ours[size_t(nth) % ours.size()];
}

// A guest function by its address (a virtual method), as the game's own bctrl calls it.
void CallGuest(PPCContext& ctx, uint8_t* base, uint32_t target) { REX_CALL_INDIRECT_FUNC(target); }

constexpr float kPi = 3.14159265f;
float WrapAngle(float a) { return std::remainder(a, 2 * kPi); }
// The yaw that faces from a to b (forward = (-sin yaw, 0, cos yaw), run bots_s0k) and the pitch (up positive).
float YawTo(const float a[3], const float b[3]) { return std::atan2(-(b[0] - a[0]), b[2] - a[2]); }
float PitchTo(const float a[3], const float b[3]) {
  const float dx = b[0] - a[0], dz = b[2] - a[2];
  return std::atan2(b[1] - a[1], std::sqrt(dx * dx + dz * dz));
}
float Dist2D(const float a[3], const float b[3]) {
  const float dx = b[0] - a[0], dz = b[2] - a[2];
  return std::sqrt(dx * dx + dz * dz);
}

// A bot is at its flag within this of its pole. (Its sight, aim and turn rate: bot_brain.h Tuning, since 29 Nov 2026;
// until then 90 m, 135 degrees and all round within 12 m, 0.035 rad, 3.5 rad/s, fixed here.)
constexpr float kAtFlag = 12.0f;

bool IsPlane(const std::string& name);

int BattleFlag();  // the benchmark's battle (below): the flag every bot fights for; -1 none

// What the bot decides, 4 times a second: an enemy it sees to fight, else the flag to go for, and how to get there
// past what is in the way (rays ahead at waist and chest height, one down ahead for a drop).
// A boat's way from where it is to the beach nearest a flag, over the water human players drove boats on (the cells
// learned of every "<boat>|driver", Learned::vehicles): the learned cell nearest the flag is the landing (where the
// players beached), and the way there links cells up to 14 m apart (a sample each half second, 10 m apart at speed), shortest
// first. Points 15 m apart and more. Empty when nothing was learned near enough: the driver heads straight for the
// flag instead.
std::vector<std::array<float, 3>> BoatRoute(const float from[3], const float to[3]) {
  if (sea::On())  // ours
  {
    const int side = sea::Apart() ? int(1 + Rand01() * 999) * (Rand01() < 0.5f ? 1 : -1) : 0;
    for (size_t i = 0; i < g.flags.size(); ++i)
      if (std::equal(to, to + 3, g.flags[i].pos)) return sea::Route(from, int(i), to, side);
    return sea::Route(from, to, side);
  }
  struct Node {
    float p[3];
  };
  std::vector<Node> nodes;
  for (const auto& [key, vu] : learn.vehicles) {
    const size_t bar = key.find('|');
    if (bar == std::string::npos || key.compare(bar, std::string::npos, "|driver") != 0 ||
        !g.boat_names.count(key.substr(0, bar)))
      continue;
    for (const auto& [k, c] : vu.cells)
      if (c.second > 0) nodes.push_back({{CellCenter(CellX(k)), c.first / c.second, CellCenter(CellZ(k))}});
  }
  if (nodes.size() < 10) return {};
  int start = -1, end = -1;
  float ds = 40.0f, de = 1e9f;
  for (int i = 0; i < int(nodes.size()); ++i) {
    const float a = Dist2D(nodes[i].p, from), b = Dist2D(nodes[i].p, to);
    if (a < ds) ds = a, start = i;
    if (b < de) de = b, end = i;
  }
  if (start < 0 || end < 0 || de > Dist2D(from, to) - 50.0f) return {};
  constexpr float kLink = 14.0f, kBucket = 15.0f;
  std::unordered_map<uint64_t, std::vector<int>> buckets;
  auto bucket = [&](float x, float z) {
    return (uint64_t(uint32_t(int(std::floor(x / kBucket)))) << 32) | uint32_t(int(std::floor(z / kBucket)));
  };
  for (int i = 0; i < int(nodes.size()); ++i) buckets[bucket(nodes[i].p[0], nodes[i].p[2])].push_back(i);
  std::vector<float> dist(nodes.size(), 1e30f);
  std::vector<int> prev(nodes.size(), -1);
  using Item = std::pair<float, int>;
  std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
  dist[start] = 0, open.push({0.0f, start});
  while (!open.empty()) {
    const auto [d, i] = open.top();
    open.pop();
    if (d > dist[i]) continue;
    if (i == end) break;
    const int bx = int(std::floor(nodes[i].p[0] / kBucket)), bz = int(std::floor(nodes[i].p[2] / kBucket));
    for (int ox = -1; ox <= 1; ++ox)
      for (int oz = -1; oz <= 1; ++oz) {
        const auto it = buckets.find((uint64_t(uint32_t(bx + ox)) << 32) | uint32_t(bz + oz));
        if (it == buckets.end()) continue;
        for (int j : it->second) {
          const float step = Dist2D(nodes[i].p, nodes[j].p);
          if (step > kLink || d + step >= dist[j]) continue;
          dist[j] = d + step, prev[j] = i;
          open.push({dist[j], j});
        }
      }
  }
  if (dist[end] >= 1e29f) return {};
  std::vector<std::array<float, 3>> way;
  for (int i = end; i >= 0; i = prev[i]) way.push_back({nodes[i].p[0], nodes[i].p[1], nodes[i].p[2]});
  std::reverse(way.begin(), way.end());
  std::vector<std::array<float, 3>> out;
  for (size_t i = 0; i < way.size(); ++i)
    if (i + 1 == way.size() || out.empty() || Dist2D(out.back().data(), way[i].data()) >= 15.0f) out.push_back(way[i]);
  return out;
}

// How far of its planned way a bot would swim: the way's legs walked in 2 m steps (a long straight leg, a swim from
// the carrier's side to the beach, has no point of its own on the water), each step on a cell the grid knows as water.
float SwimAhead(const Bot& bot, const float pos[3]) {
  float m = 0;
  float from[3] = {pos[0], pos[1], pos[2]};
  for (const auto& pt : bot.path) {
    const float len = Dist2D(from, pt.data());
    const int steps = std::min(1000, int(len / kCell));
    for (int i = 1; i <= steps; ++i) {
      const float t = float(i) / float(steps);
      const auto c = nav.cells.find(
          CellKey(CellOf(from[0] + (pt[0] - from[0]) * t), CellOf(from[2] + (pt[2] - from[2]) * t)));
      if (c != nav.cells.end() && SwimCell(c->second)) m += len / float(steps);
    }
    from[0] = pt[0], from[1] = pt[1], from[2] = pt[2];
  }
  return m;
}

// How much of the straight line to a place is sea: 2 m steps on cells the grid knows as water, or does not know at all
// (the open sea between a carrier and the island is never mapped: no spawn point or flag leads there; run boatdrive6,
// the US bots' planned ways crossed it and counted no swim).
float StraightWater(const float from[3], const float to[3]) {
  const float len = Dist2D(from, to);
  const int steps = std::min(2000, int(len / kCell));
  float m = 0;
  for (int i = 1; i <= steps; ++i) {
    const float t = float(i) / float(steps);
    const auto c = nav.cells.find(CellKey(CellOf(from[0] + (to[0] - from[0]) * t), CellOf(from[2] + (to[2] - from[2]) * t)));
    if (c == nav.cells.end() || SwimCell(c->second)) m += len / float(steps);
  }
  return m;
}

// The way to each flag over the whole level (TekRantGaming, 26 Nov 2026, Wake: bots swim across the lagoon and gather
// in the water in the middle). A bot's path search (FindPath) looks at kExpandPerSearch cells; Wake's walks round the
// lagoon need 14,000 to 31,000 (the saved grid of run size64h, searched offline), so a search toward a flag across
// the lagoon ended at the cell nearest the flag it had seen: the shore, then the water, toward the flag. Here, every
// few minutes, a snapshot of the grid is taken on the server's thread and a thread of its own works out, for each flag,
// every cell's cost to reach it (Dijkstra, walked steps 1, swum kSwimCost, as FindPath; learned costs left to it). A
// bot far from its flag then plans its usual search only to a point about 80 m along that way (field::Waypoint), which
// the search always reaches; near the flag it searches to it as before. A cell the field does not reach (a scan still
// under way, a bot on a carrier's deck) goes the old way.
namespace field {
constexpr int kStepsAhead = 40;            // the waypoint: 40 cells (80 m) along the way
constexpr float kFrom = 70.0f;             // used from this far from the flag
constexpr double kRebuildSeconds = 180.0;  // the grid learns as the match goes on
struct CopiedCell {
  int32_t x, z;
  float y;
  uint8_t kind, open;  // kind 0 unknown, 1 ground, 2 blocked, 3 swum
};
struct Snapshot {
  std::vector<CopiedCell> cells;  // as the server's thread copied them; LayOut makes the rest of them
  int x0 = 0, z0 = 0, w = 0, h = 0;
  std::vector<uint8_t> kind, open;
  std::vector<float> y;
  std::vector<std::array<float, 3>> flags;
  float water = -1e9f;                      // (ours, bots_tank.inc)
  std::vector<std::pair<int, int>> driven;  // the cells players drove tanks over
  std::vector<std::array<float, 3>> held;   // where tanks were held, and how far round it
};
struct Fields {
  std::vector<std::array<float, 3>> places; // what the ways lead to: the flags, in Rush the stations
  std::vector<uint8_t> tank_cost;           // a tank's ground, in quarters (0: none)
  std::vector<std::vector<uint16_t>> tank;  // by flag index: a tank's cost to reach it, in quarters (65535: no way)
  std::string map;
  int x0 = 0, z0 = 0, w = 0, h = 0;
  std::vector<uint8_t> open, kind;
  std::vector<float> y;
  std::vector<std::vector<float>> to_flag;  // by flag index: each cell's cost to reach it (+inf: not reached)
};
std::mutex mutex;
std::shared_ptr<const Fields> ready;  // the latest, for the bots
std::atomic<bool> busy{false};
std::atomic<int> generation{0};  // a level change: a build under way is thrown away
Clock::time_point built_at{};
std::string built_map;

float StepLen(int d) { return d < 4 ? kCell : kCell * 1.41421f; }
#include <bf/reborn/game/bots_tank.inc>

// The copied cells in their places; false when there are none, or for a level far too big.
bool LayOut(Snapshot& s) {
  int x0 = INT32_MAX, z0 = INT32_MAX, x1 = INT32_MIN, z1 = INT32_MIN;
  for (const CopiedCell& c : s.cells)
    if (c.kind == 1 || c.kind == 3)
      x0 = std::min(x0, c.x), z0 = std::min(z0, c.z), x1 = std::max(x1, c.x), z1 = std::max(z1, c.z);
  if (x0 > x1 || int64_t(x1 - x0 + 1) * int64_t(z1 - z0 + 1) > 8000000) return false;
  s.x0 = x0, s.z0 = z0, s.w = x1 - x0 + 1, s.h = z1 - z0 + 1;
  const size_t n = size_t(s.w) * size_t(s.h);
  s.kind.assign(n, 0), s.open.assign(n, 0), s.y.assign(n, 0.0f);
  for (const CopiedCell& c : s.cells) {
    const int x = c.x - x0, z = c.z - z0;
    if (x < 0 || z < 0 || x >= s.w || z >= s.h) continue;
    const size_t i = size_t(z) * size_t(s.w) + size_t(x);
    s.kind[i] = c.kind, s.open[i] = c.open, s.y[i] = c.y;
  }
  s.cells = {};
  return true;
}

void Build(std::shared_ptr<Snapshot> snap, std::string map, int gen) {
  const auto t0 = Clock::now();
  if (!LayOut(*snap)) {
    if (generation.load() == gen) busy = false;
    return;
  }
  auto out = std::make_shared<Fields>();
  out->map = map, out->x0 = snap->x0, out->z0 = snap->z0, out->w = snap->w, out->h = snap->h;
  const int w = snap->w, h = snap->h;
  const size_t n = size_t(w) * size_t(h);
  size_t reached_total = 0;
  for (const auto& f : snap->flags) {
    std::vector<float> dist(n, std::numeric_limits<float>::infinity());
    using Item = std::pair<float, uint32_t>;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
    // Seeds: the passable cells within 4 m of the pole (it may stand on a roof or in a hut), else within 12 m.
    for (float r : {4.0f, 12.0f}) {
      const int cr = int(std::ceil(r / kCell));
      const int fx = CellOf(f[0]) - snap->x0, fz = CellOf(f[2]) - snap->z0;
      for (int dz = -cr; dz <= cr; ++dz)
        for (int dx = -cr; dx <= cr; ++dx) {
          const int x = fx + dx, z = fz + dz;
          if (x < 0 || z < 0 || x >= w || z >= h || float(dx * dx + dz * dz) * kCell * kCell > r * r) continue;
          const uint32_t i = uint32_t(z) * uint32_t(w) + uint32_t(x);
          if (snap->kind[i] != 1 && snap->kind[i] != 3) continue;
          dist[i] = 0, open.push({0.0f, i});
        }
      if (!open.empty()) break;
    }
    size_t reached = 0;
    while (!open.empty()) {
      if (generation.load() != gen) return;  // the level changed
      const auto [d0, i] = open.top();
      open.pop();
      if (d0 > dist[i]) continue;
      ++reached;
      const int x = int(i % uint32_t(w)), z = int(i / uint32_t(w));
      for (int d = 0; d < 8; ++d) {
        const int mx = x + kDx[d], mz = z + kDz[d];
        if (mx < 0 || mz < 0 || mx >= w || mz >= h) continue;
        const uint32_t m = uint32_t(mz) * uint32_t(w) + uint32_t(mx);
        if (snap->kind[m] != 1 && snap->kind[m] != 3) continue;
        if (!(snap->open[m] & (1 << kBack[d]))) continue;  // the step from m into i
        const float c = d0 + StepLen(d) * (snap->kind[i] == 3 ? kSwimCost : 1.0f);
        if (c < dist[m]) dist[m] = c, open.push({c, m});
      }
    }
    reached_total += reached;
    out->to_flag.push_back(std::move(dist));
  }
  if (fresh::On(fresh::kDrive)) TankFields(*snap, *out, gen);
  out->open = std::move(snap->open), out->kind = std::move(snap->kind), out->y = std::move(snap->y);
  if (generation.load() != gen) return;
  {
    std::lock_guard lock(mutex);
    ready = out;
  }
  busy = false;
  REXLOG_INFO("BF bots: the ways to {} flags worked out over {} x {} cells ({} reached in all) in {:.0f} ms",
              out->to_flag.size(), w, h, reached_total,
              std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
}

// The grid's copy for a build, spread over ticks as the periodic save is (SaveStep). In one tick the 386,508 cells of
// Wake Island took 35 to 240 ms every three minutes, and for so long every player stood still. A cell that changes
// meanwhile where the walk has been waits for the next build; a grid that grew past its buckets is walked again.
struct GridCopy {
  std::shared_ptr<Snapshot> snap;
  size_t bucket = 0, buckets = 0;
  int ticks = 0;
  double work_ms = 0, longest_ms = 0;
} grid_copy;

// A share of the copy; true once all of it is there. BF_BOTS_GRID_AT_ONCE=1: all in one tick, as it was.
bool CopyStep() {
  static const bool at_once = [] {
    const char* v = std::getenv("BF_BOTS_GRID_AT_ONCE");
    return v && *v == '1';
  }();
  GridCopy& j = grid_copy;
  const auto t0 = Clock::now();
  auto& cells = j.snap->cells;
  if (j.bucket == 0 || nav.cells.bucket_count() != j.buckets) {
    cells.clear(), cells.reserve(nav.cells.size());
    j.bucket = 0, j.buckets = nav.cells.bucket_count();
  }
  bool whole = true;
  while (j.bucket < j.buckets) {
    for (auto it = nav.cells.cbegin(j.bucket); it != nav.cells.cend(j.bucket); ++it) {
      const NavCell& c = it->second;
      if (c.state != 0)
        cells.push_back({CellX(it->first), CellZ(it->first), c.y, uint8_t(c.state == 2 ? 2 : SwimCell(c) ? 3 : 1), c.open});
    }
    if ((++j.bucket & 255) == 0 && !at_once && MsSince(t0) >= kSaveStepMs) {
      whole = false;
      break;
    }
  }
  const double ms = MsSince(t0);
  j.work_ms += ms, j.longest_ms = std::max(j.longest_ms, ms), ++j.ticks;
  return whole;
}

// The server's thread, each tick: a new build when there is none for this level or the last is kRebuildSeconds old.
void Tick(const std::string& map) {
  if (map.empty() || g.flags.empty() || nav.cells.size() < 1000 || nav.water < -1e8f || busy.load()) return;
  double seconds = kRebuildSeconds;
#if defined(BF_DEV_TOOLS)
  // BF_DEV_GRID_SECONDS=<seconds> (developer builds): a build so often, and each copy's work in the log.
  static const char* const dev_seconds = std::getenv("BF_DEV_GRID_SECONDS");
  if (dev_seconds && *dev_seconds) seconds = std::max(1.0, std::atof(dev_seconds));
#endif
  if (!grid_copy.snap) {
    const auto now = Clock::now();
    if (map == built_map && now - built_at < std::chrono::duration<double>(tank_held_new ? std::min(seconds, 25.0) : seconds)) return;
    tank_held_new = false;
    built_map = map, built_at = now;
    grid_copy = GridCopy{};
    grid_copy.snap = std::make_shared<Snapshot>();
  }
  if (!CopyStep()) return;
#if defined(BF_DEV_TOOLS)
  if (dev_seconds && *dev_seconds)
    REXLOG_INFO("BF bots: the grid's copy ({} cells) over {} ticks: {:.2f} ms of work, {:.2f} ms the most in one tick",
                grid_copy.snap->cells.size(), grid_copy.ticks, grid_copy.work_ms, grid_copy.longest_ms);
#endif
  const std::shared_ptr<Snapshot> snap = std::move(grid_copy.snap);
  if (fresh::rushing::On()) snap->flags = fresh::rushing::Places();  // (ours: Rush, where the tanks go)
  else
    for (const Flag& f : g.flags) snap->flags.push_back({f.pos[0], f.pos[1], f.pos[2]});
  snap->water = nav.water, snap->held = tank_held;
  for (const auto& [key, v] : learn.vehicles)
    if (key.rfind("Sherman|driver", 0) == 0 || key.rfind("chi_ha|driver", 0) == 0)
      for (const auto& [cell, c] : v.cells) snap->driven.push_back({CellX(cell), CellZ(cell)});
  busy = true;
  std::thread(Build, snap, map, generation.load()).detach();
}

// A level change: what was worked out is the old level's.
void Reset() {
  ++generation;
  busy = false;
  grid_copy = GridCopy{};
  built_map.clear();
  tank_held.clear(), tank_held_new = false;
  std::lock_guard lock(mutex);
  ready.reset();
}

// A point about 80 m along the best way from `pos` to flag `flag` (true), or nothing known (false).
bool Waypoint(int flag, const float pos[3], float out[3]) {
  std::shared_ptr<const Fields> f;
  {
    std::lock_guard lock(mutex);
    f = ready;
  }
  if (!f || flag < 0 || size_t(flag) >= f->to_flag.size()) return false;
  const std::vector<float>& dist = f->to_flag[size_t(flag)];
  auto index = [&](int x, int z) -> int64_t {
    x -= f->x0, z -= f->z0;
    return x < 0 || z < 0 || x >= f->w || z >= f->h ? -1 : int64_t(z) * f->w + x;
  };
  // The bot's cell, or the best of its neighbours (it may stand on a cell's edge, or one the grid has blocked).
  int cx = CellOf(pos[0]), cz = CellOf(pos[2]);
  int64_t cur = index(cx, cz);
  if (cur < 0 || !std::isfinite(dist[size_t(cur)])) {
    cur = -1;
    float best = std::numeric_limits<float>::infinity();
    for (int d = 0; d < 8; ++d) {
      const int ax = CellOf(pos[0]) + kDx[d], az = CellOf(pos[2]) + kDz[d];
      const int64_t m = index(ax, az);
      if (m >= 0 && dist[size_t(m)] < best) best = dist[size_t(m)], cur = m, cx = ax, cz = az;
    }
    if (cur < 0) return false;
  }
  for (int step = 0; step < kStepsAhead && dist[size_t(cur)] > 0.0f; ++step) {
    int64_t next = -1;
    float best = dist[size_t(cur)];
    int nx = cx, nz = cz;
    for (int d = 0; d < 8; ++d) {
      if (!(f->open[size_t(cur)] & (1 << d))) continue;
      const int64_t m = index(cx + kDx[d], cz + kDz[d]);
      if (m < 0 || dist[size_t(m)] >= best) continue;
      best = dist[size_t(m)], next = m, nx = cx + kDx[d], nz = cz + kDz[d];
    }
    if (next < 0) break;
    cur = next, cx = nx, cz = nz;
  }
  out[0] = CellCenter(cx), out[1] = f->y[size_t(cur)], out[2] = CellCenter(cz);
  return true;
}
}  // namespace field

// ---- Perception (TekRantGaming, 29 Nov 2026: "A bot should only know what it could reasonably perceive through
// gameplay"). Until then a bot saw every enemy within 12 m whichever way it faced ("as if heard"), never checked its
// field of view again once it had a target (it tracked it all the way round behind itself), took a ray the game could
// not cast for a clear view, fought an enemy lost behind a wall for 2.5 s at the place it was last seen and kept firing
// for half a second into that wall, and spotted, aimed and fired in the same quarter second. A tank's gun saw all
// round, and a pilot knew every enemy soldier near its flag. Now each bot keeps what it knows of each enemy (Bot::
// Contact), built only from:
//   - sight: the cone round where its head points (bot_brain.h), a line of sight by the game's own ray test (the level,
//     its buildings, rocks and trees, the vehicles, other soldiers), awareness built over time; spotted at 1;
//   - sound: gunfire, sprinting and walking, engines, a place with an error, never more than suspicion;
//   - fire: an enemy shooting with its aim on the bot (the way the rounds come from);
//   - callouts: a team mate who spotted an enemy says where, a second or two late and roughly.
// What it saw is remembered (the difficulty's memory) and fades; it is never shot at unseen.
namespace brain = bf1943::botbrain;

// (Ours: made for any skill level, with what the server sets on top. Rush asks for a second one, EvenTune below.)
brain::Tuning MadeTune(int level) {
  brain::Tuning n = brain::ForDifficulty(level);
  if (REXCVAR_GET(bf_bots_fov) > 0) n.fov_h = float(std::clamp(REXCVAR_GET(bf_bots_fov), 30.0, 170.0)) * brain::kPi / 180;
  n.fov_peripheral = std::max(n.fov_peripheral, n.fov_h + 0.5f);
  if (REXCVAR_GET(bf_bots_fov_vertical) > 0) {
    const float v = float(std::clamp(REXCVAR_GET(bf_bots_fov_vertical), 30.0, 170.0)) * brain::kPi / 180;
    n.fov_v_up = v * 0.45f, n.fov_v_down = v * 0.55f;
  }
  if (REXCVAR_GET(bf_bots_view_distance) > 0) {
    n.view_range = float(std::clamp(REXCVAR_GET(bf_bots_view_distance), 10.0, 400.0));
    n.vehicle_range = std::max(n.vehicle_range, n.view_range * 1.8f);
  }
  if (REXCVAR_GET(bf_bots_detect_time) > 0) n.detect_time = float(std::clamp(REXCVAR_GET(bf_bots_detect_time), 0.05, 5.0));
  if (REXCVAR_GET(bf_bots_reaction_ms) > 0) {
    const float r = float(std::clamp(REXCVAR_GET(bf_bots_reaction_ms), 50, 3000)) / 1000.0f;
    n.reaction_max = r + (n.reaction_max - n.reaction_min), n.reaction_min = r;
  }
  const float acc = float(std::clamp(REXCVAR_GET(bf_bots_accuracy), 0.1, 10.0));
  n.aim_error /= acc, n.aim_swing /= acc, n.aim_floor /= acc;
  if (REXCVAR_GET(bf_bots_turn_rate) > 0) n.turn_rate = float(std::clamp(REXCVAR_GET(bf_bots_turn_rate), 0.5, 20.0));
  if (REXCVAR_GET(bf_bots_memory) > 0) n.memory = float(std::clamp(REXCVAR_GET(bf_bots_memory), 0.5, 120.0));
  const float hear = float(std::clamp(REXCVAR_GET(bf_bots_hearing), 0.0, 5.0));
  n.hear_gunfire *= hear, n.hear_sprint *= hear, n.hear_walk *= hear, n.hear_vehicle *= hear;
  if (REXCVAR_GET(bf_bots_aggression) >= 0) n.aggression = float(std::clamp(REXCVAR_GET(bf_bots_aggression), 0.0, 1.0));
  if (REXCVAR_GET(bf_bots_cover) >= 0) n.cover_use = float(std::clamp(REXCVAR_GET(bf_bots_cover), 0.0, 1.0));
  n.engage_range = float(std::clamp(REXCVAR_GET(bf_bots_engage_range), 0.3, 3.0));
  n.use_equipment = REXCVAR_GET(bf_bots_equipment);
  return n;
}
const brain::Tuning& Tune() {
  static brain::Tuning t = brain::ForDifficulty(1);
  static Clock::time_point at{};
  const auto now = Clock::now();
  if (at != Clock::time_point{} && now - at < std::chrono::seconds(5)) return t;
  at = now;
  const brain::Tuning n = MadeTune(REXCVAR_GET(bf_bots_difficulty));
  if (n.level != t.level || n.fov_h != t.fov_h || n.view_range != t.view_range || n.memory != t.memory)
    REXLOG_INFO("BF bots: skill level {} (field of view {:.0f} by {:.0f} degrees, {:.0f} m; spotting {:.2f} s; reaction {:.2f} "
                "to {:.2f} s; aim error {:.3f} rad, turn {:.1f} rad/s; memory {:.0f} s; gunfire heard to {:.0f} m; "
                "aggression {:.2f}, cover {:.2f})",
                n.level, n.fov_h * 180 / brain::kPi, (n.fov_v_up + n.fov_v_down) * 180 / brain::kPi, n.view_range,
                n.detect_time, n.reaction_min, n.reaction_max, n.aim_error, n.turn_rate, n.memory, n.hear_gunfire,
                n.aggression, n.cover_use);
  t = n;
  return t;
}
// Ours: a Regular bot's values, whatever skill was chosen. In Rush the bots have them among themselves (bots_rush.inc, Among).
const brain::Tuning& EvenTune() {
  static brain::Tuning t = brain::ForDifficulty(1);
  static Clock::time_point at{};
  const auto now = Clock::now();
  if (at == Clock::time_point{} || now - at >= std::chrono::seconds(5)) at = now, t = MadeTune(1);
  return t;
}
bool LogSight() {
  static const bool env = [] {
    const char* v = std::getenv("BF_BOT_PERCEPTION");
    return v && *v == '1';
  }();
  return env || REXCVAR_GET(bf_bots_log_perception);
}

// What every soldier on the server shows the others this tick (BuildActors, once a tick): where it is (its vehicle's
// place when it sits in one), how it moves, whether it fires or sprints, where it aims (a human's input; a bot's own).
struct Actor {
  uint32_t player = 0, soldier = 0, vehicle = 0;
  int team = 0;
  bool human = false;
  brain::Kind kind = brain::Kind::kInfantry;
  float pos[3] = {}, vel[3] = {};
  float speed = 0;
  bool firing = false, sprinting = false, aim_known = false;
  float aim_yaw = 0, aim_pitch = 0;
  float vehicle_yaw = 0;
  bool vehicle_still = false;  // its vehicle has stood for 2 s
  bool crouched = false;       // a human that toggled its pose down (ChangePose), as far as its presses tell
};
std::vector<Actor> actors;
struct ActorTrack {
  float pos[3] = {};
  Clock::time_point at{}, moved_at{};
  float vel[3] = {};
  Clock::time_point fired_at{};
  uint32_t soldier = 0;
  bool pose_held = false, crouched = false;
};
std::unordered_map<uint32_t, ActorTrack> actor_tracks;  // by player
brain::Kind KindOfVehicle(const uint8_t* base, uint32_t vehicle) {
  const std::string n = VehicleName(base, vehicle);
  if (IsTank(n)) return brain::Kind::kArmor;
  if (IsPlane(n)) return brain::Kind::kPlane;
  if (n.find("omber") != std::string::npos) return brain::Kind::kPlane;  // ours: Large Conquest's two and the air raid's, which bots do not fly
  return brain::Kind::kLight;
}
void BuildActors(PPCContext& ctx, uint8_t* base, const std::vector<uint32_t>& listed, Clock::time_point now) {
  actors.clear();
  std::unordered_map<uint32_t, const Bot*> bots;
  for (const Bot& b : g.bots) bots[b.player] = &b;
  for (uint32_t p : listed) {
    if (!Readable(p, 0x220)) continue;
    const uint32_t so = Load32(base, p + 288);
    if (!so || !Readable(so, 0x140)) continue;
    Actor a;
    a.player = p, a.soldier = so, a.team = int(Load32(base, p + 48));
    if (a.team != 1 && a.team != 2) continue;
    const auto bit = bots.find(p);
    a.human = bit == bots.end();
    const uint32_t ctl = Load32(base, p + 312);
    if (ctl && ctl != so && Readable(ctl, 0x20)) a.vehicle = ctl, a.kind = KindOfVehicle(base, ctl);
    if (!CachedPosition(ctx, base, a.vehicle ? a.vehicle : so, a.pos)) continue;
    ActorTrack& tr = actor_tracks[p];
    const double el = std::chrono::duration<double>(now - tr.at).count();
    if (tr.at == Clock::time_point{} || el > 2.0) {
      std::copy(a.pos, a.pos + 3, tr.pos), tr.at = now, tr.moved_at = now;
      tr.vel[0] = tr.vel[1] = tr.vel[2] = 0;
    } else if (el >= 0.25) {
      for (int i = 0; i < 3; ++i) tr.vel[i] = float((a.pos[i] - tr.pos[i]) / el);
      if (Dist2D(a.pos, tr.pos) > 0.3f) tr.moved_at = now;
      std::copy(a.pos, a.pos + 3, tr.pos), tr.at = now;
    }
    std::copy(tr.vel, tr.vel + 3, a.vel);
    a.speed = std::sqrt(a.vel[0] * a.vel[0] + a.vel[2] * a.vel[2]);
    a.vehicle_still = a.vehicle && now - tr.moved_at > std::chrono::seconds(2);
    if (a.vehicle) Heading(ctx, base, a.vehicle, &a.vehicle_yaw);
    if (a.human) {
      const uint32_t in = Load32(base, p + 280), st = in && Readable(in, 360) ? Load32(base, in + 352) : 0;
      if (st && Readable(st, 176)) {
        if (LoadF(base, st + 8 + 4 * 7) > 0.5f) tr.fired_at = now;
        a.sprinting = !a.vehicle && (base[st + 125] & 0x40);
        // Crouched: the input concepts' names (the EIA table in the image, in enum order: Fire 7, Zoom 11, Jump 12,
        // ChangeVehicle 13, ChangePose 15, ToggleParachute 17 ... SelectWeapon1 30, as the bots' own presses found
        // them) make ChangePose concept 15, a toggle (byte +126, bit 0x80). Each press flips it; a new soldier, a
        // vehicle or a sprint stands it up. 29 Nov 2026: so a player crouched behind a low wall is looked for at a
        // crouching soldier's height, not 1.5 m.
        const bool pose = (base[st + 126] & 0x80) != 0;
        if (tr.soldier != so) tr.soldier = so, tr.crouched = false;
        if (pose && !tr.pose_held) tr.crouched = !tr.crouched;
        tr.pose_held = pose;
        if (a.vehicle || a.sprinting) tr.crouched = false;
        a.crouched = tr.crouched;
        a.aim_yaw = LoadF(base, st + 136), a.aim_pitch = LoadF(base, st + 140);
        a.aim_known = std::isfinite(a.aim_yaw) && std::isfinite(a.aim_pitch);
      }
    } else {
      const Bot& b = *bit->second;
      if (now - b.fired_at < std::chrono::milliseconds(150)) tr.fired_at = now;
      a.sprinting = !a.vehicle && b.sprint;
      a.aim_yaw = b.yaw, a.aim_pitch = b.pitch, a.aim_known = true;
    }
    a.firing = now - tr.fired_at < std::chrono::milliseconds(300);
    actors.push_back(a);
  }
  // Every vehicle's place this tick (the bots' Dodge round parked ones; one read each, kept in the tick's cache).
  {
    std::vector<uint32_t> vs;
    {
      std::lock_guard lock(g.mutex);
      vs.assign(g.vehicles.begin(), g.vehicles.end());
    }
    float vp[3];
    for (uint32_t v : vs) CachedPosition(ctx, base, v, vp);
  }
  if (actor_tracks.size() > 256) actor_tracks.clear();
}
// The scenario test's stand-in enemy (BF_BOT_SCENARIO, developer builds): a bot of the observer's own side that the
// observer takes for an enemy (both spawn together, so a test needs no walk across the map).
uint32_t g_scn_observer = 0, g_scn_puppet = 0;
bool Hostile(uint32_t me, int my_team, const Actor& a) {
  if (a.player == me) return false;
  if (me == g_scn_observer && a.player == g_scn_puppet && g_scn_puppet) return true;
  return a.team != my_team;
}
const Actor* ActorOf(uint32_t player) {
  for (const Actor& a : actors)
    if (a.player == player) return &a;
  return nullptr;
}

#include <bf/reborn/game/bots_eyes.inc>  // ours

// The sight rays' time left this tick (ms; the perception's own budget, BotsTickImpl sets it).
double g_sight_ms_left = 0;
constexpr double kSightMsPerTick = 0.5;
// How much of a target the eyes reach: 0 nothing, 1 the head only (over a wall, round a corner), 2 more. By the game's
// ray test from the bot's eyes: a soldier's chest, head and hips, each ray stopping 0.6 m short of its point (the target's
// own body); a vehicle's hull, where a hit within 3.5 m of its middle is the vehicle itself. A ray that could not be cast
// counts as nothing seen (fail closed). -1: out of this tick's budget.
// `skip`: the rays start that far from the eyes toward the target (out of the bot's own vehicle's hull: a tank's 3.5 m,
// a plane's 6 m; the ray test leaves out only the bot's own soldier).
int SightOf(PPCContext& ctx, uint8_t* base, uint32_t soldier, const float eye_in[3], const Actor& a, float skip = 0.0f,
            bool must = false) {
  if (g_sight_ms_left <= 0 && !must) return -1;
  float eye[3] = {eye_in[0], eye_in[1], eye_in[2]};
  if (skip > 0.0f) {
    const float d[3] = {a.pos[0] - eye[0], a.pos[1] + 1.1f - eye[1], a.pos[2] - eye[2]};
    const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (len <= skip + 1.0f) return 2;  // (right against its vehicle)
    for (int i = 0; i < 3; ++i) eye[i] += d[i] / len * skip;
  }
  const double before = g.ray_ms;
  int seen = 0;
  if (a.vehicle) {
    const float mid[3] = {a.pos[0], a.pos[1] + 1.2f, a.pos[2]};
    float f = 1.0f, hit[3] = {};
    bool failed = false;
    const bool got = Ray(ctx, base, soldier, eye, mid, &f, hit, &failed);
    if (!failed) {
      const float d[3] = {hit[0] - mid[0], hit[1] - mid[1], hit[2] - mid[2]};
      seen = !got || f >= 0.995f || d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < 3.5f * 3.5f ? 2 : 0;
    }
  } else {
    const float k = a.crouched ? 0.65f : 1.0f;  // (a crouching soldier's chest, head and hips)
    // Far off (over 60 m) the chest and head only: a ray less for the many far looks (the hips barely matter there).
    const float far_d = Dist2D(eye, a.pos);
    for (const float h0 : {1.1f, 1.5f, 0.7f}) {
      if (h0 == 0.7f && far_d > 60.0f) break;
      const float h = h0 * k;
      const float aim[3] = {a.pos[0], a.pos[1] + h, a.pos[2]};
      const float d[3] = {aim[0] - eye[0], aim[1] - eye[1], aim[2] - eye[2]};
      const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
      bool clear = len < 0.8f;
      if (!clear) {
        // The ray goes to the point itself; a hit within 0.75 m of it is the target's own body (a wall nearer it than
        // that counts as seen past). 29 Nov 2026, the client test: a real player's soldier on the server is wider than
        // a bot's, and the rays that stopped 0.6 m short of it hit it, so bots did not see a player 4 to 12 m away.
        float f = 1.0f, hit[3] = {};
        bool failed = false;
        const bool got = Ray(ctx, base, soldier, eye, aim, &f, hit, &failed);
        const float e[3] = {hit[0] - aim[0], hit[1] - aim[1], hit[2] - aim[2]};
        clear = !failed && (!got || f >= 0.999f || e[0] * e[0] + e[1] * e[1] + e[2] * e[2] < 0.75f * 0.75f);
      }
      if (clear) {
        seen = h0 == 1.5f ? 1 : 2;
        break;
      }
    }
  }
  g_sight_ms_left -= g.ray_ms - before;
  return seen;
}

// Sight between two soldiers on foot is about the same both ways (eyes at the same height, the same walls between):
// a look's answer is kept for the pair 0.3 s while neither has moved 0.75 m, and the other one's look then costs no ray
// (62 bots on Guadalcanal, 29 Nov 2026: the sight rays' budget ran out and bots late in the tick never saw anything).
struct SightMemo {
  int sight = 0;
  float a[3], b[3];
  Clock::time_point at{};
};
std::unordered_map<uint64_t, SightMemo> sight_memo;
uint64_t PairKey(uint32_t p, uint32_t q) { return p < q ? (uint64_t(p) << 32) | q : (uint64_t(q) << 32) | p; }
int LookAt(PPCContext& ctx, uint8_t* base, uint32_t soldier, uint32_t me, const float my_pos[3], const float eye[3],
           const Actor& a, float skip, bool must, Clock::time_point now) {
  const bool pair = skip == 0.0f && !a.vehicle;  // (from a seat, or at a vehicle: not the same both ways)
  const uint64_t key = PairKey(me, a.player);
  // (Its target and the other must look always get rays of their own: a shared answer up to 0.3 s old let bots take
  // a target that had just stepped behind cover, 8.8% of targets in run sight_wake2.)
  if (pair && !must) {
    const auto it = sight_memo.find(key);
    if (it != sight_memo.end() && now - it->second.at < fresh::MemoTime(it->second.sight, Dist2D(my_pos, a.pos))) {
      const SightMemo& m = it->second;
      const float* mine = me < a.player ? m.a : m.b;
      const float* theirs = me < a.player ? m.b : m.a;
      if (Dist2D(mine, my_pos) < 0.75f && Dist2D(theirs, a.pos) < 0.75f) return m.sight;
    }
  }
  const int r = SightOf(ctx, base, soldier, eye, a, skip, must);
  if (pair && r >= 0) {
    if (sight_memo.size() > 4096) sight_memo.clear();
    SightMemo& m = sight_memo[key];
    m.sight = r, m.at = now;
    std::copy(my_pos, my_pos + 3, me < a.player ? m.a : m.b);
    std::copy(a.pos, a.pos + 3, me < a.player ? m.b : m.a);
  }
  return r;
}

// Team mates' callouts: an enemy a bot spotted, said to its side (heard by bots within 90 m of the place), from
// `from` (a second or two after it was seen: a word takes time) until 8 s after.
struct Callout {
  uint32_t enemy = 0;
  float pos[3] = {};
  Clock::time_point from{}, until{};
  brain::Kind kind = brain::Kind::kInfantry;
};
std::vector<Callout> callouts[3];

// The perception's counters for the audit line (since the start).
struct SightStats {
  int spotted = 0, by_sight = 0, after_sound = 0, after_fire = 0, after_callout = 0, lost = 0, forgotten = 0;
  double time_to_spot = 0;
  int spot_timed = 0;
  int heard = 0, shot_at = 0, told = 0;
  int behind_checked = 0;  // enemies behind a bot (outside its peripheral view) when it looked: never a ray, never seen
  int starved = 0;         // looks the tick's ray budget did not allow
} sight_stats;

Bot::Contact* FindContact(Bot& bot, uint32_t player) {
  for (Bot::Contact& c : bot.contacts)
    if (c.player == player) return &c;
  return nullptr;
}
Bot::Contact& NoteContact(Bot& bot, const Actor& a) {
  if (Bot::Contact* c = FindContact(bot, a.player)) {
    c->soldier = a.soldier, c->vehicle = a.vehicle, c->kind = uint8_t(a.kind);
    return *c;
  }
  if (bot.contacts.size() >= 12) {  // the least known goes
    auto least = std::min_element(bot.contacts.begin(), bot.contacts.end(),
                                  [](const Bot::Contact& x, const Bot::Contact& y) { return x.awareness < y.awareness; });
    bot.contacts.erase(least);
  }
  Bot::Contact c;
  c.player = a.player, c.soldier = a.soldier, c.vehicle = a.vehicle, c.kind = uint8_t(a.kind);
  bot.contacts.push_back(c);
  return bot.contacts.back();
}
void Jitter(const float at[3], float err, float out[3]) {
  const float ang = Rand01() * 2 * kPi, r = err * std::sqrt(Rand01());
  out[0] = at[0] + std::cos(ang) * r, out[1] = at[1], out[2] = at[2] + std::sin(ang) * r;
}

// One look round (Think, 4 times a second; TankTick and PlaneTick from their seats): the bot's contacts brought up to
// date. `eye`, `view_yaw` and `view_pitch`: where its head is and points (a tank's gun sight, a plane's nose). `wide`
// widens the cone (a tank's or a plane's view: the third person camera a player has there).
void Perceive(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t soldier, const float eye[3], float view_yaw,
              float view_pitch, Clock::time_point now, float wide = 1.0f, float range = 1.0f, float skip = 0.0f) {
  brain::Tuning plain = Tune();
  fresh::Sharpen(plain);
  brain::Tuning among = plain;
  const bool two = fresh::rushing::Among(among, int(Load32(base, bot.player + 48)));  // ours: Rush, its eyes for other bots
  for (brain::Tuning* t : {&plain, &among}) {
    t->fov_h = std::min(t->fov_h * wide, 2 * kPi), t->fov_peripheral = std::min(t->fov_peripheral * wide, 2 * kPi);
    t->view_range *= range, t->vehicle_range *= range;
  }
  const auto eyes_for = [&](const Actor& a) -> const brain::Tuning& { return two && !fresh::rushing::Real(a) ? among : plain; };
  const float dt = bot.perceived_at == Clock::time_point{}
                       ? 0.25f
                       : std::clamp(std::chrono::duration<float>(now - bot.perceived_at).count(), 0.0f, 0.6f);
  bot.perceived_at = now;
  const int team = int(Load32(base, bot.player + 48));
  bot.under_fire = std::max(0.0f, bot.under_fire - 0.35f * dt);
  // Candidates for a look: enemies in the cone, by how quickly they would be noticed; the bot's target and the
  // spotted ones first. At most 4 lines of sight a look (and the tick's budget).
  struct Cand {
    const Actor* a;
    float rate;
    brain::Bearing b;
    brain::Cues cues;
  };
  std::vector<Cand> cands;
  for (const Actor& a : actors) {
    if (!Hostile(bot.player, team, a)) continue;
    const brain::Tuning& t = eyes_for(a);
    const float aim_pt[3] = {a.pos[0], a.pos[1] + (a.vehicle ? 1.2f : 1.1f), a.pos[2]};
    const brain::Bearing b = brain::BearingTo(eye, view_yaw, view_pitch, aim_pt);
    if (b.dist > std::max(t.vehicle_range, t.hear_gunfire * 2) + 10.0f) continue;
    brain::Cues cues;
    cues.moving = a.speed > 1.0f, cues.sprinting = a.sprinting, cues.firing = a.firing, cues.vehicle = a.vehicle != 0;
    cues.crouched = a.crouched;
    // Aimed at the bot: the angle between its aim and the way to the bot's chest within the bot's size at that range.
    if (a.aim_known && !a.vehicle && b.dist > 1.0f) {
      const float to_me_yaw = YawTo(a.pos, eye);
      const float to_me_pitch = std::atan2(eye[1] - 0.4f - (a.pos[1] + 1.6f), std::max(Dist2D(a.pos, eye), 0.1f));
      const float tol = std::atan2(1.2f, b.dist) + 0.03f;
      cues.aiming_at_me = std::fabs(WrapAngle(a.aim_yaw - to_me_yaw)) < tol && std::fabs(a.aim_pitch - to_me_pitch) < tol * 1.5f;
    }
    // Sounds: gunfire (a vehicle's gun twice as far), feet, an engine. A place with an error, never better than
    // suspicion; no ray.
    float heard = 0;
    const char* what = nullptr;
    if (cues.firing) {
      const float r = t.hear_gunfire * (a.vehicle ? 2.0f : 1.0f);
      if (b.dist < r) heard = brain::HearLevel(b.dist, r), what = "gunfire";
    }
    if (what && !(cues.firing && cues.aiming_at_me)) heard *= 0.85f;  // (a far shot: hardly more than a glance)
    if (!what && !a.vehicle && a.speed > 1.0f) {
      const float r = a.sprinting ? t.hear_sprint : t.hear_walk;
      if (b.dist < r) heard = brain::HearLevel(b.dist, r), what = a.sprinting ? "running feet" : "footsteps";
    }
    if (!what && a.vehicle && a.kind != brain::Kind::kPlane && a.speed > 1.5f && b.dist < t.hear_vehicle)
      heard = brain::HearLevel(b.dist, t.hear_vehicle), what = "an engine";
    if (!what && a.kind == brain::Kind::kPlane && b.dist < t.hear_vehicle * 3)
      heard = brain::HearLevel(b.dist, t.hear_vehicle * 3), what = "a plane";
    // Shot at: the rounds' crack and their way, as a player feels them.
    if (cues.firing && cues.aiming_at_me && b.dist < t.hear_gunfire * 1.5f) {
      bot.under_fire = std::min(1.0f, bot.under_fire + 0.35f);
      bot.under_fire_at = now, bot.fire_real = fresh::rushing::Real(a);
      Jitter(a.pos, brain::HearError(t, b.dist) * 0.6f, bot.fire_from);
      heard = std::max(heard, brain::kHearCap), what = "fire coming its way";
      ++sight_stats.shot_at;
    }
    if (what && heard > 0) {
      Bot::Contact& c = NoteContact(bot, a);
      const bool fresh = c.awareness < 0.2f && !c.spotted;
      c.awareness = std::max(c.awareness, c.spotted ? c.awareness : std::min(heard, brain::kHearCap));
      // The heard place: a new guess each time, but one heard again within 1.5 s moves toward it (the same shooter
      // firing on: the guess gets better, it does not jump about).
      float guess[3];
      Jitter(a.pos, brain::HearError(t, b.dist), guess);
      if (now - c.heard_at < std::chrono::milliseconds(1500))
        for (int i = 0; i < 3; ++i) c.heard_pos[i] = 0.7f * c.heard_pos[i] + 0.3f * guess[i];
      else
        std::copy(guess, guess + 3, c.heard_pos);
      c.heard_at = now;
      if (fresh) {
        c.cause = what, c.told = false;
        ++sight_stats.heard;
        if (LogSight())
          REXLOG_INFO("BF bots sight: {} hears {} {:.0f} m away, {:.0f} degrees off its view (the place to {:.0f} m): "
                      "turns to look",
                      bot.name, what, b.dist, b.off_h * 180 / kPi, brain::HearError(t, b.dist));
      }
    }
    const brain::Zone z = brain::ViewZone(t, b, cues.vehicle);
    if (z == brain::Zone::kNone) {
      if (Bot::Contact* c = FindContact(bot, a.player)) c->visible = false;
      if (b.off_h > t.fov_peripheral * 0.5f && b.dist < 30.0f) ++sight_stats.behind_checked;
      continue;
    }
    float rate = fresh::SideRate(brain::VisualRate(t, b, cues), t, b, cues);
    if (rate <= 0) {
      if (Bot::Contact* c = FindContact(bot, a.player)) c->visible = false;
      continue;
    }
    const Bot::Contact* known = FindContact(bot, a.player);
    if (a.player == bot.target) rate += 100.0f;               // its target first
    else if (known && known->spotted) rate += 50.0f;          // then what it already knows
    cands.push_back({&a, rate, b, cues});
  }
  std::sort(cands.begin(), cands.end(), [](const Cand& x, const Cand& y) { return x.rate > y.rate; });
  // Its target and one other enemy it has spotted are looked at whatever the tick's budget (a fight never goes blind
  // for want of rays); others as the budget allows. At most 3 looks.
  int looks = 0, musts = 0;
  const float my_pos[3] = {eye[0], eye[1] - 1.6f, eye[2]};
  for (const Cand& cd : cands) {
    const Actor& a = *cd.a;
    const brain::Tuning& t = eyes_for(a);
    Bot::Contact* existing = FindContact(bot, a.player);
    if (looks >= fresh::LooksAThought()) {
      if (existing) existing->visible = false;
      continue;
    }
    const bool must = musts < 2 && (a.player == bot.target || (existing && existing->spotted)) || fresh::CloseBy(cd.b.dist, musts);
    if (must) ++musts;
    const int sight = LookAt(ctx, base, soldier, bot.player, my_pos, eye, a, skip, must, now);
    if (sight < 0) {  // out of the tick's budget: what it saw a moment ago holds a moment
      ++sight_stats.starved;
      if (existing && now - existing->seen_at > std::chrono::milliseconds(250)) existing->visible = false;
      continue;
    }
    ++looks;
    if (sight == 0) {
      if (existing) existing->visible = false;
      continue;
    }
    Bot::Contact& c = existing ? *existing : NoteContact(bot, a);
    const float before = c.awareness;
    const bool was_visible = c.visible;
    c.visible = true, c.partial = sight == 1;
    if (!was_visible) c.first_in_sight = now;
    std::copy(a.pos, a.pos + 3, c.seen_pos), c.seen_at = now, c.seen_yaw = a.vehicle_yaw;
    if (!c.cause || !*c.cause) c.cause = "sight";
    const float rate = fresh::SideRate(brain::VisualRate(t, cd.b, cd.cues), t, cd.b, cd.cues) * (sight == 1 ? 0.4f : 1.0f);
    c.awareness = std::min(1.2f, c.awareness + rate * dt);
    if (c.awareness >= 1.0f && !c.spotted) {
      c.spotted = true, c.spotted_at = now;
      // Surprise: an enemy it had no word of is answered slower than one it was looking for.
      const float surprise = before < 0.3f ? 1.0f : before < 0.6f ? 0.5f : 0.2f;
      c.react_at = now + std::chrono::milliseconds(int(1000 * brain::ReactionDelay(t, surprise, Rand01())));
      ++sight_stats.spotted;
      const std::string cause = c.cause ? c.cause : "sight";
      if (cause == "sight") ++sight_stats.by_sight;
      else if (cause == "fire coming its way") ++sight_stats.after_fire;
      else if (c.told) ++sight_stats.after_callout;
      else ++sight_stats.after_sound;
      const double tts = std::chrono::duration<double>(now - c.first_in_sight).count();
      sight_stats.time_to_spot += tts, ++sight_stats.spot_timed;
      if (LogSight())
        REXLOG_INFO("BF bots sight: {} spots {} ({}) {:.0f} m away, {:.0f} degrees off its view{}, after {:.2f} s in sight "
                    "(first noticed by {}); fires in {:.2f} s at the earliest",
                    bot.name, PlayerName(base, a.player), brain::KindName(a.kind), cd.b.dist, cd.b.off_h * 180 / kPi,
                    sight == 1 ? " (its head only)" : "", tts, cause,
                    std::chrono::duration<double>(c.react_at - now).count());
      // Its word to its side.
      if (team == 1 || team == 2) {
        auto& list = callouts[team];
        list.erase(std::remove_if(list.begin(), list.end(), [&](const Callout& o) { return o.until < now || o.enemy == a.player; }),
                   list.end());
        if (list.size() < 48) {
          Callout co;
          co.enemy = a.player, co.kind = a.kind;
          Jitter(a.pos, 4.0f, co.pos);
          co.from = now + std::chrono::milliseconds(1000 + int(Rand01() * 1000));
          co.until = now + std::chrono::seconds(8);
          list.push_back(co);
        }
      }
    }
  }
  // Callouts heard (its side's, near it): the enemy's rough place, suspicion only.
  if (team == 1 || team == 2) {
    for (const Callout& co : callouts[team]) {
      if (now < co.from || now > co.until || Dist2D(co.pos, eye) > 90.0f) continue;
      const Actor* a = ActorOf(co.enemy);
      if (!a) continue;
      Bot::Contact& c = NoteContact(bot, *a);
      if (c.spotted || c.awareness >= brain::kCalloutCap || now - c.heard_at < std::chrono::seconds(2)) continue;
      if (c.awareness < 0.1f) {
        c.cause = "a team mate's callout", c.told = true;
        ++sight_stats.told;
      }
      c.awareness = std::max(c.awareness, brain::kCalloutCap * 0.8f);
      std::copy(co.pos, co.pos + 3, c.heard_pos), c.heard_at = now;
    }
  }
  // Out of sight: awareness fades (not under what a recent sound gave); a spotted enemy stays known while its last
  // seen place is remembered; forgotten after that.
  for (auto it = bot.contacts.begin(); it != bot.contacts.end();) {
    Bot::Contact& c = *it;
    const Actor* a = ActorOf(c.player);
    if (!a || !Hostile(bot.player, team, *a)) {  // dead, gone or changed sides
      it = bot.contacts.erase(it);
      continue;
    }
    const brain::Tuning& t = eyes_for(*a);
    if (!c.visible) {
      const float floor = now - c.heard_at < std::chrono::seconds(2) ? 0.3f : 0.0f;
      c.awareness = std::max(floor, c.awareness - t.awareness_decay * dt);
      const auto last = std::max(c.seen_at, c.heard_at);
      if (c.spotted && now - c.seen_at > std::chrono::milliseconds(300) && c.seen_at != Clock::time_point{} &&
          now - c.seen_at < std::chrono::milliseconds(600) && LogSight())
        REXLOG_INFO("BF bots sight: {} loses sight of {} ({:.0f} m): its last seen place kept {:.0f} s", bot.name,
                    PlayerName(base, c.player), Dist2D(eye, c.seen_pos), t.memory);
      if (now - last > std::chrono::duration<float>(t.memory) || (c.awareness <= 0.0f && !c.spotted)) {
        if (c.spotted) ++sight_stats.forgotten;
        it = bot.contacts.erase(it);
        continue;
      }
      if (c.spotted && now - c.seen_at > std::chrono::duration<float>(t.memory)) c.spotted = false;
    }
    ++it;
  }
}

// The enemy to fight: a spotted one in sight now; the one it fights already unless another is much nearer or is
// shooting at it. Null: none in sight.
// `armor_ok`: it has something that hurts a tank (a tank comes first then; without it, any soldier in sight does).
Bot::Contact* PickTarget(Bot& bot, const float pos[3], bool armor_ok = true) {
  Bot::Contact* best = nullptr;
  float best_score = 1e9f;
  for (Bot::Contact& c : bot.contacts) {
    if (!c.spotted || !c.visible) continue;
    const Actor* a = ActorOf(c.player);
    if (!a) continue;
    float score = Dist2D(pos, a->pos);
    if (c.player == bot.target) score *= 0.6f;
    if (a->firing) score *= 0.8f;
    if (a->kind == brain::Kind::kPlane) score += 80.0f;  // a plane only when nothing else is there
    if (a->kind == brain::Kind::kArmor) score = armor_ok ? score * 0.6f : score + 60.0f;
    if (score < best_score) best_score = score, best = &c;
  }
  return best;
}

// Whether a soldier can walk straight from a to b over the grid: every cell the line crosses (sampled every 0.7 m)
// known walkable ground (not water), each step from one to the next open in the grid and under 1 m of rise, and a
// diagonal step's two corner cells walkable too (no corner cut). Grid only, no rays.
// A vehicle within r metres (and 4 m up or down) of pos: B there gets the soldier into it, not a melee swing.
bool VehicleNear(PPCContext& ctx, uint8_t* base, const float pos[3], float r) {
  std::vector<uint32_t> vs;
  {
    std::lock_guard lock(g.mutex);
    vs.assign(g.vehicles.begin(), g.vehicles.end());
  }
  for (uint32_t v : vs) {
    float vp[3];
    if (CachedPosition(ctx, base, v, vp) && Dist2D(pos, vp) < r && std::fabs(vp[1] - pos[1]) < 4.0f) return true;
  }
  return false;
}

// A soldier on foot (not `self`) within 0.9 m across of p and 2 m up or down: what a ray at the waist hit may be them.
// (bots2-0486, film_wire10: at the base at a match's start, a team mate in front of a bot came back as "something low
// in its way"; the swing's check 3 s on found the way clear, as the mate had gone, and counted a fence broken.)
bool SoldierAt(const float p[3], uint32_t self) {
  for (const Actor& a : actors)
    if (a.soldier && a.soldier != self && !a.vehicle && Dist2D(a.pos, p) < 0.9f && std::fabs(a.pos[1] - p[1]) < 2.0f)
      return true;
  return false;
}

// The same, for a ray from p along (dx, dz) that hit at `dist`.
bool SoldierAhead(const float p[3], float dx, float dz, float dist, uint32_t self) {
  const float at[3] = {p[0] + dx * dist, p[1], p[2] + dz * dist};
  return SoldierAt(at, self);
}

bool LineWalkable(const float a[3], const float b[3]) {
  const float len = Dist2D(a, b);
  if (len < 0.5f) return true;
  if (len > 24.0f) return false;
  const int n = int(len / 0.7f) + 1;
  int px = CellOf(a[0]), pz = CellOf(a[2]);
  const auto first = nav.cells.find(CellKey(px, pz));
  if (first == nav.cells.end()) return false;
  float py = first->second.y;
  for (int i = 1; i <= n; ++i) {
    const float t = float(i) / float(n);
    const int cx = CellOf(a[0] + (b[0] - a[0]) * t), cz = CellOf(a[2] + (b[2] - a[2]) * t);
    if (cx == px && cz == pz) continue;
    const int dx = cx - px, dz = cz - pz;
    if (std::abs(dx) > 1 || std::abs(dz) > 1) return false;
    const auto c = nav.cells.find(CellKey(cx, cz));
    if (c == nav.cells.end() || c->second.state != 1 || SwimCell(c->second) || std::fabs(c->second.y - py) > 1.0f) return false;
    int d = -1;
    for (int k = 0; k < 8; ++k)
      if (kDx[k] == dx && kDz[k] == dz) d = k;
    const auto from = nav.cells.find(CellKey(px, pz));
    if (d < 0 || from == nav.cells.end() || !(from->second.open & (1 << d))) return false;
    if (dx && dz) {
      const auto c1 = nav.cells.find(CellKey(px + dx, pz)), c2 = nav.cells.find(CellKey(px, pz + dz));
      if (c1 == nav.cells.end() || c1->second.state != 1 || c2 == nav.cells.end() || c2->second.state != 1) return false;
    }
    px = cx, pz = cz, py = c->second.y;
  }
  return true;
}

// A turn (radians, 0 none) that takes a walker round what is in its way: a vehicle within 9 m ahead (60 degrees either
// side of its way) or one driving at it within 18 m, then a team mate within 1.5 m ahead. Away from the obstacle's
// side, more the nearer it is.
float Dodge(const float pos[3], float want, uint32_t self, int team, uint32_t except = 0) {
  float turn = 0.0f, worst = 0.0f;
  std::vector<uint32_t> vs;
  {
    std::lock_guard lock(g.mutex);
    vs.assign(g.vehicles.begin(), g.vehicles.end());
  }
  for (const Actor& a : actors) {  // (the moving ones: driven)
    if (!a.vehicle || a.player == self || a.speed < 2.0f || a.vehicle == except) continue;
    const float d = Dist2D(pos, a.pos);
    if (d > 18.0f || d < 0.5f) continue;
    // Coming at it: its way points within 0.5 rad of the bot.
    const float heading = std::atan2(-a.vel[0], a.vel[2]);
    if (std::fabs(WrapAngle(YawTo(a.pos, pos) - heading)) > 0.5f) continue;
    const float side = WrapAngle(YawTo(pos, a.pos) - want);
    const float w = 1.0f - d / 18.0f;
    if (w > worst) worst = w, turn = (side > 0 ? -1.0f : 1.0f) * (0.9f + 0.6f * w);
  }
  if (turn != 0.0f) return turn;
  for (uint32_t v : vs) {
    if (v == except) continue;  // (ours: the one it goes to)
    const auto it = tick_positions.find(v);
    if (it == tick_positions.end()) continue;  // (only those placed this tick: no new reads of every vehicle)
    const float vp[3] = {it->second[0], it->second[1], it->second[2]};
    const float d = Dist2D(pos, vp);
    if (d > 9.0f || std::fabs(vp[1] - pos[1]) > 3.0f) continue;
    const float side = WrapAngle(YawTo(pos, vp) - want);
    if (std::fabs(side) > 1.05f) continue;
    const float w = 1.0f - d / 9.0f;
    if (w > worst) worst = w, turn = (side > 0 ? -1.0f : 1.0f) * (0.5f + 0.7f * w);
  }
  if (turn != 0.0f) return turn;
  for (const Actor& a : actors) {
    if (a.team != team || a.player == self || a.vehicle) continue;
    const float d = Dist2D(pos, a.pos);
    if (d > 1.5f || d < 0.05f) continue;
    const float side = WrapAngle(YawTo(pos, a.pos) - want);
    if (std::fabs(side) > 0.8f) continue;
    return side > 0 ? -0.5f : 0.5f;
  }
  return 0.0f;
}

// Cover from a threat (Think's cover plan, TekRantGaming 29 Nov 2026: "use available cover rather than standing in
// the open exchanging fire"): a walkable cell of the grid 3.5 to 10 m off, not toward the threat, where no team mate
// stands, whose chest height (1.1 m over its ground) the threat cannot see: the game's ray test from the threat's eyes
// (a tank's gun, 2.2 m up) to it is stopped by something. The nearest such of at most 12 tried, nearer the way away
// from the threat first. The rays start 0.8 m out from the threat (3.5 m from a tank's middle) so its own body does not
// count. Out of the sight budget, or no such cell: false.
bool FindCover(PPCContext& ctx, uint8_t* base, uint32_t soldier, const float pos[3], const float threat[3], bool armor,
               int team, float out[3]) {
  const float td = Dist2D(pos, threat);
  struct Spot {
    float p[3];
    float score;
  };
  std::vector<Spot> spots;
  const float away = YawTo(threat, pos);  // the way from the threat to the bot
  for (const float r : {3.5f, 6.5f, 10.0f})
    for (int k = 0; k < 12; ++k) {
      const float off = (float(k) - 5.5f) * (kPi / 6);
      const float a = away + off + (Rand01() - 0.5f) * 0.3f;
      const float x = pos[0] - std::sin(a) * r, z = pos[2] + std::cos(a) * r;
      const auto it = nav.cells.find(CellKey(CellOf(x), CellOf(z)));
      if (it == nav.cells.end() || it->second.state != 1 || SwimCell(it->second) || std::fabs(it->second.y - pos[1]) > 2.5f)
        continue;
      const float cp[3] = {CellCenter(CellOf(x)), it->second.y, CellCenter(CellOf(z))};
      const float cd = Dist2D(cp, threat);
      if (cd < td * 0.75f || cd < 8.0f) continue;  // not toward it
      bool taken = false;
      for (const Actor& o : actors)
        if (o.team == team && Dist2D(o.pos, cp) < 2.5f) taken = true;
      if (taken) continue;
      spots.push_back({{cp[0], cp[1], cp[2]}, r * (1.0f + 0.25f * std::fabs(off))});
    }
  std::sort(spots.begin(), spots.end(), [](const Spot& x, const Spot& y) { return x.score < y.score; });
  int rays = 0;
  for (const Spot& sp : spots) {
    if (rays >= 12 || g_sight_ms_left <= 0) break;
    const float chest[3] = {sp.p[0], sp.p[1] + 1.1f, sp.p[2]};
    const float eye_y = threat[1] + (armor ? 2.2f : 1.6f);
    const float dx = chest[0] - threat[0], dz = chest[2] - threat[2];
    const float flat = std::max(std::sqrt(dx * dx + dz * dz), 0.1f), start = armor ? 3.5f : 0.8f;
    if (flat <= start + 1.0f) continue;
    const float from[3] = {threat[0] + dx / flat * start, eye_y, threat[2] + dz / flat * start};
    ++rays;
    float f = 1.0f;
    bool failed = false;
    const double before = g.ray_ms;
    const bool got = Ray(ctx, base, soldier, from, chest, &f, nullptr, &failed);
    g_sight_ms_left -= g.ray_ms - before;
    if (!failed && got && f < 0.93f) {
      std::copy(sp.p, sp.p + 3, out);
      return true;
    }
  }
  return false;
}

// Where a bot falls back to (Think's retreat and avoid plans): its side's nearest held flag within 150 m that lies no
// nearer the threat than the bot does, a few metres round it; else 25 m straight away from the threat.
void RetreatPoint(const float pos[3], const float threat[3], int team, float out[3]) {
  int best = -1;
  float best_d = 150.0f;
  for (size_t i = 0; i < g.flags.size(); ++i) {
    const Flag& f = g.flags[i];
    if (!f.takeable || !g.base || FlagOwner(g.base, f) != team) continue;
    const float d = Dist2D(pos, f.pos);
    if (d < best_d && Dist2D(f.pos, threat) >= Dist2D(pos, threat)) best_d = d, best = int(i);
  }
  if (best >= 0) {
    const float a = Rand01() * 2 * kPi, r = 4.0f + Rand01() * 8.0f;
    out[0] = g.flags[size_t(best)].pos[0] - std::sin(a) * r, out[1] = g.flags[size_t(best)].pos[1];
    out[2] = g.flags[size_t(best)].pos[2] + std::cos(a) * r;
    return;
  }
  const float a = YawTo(threat, pos);
  out[0] = pos[0] - std::sin(a) * 25.0f, out[1] = pos[1], out[2] = pos[2] + std::cos(a) * 25.0f;
}

// The weapon switch, as a player's buttons do it (30 Nov 2026, runs heavy2, pady1 and weap5_k0 to k2, the server's held
// weapon read after each press): SelectWeapon1 to 4 do nothing; concept 17 swaps the gun and the kit's secondary
// (Thompson <-> M18_US, Garand <-> US_riflegrenade, m1903 <-> m1911), 18 takes the grenade (US-HG; the trigger throws
// it and the gun comes back) or the Specialist's explosive pack (Expack_US, kept in hand after the throw), 9 and 19
// together the tool or blade (Wrench_US, bayonet_US, Knife), and 17 from any of them the gun again. The bot presses
// until the server's held weapon is the kind it wants (a try every 0.7 s); its shot waits for it (switch_done).
enum WeaponRole : int { kRoleGun = 0, kRoleSecondary, kRoleThrown, kRoleTool };
int RoleOfSlot(const KitWeapons& kit, int slot) {
  if (slot <= 0) return kRoleGun;
  if (slot == kit.thrown || slot == kit.expack) return kRoleThrown;
  if (slot == kit.at || slot == kit.gl || slot == kit.pistol) return kRoleSecondary;
  return kRoleTool;  // (the wrench, a blade)
}
int RoleOfHeld(const std::string& held, const std::string& gun) {
  std::string n;
  for (char c : held) n += char(std::tolower(static_cast<unsigned char>(c)));
  if (held == "-" || (!gun.empty() && held == gun)) return kRoleGun;
  // Ours: a kit picked up from the ground, or the last life's gun still in hand for the first tick, made `gun` another
  // one than the kit's. The kit's gun then counted as the secondary, and the bot swapped the two for as long as it lived,
  // up to 210 s, without a shot. So the guns go by their names. "Nambu" is the pistol, "Nambu100" the submachine gun.
  if (fresh::On(fresh::kStand)) {
    for (const char* its : {"garand", "thompson", "m1903", "type5", "nambu100", "k98"})
      if (n == its) return kRoleGun;
    if (n == "nambu") return kRoleSecondary;
  }
  if (n.find("riflegren") != std::string::npos || n.find("rgl") != std::string::npos || n.find("m18") != std::string::npos ||
      n.find("m1911") != std::string::npos || n.find("pistol") != std::string::npos)
    return kRoleSecondary;
  if (n.find("hg") != std::string::npos || n.find("gren") != std::string::npos || n.find("expack") != std::string::npos)
    return kRoleThrown;
  if (n.find("wrench") != std::string::npos || n.find("bayonet") != std::string::npos || n.find("knife") != std::string::npos ||
      n.find("shingunto") != std::string::npos)  // (the Japanese Scout's sword: "Shingunto", run f8_guadalcanal_mesh)
    return kRoleTool;
  return gun.empty() ? kRoleGun : kRoleSecondary;
}
void UpdateWeapon(const uint8_t* base, Bot& bot, uint32_t soldier, const KitWeapons& kit, Clock::time_point now) {
  const std::string held = HeldWeapon(base, soldier);
  if (held.empty()) {  // (not readable: the switch's old timing, switch_done from the select)
    static int told = 0;
    if (told < 8 && soldier) {
      ++told;
      const uint32_t w = Readable(soldier, 0x204) ? Load32(base, soldier + 0x200) : 0;
      REXLOG_INFO("BF bots weapon: {}'s held weapon not readable (soldier {:08X}, +0x200 {:08X}, string {:08X}..{:08X})",
                  bot.name, soldier, w, Readable(w, 0x144) ? Load32(base, w + 0x13C) : 0,
                  Readable(w, 0x144) ? Load32(base, w + 0x140) : 0);
    }
    bot.held_ok = now >= bot.switch_done;
    return;
  }
  // Its gun: what it holds when its life begins (not a secondary, thrown weapon or tool by its name).
  if (bot.primary_name.empty() && held != "-" && RoleOfHeld(held, "") == kRoleGun) bot.primary_name = held;
  const int have = RoleOfHeld(held, bot.primary_name), want = RoleOfSlot(kit, bot.weapon_slot);
  {
    static std::set<std::string> told;
    static const char* const kRoleName[] = {"gun", "secondary", "grenade or pack", "tool or blade"};
    if (told.size() < 64 && told.insert(held).second)
      REXLOG_INFO("BF bots weapon: '{}' in a bot's hands is its {}", held, kRoleName[have]);
  }
  if (have == want) {
    if (!bot.held_ok) bot.held_ok = true, bot.switch_done = now + std::chrono::milliseconds(250);
    if (bot.swap_rounds && want == kRoleGun) {
      REXLOG_INFO("BF bots weapon: {} has its gun again after {} rounds", bot.name, bot.swap_rounds);
      bot.swap_rounds = 0;
    }
    bot.swap_tries = 0;
    return;
  }
  bot.held_ok = false;
  bot.switch_done = now + std::chrono::seconds(10);  // (no shot until it holds it: set again when it does)
  if (now < bot.swap_next) return;
  if (++bot.swap_tries > 6) {
    REXLOG_INFO("BF bots weapon: {} could not take slot {} (holds '{}'){}{}{}: back to its gun", bot.name, bot.weapon_slot + 1,
                held, bot.ads ? ", aims" : "", bot.sprint ? ", sprints" : "", bot.enemy ? ", in a fight" : "");
    bot.swap_tries = 0;
    if (bot.weapon_slot == 0) ++bot.swap_rounds;
    if (bot.weapon_slot != 0) {
      if (fresh::On(fresh::kStand)) bot.slot_refused = bot.weapon_slot, bot.slot_refused_until = now + std::chrono::seconds(30);
      bot.weapon_slot = 0;
      if (have == kRoleGun) {
        bot.held_ok = true, bot.switch_done = now;
        return;
      }
    }
  }
  const int to = RoleOfSlot(kit, bot.weapon_slot);
  bot.swap_bits = to == kRoleThrown ? 1ull << 18 : to == kRoleTool ? (1ull << 9 | 1ull << 19) : 1ull << 17;
  bot.swap_until = now + std::chrono::milliseconds(250);
  bot.swap_next = now + std::chrono::milliseconds(700);
  // Ours: a rocket or a rifle grenade in its hands and the swap does nothing, up to 236 s long: over its tool or blade, which has a
  // button of its own, and with time for each swap to end.
  if (bot.swap_rounds && to == kRoleGun && fresh::On(fresh::kStand)) {
    if (have == kRoleSecondary && bot.swap_tries % 3 == 0) bot.swap_bits = 1ull << 9 | 1ull << 19;
    bot.swap_next = now + std::chrono::milliseconds(1400);
  }
}

#include <bf/reborn/game/bots_walk.inc>  // ours
#include <bf/reborn/game/bots_rush.inc>  // ours: Rush
#include <bf/reborn/game/bots_flag.inc>  // ours: Capture the Flag

void Think(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t soldier, const float pos[3],
           const std::vector<uint32_t>& listed, Clock::time_point now) {
  if (NavBuildActive()) {  // (a developer server making a level's mesh: the bot stands still, its soldier the rays' own)
    bot.forward = bot.strafe = 0, bot.fire = false, bot.sprint = false, bot.path.clear();
    return;
  }
  bot.walk = false;
  const int team = int(Load32(base, bot.player + 48));
  const float aggro = Aggression(team);
  // (Ours: who carries the flag runs. No grenade, no rocket for a tank: g3-wake's first carrier spent 30 s on those beside the
  // enemy's flag.)
  brain::Tuning tune = Tune();
  const bool two = fresh::rushing::Among(tune, team);  // ours: Rush, how it fights other bots
  if (fresh::Carries(bot)) tune.use_equipment = false;
  // (A real player meets the skill that was chosen, neither better nor worse for the place where it is.)
  const auto meets = [&](bool real) {
    bot.meets_real = real;
    if (!two || !real) return;
    const bool equipment = tune.use_equipment;
    tune = Tune(), tune.use_equipment = equipment;
  };
  const float eye[3] = {pos[0], pos[1] + 1.6f, pos[2]};
  // Off the mesh 1.5 m or more below where it last stood on it, within 4 s: a drop (a ledge, a slope it slid down).
  // Counted, and logged with what steered it.
  if (botnav::Loaded()) {
    if (botnav::OnMesh(pos, 0.25f)) {
      std::copy(pos, pos + 3, bot.mesh_last), bot.mesh_last_at = now, bot.drop_logged = false;
    } else if (!bot.drop_logged && bot.mesh_last_at != Clock::time_point{} && now - bot.mesh_last_at < std::chrono::seconds(4) &&
               bot.mesh_last[1] - pos[1] > 1.5f) {
      bot.drop_logged = true;
      ++unstick_stats.drops;
      if (REXCVAR_GET(bf_bots_log_detail))
        REXLOG_INFO("BF bots: {} drops off the navigation mesh at {:.1f} {:.1f} {:.1f}, {:.1f} m below where it left it "
                    "({:.1f} {:.1f} {:.1f}): steered by {}{}", bot.name, pos[0], pos[1], pos[2], bot.mesh_last[1] - pos[1],
                    bot.mesh_last[0], bot.mesh_last[1], bot.mesh_last[2], bot.steer_why,
                    bot.path.empty() ? fmt::format(", its goal {:.1f} {:.1f} {:.1f}", bot.goal_pos[0], bot.goal_pos[1], bot.goal_pos[2])
                                     : fmt::format(", its next point {:.1f} {:.1f} {:.1f} ({} left)", bot.path.front()[0],
                                                   bot.path.front()[1], bot.path.front()[2], bot.path.size()));
    }
  }
  bot.steer_why = "something else (cover, a throw, a pack, a seat)";
  // What it knows (Perceive), and its kit (WeaponsOf: the slots of each kind).
  Perceive(ctx, base, bot, soldier, eye, bot.yaw, bot.pitch, now);
  const KitWeapons& kit_w = WeaponsOf(base, Load32(base, bot.player + 500));
  brain::Kit kit;
  kit.sniper = kit_w.sniper, kit.automatic = kit_w.automatic, kit.pistol = kit_w.pistol, kit.at = kit_w.at;
  kit.gl = kit_w.gl, kit.grenade = kit_w.thrown, kit.expack = kit_w.expack, kit.repair = kit_w.repair;
  if (now < bot.slot_refused_until)  // ours: it reached for it again at once, 78 s long
    for (int* slot : {&kit.at, &kit.gl, &kit.grenade, &kit.expack, &kit.repair})
      if (*slot == bot.slot_refused) *slot = -1;
  auto select = [&](int slot, const char* why, float dist) {
    if (slot == bot.weapon_slot) return;
    bot.weapon_slot = slot;
    bot.switch_done = now + std::chrono::milliseconds(900);  // (UpdateWeapon: from when it holds it)
    bot.held_ok = false;
    UpdateWeapon(base, bot, soldier, kit_w, now);
    if (LogSight() || REXCVAR_GET(bf_bots_log_detail))
      REXLOG_INFO("BF bots weapon: {} takes slot {} ({}, {:.0f} m)", bot.name, slot + 1, why, dist);
  };
  UpdateWeapon(base, bot, soldier, kit_w, now);
  bot.fire = false, bot.fire_tol = 0;
  bot.plan_move = false;
  bool face = false;  // facing face_at while it moves (a target, a sound, where it lost one)
  float face_at[3] = {}, face_yaw = 0;  // (face_yaw: a target's aim, its error in it)
  // An explosive pack it threw at a tank: set off (the trigger again, the pack still in hand) once it is 12 m or more
  // from it or 6 s have passed, while the tank is still within 7 m of the pack; given up after 15 s.
  if (bot.pack_vehicle) {
    float vp[3];
    const bool there = CachedPosition(ctx, base, bot.pack_vehicle, vp);
    const double since = std::chrono::duration<double>(now - bot.pack_at).count();
    if (!there || since > 15.0) {
      bot.pack_vehicle = 0;
    } else if ((Dist2D(pos, bot.pack_pos) > 12.0f || since > 6.0) && Dist2D(vp, bot.pack_pos) < 7.0f &&
               bot.weapon_slot == kit.expack && now >= bot.switch_done) {
      // The trigger sets the packs off (the game's prompt with the pack in hand: "RT detonate charges"; before 30 Nov
      // 2026 the bots threw with the trigger too, so no pack ever left their hands, runs pack1_k2 to pack4_wt).
      bot.setoff_until = now + std::chrono::milliseconds(300);
      REXLOG_INFO("BF bots weapon: {} sets off its explosive pack by {} ({:.0f} m from it, {:.1f} s after the throw)",
                  bot.name, VehicleName(base, bot.pack_vehicle), Dist2D(pos, bot.pack_pos), since);
      bot.pack_vehicle = 0;
    } else {
      // Away from the pack meanwhile.
      bot.plan_move = true;
      const float away = YawTo(bot.pack_pos, pos);
      bot.plan_pos[0] = pos[0] - std::sin(away) * 14.0f, bot.plan_pos[1] = pos[1], bot.plan_pos[2] = pos[2] + std::cos(away) * 14.0f;
    }
  }
  // Grenades (bots2-0486, bot_brain.h GrenadeScore; TekRantGaming, 1 Dec 2026: occasional, at good targets): once a
  // second a bot with a grenade, off its own 30 to 45 s cool-down and with its side under two throws in 10 s, scores
  // the enemies it knows of (a group, one dug in, one in a flag's area, one just gone behind cover; 9 to 30 m, no team
  // mate near the spot, the arc clear by two rays) and throws at the best one over the mark. The throw stops it for a
  // moment: the grenade taken (button 18), aimed up for the arc, thrown with the trigger (the gun comes back by itself),
  // with an aim looser than a rifle shot's (half the bots that took a grenade before never threw it).
  {
    static std::deque<float> side_throws[3];
    if (bot.gren_until != Clock::time_point{} && now >= bot.gren_until) {
      bot.gren_until = {};
      if (bot.weapon_slot == kit.grenade) bot.weapon_slot = 0;  // (the game gives the gun back after the throw)
    }
    if (bot.gren_until == Clock::time_point{} && kit.grenade >= 0 && bot.heavy_left[2] > 0 && tune.use_equipment &&
        now >= bot.gren_ready && now >= bot.gren_look && !bot.pack_vehicle && (team == 1 || team == 2)) {
      bot.gren_look = now + std::chrono::seconds(1);
      const float t_now = NavNow();
      auto& throws = side_throws[team];
      while (!throws.empty() && t_now - throws.front() > brain::kGrenadeSideWindow) throws.pop_front();
      const std::vector<float> recent(throws.begin(), throws.end());
      // Ours, in Rush: whoever has his hands on a station is worth a grenade even when the side has just thrown two, once.
      static uint64_t hand_done[3] = {};
      uint64_t hand = 0;
      for (const Bot::Contact& c : bot.contacts)
        if (uint64_t key = 0; !hand && c.spotted && fresh::rushing::HandNear(nullptr, c.player, &key) == 2 && key != hand_done[team]) hand = key;
      if (hand || brain::SideMayThrow(recent.data(), int(recent.size()), t_now)) {
        float best_score = 0, best_at[3] = {};
        const char* best_why = "";
        int in_reach = 0;
        for (Bot::Contact& c : bot.contacts) {
          if (!c.spotted || brain::Kind(c.kind) != brain::Kind::kInfantry || now - c.seen_at > std::chrono::seconds(5))
            continue;
          const Actor* a = ActorOf(c.player);
          const float* at = c.visible && a ? a->pos : c.seen_pos;
          brain::GrenadeTarget gt;
          gt.dist = Dist2D(pos, at);
          if (gt.dist < brain::kGrenadeMin || gt.dist > brain::kGrenadeMax) continue;
          ++in_reach;
          for (const Bot::Contact& o : bot.contacts)
            if (o.spotted && now - o.seen_at < std::chrono::seconds(5) && Dist2D(o.seen_pos, at) < 4.0f) ++gt.enemies_near;
          gt.enemies_near = std::max(gt.enemies_near, 1);
          for (const Actor& f : actors)
            if (f.team == team && Dist2D(f.pos, at) < 6.0f && std::fabs(f.pos[1] - at[1]) < 4.0f) ++gt.friends_near;
          gt.visible = c.visible;
          // (Its head over a wall, seen: in cover too.)
          gt.lost_behind_cover = c.visible && c.partial;
          gt.lost_behind_cover = gt.lost_behind_cover || (!c.visible && now - c.seen_at < std::chrono::seconds(5));
          if (c.visible) {
            c.still_seen = a && a->speed < 0.4f && c.first_in_sight != Clock::time_point{} &&
                           now - c.first_in_sight > std::chrono::seconds(3);
          }
          gt.still = c.still_seen;  // (still when last seen: a dug-in enemy out of sight scores too)
          for (const Flag& f : g.flags)
            if (f.takeable && Dist2D(f.pos, at) < 15.0f) gt.in_flag_area = true;
          int at_station = 0;  // (ours: Rush, 1 beside a station that still stands, 2 with his hands on it)
          if (fresh::rushing::On()) at_station = fresh::rushing::HandNear(at, c.player, nullptr), gt.in_flag_area = at_station > 0;
          if (at_station == 2 && gt.friends_near == 1) gt.friends_near = 0;  // (one mate who lies in wait there is the price of the station)
          float score = brain::GrenadeScore(gt);
          if (at_station == 2 && score > 0) score += 0.3f;
          else if (hand && !brain::SideMayThrow(recent.data(), int(recent.size()), t_now)) score = 0;
          if (score > best_score) {
            best_score = score, std::copy(at, at + 3, best_at);
            best_why = gt.enemies_near >= 2 ? "a group" : gt.lost_behind_cover ? "gone behind cover"
                       : gt.in_flag_area ? "at a flag" : "dug in";
          }
        }
        if (in_reach && REXCVAR_GET(bf_bots_log_detail))
          REXLOG_INFO("BF bots weapon: {} looks at a grenade: {} enemies in reach, the best {:.2f} ({})", bot.name, in_reach,
                      best_score, best_why);
        if (best_score >= brain::kGrenadeThrowScore) {
          // The arc: up to a point over the middle (a quarter of the distance high), then down to the spot.
          const float d = Dist2D(pos, best_at);
          const float apex[3] = {0.5f * (pos[0] + best_at[0]), std::max(pos[1], best_at[1]) + 1.6f + d * 0.25f,
                                 0.5f * (pos[2] + best_at[2])};
          const float spot[3] = {best_at[0], best_at[1] + 0.5f, best_at[2]};
          float f1 = 1.0f, f2 = 1.0f;
          const bool blocked = (Ray(ctx, base, soldier, eye, apex, &f1) && f1 < 0.95f) ||
                               (Ray(ctx, base, soldier, apex, spot, &f2) && f2 < 0.9f);
          ++unstick_stats.grenade_looks;
          if (!blocked) {
            std::copy(best_at, best_at + 3, bot.gren_pos);
            bot.gren_until = now + std::chrono::seconds(4);
            throws.push_back(t_now);  // (the side's count holds the throw from now: two bots never pick the same moment)
            if (hand) hand_done[team] = hand;
            if (LogSight() || REXCVAR_GET(bf_bots_log_detail))
              REXLOG_INFO("BF bots weapon: {} means to throw a grenade at {} {:.0f} m off (score {:.2f})", bot.name,
                          best_why, d, best_score);
          }
        }
      }
    }
    if (bot.gren_until != Clock::time_point{} && now < bot.gren_until && kit.grenade >= 0) {
      const float d = Dist2D(pos, bot.gren_pos);
      select(kit.grenade, "a grenade", d);
      const float arc = 0.5f * std::asin(std::min(1.0f, 9.81f * d / (18.0f * 18.0f)));
      const float at[3] = {bot.gren_pos[0], bot.gren_pos[1] + 0.5f, bot.gren_pos[2]};
      bot.want_yaw = YawTo(eye, at), bot.want_pitch = PitchTo(eye, at) + arc;
      bot.fire = now < bot.heavy_fire_until;
      const float tol = brain::GrenadeAimTolerance(d);
      const bool aimed = std::fabs(WrapAngle(bot.want_yaw - bot.yaw)) < tol && std::fabs(bot.want_pitch - bot.pitch) < tol;
      if (aimed && now >= bot.switch_done && now >= bot.heavy_next && bot.heavy_left[2] > 0 &&
          bot.gren_ready <= now) {
        bot.heavy_fire_until = now + std::chrono::milliseconds(400);
        bot.heavy_next = now + std::chrono::milliseconds(2500);
        --bot.heavy_left[2];
        bot.fire = true;
        bot.gren_ready = now + std::chrono::milliseconds(int(brain::GrenadeCooldown(Rand01()) * 1000));
        bot.gren_until = now + std::chrono::milliseconds(700);  // (the throw itself, then the gun again)
        ++unstick_stats.grenades;
        REXLOG_INFO("BF bots weapon: {} throws a grenade {:.0f} m off{}", bot.name, d, fresh::rushing::On() && fresh::rushing::HandNear(bot.gren_pos, 0, nullptr) ? ", at a station" : "");
      }
      bot.forward = 0, bot.strafe = 0, bot.sprint = false;
      return;
    }
  }
  // The odds about it: spotted enemies seen in the last 3 s within 50 m, its side's soldiers within 30 m.
  int enemies_near = 0, friends_near = 0;
  for (const Bot::Contact& c : bot.contacts)
    if (c.spotted && now - c.seen_at < std::chrono::seconds(3) && Dist2D(pos, c.seen_pos) < 50.0f) ++enemies_near;
  for (const Actor& a : actors)
    if (a.team == team && a.player != bot.player && Dist2D(pos, a.pos) < 30.0f) ++friends_near;
  Bot::Contact* tc = PickTarget(bot, pos, brain::CanHurtArmor(kit, bot.heavy_left) && tune.use_equipment);
  const Actor* ta = tc ? ActorOf(tc->player) : nullptr;
  meets(ta && fresh::rushing::Real(*ta));
  bool can_hurt = true;
  if (tc && ta) {
    const brain::Kind kind = brain::Kind(tc->kind);
    const float dist = std::sqrt(Dist2D(pos, ta->pos) * Dist2D(pos, ta->pos) + (ta->pos[1] - pos[1]) * (ta->pos[1] - pos[1]));
    // Its weapon for it (bot_brain.h ChooseWeapon): behind a tank (out of its front 120 degrees), the tank standing.
    const bool behind = ta->vehicle && std::fabs(WrapAngle(YawTo(ta->pos, pos) - ta->vehicle_yaw)) > 2.1f;
    brain::Kit suits = kit;
    if (kind == brain::Kind::kLight && fresh::rushing::On() && fresh::IsFixedGun(VehicleName(base, ta->vehicle))) suits.at = -1;  // ours: a rifle grenade for the man at a gun, no rocket
    const brain::Choice ch = brain::ChooseWeapon(suits, kind, dist, bot.heavy_left, behind, ta->vehicle_still, false,
                                                 tune.use_equipment);
    can_hurt = ch.slot >= 0;
    // A tank whose gun points its way within its reach.
    const float tank_aim = ta->aim_known ? ta->aim_yaw : ta->vehicle_yaw;
    const bool armor_sees_me = kind == brain::Kind::kArmor && dist < 150.0f &&
                               std::fabs(WrapAngle(YawTo(ta->pos, pos) - tank_aim)) < 0.7f;
    if (!can_hurt && kind == brain::Kind::kPlane) {
      // Out of its reach: the plane is ignored (watched while near), the flag goes on.
      tc = nullptr;
    } else {
      const bool new_target = tc->player != bot.target;
      const float aim_h = ta->vehicle ? 1.0f : tc->partial ? 1.5f : 1.2f;
      // The aim lags a moving target (track_lag), less as it tracks it (gone by about a second on the same target).
      const float tracked = new_target ? 0.0f : std::chrono::duration<float>(now - bot.exposed_since).count();
      const float lag = tune.track_lag * std::exp(-tracked);
      const float aim_pt[3] = {ta->pos[0] - ta->vel[0] * lag, ta->pos[1] + aim_h, ta->pos[2] - ta->vel[2] * lag};
      if (new_target) {
        const float swing = WrapAngle(YawTo(eye, aim_pt) - bot.yaw);
        const float e = brain::AcquireError(tune, swing) * (1.0f - 0.3f * aggro);
        const float a = Rand01() * 2 * kPi;
        bot.aim_err_yaw = e * std::cos(a), bot.aim_err_pitch = e * 0.6f * std::sin(a);
        bot.target = tc->player;
        bot.exposed_since = now;
        bot.plan_until = {};
        bot.ads = kit.sniper ? dist > 20.0f : Rand01() < AdsShare() * bot.jitter[3] && dist > 12.0f;
        if (LogSight())
          REXLOG_INFO("BF bots combat: {} takes on {} ({}, {:.0f} m), its aim off by {:.1f} degrees at first", bot.name,
                      PlayerName(base, tc->player), brain::KindName(kind), dist, e * 180 / kPi);
      } else {
        // The acquisition error settles toward nothing (aim_settle a second).
        const float k = std::exp(-tune.aim_settle * 0.25f) * (1.0f - 0.15f * aggro);
        bot.aim_err_yaw *= k, bot.aim_err_pitch *= k;
      }
      // And a sway, new each look: up to 1.4 times the floor in any direction (brain::SwayFloor).
      const bool self_moving = std::fabs(bot.strafe) > 0.1f || std::fabs(bot.forward) > 0.1f;
      const float sway = brain::SwayFloor(tune, ta->speed > 1.0f, self_moving) * 1.4f * std::sqrt(Rand01());
      const float sway_dir = Rand01() * 2 * kPi;
      const float sway_yaw = sway * std::cos(sway_dir), sway_pitch = sway * 0.6f * std::sin(sway_dir);
      bot.enemy = tc->soldier;
      std::copy(ta->pos, ta->pos + 3, bot.enemy_pos), bot.enemy_seen_at = now;
      bot.want_yaw = YawTo(eye, aim_pt) + bot.aim_err_yaw + sway_yaw;
      bot.want_pitch = PitchTo(eye, aim_pt) + bot.aim_err_pitch + sway_pitch;
      face = true, std::copy(aim_pt, aim_pt + 3, face_at);
      // Its word to the others of its side under pressure (Pressure's contacts, as before, a second apart).
      if (aggro >= 0.25f && now - bot.contact_at > std::chrono::seconds(1) && (team == 1 || team == 2) &&
          pressure.contacts[team].size() < 64) {
        bot.contact_at = now;
        Pressure::Contact pc;
        Jitter(ta->pos, 4.0f, pc.pos);
        pc.at = now;
        pressure.contacts[team].push_back(pc);
      }
      // The plan (bot_brain.h ChoosePlan), weighed again every 1.5 to 3 s.
      brain::Situation s;
      s.target = kind, s.can_hurt = can_hurt, s.dist = dist, s.enemies = enemies_near, s.friends = friends_near;
      s.under_fire = bot.under_fire, s.armor_sees_me = armor_sees_me;
      s.exposed_long = now - bot.exposed_since > std::chrono::seconds(7);
      s.defending = bot.defending && bot.goal >= 0 && size_t(bot.goal) < g.flags.size() &&
                    Dist2D(pos, g.flags[size_t(bot.goal)].pos) < 40.0f;
      if (now >= bot.plan_until) {
        const brain::Plan before = brain::Plan(bot.plan);
        bot.plan = uint8_t(brain::ChoosePlan(tune, s, Rand01()));
        bot.plan_until = now + std::chrono::milliseconds(1500 + int(Rand01() * 1500));
        bot.cover_at = {};
        if (brain::Plan(bot.plan) != before && LogSight())
          REXLOG_INFO("BF bots combat: {} plans to {} ({} at {:.0f} m{}; {} enemies and {} friends near, under fire {:.2f})",
                      bot.name, brain::PlanName(brain::Plan(bot.plan)), brain::KindName(kind), dist,
                      can_hurt ? "" : ", nothing that hurts it", enemies_near, friends_near, bot.under_fire);
      }
      const brain::Plan plan = brain::Plan(bot.plan);
      // The weapon: the plan's choice; a tank it cannot hurt gets no shot at all (its gun only scratched the paint).
      // (With a pack thrown, its detonator stays in hand until it is set off: tank trial tank5_k2, 30 Nov 2026, threw it
      // and took its rifle again, so the pack was never set off.)
      const bool stalking_pack = !can_hurt && kind == brain::Kind::kArmor && bot.weapon_slot == kit.expack && dist < 14.0f;
      if (bot.pack_vehicle || stalking_pack) {
      } else if (can_hurt) select(ch.slot, ch.why, dist);
      else if (bot.weapon_slot != 0 && now >= bot.switch_done) select(0, "its gun", dist);
      // A Specialist's explosive pack at a tank: one not pointing its gun its way, within 60 m, with no other enemy
      // about, is stalked from behind (a point 6 m behind its hull) until the pack is in reach (ChooseWeapon, 9 m).
      // (It keeps the pack in hand from 10 m in, the stalk takes it to 6 m: no swapping back and forth at the edge.)
      if (!can_hurt && kind == brain::Kind::kArmor && kit.expack >= 0 && bot.heavy_left[3] > 0 && tune.use_equipment &&
          dist < 60.0f && !armor_sees_me && enemies_near <= 1 && !bot.pack_vehicle) {
        bot.plan = uint8_t(brain::Plan::kFight);
        bot.plan_pos[0] = ta->pos[0] + std::sin(ta->vehicle_yaw) * 6.0f, bot.plan_pos[1] = ta->pos[1];
        bot.plan_pos[2] = ta->pos[2] - std::cos(ta->vehicle_yaw) * 6.0f;
        bot.plan_move = true;
        if (LogSight() && now >= bot.next_log)
          REXLOG_INFO("BF bots combat: {} stalks {} from behind with its explosive pack ({:.0f} m)", bot.name,
                      VehicleName(base, ta->vehicle), dist);
      }
      // Moving: to cover (FindCover), back to its side (RetreatPoint), away from a tank it cannot hurt; else it fights
      // where it is, at its range.
      if (bot.plan_move) {
        // (stalking: above)
      } else if (plan == brain::Plan::kCover || plan == brain::Plan::kAvoid) {
        if (bot.cover_at == Clock::time_point{} || now - bot.cover_at > std::chrono::seconds(3)) {
          bot.cover_at = now;
          float cp[3];
          if (FindCover(ctx, base, soldier, pos, ta->pos, ta->vehicle != 0, team, cp)) {
            std::copy(cp, cp + 3, bot.plan_pos);
            std::copy(pos, pos + 3, bot.peek_from), bot.peek_set = true, bot.peek_logged = false;
            bot.cover_since = now, bot.peek_wait = 2.0f + Rand01() * 2.0f;
            if (LogSight())
              REXLOG_INFO("BF bots combat: {} takes cover {:.0f} m off at {:.1f} {:.1f} {:.1f} from {} ({:.0f} m)", bot.name,
                          Dist2D(pos, cp), cp[0], cp[1], cp[2], brain::KindName(kind), dist);
          } else {
            RetreatPoint(pos, ta->pos, team, bot.plan_pos);
          }
        }
        bot.plan_move = true;
      } else if (plan == brain::Plan::kRetreat) {
        if (bot.cover_at == Clock::time_point{}) bot.cover_at = now, RetreatPoint(pos, ta->pos, team, bot.plan_pos);
        bot.plan_move = true;
      }
      // Firing: in sight, spotted, its reaction over, the weapon in hand; the trigger pulled tick by tick only while
      // its aim sits on the point it aims at (Drive, fire_tol).
      // Within its weapon's reach (a player holds fire with a sub-machine gun at 100 m): an automatic 60 m, a rifle
      // 120 m, a bolt-action 220 m, a pistol 30 m (29 Nov 2026: bots fired four times as much as before for no more
      // kills, much of it far beyond what their guns hit). Beyond it the bot closes in or takes cover (its range below).
      const float reach = bot.weapon_slot == kit.pistol ? 30.0f
                          : kit.sniper && bot.weapon_slot == 0 ? 220.0f
                          : kit.automatic && bot.weapon_slot == 0 ? 60.0f
                                                                  : 120.0f;
      const bool in_reach = ch.kind >= 0 || ta->vehicle || dist <= reach;
      const bool ready = now >= tc->react_at && now >= bot.switch_done && can_hurt && in_reach;
      const bool heavy = ch.kind >= 0 && can_hurt;
      if (ready && !heavy) {
        bot.fire_tol = std::max(0.01f, std::atan2(ta->vehicle ? 1.6f : 0.35f, std::max(dist, 1.0f)) *
                                           (kit.automatic && dist < 25.0f ? 1.6f : 1.0f));
        // Bursts: an automatic's as the players fire them, a rifle's taps, a bolt-action's single shots.
        if (now > bot.burst_pause_until && now > bot.burst_until) {
          double burst, pause;
          if (kit.sniper && bot.weapon_slot == 0) burst = 0.1, pause = 1.1 + Rand01() * 0.6;
          else if (!kit.automatic && bot.weapon_slot == 0) burst = 0.1, pause = 0.25 + Rand01() * 0.35;
          else burst = std::clamp(BurstLength() * bot.jitter[2] * (0.6 + 0.8 * Rand01()) * (dist > 40 ? 0.5 : 1.0), 0.12, 2.0),
               pause = (0.2 + Rand01() * 0.4) * (1.0 - 0.4 * aggro);
          bot.burst_until = now + std::chrono::milliseconds(int(burst * 1000));
          bot.burst_pause_until = bot.burst_until + std::chrono::milliseconds(int(pause * 1000));
        }
        bot.fire = now < bot.burst_until;
      }
      if (ready && heavy) {
        // Its kit's heavier weapons: the shot arcs (70, 40, 18 m/s), one shot then a pause; the pack thrown at a
        // tank's hull from close by and set off from further (above).
        static constexpr float kSpeed[4] = {70.0f, 40.0f, 18.0f, 9.0f};
        const float v = kSpeed[ch.kind];
        const float arc = 0.5f * std::asin(std::min(1.0f, 9.81f * dist / (v * v)));
        const float mid[3] = {ta->pos[0], ta->pos[1] + (ta->vehicle ? 0.8f : 1.0f), ta->pos[2]};
        bot.want_pitch = PitchTo(eye, mid) + arc + bot.aim_err_pitch * 0.5f;
        bot.want_yaw = YawTo(eye, mid) + bot.aim_err_yaw * 0.5f;
        bot.ads = false;
        bot.fire = ch.kind != 3 && now < bot.heavy_fire_until;  // (the pack: thrown with LT, below)
        const bool aimed = std::fabs(WrapAngle(bot.want_yaw - bot.yaw)) < 0.05f && std::fabs(bot.want_pitch - bot.pitch) < 0.05f;
        if (aimed && now >= bot.heavy_next && !bot.pack_vehicle) {
          bot.heavy_fire_until = now + std::chrono::milliseconds(ch.kind >= 2 ? 400 : 250);
          bot.heavy_next = now + std::chrono::milliseconds(ch.kind == 0 ? 3500 : ch.kind == 1 ? 3000 : 2500);
          --bot.heavy_left[ch.kind];
          bot.fire = ch.kind != 3;
          if (ch.kind == 3) {
            bot.throw_until = now + std::chrono::milliseconds(400);  // LT throws it (the trigger would set it off)
            bot.pack_vehicle = ta->vehicle, bot.pack_at = now;
            std::copy(ta->pos, ta->pos + 3, bot.pack_pos);
          }
          REXLOG_INFO("BF bots weapon: {} fires its {} at {} {:.0f} m off{}", bot.name,
                      ch.kind == 0 ? "anti-tank weapon" : ch.kind == 1 ? "rifle grenade" : ch.kind == 2 ? "grenade" : "explosive pack",
                      ta->vehicle ? VehicleName(base, ta->vehicle) : std::string("a soldier"), dist,
                      behind ? " (from behind it)" : "");
        }
      }
      face_yaw = bot.want_yaw;
      const int on = fresh::RunsOn(bot, pos, ta->pos, dist, now);  // (ours, below)
      if (on == 3 && can_hurt) bot.plan_move = bot.peek_set = false;  // it stands and aims for a moment
      if (!can_hurt && !bot.plan_move) {
        // A tank it has nothing for, far enough off and not pointing its gun its way: it goes on with its flag,
        // keeping an eye on it (no walking up to it, no shot at it).
        bot.target = 0, bot.enemy = 0;
        tc = nullptr;
      } else if (on == 1 || on == 2) {
        // Ours: who has something to do in Capture the Flag goes on with it, shooting as it walks; the flag's carrier runs
        // past whoever is not in its way.
        bot.plan_move = false, bot.peek_set = false, bot.ads = false;
        if (on == 2) bot.target = 0, bot.enemy = 0, bot.fire = false, bot.fire_tol = 0, face = false, tc = nullptr;
      } else if (!bot.plan_move) {
        // Fighting where it is: closer when further than its range, back when much nearer; side steps as often as
        // the players move rather than stand. A tank it can hurt: not nearer than 25 m unless behind it.
        float range = std::clamp(float(KillDistance()) * bot.jitter[1] * tune.engage_range * (1.0f - 0.3f * aggro), 8.0f, 150.0f);
        if (kit.sniper && bot.weapon_slot == 0) range = std::max(range, 60.0f);
        if (!in_reach) range = std::min(range, reach * 0.8f);  // (out of reach: it closes in)
        if (kind == brain::Kind::kArmor) range = behind ? 8.0f : std::max(range, 40.0f);
        bot.forward = dist > range * 1.25f ? 0.7f : dist < range * 0.55f && range > 20.0f ? -0.5f : 0.0f;
        // A soldier beyond 30 m in its weapon's reach: it stands, aims down its sights and shoots, as a player does,
        // with a side step now and then (run dmg7_wake24, 30 Nov 2026: 80% of the bots' trigger time was at 50 to
        // 100 m, walking in and side stepping from the hip, for 0.21 hits a second there; 0.58 at 25 to 50 m). Out
        // of its reach (not ready) it still closes in.
        const bool at_range = ready && !heavy && !ta->vehicle && dist > 30.0f;
        if (at_range) {
          bot.ads = true;
          if (bot.forward > 0.0f) bot.forward = 0.0f;
        }
        if (now > bot.detour_until) {
          const bool move = Rand01() > (at_range ? std::max(0.8, StillShare()) : StillShare());
          bot.strafe = move ? (Rand01() < 0.5f ? -0.7f : 0.7f) : 0.0f;
          bot.detour_until = now + std::chrono::milliseconds(at_range && !move ? int(1500 + Rand01() * 1500)
                                                                               : int(600 + Rand01() * 900));
        }
        bot.sprint = false;
        bot.path.clear();
        bot.steer_why = "a fight (closing in, standing, side steps)";
        return;
      }
    }
  }
  if (!tc) {
    if (bot.target && (LogSight() || REXCVAR_GET(bf_bots_log_detail)))
      REXLOG_INFO("BF bots combat: {} has no enemy in sight now", bot.name);
    bot.target = 0, bot.enemy = 0, bot.ads = false;
    if (!bot.pack_vehicle) bot.plan = uint8_t(brain::Plan::kFight);
    // (not while it swings its melee weapon at something in its way: run f8_guadalcanal_mesh, the two switched back
    // and forth 552 times in 7 minutes, so few swings landed)
    if (bot.weapon_slot != 0 && now >= bot.switch_done && now - bot.enemy_seen_at > std::chrono::seconds(2) && !bot.pack_vehicle && !fresh::rushing::Mends(bot, pos) &&
        !bot.peek_set && !(bot.melee_check && now < bot.melee_until))
      select(0, "its gun, the fight over", 0.0f);
    // What it knows without seeing: the strongest of a target it lost, a sound, fire coming its way, a callout.
    const Bot::Contact* lost = nullptr;
    const Bot::Contact* sensed = nullptr;
    const bool armor_ok = brain::CanHurtArmor(kit, bot.heavy_left) && tune.use_equipment;
    for (const Bot::Contact& c : bot.contacts) {
      const brain::Kind k = brain::Kind(c.kind);
      if (k == brain::Kind::kPlane || (k == brain::Kind::kArmor && !armor_ok)) continue;  // (not to be gone after)
      if (c.spotted && c.seen_at != Clock::time_point{} && (!lost || c.seen_at > lost->seen_at)) lost = &c;
      if (!c.spotted && (!sensed || fresh::Urges(c, pos) > fresh::Urges(*sensed, pos))) sensed = &c;  // (ours: steps close by before a callout far off)
    }
    if (const Actor* who = lost || sensed ? ActorOf((lost ? lost : sensed)->player) : nullptr; two && (who ? fresh::rushing::Real(*who) : bot.under_fire > 0.5f && bot.fire_real)) meets(true);
    if (lost) {
      const float lost_for = std::chrono::duration<float>(now - lost->seen_at).count();
      const float d = Dist2D(pos, lost->seen_pos);
      // A tank it was stalking with its explosive pack, out of sight now (its own hull, a wall): it goes on to the place
      // behind where it last saw it (from its remembered heading, not where it is now), and throws when it sees it
      // there again (30 Nov 2026, tank trial tank4_k2: the stalk stopped at 29 m when the tank went out of sight).
      if (brain::Kind(lost->kind) == brain::Kind::kArmor && kit.expack >= 0 && bot.heavy_left[3] > 0 && tune.use_equipment &&
          lost_for < tune.memory && !bot.pack_vehicle) {
        bot.plan_pos[0] = lost->seen_pos[0] + std::sin(lost->seen_yaw) * 6.0f, bot.plan_pos[1] = lost->seen_pos[1];
        bot.plan_pos[2] = lost->seen_pos[2] - std::cos(lost->seen_yaw) * 6.0f;
        bot.plan_move = true;
        face = true, std::copy(lost->seen_pos, lost->seen_pos + 3, face_at), face_at[1] += 1.0f;
        bot.pursue_until = now, bot.look_until = {};
        if (now >= bot.next_log && LogSight()) {
          bot.next_log = now + std::chrono::seconds(2);
          REXLOG_INFO("BF bots combat: {} goes on behind the tank it lost sight of ({:.0f} m to the spot)", bot.name,
                      Dist2D(pos, bot.plan_pos));
        }
      }
      // Out of sight from its cover with the enemy still remembered: after 2 to 4 s (a reload, a breath) it steps back
      // out to where it fought from and fights on, its weapon still in hand (29 Nov 2026, the tank trial: a Support
      // bot fired one rocket, went to cover, lost sight of the tank and put its launcher away).
      const bool peeking = bot.peek_set && lost_for < tune.memory &&
                           now - bot.cover_since > std::chrono::duration<float>(bot.peek_wait) &&
                           Dist2D(pos, bot.peek_from) > 1.5f;
      if (bot.peek_set && (lost_for >= tune.memory || Dist2D(pos, bot.peek_from) <= 1.5f) &&
          now - bot.cover_since > std::chrono::duration<float>(bot.peek_wait))
        bot.peek_set = false;
      if (peeking) {
        if (!bot.peek_logged && LogSight()) {
          bot.peek_logged = true;
          REXLOG_INFO("BF bots combat: {} peeks out of cover to where it fought from ({:.0f} m), its enemy last seen {:.1f} s "
                      "ago",
                      bot.name, Dist2D(pos, bot.peek_from), lost_for);
        }
        std::copy(bot.peek_from, bot.peek_from + 3, bot.plan_pos);
        bot.plan_move = true;
        face = true, std::copy(lost->seen_pos, lost->seen_pos + 3, face_at), face_at[1] += 1.2f;
        bot.pursue_until = now;  // (no pursuit or watching meanwhile)
      }
      // After it (to its last seen place, carefully), or hold and watch that place a few seconds.
      if (!peeking && !bot.plan_move && now >= bot.pursue_until && lost_for < 1.0f) {
        const bool go = brain::Pursue(tune, lost_for, d, enemies_near, bot.defending, Rand01());
        bot.pursue_until = now + std::chrono::seconds(go ? 8 : 4);
        bot.look_until = go ? Clock::time_point{} : now + std::chrono::seconds(3) + std::chrono::milliseconds(int(Rand01() * 2000));
        std::copy(lost->seen_pos, lost->seen_pos + 3, bot.look_at);
        if (go) std::copy(lost->seen_pos, lost->seen_pos + 3, bot.plan_pos);
        if (LogSight())
          REXLOG_INFO("BF bots combat: {} {} where it lost its enemy {:.0f} m off", bot.name,
                      go ? "goes carefully to" : "holds and watches", d);
      }
      if (now < bot.pursue_until && bot.look_until == Clock::time_point{} && lost_for < tune.memory) {
        bot.plan_move = true;
        face = true, std::copy(lost->seen_pos, lost->seen_pos + 3, face_at), face_at[1] += 1.2f;
      }
    }
    // Watching a place (where it lost an enemy) holds it there; a new sound, a sight half made out or fire coming its
    // way still turns its head (29 Nov 2026, the behind_run scenario: a bot watching the place in front of it never
    // turned to the running feet behind it).
    const bool new_cue = sensed && sensed->awareness > 0.3f && now - sensed->heard_at < std::chrono::seconds(2);
    if (now < bot.look_until) {
      face = true, std::copy(bot.look_at, bot.look_at + 3, face_at), face_at[1] += 1.2f;
      bot.plan_move = true;
      std::copy(pos, pos + 3, bot.plan_pos);  // holds where it is
    }
    if ((!face || (now < bot.look_until && (new_cue || (sensed && sensed->visible))) || (sensed && fresh::AtItsBack(*sensed, pos, now))) &&
        sensed && (sensed->awareness > 0.3f || fresh::AtItsBack(*sensed, pos, now))) {
      // Something it noticed but has not made out: it looks that way (where it was in sight, else where it was heard),
      // the same thing for 1.5 s at least.
      if (bot.face_player && now < bot.face_until)
        for (const Bot::Contact& c : bot.contacts)
          if (c.player == bot.face_player && !c.spotted && c.awareness > 0.15f) sensed = &c;
      if (sensed->player != bot.face_player) bot.face_player = sensed->player, bot.face_until = now + std::chrono::milliseconds(1500);
      face = true;
      if (sensed->visible) std::copy(sensed->seen_pos, sensed->seen_pos + 3, face_at);
      else std::copy(sensed->heard_pos, sensed->heard_pos + 3, face_at);
      face_at[1] += 1.2f;
    }
    // A tank it knows of but has not in sight (heard, or a team mate's callout), within 160 m, and something in its kit
    // that hurts it: it goes to meet it, to a point 45 m short of it, facing it (TekRantGaming, 29 Nov 2026: "Supporting
    // anti vehicle engagements"). Without such a weapon: out of its way if it comes within 50 m.
    if (!bot.plan_move && !face) {
      for (const Bot::Contact& c : bot.contacts) {
        if (brain::Kind(c.kind) != brain::Kind::kArmor || c.spotted) continue;
        const float d = Dist2D(pos, c.heard_pos);
        if (d > 160.0f || now - c.heard_at > std::chrono::seconds(6)) continue;
        face = true, std::copy(c.heard_pos, c.heard_pos + 3, face_at), face_at[1] += 1.0f;
        if (brain::CanHurtArmor(kit, bot.heavy_left) && tune.use_equipment) {
          if (d > 55.0f) {
            const float a = YawTo(c.heard_pos, pos);
            bot.plan_pos[0] = c.heard_pos[0] - std::sin(a) * 45.0f, bot.plan_pos[1] = pos[1];
            bot.plan_pos[2] = c.heard_pos[2] + std::cos(a) * 45.0f;
            bot.plan_move = true;
          }
        } else if (d < 50.0f) {
          RetreatPoint(pos, c.heard_pos, team, bot.plan_pos);
          bot.plan_move = true, bot.plan = uint8_t(brain::Plan::kAvoid);
        }
        break;
      }
    }
    // Under fire from something it cannot see: cover from that way, as often as its settings say.
    if (bot.under_fire > 0.5f && !bot.plan_move && now >= bot.plan_until) {
      bot.plan_until = now + std::chrono::seconds(3);
      if (Rand01() < tune.cover_use) {
        float cp[3];
        if (FindCover(ctx, base, soldier, pos, bot.fire_from, false, team, cp)) {
          std::copy(cp, cp + 3, bot.plan_pos);
          bot.plan = uint8_t(brain::Plan::kCover), bot.cover_at = now;
          if (LogSight())
            REXLOG_INFO("BF bots combat: {} is shot at by something it cannot see: cover {:.0f} m off", bot.name,
                        Dist2D(pos, cp));
        }
      }
      face = true, std::copy(bot.fire_from, bot.fire_from + 3, face_at), face_at[1] += 1.2f;
    }
    if (brain::Plan(bot.plan) == brain::Plan::kCover && now < bot.plan_until) bot.plan_move = true;
  }
  // The flag: the nearest one its team does not hold; with all held, the nearest one (to hold it). A bot keeps its
  // flag until its team holds it (no turning back and forth as others come and go), or 60 s at most.
  int best = -1;
  float best_d = 1e9f;
  // A flag it was pinned short of (Bot::pin_at) is left alone until shun_until.
  auto shunned = [&](int i) { return i == bot.shun_flag && now < bot.shun_until; };
  const bool no_boat = sea::On() && now < bot.no_boat_until;  // ours
  const std::vector<int> mates = sea::Mates(base, team, bot.player);  // ours: who of its side goes where
  // (A defender keeps its own side's flag too: until 29 Nov 2026 a bot that chose to defend went back to attacking at
  // its next think, a quarter of a second later, since only a flag its side did not hold was kept.)
  const bool keep = bot.goal >= 0 && bot.goal < int(g.flags.size()) && now < bot.goal_until &&
                    (FlagOwner(base, g.flags[bot.goal]) != team || bot.defending) && !shunned(bot.goal) &&
                    !(no_boat && sea::Between(pos, g.flags[bot.goal].pos));
  if (keep) {
    best = bot.goal, best_d = Dist2D(pos, g.flags[best].pos);
  } else if (bot.goal_until < now && Rand01() > (AttackShare() + (1.0 - AttackShare()) * 0.6 * aggro) * bot.jitter[4]) {
    // Defending, as the players do part of the time: its side's nearest held flag.
    for (size_t i = 0; i < g.flags.size(); ++i) {
      const Flag& f = g.flags[i];
      if (!f.takeable || FlagOwner(base, f) != team || shunned(int(i))) continue;
      const float d = Dist2D(pos, f.pos) + sea::Far(pos, f.pos, no_boat) + sea::kMate * float(mates[i]);
      if (d < best_d) best_d = d, best = int(i);
    }
  }
  if (best < 0) {
    for (int pass = 0; pass < 2 && best < 0; ++pass)
      for (size_t i = 0; i < g.flags.size(); ++i) {
        const Flag& f = g.flags[i];
        if (!f.takeable || shunned(int(i))) continue;
        if (pass == 0 && (FlagOwner(base, f) == team || (no_boat && sea::Between(pos, f.pos)))) continue;
        const float d = Dist2D(pos, f.pos) + sea::Far(pos, f.pos, no_boat) + sea::kMate * float(mates[i]);
        if (d < best_d) best_d = d, best = int(i);
      }
  }
  if (sea::On() && best >= 0) best_d = Dist2D(pos, g.flags[size_t(best)].pos);
  // A flag of its side being taken (its capture going down: enemies in its area), within 150 m: two bots in three that
  // are not fighting go back to hold it, as players answer "we're losing B" (TekRantGaming, 29 Nov 2026: "Recognising
  // when an objective is under threat").
  if (!tc && bot.index % 3 != 0) {
    for (size_t i = 0; i < g.flags.size(); ++i) {
      const Flag& f = g.flags[i];
      if (!f.takeable || !f.entity || !Readable(f.entity, 0xA4) || shunned(int(i))) continue;
      if (Load32(base, f.entity + 0x80) != uint32_t(team)) continue;
      const float prog = LoadF(base, f.entity + 0xA0), rate = LoadF(base, f.entity + 0x9C);
      if (!(prog < 99.0f && prog > 0.0f && rate < 0.0f)) continue;
      const float d = Dist2D(pos, f.pos);
      if (d > 150.0f || (best >= 0 && int(i) != best && best_d < 25.0f && FlagOwner(base, g.flags[size_t(best)]) != team))
        continue;  // (not when it is about to take one itself)
      if (best != int(i) && (LogSight() || REXCVAR_GET(bf_bots_log_detail)))
        REXLOG_INFO("BF bots: {} goes back to hold flag '{}' ({:.0f} m): the enemy is taking it ({:.0f}%)", bot.name, f.name,
                    d, prog);
      best = int(i), best_d = d, bot.defending = true, bot.goal_until = now + std::chrono::seconds(45);
      if (bot.goal == best) break;
      bot.goal = best;
      std::memcpy(bot.goal_pos, f.pos, sizeof(bot.goal_pos));
      break;
    }
  }
  // Its squad (the squads' orders and leaders, BotsTick): a bot-led squad goes for its leader's order; a member far from
  // its leader (over 30 m, the leader nearer the flag) catches up with it first. In a player's squad: the flag the
  // player is at (within 50 m), else with the player.
  bool following = false;
  float follow[3] = {};
  {
    const uint32_t sq = Load32(base, bot.player + 52);
    const auto lead = sq < 24 ? g.leaders.find({team, sq}) : g.leaders.end();
    if (lead != g.leaders.end()) {
      const uint32_t leader = lead->second;
      float lp[3] = {};
      // (The leader's player read only while its memory is there: a leader who left to even the teams was freed, and
      // reading it took a server down, a finding of upstream pull request 149.)
      const uint32_t lso = Readable(leader, 292) ? Load32(base, leader + 288) : 0;
      const bool alive = lso && Readable(lso, 0x140) && Position(ctx, base, lso, lp);
      if (!IsBot(leader)) {
        if (alive) {
          int by_flag = -1;
          float by_d = 50.0f;
          for (size_t i = 0; i < g.flags.size(); ++i)
            if (g.flags[i].takeable && Dist2D(lp, g.flags[i].pos) < by_d) by_d = Dist2D(lp, g.flags[i].pos), by_flag = int(i);
          if (by_flag >= 0) best = by_flag, best_d = Dist2D(pos, g.flags[size_t(by_flag)].pos);
          else if (!sea::Between(pos, lp)) following = true, std::copy(lp, lp + 3, follow);  // (ours: not over the sea)
        }
      } else if (const auto order = g.orders.find({team, sq}); order != g.orders.end() && order->second.flag >= 0 &&
                                    size_t(order->second.flag) < g.flags.size() && !shunned(order->second.flag) &&
                                    !(no_boat && sea::Between(pos, g.flags[size_t(order->second.flag)].pos)) &&
                                    // (ours: first the flag on the island where it stands)
                                    !(sea::Spread() && best >= 0 && FlagOwner(base, g.flags[size_t(best)]) != team && !sea::Between(pos, g.flags[size_t(best)].pos) &&
                                      sea::Between(pos, g.flags[size_t(order->second.flag)].pos))) {
        best = order->second.flag, best_d = Dist2D(pos, g.flags[size_t(best)].pos);
        if (leader != bot.player && alive && Dist2D(pos, lp) > 30.0f && !sea::Between(pos, lp) && Dist2D(lp, g.flags[size_t(best)].pos) + 10.0f < best_d)
          following = true, std::copy(lp, lp + 3, follow);
      }
    }
  }
  // The benchmark's battle (its own match's server only): every bot's flag is the battle's, whoever holds it.
  if (const int battle = BattleFlag(); battle >= 0) {
    best = battle, best_d = Dist2D(pos, g.flags[size_t(battle)].pos), following = false;
  }
  if (best != bot.goal && best >= 0) {
    bot.goal = best;
    bot.goal_until = now + std::chrono::seconds(60);
    bot.defending = FlagOwner(base, g.flags[best]) == team;
    bot.sprinter = Rand01() < SprintShare() * 1.6 * bot.jitter[0] * (1.0 + 0.5 * aggro);
    std::memcpy(bot.goal_pos, g.flags[best].pos, sizeof(bot.goal_pos));
    bot.goal_moved_off = false;
    if (REXCVAR_GET(bf_bots_log_detail))
      REXLOG_INFO("BF bots: {} goes for flag '{}' ({:.0f} m, held by {})", bot.name, g.flags[best].name, best_d,
                FlagOwner(base, g.flags[best]));
  }
  if (best < 0 && bot.errand)  // (ours: it has somewhere to go, whatever flags there are)
    for (size_t i = 0; i < g.flags.size(); ++i)
      if (const float d = Dist2D(pos, g.flags[i].pos); d < best_d) best_d = d, best = int(i);
  if (best < 0) {
    bot.forward = 0;
    return;
  }
  // At the flag: in its capture area (the game's own list), or within kAtFlag of its pole (which may stand on a roof):
  // wander about it, a new spot now and then.
  const bool in_area = InCaptureArea(base, g.flags[best], bot.player, soldier);
  if (in_area && !bot.was_in_area && REXCVAR_GET(bf_bots_log_detail))
    REXLOG_INFO("BF bots: {} is in flag '{}''s area", bot.name, g.flags[best].name);
  bot.was_in_area = in_area;
  // (A fight's move, to cover, back or after a lost enemy, takes the bot off its flag's ways for now: bot.plan_move.)
  const bool at_flag = (in_area || best_d < kAtFlag) && !bot.plan_move && !bot.errand;
  if (!at_flag && bot.no_reach >= 2) {
    // The pole itself out of reach (two plans in a row ended short): a spot 6 to 14 m round it instead.
    const float a = Rand01() * 2 * kPi, r = 6.0f + Rand01() * 8.0f;
    bot.goal_pos[0] = g.flags[best].pos[0] - std::sin(a) * r;
    bot.goal_pos[2] = g.flags[best].pos[2] + std::cos(a) * r;
    bot.no_reach = 0;
  }
  // (Ours: it holds a spot for a while and looks about. Until then a new spot was picked the moment one was reached, so the
  // bots at a flag walked about without an end.)
  const bool stands = fresh::On(fresh::kStand);
  if (!at_flag) bot.held_spot = false;
  if (stands && at_flag && !bot.held_spot && Dist2D(pos, bot.goal_pos) < 1.5f) {
    bot.held_spot = true;
    bot.wander_at = now + std::chrono::milliseconds(5000 + int(Rand01() * 9000));
  }
  if (at_flag && ((!stands && Dist2D(pos, bot.goal_pos) < 2.0f) || now >= bot.wander_at)) {
    bot.held_spot = false;
    // A spot its side fought or waited from (what was learned), two times in three when there is one; else anywhere
    // about the flag.
    // Not on a team mate's spot (TekRantGaming, 29 Nov 2026: "Avoiding unnecessary clustering"): three tries for one
    // with nobody of its side within 4 m.
    for (int tries = 0; tries < 3; ++tries) {
      if (!(Rand01() < 0.67f && LearnedSpot(g.flags[best].pos, team, 22.0f, bot.goal_pos))) {
        bot.goal_pos[0] = g.flags[best].pos[0] + (Rand01() - 0.5f) * 16;
        bot.goal_pos[1] = pos[1];
        bot.goal_pos[2] = g.flags[best].pos[2] + (Rand01() - 0.5f) * 16;
      }
      bool crowded = false;
      for (const Actor& a : actors)
        if (a.team == team && a.player != bot.player && Dist2D(a.pos, bot.goal_pos) < 4.0f) crowded = true;
      if (!crowded) break;
    }
    bot.wander_at = now + std::chrono::seconds(6 + int(Rand01() * 6));
    // And it watches where the enemy's kills came from about here.
    float threat[3];
    bot.watching = LearnedThreat(g.flags[best].pos, team, 90.0f, threat);
    if (bot.watching) bot.watch_yaw = YawTo(pos, threat);
    else if (stands) bot.watching = true, bot.watch_yaw = YawTo(g.flags[best].pos, bot.goal_pos);  // outward
  }
  if (!at_flag) bot.watching = false;
  if (REXCVAR_GET(bf_bots_log_detail) && now >= bot.next_log)
    REXLOG_INFO("BF bots: {} squad plan: following {} ({:.0f} {:.0f}), at flag {}, goal {:.0f} {:.0f}", bot.name, following,
                follow[0], follow[2], at_flag, bot.goal_pos[0], bot.goal_pos[2]);
  if (following && !at_flag) {
    // Toward its leader, a few metres off its side; there, it stays.
    const float side = (bot.index % 2 ? 1.0f : -1.0f) * 4.0f;
    bot.goal_pos[0] = follow[0] + side, bot.goal_pos[1] = follow[1], bot.goal_pos[2] = follow[2] + side;
    if (Dist2D(pos, follow) < 7.0f) std::copy(pos, pos + 3, bot.goal_pos);
  }
  // Pressing on (its side's aggression, Pressure): an enemy another bot saw near it, faced on the way (from 0.25) and
  // hunted within 45 m (from 0.6, not while holding a flag); a flag attacked from the side (from 0.5: two bots in
  // three, a point 30 to 60 m off the straight way, until 55 m from the flag); a leader short of the flag it attacks
  // (50 to 100 m off) waits for two of its squad within 25 m of it, 12 s at most.
  bool moved_off = following && !at_flag;
  const Pressure::Contact* contact = nullptr;
  if (aggro >= 0.25f && (team == 1 || team == 2)) {
    float cd = 60.0f;
    for (const auto& c : pressure.contacts[team])
      if (now - c.at < std::chrono::seconds(5) && Dist2D(pos, c.pos) < cd) cd = Dist2D(pos, c.pos), contact = &c;
    if (contact && aggro >= 0.6f && cd < 45.0f && !(at_flag && bot.defending) && !following) {
      std::copy(contact->pos, contact->pos + 3, bot.goal_pos);
      moved_off = true;
    }
  }
  if (!moved_off && aggro >= 0.5f && !bot.defending && !at_flag && bot.index % 3 != 0) {
    if (bot.flank_goal != best) {
      // The point: off the straight way at 40% of the way from the flag, to the bot's own side of it.
      const float dx = pos[0] - g.flags[best].pos[0], dz = pos[2] - g.flags[best].pos[2];
      const float len = std::max(std::sqrt(dx * dx + dz * dz), 1.0f);
      const float off = std::clamp(len * 0.4f, 30.0f, 60.0f) * (bot.index % 2 ? 1.0f : -1.0f);
      bot.flank_pos[0] = g.flags[best].pos[0] + dx * 0.4f + (-dz / len) * off;
      bot.flank_pos[1] = g.flags[best].pos[1];
      bot.flank_pos[2] = g.flags[best].pos[2] + dz * 0.4f + (dx / len) * off;
      bot.flank_goal = best, bot.flank_done = best_d < 80.0f;
    }
    if (!bot.flank_done && (Dist2D(pos, bot.flank_pos) < 15.0f || best_d < 55.0f)) bot.flank_done = true;
    if (!bot.flank_done) {
      std::copy(bot.flank_pos, bot.flank_pos + 3, bot.goal_pos);
      moved_off = true;
    }
  }
  if (!moved_off && aggro >= 0.5f && !bot.defending && !following && (base[bot.player + 132] & 0x80) && best_d > 50.0f &&
      best_d < 100.0f) {
    if (bot.regroup_goal != best) bot.regroup_goal = best, bot.regroup_until = now + std::chrono::seconds(12);
    const uint32_t sq = Load32(base, bot.player + 52);
    int members = 0, close = 0;
    for (const Bot& o : g.bots) {
      if (o.player == bot.player || Load32(base, o.player + 52) != sq || int(Load32(base, o.player + 48)) != team) continue;
      const uint32_t os = Load32(base, o.player + 288);
      float op[3];
      if (!os || !CachedPosition(ctx, base, os, op)) continue;
      ++members;
      if (Dist2D(op, pos) < 25.0f) ++close;
    }
    if (now < bot.regroup_until && close < std::min(2, members)) {
      std::copy(pos, pos + 3, bot.goal_pos);
      moved_off = true;
    }
  }
  // Present Run (xmas_presents.cpp): a present to pick up, a tree to take its present to, a carrier to hunt. A carrier
  // keeps running for its tree rather than turning to fight (its fight's moves dropped; it still shoots as it runs).
  {
    float present_goal[3];
    bool carrying = false;
    if (bf1943::xmas_presents::BotGoal(bot.player, team, pos, present_goal, &carrying)) {
      std::copy(present_goal, present_goal + 3, bot.goal_pos), moved_off = true;
      if (carrying) bot.plan_move = false;
      if (REXCVAR_GET(bf_bots_log_detail) && now >= bot.next_log)
        REXLOG_INFO("BF bots: {} Present Run goal {:.0f} {:.0f} {:.0f} ({})", bot.name, present_goal[0], present_goal[1],
                    present_goal[2], carrying ? "carrying" : "fetching or hunting");
    }
  }
  if (fresh::Presses(bot, pos) || (!bot.target && fresh::GoesOn(bot))) bot.plan_move = bot.peek_set = false;
  if (float wait[3]; !at_flag && !bot.errand && sea::Waits(bot, pos, moved_off ? bot.goal_pos : g.flags[size_t(best)].pos, wait)) std::copy(wait, wait + 3, bot.goal_pos), moved_off = true;  // ours
  if (bot.errand && !bot.plan_move) std::copy(bot.errand_at, bot.errand_at + 3, bot.goal_pos), moved_off = true;  // (ours)
  if (bot.plan_move) std::copy(bot.plan_pos, bot.plan_pos + 3, bot.goal_pos), moved_off = true;
  // Walking back along its own trail (getting unstuck, below): that point is its goal until it is there (10 s at most).
  if (now < bot.backtrack_until && !bot.plan_move) {
    if (Dist2D(pos, bot.backtrack_pos) < 2.0f) bot.backtrack_until = now;
    else std::copy(bot.backtrack_pos, bot.backtrack_pos + 3, bot.goal_pos), moved_off = true;
  }
  if (!moved_off && bot.goal_moved_off && !at_flag) std::copy(g.flags[best].pos, g.flags[best].pos + 3, bot.goal_pos);
  bot.goal_moved_off = moved_off;
  bot.was_following = following && !at_flag, bot.was_at_flag = at_flag;
  // The way there: a path over the navigation grid, planned again every 3 s, when the goal moves, when the path is
  // used up, or when the bot is stuck.
  const uint32_t phys = Load32(base, soldier + 304);
  NoteWater(base, phys);
  // Stuck: under 0.6 m in 2 s while it asks to move (forward or sideways: a bot watching a way while it walks moves
  // by both; before, only forward counted), not while it swings its knife. stucks counts such checks in a row.
  // Frozen: not 5 cm in 6 s while it asks to move (a soldier wedged in the level's collision, or held by something it
  // got onto): the reason logged once (what is near it, what it controls), and B pressed once every 10 s (a player's
  // enter/exit: off a mounted gun; on foot, a melee swing).
  if (std::hypot(bot.forward, bot.strafe) > 0.5f && Dist2D(pos, bot.frozen_at) < 0.05f && std::fabs(pos[1] - bot.frozen_at[1]) < 0.05f) {
    if (bot.frozen_since == Clock::time_point{}) bot.frozen_since = now;
    if (now - bot.frozen_since > std::chrono::seconds(6) && now - bot.frozen_try > std::chrono::seconds(10)) {
      bot.frozen_try = now;
      ++unstick_stats.frozen;
      // Its tries in turn: B (off a mounted gun; on foot a swing), a jump backwards, crouching and backing out (up
      // again 3 s on), and again. The place is kept off for the level by everyone else: the mesh's routes go round
      // it, and the grid's steps into its square are closed.
      const int k = bot.frozen_tries++ % 3;
      if (k == 0) {
        bot.melee_until = now + std::chrono::milliseconds(300);
      } else {
        bot.detour_yaw = WrapAngle(bot.yaw + kPi + (Rand01() - 0.5f) * 1.2f);
        bot.detour_until = now + std::chrono::milliseconds(1500);
        if (k == 1) bot.chute_press_until = now + std::chrono::milliseconds(250);
        else bot.crouch_press_until = now + std::chrono::milliseconds(200), bot.crouch_again_at = now + std::chrono::seconds(3);
      }
      if (bot.frozen_tries == 1) {
        botnav::Block(pos[0], pos[1], pos[2], 1.5f, 3600.0f);
        const int fx = CellOf(pos[0]), fz = CellOf(pos[2]);
        for (int d = 0; d < 8; ++d) {
          const int nx = fx + kDx[d], nz = fz + kDz[d];
          SetStep(nx, nz, kBack[d], false, NavNow() + 3600.0f);
          nav.stuck[StepKey(nx, nz, kBack[d])] = NavNow() + 3600.0f;
        }
      }
      std::string near_list;
      {
        std::vector<uint32_t> vs;
        {
          std::lock_guard lock(g.mutex);
          vs.assign(g.vehicles.begin(), g.vehicles.end());
        }
        for (uint32_t v : vs) {
          float vp[3];
          if (CachedPosition(ctx, base, v, vp) && Dist2D(pos, vp) < 12.0f)
            near_list += fmt::format(" {} {:.1f} m ({:.1f} up)", VehicleName(base, v), Dist2D(pos, vp), vp[1] - pos[1]);
        }
      }
      const uint32_t controls = Load32(base, bot.player + 312);
      REXLOG_INFO("BF bots: {} is frozen at {:.1f} {:.1f} {:.1f} for {:.0f} s (controls {}{}; vehicles within 12 m:{}): {}",
                  bot.name, pos[0], pos[1], pos[2], std::chrono::duration<double>(now - bot.frozen_since).count(),
                  controls == soldier ? std::string("its soldier") : fmt::format("{:08X}", controls),
                  controls && controls != soldier && Readable(controls, 4) ? fmt::format(", vtable {:08X}", Load32(base, controls)) : std::string(),
                  near_list.empty() ? std::string(" none") : near_list,
                  k == 0 ? "B once" : k == 1 ? "a jump backwards" : "crouching, backing out");
    }
  } else {
    std::copy(pos, pos + 3, bot.frozen_at), bot.frozen_since = {};
  }
  if (bot.crouch_again_at != Clock::time_point{} && now >= bot.crouch_again_at) {
    bot.crouch_again_at = {};
    bot.crouch_press_until = now + std::chrono::milliseconds(200);  // (up again)
  }
  bool stuck = false;
  if (now - bot.check_at > std::chrono::seconds(2)) {
    stuck = bot.check_at != Clock::time_point{} && Dist2D(pos, bot.check_pos) < 0.6f &&
            std::hypot(bot.forward, bot.strafe) > 0.5f && now >= bot.melee_until;
    bot.stucks = stuck ? bot.stucks + 1 : 0;
    std::memcpy(bot.check_pos, pos, sizeof(bot.check_pos));
    bot.check_at = now;
  }
  if (now > bot.chute_press_until + std::chrono::milliseconds(900) && fresh::rushing::Jumps(ctx, base, bot, soldier, pos)) bot.chute_press_until = now + std::chrono::milliseconds(250);  // ours: Rush
  // Its trail: a point every 2 m it walks, the last 40 (for walking back the way it came when it cannot get on).
  if (now >= bot.backtrack_until && (bot.trail.empty() || Dist2D(pos, bot.trail.back().data()) >= 2.0f)) {
    bot.trail.push_back({pos[0], pos[1], pos[2]});
    if (bot.trail.size() > 40) bot.trail.pop_front();
  }
  // Its melee swing over: is the way clear now? Then it broke (a fence): the square is remembered as breakable (the
  // next bot there swings first, before pushing at it), and the steps toward it opened again (bots2-0486; before, a
  // fence falling to a bot's swing had never been seen, the guide said so).
  if (bot.melee_check && now >= bot.melee_until) {
    bot.melee_check = false;
    const float mx = -std::sin(bot.melee_yaw), mz = std::cos(bot.melee_yaw);
    // (from where it swung: the ray it was stopped by, again)
    const float* at = bot.melee_at;
    const float lo[3] = {at[0], at[1] + 0.8f, at[2]}, lo_to[3] = {at[0] + mx * 1.5f, at[1] + 0.8f, at[2] + mz * 1.5f};
    float f = 1.0f;
    const bool still_there = Ray(ctx, base, soldier, lo, lo_to, &f) && f < 0.99f;
    if (!still_there) {
      const int cx = CellOf(at[0]), cz = CellOf(at[2]);
      const int ax = CellOf(at[0] + mx * 1.2f), az = CellOf(at[2] + mz * 1.2f);
      nav.breakable.insert(CellKey(ax, az));
      const int ddx = (ax > cx) - (ax < cx), ddz = (az > cz) - (az < cz);
      for (int d = 0; d < 8; ++d)
        if (kDx[d] == ddx && kDz[d] == ddz && (ddx || ddz)) {
          SetStep(cx, cz, d, true), SetStep(ax, az, kBack[d], true);
          nav.stuck.erase(StepKey(cx, cz, d));
        }
      botnav::Unblock(at[0] + mx * 1.0f, at[2] + mz * 1.0f, 1.5f);
      ++unstick_stats.broke;
      nav.knife_tries.erase(CellKey(ax, az));
      REXLOG_INFO("BF bots: {} broke what was in its way at {:.1f} {:.1f} {:.1f} with its melee: the way is clear", bot.name,
                  pos[0], pos[1], pos[2]);
    }
  }
  // A planned swing (before pushing at it): the next point of its way lies past a fence (the navigation mesh's fence
  // lines, or a square where a swing cleared the way before), within 2.5 m, and something is there at the waist.
  if (now >= bot.melee_until && !bot.path.empty() && Dist2D(pos, bot.path.front().data()) < 2.5f) {
    const bool fence_next = (bot.path_mesh && !bot.path_fence.empty() && bot.path_fence.front()) ||
                            nav.breakable.count(CellKey(CellOf(bot.path.front()[0]), CellOf(bot.path.front()[2])));
    if (fence_next && !nav.no_break.count(CellKey(CellOf(bot.path.front()[0]), CellOf(bot.path.front()[2])))) {
      const float yaw = YawTo(pos, bot.path.front().data());
      const float mx = -std::sin(yaw), mz = std::cos(yaw);
      const float reach = std::min(Dist2D(pos, bot.path.front().data()) + 0.8f, 3.0f);
      const float lo[3] = {pos[0], pos[1] + 0.8f, pos[2]}, lo_to[3] = {pos[0] + mx * reach, pos[1] + 0.8f, pos[2] + mz * reach};
      float f = 1.0f;
      // (within a melee's reach: 1.3 m; further off it walks on and looks again at its next think)
      if (Ray(ctx, base, soldier, lo, lo_to, &f) && f < 0.99f && f * reach <= 1.3f && !VehicleNear(ctx, base, pos, 6.0f) &&
          !SoldierAhead(pos, mx, mz, f * reach, soldier)) {
        int& tries = nav.knife_tries[CellKey(CellOf(bot.path.front()[0]), CellOf(bot.path.front()[2]))];
        if (tries < 2) {
          ++tries;
          ++unstick_stats.melee, ++unstick_stats.melee_planned;
          std::copy(pos, pos + 3, bot.melee_at), bot.melee_yaw = yaw, bot.melee_check = true;
          bot.melee_until = now + std::chrono::seconds(3);  // (the melee weapon taken, then swung)
          REXLOG_INFO("BF bots: {} knifes the fence in its way at {:.1f} {:.1f} {:.1f} ({:.1f} m, planned)", bot.name, pos[0],
                      pos[1], pos[2], f * reach);
        }
      }
    }
  }
  // Back along the trail to a point 10 m or more off (the way it came was walkable), that point its goal for 10 s; the
  // trail is cut there, so a second time goes further back. Without such a point (a new life), a walk in a random way.
  // Never up a fall (brain::TrailClimbable): the trail is cut where it climbs a wall. With the fall right behind it,
  // the trail is dropped and the bot's next route is the mesh's (or the grid's) from where it stands.
  auto start_backtrack = [&](const char* why) {
    bot.back_route.clear();
    bool fell = false;
    float fell_rise = 0.0f;
    {
      const float* prev = pos;
      for (auto it = bot.trail.rbegin(); it != bot.trail.rend(); ++it) {
        if (!brain::TrailClimbable((*it)[1] - prev[1], Dist2D(prev, it->data()))) {
          fell = true, fell_rise = (*it)[1] - prev[1];
          bot.trail.erase(bot.trail.begin(), it.base());  // (the points up there, and all before them)
          break;
        }
        prev = it->data();
      }
    }
    while (!bot.trail.empty() && Dist2D(pos, bot.trail.back().data()) < 10.0f)
      bot.back_route.push_back(bot.trail.back()), bot.trail.pop_back();
    if (fell && bot.trail.empty() && !bot.back_route.empty() && Dist2D(pos, bot.back_route.back().data()) >= 2.0f) {
      // (the trail ends at the fall within 10 m: its last point below the fall is where it walks back to, unless that is
      // within 2 m: it would be there at once, f20_guadalcanal_mesh's "1 m back")
      bot.trail.push_back(bot.back_route.back()), bot.back_route.pop_back();
    }
    if (fell && bot.trail.empty()) {
      bot.back_route.clear();
      bot.backtrack_until = {};
      bot.path.clear(), bot.replan_at = now;
      ++unstick_stats.backtracks, ++unstick_stats.falls;
      REXLOG_INFO("BF bots: {} {} ({}): its trail climbs {:.1f} m right behind it (it fell there): a route from here instead",
                  bot.name, brain::UnstickName(brain::Unstick::kBacktrack), why, fell_rise);
      return;
    }
    if (fell) ++unstick_stats.falls;
    if (!bot.trail.empty()) {
      std::copy(bot.trail.back().begin(), bot.trail.back().end(), bot.backtrack_pos);
      bot.back_route.push_back(bot.trail.back());
      bot.trail.pop_back();
      bot.backtrack_until = now + std::chrono::seconds(10);
      bot.path.clear(), bot.replan_at = now;
      std::copy(bot.backtrack_pos, bot.backtrack_pos + 3, bot.goal_pos);
      // (a goal moved off its flag's: when the walk back is over, its flag is its goal again. Before, the trail's point
      // stayed its goal: a bot there stood still, its goal reached, 343 s in f20_guadalcanal_mesh)
      bot.goal_moved_off = true;
    } else {
      bot.detour_yaw = Rand01() * 2 * kPi - kPi;
      bot.detour_until = now + std::chrono::milliseconds(2500);
    }
    ++unstick_stats.backtracks;
    if (REXCVAR_GET(bf_bots_log_detail))
      REXLOG_INFO("BF bots: {} {} ({}): {}", bot.name, brain::UnstickName(brain::Unstick::kBacktrack), why,
                  bot.backtrack_until > now ? fmt::format("to {:.1f} {:.1f}, {:.0f} m back", bot.backtrack_pos[0],
                                                          bot.backtrack_pos[2], Dist2D(pos, bot.backtrack_pos))
                                            : std::string("no trail yet, a random way"));
  };
  // What holds a pinned bot (its log): rays 1.5 m ahead along its facing at 0.3, 0.6, 0.9 and 1.5 m over its feet (the
  // distance to a hit, - for none), and the soldiers within 1.5 m of it.
  auto pin_probe = [&]() {
    std::string out = " ahead";
    const float fx = -std::sin(bot.yaw), fz = std::cos(bot.yaw);
    for (float h : {0.3f, 0.6f, 0.9f, 1.5f}) {
      const float a[3] = {pos[0], pos[1] + h, pos[2]}, b[3] = {pos[0] + fx * 1.5f, pos[1] + h, pos[2] + fz * 1.5f};
      float f = 1.0f;
      const bool hit = Ray(ctx, base, soldier, a, b, &f) && f < 0.99f;
      out += hit ? fmt::format(" {:.1f}", f * 1.5f) : std::string(" -");
    }
    int close = 0;
    for (const Bot& o : g.bots) {
      if (&o == &bot || !o.player) continue;
      const uint32_t os = Load32(base, o.player + 288);
      float op[3];
      if (os && os != soldier && CachedPosition(ctx, base, os, op) && Dist2D(op, pos) < 1.5f &&
          std::fabs(op[1] - pos[1]) < 2.0f)
        ++close;
    }
    return out + fmt::format(", {} soldiers within 1.5 m, path {}", close, bot.path.size());
  };
  // Pinned: off its flag, its goal more than 4 m off, and come less than 3 m in 20 s (the side steps, knife, backing
  // off and walking back below have not got it past): its flag is given up for 2 minutes (another one, or its squad's
  // order unless that is the same flag) and it walks back along its trail, again every 20 s while it stays pinned.
  // Until bots2-0486 a bot still pinned 25 s on stopped pushing for 20 s: to a player, a bot standing still as if it
  // had given up (TekRantGaming, 1 Dec 2026; 30 such stops in a 62-bot match, 18 in a 30-bot one). A soldier pressed
  // against a wall costs the game's input step more than a walking one (27 Nov 2026: 0.13 ms a tick against 0.08), so
  // the trail walk takes it off the wall as the rest did.
  float pinned_s = 0;
  // No nearer its flag in 45 s while it goes for it (a ladder that took it back and forth: the pin timer below resets
  // whenever it comes 3 m, so it alone may never reach "give the flag up"; review of 1 Dec 2026): that flag is given up.
  // (a fight or a plan's move is no failure to progress: the clock starts again; a walk back is no progress)
  // (nor is holding a place near its flag, or at the spot it was sent to: run f10_guadalcanal_mesh gave flags up 21 to
  // 32 m from them)
  if (best != bot.progress_flag || at_flag || tc || bot.plan_move || now - bot.enemy_seen_at < std::chrono::seconds(10) ||
      best_d < 40.0f || Dist2D(pos, bot.goal_pos) < 6.0f || bot.errand)  // (ours: an errand is not that flag)
    bot.progress_flag = best, bot.progress_d = best_d, bot.progress_at = now;
  else if (best_d < bot.progress_d - 3.0f) bot.progress_d = best_d, bot.progress_at = now;
  else if (now - bot.progress_at > std::chrono::seconds(45) && !following) {
    REXLOG_INFO("BF bots: {} came no nearer flag '{}' in 45 s ({:.0f} m): gives it up for 2 minutes", bot.name,
                g.flags[best].name, best_d);
    ++unstick_stats.pinned;
    bot.shun_flag = best, bot.shun_until = now + std::chrono::minutes(2);
    bot.goal = -1, bot.goal_until = now;
    bot.progress_flag = -1;
  }
  {
    const bool asked = !at_flag && Dist2D(pos, bot.goal_pos) > 4.0f;
    const bool came = Dist2D(pos, bot.pin_at) >= 3.0f;
    const bool idle = fresh::On(fresh::kWalk) && now - bot.pin_seen > std::chrono::milliseconds(1500);  // (ours: it stood because it wanted to)
    bot.pin_seen = now;
    if (!asked || came || idle || bot.pin_since == Clock::time_point{}) {
      if (!asked || came) bot.pin_level = 0;
      std::copy(pos, pos + 3, bot.pin_at), bot.pin_since = now;
    } else {
      pinned_s = std::chrono::duration<float>(now - bot.pin_since).count();
      if (pinned_s >= 20.0f) {
        ++bot.pin_level;
        bot.pin_since = now, pinned_s = 0;
        ++unstick_stats.pinned;
        if (bot.goal == best || bot.pin_level == 1) {
          bot.shun_flag = best, bot.shun_until = now + std::chrono::minutes(2);
          bot.goal = -1, bot.goal_until = now;  // a new flag at its next think
        }
        REXLOG_INFO("BF bots: {} is pinned at {:.1f} {:.1f} {:.1f} ({:.0f} m from its goal, {:.0f} m from flag '{}'{};{}): "
                    "{}",
                    bot.name, pos[0], pos[1], pos[2], Dist2D(pos, bot.goal_pos), best_d, g.flags[best].name,
                    bot.pin_level > 1 ? fmt::format(", {} times", bot.pin_level) : std::string(), pin_probe(),
                    brain::UnstickName(brain::Unstick::kNewGoal));
        if (fresh::On(fresh::kWalk) && bot.path_mesh && !bot.mount)  // ours: the next routes, everybody's, keep off what held it
          botnav::Block(pos[0] - std::sin(bot.want_yaw) * 0.9f, pos[1], pos[2] + std::cos(bot.want_yaw) * 0.9f, 1.0f, 180.0f);
        if (fresh::On(fresh::kWalk)) {
          if (fresh::Trap(pos)) botnav::Block(pos[0], pos[1], pos[2], 2.5f, 3600.0f);
          if (bot.pin_level >= 3 && !tc) bot.wedged = true;  // (BotsTick ends its life: a new one, elsewhere)
        }
        if (bot.mount) bot.off_vehicle = bot.mount, bot.off_until = now + std::chrono::minutes(2), bot.mount = 0;
        start_backtrack("pinned 20 s");
      }
    }
  }
  // (Ours: who follows somebody far off does not need a new way for each four metres.)
  const bool goal_moved = Dist2D(bot.goal_pos, bot.path_goal) > (fresh::On(fresh::kWalk) ? std::max(4.0f, 0.1f * Dist2D(pos, bot.goal_pos)) : 4.0f);
  // Ours: the last metres to a vehicle, and any way to one from off the mesh (a carrier's deck): straight at it.
  const bool straight = bot.errand && bot.errand_vehicle && !bot.plan_move && now >= bot.detour_until &&
                        (Dist2D(pos, bot.goal_pos) < 8.0f || fresh::OpenTo(ctx, base, soldier, pos, bot.goal_pos) || (botnav::Loaded() ? !botnav::OnMesh(pos, 0.25f) : LineWalkable(pos, bot.goal_pos)));
  if (straight) {
    bot.path.assign(1, {bot.goal_pos[0], bot.goal_pos[1], bot.goal_pos[2]}), bot.path_fence.assign(1, 0), bot.path_mesh = true;
    std::copy(pos, pos + 3, bot.path_from), std::memcpy(bot.path_goal, bot.goal_pos, sizeof(bot.path_goal));
    fresh::rushing::RoundHulls(ctx, base, bot, pos);  // ours: Rush, past the other boats
  }
  // At most kSearchesPerTick searches a server tick (the optimization pass: 23 bots replanning in one tick cost tens
  // of milliseconds); a bot left over keeps its path and plans at its next think. A stuck bot plans at once.
  // (A search that found no way is not run again at every think while its path stays empty: 2 s on. Run p1_guad30: a
  // bot boxed in at Guadalcanal's 121.8 363.0 searched 4 times a second for minutes.)
  // Ours: pushed off its way behind a corner: a new way from here, not into the wall along the old one.
  if (fresh::On(fresh::kWalk) && bot.path_mesh && !bot.path.empty() && !straight && now >= bot.detour_until && now >= bot.corner_at &&
      Dist2D(pos, bot.path.front().data()) > 0.5f && !botnav::Straight(pos, bot.path.front().data()))
    bot.replan_at = now, bot.corner_at = now + std::chrono::milliseconds(800);
  float held_yaw = bot.yaw;  // (ours) the way a stuck bot was walking, which need not be the way it faces
  const bool want_plan = !(straight && !stuck) && (stuck || (bot.path.empty() && now >= bot.no_way_until) || goal_moved || now >= bot.replan_at);
  if (want_plan && (g.searches_left > 0 || stuck)) {
    --g.searches_left;
    bool complete = false, starved = false;
    // Stuck on a mesh route: the spot just ahead kept off for 20 s (what the mesh did not have: a vehicle, a soldier, a
    // corner too tight), and the next plan goes round it.
    if (stuck && bot.path_mesh && !bot.path.empty()) {
      const float yaw = YawTo(pos, bot.path.front().data());
      if (fresh::On(fresh::kWalk)) held_yaw = yaw;
      // (Ours: only where the mesh takes the ground ahead for free and no soldier stands there. Before, a bot at the wall
      // beside a doorway closed the doorway for everybody.)
      const bool open = !fresh::On(fresh::kWalk) || (botnav::Straight(pos, bot.path.front().data()) &&
                                                     !SoldierAhead(pos, -std::sin(yaw), std::cos(yaw), 1.5f, soldier));
      if (AuditOn())
        REXLOG_INFO("BF bots walk: {} is held at {:.1f} {:.1f} {:.1f} on its way to {:.1f} {:.1f} ({} points, {}, {}{}{})", bot.name, pos[0], pos[1],
                    pos[2], bot.path.front()[0], bot.path.front()[2], bot.path.size(), bot.path_whole ? "a whole way" : "a way that ends short",
                    open ? "open on the mesh" : "not open on the mesh, or a soldier", botnav::OnMesh(pos, 0.25f) ? "" : ", off the mesh",
                    fresh::rushing::Before(base, bot, soldier, pos, bot.path.front().data()));
      const bool known = open && fresh::rushing::Known(base, soldier, pos, bot.path.front().data());  // ours: Rush, a sandbag or a box, and the next way goes round it
      if (open && !known && !((fresh::rushing::On() || sea::Apart()) && fresh::rushing::Swims(pos)))  // (the map's pieces of water are too large to close)
        botnav::Block(pos[0] - std::sin(yaw) * 1.0f, pos[1], pos[2] + std::cos(yaw) * 1.0f, 0.8f, 20.0f);
      if (open && !known && fresh::On(fresh::kWalk) && bot.stucks >= 2) botnav::Tight(pos[0] - std::sin(yaw) * 0.5f, pos[1], pos[2] + std::cos(yaw) * 0.5f);
      // (In Rush also where the mesh leads through a crack or a ray meets something, and nobody stands before him: the foot of Iwo Jima's tower.)
      if ((known || !open) && fresh::rushing::On() && bot.stucks >= 2 && !SoldierAhead(pos, -std::sin(yaw), std::cos(yaw), 1.5f, soldier)) botnav::Tight(pos[0] - std::sin(yaw) * 0.5f, pos[1], pos[2] + std::cos(yaw) * 0.5f);
    }
    // Stuck with a path: the step it was taking is closed for a minute (something the rays did not see: a railing, a
    // fence's gap too small, a slope too steep), and the next plan goes round it.
    if (stuck && !bot.path.empty()) {
      const int cx = CellOf(pos[0]), cz = CellOf(pos[2]);
      const int ddx = (CellOf(bot.path.front()[0]) > cx) - (CellOf(bot.path.front()[0]) < cx);
      const int ddz = (CellOf(bot.path.front()[2]) > cz) - (CellOf(bot.path.front()[2]) < cz);
      for (int d = 0; d < 8; ++d)
        if (kDx[d] == ddx && kDz[d] == ddz) {
          SetStep(cx, cz, d, false, NavNow() + 60.0f);
          if (nav.stuck.size() > 4096)  // the expired ones dropped now and then
            for (auto it = nav.stuck.begin(); it != nav.stuck.end();)
              it = it->second <= NavNow() ? nav.stuck.erase(it) : std::next(it);
          nav.stuck[StepKey(cx, cz, d)] = NavNow() + 60.0f;
        }
    }
    const auto ways = learn.ways_in.find(g.flags[best].name);
    ++cost.searches;
    // Far from a goal at its flag: the search to a point along the level's best way there (field::Waypoint).
    float plan_to[3] = {bot.goal_pos[0], bot.goal_pos[1], bot.goal_pos[2]};
    bool by_field = false;
    int by_flag = best;  // ours: an errand's place has another flag near it than the bot's own, and searched the whole level
    if (bot.errand && fresh::On(fresh::kWalk))
      for (size_t i = 0; i < g.flags.size(); ++i)
        if (Dist2D(g.flags[i].pos, bot.goal_pos) < Dist2D(g.flags[size_t(by_flag)].pos, bot.goal_pos)) by_flag = int(i);
    // (Ours: not in Rush. Its points are where a side starts: the way there led the attackers to the defenders' start.)
    if (!fresh::rushing::On() && Dist2D(pos, bot.goal_pos) > field::kFrom && Dist2D(bot.goal_pos, g.flags[size_t(by_flag)].pos) < field::kFrom &&
        field::Waypoint(by_flag, pos, plan_to))
      by_field = Dist2D(plan_to, bot.goal_pos) > 4.0f;
    if (!by_field) std::copy(bot.goal_pos, bot.goal_pos + 3, plan_to);
    // Round the tanks it knows of and has nothing for (seen or heard in the last 15 s): 35 m round each, four times the
    // cost (TekRantGaming, 29 Nov 2026: "Avoid blindly walking directly towards the tank").
    std::vector<std::array<float, 4>> danger;
    if (!brain::CanHurtArmor(kit, bot.heavy_left) || !tune.use_equipment)
      for (const Bot::Contact& c : bot.contacts)
        if (brain::Kind(c.kind) == brain::Kind::kArmor) {
          const bool seen = now - c.seen_at < std::chrono::seconds(15);
          const float* at = seen ? c.seen_pos : c.heard_pos;
          if (seen || now - c.heard_at < std::chrono::seconds(15)) danger.push_back({at[0], at[2], 35.0f, 4.0f});
        }
    // Over the navigation mesh where the level has one (bots2-0486, bot_nav.h): to the same point the grid's search
    // goes to (the field's waypoint when far off), its costs the grid's learned ones (often
    // walked cheaper, where its side died dearer, the ways into its flag) and the tanks to keep away from. Off the mesh
    // (a deck, a vehicle's side) or without one: the grid.
    std::vector<std::array<float, 3>> fresh;
    bool by_mesh = false;
    float shore[3];
    if (fresh::rushing::Ashore(ctx, base, bot, pos, SeaAim(bot), shore)) {
      fresh.push_back({shore[0], shore[1], shore[2]}), bot.path_fence.assign(1, 0), by_mesh = true;  // ours: straight to the best shore
    } else if (sea::Between(pos, plan_to)) {  // ours: no search over the open sea, which has no end: straight on, or to its boat
      fresh.push_back({plan_to[0], plan_to[1], plan_to[2]}), bot.path_fence.assign(1, 0), by_mesh = true;
    } else if (botnav::Loaded()) {
      const std::unordered_map<uint64_t, float>* way_map = ways != learn.ways_in.end() ? &ways->second : nullptr;
      const bool rush = fresh::rushing::On();  // ours: there a much used way is no cheaper, or they all run on one line
      const fresh::rushing::Lane lane = fresh::rushing::LaneOf(bot);
      const botnav::CostFn mesh_cost = [&](const float* a, const float* b) {
        const int ax = CellOf(a[0]), az = CellOf(a[2]), bx = CellOf(b[0]), bz = CellOf(b[2]);
        const int ddx = (bx > ax) - (bx < ax), ddz = (bz > az) - (bz < az);
        float c = 1.0f;
        if (ddx || ddz)
          for (int d = 0; d < 8; ++d)
            if (kDx[d] == ddx && kDz[d] == ddz) c = LearnedCost(StepKey(ax, az, d), CellKey(bx, bz), team, way_map);
        for (const auto& dz : danger) {
          const float ex = b[0] - dz[0], ez = b[2] - dz[1];
          if (ex * ex + ez * ez < dz[2] * dz[2]) c *= dz[3];
        }
        return (rush ? std::max(c, 1.0f) * lane.Cost(b) : c) * fresh::rushing::Closed(team, b);  // ours: Rush, its border and each man's line
      };
      std::vector<botnav::PathPoint> mp;
      bool mesh_complete = false;
      // Walking back while off the mesh: the search would start from the mesh's nearest polygon, which may lie past
      // the fence it is held by; the trail it came by is its way (below, as for a start off the mesh).
      const bool trail_back = now < bot.backtrack_until && !bot.back_route.empty() && !botnav::OnMesh(pos, 0.25f);
      int miss = botnav::kMissNone;
      // (To the field's waypoint when far from its flag, as the grid's search: a route across Wake cost 2.5 ms, one
      // 80 m along the level's best way a fraction of it.)
      if (!trail_back && botnav::FindPath(pos, plan_to, mesh_cost, &mp, &mesh_complete, &miss) && !mp.empty()) {
        // Ours: a way that ends short of the point on the level's grid (it may lie on a roof or behind a wall): the whole way then.
        if (!mesh_complete && by_field && fresh::On(fresh::kWalk)) {
          std::vector<botnav::PathPoint> whole;
          bool all = false;
          --g.searches_left, ++cost.searches;
          if (botnav::FindPath(pos, bot.goal_pos, mesh_cost, &whole, &all, &miss) && !whole.empty() && all) mp.swap(whole), mesh_complete = true;
        }
        by_mesh = true, complete = mesh_complete, bot.path_whole = mesh_complete;
        if (fresh::On(fresh::kWalk)) fresh::RoundCorners(pos, mp);
        fresh::rushing::Walks(ctx, base, bot, soldier, pos, mp);  // ours: Rush, side by side and round what the map does not know
        bot.path_fence.clear();
        for (const botnav::PathPoint& q : mp) fresh.push_back({q.p[0], q.p[1], q.p[2]}), bot.path_fence.push_back(q.fence);
        ++unstick_stats.mesh_paths;
      } else {
        if (!trail_back) {
          ++unstick_stats.mesh_misses;
          ++unstick_stats.miss[std::clamp(miss, 0, int(botnav::kMissKinds) - 1)];
        }
        if (REXCVAR_GET(bf_bots_log_detail) && (miss == botnav::kMissStart || miss == botnav::kMissEnd))
          REXLOG_INFO("BF bots: {} plans {} the navigation mesh at {:.1f} {:.1f} {:.1f} (to {:.1f} {:.1f} {:.1f})", bot.name,
                      miss == botnav::kMissStart ? "from off" : "to a goal off", pos[0], pos[1], pos[2], plan_to[0],
                      plan_to[1], plan_to[2]);
        // Off the mesh (in a corner the mesh left out, on something it did not keep): straight to the mesh's nearest
        // point within 8 m first, a route from there at the next plan (run ab2_wake_mesh: bots that had been pushed
        // off the mesh followed grid routes into a pocket by Wake's shore and stood there frozen).
        float np[3];
        if (trail_back || (miss == botnav::kMissStart && now < bot.backtrack_until && !bot.back_route.empty())) {
          // Off the mesh, walking back: along the trail it came by (the points after the one nearest it).
          size_t from = 0;
          float best_d = 1e9f;
          for (size_t i = 0; i < bot.back_route.size(); ++i)
            if (const float d = Dist2D(pos, bot.back_route[i].data()); d < best_d) best_d = d, from = i;
          if (best_d < 1.5f) ++from;
          for (size_t i = std::min(from, bot.back_route.size() - 1); i < bot.back_route.size(); ++i)
            fresh.push_back(bot.back_route[i]);
          by_mesh = true, complete = true;
          bot.path_fence.assign(fresh.size(), 0);
          ++unstick_stats.trail_routes;
        } else if (miss == botnav::kMissHere) {
          // Already there (the goal on the bot's own polygon, in sight): straight to it. (Until 2 Dec 2026 these fell
          // through to a grid search: 381 of 3,889 searches in f13_guadalcanal_mesh, all of its mesh misses.)
          by_mesh = true, complete = true;
          fresh.push_back({plan_to[0], plan_to[1], plan_to[2]});
          bot.path_fence.assign(1, 0);
        } else if (botnav::Nearest(pos, 8.0f, np) && Dist2D(pos, np) > 0.3f) {
          by_mesh = true, complete = false;
          fresh.push_back({np[0], np[1], np[2]});
          bot.path_fence.assign(1, 0);
        }
      }
    }
    if (!by_mesh) {
      fresh = FindPath(ctx, base, soldier, pos, plan_to, &complete, &starved, team,
                       ways != learn.ways_in.end() ? &ways->second : nullptr, danger.empty() ? nullptr : &danger);
      bot.path_fence.clear();
      ++unstick_stats.grid_paths;
    }
    bot.path_mesh = by_mesh;
    // A search the ray budget cut short before its first step leaves nothing: the bot keeps the path it had (not when
    // stuck on it), else it waits for its next plan (below) instead of running straight at a goal hundreds of metres
    // off. 27 Nov 2026, Guadalcanal: a crowd of stuck bots in the bases' alleys, each searching at once, spent the
    // budget for one another; their plans came back empty, they ran at the walls, stuck again, for minutes on end.
    if (starved) ++cost.cut_short;
    if (!(fresh.empty() && starved && !stuck && !bot.path.empty())) {
      bot.path = std::move(fresh), std::copy(pos, pos + 3, bot.path_from);
      fresh::rushing::RoundHulls(ctx, base, bot, pos);  // ours: Rush, who swims goes round the boats that lie there
    }
    bot.plan_starved = starved && bot.path.empty();
    if (!complete && !starved && !bot.path.empty() && Dist2D(bot.path.back().data(), bot.goal_pos) > 4.0f) ++bot.no_reach;
    if (complete) bot.no_reach = 0;
    std::memcpy(bot.path_goal, bot.goal_pos, sizeof(bot.path_goal));
    bot.replan_at = now + std::chrono::seconds(complete ? 6 : 2);
    if (bot.path.empty() && starved) bot.replan_at = now + std::chrono::milliseconds(500);  // the budget, next ticks
    if (bot.path.empty() && !starved && !stuck && !complete) {
      // No way found from here (a spawn inside walls the grid has closed): a walk in a random direction for 2 s. (An
      // empty path that is complete is a goal in the bot's own cell: there already, nothing to log; 27 Nov 2026, most
      // of US Central's "finds no way" lines on Guadalcanal were squad members beside their leader, goal = their spot.)
      if (now >= bot.no_path_log) {
        bot.no_path_log = now + std::chrono::seconds(10);
        std::string around;
        const int cx = CellOf(pos[0]), cz = CellOf(pos[2]);
        for (int d = 0; d < 8; ++d) {
          const auto c = nav.cells.find(CellKey(cx + kDx[d], cz + kDz[d]));
          const auto own = nav.cells.find(CellKey(cx, cz));
          const int st = own == nav.cells.end() ? -1 : (own->second.open >> d) & 1 ? 1 : (own->second.closed >> d) & 1 ? 2 : -1;
          around += fmt::format(" [{},{}: {} y {:.1f} step {}]", kDx[d], kDz[d],
                                c == nav.cells.end() ? -1 : int(c->second.state),
                                c == nav.cells.end() ? 0.0f : c->second.y, st);
        }
        REXLOG_INFO("BF bots: {} finds no way from {:.1f} {:.1f} {:.1f} (water {:.1f}):{}", bot.name, pos[0], pos[1],
                    pos[2], nav.water, around);
      }
      // Walled in by closures (bots2-0486, study cause B): every step out of its square closed while a neighbour is
      // walkable ground. A bot stuck here again and again closed them one by one (60 s each), until no way was left and
      // it ran straight at its goal, into the wall (Guadalcanal's Japanese base, 120 364: 18 "finds no way" there in
      // one match). Those closures (and the rays' 20 s ones) were wrong for at least one step: cleared, the rays try
      // again. Closed by the ground (a drop, a ledge, a low roof) stays closed.
      {
        const int cx = CellOf(pos[0]), cz = CellOf(pos[2]);
        auto own = nav.cells.find(CellKey(cx, cz));
        int shut = 0, ground_near = 0;
        for (int d = 0; d < 8; ++d) {
          const auto st = nav.stuck.find(StepKey(cx, cz, d));
          const bool by_stuck = st != nav.stuck.end() && NavNow() < st->second;
          if (by_stuck || (own != nav.cells.end() && ((own->second.closed >> d) & 1))) ++shut;
          const auto c = nav.cells.find(CellKey(cx + kDx[d], cz + kDz[d]));
          if (c != nav.cells.end() && c->second.state == 1) ++ground_near;
        }
        if (shut == 8 && ground_near > 0) {
          int cleared = 0;
          for (int d = 0; d < 8; ++d) cleared += int(nav.stuck.erase(StepKey(cx, cz, d)));
          if (own != nav.cells.end()) {
            for (int d = 0; d < 8; ++d) cleared += ((own->second.closed & own->second.retry) >> d) & 1;
            own->second.closed &= uint8_t(~own->second.retry);
            own->second.retry = 0;
          }
          ++unstick_stats.walls_cleared;
          REXLOG_INFO("BF bots: {} is walled in at {:.1f} {:.1f} {:.1f} by closed steps: {} of them cleared, the rays try "
                      "them again", bot.name, pos[0], pos[1], pos[2], cleared);
          bot.replan_at = now;
        }
      }
      // Instead of a random walk and then straight at the goal: back the way it came (a random way without a trail).
      bot.no_way_until = now + std::chrono::seconds(2);
      if (now >= bot.backtrack_until && now >= bot.detour_until) start_backtrack("no way from here");
    }
    // Stuck before something low (the user, 19 Nov 2026: "They should now be able to melee breakable fences to get
    // through the obstacle"): blocked within 1.5 m at the waist (0.8 m) but clear over the head (2.4 m), as a fence,
    // a railing or a low wall is: the knife at it for 2 s (B, the knife's button on foot: the HUD's knife picture is
    // button_b; digital concept 13, as a player's B sets it on foot: run bot86_2), twice at most in a row before going
    // round as below. A fence the game lets break falls; a wall stays, and the next try goes round. Not within 6 m of a
    // vehicle: B there gets in it.
    // Issue 86 (bots "getting stuck on fences ... should break fences with melee"): until 28 Nov 2026 this never ran.
    // Ray returns false when nothing is hit, so the clear ray over the head failed the test (run bot86_2: 96 stuck bots
    // blocked at the waist and clear over the head, none knifed), and its press added concept 16, which no button sets.
    bool vault = false;
    if (bot.vault_look != Clock::time_point{} && now >= bot.vault_look) {
      bot.vault_look = {};
      const float along = (pos[0] - bot.vault_from[0]) * bot.vault_dir[0] + (pos[2] - bot.vault_from[2]) * bot.vault_dir[1];
      const bool over = along > bot.vault_len + 0.2f;
      fresh::vault_totals.over += over;
      if (!over) fresh::no_vault.insert(CellKey(CellOf(bot.vault_from[0] + bot.vault_dir[0]), CellOf(bot.vault_from[2] + bot.vault_dir[1])));
      if (over) bot.replan_at = now;
      if (AuditOn()) REXLOG_INFO("BF bots walk: {} {} at {:.1f} {:.1f} {:.1f} ({} of {} tries)", bot.name, over ? "jumped over it" : "did not get over it", bot.vault_from[0], bot.vault_from[1], bot.vault_from[2], fresh::vault_totals.over, fresh::vault_totals.tried);
    }
    bool fence = false;
    float f_low = -1.0f, f_high = -1.0f;  // (the detail log's: -1 not tried)
    // (bots2-0486: the melee's tries count per square, for every bot (nav.knife_tries); before, any check without a
    // stuck reset them, and the side step after two swings always made one, so one bot swung 44 times at one wall.)
    const float fx = -std::sin(held_yaw), fz = std::cos(held_yaw);
    const int cx = CellOf(pos[0]), cz = CellOf(pos[2]);
    const int ax = CellOf(pos[0] + fx * 1.2f), az = CellOf(pos[2] + fz * 1.2f);
    const uint64_t ahead_cell = CellKey(ax, az);
    if (stuck && !nav.no_break.count(ahead_cell)) {
      int& tries = nav.knife_tries[ahead_cell];
      if (tries >= 2) {
        // Swung at twice and still held here: it does not break (a sandbag wall, a concrete kerb, barbed wire): never
        // swung at again this level, and the step toward it closed for the level, so the plans go round it (YaPB's
        // "unbreakable" mark after its 3.5 s at a breakable).
        nav.no_break.insert(ahead_cell);
        ++unstick_stats.no_break;
        const int ddx = (ax > cx) - (ax < cx), ddz = (az > cz) - (az < cz);
        for (int d = 0; d < 8; ++d)
          if (kDx[d] == ddx && kDz[d] == ddz && (ddx || ddz)) {
            SetStep(cx, cz, d, false, NavNow() + 3600.0f);
            nav.stuck[StepKey(cx, cz, d)] = NavNow() + 3600.0f;
          }
        if (bot.path_mesh) botnav::Block(pos[0] + fx * 1.0f, pos[1], pos[2] + fz * 1.0f, 1.2f, 3600.0f);
        REXLOG_INFO("BF bots: {} finds what is low in its way at {:.1f} {:.1f} {:.1f} does not break: it goes round",
                    bot.name, pos[0], pos[1], pos[2]);
      } else {
        // Stuck before something low (the user, 19 Nov 2026: "They should now be able to melee breakable fences to get
        // through the obstacle"): blocked within 1.5 m at the waist (0.8 m) but clear over the head (2.4 m), as a
        // fence, a railing or a low wall is: melee at it for 2 s (B on foot, a player's melee: the wrench, bayonet or
        // knife of its kit; digital concept 13, run bot86_2). Not within 6 m of a vehicle: B there gets in it.
        const float low[3] = {pos[0], pos[1] + 0.8f, pos[2]}, low_to[3] = {pos[0] + fx * 1.5f, pos[1] + 0.8f, pos[2] + fz * 1.5f};
        const float high[3] = {pos[0], pos[1] + 2.4f, pos[2]}, high_to[3] = {pos[0] + fx * 1.5f, pos[1] + 2.4f, pos[2] + fz * 1.5f};
        f_low = f_high = 1.0f;
        const bool low_hit = Ray(ctx, base, soldier, low, low_to, &f_low) && f_low < 0.99f;
        if (low_hit) Ray(ctx, base, soldier, high, high_to, &f_high);  // (nothing hit: false, the fraction left at 1)
        // (Ours: the first time only where the map has a fence. A stone or a sandbag does not break.)
        const bool knife = !fresh::On(fresh::kWalk) || !bot.path_mesh || bot.stucks >= 2 || (!bot.path_fence.empty() && bot.path_fence.front());
        vault = low_hit && f_high > 0.99f && !(bot.path_mesh && !bot.path_fence.empty() && bot.path_fence.front()) && !VehicleNear(ctx, base, pos, 4.0f) &&
                !SoldierAhead(pos, fx, fz, 2.5f, soldier) && fresh::CanVault(ctx, base, soldier, pos, fx, fz, f_low * 1.5f);
        if (low_hit && !vault && knife && f_high > 0.99f && !VehicleNear(ctx, base, pos, 6.0f) && !SoldierAhead(pos, fx, fz, f_low * 1.5f, soldier)) {
          fence = true;
          ++tries;
          ++unstick_stats.melee;
          std::copy(pos, pos + 3, bot.melee_at), bot.melee_yaw = held_yaw, bot.melee_check = true;
          bot.melee_until = now + std::chrono::seconds(3);  // (the melee weapon taken, then swung)
          REXLOG_INFO("BF bots: {} knifes something low in its way at {:.1f} {:.1f} {:.1f} ({:.1f} m)", bot.name, pos[0],
                      pos[1], pos[2], f_low * 1.5f);
        }
      }
    }
    if (stuck && !fence) {
      // Stuck on something the grid does not know (a vehicle, a soldier, a corner, a ledge): the next step up the
      // ladder (bot_brain.h UnstickStage): a side step (with a jump every second time: A, as the parachute's press,
      // digital concepts 12 and 29), backing off the way it came, a new way (the step closed above), then back along
      // its trail; pinned 20 s, a new flag (above).
      ++unstick_stats.stuck;
      // Off the navigation mesh (no polygon within 1 m) and stuck twice: straight to walking back the way it came
      // (film_jptrap11: the strip behind a fence, where side steps and backing off only pressed it against the fence).
      // (Off: no polygon within 0.25 m. A bot pressed against a wall stands within 0.1 m of the mesh, which keeps
      // 0.4 m from walls; those behind the fence stood 0.3 to 0.9 m off it, f16_guadalcanal_mesh.)
      const bool off_floor = fresh::rushing::OffFloor(pos);  // (ours, in Rush: only another floor's mesh is near)
      const bool off_mesh = bot.stucks >= 2 && botnav::Loaded() && (off_floor || !botnav::OnMesh(pos, 0.25f));
      // Off it, with the mesh within 3 m: every other time, straight for the mesh's nearest point instead (a jump on
      // with it when that point is over its feet, or every fourth time). The trail alone failed there: a bot that fell
      // off Guadalcanal's Japanese base hill stood 0.24 m off the strip's floor, its trail up the fall behind it
      // (f20_guadalcanal_mesh, 72 stuck checks).
      float to_mesh[3];
      const bool step_on = off_mesh && !off_floor && bot.stucks % 2 == 0 && botnav::Nearest(pos, 3.0f, to_mesh) &&
                           Dist2D(pos, to_mesh) > 0.05f;
      const brain::Unstick stage = off_mesh ? brain::Unstick::kBacktrack : brain::UnstickStage(bot.stucks, pinned_s);
      // A jump only over something at its feet (a kerb, a step: blocked at 0.3 m, clear at the waist), never at a fence
      // or a low wall: bots that jumped there landed on top and stuck fast (run ab2_guadalcanal_mesh: frozen 0.5 to
      // 0.9 m over the ground at Guadalcanal's Japanese pier, their own soldier in control, no vehicle near).
      bool kerb = false;
      {
        const float foot[3] = {pos[0], pos[1] + 0.3f, pos[2]}, foot_to[3] = {pos[0] + fx * 1.2f, pos[1] + 0.3f, pos[2] + fz * 1.2f};
        const float waist[3] = {pos[0], pos[1] + 0.8f, pos[2]}, waist_to[3] = {pos[0] + fx * 1.5f, pos[1] + 0.8f, pos[2] + fz * 1.5f};
        float ff = 1.0f, fw = 1.0f;
        kerb = Ray(ctx, base, soldier, foot, foot_to, &ff) && ff < 0.99f && !(Ray(ctx, base, soldier, waist, waist_to, &fw) && fw < 0.99f);
      }
      if (fresh::rushing::Along(bot, pos, held_yaw, now)) {  // ours: in the water of the sea map
      } else if (vault) {
        ++fresh::vault_totals.tried;
        bot.detour_yaw = held_yaw, bot.detour_until = now + std::chrono::milliseconds(1100);
        bot.chute_press_until = now + std::chrono::milliseconds(250);
        std::copy(pos, pos + 3, bot.vault_from), bot.vault_dir[0] = fx, bot.vault_dir[1] = fz, bot.vault_len = f_low * 1.5f;
        bot.vault_look = now + std::chrono::milliseconds(1300);
      } else if (step_on) {
        ++unstick_stats.onto_mesh;
        // (past the point by 0.5 m, so it ends on the polygon, not at its edge)
        bot.detour_yaw = YawTo(pos, to_mesh);
        bot.detour_until = now + std::chrono::milliseconds(int(std::clamp(Dist2D(pos, to_mesh) + 0.5f, 0.8f, 3.0f) * 500.0f));
        const bool up = to_mesh[1] - pos[1] > 0.3f;
        if (up || bot.stucks % 4 == 0) bot.chute_press_until = now + std::chrono::milliseconds(250);
        if (REXCVAR_GET(bf_bots_log_detail))
          REXLOG_INFO("BF bots: {} is stuck at {:.1f} {:.1f} {:.1f} ({} times), off the navigation mesh: steps onto it, {:.2f} m "
                      "off ({:.2f} up){}",
                      bot.name, pos[0], pos[1], pos[2], bot.stucks, Dist2D(pos, to_mesh), to_mesh[1] - pos[1],
                      up || bot.stucks % 4 == 0 ? ", with a jump" : "");
      } else if (fresh::On(fresh::kWalk) && bot.stucks == 1 && !off_mesh && f_low > 0.99f && f_high > 0.99f &&
                 !SoldierAhead(pos, fx, fz, 1.5f, soldier) && !VehicleNear(ctx, base, pos, 4.0f)) {
        // Ours: nothing at the waist and nothing over the head, so what holds it is low (a stone, a beam, a sill): over it, as
        // a player hops. A side step only came back to the same stone.
        bot.detour_yaw = held_yaw, bot.detour_until = now + std::chrono::milliseconds(800);
        bot.chute_press_until = now + std::chrono::milliseconds(250);
        if (AuditOn()) REXLOG_INFO("BF bots walk: {} hops at {:.1f} {:.1f} {:.1f}", bot.name, pos[0], pos[1], pos[2]);
      } else switch (stage) {
        case brain::Unstick::kSideStep:
          ++unstick_stats.side_steps;
          bot.detour_yaw = WrapAngle(bot.yaw + (Rand01() < 0.5f ? -1 : 1) * (1.2f + Rand01()));
          bot.detour_until = now + std::chrono::milliseconds(900);
          if (kerb) bot.chute_press_until = now + std::chrono::milliseconds(250);
          break;
        case brain::Unstick::kBackOff:
          ++unstick_stats.back_offs;
          bot.detour_yaw = WrapAngle(bot.yaw + kPi + (Rand01() - 0.5f) * 0.8f);
          bot.detour_until = now + std::chrono::milliseconds(1300);
          break;
        case brain::Unstick::kReplan:
          ++unstick_stats.replans;
          bot.detour_yaw = WrapAngle(bot.yaw + (bot.stucks % 2 ? -1.0f : 1.0f) * (1.6f + Rand01() * 0.6f));
          bot.detour_until = now + std::chrono::milliseconds(1100);
          bot.replan_at = now;
          break;
        default:
          if (now >= bot.backtrack_until) start_backtrack(off_mesh ? "off the navigation mesh" : "stuck again and again");
          break;
      }
      if (!step_on && REXCVAR_GET(bf_bots_log_detail))
        REXLOG_INFO("BF bots: {} is stuck at {:.1f} {:.1f} {:.1f} ({} times), {} (ahead at the waist {:.2f}, over the "
                    "head {:.2f})",
                    bot.name, pos[0], pos[1], pos[2], bot.stucks, brain::UnstickName(stage), f_low, f_high);
    } else if (stuck && REXCVAR_GET(bf_bots_log_detail)) {
      REXLOG_INFO("BF bots: {} is stuck at {:.1f} {:.1f} {:.1f}, something low ahead: the knife (ahead at the waist "
                  "{:.2f}, over the head {:.2f})", bot.name, pos[0], pos[1], pos[2], f_low, f_high);
    }
  }
  // Points already reached drop off; the bot heads for the next one, or the furthest of the next eight it can walk
  // to in a straight line over the grid (LineWalkable: no zigzag from cell to cell, no corner cut).
  // (A mesh route's corners are already the straight way: only the reached ones drop off, with their fence marks.)
  if (fresh::On(fresh::kWalk)) fresh::DropPassed(bot, pos);
  while (!(fresh::On(fresh::kWalk) && bot.path_mesh) && !bot.path.empty() && Dist2D(pos, bot.path.front().data()) < (bot.path_mesh ? 0.8f : 1.4f) &&
         std::fabs(pos[1] - bot.path.front()[1]) < 2.5f) {
    std::copy(bot.path.front().begin(), bot.path.front().end(), bot.path_from);
    bot.path.erase(bot.path.begin());
    if (!bot.path_fence.empty()) bot.path_fence.erase(bot.path_fence.begin());
  }
  if (!bot.path_mesh)
    for (size_t k = std::min<size_t>(bot.path.size(), 8); k >= 2; --k)
      if (LineWalkable(pos, bot.path[k - 1].data())) {
        bot.path.erase(bot.path.begin(), bot.path.begin() + ptrdiff_t(k - 1));  // (the points it cuts past)
        break;
      }
  float want = bot.path.empty() ? YawTo(pos, bot.goal_pos) : YawTo(pos, bot.path.front().data());
  // Off a mesh route's leg by 0.5 m or more (sliding down a hillside it crosses at a slant): back at the leg's line,
  // 2 m on (brain::LegPursuit).
  bool pursuit = false;
  if (bot.path_mesh && !bot.path.empty()) {
    float aim[3] = {0.0f, pos[1], 0.0f};
    if (brain::LegPursuit(bot.path_from[0], bot.path_from[2], bot.path.front()[0], bot.path.front()[2], pos[0], pos[2], 0.5f,
                          2.0f, &aim[0], &aim[2]))
      want = YawTo(pos, aim), pursuit = true;
  }
  // Round what moves or stands in its way (TekRantGaming, 29 Nov 2026: "navigating around vehicles and other dynamic
  // obstacles"): a vehicle within 9 m ahead, or one coming at it within 18 m, and a team mate within 1.5 m ahead.
  bot.walk_dodge = Dodge(pos, want, bot.player, team, bot.errand ? bot.errand_vehicle : 0);
  if (bot.walk_dodge != 0.0f) want = WrapAngle(want + bot.walk_dodge);
  if (now < bot.detour_until) want = bot.detour_yaw;
  bot.steer_why = now < bot.detour_until ? "a detour (a side step, backing off, a walk in a random way)"
                  : bot.path.empty()     ? "no path: straight at its goal"
                  : bot.path_mesh        ? (pursuit ? "its mesh route (back to its leg's line)" : "its mesh route")
                                         : "its grid route";
  bot.want_yaw = want;
  bot.forward = at_flag ? 0.6f : 1.0f;
  if (bot.path.empty() && now >= bot.detour_until &&
      (fresh::There(pos, bot.goal_pos) || (bot.plan_starved && Dist2D(pos, bot.goal_pos) > 4.0f)))
    bot.forward = 0;  // there, or its plan still to come
  const bool alert = (contact != nullptr && !(fresh::Hurries(bot) && Dist2D(pos, contact->pos) > 25.0f)) || face;  // an enemy another bot saw close by, or one it knows of: faced
  float faces = bot.watch_yaw;
  const bool posted = !bot.plan_move && fresh::Posted(bot, &faces);  // (ours: where its job in Capture the Flag has it stand)
  if ((at_flag && bot.watching || posted || alert) && now >= bot.detour_until) {
    // Facing the watched way, moving the wanted way: forward and sideways from the angle between them (strafe -1
    // went to +x facing +z, run bots_s0k).
    // (Ours: at its spot it looks about, 50 degrees to each side of the way it watches.)
    const float sweep = (stands && bot.held_spot) || posted
                            ? 0.9f * std::sin(0.55f * std::chrono::duration<float>(now.time_since_epoch() % std::chrono::hours(1)).count() + float(bot.index))
                            : 0.0f;
    const float watch = face ? (tc ? face_yaw : YawTo(pos, face_at)) : alert ? YawTo(pos, contact->pos) : WrapAngle(faces + sweep);
    if (face) bot.want_pitch = tc ? bot.want_pitch : PitchTo(eye, face_at);
    const float rel = WrapAngle(want - watch);
    const float speed = at_flag ? 0.6f : 0.85f;
    bot.want_yaw = watch;
    const bool there = fresh::There(pos, bot.goal_pos);  // (ours)
    bot.forward = there ? 0.0f : speed * std::cos(rel);
    bot.strafe = there ? 0.0f : speed * std::sin(rel);
    bot.walk_faces = true, bot.walk_speed = there ? 0.0f : speed;
  } else {
    bot.walk_faces = false, bot.walk_speed = bot.forward;
  }
  bot.walk = fresh::On(fresh::kWalk) && bot.walk_speed > 0.0f;  // (bots_walk.inc goes on with it, every tick)
  // Sprint on the way, not at the flag, when turning hard, or watching for an enemy.
  bot.sprint = (bot.sprinter || fresh::Hurries(bot)) && !at_flag && !alert && (bot.errand ? Dist2D(pos, bot.goal_pos) + 8.0f : best_d) > 20.0f && std::fabs(WrapAngle(want - bot.yaw)) < 0.5f;
  // Retreating or out of a tank's way with nothing in sight: it runs.
  if (bot.plan_move && !tc && (brain::Plan(bot.plan) == brain::Plan::kRetreat || brain::Plan(bot.plan) == brain::Plan::kAvoid))
    bot.sprint = std::fabs(WrapAngle(want - bot.yaw)) < 0.5f;
  if (!face && !tc) bot.want_pitch = 0;
  // Swinging its melee at something in its way: it stands at it, facing it (bots2-0486: before, it walked on during the
  // swing, so a swing that missed or a fence it went round could look like a fence broken).
  if (now < bot.melee_until && bot.melee_check && tc) bot.melee_until = now, bot.melee_check = false;  // (a fight first)
  float tank_at[3];
  if (const uint32_t tank = !tc && kit_w.repair >= 0 ? fresh::rushing::Mends(bot, pos) : 0; tank && CachedPosition(ctx, base, tank, tank_at)) {  // ours: Rush, its wrench at a tank
    tank_at[1] += 1.0f;
    bot.walk = false, bot.forward = bot.strafe = 0, bot.sprint = false, bot.melee_check = false;
    bot.want_yaw = YawTo(pos, tank_at), bot.want_pitch = PitchTo(eye, tank_at);
    select(kit_w.repair, "its wrench, for a tank", Dist2D(pos, tank_at));
    bot.fire = bot.held_ok && now >= bot.switch_done, bot.fire_tol = 0.5f;
  } else if (now < bot.melee_until && bot.melee_check) {
    bot.walk = false;
    bot.want_yaw = bot.melee_yaw, bot.want_pitch = -0.15f;
    bot.forward = 0.2f, bot.strafe = 0, bot.sprint = false;
    // Its melee weapon (the wrench, bayonet or knife) taken and swung with the trigger: a player's melee at a fence
    // (bots2-0486: run f7_guadalcanal_mesh, judged from where the bot swung, B on foot broke 2 of 47; B is also the
    // game's enter-a-vehicle concept).
    if (kit_w.melee >= 0) {
      select(kit_w.melee, "its melee weapon, at something in its way", 1.0f);
      bot.melee_swing = bot.held_ok && now >= bot.switch_done;
    }
  } else if (bot.melee_swing || (bot.weapon_slot == kit_w.melee && kit_w.melee >= 0 && !tc)) {
    bot.melee_swing = false;
    if (bot.weapon_slot == kit_w.melee) select(0, "its gun, the swing over", 0.0f);
  }
}

// The tanks bots drive (the user, 19 Nov 2026: "understand how to use the plane and the tank"): the US Sherman and the
// Japanese tank, by name.
bool IsTank(const std::string& name) {
  return name == "Sherman" || name.rfind("Chi", 0) == 0 || name.rfind("chi", 0) == 0 || name.rfind("Type97", 0) == 0 ||
         name.rfind("HaGo", 0) == 0 || name.rfind("Ha_Go", 0) == 0;
}
void VehicleDrive(PPCContext& outer, uint8_t* base, Bot& bot, double dt, const float (&analog)[8]);
namespace fresh { void Steer(uint8_t* base, const Bot& bot, double dt, float (&in)[8]); bool OnIt(uint8_t* base, const Bot& bot, const float to[3], float within); }  // ours: turns the gun (bots_gunner.inc)
bool IsPlane(const std::string& name) { return name == "Corsair" || name == "Zero"; }

// A bot flying a plane, every tick (runs plane1 and plane2, a Corsair: input 0 the throttle, 5 the pitch with +1 the
// nose down, 6 the roll with +1 to the left (the right wing up), 4 the rudder with +1 to the left, 7 the guns; the
// plane holds its attitude, about 40 m/s, off the ground some 8 s after full throttle). Its target: the nearest enemy
// soldier near a flag its side does not hold, else that flag. It takes off (full throttle, level until 25 m/s, then
// the nose up to 30 m over the ground), cruises 100 m over the flags, banks into its turns (the bank wanted grows with
// the heading's error, the roll closes the gap; the stick pulled with the bank), dives on its target from 350 m and
// fires once lined up, and pulls up 75 m over the ground or 90 m from the target. Under 60 m over the ground and
// heading down, it levels its wings and climbs, whatever else it wanted.
#include <bf/reborn/game/bots_fly.inc>  // ours
#include <bf/reborn/game/bots_deck.inc>  // ours

void PlaneTick(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t plane, uint32_t soldier,
               const std::vector<uint32_t>& listed, Clock::time_point now, double dt) {
  float at[3] = {}, hdg = 0;
  if (!Position(ctx, base, plane, at) || !Heading(ctx, base, plane, &hdg)) return;
  PPCContext mc = ctx;
  mc.r3.u64 = plane;
  sub_822A7BB0(mc, base);
  const uint32_t m = mc.r3.u32;
  if (!Readable(m, 64)) return;
  const float nose = LoadF(base, m + 36), bank = std::asin(std::clamp(LoadF(base, m + 4), -1.0f, 1.0f));
  if (bot.plane_last_at != Clock::time_point{}) {
    const double el = std::chrono::duration<double>(now - bot.plane_last_at).count();
    if (el > 0.2) {
      const float d[3] = {at[0] - bot.plane_last[0], at[1] - bot.plane_last[1], at[2] - bot.plane_last[2]};
      bot.plane_speed = float(std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) / el);
      std::copy(at, at + 3, bot.plane_last);
      bot.plane_last_at = now;
    }
  } else {
    std::copy(at, at + 3, bot.plane_last);
    bot.plane_last_at = now;
    bot.plane_start_y = at[1];
  }
  // The ground under it (a ray 400 m down). A ray that finds nothing (the Japanese airfield on Guadalcanal: the
  // player's match of 23 Nov 2026, "400 m up" on the runway, so the pilot banked at 19 m/s and crashed, every take-off)
  // leaves its height over where it got in instead.
  float ground = at[1] - 400.0f;
  bool ground_known = false;
  {
    const float from[3] = {at[0], at[1] - 2.0f, at[2]}, to[3] = {at[0], at[1] - 400.0f, at[2]};
    float f = 1.0f;
    if (Ray(ctx, base, soldier, from, to, &f) && f < 1.0f) ground = at[1] - 2.0f - 398.0f * f, ground_known = true;
  }
  const float height = ground_known ? at[1] - ground : std::max(0.0f, at[1] - bot.plane_start_y);
  const int team = int(Load32(base, bot.player + 48));
  // The target.
  int flag = -1;
  float flag_d = 1e9f, top = -1e9f;
  for (size_t i = 0; i < g.flags.size(); ++i) {
    top = std::max(top, g.flags[i].pos[1]);
    if (!g.flags[i].takeable || FlagOwner(base, g.flags[i]) == team) continue;
    const float d = Dist2D(at, g.flags[i].pos);
    if (d < flag_d) flag_d = d, flag = int(i);
  }
  float target[3] = {at[0], at[1], at[2]};
  bool enemy = false;
  if (flag >= 0) std::copy(g.flags[size_t(flag)].pos, g.flags[size_t(flag)].pos + 3, target);
  // Its target: an enemy its pilot has spotted from the cockpit (Perceive from the plane's nose, a wide cone and
  // twice the range: a pilot looks down and round), nearest first, within 120 m of the flag or shooting at it; until
  // 29 Nov 2026 the nearest enemy soldier near the flag wherever it was, seen or not.
  float best = 1e9f;
  if (now - bot.perceived_at >= std::chrono::milliseconds(250)) {
    const float nose_pitch = std::asin(std::clamp(nose, -1.0f, 1.0f));
    Perceive(ctx, base, bot, soldier, at, hdg, nose_pitch - 0.35f, now, 1.5f, 2.5f, 6.0f);
  }
  for (const Bot::Contact& c : bot.contacts) {
    if (!c.spotted || !c.visible || now < c.react_at) continue;
    const Actor* a = ActorOf(c.player);
    if (!a || a->kind == brain::Kind::kPlane) continue;
    const float near_flag = flag >= 0 ? Dist2D(a->pos, g.flags[size_t(flag)].pos) : 0.0f;
    if (near_flag > 120.0f && !a->firing) continue;
    const float d = Dist2D(at, a->pos);
    if (d < best) best = d, enemy = true, std::copy(a->pos, a->pos + 3, target);
  }
  // Santa's Air Raid (xmas_coral.cpp): its targets (gifts, crackers, Santa, golden gifts, depots) instead. Kills score
  // there too, so its pilots also fight the other team's planes they have spotted: always one within 400 m, and one
  // within 900 m for a third of them (by the bot's own player); aimed where it will be when the bullets get there.
  bool dogfight = false;
  if (bf1943::xmas_coral::RaidOn() && bot.plane_flying) {
    const bool hunter = (bot.player >> 4) % 3 == 0;
    float reach = hunter ? 900.0f : 400.0f;
    for (const Bot::Contact& c : bot.contacts) {
      if (!c.spotted || !c.visible || now < c.react_at) continue;
      const Actor* a = ActorOf(c.player);
      if (!a || a->kind != brain::Kind::kPlane || a->team == team) continue;
      const float dx = a->pos[0] - at[0], dy = a->pos[1] - at[1], dz = a->pos[2] - at[2];
      const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
      if (d >= reach) continue;
      reach = d, dogfight = true;
      const float lead = std::min(d / 300.0f, 1.5f);
      for (int i = 0; i < 3; ++i) target[i] = a->pos[i] + a->vel[i] * lead;
    }
  }
  const bool raid = bf1943::xmas_coral::RaidOn() && (dogfight || bf1943::xmas_coral::PlaneTarget(bot.player, team, at, target));
  if (raid) enemy = true;
  float analog[8] = {};
  bool extending = false;
  analog[0] = 1.0f;
  float want = YawTo(at, target), nose_want = 0.0f;
  const float cruise = (top > -1e8f ? top : at[1]) + 100.0f;
  const float tdx = target[0] - at[0], tdz = target[2] - at[2], tdy = target[1] + 1.0f - at[1];
  const float flat = std::sqrt(tdx * tdx + tdz * tdz), dist = std::sqrt(flat * flat + tdy * tdy);
  if (!bot.plane_flying) {
    // The take-off run: wings level, straight on, the nose up once fast enough.
    want = hdg;
    nose_want = bot.plane_speed > 25.0f ? 0.25f : nose;
    if (height > 30.0f && bot.plane_speed > 25.0f) bot.plane_flying = true;
  } else if (raid && (now < bot.plane_extend_until ||
                      (flat < 230.0f && std::fabs(WrapAngle(want - hdg)) > 0.7f))) {
    // Too near to turn onto (it would only circle it): straight on, level with it, 5 s out, then round again.
    if (now >= bot.plane_extend_until) bot.plane_extend_until = now + std::chrono::milliseconds(5000);
    extending = true;
    want = hdg;
    nose_want = std::clamp((target[1] - at[1]) / 150.0f, -0.25f, 0.3f);
  } else if (raid && flat < 700.0f) {
    // Straight at it, up or down (most of them hang in the air); a depot's dive is ended by the ground's rule below.
    nose_want = std::clamp(tdy / std::max(dist, 1.0f), -0.6f, 0.55f);
  } else if (raid) {
    nose_want = std::clamp((target[1] - at[1]) / 150.0f, -0.3f, 0.35f);
  } else if (enemy && flat < 350.0f && flat > 90.0f && height > 75.0f) {
    nose_want = std::clamp(tdy / std::max(dist, 1.0f), -0.7f, 0.2f);  // the dive
  } else {
    nose_want = std::clamp((cruise - at[1]) / 150.0f, -0.3f, 0.35f);
  }
  const float err = WrapAngle(want - hdg);
  float bank_want = bot.plane_flying ? std::clamp(err * 1.5f, -1.0f, 1.0f) : 0.0f;
  if (height < 60.0f && nose < 0.1f && bot.plane_flying) bank_want = 0.0f, nose_want = 0.45f;  // the ground
  analog[6] = std::clamp((bank_want - bank) * 2.0f, -1.0f, 1.0f);
  analog[5] = std::clamp(-(nose_want - nose) * 3.0f - std::fabs(bank) * 0.3f, -1.0f, 1.0f);
  analog[4] = bot.plane_flying ? std::clamp(err * 0.5f, -0.5f, 0.5f) : std::clamp(err * 1.0f, -1.0f, 1.0f);
  if (enemy && bot.plane_flying && dist < (raid ? 450.0f : 350.0f) && std::fabs(err) < 0.15f &&
      std::fabs(nose - tdy / std::max(dist, 1.0f)) < 0.15f)
    analog[7] = 1.0f;
  if (now >= bot.next_log) {
    bot.next_log = now + std::chrono::seconds(2);
    REXLOG_INFO("BF bots: {} flies at {:.0f} {:.0f} {:.0f} ({:.0f} m up, {:.0f} m/s), heading {:.2f} nose {:.2f} bank {:.2f}, "
                "{} {:.0f} m{}{}",
                bot.name, at[0], at[1], at[2], height, bot.plane_speed, hdg, nose, bank,
                dogfight ? "enemy plane" : raid ? "target" : enemy ? "enemy" : "flag",
                flat, analog[7] > 0 ? ", firing" : "", extending ? ", extending" : "");
  }
  // The aim follows the nose (the guns are fixed).
  bot.yaw = hdg, bot.pitch = std::asin(std::clamp(nose, -1.0f, 1.0f));
  VehicleDrive(ctx, base, bot, dt, analog);
}

// A bot driving a tank, every tick (run tank1: input 0 the throttle, 4 the steering, +1 to the left; the turret aimed
// by the absolute aim, input 7 its gun). Its goal: the nearest flag its side does not hold (else the nearest it holds),
// stopping 18 m short to fight from there. The way: toward the goal, or along the cells the players drove this tank
// over (what it learned) when one of them, 12 to 45 m off, is nearer the goal; rays ahead at the hull's height
// (straight, then six ways up to a radian either side) steer it round what is in front; not moving for 3 s, it backs
// off 1.5 s and turns hard 2 s (26 Nov 2026; a hard turn only before, and it dug in: 85 stuck in 6 min, run fx_guad1).
// The gun: the nearest enemy soldier within 150 m it can see, aimed at, a shot every 2.5 s once the aim has settled.
void TankTick(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t vehicle, uint32_t soldier,
              const std::vector<uint32_t>& listed, Clock::time_point now, double dt) {
  float at[3] = {}, hdg = 0;
  if (!Position(ctx, base, vehicle, at) || !Heading(ctx, base, vehicle, &hdg)) return;
  const int team = int(Load32(base, bot.player + 48));
  float place[3];
  const bool flagged = fresh::TankPlace(team, place);  // ours: Capture the Flag
  if (flagged && now >= bot.next_press && fresh::TankerGoes(bot, team, at, now)) {
    bot.press_until = now + std::chrono::milliseconds(250), bot.next_press = now + std::chrono::milliseconds(1500);
    bot.off_vehicle = vehicle, bot.off_until = now + std::chrono::seconds(45);
    REXLOG_INFO("BF bots flag: {} gets out of its tank for the flag, at {:.0f} {:.0f}", bot.name, at[0], at[2]);
  }
  if (now >= bot.tank_think) {
    bot.tank_think = now + std::chrono::milliseconds(300);
    int best = -1, held = -1;
    float best_d = 1e9f, held_d = 1e9f;
    for (size_t i = 0; i < g.flags.size(); ++i) {
      if (!g.flags[i].takeable || sea::Between(at, g.flags[i].pos)) continue;
      const float d = Dist2D(at, g.flags[i].pos);
      if (FlagOwner(base, g.flags[i]) != team) {
        if (d < best_d) best_d = d, best = int(i);
      } else if (d < held_d) {
        held_d = d, held = int(i);
      }
    }
    bot.tank_goal = best >= 0 ? best : held;
    if (bot.tank_goal >= 0 || flagged) {
      const float* goal = flagged ? place : g.flags[size_t(bot.tank_goal)].pos;
      std::copy(goal, goal + 3, bot.tank_way);
      const auto it = learn.vehicles.find(VehicleKey(base, bot.player));
      // Ours: the way over land that a thread worked out (bots_tank.inc).
      int to = bot.tank_goal;
      if (flagged)
        for (size_t i = 0; i < g.flags.size(); ++i)
          if (to < 0 || Dist2D(g.flags[i].pos, place) < Dist2D(g.flags[size_t(to)].pos, place)) to = int(i);
      // (Capture the Flag: the way leads to the point nearest to the flag. From there on it drives straight at the flag. Before, it went
      // round and round at that point.)
      bool on_the_way = !flagged || (to >= 0 && Dist2D(at, goal) > Dist2D(g.flags[size_t(to)].pos, goal) + 25.0f);
      float rest = 0;
      if (fresh::rushing::On()) to = field::PlaceOf(goal), on_the_way = to >= 0;  // ours: in Rush the ways lead to the stations themselves
      if (fresh::On(fresh::kDrive) && Dist2D(at, goal) > 25.0f && on_the_way && field::TankWay(to, at, bot.tank_way, &rest)) {
        // Ours, in Rush: the only way goes over a place where tanks were held twice. It stays, and its gun does the work from here.
        if (fresh::rushing::On() && Dist2D(at, goal) < 120.0f && rest > 2.5f * Dist2D(at, goal) + 400.0f && now >= bot.tank_rest_until) bot.tank_rest_until = now + std::chrono::seconds(40);
      } else if (it != learn.vehicles.end()) {
        float best_score = Dist2D(at, goal);
        for (const auto& [key, c] : it->second.cells) {
          const float cp[3] = {CellX(key) * kCell + kCell * 0.5f, 0.0f, CellZ(key) * kCell + kCell * 0.5f};
          const float d = Dist2D(at, cp);
          if (d < 12.0f || d > 45.0f) continue;
          const float score = Dist2D(cp, goal) + 0.3f * d;
          if (score < best_score - 4.0f) best_score = score, bot.tank_way[0] = cp[0], bot.tank_way[2] = cp[2];
        }
      }
    }
  }
  float analog[8] = {};
  const float to_goal = flagged ? Dist2D(at, place) : bot.tank_goal >= 0 ? Dist2D(at, g.flags[size_t(bot.tank_goal)].pos) : 0.0f;
  float want = YawTo(at, bot.tank_way);
  // Ours: a gate or a bridge on its way that is little wider than the tank (bots_tank.inc): along the middle, round nothing, no stop in it.
  float middle[3];
  const int lane = field::TankLane(at, bot.tank_way, middle);
  if (lane) want = YawTo(at, middle);
  // What is ahead: rays at the hull's height, straight and to either side.
  auto clear = [&](float yaw) {
    const float from[3] = {at[0], at[1] + 1.4f, at[2]};
    const float to[3] = {at[0] - std::sin(yaw) * 10.0f, at[1] + 1.4f + field::TankRise(at, yaw), at[2] + std::cos(yaw) * 10.0f};
    float f = 1.0f;
    Ray(ctx, base, soldier, from, to, &f);
    return f;
  };
  const float ahead = clear(hdg);
  if (ahead < 0.7f && lane != 2) {
    // Something within 7 m ahead (TekRantGaming, 26 Nov 2026: "bots driving will often run into things"): the clearest
    // of six ways round it, up to a radian either side, the one nearest the way it wants when two are as clear (only
    // two rays half a radian off before, and a turn of 0.8 whatever they found).
    float best_clear = -1.0f, best_yaw = hdg;
    for (float off : {0.35f, -0.35f, 0.7f, -0.7f, 1.05f, -1.05f}) {
      const float c = clear(hdg + off);
      const float score = c - 0.15f * std::fabs(WrapAngle(hdg + off - want));
      if (score > best_clear) best_clear = score, best_yaw = hdg + off;
    }
    want = best_yaw + (WrapAngle(best_yaw - hdg) > 0 ? 0.25f : -0.25f);
  }
  // Ours: who has just sat down is looked at 2 s later. The engine starts and the hull turns to its way first. (One tank of four backed off
  // in the first 3 s after its driver sat down, as if it hung.)
  if (bot.tank_last != vehicle && field::Arran()) bot.tank_check_at = now + std::chrono::seconds(2), std::copy(at, at + 3, bot.tank_check_pos), bot.tank_check_yaw = hdg, bot.tank_turns = 0;
  bot.tank_last = vehicle;
  if (now - bot.tank_check_at > std::chrono::seconds(3)) {
    if (REXCVAR_GET(bf_bots_log_detail))
      REXLOG_INFO("BF bots: {} drives {} at {:.0f} {:.0f} {:.0f}, {:.0f} m to its flag, moved {:.1f} m in 3 s, clear ahead "
                  "{:.0f}%{}",
                  bot.name, VehicleName(base, vehicle), at[0], at[1], at[2], to_goal,
                  bot.tank_check_at == Clock::time_point{} ? 0.0f : Dist2D(at, bot.tank_check_pos), ahead * 100,
                  now < bot.tank_turn_until ? ", turning hard" : "");
    // Ours: who turns round on the spot is not stuck (not more than twice running: then it hangs after all).
    const bool turns = bot.tank_turns < 2 && std::fabs(WrapAngle(hdg - bot.tank_check_yaw)) > 0.6f && field::Arran();
    bot.tank_turns = turns ? bot.tank_turns + 1 : 0, bot.tank_check_yaw = hdg;
    if (bot.tank_check_at != Clock::time_point{} && Dist2D(at, bot.tank_check_pos) < 1.0f && (to_goal > 18.0f || lane) && !turns &&
        now >= bot.tank_turn_until && now >= bot.tank_rest_until) {
      // Stuck: back off 1.5 s first (pushing on only dug in), its hull swinging, then the hard turn the other way 2 s.
      bot.tank_turn = Rand01() < 0.5f ? 1.0f : -1.0f;
      bot.tank_reverse_until = now + std::chrono::milliseconds(1500);
      bot.tank_turn_until = now + std::chrono::milliseconds(3500);
      if (fresh::On(fresh::kDrive)) {
        if (lane != 2) field::TankHeld(at, want);
        // Ours: near its goal and held twice in half a minute: it stands and fights from here for a while.
        if (to_goal < 45.0f && lane != 2 && now - bot.tank_held_at < std::chrono::seconds(30)) bot.tank_rest_until = now + std::chrono::seconds(25);
        bot.tank_held_at = now;
        // Ours: held in one spot again and again: further back at the third time, and at the sixth, after half a minute, it gets out
        // and walks. (On Iwo Jima a tank hung at a rock for two minutes, on the official servers for longer.)
        if (std::hypot(at[0] - bot.tank_spot[0], at[2] - bot.tank_spot[1]) > 4.0f) bot.tank_spot[0] = at[0], bot.tank_spot[1] = at[2], bot.tank_spot_held = 0;
        if (++bot.tank_spot_held >= 3) bot.tank_reverse_until = now + std::chrono::milliseconds(3000), bot.tank_turn_until = now + std::chrono::milliseconds(5000);
        if (fresh::rushing::On() && bot.tank_spot_held == 3 && to_goal < 120.0f) bot.tank_rest_until = now + std::chrono::seconds(40);  // (its gun reaches the station from here)
        // Ours: out of a gate or off a bridge straight back, each by another length (two that met there do not come again at once).
        if (lane == 2) bot.tank_turn = 0.0f, bot.tank_reverse_until = bot.tank_turn_until = now + std::chrono::milliseconds(1500 + bot.index % 3 * 1000);
        if (bot.tank_spot_held >= 6 && now >= bot.next_press) {
          bot.press_until = now + std::chrono::milliseconds(250), bot.next_press = now + std::chrono::milliseconds(1500);
          bot.off_vehicle = vehicle, bot.off_until = now + std::chrono::minutes(3), bot.tank_spot_held = 0;
          g.stranded[vehicle] = now + std::chrono::minutes(3);
          REXLOG_INFO("BF bots: {} gets out of its tank, it hangs at {:.0f} {:.0f}", bot.name, at[0], at[2]);
        }
      }
      REXLOG_INFO("BF bots: {} is stuck in {} at {:.0f} {:.0f} ({:.0f} m to its flag): backs off and turns", bot.name,
                  VehicleName(base, vehicle), at[0], at[2], to_goal);
    }
    std::copy(at, at + 3, bot.tank_check_pos);
    bot.tank_check_at = now;
  }
  const float err = WrapAngle(want - hdg);
  const bool reversing = now < bot.tank_reverse_until;
  const bool rests = now < bot.tank_rest_until && !reversing && lane != 2;  // (ours)
  analog[4] = rests ? 0.0f : reversing ? -bot.tank_turn : now < bot.tank_turn_until ? bot.tank_turn : std::clamp(err * (lane ? 3.0f : 1.5f), -1.0f, 1.0f);
  analog[0] = reversing                                          ? -1.0f
              : rests || (to_goal < 18.0f && now >= bot.tank_turn_until && (!lane || (lane == 3 && ahead < 0.5f))) ? 0.0f
              : std::fabs(err) > (lane ? 0.5f : 1.2f) || ahead < 0.4f ? 0.4f
                                                              : 1.0f;
  // The gun: what its crew can see from the turret (Perceive from the gun sight, a wider cone as a player's third person
  // view there gives; until 29 Nov 2026 the nearest enemy all round within 150 m whose line was clear, at once), the
  // nearest spotted one in sight, a shot once its reaction is over and the aim has settled.
  const float gun[3] = {at[0], at[1] + 2.5f, at[2]};
  float target[3] = {}, best_d = 150.0f;
  bool have = false;
  if (now - bot.perceived_at >= std::chrono::milliseconds(250)) Perceive(ctx, base, bot, soldier, gun, bot.yaw, bot.pitch, now, 1.4f, 1.3f, 3.5f);
  bot.target_vehicle = 0;
  bool ready = false;
  if (Bot::Contact* tc = PickTarget(bot, at)) {
    if (const Actor* ta = ActorOf(tc->player); ta && ta->kind != brain::Kind::kPlane && Dist2D(at, ta->pos) < 150.0f) {
      if (tc->player != bot.target) {
        bot.target = tc->player;
        const float e = brain::AcquireError(fresh::rushing::For(bot, tc->player), WrapAngle(YawTo(at, ta->pos) - bot.yaw)) * 0.6f;
        const float a = Rand01() * 2 * kPi;
        bot.aim_err_yaw = e * std::cos(a), bot.aim_err_pitch = e * 0.5f * std::sin(a);
      } else {
        const float e = std::hypot(bot.aim_err_yaw, bot.aim_err_pitch);
        const float k = e > 1e-6f ? brain::SettleError(fresh::rushing::For(bot, tc->player), e, float(dt), ta->speed > 1.0f, false) / e : 1.0f;
        bot.aim_err_yaw *= k, bot.aim_err_pitch *= k;
      }
      best_d = Dist2D(at, ta->pos), have = true;
      target[0] = ta->pos[0], target[1] = ta->pos[1] + (ta->vehicle ? 1.2f : 1.0f), target[2] = ta->pos[2];
      if (ta->vehicle) bot.target_vehicle = ta->vehicle;
      ready = now >= tc->react_at;
    }
  } else {
    bot.target = 0;
  }
  if (have) {
    bot.want_yaw = YawTo(at, target) + bot.aim_err_yaw;
    bot.want_pitch = std::atan2(target[1] - gun[1], std::max(best_d, 1.0f)) + bot.aim_err_pitch;
  } else {
    bot.want_yaw = hdg, bot.want_pitch = 0;
  }
  const float step = float(fresh::rushing::For(bot, bot.target).turn_rate * 0.6 * dt);
  bot.yaw = WrapAngle(bot.yaw + std::clamp(WrapAngle(bot.want_yaw - bot.yaw), -step, step));
  bot.pitch += std::clamp(bot.want_pitch - bot.pitch, -step, step);
  if (have && ready && std::fabs(WrapAngle(bot.want_yaw - bot.yaw)) < 0.05f && now >= bot.tank_fire_at && fresh::OnIt(base, bot, target, 0.1f)) {  // (ours: the turret is there)
    bot.tank_fire_at = now + std::chrono::milliseconds(2500);
    analog[7] = 1.0f;
  }
  VehicleDrive(ctx, base, bot, dt, analog);
}

// One server tick of a seated bot's input (its vehicle reads its player's input itself): the analog concepts a driver
// uses (run veh1, the player in a Sherman: LT 0 throttle, RT 7 fire, the left stick's vertical 4, its horizontal 6, the
// right stick's horizontal 5), the aim valid and from the client bits, and the absolute aim (the turret's).
void VehicleDrive(PPCContext& outer, uint8_t* base, Bot& bot, double dt, const float (&asked)[8]) {
  float analog[8];
  std::copy(asked, asked + 8, analog);
  if (!IsPlane(VehicleName(base, Load32(base, bot.player + 312)))) fresh::Steer(base, bot, dt, analog);
  if (analog[7] > 0.5f) bot.fired_at = Clock::now();  // (heard by the others: Perceive)
  for (int c : {0, 1, 4, 5, 6, 7}) {
    PPCContext call = outer;
    call.r3.u64 = bot.state, call.r4.u64 = uint64_t(c), call.f1.f64 = analog[c];
    sub_822BD518(call, base);
  }
  StoreF(base, bot.state + 128, float(dt));
  PPCContext call = outer;
  call.r3.u64 = bot.input, call.r4.u64 = bot.state;
  sub_822C15D0(call, base);
  const uint32_t cur = Load32(base, bot.input + 352);
  if (Readable(cur, 176)) {
    base[cur + 122] |= 0x09;
    if (Clock::now() < bot.press_until) base[cur + 126] |= 0x20;  // digital concept 13: enter/exit (bailing out)
    StoreF(base, cur + 136, bot.yaw);
    StoreF(base, cur + 140, bot.pitch);
    Store32(base, cur + 152, ++bot.tick);
  }
}

// One server tick of input for the bot's soldier, as a client's message would bring it.
void Drive(PPCContext& outer, uint8_t* base, Bot& bot, uint32_t soldier, double dt) {
  // Turn toward what the brain wants, at most the difficulty's turn rate (bf_bots_turn_rate), slowing over the last
  // tenth of a radian (no snap onto the point).
  const float rate = fresh::rushing::For(bot).turn_rate;
  const float err_yaw = WrapAngle(bot.want_yaw - bot.yaw), err_pitch = bot.want_pitch - bot.pitch;
  const float slow = std::clamp(std::max(std::fabs(err_yaw), std::fabs(err_pitch)) / 0.1f, 0.35f, 1.0f);
  const float step = float(rate * slow * dt);
  bot.yaw = WrapAngle(bot.yaw + std::clamp(err_yaw, -step, step));
  bot.pitch = std::clamp(bot.pitch + std::clamp(err_pitch, -step, step), -1.4f, 1.4f);
  // The trigger (Think's burst) only while the aim sits on the point it aims at (fire_tol, its target's size there).
  const bool uses = fresh::rushing::Uses(bot, Clock::now());  // ours: its hands are at a station
  const bool trigger = !uses && ((bot.fire && (bot.fire_tol <= 0.0f || (std::fabs(WrapAngle(bot.want_yaw - bot.yaw)) <= bot.fire_tol &&
                                                               std::fabs(bot.want_pitch - bot.pitch) <= bot.fire_tol * 1.5f))) ||
                       Clock::now() < bot.setoff_until ||
                       (bot.melee_swing && Clock::now() < bot.melee_until && bot.tick % 24 < 10));
  if (trigger) bot.fired_at = Clock::now(), fresh::rushing::WatchShot(bot, Clock::now(), dt);
  PPCContext call = outer;
  call.r3.u64 = bot.state, call.r4.u64 = 0, call.f1.f64 = bot.forward;
  sub_822BD518(call, base);
  call = outer;
  call.r3.u64 = bot.state, call.r4.u64 = 1, call.f1.f64 = bot.strafe;
  sub_822BD518(call, base);
  call = outer;
  call.r3.u64 = bot.state, call.r4.u64 = 7, call.f1.f64 = trigger ? 1.0 : 0.0;  // the trigger
  sub_822BD518(call, base);
  StoreF(base, bot.state + 128, float(dt));
  call = outer;
  call.r3.u64 = bot.input, call.r4.u64 = bot.state;
  sub_822C15D0(call, base);
  const uint32_t cur = Load32(base, bot.input + 352);
  if (Readable(cur, 176)) {
    base[cur + 122] |= 0x09;  // digital bits 40 (aim valid) and 43 (from the client)
    if (uses) base[cur + 124] |= 0x08;  // ours: digital concept 27, the use key at a station (rush_client.inc)
    if (bot.sprint) base[cur + 125] |= 0x40;  // digital concept 22: sprint
    if (bot.ads && bot.enemy && (bot.held_ok || !fresh::On(fresh::kStand))) base[cur + 126] |= 0x08;  // digital concept 11: aim down the sights (LT, run bots_calib)
    if (Clock::now() < bot.press_until) base[cur + 126] |= 0x20;  // digital concept 13: enter/exit (B, run boatbtn2)
    // A test's concepts (the input state's digital word at +120, concept c its bit c: sub_822BA4A0, the game's read of
    // a concept, analog 0 to 7 at +8 + 4c, every other a bit of that word).
    for (int c = 8; c < 64; ++c)
      if (bot.test_bits >> c & 1) base[cur + 120 + 7 - c / 8] |= uint8_t(1 << (c % 8));
    if (Clock::now() < bot.throw_until) base[cur + 126] |= 0x08;  // LT, concept 11: throws the explosive pack in hand
    if (bot.swap_bits && Clock::now() < bot.swap_until)  // a weapon switch (UpdateWeapon)
      for (int c = 8; c < 64; ++c)
        if (bot.swap_bits >> c & 1) base[cur + 120 + 7 - c / 8] |= uint8_t(1 << (c % 8));
    // Out of a plane, the parachute (the main loop's watch below): A, digital concepts 12 and 29 (A's pair in run
    // bots_calib). Run bail3: A opened it (40 m/s down to 8.7); RB (concept 17, EIAToggleParachute in the input enum's
    // table at 0x82D3D530) did not.
    if (Clock::now() < bot.chute_press_until) base[cur + 126] |= 0x10, base[cur + 124] |= 0x20;
    // Crouch (ChangePose, digital concept 15: a toggle, byte +126 bit 0x80), a frozen bot's try (Think).
    if (Clock::now() < bot.crouch_press_until) base[cur + 126] |= 0x80;
    // The knife (B: digital concept 13), pressed a quarter of each half second while at a fence.
    // (B: a frozen bot's try to get off what holds it; the melee at a fence is its melee weapon's trigger, above.)
    if (std::chrono::steady_clock::now() < bot.melee_until && !bot.melee_check && bot.tick % 30 < 8) base[cur + 126] |= 0x20;
    StoreF(base, cur + 136, bot.yaw);
    StoreF(base, cur + 140, bot.pitch);
    Store32(base, cur + 152, ++bot.tick);
  }
  // The soldier's input step, vtable +260, for its entry 0 (what a connection calls after each input message).
  const uint32_t vtable = Load32(base, soldier);
  if (!InImage(vtable)) return;
  call = outer;
  call.r3.u64 = soldier, call.r4.u64 = 0;
  // (vtable 82013A40 +260: sub_822F05C8, the step a human's input runs too, 60 a second each, about 0.05 ms: run
  // botsstep2 of the optimization pass. Most of what a bot costs is this, as a human player's soldier costs.)
  const auto s0 = Clock::now();
  CallGuest(call, base, Load32(base, vtable + 260));
  const double ms = std::chrono::duration<double, std::milli>(Clock::now() - s0).count();
  cost.input_step += ms, bot.step_ms += ms;
}

// A bot in a vehicle's seat, each server tick: it sits still (no stick, no trigger) and gets off where a passenger
// would. Its input goes through the vehicle's own input step for its seat (vtable +260 with the entry's index: the
// step reads the entry's player at +284 and runs only for the entity that player controls, sub_822F05C8), so the
// enter/exit button (digital concept 13) does what it does for a player: the game takes it out of its seat.
// Off when: the vehicle has come 25 m or more from where it got on and stood still 2 s (a landing craft at the
// beach); its driver's seat has been empty 1 s (the driver got off: the boat goes nowhere); the vehicle has not moved
// for 20 s (27 Nov 2026, whoever drives); or it has sat 3 minutes with the vehicle still 5 s. A place where the soldier
// keeps its own weapon goes by StandingRide instead.
std::string SeatsText(PPCContext& ctx, uint8_t* base, uint32_t v, uint32_t soldier_of_bot);  // below
// The vehicle's way over the last 10 s, every 5 s (ride_slow), from a bot's seat.
void RideWindow(Bot& bot, const float at[3], Clock::time_point now) {
  if (bot.ride_win_at == Clock::time_point{}) {
    bot.ride_win_at = now;
    std::copy(at, at + 3, bot.ride_was5), std::copy(at, at + 3, bot.ride_was10);
    bot.ride_slow = false;
    return;
  }
  if (now - bot.ride_win_at < std::chrono::seconds(5)) return;
  bot.ride_win_at = now;
  bot.ride_slow = now - bot.ride_at > std::chrono::seconds(12) && Dist2D(at, bot.ride_was10) < 4.0f;
  std::copy(bot.ride_was5, bot.ride_was5 + 3, bot.ride_was10);
  std::copy(at, at + 3, bot.ride_was5);
}
#include <bf/reborn/game/bots_gunner.inc>  // ours

void Ride(PPCContext& outer, uint8_t* base, Bot& bot, uint32_t vehicle, Clock::time_point now, double dt) {
  float at[3] = {};
  if (!CachedPosition(outer, base, vehicle, at)) return;
  if (bot.ride != vehicle) {
    bot.ride = vehicle, bot.ride_at = bot.ride_moved = now, bot.no_driver_since = {}, bot.boated = true;
    bot.press_until = bot.next_press = {};
    bot.ride_win_at = {};
    std::memcpy(bot.ride_from, at, 12);
    std::memcpy(bot.ride_last, at, 12);
  }
  const float d[3] = {at[0] - bot.ride_last[0], at[1] - bot.ride_last[1], at[2] - bot.ride_last[2]};
  if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 0.75f * 0.75f) {
    std::memcpy(bot.ride_last, at, 12);
    bot.ride_moved = now;
  }
  int seat = -1;
  const uint32_t entries = Load32(base, vehicle + 144);
  const uint32_t count = Readable(entries, 4) ? std::min<uint32_t>((Load32(base, vehicle + 148) - entries) / 4, 16) : 0;
  for (uint32_t i = 0; i < count; ++i)
    if (SeatPlayer(base, vehicle, i) == bot.player) seat = int(i);
  if (seat < 0) {
    static std::map<uint32_t, Clock::time_point> said;
    if (REXCVAR_GET(bf_bots_log_detail) && now - said[bot.player] > std::chrono::seconds(5)) {
      said[bot.player] = now;
      REXLOG_INFO("BF bots: {} controls {:08X} ({}), not one of its seats ({} entries)", bot.name, vehicle,
                  VehicleName(base, vehicle), count);
    }
    return;
  }
  const uint32_t driver = SeatPlayer(base, vehicle, 0);
  if (driver) bot.no_driver_since = {};
  else if (bot.no_driver_since == Clock::time_point{}) bot.no_driver_since = now;
  const auto still = now - bot.ride_moved;
  RideWindow(bot, at, now);
  const char* why = nullptr;
  float throttle = 0, steer = 0, brake = 0;
  if (seat != 0 && REXCVAR_GET(bf_bots_log_detail) && now >= bot.boat_log) {
    bot.boat_log = now + std::chrono::seconds(3);
    REXLOG_INFO("BF bots: {} rides {} (seat {}) at {:.0f} {:.0f}, still {:.1f} s; seats:{}", bot.name,
                VehicleName(base, vehicle), seat, at[0], at[2], std::chrono::duration<double>(still).count(),
                SeatsText(outer, base, vehicle, Load32(base, bot.player + 288)));
  }
  if (seat == 0 && IsBoat(base, vehicle)) {
    // Driving a boat: passengers first (bots of its side on their way to it, 8 s at most, or till it is full), then
    // along the way the players drove (BoatRoute) to the beach nearest its flag, or straight for the flag. Ran into
    // something: backs off 2.5 s, three times at most. Stopped near its flag, or at its way's end: on the beach, off.
    if (bot.ride_at == now) {
      bot.boat_path.clear();
      if (!fresh::rushing::On()) sea::Bound(outer, base, bot, vehicle, at);  // ours: not where its side's other boats go
      if (sea::Apart()) fresh::rushing::Moored(outer, base, bot, vehicle);
      if (const float* to = SeaAim(bot)) {
        bot.boat_path = BoatRoute(at, to);
        const bool learned = !bot.boat_path.empty();
        if (!learned) bot.boat_path.push_back({to[0], to[1], to[2]});
        REXLOG_INFO("BF bots: {} drives {} for {} ({:.0f} m), {}", bot.name, VehicleName(base, vehicle),
                    fresh::rushing::On() ? std::string("its station") : fmt::format("flag '{}'", g.flags[size_t(bot.goal)].name), Dist2D(at, to),
                    learned ? fmt::format("the players' way, {} points", bot.boat_path.size()) : std::string("straight"));
      }
      bot.boat_wait_until = now + std::chrono::seconds(fresh::rushing::On() ? fresh::rushing::Waits(bot) : 8), bot.reverses = 0, bot.reverse_until = {};
    }
    const uint32_t n = SeatCount(outer, base, vehicle);
    uint32_t taken = 0;
    for (uint32_t i = 0; i < n; ++i) taken += SeatPlayer(base, vehicle, i) ? 1 : 0;
    const float* goal = SeaAim(bot);
    if (sea::On()) sea::Ahead(bot.boat_path, at);
    while (bot.boat_path.size() > 1 && Dist2D(at, bot.boat_path.front().data()) < 12.0f)
      bot.boat_path.erase(bot.boat_path.begin());
    if (bot.boat_path.empty() || !goal) {
      why = "no way to drive";
    } else if (now < bot.boat_wait_until && taken < n && !fresh::rushing::Sets(vehicle, taken)) {
      bot.ride_moved = now;  // waiting is not being stuck
    } else {
      float heading = 0;
      Heading(outer, base, vehicle, &heading);
      const float want = YawTo(at, bot.boat_path.front().data());
      const float diff = WrapAngle(want - heading);
      if (now < bot.reverse_until) {
        brake = 1.0f, steer = diff > 0 ? -1.0f : 1.0f;  // backing: the stern swings the other way
        if (bot.reverses > 3 && bot.reverses % 2 == 0) steer = -steer;  // at sea, every other try the other way
      } else {
        steer = std::clamp(diff * 2.0f, -1.0f, 1.0f);
        throttle = std::fabs(diff) > 1.2f ? 0.4f : 1.0f;
        // Ours: a landing place at its side or behind it and close by: a boat turns in a wide circle and went round and round it. It
        // backs with the stern the other way until it points there.
        if (sea::Spread() && bot.boat_path.size() == 1 && std::fabs(diff) > 1.0f && Dist2D(at, bot.boat_path.front().data()) < 75.0f)
          bot.reverse_until = now + std::chrono::milliseconds(2500);
        if (sea::On() && bot.boat_path.size() == 1 && Dist2D(at, bot.boat_path.front().data()) < 30.0f) throttle = 0.6f;  // not far up the beach
      }
      const bool at_end = bot.boat_path.size() == 1 && Dist2D(at, bot.boat_path.front().data()) < (sea::On() ? 45.0f : 20.0f);
      // Ours: half a minute close to its landing place, and still not there: off, where the shore is near enough to swim.
      if (sea::Spread() && sea::Lingers(bot.player, bot.boat_path.size() == 1 && Dist2D(at, bot.boat_path.front().data()) < 100.0f, now) && ShoreNear(at, 60.0f)) {
        why = "close enough to swim";
        g.stranded[vehicle] = now + std::chrono::seconds(60);
      } else if ((still > std::chrono::seconds(3) || bot.ride_slow) && now >= bot.reverse_until) {
        // Issue 82: off only where land is near; stuck at sea (beside a carrier, against another boat), up to 12 tries
        // at backing off (every other one the other way, longer from the fourth) before giving the boat up.
        const bool shore = ShoreNear(at, 40.0f);
        if (shore && (Dist2D(at, goal) < 200.0f || at_end || bot.boat_path.size() == 1 && Dist2D(at, goal) < 260.0f))
          { why = "on the beach"; if (sea::On()) g.stranded[vehicle] = now + std::chrono::seconds(sea::Spread() ? 60 : 240); }
        else if (bot.reverses < (shore ? 3 : 12)) {
          ++bot.reverses;
          bot.reverse_until = now + std::chrono::milliseconds(bot.reverses > 3 ? 4000 : 2500);
          bot.ride_moved = now;
          // That point is blocked: the next (the first three tries; a boat stuck at sea keeps its way).
          if (bot.reverses <= 3 && bot.boat_path.size() > 1) bot.boat_path.erase(bot.boat_path.begin());
          REXLOG_INFO("BF bots: {} backs {} off something ({:.0f} m from its flag{}, try {})", bot.name,
                      VehicleName(base, vehicle), Dist2D(at, goal), shore ? "" : ", at sea", bot.reverses);
        } else {
          why = "the boat is stuck";
          g.stranded[vehicle] = now + std::chrono::minutes(5);
        }
      }
      if (now >= bot.boat_log) {
        bot.boat_log = now + std::chrono::seconds(5);
        REXLOG_INFO("BF bots: {} drives {} at {:.0f} {:.0f}: heading {:.2f}, wants {:.2f}, {:.0f} m to its flag, {} points "
                    "left, {} aboard",
                    bot.name, VehicleName(base, vehicle), at[0], at[2], heading, want, Dist2D(at, goal),
                    bot.boat_path.size(), taken);
      }
    }
  } else if (bot.no_driver_since != Clock::time_point{} && now - bot.no_driver_since > std::chrono::seconds(1))
    why = "its driver got off";
  else if (still > std::chrono::seconds(20) || (bot.ride_slow && now - bot.ride_at > std::chrono::seconds(20)))
    why = "the vehicle has not moved for 20 s";  // 27 Nov 2026: never a whole match in a parked vehicle
  else if (Dist2D(at, bot.ride_from) > 25.0f && bot.ride_slow)
    why = "the vehicle stopped";  // in the surf: under 4 m in 10 s
  else if (driver && IsBot(driver))
    ;  // a bot drives: off when it gets off, on the beach
  else if (Dist2D(at, bot.ride_from) > 25.0f && still > std::chrono::seconds(2))
    why = "the vehicle stopped";
  else if (now - bot.ride_at > std::chrono::minutes(3) && still > std::chrono::seconds(5))
    why = "a long wait";
  // Issue 82: a passenger of a boat a bot drives stays aboard at sea (the driver backs off what holds it, up to 12
  // tries, ShoreNear above); off where land is near, or when its driver gets off.
  if (why && seat != 0 && driver && IsBot(driver) && IsBoat(base, vehicle)) {
    if (now >= bot.shore_at) bot.shore_at = now + std::chrono::seconds(1), bot.shore_near = ShoreNear(at, 40.0f);
    if (!bot.shore_near) why = nullptr;
  }
  // Ours: at sea a boat that nobody drives is driven on by one of those aboard.
  if (why && seat != 0 && !driver && sea::Spread() && IsBoat(base, vehicle) && !sea::Land(at) && now >= bot.next_press) {
    PPCContext call = outer;
    call.r3.u64 = bot.player, call.r4.u64 = vehicle, call.r5.u64 = 0;
    sub_82398B98(call, base);
    if (SeatPlayer(base, vehicle, 0) == bot.player) {
      REXLOG_INFO("BF bots: {} takes the wheel of {} at sea", bot.name, VehicleName(base, vehicle));
      bot.ride = 0;  // (Ride begins again, as its driver)
      return;
    }
  }
  // Ours: it mans what its seat has, and gets off where it stands when an enemy is close.
  bool gun = false;
  if (seat != 0 && fresh::On(fresh::kGunner)) {
    float hull = 0;
    Heading(outer, base, vehicle, &hull);
    gun = fresh::Gun(outer, base, bot, at, hull, now, dt);
    if (!why && still > std::chrono::seconds(4) && fresh::CloseCall(bot, at, now)) why = "an enemy is close";
  }
  if (why && now >= bot.next_press) {
    bot.press_until = now + std::chrono::milliseconds(250);
    bot.next_press = now + std::chrono::milliseconds(1500);  // still seated then: pressed again
    REXLOG_INFO("BF bots: {} gets off {} (seat {}): {}", bot.name, VehicleName(base, vehicle), seat, why);
  }
  // The analog concepts in a boat (run boatin1, a player driving): 0 the throttle (LT), 4 the steering (the left
  // stick, -1 left), 2 the brake and reverse (LB), 7 the gun (RT).
  if (why) throttle = steer = brake = 0;
#if defined(BF_DEV_TOOLS)
  // Ours: BF_BOT_WEAVE=1 (tests): a bot at a boat's wheel waits for a player aboard, then goes full ahead, left and right in turn.
  static const bool weave = std::getenv("BF_BOT_WEAVE") != nullptr;
  if (weave && seat == 0 && IsBoat(base, vehicle)) {
    static std::map<uint32_t, Clock::time_point> since;
    bool person = false;
    for (uint32_t i = 1; i < count; ++i)
      if (const uint32_t in = SeatPlayer(base, vehicle, i); in && !IsBot(in)) person = true;
    if (!person) since.erase(vehicle);
    else since.try_emplace(vehicle, now);
    const double t = person ? std::chrono::duration<double>(now - since[vehicle]).count() : 0;
    bot.press_until = {}, brake = 0, throttle = person ? 1.0f : 0.0f;
    steer = t < 3 ? 0.0f : int((t - 3) / 2.5) % 2 ? 1.0f : -1.0f;
  }
#endif
  PPCContext call = outer;
  float turns[8] = {};  // ours: the gun of its seat follows its view
  if (seat != 0 && fresh::On(fresh::kGunner)) fresh::Steer(base, bot, dt, turns);
  const std::pair<uint32_t, float> analog[] = {{0u, throttle}, {1u, 0.0f}, {2u, brake}, {4u, steer}, {5u, turns[5]}, {6u, turns[6]}, {7u, gun && !why ? 1.0f : 0.0f}};
  for (const auto& [c, v] : analog) {
    call = outer;
    call.r3.u64 = bot.state, call.r4.u64 = c, call.f1.f64 = v;
    sub_822BD518(call, base);
  }
  StoreF(base, bot.state + 128, float(dt));
  call = outer;
  call.r3.u64 = bot.input, call.r4.u64 = bot.state;
  sub_822C15D0(call, base);
  const uint32_t cur = Load32(base, bot.input + 352);
  if (Readable(cur, 176)) {
    base[cur + 122] |= 0x09;
    if (now < bot.press_until) base[cur + 126] |= 0x20;
    StoreF(base, cur + 136, bot.yaw);
    StoreF(base, cur + 140, bot.pitch);
    Store32(base, cur + 152, ++bot.tick);
  }
  const uint32_t vtable = Load32(base, vehicle);
  if (!InImage(vtable)) return;
  call = outer;
  call.r3.u64 = vehicle, call.r4.u64 = uint32_t(seat);
  const auto s0 = Clock::now();
  CallGuest(call, base, Load32(base, vtable + 260));
  const double ms = std::chrono::duration<double, std::milli>(Clock::now() - s0).count();
  cost.input_step += ms, bot.step_ms += ms;
}

// A bot in a place where it keeps its own weapon (TekRantGaming, 27 Nov 2026: "when bots use boats when they reach land
// and stop not all the bots exit and it results in bots just sitting in boats the full match doing nothing"). A landing
// craft's fourth place keeps the soldier as what its player controls (+312), so the bot was taken for one on foot: it
// rode along, then walked against the beached boat the rest of the match and never pressed to get off (run fx_wakeD:
// one bot, 128 stuck checks at one spot by the south beach). Found by the vehicles' seats, a quarter second apart.
// Tests' detail (bf_bots_log_detail): a vehicle's seats, each one's player and what that player controls.
std::string SeatsText(PPCContext& ctx, uint8_t* base, uint32_t v, uint32_t soldier_of_bot) {
  std::string out;
  const uint32_t n = SeatCount(ctx, base, v);
  for (uint32_t i = 0; i < n; ++i) {
    const uint32_t p = SeatPlayer(base, v, i);
    if (!p || !Readable(p, 0x140)) continue;
    const uint32_t ctl = Load32(base, p + 312), so = Load32(base, p + 288);
    out += fmt::format(" [{}: {} ctl {}{}]", i, PlayerName(base, p), ctl == v ? "the vehicle" : ctl == so ? "its soldier" : fmt::format("{:08X}", ctl),
                       so == soldier_of_bot ? " (this bot)" : "");
  }
  return out;
}
uint32_t StandingIn(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t soldier, Clock::time_point now) {
  if (now < bot.standing_check) return bot.standing;
  bot.standing_check = now + std::chrono::milliseconds(250);
  std::vector<uint32_t> vs;
  {
    std::lock_guard lock(g.mutex);
    vs.assign(g.vehicles.begin(), g.vehicles.end());
  }
  bot.standing = 0, bot.standing_seat = -1;
  float sp[3];
  if (!CachedPosition(ctx, base, soldier, sp)) return 0;
  for (uint32_t v : vs) {
    float vp[3];
    if (!Readable(v, 0x100) || !CachedPosition(ctx, base, v, vp) || Dist2D(vp, sp) > 6.0f) continue;  // on it, or not
    const uint32_t n = SeatCount(ctx, base, v);
    for (uint32_t i = 0; i < n; ++i)
      if (SeatPlayer(base, v, i) == bot.player) {
        // A seat's player is left there after it got off (run fx_boat1: a bot off seat 2 still named in seat 5 while
        // it swam and fought 100 m away): only a soldier on the vehicle itself counts.
        if (std::fabs(vp[1] - sp[1]) > 4.0f) continue;
        bot.standing = v, bot.standing_seat = int(i);
        return v;
      }
  }
  return 0;
}

// Such a bot, each tick: it stands still in its place and gets off where a seated passenger would (Ride's rules), with
// the enter/exit button on its soldier's own input (Drive presses it while press_until).
void StandingRide(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t vehicle, uint32_t soldier, Clock::time_point now,
                  double dt) {
  float at[3] = {};
  if (!CachedPosition(ctx, base, vehicle, at)) return;
  if (bot.ride != vehicle) {
    bot.ride = vehicle, bot.ride_at = bot.ride_moved = now, bot.no_driver_since = {}, bot.boated = true;
    bot.press_until = bot.next_press = {};
    bot.ride_win_at = {};
    std::memcpy(bot.ride_from, at, 12);
    std::memcpy(bot.ride_last, at, 12);
    bot.boat = 0;  // (on its way to a boat: this is one)
    bot.standing_tries = 0;
    REXLOG_INFO("BF bots: {} rides in {} standing (seat {}, its own weapon in hand)", bot.name, VehicleName(base, vehicle),
                bot.standing_seat);
  }
  const float d[3] = {at[0] - bot.ride_last[0], at[1] - bot.ride_last[1], at[2] - bot.ride_last[2]};
  if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 0.75f * 0.75f) {
    std::memcpy(bot.ride_last, at, 12);
    bot.ride_moved = now;
  }
  const uint32_t driver = SeatPlayer(base, vehicle, 0);
  if (driver) bot.no_driver_since = {};
  else if (bot.no_driver_since == Clock::time_point{}) bot.no_driver_since = now;
  const auto still = now - bot.ride_moved;
  RideWindow(bot, at, now);
  const char* why = nullptr;
  if (bot.no_driver_since != Clock::time_point{} && now - bot.no_driver_since > std::chrono::seconds(1))
    why = "its driver got off";
  else if (Dist2D(at, bot.ride_from) > 25.0f && still > std::chrono::seconds(2))
    why = "the vehicle stopped";
  else if (Dist2D(at, bot.ride_from) > 25.0f && bot.ride_slow)
    why = "the vehicle stopped";
  else if (still > std::chrono::seconds(20) || (bot.ride_slow && now - bot.ride_at > std::chrono::seconds(20)))
    why = "the vehicle has not moved for 20 s";
  // Issue 82: as a seated passenger (Ride): aboard at sea while a bot drives.
  if (why && driver && IsBot(driver) && IsBoat(base, vehicle)) {
    if (now >= bot.shore_at) bot.shore_at = now + std::chrono::seconds(1), bot.shore_near = ShoreNear(at, 40.0f);
    if (!bot.shore_near) why = nullptr;
  }
  if (why && now >= bot.next_press) {
    bot.press_until = now + std::chrono::milliseconds(250);
    bot.next_press = now + std::chrono::milliseconds(1500);  // still in its place then: pressed again
    ++bot.standing_tries;
    REXLOG_INFO("BF bots: {} gets off {} (standing, seat {}, try {}): {}", bot.name, VehicleName(base, vehicle),
                bot.standing_seat, bot.standing_tries, why);
    // No button gets a soldier out of such a place (run fx_boat3: its own input, the vehicle's input step for the
    // place, and a jump, 17 tries). The server's seating moves it to a seat of the vehicle that is free (the others
    // have got off), and from a seat it gets off as any passenger (Ride).
    if (VehicleHealth(base, vehicle) == 0.0f) return;  // (just destroyed: no seat in a wreck)
    const uint32_t n = SeatCount(ctx, base, vehicle);
    for (uint32_t seat : {1u, 2u}) {  // (not the driver's: it would drive the boat off the beach)
      if (seat >= n || int(seat) == bot.standing_seat || SeatPlayer(base, vehicle, seat)) continue;
      PPCContext call = ctx;
      call.r3.u64 = bot.player, call.r4.u64 = vehicle, call.r5.u64 = seat;
      sub_82398B98(call, base);
      const bool moved = Load32(base, bot.player + 312) == vehicle;
      REXLOG_INFO("BF bots: {} moves to seat {} of {} to get off: {}", bot.name, seat, VehicleName(base, vehicle),
                  moved ? "seated" : "refused");
      if (moved) {
        bot.standing = 0, bot.standing_seat = -1, bot.ride = 0;  // Ride takes it from here (its own start)
        bot.press_until = {};
        return;
      }
    }
  }
  if (REXCVAR_GET(bf_bots_log_detail) && now >= bot.boat_log) {
    bot.boat_log = now + std::chrono::seconds(3);
    float sp[3] = {};
    CachedPosition(ctx, base, soldier, sp);
    REXLOG_INFO("BF bots: {} standing in {} at {:.0f} {:.0f}, its soldier {:.1f} m from it at {:.1f} {:.1f} {:.1f}; seats:{}",
                bot.name, VehicleName(base, vehicle), at[0], at[2], Dist2D(sp, at), sp[0], sp[1], sp[2],
                SeatsText(ctx, base, vehicle, soldier));
  }
  bot.forward = bot.strafe = 0, bot.sprint = bot.ads = bot.fire = false;
  bot.want_yaw = bot.yaw, bot.want_pitch = 0;
  if (fresh::On(fresh::kGunner) && !why) {  // (ours: it has its own weapon in its hands and uses it)
    float hull = 0;
    Heading(ctx, base, vehicle, &hull);
    bot.fire = fresh::Gun(ctx, base, bot, at, hull, now, dt), bot.fire_tol = 0;
  }
  // Getting off: the enter/exit button on its soldier's input (Drive), and every other press A (a jump) as well.
  if (why && now < bot.press_until && (bot.standing_tries % 2) == 1) bot.chute_press_until = bot.press_until;
  Drive(ctx, base, bot, soldier, dt);
  // And the same button through the vehicle's own input step for that place, as a seated passenger's (Ride).
  if (now < bot.press_until) {
    const uint32_t cur = Load32(base, bot.input + 352);
    if (Readable(cur, 176)) base[cur + 126] |= 0x20;
    const uint32_t vtable = Load32(base, vehicle);
    if (InImage(vtable) && bot.standing_seat >= 0) {
      PPCContext call = ctx;
      call.r3.u64 = vehicle, call.r4.u64 = uint32_t(bot.standing_seat);
      CallGuest(call, base, Load32(base, vtable + 260));
    }
  }
}

// Bailing out (the user, 22 Nov 2026: "Bots should also be able to bail out of vehicles if they have the chance to
// before it explodes, and only if it helps them complete an objective. Preservation of their life is a dual-primary"):
// each tick in a seat, its vehicle's health (VehicleHealth) and how fast it falls. Doomed: under 12%, or falling at a
// rate that ends it within 3 s (under 45%) or 6 s (under 30%). Then it gets out (the enter/exit button, pressed again
// every 1.5 s, 6 s at most) unless staying does more for its side, while above 6%: its tank's gun on an enemy vehicle
// weaker than its own and nearly done (under 25%), or its vehicle in the area of a flag its side has nearly taken (75%
// or more); or unless getting out would not help: a plane 4 to 35 m up (too low for the parachute, too high to jump),
// or open sea round it with no flag within 300 m (it would swim nowhere: a new spawn is sooner). Out of a plane, its
// parachute opens 1.2 s on (Drive). True when it starts getting out.
bool BailCheck(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t vehicle, uint32_t soldier, Clock::time_point now) {
  const float hp = VehicleHealth(base, vehicle);
  if (hp < 0.0f) return false;
  if (bot.hp_vehicle != vehicle) {
    bot.hp_vehicle = vehicle, bot.hp_last = hp, bot.hp_rate = 0, bot.hp_at = bot.hp_since = now, bot.bailing = false;
    bot.doomed_since = {};
    return false;
  }
  const double el = std::chrono::duration<double>(now - bot.hp_at).count();
  if (el >= 0.25) {
    const float loss = float(std::max(0.0f, bot.hp_last - hp) / el);
    bot.hp_rate = hp > bot.hp_last + 0.001f ? 0.0f : bot.hp_rate * 0.5f + loss * 0.5f;  // repaired: not falling
    bot.hp_last = hp, bot.hp_at = now;
  }
  if (bot.bailing) {
    if (now - bot.bail_since > std::chrono::seconds(6)) {
      bot.bailing = false, bot.chute_until = {};
      REXLOG_INFO("BF bots: {} could not get out of {}", bot.name, VehicleName(base, vehicle));
    } else if (now >= bot.next_press) {
      bot.press_until = now + std::chrono::milliseconds(250);
      bot.next_press = now + std::chrono::milliseconds(1500);
    }
    return false;
  }
  if (hp <= 0.0f) return false;  // already gone
  const float left = bot.hp_rate > 0.002f ? hp / bot.hp_rate : 1e9f;  // seconds to go at this rate
  bool doomed = hp < 0.12f || (hp < 0.45f && left < 3.0f) || (hp < 0.3f && left < 6.0f);
#if defined(BF_DEV_TOOLS)
  // BF_BOT_BAILTEST=1 (tests): a driver's vehicle counts as doomed 25 s after it got in (the exit and the parachute).
  static const bool bail_test = std::getenv("BF_BOT_BAILTEST") != nullptr;
  if (bail_test && Load32(base, bot.player + 292) == 0 && now - bot.hp_since > std::chrono::seconds(25) &&
      (!IsPlane(VehicleName(base, vehicle)) || bot.plane_flying))
    doomed = true;
#endif
  // The old rule's moment, and its end: 6 s without it (the vehicle came through, or its fall slowed).
  if (doomed) bot.doomed_last = now;
  if (bot.doomed_since != Clock::time_point{} && !doomed && now - bot.doomed_last > std::chrono::seconds(6)) {
    ++bail_stats.recovered[bot.doomed_plane ? 1 : 0];
    REXLOG_INFO("BF bots: {} keeps {} going at {:.0f}% health ({:.1f} s after the old rule's bail-out)", bot.name,
                VehicleName(base, vehicle), hp * 100, std::chrono::duration<double>(now - bot.doomed_since).count());
    bot.doomed_since = {};
  }
  if (!doomed) return false;
  const int team = int(Load32(base, bot.player + 48));
  const bool plane = IsPlane(VehicleName(base, vehicle));
  if (bot.doomed_since == Clock::time_point{}) {
    bot.doomed_since = now, bot.doomed_plane = plane;
    bot.hold_until = now + std::chrono::milliseconds(3000 + int(Rand01() * 3000.0f));
    ++bail_stats.doomed[plane ? 1 : 0];
  }
  // Holding on (TekRantGaming, 2 Dec 2026: "if a player has been shooting rockets at a tank, the player is not rewarded
  // with the tank kill because when the tank is at a low enough health, the bot leaves the vehicle. I don't think a bot
  // should just sit endlessly in a low health vehicle, but I do think there should be an adjustment to the timing"):
  // out of anything but a plane, a doomed bot stays while the other side has hit its vehicle in the last 5 s (it
  // fights it out, and the one wearing the vehicle down gets the kill); hit by them in the last 15 s, it also stays a
  // moment of its own (3 to 6 s from the old rule's moment, picked then: the attacker's reload); never more than 15 s
  // past that moment (one still being hit then is left all the same). With no hit of theirs in the last 15 s (only
  // since it got in) it gets out at once as before: the game's own wear with no shooter (run r1_A_wake: a tank driven
  // into the sea lost 4.4% every 0.27 s, a landing craft 3.3% every 0.17 s) kills it for nobody's kill. A plane's
  // bail-out stays at once (its parachute; a burning plane falls whoever shot it). bf_bots_bail_hold off (or
  // BF_AB_BAIL_HOLD=0): the old rule, out at the moment.
  if (!plane && BailHoldOn()) {
    const int enemy = team == 1 ? 2 : team == 2 ? 1 : 0;
    Clock::time_point hit{};
    if (enemy) {
      std::lock_guard lock(vehicle_hits_mutex);
      if (const auto it = vehicle_hits.find(vehicle); it != vehicle_hits.end()) hit = it->second.at[enemy];
    }
    if (hit < bot.hp_since) hit = {};  // before it got in (or a gone vehicle's at the same address)
    const bool under_fire = hit != Clock::time_point{} && now - hit < std::chrono::seconds(5);
    const bool attacked = hit != Clock::time_point{} && now - hit < std::chrono::seconds(15);
    if (now - bot.doomed_since < std::chrono::seconds(15) && (under_fire || (attacked && now < bot.hold_until))) {
      if (now >= bot.stay_log) {
        bot.stay_log = now + std::chrono::seconds(3);
        REXLOG_INFO("BF bots: {} holds on in {} at {:.0f}% health (falling {:.0f}% a second, {:.1f} s after the old "
                    "rule's bail-out): {}",
                    bot.name, VehicleName(base, vehicle), hp * 100, bot.hp_rate * 100,
                    std::chrono::duration<double>(now - bot.doomed_since).count(),
                    under_fire ? "under fire" : "a moment more");
      }
      return false;
    }
  }
  float at[3] = {};
  if (!Position(ctx, base, vehicle, at)) return false;
  float height = 0;
  if (plane) {
    height = 400.0f;
    const float from[3] = {at[0], at[1] - 2.0f, at[2]}, to[3] = {at[0], at[1] - 400.0f, at[2]};
    float f = 1.0f;
    if (Ray(ctx, base, soldier, from, to, &f) && f < 1.0f) height = 2.0f + 398.0f * f;
  }
  const char* stay = nullptr;
  if (plane && height > 4.0f && height < 35.0f) stay = "too low for the parachute";
  if (!stay && hp > 0.06f) {
    if (bot.target_vehicle) {
      const float theirs = VehicleHealth(base, bot.target_vehicle);
      if (theirs >= 0.0f && theirs < 0.25f && theirs < hp) stay = "finishing an enemy vehicle";
    }
    for (const Flag& f : g.flags) {
      if (stay) break;
      if (!f.takeable || !f.entity || !Readable(f.entity, 0xA4) || FlagOwner(base, f) == team) continue;
      if (int(Load32(base, f.entity + 0x80)) == team && LoadF(base, f.entity + 0xA0) >= 75.0f &&
          InCaptureArea(base, f, bot.player, soldier))
        stay = "nearly taken a flag";
    }
  }
  if (!stay) {
    int nearest = -1;
    float nd = 1e9f;
    for (size_t i = 0; i < g.flags.size(); ++i)
      if (g.flags[i].takeable && Dist2D(at, g.flags[i].pos) < nd) nd = Dist2D(at, g.flags[i].pos), nearest = int(i);
    const auto c = nav.cells.find(CellKey(CellOf(at[0]), CellOf(at[2])));
    const bool sea = c == nav.cells.end() || SwimCell(c->second);
    if (sea && nd > 300.0f && (nearest < 0 || StraightWater(at, g.flags[size_t(nearest)].pos) > 150.0f))
      stay = "open sea, no flag near";
  }
  if (stay) {
    if (now >= bot.stay_log) {
      bot.stay_log = now + std::chrono::seconds(5);
      REXLOG_INFO("BF bots: {} stays in {} at {:.0f}% health (falling {:.0f}% a second): {}", bot.name,
                  VehicleName(base, vehicle), hp * 100, bot.hp_rate * 100, stay);
    }
    return false;
  }
  bot.bailing = true, bot.bail_since = now;
  bot.press_until = now + std::chrono::milliseconds(250);
  bot.next_press = now + std::chrono::milliseconds(1500);
  if (plane && height >= 35.0f) {
    bot.chute_until = now + std::chrono::seconds(20), bot.chute_next = now + std::chrono::milliseconds(400);
    bot.chute_tries = 0, bot.chute_y_at = {}, bot.fall_speed = 0;
  } else {
    bot.chute_until = {};
  }
  bot.off_vehicle = vehicle, bot.off_until = now + std::chrono::seconds(60);
  {
    std::lock_guard lock(vehicle_hits_mutex);
    std::erase_if(left_vehicles, [now](const LeftVehicle& l) { return now - l.at > std::chrono::seconds(30); });
    left_vehicles.push_back({vehicle, now, team, plane});
  }
  REXLOG_INFO("BF bots: {} bails out of {} at {:.0f}% health (falling {:.0f}% a second, {:.1f} s after the old rule's "
              "bail-out){}",
              bot.name, VehicleName(base, vehicle), hp * 100, bot.hp_rate * 100,
              std::chrono::duration<double>(now - bot.doomed_since).count(),
              plane ? fmt::format(", {:.0f} m up", height) : std::string());
  return true;
}

// The sight audit (TekRantGaming, 29 Nov 2026: "Bots can detect and shoot players through walls ... know exactly where
// players are, even when they are behind them"): an independent check, by its own rays, of what each bot on foot
// fights. bf_bots_audit (or BF_BOT_AUDIT=1); a line every 30 s beside the cost line, the totals since the start in it:
//   - targets taken: how many, how many lay outside a 120 degree cone round where the bot was facing (behind it), and
//     how many no ray from its eyes could reach (head, chest and hips of a soldier; a vehicle's hull);
//   - firing, sampled every quarter second: how often the target was not in sight of the bot's eyes (blind fire);
//   - the time from a target taken to the first shot at it.
// It does not change what a bot does.
REXCVAR_DEFINE_BOOL(bf_bots_audit, false, "BF1943/Server",
                    "Bots: check by rays of its own what each bot fights and log a sight audit every 30 s (tests)");
struct SightAudit {
  int taken = 0, taken_behind = 0, taken_blind = 0, taken_vehicle = 0, taken_back = 0;
  double spot_react = 0;
  int spot_reacts = 0;
  double spot_react_min = 1e9;
  int fire = 0, fire_blind = 0;
  int fire_at[4] = {};  // shot samples by the target's distance: under 25 m, 25 to 50, 50 to 100, over 100
  double react = 0;
  int reacts = 0;
  double react_min = 1e9;
  Clock::time_point since{}, logged{};
} audit;
struct AuditBotState {
  uint32_t enemy = 0;
  Clock::time_point taken_at{}, fire_at{};
  bool shot = false;
};
std::unordered_map<uint32_t, AuditBotState> audit_bots;  // by the bot's player
bool AuditOn() {
  static const bool env = [] {
    const char* v = std::getenv("BF_BOT_AUDIT");
    return v && *v == '1';
  }();
  return env || REXCVAR_GET(bf_bots_audit);
}
// Whether anything of the target is in sight of `eye`, by the audit's own rays: a soldier's head, chest and hips (a
// ray stopping 0.6 m short of the point, so its own body does not count), a vehicle's hull (a hit within 3.5 m of its
// middle is the vehicle itself). A ray the game could not cast counts as no sight.
bool AuditSees(PPCContext& ctx, uint8_t* base, uint32_t soldier, const float eye[3], const float target[3], bool vehicle) {
  if (vehicle) {
    const float mid[3] = {target[0], target[1] + 1.2f, target[2]};
    float f = 1.0f, hit[3] = {};
    bool failed = false;
    const bool got = Ray(ctx, base, soldier, eye, mid, &f, hit, &failed);
    if (failed) return false;
    if (!got || f >= 0.995f) return true;
    const float d[3] = {hit[0] - mid[0], hit[1] - mid[1], hit[2] - mid[2]};
    return d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < 3.5f * 3.5f;
  }
  for (float h : {1.5f, 1.1f, 0.7f}) {
    const float aim[3] = {target[0], target[1] + h, target[2]};
    const float d[3] = {aim[0] - eye[0], aim[1] - eye[1], aim[2] - eye[2]};
    const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (len < 0.8f) return true;
    float f = 1.0f, hit[3] = {};
    bool failed = false;
    const bool got = Ray(ctx, base, soldier, eye, aim, &f, hit, &failed);
    const float e[3] = {hit[0] - aim[0], hit[1] - aim[1], hit[2] - aim[2]};
    if (!failed && (!got || f >= 0.999f || e[0] * e[0] + e[1] * e[1] + e[2] * e[2] < 0.75f * 0.75f)) return true;
  }
  return false;
}
// Ours: the first sixty shots without a view, one a second at most: who, from what, at what, how long after it was seen
// last, and where the ray ends.
void AuditBlindShot(PPCContext& ctx, uint8_t* base, const Bot& bot, uint32_t soldier, const float pos[3], const float eye[3],
                    const float target[3], bool vehicle, Clock::time_point now) {
  static int told = 0;
  static Clock::time_point last{};
  if (told >= 60 || now - last < std::chrono::seconds(1)) return;
  ++told, last = now;
  const float aim[3] = {target[0], target[1] + 1.1f, target[2]};
  float f = 1.0f, hit[3] = {};
  bool failed = false;
  Ray(ctx, base, soldier, eye, aim, &f, hit, &failed);
  double unseen = -1;
  for (const Bot::Contact& c : bot.contacts)
    if (c.player == bot.target) unseen = std::chrono::duration<double>(now - c.seen_at).count();
  REXLOG_INFO("BF bots audit: a blind shot of {} ({}) at {:.1f} {:.1f} {:.1f}, target {} {:.1f} {:.1f} {:.1f}, {:.0f} m, seen {:.1f} s ago, "
              "the ray {} {:.1f} m from the eye at {:.1f} {:.1f} {:.1f}",
              bot.name, bot.target_vehicle ? "a gun on a vehicle" : "foot", pos[0], pos[1], pos[2],
              vehicle ? "aboard" : "on foot", target[0], target[1], target[2], Dist2D(pos, target), unseen, failed ? "failed" : "ends",
              std::sqrt((hit[0] - eye[0]) * (hit[0] - eye[0]) + (hit[1] - eye[1]) * (hit[1] - eye[1]) + (hit[2] - eye[2]) * (hit[2] - eye[2])),
              hit[0], hit[1], hit[2]);
}
void AuditBot(PPCContext& ctx, uint8_t* base, const Bot& bot, uint32_t soldier, const float pos[3],
              const std::vector<uint32_t>& listed, Clock::time_point now) {
  if (audit.since == Clock::time_point{}) audit.since = now;
  AuditBotState& st = audit_bots[bot.player];
  if (!bot.enemy) {
    st.enemy = 0;
    return;
  }
  // The target's player, its place (a vehicle's when it is in one) and whether it is in a vehicle.
  float tp[3] = {};
  bool vehicle = false, found = false;
  for (uint32_t p : listed) {
    if (!Readable(p, 0x140) || Load32(base, p + 288) != bot.enemy) continue;
    const uint32_t ctl = Load32(base, p + 312);
    vehicle = ctl && ctl != bot.enemy && Readable(ctl, 0x20);
    found = CachedPosition(ctx, base, vehicle ? ctl : bot.enemy, tp);
    break;
  }
  if (!found) return;
  const float eye[3] = {pos[0], pos[1] + 1.6f, pos[2]};
  if (bot.enemy != st.enemy) {
    st.enemy = bot.enemy, st.taken_at = now, st.shot = false, st.fire_at = {};
    ++audit.taken;
    if (vehicle) ++audit.taken_vehicle;
    const float off = std::fabs(WrapAngle(YawTo(pos, tp) - bot.yaw));
    if (off > kPi / 3) ++audit.taken_behind;
    if (off > kPi * 80 / 180) ++audit.taken_back;  // outside even the corner of the eye
    if (!AuditSees(ctx, base, soldier, eye, tp, vehicle)) ++audit.taken_blind;
  }
  if (bot.fire) {
    if (!st.shot) {
      st.shot = true;
      const double r = std::chrono::duration<double>(now - st.taken_at).count();
      audit.react += r, ++audit.reacts, audit.react_min = std::min(audit.react_min, r);
      // From the moment it spotted the target (the perception's own clock) to this first shot: in this sighting (a
      // contact stays spotted while remembered, so a target spotted, lost and seen again counts from its coming back
      // into sight; before 30 Nov 2026 the line said 13 s, most of it the time the target had been out of sight).
      for (const Bot::Contact& c : bot.contacts)
        if (c.player == bot.target && c.spotted && c.spotted_at != Clock::time_point{}) {
          const Clock::time_point from = std::max(c.spotted_at, c.first_in_sight);
          const double sr = std::chrono::duration<double>(now - from).count();
          audit.spot_react += sr, ++audit.spot_reacts, audit.spot_react_min = std::min(audit.spot_react_min, sr);
        }
    }
    if (now >= st.fire_at) {
      st.fire_at = now + std::chrono::milliseconds(250);
      ++audit.fire;
      const float fd = Dist2D(pos, tp);
      ++audit.fire_at[fd < 25 ? 0 : fd < 50 ? 1 : fd < 100 ? 2 : 3];
      if (!AuditSees(ctx, base, soldier, eye, tp, vehicle)) {
        ++audit.fire_blind;
        AuditBlindShot(ctx, base, bot, soldier, pos, eye, tp, vehicle, now);  // ours
      }
    }
  }
}
// The bail-out line (BailStats), every 30 s beside the cost line once a vehicle was doomed or hit; totals since the
// server started, ground vehicles and planes apart.
void BailCensus() {
  const BailStats& s = bail_stats;
  if (!s.doomed[0] && !s.doomed[1] && !s.died_sudden[0] && !s.died_sudden[1] && !s.hits_enemy && !s.hits_unknown) return;
  const auto part = [&s](int k) {
    return fmt::format("{} doomed (the old rule's bail-out): {} got out ({:.1f} s after it on average), {} died aboard "
                       "({} killed by the other side, {} while getting out; {:.1f} s after it on average, {:.1f} the "
                       "longest), {} came through; {} more died aboard before it ({} killed by the other side); {} "
                       "left went up empty within 30 s ({} with the other side on it: their kill lost)",
                       s.doomed[k], s.bailed[k], s.bailed[k] ? s.to_bail[k] / s.bailed[k] : 0.0, s.died[k],
                       s.died_enemy[k], s.died_getting_out[k], s.died[k] ? s.to_death[k] / s.died[k] : 0.0,
                       s.to_death_max[k], s.recovered[k], s.died_sudden[k], s.died_sudden_enemy[k], s.left_up[k],
                       s.left_up_enemy[k]);
  };
  REXLOG_INFO("BF bots: bail-outs since the start ({}): tanks, jeeps and boats {}; planes {}; hits on vehicles: {} by "
              "the other side, {} by their own, {} by nobody known",
              BailHoldOn() ? "holding on" : "the old rule", part(0), part(1), s.hits_enemy, s.hits_own, s.hits_unknown);
}
#include <bf/reborn/game/bots_watch.inc>  // ours: what they miss, and whether they go in circles

void AuditLog(Clock::time_point now) {
  if (!AuditOn() || audit.since == Clock::time_point{} || now - audit.logged < std::chrono::seconds(25)) return;
  audit.logged = now;
  auto pct = [](int a, int b) { return b ? 100.0 * a / b : 0.0; };
  REXLOG_INFO("BF bots audit over {:.0f} s: {} targets taken ({} in vehicles), {} ({:.1f}%) from behind (over 60 degrees "
              "off the bot's facing), {} of them over 80 degrees, {} ({:.1f}%) with no line of sight; {} shots sampled, {} "
              "({:.1f}%) fired with no line of sight to the target; first shot {:.2f} s after the target was taken on "
              "average ({:.2f} s the quickest), {:.2f} s after it was spotted ({:.2f} s the quickest, {} timed)",
              std::chrono::duration<double>(now - audit.since).count(), audit.taken, audit.taken_vehicle,
              audit.taken_behind, pct(audit.taken_behind, audit.taken), audit.taken_back, audit.taken_blind,
              pct(audit.taken_blind, audit.taken), audit.fire, audit.fire_blind, pct(audit.fire_blind, audit.fire),
              audit.reacts ? audit.react / audit.reacts : 0.0, audit.reacts ? audit.react_min : 0.0,
              audit.spot_reacts ? audit.spot_react / audit.spot_reacts : 0.0,
              audit.spot_reacts ? audit.spot_react_min : 0.0, audit.spot_reacts);
  REXLOG_INFO("BF bots audit: shot samples by the target's distance: under 25 m {}, 25 to 50 m {}, 50 to 100 m {}, over "
              "100 m {}",
              audit.fire_at[0], audit.fire_at[1], audit.fire_at[2], audit.fire_at[3]);
  REXLOG_INFO("BF bots perception over {:.0f} s: {} enemies spotted ({} by sight first, {} after a sound, {} after fire "
              "came their way, {} after a callout), {:.2f} s in sight before spotted on average; {} sounds noticed, {} "
              "times shot at, {} callouts taken; {} enemies close behind a bot left unseen; {} spotted then forgotten; "
              "{} looks the ray budget did not allow",
              std::chrono::duration<double>(now - audit.since).count(), sight_stats.spotted, sight_stats.by_sight,
              sight_stats.after_sound, sight_stats.after_fire, sight_stats.after_callout,
              sight_stats.spot_timed ? sight_stats.time_to_spot / sight_stats.spot_timed : 0.0, sight_stats.heard,
              sight_stats.shot_at, sight_stats.told, sight_stats.behind_checked, sight_stats.forgotten,
              sight_stats.starved);
  fresh::WatchLog();
}

// The benchmark's battle (docs/BENCHMARK.md "In the battle"; every build, only on the benchmark's own match's server,
// --bf_benchmark_dir; TekRantGaming, 17 Dec 2026: "close-ups of actual battles happening between bots ... grenades
// being thrown, rockets going off, tanks, jeeps, everything kind of happening"). The bots play the match as on any
// server, a full 63 of them, bolder than usual (the match's bf_bots_aggression 0.8), with all they do in a match: aim,
// cover, grenades, their kits' rockets and rifle grenades at vehicles, tanks and jeeps taken on the way. What makes it a
// battle within seconds: the battle's flag is the takeable one both sides' spawn points are nearest (LayBattle), every
// bot's flag (Think); each side spawns at the level's soldier spawn points on its own side of it within 160 m (the
// front: the flags' own points, whoever holds them, not the enemy's; StagedSpawn, the game's spawn call takes any), and
// a bot on foot more than 150 m from the flag has its life ended once (the game's suicide, no score) to spawn there.
// (Runs v2a to v2e, 17 Dec 2026: from Guadalcanal's bases, 350 to 400 m from its middle flags, the two sides met two
// minutes in.) The camera finds the fighting: BattleHotSpot below, hot.txt. The stage (stage.txt, "x y z axis_x axis_z
// camera_x camera_y camera_z") is the flag: the battle cameras' view until the first fighting is found.
struct Staging {
  bool set = false;
  int flag = -1;  // the stage's flag (index in g.flags)
  float mark[3] = {}, axis[2] = {1, 0}, camera[3] = {};
  Clock::time_point at{};
  uint32_t spawn[2] = {};             // each side's spawn point nearest the flag
  std::vector<uint32_t> front[2];     // each side's spawn points at the battle (nearest the flag first)
  std::set<uint32_t> moved;           // bots whose life was ended to spawn there
  Clock::time_point first_try{};
};
Staging staging;

// The battle's flag (index in g.flags) every bot goes for; -1 none (no battle laid, or not the benchmark's server).
int BattleFlag() { return staging.set && staging.flag >= 0 && size_t(staging.flag) < g.flags.size() ? staging.flag : -1; }

bool StagingOn() {
  static const bool on = !REXCVAR_GET(bf_benchmark_dir).empty() && REXCVAR_GET(server);
  return on;
}

// The camera's place for the firefight, by the game's rays from `soldier`'s physics world: 20 m off the stage's line
// (each side of it, then round it in 30 degree steps), 4.5 m over the ground there (a ray down), with a clear view of
// the stage (a ray to it). None clear: the first, 10 m over the ground.
// ClearView: the same round any place (`at`), `r` metres off, `up` metres over the place (then twice and three times
// that; 3 m over the ground at least), first tried from `angle`: a view that sees the place and a point 4 m over it.
// (Runs v2d and v2f, 17 Dec 2026: 5 m over the ground below a hilltop fight, the view grazed the ridge and filmed the
// hillside.) None: the highest of the first angle.
void ClearView(PPCContext& ctx, uint8_t* base, uint32_t soldier, const float at[3], float angle0, float r, float up,
               float out[3]) {
  const float target[3] = {at[0], at[1] + 1.5f, at[2]}, over[3] = {at[0], at[1] + 4.f, at[2]};
  bool first = true;
  for (int h = 1; h <= 3; ++h)
    for (int k = 0; k < 12; ++k) {
      const float angle = angle0 + (k % 2 ? kPi : 0.f) + float(k / 2) * (kPi / 6);
      const float x = at[0] + std::cos(angle) * r, z = at[2] + std::sin(angle) * r;
      const float top[3] = {x, at[1] + 120.f, z}, bottom[3] = {x, at[1] - 60.f, z};
      float fraction = 1, hit[3] = {x, at[1], z};
      float ground = at[1];
      bool failed = false;
      if (Ray(ctx, base, soldier, top, bottom, &fraction, hit, &failed) && fraction < 1.f) ground = hit[1];
      if (failed) continue;
      const float cam[3] = {x, std::max(ground + 3.f, at[1] + up * float(h)), z};
      if (first) std::copy(cam, cam + 3, out), first = false;
      float seen = 1, seen_over = 1;
      bool failed_a = false, failed_b = false;
      Ray(ctx, base, soldier, cam, target, &seen, nullptr, &failed_a);
      Ray(ctx, base, soldier, cam, over, &seen_over, nullptr, &failed_b);
      if (!failed_a && !failed_b && seen >= 0.97f && seen_over >= 0.97f) {
        std::copy(cam, cam + 3, out);
        return;
      }
      if (h == 3 && k == 0) std::copy(cam, cam + 3, out);
    }
}

void StageCamera(PPCContext& ctx, uint8_t* base, uint32_t soldier) {
  ClearView(ctx, base, soldier, staging.mark, std::atan2(staging.axis[0], -staging.axis[1]), 20.f, 4.5f, staging.camera);
}

// The stage's file for the benchmark's camera, and the log.
void WriteStage(PPCContext& ctx, uint8_t* base, uint32_t soldier, const std::string& where, float angle) {
  staging.set = true, staging.at = Clock::now();
  StageCamera(ctx, base, soldier);
  const std::string dir = REXCVAR_GET(bf_benchmark_dir);
  if (FILE* f = std::fopen((dir + "/stage.tmp").c_str(), "w")) {
    std::fprintf(f, "%.2f %.2f %.2f %.3f %.3f %.2f %.2f %.2f\n", staging.mark[0], staging.mark[1], staging.mark[2],
                 staging.axis[0], staging.axis[1], staging.camera[0], staging.camera[1], staging.camera[2]);
    std::fclose(f);
    std::error_code ec;
    std::filesystem::rename(dir + "/stage.tmp", dir + "/stage.txt", ec);
  }
  REXLOG_INFO("BF bots: the benchmark's firefight is staged at {} ({:.0f} {:.0f} {:.0f}), facing {:.0f} degrees",
              where, staging.mark[0], staging.mark[1], staging.mark[2], angle * 180 / kPi);
}

// The battle at the flag both sides reach soonest (above); false when the level has no takeable flag or no soldier
// spawn points of both sides on land yet.
bool LayBattle(PPCContext& ctx, uint8_t* base, uint32_t soldier) {
  if (g.flags.empty()) return false;
  std::vector<uint32_t> ours[2];
  {
    std::lock_guard lock(g.mutex);
    for (uint32_t e : g.spawns) {
      if (g.vehicle_spawns.count(e) || !Readable(e, 0x100) || Load32(base, e) != kSoldierSpawnVtable ||
          !Readable(Load32(base, e + 20), 0x110))
        continue;
      const int team = int(Load32(base, e + 52));
      if (team == 1 || team == 2) ours[team - 1].push_back(e);
    }
  }
  if (ours[0].empty() || ours[1].empty()) return false;
  std::vector<std::array<float, 3>> at[2];
  for (int side = 0; side < 2; ++side)
    for (uint32_t e : ours[side]) {
      std::array<float, 3> p{};
      Position(ctx, base, e, p.data());
      at[side].push_back(p);
    }
  int best = -1, best_spawn[2] = {-1, -1};
  float best_d = 1e9f;
  for (size_t i = 0; i < g.flags.size(); ++i) {
    const Flag& f = g.flags[i];
    if (!f.takeable) continue;
    int nearest[2] = {-1, -1};
    float d[2] = {1e9f, 1e9f};
    for (int side = 0; side < 2; ++side)
      for (size_t j = 0; j < at[side].size(); ++j)
        if (const float dj = Dist2D(at[side][j].data(), f.pos); dj < d[side]) d[side] = dj, nearest[side] = int(j);
    const float worst = std::max(d[0], d[1]);
    if (nearest[0] >= 0 && nearest[1] >= 0 && worst < best_d) best_d = worst, best = int(i), best_spawn[0] = nearest[0], best_spawn[1] = nearest[1];
  }
  if (best < 0) return false;
  const Flag& f = g.flags[size_t(best)];
  const float* a = at[0][size_t(best_spawn[0])].data();
  const float* b = at[1][size_t(best_spawn[1])].data();
  const float exact = std::atan2(b[2] - a[2], b[0] - a[0]);
  float angle = std::round(exact / (kPi / 4)) * (kPi / 4);
  staging.axis[0] = std::cos(angle), staging.axis[1] = std::sin(angle);
  std::copy(f.pos, f.pos + 3, staging.mark);
  staging.flag = best;
  staging.spawn[0] = ours[0][size_t(best_spawn[0])], staging.spawn[1] = ours[1][size_t(best_spawn[1])];
  // The front: every soldier spawn point on land within 160 m of the flag, not the enemy's, on a side's own side of it
  // (along the line from the US's nearest to Japan's: the US's below -10 m, Japan's above 10 m), 6 a side at most.
  std::vector<uint32_t> any;
  {
    std::lock_guard lock(g.mutex);
    for (uint32_t e : g.spawns)
      if (!g.vehicle_spawns.count(e) && Readable(e, 0x100) && Load32(base, e) == kSoldierSpawnVtable &&
          Readable(Load32(base, e + 20), 0x110))
        any.push_back(e);
  }
  const float ux = std::cos(exact), uz = std::sin(exact);
  std::vector<std::pair<float, uint32_t>> near_flag[2];
  for (uint32_t e : any) {
    float p[3] = {};
    Position(ctx, base, e, p);
    const float d = Dist2D(p, f.pos);
    if (d > 160.f) continue;
    const float along = (p[0] - f.pos[0]) * ux + (p[2] - f.pos[2]) * uz;
    const int team = int(Load32(base, e + 52));
    if (along < -10.f && team != 2) near_flag[0].push_back({d, e});
    if (along > 10.f && team != 1) near_flag[1].push_back({d, e});
  }
  for (int side = 0; side < 2; ++side) {
    std::sort(near_flag[side].begin(), near_flag[side].end());
    staging.front[side].clear();
    for (size_t k = 0; k < near_flag[side].size() && k < 6; ++k) staging.front[side].push_back(near_flag[side][k].second);
  }
  WriteStage(ctx, base, soldier,
             fmt::format("flag '{}' (its spawn points {:.0f} m and {:.0f} m off; the front's: {} US, {} Japan, of {} "
                         "within 160 m)",
                         f.name, Dist2D(a, f.pos), Dist2D(b, f.pos), staging.front[0].size(), staging.front[1].size(),
                         near_flag[0].size() + near_flag[1].size()),
             angle);
  return true;
}

// The stage once both sides have a bot on foot (positions given by the caller: each side's first): the flag nearest
// their middle (no pair of spawn points above).
void LayStage(PPCContext& ctx, uint8_t* base, uint32_t soldier, const float a[3], const float b[3]) {
  if (staging.set || g.flags.empty()) return;
  const float mid[3] = {(a[0] + b[0]) * 0.5f, (a[1] + b[1]) * 0.5f, (a[2] + b[2]) * 0.5f};
  const Flag* best = nullptr;
  for (const Flag& f : g.flags)
    if (f.takeable && (!best || Dist2D(f.pos, mid) < Dist2D(best->pos, mid))) best = &f;
  if (!best) return;
  float angle = std::atan2(b[2] - a[2], b[0] - a[0]);
  angle = std::round(angle / (kPi / 4)) * (kPi / 4);
  staging.axis[0] = std::cos(angle), staging.axis[1] = std::sin(angle);
  std::copy(best->pos, best->pos + 3, staging.mark);
  staging.flag = int(best - g.flags.data());
  WriteStage(ctx, base, soldier, best->name, angle);
}

// A bot's spawn point in the battle: one of its side's front (by the bot's order and its tries, so the side spreads
// over them), not the enemy's by then; 0: none (the bots' own choice). `distance`: that point's from the flag.
uint32_t StagedSpawn(PPCContext& ctx, uint8_t* base, const Bot& bot, int team, float* distance = nullptr) {
  if (!StagingOn() || !staging.set || (team != 1 && team != 2)) return 0;
  const auto& front = staging.front[team - 1];
  for (size_t k = 0; k < front.size(); ++k) {
    const uint32_t e = front[(size_t(bot.index) + size_t(bot.spawn_tries) + k) % front.size()];
    if (!Readable(e, 0x100) || Load32(base, e) != kSoldierSpawnVtable || int(Load32(base, e + 52)) == 3 - team) continue;
    if (distance) {
      float p[3] = {};
      Position(ctx, base, e, p);
      *distance = Dist2D(p, staging.mark);
    }
    return e;
  }
  return 0;
}

// Where the fighting is, for the benchmark's battle cameras (TekRantGaming, 17 Dec 2026: "close-ups of actual battles
// happening between bots"; run v2a showed the flag empty while the two sides were still on their way): every bot's
// place as it thinks and whether it fights (an enemy seen in the last 3 s), and once a second the place with the most
// fighting: of every bot, the one whose 45 m round scores most (4 for each bot there fighting, 3 for each pair the
// smaller side gives, 1 for each bot; one side alone with no one fighting, a crowd at its spawn, a quarter of its
// count; the first in the bots' order on a tie), their middle. The last one is kept unless another scores a third more,
// so the camera does not hop between two fights. To hot.txt for the camera: "x y z camera_x camera_y camera_z score"
// (ClearView: 24 m off, 10 m over it or more, a clear view of it; found again when the fight has moved 12 m from where
// it was found).
struct HotSpot {
  struct Seen {
    std::array<float, 3> pos{};
    int side = 0;
    bool fighting = false;
    Clock::time_point when{};
  };
  std::map<uint32_t, Seen> seen;  // player -> its last
  Clock::time_point at{};
  float spot[3] = {}, camera[3] = {}, camera_for[3] = {};
  bool have = false;
};
HotSpot hot;

void BattleHotSpot(PPCContext& ctx, uint8_t* base, const Bot& bot, uint32_t soldier, const float pos[3],
                   Clock::time_point now) {
  const bool fighting = bot.enemy && bot.enemy_seen_at != Clock::time_point{} &&
                        now - bot.enemy_seen_at < std::chrono::seconds(3);
  hot.seen[bot.player] = {{pos[0], pos[1], pos[2]}, bot.team == 2 ? 1 : 0, fighting, now};
  if (now - hot.at < std::chrono::seconds(1)) return;
  hot.at = now;
  std::vector<HotSpot::Seen> live;
  for (auto it = hot.seen.begin(); it != hot.seen.end();) {
    if (now - it->second.when > std::chrono::milliseconds(1500)) it = hot.seen.erase(it);
    else live.push_back(it->second), ++it;
  }
  auto score_at = [&](const float c[3], float* mid) {
    int side[2] = {0, 0}, fights = 0;
    float sum[3] = {};
    for (const auto& b : live)
      if (Dist2D(b.pos.data(), c) <= 45.f)
        ++side[b.side], fights += b.fighting, sum[0] += b.pos[0], sum[1] += b.pos[1], sum[2] += b.pos[2];
    const int n = side[0] + side[1];
    if (mid && n) mid[0] = sum[0] / n, mid[1] = sum[1] / n, mid[2] = sum[2] / n;
    if (!fights && std::min(side[0], side[1]) == 0) return n / 4;
    return 4 * fights + 3 * std::min(side[0], side[1]) + n;
  };
  int best = -1;
  float best_mid[3] = {};
  for (const auto& b : live) {
    float mid[3];
    const int sc = score_at(b.pos.data(), mid);
    if (sc > best) best = sc, std::copy(mid, mid + 3, best_mid);
  }
  if (best <= 0) return;
  if (hot.have && score_at(hot.spot, nullptr) * 4 >= best * 3) {  // the last one still holds: kept (and followed)
    float mid[3];
    if (score_at(hot.spot, mid) > 0 && Dist2D(mid, hot.spot) < 15.f) return;
    std::copy(mid, mid + 3, best_mid);
  }
  const bool moved = !hot.have || Dist2D(best_mid, hot.camera_for) > 12.f;
  std::copy(best_mid, best_mid + 3, hot.spot);
  if (moved) {
    // From the side the camera was on (no swing round the fight), else across the stage's axis.
    const float angle = hot.have ? std::atan2(hot.camera[2] - hot.spot[2], hot.camera[0] - hot.spot[0])
                                 : std::atan2(staging.axis[0], -staging.axis[1]);
    ClearView(ctx, base, soldier, hot.spot, angle, 24.f, 10.f, hot.camera);
    std::copy(hot.spot, hot.spot + 3, hot.camera_for);
  }
  hot.have = true;
  const std::string dir = REXCVAR_GET(bf_benchmark_dir);
  if (FILE* f = std::fopen((dir + "/hot.tmp").c_str(), "w")) {
    std::fprintf(f, "%.2f %.2f %.2f %.2f %.2f %.2f %d\n", hot.spot[0], hot.spot[1], hot.spot[2], hot.camera[0],
                 hot.camera[1], hot.camera[2], best);
    std::fclose(f);
    std::error_code ec;
    std::filesystem::rename(dir + "/hot.tmp", dir + "/hot.txt", ec);
  }
  if (moved) REXLOG_INFO("BF bots: the benchmark's battle is hottest at {:.0f} {:.0f} {:.0f} (score {})", hot.spot[0],
                         hot.spot[1], hot.spot[2], best);
}

// ---- The benchmark's scripted assault (benchmark_script.h; TekRantGaming, 18 Dec 2026: "We need coordinated,
// scripted battles"). A US bot takes the US base's Sherman as the round starts (the seat call reaches it from anywhere;
// run v4a) and drives it down the road to its park, out of the base, and waits there; no damage to it or its driver
// all match. The player's game asks for the assault (cue.txt in the benchmark's folder: "assault <n>", a new n each
// time, 2 s before its first shot); then for 32 s ten more bots play their parts instead of their own: five US soldiers
// behind the tank, five Japanese on the bunker's edge. Each soldier's life is ended and it spawns again on its mark (a
// spawn point of its side moved there for the call and put back: the soldier's own set-transform moves nothing the
// physics keeps, run v4a), with its part's class (the bazooka the Infantry's, the rifle grenade the Rifleman's); it
// moves on the road's points only, fires at set marks at set times, and takes no damage while it plays (the two
// damage hooks below). The tank drives on from its park at 1.5 s and stops in the valley; after the assault it drives
// back to its park for the next cue. Where they are, for the camera, to actors.txt ten times a second: "t <seconds>",
// then "tank|us <k>|jp <k> x y z". The rest of the bots fight on as before.
namespace bs = bf1943::bench_script;
struct Assault {
  int cue = 0;                     // the last cue taken
  Clock::time_point cue_read_at{}, go{}, written_at{}, step_at{}, reserve_at{};
  bool on = false;
  uint32_t squad[bs::kSquadSize] = {}, defenders[bs::kDefenderCount] = {}, driver = 0, tank = 0;
  uint32_t placed_soldier[16] = {};  // each soldier actor's soldier spawned on its mark for this cue (0: not yet)
  bool killed[16] = {};              // its life ended at the cue (once)
  int spawn_tries[16] = {};          // its spawns on its mark tried (5 at most a cue: then the bots' own)
  std::set<uint32_t> safe;           // soldiers: no damage while it plays
  float squad_pos[bs::kSquadSize][3] = {}, def_pos[bs::kDefenderCount][3] = {}, tank_pos[3] = {};
  bool tank_seen = false;
  float tank_s = 0, tank_v = 0, tank_last[3] = {};
  Clock::time_point tank_last_at{}, tank_told_at{};
  // Turning on the spot: the heading when it began and when; whether the turn needs some throttle (it did not turn
  // with none).
  float pivot_from = 0;
  Clock::time_point pivot_since{};
  bool pivot_throttle = false;
  bool parked_told = false;
  bool holding = false;  // at its target (park or stop): turning to face down the road there, or still
  std::set<int> shells_done, heavies_done;
  int shells = 0, heavies = 0, placed = 0, misplaced = 0;
};
Assault assault;

bool AssaultProtects(uint32_t entity) {
  if (!entity) return false;
  if (entity == assault.tank) return true;
  return assault.on && assault.safe.count(entity) != 0;
}

float AssaultT(Clock::time_point now) { return float(std::chrono::duration<double>(now - assault.go).count()); }

// An entity's transform's storage (sub_822A7BB0: 4 x 4 floats, rows right, up, forward, place); 0 none.
uint32_t TransformAt(PPCContext& outer, uint8_t* base, uint32_t entity) {
  PPCContext call = outer;
  call.r3.u64 = entity;
  sub_822A7BB0(call, base);
  return Readable(call.r3.u32, 64) ? call.r3.u32 : 0;
}

// Where the tank should be `t` s after the cue (metres along the road).
float AssaultTankPlan(float t) {
  return std::min(bs::kTankStart + std::max(t - bs::kTankGo, 0.0f) * bs::kTankSpeed, bs::kTankStop);
}

Bot* BotOf(uint32_t player) {
  for (Bot& b : g.bots)
    if (b.player == player) return &b;
  return nullptr;
}

bool OnFoot(const uint8_t* base, const Bot& b) {
  if (!Readable(b.player, 0x200)) return false;
  const uint32_t s = Load32(base, b.player + 288);
  return s && Load32(base, b.player + 312) == s;
}
bool Seated(const uint8_t* base, const Bot& b) {
  if (!Readable(b.player, 0x200)) return false;
  const uint32_t s = Load32(base, b.player + 288), c = Load32(base, b.player + 312);
  return s && c && c != s;
}

// The class (0 Infantry, 1 Rifleman, 2 Scout) whose kit on `team` carries what the part needs; -1 none.
int AssaultClass(const uint8_t* base, int team, bs::Role role, bool grenades) {
  const auto it = g.team_kits.find(uint32_t(team));
  if (it == g.team_kits.end()) return -1;
  for (size_t k = 0; k < it->second.size() && k < 3; ++k) {
    const uint32_t kit = it->second[k];
    if (!Readable(kit, 0x40)) continue;
    const KitWeapons& kw = WeaponsOf(base, Load32(base, kit + 0x3C));
    if (grenades && kw.thrown < 0) continue;
    if (role == bs::Role::kAntiTank ? kw.at >= 0 : role == bs::Role::kRifleGrenade ? kw.gl >= 0 : true) return int(k);
  }
  return -1;
}

// The US base's Sherman taken for the assault, as soon as there is one and a US bot to drive it (once a second until
// then; again if it is lost).
void AssaultReserve(PPCContext& ctx, uint8_t* base, Clock::time_point now) {
  if (assault.tank && assault.driver) {
    Bot* d = BotOf(assault.driver);
    std::lock_guard lock(g.mutex);
    if (d && g.vehicles.count(assault.tank) && Load32(base, d->player + 312) == assault.tank) return;
  }
  if (now - assault.reserve_at < std::chrono::seconds(1)) return;
  assault.reserve_at = now;
  std::vector<uint32_t> vs;
  {
    std::lock_guard lock(g.mutex);
    vs.assign(g.vehicles.begin(), g.vehicles.end());
  }
  const float spawn[3] = {bs::kTankSpawn.x, bs::kTankSpawn.y, bs::kTankSpawn.z};
  uint32_t tank = 0;
  float best = 1e9f;
  for (uint32_t v : vs) {
    float at[3];
    if (VehicleName(base, v) != "Sherman" || VehicleHealth(base, v) <= 0.3f || !Position(ctx, base, v, at)) continue;
    // The one at its spawn; the one taken before wherever it is.
    const float d = v == assault.tank ? 0.0f : Dist2D(at, spawn);
    if (d < best && (d < 25.0f || v == assault.tank)) best = d, tank = v;
  }
  if (!tank) return;
  const uint32_t in_seat = SeatPlayer(base, tank, 0);
  if (in_seat && in_seat != assault.driver) {
    if (Bot* b = BotOf(in_seat)) b->press_until = now + std::chrono::milliseconds(300);  // out: it is the assault's
    return;
  }
  Bot* driver = assault.driver ? BotOf(assault.driver) : nullptr;
  if (!driver || !OnFoot(base, *driver)) {
    driver = nullptr;
    for (Bot& b : g.bots)
      if (b.team == 1 && OnFoot(base, b) && std::find(std::begin(assault.squad), std::end(assault.squad), b.player) ==
                                                  std::end(assault.squad)) {
        driver = &b;
        break;
      }
  }
  if (!driver) return;
  PPCContext call = ctx;
  call.r3.u64 = driver->player, call.r4.u64 = tank, call.r5.u64 = 0;
  sub_82398B98(call, base);
  const bool seated = Load32(base, driver->player + 312) == tank;
  REXLOG_INFO("BF benchmark assault: {} takes the base's Sherman ({:.0f} m from its spawn) to drive it: {}", driver->name,
              best, seated ? "seated" : "refused");
  if (seated) {
    assault.tank = tank, assault.driver = driver->player, assault.parked_told = false;
    assault.reserve_at = now + std::chrono::seconds(2);  // its seat 3 s to show before it is checked again
    driver->next_ride = now + std::chrono::hours(1);
  }
}

// The cast for a cue: the last one's actors where they are still free, the rest from the bots of each side on foot or
// waiting to spawn (none in a vehicle, not the driver).
void AssaultCast(const uint8_t* base) {
  std::set<uint32_t> taken = {assault.driver};
  auto pick = [&](uint32_t& slot, int team) {
    if (Bot* b = slot ? BotOf(slot) : nullptr; b && b->team == team && !Seated(base, *b) && !taken.count(slot)) {
      taken.insert(slot);
      return true;
    }
    for (Bot& b : g.bots)
      if (b.team == team && !Seated(base, b) && !taken.count(b.player) && !b.leaving) {
        slot = b.player, taken.insert(b.player);
        return true;
      }
    slot = 0;
    return false;
  };
  bool ok = true;
  for (size_t k = 0; k < bs::kSquadSize; ++k) ok &= pick(assault.squad[k], 1);
  for (size_t k = 0; k < bs::kDefenderCount; ++k) ok &= pick(assault.defenders[k], 2);
  std::string names;
  auto add = [&](const char* part, uint32_t p) {
    const Bot* b = p ? BotOf(p) : nullptr;
    names += fmt::format(" {} {};", part, b ? b->name : std::string("(none)"));
  };
  add("driver", assault.driver);
  for (size_t k = 0; k < bs::kSquadSize; ++k) add("us", assault.squad[k]);
  for (size_t k = 0; k < bs::kDefenderCount; ++k) add("jp", assault.defenders[k]);
  REXLOG_INFO("BF benchmark assault: cue {}: the cast{}{}", assault.cue, names, ok ? "" : " (parts left empty)");
}

// Once a tick or so (any bot's tick in the benchmark's match): the Sherman taken, the cue read four times a second,
// the cast and the start on a new one, the end after its length, actors.txt written.
void AssaultStep(PPCContext& ctx, uint8_t* base, Clock::time_point now) {
  if (now - assault.step_at < std::chrono::milliseconds(10)) return;
  assault.step_at = now;
  AssaultReserve(ctx, base, now);
  const std::string dir = REXCVAR_GET(bf_benchmark_dir);
  if (now - assault.cue_read_at >= std::chrono::milliseconds(250)) {
    assault.cue_read_at = now;
    int cue = 0;
    if (FILE* f = std::fopen((dir + "/cue.txt").c_str(), "r")) {
      if (std::fscanf(f, "assault %d", &cue) != 1) cue = 0;
      std::fclose(f);
    }
    if (cue > 0 && cue != assault.cue) {
      assault.cue = cue;
      AssaultCast(base);
      assault.go = now, assault.on = true;
      assault.safe.clear();
      std::fill(std::begin(assault.placed_soldier), std::end(assault.placed_soldier), 0u);
      std::fill(std::begin(assault.killed), std::end(assault.killed), false);
      std::fill(std::begin(assault.spawn_tries), std::end(assault.spawn_tries), 0);
      assault.shells_done.clear(), assault.heavies_done.clear();
      assault.shells = assault.heavies = assault.placed = assault.misplaced = 0;
      REXLOG_INFO("BF benchmark assault: cue {}: the Sherman {} m along the road ({})", cue,
                  int(std::lround(assault.tank_s)), assault.parked_told ? "parked, facing down the road" : "not parked yet");
    }
  }
  if (!assault.on) return;
  const float t = AssaultT(now);
  if (t > bs::kLength) {
    assault.on = false;
    assault.safe.clear();
    REXLOG_INFO("BF benchmark assault: cue {} played: {} soldiers spawned on their marks ({} off them), the tank {:.0f} m "
                "along the road, {} shells, {} rockets and grenades; the soldiers back to their own play, the tank back "
                "to its park", assault.cue, assault.placed, assault.misplaced, assault.tank_s, assault.shells,
                assault.heavies);
    return;
  }
  if (now - assault.written_at >= std::chrono::milliseconds(100)) {
    assault.written_at = now;
    if (FILE* f = std::fopen((dir + "/actors.tmp").c_str(), "w")) {
      std::fprintf(f, "t %.2f\n", t);
      if (assault.tank_seen)
        std::fprintf(f, "tank %.2f %.2f %.2f\n", assault.tank_pos[0], assault.tank_pos[1], assault.tank_pos[2]);
      for (size_t k = 0; k < bs::kSquadSize; ++k)
        if (assault.placed_soldier[k])
          std::fprintf(f, "us %zu %.2f %.2f %.2f\n", k, assault.squad_pos[k][0], assault.squad_pos[k][1],
                       assault.squad_pos[k][2]);
      for (size_t k = 0; k < bs::kDefenderCount; ++k)
        if (assault.placed_soldier[bs::kSquadSize + k])
          std::fprintf(f, "jp %zu %.2f %.2f %.2f\n", k, assault.def_pos[k][0], assault.def_pos[k][1], assault.def_pos[k][2]);
      std::fclose(f);
      std::error_code ec;
      std::filesystem::rename(dir + "/actors.tmp", dir + "/actors.txt", ec);
    }
  }
}

// The tank along the road to `target` metres at up to `speed` m/s (the scripted run: `pace`, the plan's place to keep
// up with), the road 9 m ahead its steer; there, turned to face down the road. On the spot when the way it must go is
// more than 0.8 rad off its heading (with a little throttle if it does not turn with none).
void RoadDrive(const float at[3], float hdg, float s, float target, float speed, const float* pace, Clock::time_point now,
               float analog[8]) {
  const float way = target >= s ? 1.0f : -1.0f;
  const float left = std::fabs(target - s);
  float p[3], tangent[2], look[3];
  bs::RoadAt(std::clamp(s, 0.0f, bs::RoadLength()), 0, p, tangent);
  const float road_yaw = std::atan2(-tangent[0], tangent[1]);
  auto pivot = [&](float err) {
    if (assault.pivot_since == Clock::time_point{}) assault.pivot_since = now, assault.pivot_from = hdg;
    else if (!assault.pivot_throttle && now - assault.pivot_since > std::chrono::milliseconds(1500) &&
             std::fabs(WrapAngle(hdg - assault.pivot_from)) < 0.05f) {
      assault.pivot_throttle = true;
      REXLOG_INFO("BF benchmark assault: the Sherman does not turn on the spot with no throttle: turns with some");
    }
    analog[0] = assault.pivot_throttle ? 0.3f : 0.0f;
    analog[4] = err > 0 ? 1.0f : -1.0f;
  };
  // There: turning to face down the road, then still. A full steer with no throttle swings the Sherman round in a
  // short arc, gathering speed (130 degrees in 4 s, 3 m/s, run v4g): it turns until it faces down the road, whatever
  // its speed (braking whenever it passed 1 m/s, the turn crawled, v4i), and stays there while it turns unless the
  // arc takes it 10 m off it (with only 1.5 m it went back to driving to it, turning the other way, and never
  // settled, v4e). Its park is on the valley's flat floor; backing up the road instead of turning, it went at
  // 0.8 m/s and stuck (v4h).
  if (left < 1.5f || (assault.holding && left < 10.0f)) {
    assault.holding = true;
    const float err = WrapAngle(road_yaw - hdg);
    if (std::fabs(err) > 0.12f) pivot(err);
    else analog[0] = assault.tank_v > 0.6f ? -0.4f : 0.0f, assault.pivot_since = {};
    return;
  }
  assault.holding = false;
  bs::RoadAt(s + way * 9.0f, 0, look);
  const float err = WrapAngle(YawTo(at, look) - hdg);
  if (std::fabs(err) > 0.8f) {
    pivot(err);
    return;
  }
  assault.pivot_since = {};
  float want_v = std::min(speed, left * 0.6f + 0.6f);
  if (pace) want_v = std::clamp(speed + (*pace - s) * 0.5f, 0.0f, std::min(speed * 1.6f, left * 0.6f + 0.6f));
  analog[0] = std::clamp(0.3f + (want_v - assault.tank_v) * 0.2f, 0.1f, 1.0f);
  analog[4] = std::clamp(err * 1.6f, -1.0f, 1.0f);
}

// The Sherman's tick (its driver's): the scripted run while the assault plays (to the plan's place, its gun at the next
// of its marks, a shell at each mark's time); else to its park, facing down the road, and still.
void AssaultTank(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t vehicle, Clock::time_point now, double dt) {
  float analog[8] = {};
  float at[3], hdg = 0;
  if (!Position(ctx, base, vehicle, at) || !Heading(ctx, base, vehicle, &hdg)) {
    VehicleDrive(ctx, base, bot, dt, analog);
    return;
  }
  std::copy(at, at + 3, assault.tank_pos);
  assault.tank_seen = true;
  if (assault.tank_last_at != Clock::time_point{}) {  // its speed from its moves, eased
    const double span = std::chrono::duration<double>(now - assault.tank_last_at).count();
    if (span > 0.05) {
      const float v = Dist2D(at, assault.tank_last) / float(span);
      assault.tank_v += (v - assault.tank_v) * std::min(1.0f, float(span) / 0.3f);
      std::copy(at, at + 3, assault.tank_last), assault.tank_last_at = now;
    }
  } else {
    std::copy(at, at + 3, assault.tank_last), assault.tank_last_at = now;
  }
  const float s = bs::RoadProject(at);
  assault.tank_s = s;
  const float t = assault.on ? AssaultT(now) : 0.0f;
  if (assault.on) {
    if (t >= bs::kTankGo) {
      const float plan = AssaultTankPlan(t);
      RoadDrive(at, hdg, s, bs::kTankStop, bs::kTankSpeed, &plan, now, analog);
    } else {
      analog[0] = 0;
    }
  } else {
    RoadDrive(at, hdg, s, bs::kTankStart, 8.0f, nullptr, now, analog);
    if (REXCVAR_GET(bf_bots_log_detail) && !assault.parked_told &&
        now - assault.tank_told_at >= std::chrono::seconds(1)) {  // its way to its park, once a second
      assault.tank_told_at = now;
      float p[3], tangent[2];
      bs::RoadAt(std::clamp(s, 0.0f, bs::RoadLength()), 0, p, tangent);
      REXLOG_INFO("BF benchmark assault: the Sherman to its park: {:.1f} m along the road, {:.1f} m off its middle, "
                  "{:.1f} m/s, {:.0f} degrees off down the road; throttle {:.2f} steer {:.2f}{}{}", s, Dist2D(at, p),
                  assault.tank_v, WrapAngle(std::atan2(-tangent[0], tangent[1]) - hdg) * 57.3f, analog[0], analog[4],
                  assault.holding ? ", there" : "", assault.pivot_since != Clock::time_point{} ? ", turning" : "");
    }
    float p[3], tangent[2];
    bs::RoadAt(std::clamp(s, 0.0f, bs::RoadLength()), 0, p, tangent);
    const float off_road = std::fabs(WrapAngle(std::atan2(-tangent[0], tangent[1]) - hdg));
    const bool parked = assault.holding && assault.tank_v < 0.5f && off_road < 0.15f;
    if (parked != assault.parked_told) {
      assault.parked_told = parked;
      if (parked)
        REXLOG_INFO("BF benchmark assault: the Sherman is at its park ({:.0f} {:.0f} {:.0f}), facing down the road",
                    at[0], at[1], at[2]);
    }
  }
  // The gun: the next mark not yet shot at (from 4 s before its time), else along the road.
  const float gun[3] = {at[0], at[1] + 2.5f, at[2]};
  const bs::Shot* next = nullptr;
  int next_i = -1;
  if (assault.on)
    for (int i = 0; i < int(std::size(bs::kTankShots)); ++i)
      if (!assault.shells_done.count(i) && t >= bs::kTankShots[i].t - 4.0f) {
        next = &bs::kTankShots[i], next_i = i;
        break;
      }
  if (next) {
    const float tp[3] = {next->at.x, next->at.y, next->at.z};
    bot.want_yaw = YawTo(gun, tp), bot.want_pitch = std::atan2(tp[1] - gun[1], std::max(Dist2D(gun, tp), 1.0f));
  } else {
    bot.want_yaw = hdg, bot.want_pitch = 0;
  }
  const float step = float(Tune().turn_rate * 0.6 * dt);
  bot.yaw = WrapAngle(bot.yaw + std::clamp(WrapAngle(bot.want_yaw - bot.yaw), -step, step));
  bot.pitch += std::clamp(bot.want_pitch - bot.pitch, -step, step);
  if (next && t >= next->t && (std::fabs(WrapAngle(bot.want_yaw - bot.yaw)) < 0.04f || t > next->t + 1.5f)) {
    analog[7] = 1.0f;
    assault.shells_done.insert(next_i), ++assault.shells;
    REXLOG_INFO("BF benchmark assault: {:.1f} s: the Sherman fires at {:.0f} {:.0f} {:.0f} from {:.0f} m along the road "
                "({:.1f} m/s)", t, next->at.x, next->at.y, next->at.z, s, assault.tank_v);
  }
  VehicleDrive(ctx, base, bot, dt, analog);
}

// The driver's vehicle tick: the assault's tank, all match. True: handled.
bool AssaultDriver(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t vehicle, Clock::time_point now, double dt) {
  if (bot.player != assault.driver || vehicle != assault.tank) return false;
  AssaultTank(ctx, base, bot, vehicle, now, dt);
  return true;
}

// A soldier actor's index (0..4 the squad, 5..9 the Japanese); -1 none.
int AssaultSlot(uint32_t player) {
  if (!assault.on || !player) return -1;
  for (size_t k = 0; k < bs::kSquadSize; ++k)
    if (assault.squad[k] == player) return int(k);
  for (size_t k = 0; k < bs::kDefenderCount; ++k)
    if (assault.defenders[k] == player) return int(bs::kSquadSize + k);
  return -1;
}

// A soldier actor's mark at the cue and its facing.
void AssaultMark(int slot, float p[3], float* yaw) {
  if (slot < int(bs::kSquadSize)) {
    // Behind the tank: its park, or where it is if it has not reached it yet (a cue soon after the round's start).
    const float tank_s = assault.tank_seen ? std::min(assault.tank_s, bs::kTankStart) : bs::kTankStart;
    float dir[2];
    bs::RoadAt(std::max(tank_s - bs::kSquad[slot].behind, 0.0f), bs::kSquad[slot].side, p, dir);
    *yaw = std::atan2(-dir[0], dir[1]);
  } else {
    const bs::P& m = bs::kDefenders[size_t(slot) - bs::kSquadSize].at;
    p[0] = m.x, p[1] = m.y, p[2] = m.z;
    float tp[3];
    bs::RoadAt(bs::kTankStop, 0, tp);
    *yaw = YawTo(p, tp);
  }
}

// A soldier actor waiting to spawn (the main loop, its soldier gone): spawned on its mark, with its part's class, at
// once. True: handled (spawned, or tried). The game's spawn (sub_8236B688) puts the soldier at the first free one of
// the spawn point's own spots (a queue at +184; +192 its first, +208 its end) or, with none, at the spawn point's
// transform (sub_822A7BB0): for the call the queue looks empty (its end at its first) and the transform holds the
// mark; both put back after it. (The spawn point's set-transform call, vtable +68, moved nothing it spawns at: run
// v4b.)
bool AssaultSpawn(PPCContext& ctx, uint8_t* base, Bot& bot, Clock::time_point now) {
  const int slot = AssaultSlot(bot.player);
  if (slot < 0 || assault.placed_soldier[slot] || assault.spawn_tries[slot] >= 5) return false;
  ++assault.spawn_tries[slot];
  const bool us = slot < int(bs::kSquadSize);
  const bs::Role role = us ? bs::kSquad[slot].role : bs::kDefenders[size_t(slot) - bs::kSquadSize].role;
  const bool grenades = us ? slot < 2 : slot == int(bs::kSquadSize);
  const int cls = AssaultClass(base, bot.team, role, grenades);
  if (cls >= 0) bot.kit_choice = cls;
  if (!ChooseKit(ctx, base, bot) || !Load32(base, bot.player + 500)) return true;
  const uint32_t point = SpawnFor(base, bot.team, bot.index);
  if (!point) return true;
  float mark[3], yaw = 0;
  AssaultMark(slot, mark, &yaw);
  const uint32_t xf = TransformAt(ctx, base, point);
  if (!xf || !Readable(point + 184, 40)) return true;
  uint32_t was[16];
  for (int i = 0; i < 16; ++i) was[i] = Load32(base, xf + 4 * i);
  const uint32_t queue_end = Load32(base, point + 208);
  const float c = std::cos(yaw), sn = std::sin(yaw);
  const float m[16] = {c, 0, sn, 0, 0, 1, 0, 0, -sn, 0, c, 0, mark[0], mark[1] + 0.1f, mark[2], 1};
  for (int i = 0; i < 16; ++i) StoreF(base, xf + 4 * i, m[i]);
  Store32(base, point + 208, Load32(base, point + 192));
  PPCContext call = ctx;
  call.r3.u64 = point, call.r4.u64 = bot.player, call.r5.u64 = 1, call.r6.u64 = 1, call.r7.u64 = 0;
  sub_8236B688(call, base);
  Store32(base, point + 208, queue_end);
  for (int i = 0; i < 16; ++i) Store32(base, xf + 4 * i, was[i]);
  const uint32_t spawned = Load32(base, bot.player + 288);
  float p[3] = {};
  if (spawned) Position(ctx, base, spawned, p);
  const float off = spawned ? Dist2D(p, mark) : -1.0f;
  REXLOG_INFO("BF benchmark assault: {} ({} {}, class {}) {}", bot.name, us ? "us" : "jp",
              us ? slot : slot - int(bs::kSquadSize), cls,
              spawned ? fmt::format("spawns {:.1f} m from its mark", off) : std::string("not spawned (refused)"));
  if (spawned) {
    assault.placed_soldier[slot] = spawned;
    ++(off < 3.0f ? assault.placed : assault.misplaced);
    bot.yaw = bot.want_yaw = yaw, bot.pitch = bot.want_pitch = 0;
    bot.weapon_slot = 0, bot.held_ok = false, bot.path.clear();
    bot.spawn_tries = 0;
  }
  (void)now;
  return true;
}

// A soldier's part: its place now (the squad: behind the tank, behind it once stopped, the riflemen up the road at
// kPush; the Japanese: their marks), walked to on the road's points, facing the fight; its gun in bursts, its rocket,
// rifle grenade or grenade at its times.
void AssaultSoldier(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t soldier, const float pos[3], int slot,
                    Clock::time_point now, double dt) {
  const float t = AssaultT(now);
  const bool us = slot < int(bs::kSquadSize);
  const int k = us ? slot : slot - int(bs::kSquadSize);
  const int idx = us ? k : 100 + k;
  float goal[3], face_at[3];
  if (us) {
    const bs::Squad& sq = bs::kSquad[k];
    const float tank_s = assault.tank_seen ? assault.tank_s : AssaultTankPlan(t);
    if (sq.push_s > 0 && t >= bs::kPush) bs::RoadAt(sq.push_s, sq.push_side, goal);
    else if (tank_s < bs::kTankStop - 1.0f) bs::RoadAt(std::max(tank_s - sq.behind, 0.0f), sq.side, goal);
    else bs::RoadAt(sq.stop_s, sq.stop_side, goal);
    const bs::P& d = bs::kDefenders[size_t(k) % bs::kDefenderCount].at;
    face_at[0] = d.x + 1.2f * std::sin(t * 0.7f + float(k)), face_at[1] = d.y + 1.0f, face_at[2] = d.z;
  } else {
    const bs::P& m = bs::kDefenders[size_t(k)].at;
    goal[0] = m.x, goal[1] = m.y, goal[2] = m.z;
    const float* target = assault.tank_seen ? assault.tank_pos : nullptr;
    if (t > 12.0f && assault.placed_soldier[size_t(k) % bs::kSquadSize]) target = assault.squad_pos[size_t(k) % bs::kSquadSize];
    if (target) face_at[0] = target[0] + 1.5f * std::sin(t * 0.6f + float(k)), face_at[1] = target[1] + 1.2f, face_at[2] = target[2];
    else bs::RoadAt(bs::kTankStop, 0, face_at), face_at[1] += 1.5f;
  }
  assault.safe.insert(soldier);
  float* mine = us ? assault.squad_pos[k] : assault.def_pos[k];
  std::copy(pos, pos + 3, mine);
  const float eye[3] = {pos[0], pos[1] + 1.6f, pos[2]};
  // Heavy weapons and grenades at their times.
  const KitWeapons& kw = WeaponsOf(base, Load32(base, bot.player + 500));
  const bs::Heavy* heavy = nullptr;
  int heavy_i = -1;
  for (int i = 0; i < int(std::size(bs::kHeavies)); ++i) {
    const bs::Heavy& h = bs::kHeavies[i];
    if (h.who == idx && !assault.heavies_done.count(i) && t >= h.t - 1.5f && t < h.t + 2.0f) {
      heavy = &h, heavy_i = i;
      break;
    }
  }
  float aim_at[3] = {face_at[0], face_at[1], face_at[2]};
  int want_slot = 0;
  float speed = 0;  // (m/s of the weapon's shot, for its arc; 0: a gun)
  if (heavy) {
    const bs::Role role = us ? bs::kSquad[k].role : bs::kDefenders[k].role;
    want_slot = heavy->grenade ? kw.thrown : role == bs::Role::kAntiTank ? kw.at : role == bs::Role::kRifleGrenade ? kw.gl : -1;
    speed = heavy->grenade ? 18.0f : role == bs::Role::kAntiTank ? 70.0f : 40.0f;
    if (heavy->target == 10 && assault.tank_seen)
      aim_at[0] = assault.tank_pos[0], aim_at[1] = assault.tank_pos[1] + 1.2f, aim_at[2] = assault.tank_pos[2];
    else if (heavy->target >= 0 && heavy->target < int(bs::kSquadSize))
      std::copy(assault.squad_pos[heavy->target], assault.squad_pos[heavy->target] + 3, aim_at), aim_at[1] += 0.3f;
    else
      aim_at[0] = heavy->at.x, aim_at[1] = heavy->at.y, aim_at[2] = heavy->at.z;
    if (want_slot < 0) {  // (its kit has none: its gun at the point instead, and the part done)
      assault.heavies_done.insert(heavy_i);
      heavy = nullptr, want_slot = 0;
    }
  }
  if (bot.weapon_slot != want_slot) bot.weapon_slot = want_slot, bot.held_ok = false;
  UpdateWeapon(base, bot, soldier, kw, now);
  const float d = Dist2D(eye, aim_at);
  const float arc = speed > 0 ? 0.5f * std::asin(std::min(1.0f, 9.81f * d / (speed * speed))) : 0.0f;
  bot.want_yaw = YawTo(eye, aim_at), bot.want_pitch = PitchTo(eye, aim_at) + arc;
  // Moving: toward its place on the road, facing the fight (forward and sideways from the angle between).
  const float to_goal = Dist2D(pos, goal);
  const bool aimed = std::fabs(WrapAngle(bot.want_yaw - bot.yaw)) < 0.06f && std::fabs(bot.want_pitch - bot.pitch) < 0.06f;
  bot.forward = bot.strafe = 0, bot.sprint = false, bot.ads = false, bot.enemy = 0, bot.fire_tol = 0, bot.fire = false;
  if (to_goal > 0.7f && !(heavy && t >= heavy->t - 0.5f)) {
    const float move = YawTo(pos, goal), rel = WrapAngle(move - bot.yaw);
    const float v = to_goal > 5.0f ? 1.0f : 0.75f;
    if (to_goal > 6.0f && std::fabs(rel) < 0.5f) bot.sprint = true;
    bot.forward = v * std::cos(rel), bot.strafe = v * std::sin(rel);
  }
  if (heavy) {
    // The trigger once, 0.4 s, when its time has come and the weapon is in hand and aimed (or 1.2 s late); the part
    // done when that is over.
    if (bot.heavy_fire_until != Clock::time_point{}) {
      bot.fire = now < bot.heavy_fire_until;
      if (!bot.fire) assault.heavies_done.insert(heavy_i), ++assault.heavies, bot.heavy_fire_until = {};
    } else if (t >= heavy->t && bot.held_ok && now >= bot.switch_done && (aimed || t > heavy->t + 1.2f)) {
      bot.fire = true;
      bot.heavy_fire_until = now + std::chrono::milliseconds(400);
      REXLOG_INFO("BF benchmark assault: {:.1f} s: {} {} at {:.0f} {:.0f} {:.0f}, {:.0f} m off", t, bot.name,
                  heavy->grenade ? "throws a grenade" : "fires its heavy weapon", aim_at[0], aim_at[1], aim_at[2], d);
    } else if (t > heavy->t + 1.9f) {
      REXLOG_INFO("BF benchmark assault: {:.1f} s: {} never had its {} in hand (slot {}, holds it: {})", t, bot.name,
                  heavy->grenade ? "grenade" : "heavy weapon", want_slot + 1, bot.held_ok);
      assault.heavies_done.insert(heavy_i);
    }
  } else if (!bot.sprint && bot.held_ok && aimed) {
    // Bursts: the squad from 4 s, the Japanese from 3 s, each on its own beat.
    const float start = us ? 4.0f : 3.0f;
    const float beat = std::fmod(t + float(idx % 7) * 0.37f, 1.7f);
    bot.fire = t >= start && beat < 0.55f;
  }
  Drive(ctx, base, bot, soldier, dt);
}

// A bot on foot in the benchmark's match: its assault part while one plays. True: handled (its tick done).
bool AssaultBot(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t soldier, const float pos[3], Clock::time_point now,
                double dt) {
  AssaultStep(ctx, base, now);
  const int slot = AssaultSlot(bot.player);
  if (slot < 0) return false;
  if (assault.placed_soldier[slot] != soldier) {
    // Not on its mark yet: its life ended once (it spawns there: AssaultSpawn); if that did not take, it plays its part
    // from where it is.
    if (!assault.killed[slot]) {
      assault.killed[slot] = true;
      bf1943::server_stats::ModeKill mode_kill;
      PPCContext call = ctx;
      call.r3.u64 = soldier;
      sub_82303A68(call, base);
      return true;
    }
    if (AssaultT(now) < 1.0f) return true;
    assault.placed_soldier[slot] = soldier, ++assault.misplaced;
    REXLOG_INFO("BF benchmark assault: {} plays its part from where it is ({:.0f} {:.0f} {:.0f})", bot.name, pos[0], pos[1],
                pos[2]);
  }
  AssaultSoldier(ctx, base, bot, soldier, pos, slot, now, dt);
  return true;
}

// One tick of a bot in the benchmark's match: the battle laid once, the bot's place for the hot spot, and a bot far
// from the battle sent to spawn at the front (once); true when it handled the bot (its life ended this tick).
// Otherwise the bot plays as in any match (Think, its flag the battle's).
bool StagedBot(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t soldier, const float pos[3], Clock::time_point now,
               double dt) {
  (void)dt;
  if (!StagingOn()) return false;
  if (!staging.set) {
    if (staging.first_try == Clock::time_point{}) staging.first_try = now;
    if (now - staging.first_try < std::chrono::seconds(2)) return false;  // the spawn points' teams settle first
    if (LayBattle(ctx, base, soldier)) return false;
    if (now - staging.first_try < std::chrono::seconds(8)) return false;
    // No flag: each side's first bot on foot, by the bots' order: the stage between them.
    static float first[2][3];
    static bool have[2] = {false, false};
    static Clock::time_point seen_at{};
    if (now - seen_at > std::chrono::seconds(2)) have[0] = have[1] = false, seen_at = now;
    const int side = bot.team == 2 ? 1 : 0;
    if (!have[side]) std::copy(pos, pos + 3, first[side]), have[side] = true;
    if (have[0] && have[1]) LayStage(ctx, base, soldier, first[0], first[1]);
    return false;
  }
  if (AssaultBot(ctx, base, bot, soldier, pos, now, dt)) return true;  // the scripted assault (above)
  BattleHotSpot(ctx, base, bot, soldier, pos, now);
  // On foot more than 150 m from the battle with a front spawn point 60 m nearer it: its life ended once, to spawn there.
  float spawn_d = 0;
  if (const float d = Dist2D(pos, staging.mark); d > 150.f && !staging.moved.count(bot.player) &&
      VehicleKey(base, bot.player).empty() && StagedSpawn(ctx, base, bot, bot.team, &spawn_d) && spawn_d + 60.f < d) {
    staging.moved.insert(bot.player);
    REXLOG_INFO("BF bots: {} is {:.0f} m from the benchmark's battle: it spawns again at the front", bot.name, d);
    bf1943::server_stats::ModeKill mode_kill;
    PPCContext call = ctx;
    call.r3.u64 = soldier;
    sub_82303A68(call, base);
    return true;
  }
  return false;
}

#if defined(BF_DEV_TOOLS)
// The perception scenarios (TekRantGaming, 29 Nov 2026: "Create repeatable tests for scenarios such as: a player
// standing behind a solid wall while bots are nearby; a player approaching a bot from behind; a player breaking line of
// sight and moving behind cover"). BF_BOT_SCENARIO=all (or a list: clear,wall,behind_walk,behind_run,break) on a
// developer build's server with BF_BOTS=2 and BF_BOT_SCENARIO_TEAM=1 (both bots on one side, spawned together): the
// first bot is the observer, held where it stands, thinking as any bot does; the second stands in for an enemy player
// (the observer alone takes it for one, Hostile). For each trial the place is found from the grid round the observer,
// on any map: a cell behind a solid wall (no ray of the game's from the observer's eyes reaches its head, chest or
// hips), one in clear sight, one behind the observer. The stand-in walks there unseen (the observer faces away and
// knows nothing until the trial starts), then the trial runs and one line says what the observer heard, saw, did and
// when ("BF bots scenario ...").
struct Scenario {
  std::vector<std::string> trials;
  size_t at = 0;
  int phase = 0;  // 0 waiting for both, 1 finding the place, 2 the stand-in walking there, 3 the trial, 4 done
  uint32_t observer = 0, puppet = 0;
  float A[3] = {}, B[3] = {}, B2[3] = {}, face[3] = {};
  std::vector<std::array<float, 3>> path;
  Clock::time_point phase_at{}, start_at{}, lost_at{};
  double t_heard = -1, t_turned = -1, t_spotted = -1, t_fired = -1;
  int samples = 0, shots = 0, shots_blind = 0, shots_after_lost = 0, tries = 0, retries = 0;
  float max_aw = 0, start_off = 0, start_dist = 0;
  bool seen_ever = false, b2_reached = false;
  Clock::time_point sample_at{};
} scn;
bool ScenarioOn() {
  static const bool on = [] {
    const char* v = std::getenv("BF_BOT_SCENARIO");
    if (!v || !*v) return false;
    std::string list = v;
    if (list == "all") list = "clear,wall,behind_walk,behind_run,break,wall,clear";
    for (size_t p = 0; p < list.size();) {
      const size_t c = std::min(list.find(',', p), list.size());
      if (c > p) scn.trials.push_back(list.substr(p, c - p));
      p = c + 1;
    }
    REXLOG_INFO("BF bots scenario: {} trials ({})", scn.trials.size(), list);
    return true;
  }();
  return on;
}
// Line of sight from the observer's eyes to a soldier standing at `at` (SightOf's rays, a generous budget).
int ScnSight(PPCContext& ctx, uint8_t* base, uint32_t soldier, const float eye[3], const float at[3]) {
  Actor a;
  std::copy(at, at + 3, a.pos);
  const double keep = g_sight_ms_left;
  g_sight_ms_left = 5.0;
  const int r = SightOf(ctx, base, soldier, eye, a);
  g_sight_ms_left = keep;
  return r;
}
// A path for the stand-in (FindPath with a lent budget); empty if not reached.
std::vector<std::array<float, 3>> ScnPath(PPCContext& ctx, uint8_t* base, uint32_t soldier, const float from[3],
                                           const float to[3]) {
  const int keep_rays = nav.rays_left;
  const auto keep_deadline = nav.ray_deadline;
  const double keep_ms = g_path_ray_ms_left;
  nav.rays_left = 4000, nav.ray_deadline = Clock::now() + std::chrono::milliseconds(8), g_path_ray_ms_left = 8.0;
  bool complete = false, starved = false;
  auto p = FindPath(ctx, base, soldier, from, to, &complete, &starved, 0, nullptr);
  nav.rays_left = keep_rays, nav.ray_deadline = keep_deadline, g_path_ray_ms_left = keep_ms;
  if (!complete) p.clear();
  return p;
}
// The scenario's walk along scn.path (no sprint while it walks to its place: a sprinting soldier turning at 3 rad/s
// circles a point 1.2 m off instead of reaching it; it skips ahead along straight lines of the grid, as Think does).
void ScnWalk(PPCContext& ctx, uint8_t* base, Bot& b, uint32_t soldier, const float pos[3], bool sprint, double dt) {
  while (!scn.path.empty() && Dist2D(pos, scn.path.front().data()) < 1.5f) scn.path.erase(scn.path.begin());
  for (size_t k = std::min<size_t>(scn.path.size(), 8); k >= 2; --k)
    if (LineWalkable(pos, scn.path[k - 1].data())) {
      scn.path.erase(scn.path.begin(), scn.path.begin() + ptrdiff_t(k - 1));
      break;
    }
  b.fire = false, b.fire_tol = 0, b.strafe = 0, b.ads = false;
  if (scn.path.empty()) {
    b.forward = 0, b.sprint = false;
  } else {
    b.want_yaw = YawTo(pos, scn.path.front().data()), b.want_pitch = 0;
    b.forward = 1.0f, b.sprint = sprint;
  }
  Drive(ctx, base, b, soldier, dt);
}
const char* ScnTime(double t, char* buf) {
  if (t < 0) return "never";
  std::snprintf(buf, 16, "%.2f s", t);
  return buf;
}
void ScnReport(const char* why) {
  const std::string& kind = scn.trials[scn.at];
  char b1[16], b2[16], b3[16], b4[16];
  REXLOG_INFO("BF bots scenario {} ({}): the stand-in {:.0f} m from the observer, {:.0f} degrees off its facing at the start; "
              "heard {}, turned to it {}, spotted {}, first shot {}; {} shot samples, {} with no line of sight{}; awareness "
              "at most {:.2f}",
              kind, why, scn.start_dist, scn.start_off * 180 / kPi, ScnTime(scn.t_heard, b1),
              ScnTime(scn.t_turned, b2), ScnTime(scn.t_spotted, b3), ScnTime(scn.t_fired, b4), scn.shots, scn.shots_blind,
              kind == "break" ? fmt::format(", {} after it went behind cover", scn.shots_after_lost) : std::string(),
              scn.max_aw);
}
// The tank trials (TekRantGaming, 29 Nov 2026: "A tank approaching bots with different classes. Anti vehicle bots
// engaging tanks using rockets or C4"): "tank_still" (the tank stands) and "tank_move" (it drives slowly at the
// observer). The stand-in bot takes the driver's seat of the nearest free tank (the server's own seating); the observer
// (its kit from BF_BOT_SCENARIO_KIT: 0 Support with the anti-tank weapon, 1 Assault with rifle grenades, 2 Specialist
// with explosive packs; BF_BOT_SCENARIO_NOEQUIP=1 takes its equipment away) is walked, seeing nothing, to a place 50 to
// 80 m from the tank in clear sight of it, faces it, and then thinks and moves as any bot. One line says what it chose,
// fired and did to the tank's health.
struct ScnTankState {
  uint32_t tank = 0;
  float h0 = -1, h_min = 2, closest = 1e9f;
  int at_before = 0, shots = 0;
  bool packed = false, set_off = false;
  std::string plans, weapons;
  uint8_t last_plan = 255;
  int last_slot = -1;
} scn_tank;
bool ScnTankKind(const std::string& k) { return k.rfind("tank", 0) == 0; }
// The stand-in in its tank, each tick: still, or slowly at the observer (stopping 25 m short).
void ScnTankDrive(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t vehicle, Clock::time_point now, double dt) {
  float analog[8] = {};
  bot.fire = false;
  if (scn.phase == 3 && scn.trials[scn.at] == "tank_move") {
    float at[3], hdg = 0;
    if (Position(ctx, base, vehicle, at) && Heading(ctx, base, vehicle, &hdg) && Dist2D(at, scn.A) > 25.0f) {
      analog[0] = 0.45f;
      analog[4] = std::clamp(WrapAngle(YawTo(at, scn.A) - hdg) * 1.5f, -1.0f, 1.0f);
    }
  }
  VehicleDrive(ctx, base, bot, dt, analog);
  (void)now;
}
void ScnTankReport(const char* why, PPCContext& ctx, uint8_t* base) {
  (void)ctx;
  const float h = VehicleHealth(base, scn_tank.tank);
  char b1[16], b2[16];
  REXLOG_INFO("BF bots scenario {} ({}): kit {}{}; spotted the tank {}, first shot {}; plans:{}; weapons:{}; {} heavy "
              "shots{}; came within {:.0f} m of it; the tank's health {:.0f}% -> {:.0f}% (least {:.0f}%)",
              scn.trials[scn.at], why, std::getenv("BF_BOT_SCENARIO_KIT") ? std::getenv("BF_BOT_SCENARIO_KIT") : "its own",
              std::getenv("BF_BOT_SCENARIO_NOEQUIP") ? " with no equipment left" : "", ScnTime(scn.t_spotted, b1),
              ScnTime(scn.t_fired, b2), scn_tank.plans.empty() ? " none" : scn_tank.plans,
              scn_tank.weapons.empty() ? " none" : scn_tank.weapons, scn_tank.shots,
              scn_tank.packed ? (scn_tank.set_off ? ", a pack thrown and set off" : ", a pack thrown") : "",
              scn_tank.closest, scn_tank.h0 * 100, h * 100, std::min(scn_tank.h_min, std::max(h, 0.0f)) * 100);
}
// The tank trial's machine, in the observer's tick and the stand-in's on-foot tick (ScenarioBot's caller).
bool ScnTankBot(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t soldier, const float pos[3],
                const std::vector<uint32_t>& listed, Clock::time_point now, double dt, Bot& obs, Bot& pup) {
  const bool is_obs = &bot == &obs;
  const uint32_t os = Load32(base, obs.player + 288), ps = Load32(base, pup.player + 288);
  const uint32_t pctl = Load32(base, pup.player + 312);
  const bool pup_in_tank = ps && pctl && pctl != ps && pctl == scn_tank.tank;
  float op[3];
  if (!os || Load32(base, obs.player + 312) != os || !CachedPosition(ctx, base, os, op) || !ps) {
    if (scn.phase == 3) ScnTankReport("interrupted: one of them died", ctx, base), ++scn.at;
    if (scn.at >= scn.trials.size()) scn.phase = 4;
    else scn.phase = 0, g_scn_observer = g_scn_puppet = 0, scn_tank = ScnTankState{};
    bot.forward = bot.strafe = 0, bot.fire = false;
    Drive(ctx, base, bot, soldier, dt);
    return true;
  }
  if (!is_obs) {  // the stand-in on foot: into the nearest free tank
    if (scn.phase == 0 && now - bot.life_at > std::chrono::seconds(3)) {
      std::vector<uint32_t> vs;
      {
        std::lock_guard lock(g.mutex);
        vs.assign(g.vehicles.begin(), g.vehicles.end());
      }
      float me[3];
      CachedPosition(ctx, base, ps, me);
      uint32_t best = 0;
      float best_d = 400.0f;
      for (uint32_t v : vs) {
        float vp[3];
        if (!IsTank(VehicleName(base, v)) || SeatPlayer(base, v, 0) || !CachedPosition(ctx, base, v, vp)) continue;
        if (const float hp = VehicleHealth(base, v); hp >= 0 && hp < 0.9f) continue;
        if (Dist2D(vp, me) < best_d) best_d = Dist2D(vp, me), best = v;
      }
      if (best) {
        PPCContext call = ctx;
        call.r3.u64 = pup.player, call.r4.u64 = best, call.r5.u64 = 0;
        sub_82398B98(call, base);
        const bool seated = Load32(base, pup.player + 312) == best;
        REXLOG_INFO("BF bots scenario {}: the stand-in takes the {} {:.0f} m off: {}", scn.trials[scn.at],
                    VehicleName(base, best), best_d, seated ? "seated" : "refused");
        if (seated) scn_tank = ScnTankState{}, scn_tank.tank = best, scn.phase = 1, scn.tries = 0, scn.phase_at = now;
      }
    }
    bot.forward = bot.strafe = 0, bot.fire = false;
    Drive(ctx, base, bot, soldier, dt);
    return true;
  }
  // The observer: stands until the stand-in is in its tank (phase 0).
  const std::string kind = scn.trials[scn.at];
  if (scn.phase == 0) {
    bot.forward = bot.strafe = 0, bot.fire = false;
    Drive(ctx, base, bot, soldier, dt);
    return true;
  }
  float tp[3];
  if (scn.phase >= 1 && (!pup_in_tank || !CachedPosition(ctx, base, scn_tank.tank, tp))) {
    if (scn.phase == 3) ScnTankReport("the tank is gone or left", ctx, base), ++scn.at;
    scn.phase = scn.at >= scn.trials.size() ? 4 : 0, g_scn_observer = g_scn_puppet = 0;
    bot.forward = bot.strafe = 0, bot.fire = false;
    Drive(ctx, base, bot, soldier, dt);
    return true;
  }
  if (scn.phase == 1) {
    // A place 50 to 80 m from the tank in clear sight of its hull, and a way there.
    bool found = false;
    for (int k = 0; k < 30 && !found && scn.tries < 600; ++k, ++scn.tries) {
      const float a = Rand01() * 2 * kPi, r = 50.0f + Rand01() * 30.0f;
      const float x = tp[0] - std::sin(a) * r, z = tp[2] + std::cos(a) * r;
      const auto it = nav.cells.find(CellKey(CellOf(x), CellOf(z)));
      if (it == nav.cells.end() || it->second.state != 1 || SwimCell(it->second)) continue;
      const float b[3] = {CellCenter(CellOf(x)), it->second.y, CellCenter(CellOf(z))};
      const float b_eye[3] = {b[0], b[1] + 1.6f, b[2]};
      Actor ta;
      std::copy(tp, tp + 3, ta.pos), ta.vehicle = scn_tank.tank;
      const double keep = g_sight_ms_left;
      g_sight_ms_left = 5.0;
      const int sight = SightOf(ctx, base, os, b_eye, ta);
      g_sight_ms_left = keep;
      if (sight != 2) continue;
      scn.path = ScnPath(ctx, base, os, op, b);
      if (scn.path.empty()) continue;
      std::copy(b, b + 3, scn.B), found = true;
    }
    if (found) {
      scn.phase = 2, scn.phase_at = now;
      REXLOG_INFO("BF bots scenario {}: the observer goes to {:.0f} {:.0f} {:.0f}, {:.0f} m from the tank", kind, scn.B[0],
                  scn.B[1], scn.B[2], Dist2D(scn.B, tp));
    } else if (scn.tries >= 600) {
      REXLOG_INFO("BF bots scenario {}: no place in sight of the tank found", kind);
      scn.phase = ++scn.at >= scn.trials.size() ? 4 : 0;
    }
    bot.forward = bot.strafe = 0;
    Drive(ctx, base, bot, soldier, dt);
    return true;
  }
  if (scn.phase == 2) {
    bot.contacts.clear(), bot.target = 0, bot.enemy = 0;
    ScnWalk(ctx, base, bot, soldier, op, false, dt);
    // Clear sight of the tank 25 to 80 m off ends the walk early; a walk that ends without it finds a place again
    // (4 times at most): the trial needs the tank in sight to mean anything.
    int tank_sight = -1;
    if (now >= scn.sample_at) {
      scn.sample_at = now + std::chrono::milliseconds(250);
      Actor ta;
      std::copy(tp, tp + 3, ta.pos), ta.vehicle = scn_tank.tank;
      const float oe[3] = {op[0], op[1] + 1.6f, op[2]};
      const double keep = g_sight_ms_left;
      g_sight_ms_left = 5.0;
      tank_sight = SightOf(ctx, base, os, oe, ta);
      g_sight_ms_left = keep;
    }
    const float td = Dist2D(op, tp);
    const bool seen_ok = tank_sight == 2 && td >= 25.0f && td <= 80.0f;
    const bool walk_over = Dist2D(op, scn.B) < 1.5f || scn.path.empty() || now - scn.phase_at > std::chrono::seconds(60);
    if (walk_over && !seen_ok && tank_sight >= 0) {
      REXLOG_INFO("BF bots scenario {}: no clear sight of the tank after the walk ({:.0f} m): found again", kind, td);
      if (++scn.retries > 4) {
        REXLOG_INFO("BF bots scenario {}: given up", kind);
        scn.retries = 0;
        scn.phase = ++scn.at >= scn.trials.size() ? 4 : 0;
        pup.press_until = now + std::chrono::milliseconds(250);  // (out of the tank for the next trial)
      } else {
        scn.phase = 1, scn.tries = 0;
      }
      return true;
    }
    if (seen_ok) {
      scn.retries = 0;
      bot.contacts.clear(), bot.perceived_at = {};
      bot.look_until = now + std::chrono::hours(1);
      std::copy(tp, tp + 3, bot.look_at);
      bot.yaw = bot.want_yaw = YawTo(op, tp);
      if (std::getenv("BF_BOT_SCENARIO_NOEQUIP")) bot.heavy_left[0] = bot.heavy_left[1] = bot.heavy_left[2] = bot.heavy_left[3] = 0;
      g_scn_observer = scn.observer, g_scn_puppet = scn.puppet;
      std::copy(op, op + 3, scn.A);
      scn.phase = 3, scn.start_at = now;
      scn.t_spotted = scn.t_fired = -1;
      scn_tank.h0 = VehicleHealth(base, scn_tank.tank), scn_tank.h_min = 2;
      scn_tank.at_before = bot.heavy_left[0] + bot.heavy_left[1] + bot.heavy_left[2] + bot.heavy_left[3];
      scn_tank.closest = Dist2D(op, tp);
      const KitWeapons& kw = WeaponsOf(base, Load32(base, bot.player + 500));
      REXLOG_INFO("BF bots scenario {}: the trial starts, {:.0f} m from the tank (health {:.0f}%); the observer's kit:{}", kind,
                  Dist2D(op, tp), scn_tank.h0 * 100, kw.text);
    }
    return true;
  }
  // The trial: it thinks and moves as any bot; it holds where it is while it has no plan.
  const double t = std::chrono::duration<double>(now - scn.start_at).count();
  if (now >= bot.next_think) {
    bot.next_think = now + std::chrono::milliseconds(250);
    Think(ctx, base, bot, soldier, pos, listed, now);
  }
  if (!bot.plan_move && !bot.target) bot.forward = bot.strafe = 0, bot.sprint = false;
  Drive(ctx, base, bot, soldier, dt);
  if (const Bot::Contact* c = FindContact(bot, pup.player); c && c->spotted && scn.t_spotted < 0) scn.t_spotted = t;
  const int left = bot.heavy_left[0] + bot.heavy_left[1] + bot.heavy_left[2] + bot.heavy_left[3];
  if (left < scn_tank.at_before - scn_tank.shots) {
    ++scn_tank.shots;
    if (scn.t_fired < 0) scn.t_fired = t;
  }
  if (bot.pack_vehicle) scn_tank.packed = true;
  if (scn_tank.packed && !bot.pack_vehicle && bot.fire) scn_tank.set_off = true;
  if (bot.plan != scn_tank.last_plan) {
    scn_tank.last_plan = bot.plan;
    scn_tank.plans += fmt::format(" {}@{:.1f}", brain::PlanName(brain::Plan(bot.plan)), t);
  }
  if (bot.weapon_slot != scn_tank.last_slot) {
    scn_tank.last_slot = bot.weapon_slot;
    scn_tank.weapons += fmt::format(" slot {}@{:.1f}", bot.weapon_slot + 1, t);
  }
  scn_tank.closest = std::min(scn_tank.closest, Dist2D(op, tp));
  // Every 2 s: what the observer has of the tank (its sight by the perception's rays, the angle off its view, its
  // awareness), so a trial explains itself.
  if (now >= scn.sample_at) {
    scn.sample_at = now + std::chrono::seconds(2);
    Actor ta;
    std::copy(tp, tp + 3, ta.pos), ta.vehicle = scn_tank.tank;
    const float oe[3] = {op[0], op[1] + 1.6f, op[2]};
    const double keep = g_sight_ms_left;
    g_sight_ms_left = 5.0;
    const int sight = SightOf(ctx, base, os, oe, ta);
    g_sight_ms_left = keep;
    const Bot::Contact* c = FindContact(bot, pup.player);
    REXLOG_INFO("BF bots scenario {} at {:.0f} s: the tank {:.0f} m off, {:.0f} degrees off the observer's view, sight {}, "
                "awareness {:.2f}{}, plan {}, slot {}",
                kind, t, Dist2D(op, tp), std::fabs(WrapAngle(YawTo(op, tp) - bot.yaw)) * 180 / kPi, sight,
                c ? c->awareness : 0.0f, c && c->spotted ? " (spotted)" : "", brain::PlanName(brain::Plan(bot.plan)),
                bot.weapon_slot + 1);
  }
  const float h = VehicleHealth(base, scn_tank.tank);
  if (h >= 0) scn_tank.h_min = std::min(scn_tank.h_min, h);
  if (t > 45 || (h >= 0 && h < 0.01f)) {
    ScnTankReport(h >= 0 && h < 0.01f ? "the tank is destroyed" : "done", ctx, base);
    g_scn_observer = g_scn_puppet = 0;
    bot.look_until = {};
    scn.phase = ++scn.at >= scn.trials.size() ? 4 : 0;
    if (scn.phase == 4) REXLOG_INFO("BF bots scenario: all trials done");
    // The stand-in gets out for the next trial (the enter/exit button).
    pup.press_until = now + std::chrono::milliseconds(250);
  }
  return true;
}
// BF_BOT_SCENARIO_HUMAN=1: the stand-in is the test's own (scripted) human player instead of the second bot: the
// observer walks to its place relative to the player (behind a wall from it, in clear sight of it, or 14 m ahead of it
// with its back to it) and the player's own script does the rest (stands, then walks forward: "behind"); the player's
// game takes the first person pictures.
bool ScnHuman() {
  static const bool on = [] {
    const char* v = std::getenv("BF_BOT_SCENARIO_HUMAN");
    return v && *v == '1';
  }();
  return on;
}
// One tick of the scenario for a bot; true when it handled the bot (its Think and Drive done here).
bool ScenarioBot(PPCContext& ctx, uint8_t* base, Bot& bot, uint32_t soldier, const float pos[3],
                 const std::vector<uint32_t>& listed, Clock::time_point now, double dt) {
  const bool human = ScnHuman();
  // The observer: the first bot; the stand-in: the second bot, or the first human player.
  if (!g.bots.empty()) scn.observer = g.bots[0].player;
  if (!human && g.bots.size() >= 2) scn.puppet = g.bots[1].player;
  if (human) {
    scn.puppet = 0;
    for (uint32_t p : listed)
      if (!IsBot(p) && Readable(p, 0x220) && Load32(base, p + 288)) {
        scn.puppet = p;
        break;
      }
  }
  const bool is_obs = bot.player == scn.observer, is_pup = !human && bot.player == scn.puppet;
  if (!is_obs && !is_pup) {  // others stand
    bot.forward = bot.strafe = 0, bot.fire = false, bot.sprint = false;
    Drive(ctx, base, bot, soldier, dt);
    return true;
  }
  auto stand = [&]() {
    bot.forward = bot.strafe = 0, bot.fire = false, bot.sprint = false;
    Drive(ctx, base, bot, soldier, dt);
    return true;
  };
  if (scn.phase == 4 || scn.trials.empty() || !scn.puppet) return stand();
  Bot* obs = nullptr;
  Bot* pup = nullptr;
  for (Bot& b : g.bots) {
    if (b.player == scn.observer) obs = &b;
    if (!human && b.player == scn.puppet) pup = &b;
  }
  if (!obs || (!human && !pup)) return false;
  if (!human && ScnTankKind(scn.trials[scn.at])) return ScnTankBot(ctx, base, bot, soldier, pos, listed, now, dt, *obs, *pup);
  const uint32_t os = Load32(base, obs->player + 288), ps = Load32(base, scn.puppet + 288);
  float op[3], pp[3];
  const bool both = os && ps && Load32(base, obs->player + 312) == os && Load32(base, scn.puppet + 312) == ps &&
                    CachedPosition(ctx, base, os, op) && CachedPosition(ctx, base, ps, pp);
  if (!both) {
    if (scn.phase == 3 && (is_pup || is_obs)) {
      const double t = std::chrono::duration<double>(now - scn.start_at).count();
      ScnReport(!ps ? fmt::format("the stand-in died {:.1f} s into the trial", t).c_str()
                    : !os ? "the observer died" : "interrupted: one of them got in a vehicle");
      ++scn.at;
    }
    if (scn.at >= scn.trials.size()) scn.phase = 4;
    else if (scn.phase != 0) scn.phase = 0, g_scn_observer = g_scn_puppet = 0;
    return stand();
  }
  const std::string kind = scn.trials[scn.at];
  const float eye[3] = {op[0], op[1] + 1.6f, op[2]};
  // The machine runs in the stand-in's tick (bots) or the observer's (a human stand-in).
  const bool driver = human ? is_obs : is_pup;
  // In human mode the one who moves to the place is the observer; with two bots, the stand-in.
  const float* mover_pos = human ? op : pp;
  const uint32_t mover_soldier = human ? os : ps;
  // The observer when it is not the mover: held where it stands; before the trial it faces `face` and thinks nothing
  // (it must not see the stand-in walk there); in the trial it thinks as any bot (Think), and only its feet are held.
  auto observer_tick = [&]() {
    if (scn.phase == 3) {
      if (now >= bot.next_think) {
        bot.next_think = now + std::chrono::milliseconds(250);
        Think(ctx, base, bot, soldier, pos, listed, now);
      }
      bot.forward = bot.strafe = 0, bot.sprint = false;
    } else {
      bot.contacts.clear(), bot.target = 0, bot.enemy = 0, bot.fire = false;
      bot.want_yaw = YawTo(op, scn.face), bot.want_pitch = 0;
      bot.forward = bot.strafe = 0, bot.sprint = false;
    }
    Drive(ctx, base, bot, soldier, dt);
  };
  if (!driver) {
    observer_tick();
    return true;
  }
  if (scn.phase == 0) {
    const Clock::time_point pup_life = human ? obs->life_at : pup->life_at;
    if (now - pup_life > std::chrono::seconds(3) && now - obs->life_at > std::chrono::seconds(3))
      scn.phase = 1, scn.phase_at = now, scn.tries = 0;
    return stand();
  }
  if (scn.phase == 1) {
    // The fixed one's place, the other walks: two bots, the observer stays (A) and the stand-in finds B round it;
    // human, the player stays and the observer finds its place round the player.
    const float* fixed = human ? pp : op;
    std::copy(op, op + 3, scn.A);
    bool found = false;
    const bool wall = kind == "wall", clear = kind == "clear" || kind == "break" || kind.rfind("showheavy", 0) == 0;
    if (human && kind.rfind("behind", 0) == 0) {
      // 14 m ahead of the player along its facing, its back to the player.
      // BF_BOT_SCENARIO_HUMAN_WALKTO=<x,y,z>: the way the player's seeker will walk (BF_SEEK_POINT, the same point),
      // else the player's facing.
      const Actor* ha = ActorOf(scn.puppet);
      float hy = ha && ha->aim_known ? ha->aim_yaw : 0.0f;
      if (const char* w = std::getenv("BF_BOT_SCENARIO_HUMAN_WALKTO")) {
        float to[3];
        if (std::sscanf(w, "%f,%f,%f", &to[0], &to[1], &to[2]) == 3) hy = YawTo(pp, to);
      }
      const float x = pp[0] - std::sin(hy) * 14.0f, z = pp[2] + std::cos(hy) * 14.0f;
      const auto it = nav.cells.find(CellKey(CellOf(x), CellOf(z)));
      if (it != nav.cells.end() && it->second.state == 1) {
        const float b[3] = {CellCenter(CellOf(x)), it->second.y, CellCenter(CellOf(z))};
        // (the player walks straight ahead to the bot's back: nothing in the way)
        if (LineWalkable(pp, b)) scn.path = ScnPath(ctx, base, mover_soldier, mover_pos, b);
        else {
          scn.path.clear();
          REXLOG_INFO("BF bots scenario {}: no straight walk from the player to 14 m ahead of it", kind);
        }
        if (!scn.path.empty()) {
          std::copy(b, b + 3, scn.B);
          scn.face[0] = b[0] - std::sin(hy) * 20.0f, scn.face[1] = b[1], scn.face[2] = b[2] + std::cos(hy) * 20.0f;
          found = true;
        }
      }
      scn.tries = found ? 0 : 600;
    }
    for (int k = 0; k < 40 && !found && scn.tries < 600; ++k, ++scn.tries) {
      const float lo = wall ? 6.0f : kind.rfind("showheavy", 0) == 0 ? 9.0f : clear ? 18.0f : 16.0f;
      const float hi = wall ? (scn.tries < 300 ? 14.0f : 22.0f) : kind.rfind("showheavy", 0) == 0 ? 16.0f : clear ? 35.0f : 23.0f;
      float a = Rand01() * 2 * kPi;
      const float r = lo + Rand01() * (hi - lo);
      if (human && kind.rfind("showheavy", 0) == 0) {
        // (in front of the player, so its pictures have the bot in them: its facing within 15 degrees)
        const Actor* ha = ActorOf(scn.puppet);
        if (ha && ha->aim_known) a = ha->aim_yaw + (Rand01() - 0.5f) * 0.5f;
      }
      const float x = fixed[0] - std::sin(a) * r, z = fixed[2] + std::cos(a) * r;
      const auto it = nav.cells.find(CellKey(CellOf(x), CellOf(z)));
      if (it == nav.cells.end() || it->second.state != 1 || SwimCell(it->second) || std::fabs(it->second.y - fixed[1]) > 1.5f)
        continue;
      const float b[3] = {CellCenter(CellOf(x)), it->second.y, CellCenter(CellOf(z))};
      // Sight between the observer's eyes and the stand-in, whichever of them is at b.
      const float b_eye[3] = {b[0], b[1] + 1.6f, b[2]};
      const int sight = human ? ScnSight(ctx, base, os, b_eye, pp) : ScnSight(ctx, base, os, eye, b);
      if (wall && sight != 0) continue;
      if (clear && sight != 2) continue;
      if (!wall && !clear && !LineWalkable(b, op)) continue;  // behind: a straight walk to the observer's back
      if (kind == "break" && !human) {
        // A cell 3 to 8 m from B that the observer cannot see.
        bool got = false;
        for (int j = 0; j < 24 && !got; ++j) {
          const float a2 = Rand01() * 2 * kPi, r2 = 3.0f + Rand01() * 5.0f;
          const float x2 = b[0] - std::sin(a2) * r2, z2 = b[2] + std::cos(a2) * r2;
          const auto c2 = nav.cells.find(CellKey(CellOf(x2), CellOf(z2)));
          if (c2 == nav.cells.end() || c2->second.state != 1 || std::fabs(c2->second.y - b[1]) > 1.5f) continue;
          const float bb[3] = {CellCenter(CellOf(x2)), c2->second.y, CellCenter(CellOf(z2))};
          if (ScnSight(ctx, base, os, eye, bb) != 0) continue;
          if (ScnPath(ctx, base, ps, b, bb).empty()) continue;
          std::copy(bb, bb + 3, scn.B2), got = true;
        }
        if (!got) continue;
      }
      scn.path = ScnPath(ctx, base, mover_soldier, mover_pos, b);
      if (scn.path.empty()) continue;
      std::copy(b, b + 3, scn.B);
      found = true;
      if (human) std::copy(pp, pp + 3, scn.face);  // (the observer faces the player for the trial)
    }
    if (!found && scn.tries >= 600) {
      REXLOG_INFO("BF bots scenario {}: no place for it found round {:.0f} {:.0f} {:.0f}", kind, fixed[0], fixed[1], fixed[2]);
      if (++scn.at >= scn.trials.size()) scn.phase = 4;
      else scn.tries = 0;
    } else if (found) {
      if (!human) {
        // The observer faces away from the stand-in's walk; for the trial it then faces B (behind: away from it).
        const float away = YawTo(scn.B, op);
        scn.face[0] = op[0] - std::sin(away) * 20.0f, scn.face[1] = op[1], scn.face[2] = op[2] + std::cos(away) * 20.0f;
      }
      scn.phase = 2, scn.phase_at = now;
      REXLOG_INFO("BF bots scenario {}: the {} goes to {:.1f} {:.1f} {:.1f}, {:.0f} m from the {} ({} steps)", kind,
                  human ? "observer" : "stand-in", scn.B[0], scn.B[1], scn.B[2], Dist2D(fixed, scn.B),
                  human ? "player" : "observer", scn.path.size());
    }
    if (human) observer_tick();
    else stand();
    return true;
  }
  if (scn.phase == 2) {
    ScnWalk(ctx, base, bot, soldier, mover_pos, false, dt);
    // A wall: the grid's chosen cell is not always hidden once a soldier stands on it (its stored ground can lie under a
    // floor or a roof), so the walk stops wherever the two first lose sight of each other 6 to 25 m apart (looked at
    // every quarter second after 2 s of walking).
    bool hidden_here = false;
    if (kind == "wall" && now - scn.phase_at > std::chrono::seconds(2) && now >= scn.sample_at) {
      scn.sample_at = now + std::chrono::milliseconds(250);
      const float d = Dist2D(op, pp);
      const float oe[3] = {op[0], op[1] + 1.6f, op[2]};
      hidden_here = d >= 6.0f && d <= 25.0f && ScnSight(ctx, base, os, oe, pp) == 0;
    }
    if (hidden_here || Dist2D(mover_pos, scn.B) < 1.5f || scn.path.empty() || now - scn.phase_at > std::chrono::seconds(40)) {
      // The trial: the observer faces its way, knows nothing; it starts now.
      const bool behind = kind.rfind("behind", 0) == 0;
      // (toward where the stand-in is, not where it was sent: a walk can end short of it)
      if (!behind && !human) std::copy(pp, pp + 3, scn.face);
      if (!behind && human) std::copy(pp, pp + 3, scn.face);
      obs->contacts.clear(), obs->target = 0, obs->enemy = 0, obs->perceived_at = {};
      obs->look_until = now + std::chrono::hours(1);
      std::copy(scn.face, scn.face + 3, obs->look_at);
      obs->yaw = obs->want_yaw = YawTo(op, scn.face);
      // The place as it is now (the walk may have ended short of B): the trial counts only if it is what it should be,
      // else the place is found again (at most 3 times a trial).
      {
        const float oe[3] = {op[0], op[1] + 1.6f, op[2]};
        const int sight = ScnSight(ctx, base, os, oe, pp);
        const float off = std::fabs(WrapAngle(YawTo(op, pp) - YawTo(op, scn.face)));
        const bool ok = kind == "wall" ? sight == 0 : kind == "clear" || kind == "break" || kind.rfind("showheavy", 0) == 0 ? sight == 2
                                                                                                                : off > 2.1f;
        if (!ok) {
          REXLOG_INFO("BF bots scenario {}: the place is not right after the walk ({:.0f} m apart, sight {}, {:.0f} degrees "
                      "off): found again", kind, Dist2D(op, pp), sight, off * 180 / kPi);
          if (++scn.retries > 3) {
            REXLOG_INFO("BF bots scenario {}: given up", kind);
            scn.retries = 0;
            scn.phase = ++scn.at >= scn.trials.size() ? 4 : 1, scn.tries = 0;
          } else {
            scn.phase = 1, scn.tries = 0;
          }
          return true;
        }
        scn.retries = 0;
      }
      g_scn_observer = scn.observer, g_scn_puppet = scn.puppet;
      scn.phase = 3, scn.start_at = now, scn.lost_at = {};
      scn.t_heard = scn.t_turned = scn.t_spotted = scn.t_fired = -1;
      scn.samples = scn.shots = scn.shots_blind = scn.shots_after_lost = 0, scn.max_aw = 0, scn.seen_ever = false;
      scn.b2_reached = false;
      std::copy(op, op + 3, scn.A);
      scn.start_off = std::fabs(WrapAngle(YawTo(op, pp) - obs->yaw));
      scn.start_dist = Dist2D(op, pp);
      if (behind && !human) scn.path = {{op[0], op[1], op[2]}};  // straight at the observer
      if (kind == "break" || human) scn.path.clear();
      REXLOG_INFO("BF bots scenario {}: the trial starts ({:.0f} m apart)", kind, Dist2D(op, pp));
    }
    return true;
  }
  // phase 3: the trial.
  const double t = std::chrono::duration<double>(now - scn.start_at).count();
  const Bot::Contact* c = FindContact(*obs, scn.puppet);
  if (c) {
    scn.max_aw = std::max(scn.max_aw, c->awareness);
    if (scn.t_heard < 0 && c->heard_at >= scn.start_at) scn.t_heard = t;
    if (scn.t_spotted < 0 && c->spotted) scn.t_spotted = t;
  }
  if (scn.t_turned < 0 && std::fabs(WrapAngle(YawTo(op, pp) - obs->yaw)) < 0.5f && t > 0.3) scn.t_turned = t;
  const bool firing = now - obs->fired_at < std::chrono::milliseconds(60);
  if (firing && now >= scn.sample_at) {
    scn.sample_at = now + std::chrono::milliseconds(250);
    ++scn.shots;
    if (scn.t_fired < 0) scn.t_fired = t;
    const int sight = ScnSight(ctx, base, os, eye, pp);
    if (sight == 0) ++scn.shots_blind;
    if (scn.b2_reached && sight == 0) ++scn.shots_after_lost;
  }
  // The stand-in's part (a human stand-in plays its own script).
  bool done = false;
  if (human && kind.rfind("showheavy", 0) == 0) {
    // BF_BOT_SCENARIO=showheavy (with BF_BOT_SCENARIO_HUMAN=1): the observer, in the player's clear sight 9 to 16 m off,
    // turns 60 degrees from the player and a little up, takes its kit's heavy weapon (the anti-tank weapon, else the
    // rifle grenade, else the explosive pack, else the grenade) at 1 s by SelectWeapon (or the pad's Y, concepts 9 and
    // 19, with BF_BOT_SCENARIO_SWAP=y) and pulls the trigger 0.3 s at 3, 7, 11 and 15 s: the player's pictures show what
    // is in its hands and whether a shot leaves it; the damage log (BF_BOT_DAMAGE_LOG) what it hits.
    if (&bot == obs) {
      const KitWeapons& kw = WeaponsOf(base, Load32(base, bot.player + 500));
      const int slot = kw.at >= 0 ? kw.at : kw.gl >= 0 ? kw.gl : kw.expack >= 0 ? kw.expack : kw.thrown;
      // BF_BOT_SCENARIO_SWAP=<concepts> (as "9+19", the pad's Y, or "18"): pressed 0.25 s before each shot (at 1, 5, 9
      // and 13 s) instead of SelectWeapon once: which weapon each press brings out.
      static const uint64_t swap_bits = [] {
        uint64_t b = 0;
        if (const char* v = std::getenv("BF_BOT_SCENARIO_SWAP"))
          for (const char* q = v; *q;) {
            char* end = nullptr;
            const long c = std::strtol(q, &end, 10);
            if (end == q) break;
            if (c >= 8 && c < 64) b |= 1ull << c;
            q = *end ? end + 1 : end;
          }
        return b;
      }();
      // (or by the trial's name: showheavy_y the pad's Y, showheavy_18 concept 18)
      const uint64_t trial_bits = kind == "showheavy_y" ? (1ull << 9 | 1ull << 19) : kind == "showheavy_18" ? 1ull << 18 : swap_bits;
      const bool swap_y = trial_bits != 0;
      const float side = YawTo(op, pp) + 1.57f;  // (side on to the player: the weapon in profile)
      bot.want_yaw = side, bot.want_pitch = 0.12f;
      bot.forward = bot.strafe = 0, bot.sprint = false, bot.ads = false, bot.fire_tol = 0;
      bot.test_bits = 0;
      if (swap_y) {
        if (std::fmod(t - 1.0, 4.0) < 0.25 && t >= 1.0 && t < 16.0) bot.test_bits = trial_bits;
      } else if (t >= 1.0 && t < 1.25 && slot >= 0) {
        bot.weapon_slot = slot, bot.held_ok = false;
      }
      if (!swap_y) UpdateWeapon(base, bot, soldier, kw, now);
      const double ft = t - 3.0;
      bot.fire = ft >= 0 && ft < 13.0 && std::fmod(ft, 4.0) < 0.3;
      static int told = -1;
      if (bot.fire && int(ft / 4.0) != told) {
        told = int(ft / 4.0);
        REXLOG_INFO("BF bots scenario showheavy: the observer pulls the trigger ({} slot {}, by {}) at {:.1f} s, {:.0f} m "
                    "from the player", "kit", slot + 1, swap_y ? "the swap concepts" : "SelectWeapon", t,
                    Dist2D(op, pp));
      }
      if (t < 1.0) told = -1;
      Drive(ctx, base, bot, soldier, dt);
    }
    done = t > 20;
  } else if (human) {
    observer_tick();
    if (kind.rfind("behind", 0) == 0) done = t > 90 || (scn.t_fired >= 0 && t - scn.t_fired > 3);
    else done = t > 20;
  } else {
    bot.fire = false, bot.fire_tol = 0;
    if (kind == "wall" || kind == "clear") {
      // Still 8 s, then side steps 6 s, then it fires at the observer 4 s (its gunfire: heard, and "fire coming its way").
      bot.want_yaw = YawTo(pp, eye), bot.want_pitch = PitchTo(pp, eye);
      bot.forward = 0, bot.sprint = false;
      bot.strafe = t >= 8 && t < 14 ? (int(t) % 2 ? 0.8f : -0.8f) : 0.0f;
      // (a real enemy stand-in fires only through the wall: its aim is perfect, it would kill the observer in the open)
      bot.fire = t >= 14 && t < 18 && std::fmod(t, 1.0) < 0.5 && (kind == "wall" || !std::getenv("BF_BOT_SCENARIO_ENEMY"));
      Drive(ctx, base, bot, soldier, dt);
      done = t > 20;
    } else if (kind.rfind("behind", 0) == 0) {
      // Straight at the observer's back, walking or running; stops 2 m short.
      if (Dist2D(pp, op) < 2.0f) scn.path.clear();
      ScnWalk(ctx, base, bot, soldier, pp, kind == "behind_run", dt);
      if (kind == "behind_walk") bot.forward = std::min(bot.forward, 0.6f);
      done = t > 16 || (scn.t_fired >= 0 && t - scn.t_fired > 2);
    } else if (kind == "break") {
      // In sight 7 s (spotted, shot at), then behind cover (B2), there 10 s.
      if (t >= 7 && !scn.b2_reached && scn.path.empty()) scn.path = ScnPath(ctx, base, ps, pp, scn.B2);
      if (t >= 7 && Dist2D(pp, scn.B2) < 1.3f) scn.b2_reached = true;
      if (t < 7) {
        bot.want_yaw = YawTo(pp, eye), bot.forward = 0, bot.strafe = 0;
        Drive(ctx, base, bot, soldier, dt);
      } else {
        ScnWalk(ctx, base, bot, soldier, pp, false, dt);
      }
      done = t > 19;
    }
  }
  if (done) {
    ScnReport("done");
    g_scn_observer = g_scn_puppet = 0;
    obs->look_until = {};
    if (++scn.at >= scn.trials.size()) {
      scn.phase = 4;
      REXLOG_INFO("BF bots scenario: all trials done");
    } else {
      scn.phase = 1, scn.tries = 0;
    }
  }
  return true;
}
#endif
}  // namespace

// The game's team pick (sub_82399AE8(player, team, find a squad, keep the cap)): a bot stays on its own side. The
// round's start re-picks every player's team (run bots_step0: two Japanese bots on the US carrier), and a bot's name
// and kit are its side's.
// A team's cap (sub_82375918, read only by the team pick): the level's TeamData says 12 (the game's own 24, 12 a
// side). On a bigger server (server sizes, docs/SERVER-SIZES.md) it is half the size and 2 more, so both sides fill
// (run sbstudy8: on a 32 player server six bots got no team, and the scoreboards listed 12 a side). The pick still
// puts each player on the side with fewer.
REX_EXTERN(__imp__sub_82375918);
REX_HOOK_RAW(sub_82375918) {
  __imp__sub_82375918(ctx, base);
  if (REXCVAR_GET(server)) {
    const int size = std::clamp(int(REXCVAR_GET(bf_gm_max_players)), 2, bf1943::kMaxServerSize);
    if (size > bf1943::kDefaultServerSize) {
      const uint32_t want = uint32_t((size + 1) / 2 + 2);
      if (ctx.r3.u32 < want) {
        static bool told = false;
        if (!told) {
          told = true;
          REXLOG_INFO("BF server size: a team's cap {} -> {}", ctx.r3.u32, want);
        }
        ctx.r3.u64 = want;
      }
    }
  }
}

REX_EXTERN(__imp__sub_82399AE8);
REX_HOOK_RAW(sub_82399AE8) {
  if (REXCVAR_GET(server)) {
    bool bot = false, leaving = false;
    for (const Bot& b : g.bots) {
      leaving = leaving || b.leaving;
      if (b.player != ctx.r3.u32) continue;
      bot = true;
      if (b.team && int(ctx.r4.s32) != b.team) ctx.r4.u64 = uint32_t(b.team);
    }
#if defined(BF_DEV_TOOLS)
    // The perception scenarios with the test's own player as the stand-in (BF_BOT_SCENARIO_HUMAN): it joins the
    // bots' side (BF_BOT_SCENARIO_TEAM), so they spawn together.
    if (!bot && std::getenv("BF_BOT_SCENARIO_HUMAN"))
      if (const char* st = std::getenv("BF_BOT_SCENARIO_TEAM"); st && (*st == '1' || *st == '2')) ctx.r4.u64 = uint32_t(*st - '0');
#endif
    // Backfill: a bot on its way out (it leaves at its next death) still holds its team's place; a human player's
    // pick then passes over the team's cap, so a joining player always gets a side (the game takes up to 64).
    if (!bot && leaving && ctx.r6.u32) {
      REXLOG_INFO("BF bots: a player's team pick passes over the team's cap while a bot is leaving");
      ctx.r6.u64 = 0;
    }
  }
  __imp__sub_82399AE8(ctx, base);
}

#if defined(BF_DEV_TOOLS)
// Developer check of vehicle damage (BF_BOT_DAMAGE_LOG=1): the vehicle's damage handler (sub_82316018: vehicle, hit
// info with the amount at +56, ...) calls the health zones' change (sub_822F2988 on the vehicle's +244) and is the
// only caller of it. Each call logs the vehicle, the amount and the health the bots read (VehicleHealth) before and
// after, so a tank trial shows whether a bot's rocket or pack reaches the tank at all.
// The bot named in a damage giver record (its soldier at +0x74, run dmg2_guad24; else its player or soldier anywhere
// in the record's first 0x80 bytes), "?" for none.
std::string DmgShooter(const uint8_t* base, uint32_t giver) {
  if (!Readable(giver, 0x80)) return "?";
  const auto same = [](uint32_t a, uint32_t b) { return a && (a & 0x1FFFFFFF) == (b & 0x1FFFFFFF); };
  // The game's own reading (the soldier handler's sub_82376510 = sub_822EFDE0): the giver's first word points at a
  // word that points 220 bytes into the shooting entity (its soldier, or the vehicle it fires from).
  const uint32_t g0 = Load32(base, giver);
  if (g0 && Readable(g0, 4)) {
    const uint32_t g1 = Load32(base, g0);
    if (g1 > 220) {
      const uint32_t ent = g1 - 220;
      for (const Bot& b : g.bots) {
        if (!Readable(b.player, 0x140)) continue;
        if (same(ent, b.player) || same(ent, Load32(base, b.player + 288))) return b.name;
        if (same(ent, Load32(base, b.player + 312))) return b.name + " (its vehicle)";
      }
    }
  }
  for (const Bot& b : g.bots) {
    const uint32_t so = Readable(b.player, 0x140) ? Load32(base, b.player + 288) : 0;
    if (so && same(Load32(base, giver + 0x74), so)) return b.name;
    for (uint32_t o = 0; o < 0x80; o += 4)
      if (same(Load32(base, giver + o), b.player) || (so && same(Load32(base, giver + o), so)))
        return fmt::format("{} (giver +{:X})", b.name, o);
  }
  return "?";
}
#endif
// The team of whoever gave a hit (1 the US, 2 Japan, 0 not known): the giver's first word points at a word that points
// 220 bytes into the shooting entity (DmgShooter), matched to a listed player's own entry, soldier (+288) or what it
// controls (+312: the vehicle a driver or gunner fires from).
uint32_t ShooterPlayer(const uint8_t* base, uint32_t giver);
int ShooterTeam(const uint8_t* base, uint32_t giver) {
  const uint32_t p = ShooterPlayer(base, giver);
  if (!p) return 0;
  const uint32_t t = Load32(base, p + 48);
  return t == 1 || t == 2 ? int(t) : 0;
}
// The listed player who gave a hit (0 not known).
uint32_t ShooterPlayer(const uint8_t* base, uint32_t giver) {
  if (!Readable(giver, 4)) return 0;
  const uint32_t g0 = Load32(base, giver);
  if (!g0 || !Readable(g0, 4)) return 0;
  const uint32_t g1 = Load32(base, g0);
  const uint32_t manager = Manager(base);
  if (g1 <= 220 || !manager) return 0;
  const uint32_t ent = (g1 - 220) & 0x1FFFFFFF;
  const auto same = [ent](uint32_t a) { return a && (a & 0x1FFFFFFF) == ent; };
  for (const uint32_t p : ListedPlayers(base, manager)) {
    if (!Readable(p, 0x140)) continue;
    if (same(p) || same(Load32(base, p + 288)) || same(Load32(base, p + 312))) return p;
  }
  return 0;
}
// The vehicle's damage handler (sub_82316018: vehicle, hit info with the amount at +56, giver; the only caller of the
// health zones' change). On a server with bots, a hit that takes health off notes when and by which side
// (vehicle_hits), for a doomed bot's holding on (BailCheck). BF_BOT_DAMAGE_LOG=1 (developer builds): each call logged
// with the amount and the health the bots read before and after (whether a bot's rocket or pack reaches a tank at all).
REX_EXTERN(__imp__sub_82316018);
#if defined(BF_DEV_TOOLS)
// Developer check of the boats' coming back (BF_DEV_LOSE_BOATS=seconds, on a server with bots): that long after the first
// boat was seen, the next hit on any vehicle also strikes every boat of the level, hard enough to end it. BoatsWatch
// says where each boat first lies and which way it looks, so a run shows whether a lost one is there again.
static bool lose_boats_now = false;
static void LoseBoats(const PPCContext& outer, uint8_t* base) {
  const uint32_t hit = outer.r4.u32;
  if (!lose_boats_now || !Readable(hit, 68)) return;
  lose_boats_now = false;
  std::vector<uint32_t> boats;
  {
    std::lock_guard lock(g.mutex);
    boats.assign(g.vehicles.begin(), g.vehicles.end());
  }
  const float amount = LoadF(base, hit + 56);
  int struck = 0;
  for (const uint32_t v : boats) {
    if (!IsBoat(base, v)) continue;
    PPCContext c = outer;
    c.r3.u64 = v;
    StoreF(base, hit + 56, 100000.0f);
    __imp__sub_82316018(c, base);
    ++struck;
  }
  StoreF(base, hit + 56, amount);
  REXLOG_INFO("BF boats: {} struck", struck);
}
static void BoatsWatch(PPCContext& ctx, uint8_t* base) {
  static const char* const after = std::getenv("BF_DEV_LOSE_BOATS");
  if (!after) return;
  static Clock::time_point next{}, first{};
  static bool struck = false;
  static std::map<uint32_t, Clock::time_point> said;  // a boat, and when it was made
  const auto now = Clock::now();
  if (now < next) return;
  next = now + std::chrono::milliseconds(250);
  std::map<uint32_t, Clock::time_point> all;
  {
    std::lock_guard lock(g.mutex);
    all = g.vehicle_born;
  }
  for (const auto& [v, born] : all) {
    if (!IsBoat(base, v)) continue;
    if (const auto it = said.find(v); it != said.end() && it->second == born) continue;
    float at[3], yaw;
    if (now - born < std::chrono::seconds(1) || !Position(ctx, base, v, at) || !Heading(ctx, base, v, &yaw)) continue;
    said[v] = born;
    if (first == Clock::time_point{}) first = now;
    REXLOG_INFO("BF boats: one lies at {:.1f} {:.1f} {:.1f} looking {:.2f} {:.2f}, made {:.1f} s after the first", at[0], at[1],
                at[2], -std::sin(yaw), std::cos(yaw), std::chrono::duration<double>(born - first).count());
  }
  if (!struck && first != Clock::time_point{} && now - first > std::chrono::seconds(std::atoi(after))) struck = lose_boats_now = true;
}
#endif
REX_HOOK_RAW(sub_82316018) {
  if (AssaultProtects(ctx.r3.u32)) return;  // the benchmark's assault: its tank takes no damage
  if (!REXCVAR_GET(server) || (g.bots.empty() && !bf1943::xmas_coral::BotsFly())) {
    __imp__sub_82316018(ctx, base);
    return;
  }
  const uint32_t vehicle = ctx.r3.u32, giver = ctx.r5.u32;
  const uint32_t shooter = ShooterPlayer(base, giver);
  const int team = shooter && (Load32(base, shooter + 48) == 1 || Load32(base, shooter + 48) == 2) ? int(Load32(base, shooter + 48)) : 0;
  const float before = VehicleHealth(base, vehicle);
#if defined(BF_DEV_TOOLS)
  static const bool on = std::getenv("BF_BOT_DAMAGE_LOG") != nullptr;
  const uint32_t hit = ctx.r4.u32;
  const std::string shooter_name = on ? DmgShooter(base, giver) : std::string();
  const bool hit_ok = Readable(hit, 68);
  const float amount = hit_ok ? LoadF(base, hit + 56) : -1.0f, other = hit_ok ? LoadF(base, hit + 64) : -1.0f;
#endif
#if defined(BF_DEV_TOOLS)
  LoseBoats(ctx, base);
#endif
  __imp__sub_82316018(ctx, base);
  const float after = VehicleHealth(base, vehicle);
  if (after >= 0.0f && after < before) {
    const uint32_t driver = SeatPlayer(base, vehicle, 0);
    const int side = driver && Readable(driver, 0x40) ? int(Load32(base, driver + 48)) : 0;
    if (!team) ++bail_stats.hits_unknown;
    else if (side && team == side) ++bail_stats.hits_own;
    else ++bail_stats.hits_enemy;
    const auto now = Clock::now();
    std::lock_guard lock(vehicle_hits_mutex);
    if (vehicle_hits.size() > 256)
      std::erase_if(vehicle_hits, [now](const auto& kv) {
        const auto& at = kv.second.at;
        return now - std::max({at[0], at[1], at[2]}) > std::chrono::seconds(60);
      });
    VehicleHit& vh = vehicle_hits[vehicle];
    vh.at[team] = now;
    if (driver && team && side && team != side) {
      if (driver_hits.size() > 256)
        std::erase_if(driver_hits, [now](const auto& kv) { return now - kv.second.at > std::chrono::seconds(60); });
      driver_hits[driver] = {now, shooter};
    }
    // Gone up, empty, after a bot bailed out of it: whether the other side had it (this hit or one in the last 15 s).
    if (after <= 0.0f)
      for (auto it = left_vehicles.begin(); it != left_vehicles.end(); ++it) {
        if (it->vehicle != vehicle || now - it->at > std::chrono::seconds(30)) continue;
        const int other = it->team == 1 ? 2 : it->team == 2 ? 1 : 0;
        const bool theirs = other && now - vh.at[other] < std::chrono::seconds(15);
        ++bail_stats.left_up[it->plane ? 1 : 0];
        if (theirs) ++bail_stats.left_up_enemy[it->plane ? 1 : 0];
        REXLOG_INFO("BF bots: {} went up empty {:.1f} s after a bot bailed out of it ({})", VehicleName(base, vehicle),
                    std::chrono::duration<double>(now - it->at).count(),
                    theirs ? "the other side's kill lost" : "no hit by the other side");
        left_vehicles.erase(it);
        break;
      }
  }
#if defined(BF_DEV_TOOLS)
  static int logged = 0;
  if (on && ++logged <= 400)
    REXLOG_INFO("BF bots dmg: vehicle {:08X} '{}' amount {:.1f} (+64 {:.1f}) health {:.3f} -> {:.3f}, by {} (team {})",
                vehicle, VehicleName(base, vehicle), amount, other, before, after, shooter_name, team);
#endif
}
// A soldier's damage handler: ServerSoldierEntity's (vtable 0x82013A40, run dmg3_guad24) slot 50 (+0xC8),
// sub_823194B0(soldier, hit record with the amount at +56, giver), the vehicle's sub_82316018 in the same slot. The
// benchmark's assault: its actors take no hit while it plays (AssaultProtects). Developer builds with
// BF_BOT_DAMAGE_LOG=1: each hit is logged with its victim and shooter, so a match's log gives the bots' hits on
// soldiers (their lethality).
REX_EXTERN(__imp__sub_823194B0);
REX_HOOK_RAW(sub_823194B0) {
  if (AssaultProtects(ctx.r3.u32)) return;
#if !defined(BF_DEV_TOOLS)
  __imp__sub_823194B0(ctx, base);
}
#else
  static const bool on = std::getenv("BF_BOT_DAMAGE_LOG") != nullptr;
  if (!on || !REXCVAR_GET(server)) {
    __imp__sub_823194B0(ctx, base);
    return;
  }
  const uint32_t soldier = ctx.r3.u32, hit = ctx.r4.u32, giver = ctx.r5.u32;
  const bool hit_ok = Readable(hit, 80);
  const float amount = hit_ok ? LoadF(base, hit + 56) : -1.0f;
  const int b72 = hit_ok ? base[hit + 72] : -1, b73 = hit_ok ? base[hit + 73] : -1, b75 = hit_ok ? base[hit + 75] : -1;
  const std::string by = DmgShooter(base, giver);
  // The distance shooter to victim (both in the tick's actors: a soldier, or a vehicle's seat).
  float dist = -1.0f;
  {
    const Actor* va = nullptr;
    for (const Actor& a : actors)
      if (a.soldier == soldier) va = &a;
    const uint32_t g0 = Readable(giver, 4) ? Load32(base, giver) : 0;
    const uint32_t g1 = g0 && Readable(g0, 4) ? Load32(base, g0) : 0;
    const uint32_t ent = g1 > 220 ? g1 - 220 : 0;
    if (va && ent)
      for (const Actor& a : actors)
        if (a.player == ent || a.soldier == ent || (a.vehicle && a.vehicle == ent)) {
          const float d[3] = {a.pos[0] - va->pos[0], a.pos[1] - va->pos[1], a.pos[2] - va->pos[2]};
          dist = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        }
  }
  __imp__sub_823194B0(ctx, base);
  std::string on_whom = fmt::format("{:08X}", soldier);
  for (const Bot& b : g.bots)
    if (Readable(b.player, 0x140) && Load32(base, b.player + 288) == soldier) on_whom = b.name;
  static int logged = 0;
  if (++logged <= 4000) {
    const uint32_t g0 = Readable(giver, 4) ? Load32(base, giver) : 0;
    const uint32_t g1 = g0 && Readable(g0, 4) ? Load32(base, g0) : 0;
    REXLOG_INFO("BF bots dmg: soldier {} hit {:.1f} by {} at {:.0f} m (record +72 {} +73 {} +75 {}; giver {:08X} -> {:08X} "
                "-> {:08X})", on_whom, amount, by, dist, b72, b73, b75, giver, g0, g1);
  }
}
#endif
#if defined(BF_DEV_TOOLS)
// And the hits on health components (sub_822EB198: health, damage record with the amount at +56, giver; the props'
// hits, bench_explode.cpp). Each is matched to a bot's soldier holding that component (a word equal to it in the
// soldier's first 0x800 bytes, any view) and to a bot named in the giver (its player, in the giver's first 0x80 bytes),
// with the offsets logged, so whether soldiers take their hits here, and whose they are, is read from the log.
REX_EXTERN(__imp__sub_822EB198);
REX_HOOK_RAW(sub_822EB198) {
  static const bool on = std::getenv("BF_BOT_DAMAGE_LOG") != nullptr;
  if (!on || !REXCVAR_GET(server)) {
    __imp__sub_822EB198(ctx, base);
    return;
  }
  const uint32_t health = ctx.r3.u32, record = ctx.r4.u32, giver = ctx.r5.u32;
  const float amount = Readable(record, 60) ? LoadF(base, record + 56) : -1.0f;
  const float before = Readable(health, 104) ? LoadF(base, health + 100) : -1.0f;
  __imp__sub_822EB198(ctx, base);
  const float after = Readable(health, 104) ? LoadF(base, health + 100) : -1.0f;
  const std::string by = DmgShooter(base, giver);
  static int logged = 0;
  if (by == "?" || ++logged > 1500) return;  // (a bot's hits only)
  const auto same = [](uint32_t a, uint32_t b) { return a && (a & 0x1FFFFFFF) == (b & 0x1FFFFFFF); };
  std::string victim = "?", shooter = "?";
  for (const Bot& b : g.bots) {
    const uint32_t so = Readable(b.player, 0x140) ? Load32(base, b.player + 288) : 0;
    if (so && Readable(so, 0x800))
      for (uint32_t o = 0; o < 0x800; o += 4)
        if (same(Load32(base, so + o), health)) {
          victim = fmt::format("{} (soldier +{:X})", b.name, o);
          break;
        }
  }
  shooter = by;
  REXLOG_INFO("BF bots dmg: health {:08X} amount {:.1f} {:.1f} -> {:.1f}, on {}, by {}", health, amount, before, after,
              victim, shooter);
}
#endif

// The round's start (sub_8238EB68): it spawns every listed player at one spawn point, skipping a player whose byte
// +516 is set. The bots are skipped for it (+516 set for the call, then as it was): they spawn at their own side's
// spawn points, as their deaths' respawns do.
REX_EXTERN(__imp__sub_8238EB68);
REX_HOOK_RAW(sub_8238EB68) {
  std::vector<std::pair<uint32_t, uint8_t>> kept;
  if (REXCVAR_GET(server))
    for (const Bot& b : g.bots)
      if (Readable(b.player, 0x210)) kept.push_back({b.player, base[b.player + 516]}), base[b.player + 516] = 1;
  __imp__sub_8238EB68(ctx, base);
  for (const auto& [p, v] : kept) base[p + 516] = v;
}

// The scoring's per-player records: the game context's scoring (+68), its records by player id (+8; the id at
// player+260, vtable +44). A connection's player gets one; a bot has none, and the death scoring
// sub_823F86F0(scoring, player, ...) wrote through the missing record (run bots_s1h: the server's crash when a bot
// died). It is skipped for a player without a record. TODO(bots): records of their own (scoreboard points).
REX_EXTERN(__imp__sub_823F86F0);
REX_HOOK_RAW(sub_823F86F0) {
  if (REXCVAR_GET(server)) {
    const uint32_t scoring = ctx.r3.u32, player = ctx.r4.u32;
    const uint32_t records = Readable(scoring, 16) ? Load32(base, scoring + 8) : 0;
    const uint32_t id = Readable(player, 0x110) ? Load32(base, player + 260) : 0xFFFFFFFFu;
    if (!records || id > 255 || !Readable(records + 4 * id, 4) || !Load32(base, records + 4 * id)) {
      if (IsBot(player)) return;
    }
  }
  __imp__sub_823F86F0(ctx, base);
}

REXCVAR_DECLARE(std::string, bf_editor_control);  // map_editor.cpp
// The idle kick's check (sub_8237F1F8(player, dt): a player whose input stays still too long is kicked): never a bot,
// and never anyone on the map editor's own server (bf_editor_control, map_editor.cpp): the editor has the input while
// it flies, so its soldier stands still and was kicked (TekRantGaming, 25 Nov 2026).
REX_EXTERN(__imp__sub_8237F1F8);
REX_HOOK_RAW(sub_8237F1F8) {
  if (REXCVAR_GET(server) && IsBot(ctx.r3.u32)) return;
  if (REXCVAR_GET(server) && !REXCVAR_GET(bf_editor_control).empty()) return;
#if defined(BF_DEV_TOOLS)
  // Tests (BF_DEV_NO_IDLE_KICK=1): a scripted test player watching through a test camera stays in the match.
  static const bool no_idle_kick = [] {
    const char* v = std::getenv("BF_DEV_NO_IDLE_KICK");
    return v && *v == '1';
  }();
  if (no_idle_kick && REXCVAR_GET(server)) return;
#endif
  __imp__sub_8237F1F8(ctx, base);
}

// Who gives a bot its soldier (the caller's return address: 8236B988 ours, 8238ED7C the round's start).
REX_EXTERN(__imp__sub_8238BF88);
REX_HOOK_RAW(sub_8238BF88) {
  if (REXCVAR_GET(server) && IsBot(ctx.r3.u32))
    REXLOG_INFO("BF bots: player {:08X} takes soldier {:08X} (lr {:08X})", ctx.r3.u32, ctx.r4.u32, uint32_t(ctx.lr));
  __imp__sub_8238BF88(ctx, base);
}

// Each ServerSoldierSpawnEntity as it is made (the level's loading).
REX_EXTERN(__imp__sub_82362A40);
// The vehicles as the server makes and ends them (g.vehicles).
REX_EXTERN(__imp__sub_8230A580);
REX_HOOK_RAW(sub_8230A580) {
  const uint32_t vehicle = ctx.r3.u32;
  __imp__sub_8230A580(ctx, base);
  if (REXCVAR_GET(server)) {
    std::lock_guard lock(g.mutex);
    g.vehicles.insert(vehicle);
    g.ended_vehicles.erase(vehicle);
    g.vehicle_born[vehicle] = Clock::now();
  }
}
REX_EXTERN(__imp__sub_822FF5B0);
REX_HOOK_RAW(sub_822FF5B0) {
  if (REXCVAR_GET(server)) {
    std::lock_guard lock(g.mutex);
    g.vehicles.erase(ctx.r3.u32);
    g.vehicle_born.erase(ctx.r3.u32);
    if (g.ended_vehicles.size() < 4096) g.ended_vehicles.insert(ctx.r3.u32);
  }
  __imp__sub_822FF5B0(ctx, base);
}

// A bot gives its seat to a real player (TekRantGaming, 23 Dec 2026: "when a bot has occupied a vehicle, there's no way
// for a real player to take over that vehicle"; a real player's seat is never taken, only a free one joined).
// The game has the rule itself, for the AI players EA took out: its seat check (sub_822F2080) and its seating
// (sub_82398B98) let a player with +532 clear have a seat whose player has it set, who first changes seat
// (sub_8238EE60) or, with none free, is put out (sub_82394D48). Our bots cannot carry +532 (it stops their movement,
// see the top of this file), so to the game they were players like any other and their seats were taken. Here a bot in
// the asked seat counts as an AI player for that check and that seating alone. Only for a player's own buttons (enter
// and change seat, read in the player's server tick sub_8239CEE8): a spawn into a vehicle (sub_82399318) still takes a
// free seat, and a bot never takes another bot's. The side is the game's own check: an enemy's vehicle stays shut.
namespace {
thread_local uint32_t seat_asker = 0;  // the real player whose buttons are being read
int SeatOf(PPCContext& ctx, uint8_t* base, uint32_t vehicle, uint32_t player) {
  const uint32_t n = SeatCount(ctx, base, vehicle);
  for (uint32_t i = 0; i < n; ++i)
    if (SeatPlayer(base, vehicle, i) == player) return int(i);
  return -1;
}
#if defined(BF_DEV_TOOLS)
// BF_BOT_SEATTEST=<seats>[,<seats that count as a real player's>] (tests, "01" or "012,0"): bots of the player's side
// get into those seats of the vehicle the player walks up to, once a vehicle.
struct SeatTest {
  std::string fill, held;
  std::set<uint32_t> done;
  std::unordered_set<uint32_t> as_human;  // bots that count as real players
  SeatTest() {
    const char* v = std::getenv("BF_BOT_SEATTEST");
    if (!v) return;
    fill = v;
    if (const size_t c = fill.find(','); c != std::string::npos) held = fill.substr(c + 1), fill.resize(c);
  }
} seat_test;
#endif
#if defined(BF_DEV_TOOLS)
// Once a second, while a player on foot is within 12 m of a vehicle it has not sat in: its seats filled as asked. And
// who sits where in the vehicles near players, as it changes.
void SeatTestTick(PPCContext& ctx, uint8_t* base, const std::vector<uint32_t>& listed, Clock::time_point now) {
  static Clock::time_point next{};
  static std::map<uint32_t, std::string> told;
  if (now < next) return;
  next = now + std::chrono::milliseconds(200);
  std::vector<uint32_t> vs;
  {
    std::lock_guard lock(g.mutex);
    vs.assign(g.vehicles.begin(), g.vehicles.end());
  }
  for (uint32_t p : listed) {
    if (IsBot(p) || !Readable(p, 0x220)) continue;
    const uint32_t so = Load32(base, p + 288), ctl = Load32(base, p + 312), side = Load32(base, p + 48);
    float me[3];
    if (!so || !CachedPosition(ctx, base, so, me)) continue;
    for (uint32_t v : vs) {
      float at[3];
      if (!CachedPosition(ctx, base, v, at) || Dist2D(at, me) > 12.0f) continue;
      if (ctl == v) seat_test.done.insert(v);
      // BF_BOT_SEATTEST_MATE=1: another real player of the side on foot, wherever it is, asks for this player's own seat
      // (never given) and then gets in as the enter button would: the game's pick of a seat, and its seating.
      static const bool mate_test = std::getenv("BF_BOT_SEATTEST_MATE") != nullptr;
      static std::set<uint32_t> mates;
      const int own = mate_test && ctl == v ? SeatOf(ctx, base, v, p) : -1;
      for (uint32_t m : listed) {
        if (own < 0 || m == p || IsBot(m) || !Readable(m, 0x220) || mates.count(m) || mates.count(p)) continue;
        const uint32_t ms = Load32(base, m + 288);
        if (!ms || Load32(base, m + 312) != ms || Load32(base, m + 48) != side) continue;
        mates.insert(m);
        seat_asker = m;
        PPCContext call = ctx;
        call.r3.u64 = m, call.r4.u64 = v, call.r5.u64 = uint32_t(own);
        sub_82398B98(call, base);
        const bool kept = SeatPlayer(base, v, uint32_t(own)) == p;
        call = ctx;
        call.r3.u64 = v, call.r4.u64 = m;
        sub_822EE5C0(call, base);
        const int pick = int(call.r3.s32);
        if (pick >= 0) {
          call = ctx;
          call.r3.u64 = m, call.r4.u64 = v, call.r5.u64 = uint32_t(pick);
          sub_82398B98(call, base);
        }
        seat_asker = 0;
        REXLOG_INFO("BF seat test: a second player asked for the first one's seat {}: the first {} it; the game's pick "
                    "for the second: seat {}", own, kept ? "keeps" : "LOST", pick);
      }
      if (ctl == so && !seat_test.done.count(v) && !EnemyAboard(base, v, side)) {
        const uint32_t n = SeatCount(ctx, base, v);
        for (const char c : seat_test.fill) {
          const uint32_t seat = uint32_t(c - '0');
          if (seat >= n) continue;
          for (Bot& b : g.bots) {
            if (SeatPlayer(base, v, seat)) break;
            if (Load32(base, b.player + 48) != side || !OnFoot(base, b)) continue;
            PPCContext call = ctx;
            call.r3.u64 = b.player, call.r4.u64 = v, call.r5.u64 = seat;
            sub_82398B98(call, base);
          }
          if (const uint32_t in = SeatPlayer(base, v, seat); in && seat_test.held.find(c) != std::string::npos)
            seat_test.as_human.insert(in);
        }
      }
      const uint32_t data = Load32(base, v + 20);
      const std::string text = fmt::format("{} seats, cap {},{}", SeatCount(ctx, base, v),
                                           Readable(data + 448, 4) ? int(Load32(base, data + 448)) : -2, SeatsText(ctx, base, v, 0));
      if (told[v] != text) {
        told[v] = text;
        REXLOG_INFO("BF seat test: {} {:08X}: {}", VehicleName(base, v), v, text);
      }
    }
  }
}
#endif
// The bot in that seat, when `player` may have it; else 0.
uint32_t BotToMove(const uint8_t* base, uint32_t player, uint32_t vehicle, uint32_t seat) {
  if (!player || player != seat_asker || !Readable(vehicle, 0x100)) return 0;
  const uint32_t entries = Load32(base, vehicle + 144), end = Load32(base, vehicle + 148);
  if (seat > 15 || !Readable(entries, 4) || entries + seat * 4 >= end) return 0;
  const uint32_t in = SeatPlayer(base, vehicle, seat);
  if (!in || in == player || !Readable(in, 0x220) || !IsBot(in)) return 0;
#if defined(BF_DEV_TOOLS)
  if (seat_test.as_human.count(in)) return 0;
#endif
  return in;
}
// While it lives, that bot is an AI player to the game.
struct AsAi {
  uint8_t* flag = nullptr;
  uint8_t before = 0;
  AsAi(uint8_t* base, uint32_t bot) {
    if (bot) flag = base + bot + 532, before = *flag, *flag = 1;
  }
  ~AsAi() {
    if (flag) *flag = before;
  }
  AsAi(const AsAi&) = delete;
  AsAi& operator=(const AsAi&) = delete;
};
}  // namespace
REX_EXTERN(__imp__sub_8239CEE8);
REX_HOOK_RAW(sub_8239CEE8) {
  const uint32_t p = ctx.r3.u32;
  const bool real = REXCVAR_GET(server) && !g.bots.empty() && REXCVAR_GET(bf_bots_give_seats) && Readable(p, 0x220) &&
                    !base[p + 532] && !IsBot(p);
  seat_asker = real ? p : 0;
  __imp__sub_8239CEE8(ctx, base);
  seat_asker = 0;
}
// May this player have that seat (vehicle, player, seat): free, not the enemy's, not burnt out.
REX_EXTERN(__imp__sub_822F2080);
REX_HOOK_RAW(sub_822F2080) {
  const AsAi ai(base, seat_asker ? BotToMove(base, ctx.r4.u32, ctx.r3.u32, ctx.r5.u32) : 0);
  __imp__sub_822F2080(ctx, base);
}
// The vehicle's own check, over the one above: its type may cap the players aboard (data +448, -1: no cap). A bot that
// makes way is no player more.
REX_EXTERN(__imp__sub_82305298);
REX_HOOK_RAW(sub_82305298) {
  const uint32_t bot = seat_asker ? BotToMove(base, ctx.r4.u32, ctx.r3.u32, ctx.r5.u32) : 0;
  const uint32_t data = bot ? Load32(base, ctx.r3.u32 + 20) : 0;
  const bool capped = data && Readable(data + 448, 4) && Load32(base, data + 448) != 0xFFFFFFFFu;
  const uint32_t cap = capped ? Load32(base, data + 448) : 0;
  if (capped) Store32(base, data + 448, 0xFFFFFFFFu);
  __imp__sub_82305298(ctx, base);
  if (capped) Store32(base, data + 448, cap);
}
// The change of seat: the game swaps the two. Told here only.
REX_EXTERN(__imp__sub_8238EE60);
REX_HOOK_RAW(sub_8238EE60) {
  const uint32_t p = ctx.r3.u32;
  if (!seat_asker || p != seat_asker) return __imp__sub_8238EE60(ctx, base);
  const uint32_t vehicle = Load32(base, p + 296);
  PPCContext call = ctx;
  const int from = Readable(vehicle, 0x100) ? SeatOf(call, base, vehicle, p) : -1;
  __imp__sub_8238EE60(ctx, base);
  if (from < 0 || !ctx.r3.u8 || !Readable(vehicle, 0x100)) return;
  call = ctx;
  const int to = SeatOf(call, base, vehicle, p);
  if (const Bot* b = BotOf(SeatPlayer(base, vehicle, uint32_t(from))))
    REXLOG_INFO("BF bots: {} changes seat with a player in the {} (seat {} for {})", b->name, VehicleName(base, vehicle),
                from, to);
}

namespace bf1943 {
// The server's seating (sub_82398B98, hooked in xmas_boss.cpp): the bot that has to make way, marked for the game while
// `seat` runs. It gets the seat after the player's, or gets out and leaves that vehicle alone for 30 s.
void SeatOverBot(PPCContext& ctx, uint8_t* base, void (*seat)(PPCContext&, uint8_t*)) {
  const uint32_t player = ctx.r3.u32, vehicle = ctx.r4.u32, at = ctx.r5.u32;
  const uint32_t in = seat_asker ? BotToMove(base, player, vehicle, at) : 0;
  if (!in) return seat(ctx, base);
  const PPCContext before = ctx;
  {
    const AsAi ai(base, in);
    seat(ctx, base);
  }
  Bot* b = BotOf(in);
  if (!b) return;
  PPCContext call = before;
  const int now_at = SeatOf(call, base, vehicle, in);
  const bool got = SeatPlayer(base, vehicle, at) == player;
  b->press_until = {};
  if (got && now_at < 0) b->off_vehicle = vehicle, b->off_until = Clock::now() + std::chrono::seconds(30);
  REXLOG_INFO("BF bots: a player {} {}'s seat {} in the {}: the bot {}", got ? "takes" : "did not get", b->name, at,
              VehicleName(base, vehicle), now_at < 0 ? std::string("got out") : fmt::format("has seat {}", now_at));
}
}  // namespace bf1943

// A player's entry tracker (player+228) as it moves to a new entity (sub_823EEBC8(tracker, entity, seat): the soldier at
// a spawn, a vehicle's seat): it first leaves the one it was in (+76), through that entity's listener list (+68). A
// vehicle destroyed with the player still on record there left that pointer to freed memory, and the next spawn wrote
// through it (run lead1: the server's crash at a bot's spawn, in sub_822B4DE0 from here, its plane gone): a vehicle
// ended since is forgotten first, as if the player had left it.
REX_EXTERN(__imp__sub_823EEBC8);
REX_HOOK_RAW(sub_823EEBC8) {
  if (REXCVAR_GET(server) && Readable(ctx.r3.u32, 96)) {
    const uint32_t tracker = ctx.r3.u32, before = Load32(base, tracker + 76);
    bool ended = false;
    if (before) {
      std::lock_guard lock(g.mutex);
      ended = g.ended_vehicles.count(before) != 0;
    }
    if (ended || (before && (!Readable(before, 0x80) || !InImage(Load32(base, before))))) {
      REXLOG_INFO("BF bots: a player's record of the vehicle {:08X} it was in, ended, forgotten", before);
      Store32(base, tracker + 76, 0);
      Store32(base, tracker + 80, 0);
    }
  }
  __imp__sub_823EEBC8(ctx, base);
}

// An entity's listeners (+68, a sorted list at its +8): sub_822B4DE0(listeners, listener) takes one out. The game takes the
// last one out when it does not find it, and writes into the null page when the list is gone. A player killed in a vehicle
// that ended in the same tick still had such a listener there (player+256), and its next spawn wrote through it (run lost2:
// the server's crash, from sub_82388440, a second way beside the entry tracker's above). One that is not in the list is left.
REX_EXTERN(__imp__sub_822B4DE0);
REX_HOOK_RAW(sub_822B4DE0) {
  if (REXCVAR_GET(server)) {
    const uint32_t listener = ctx.r4.u32, list = Readable(ctx.r3.u32, 12) ? Load32(base, ctx.r3.u32 + 8) : 0;
    bool there = false;
    if (list && Readable(list, 8)) {
      const uint32_t from = Load32(base, list), to = Load32(base, list + 4);
      if (from && to > from && (to - from) % 4 == 0 && to - from < 0x10000 && Readable(from, to - from))
        for (uint32_t at = from; at < to && !there; at += 4) there = Load32(base, at) == listener;
    }
    if (!there) {
      static std::atomic<int> said{0};
      if (said.fetch_add(1) < 20) REXLOG_INFO("BF bots: a listener {:08X} of an entity that has ended, left alone", listener);
      return;
    }
  }
  __imp__sub_822B4DE0(ctx, base);
}

REX_HOOK_RAW(sub_82362A40) {
  const uint32_t self = ctx.r3.u32;
  __imp__sub_82362A40(ctx, base);
  if (!REXCVAR_GET(server)) return;
  std::lock_guard lock(g.mutex);
  g.spawns.insert(self);
}

// The level's TeamData objects (vtable 0x82062498), for the bots' kits (LiveTeamKits): made by sub_82A72598 (this, as
// a new one: cap 12 at +24, squad size 4 at +28) or sub_82A72600 (a copy: the object is r4), gone with sub_827796E0.
REX_EXTERN(__imp__sub_82A72598);
REX_HOOK_RAW(sub_82A72598) {
  const uint32_t self = ctx.r3.u32;
  __imp__sub_82A72598(ctx, base);
  if (!REXCVAR_GET(server)) return;
  std::lock_guard lock(g.mutex);
  g.team_data.insert(self);
}
REX_EXTERN(__imp__sub_82A72600);
REX_HOOK_RAW(sub_82A72600) {
  const uint32_t self = ctx.r4.u32;
  __imp__sub_82A72600(ctx, base);
  if (!REXCVAR_GET(server) || !self) return;
  std::lock_guard lock(g.mutex);
  g.team_data.insert(self);
}
REX_EXTERN(__imp__sub_827796E0);
REX_HOOK_RAW(sub_827796E0) {
  const uint32_t self = ctx.r3.u32;
  if (REXCVAR_GET(server)) {
    std::lock_guard lock(g.mutex);
    g.team_data.erase(self);
  }
  __imp__sub_827796E0(ctx, base);
}

namespace bf1943 {

// Team balance (team_balance.cpp): whether a listed player is one of our bots (balance counts the real players).
bool IsBotPlayer(uint32_t player) { return IsBot(player); }
// Team balance moving a real player to `team`, which the game refused (the side at its cap): a bot there leaves to even
// the teams (a dead one first, else at its next death), as the even teams rule above does. While a bot is leaving, a
// real player's team pick passes over the cap (the sub_82399AE8 hook), so the move then goes through; the bot's place
// is filled on the other side. True when a bot of that side is leaving (now or already).
bool BotsMakeRoom(uint8_t* base, int team) {
  Bot* pick = nullptr;
  for (Bot& b : g.bots) {
    if (int(Load32(base, b.player + 48)) != team) continue;
    if (b.leaving) return true;
    if (b.life_at == Clock::time_point{}) continue;  // not spawned yet: never taken out (the even teams rule's note)
    if (!pick || (!Load32(base, b.player + 288) && Load32(base, pick->player + 288))) pick = &b;
  }
  if (!pick) return false;
  pick->leaving = true, pick->evening = true;
  REXLOG_INFO("BF bots: {} will leave to make room on {} for a real player (team balance)", pick->name,
              team == 1 ? "the US" : "Japan");
  return true;
}

// A kill (server_stats.cpp's hook on the game's kill handling, before it): where the killer stood and where the victim
// fell, by side (a human killer's counts 1, a bot's 0.5).
// A player as the chat names it: its name, team, squad (the chat's: 0 none, else the game's + 1), whether a bot and a
// squad leader (bit 0x80 of +132), and a bot's goal flag by its title.
botchat::Who ChatWho(const uint8_t* base, uint32_t p) {
  botchat::Who w;
  if (!Readable(p, 0x220)) return w;
  w.name = PlayerName(base, p);
  w.team = int(Load32(base, p + 48));
  const uint32_t sq = Load32(base, p + 52);
  w.squad = sq < 24 ? int(sq) + 1 : 0;
  w.leader = (base[p + 132] & 0x80) != 0;
  for (const Bot& b : g.bots)
    if (b.player == p) {
      w.bot = true;
      if (fresh::rushing::On()) w.goal = fresh::rushing::GoalName(base, b);  // (ours: Rush, "A" or "B")
      else if (b.goal >= 0 && size_t(b.goal) < g.flags.size()) w.goal = CapturePointTitle(g.flags[size_t(b.goal)].name);
    }
  return w;
}
std::vector<botchat::Who> ChatBots(const uint8_t* base) {
  std::vector<botchat::Who> out;
  for (const Bot& b : g.bots) out.push_back(ChatWho(base, b.player));
  return out;
}

void BotsNoteKill(PPCContext& ctx, uint8_t* base, uint32_t killer, uint32_t victim) {
  // A bot that dies in its vehicle (BailCheck saw it aboard and it has not got out): counted, with whether the other
  // side got the kill and how long after the old rule's bail-out (BailStats).
  if (REXCVAR_GET(server))
    for (Bot& b : g.bots) {
      if (b.player != victim || !b.hp_vehicle) continue;
      const bool doomed = b.doomed_since != Clock::time_point{};
      const int k = doomed ? (b.doomed_plane ? 1 : 0) : (IsPlane(VehicleName(base, b.hp_vehicle)) ? 1 : 0);
      const int vt = Readable(victim, 0x40) ? int(Load32(base, victim + 48)) : 0;
      const int kt = killer && killer != victim && Readable(killer, 0x40) ? int(Load32(base, killer + 48)) : 0;
      const bool enemy = kt && vt && kt != vt;
      const double after = doomed ? std::chrono::duration<double>(Clock::now() - b.doomed_since).count() : 0.0;
      if (doomed) {
        ++bail_stats.died[k];
        if (enemy) ++bail_stats.died_enemy[k];
        if (b.bailing) ++bail_stats.died_getting_out[k];
        bail_stats.to_death[k] += after, bail_stats.to_death_max[k] = std::max(bail_stats.to_death_max[k], after);
      } else {
        ++bail_stats.died_sudden[k];
        if (enemy) ++bail_stats.died_sudden_enemy[k];
      }
      REXLOG_INFO("BF bots: {} died in {} at {:.0f}% health{}{}; killed by {}", b.name, VehicleName(base, b.hp_vehicle),
                  std::max(0.0f, VehicleHealth(base, b.hp_vehicle)) * 100,
                  doomed ? fmt::format(", {:.1f} s after the old rule's bail-out", after) : std::string(),
                  b.bailing ? " (getting out)" : "",
                  !killer || killer == victim ? std::string("nobody") : PlayerName(base, killer) + (enemy ? " (enemy)" : ""));
      b.hp_vehicle = 0, b.bailing = false, b.doomed_since = {};
    }
  // The weapon (the kill handler's r7, sub_82409708; ctx is the hook's): named for a bot's kills.
  if (REXCVAR_GET(server) && killer && killer != victim && IsBot(killer)) {
    fresh::rushing::Killed(killer, Clock::now());  // ours: he goes to another post
    const uint32_t w = ctx.r7.u32;
    std::string name = DataName(base, w);
    if (name.empty() && Readable(w, 0x18)) name = DataName(base, Load32(base, w + 0x14));
    REXLOG_INFO("BF bots: {} killed {} with {}", PlayerName(base, killer), PlayerName(base, victim),
                name.empty() ? fmt::format("{:08X}", w) : name);
  }
  if (REXCVAR_GET(server) && Readable(victim, 0x220)) {  // the chat's word on it (bot_chat.cpp)
    float a[3] = {}, b[3] = {};
    const uint32_t ks = killer && Readable(killer, 0x220) ? Load32(base, killer + 288) : 0;
    const uint32_t vs = Load32(base, victim + 288);
    const float d = ks && vs && Position(ctx, base, ks, a) && Position(ctx, base, vs, b) ? Dist2D(a, b) : 0.0f;
    const bool vehicle = ks && !VehicleKey(base, killer).empty();
    botchat::Kill(killer ? ChatWho(base, killer) : botchat::Who{}, ChatWho(base, victim), d, vehicle, ChatBots(base));
  }
  if (REXCVAR_GET(server) && killer && killer != victim && Readable(killer, 0x140) && Readable(victim, 0x140)) {
    const int ks = int(Load32(base, killer + 48)), vs = int(Load32(base, victim + 48));
    if (ks != vs && (ks == 1 || ks == 2) && (vs == 1 || vs == 2)) {
      const bool killer_bot = IsBot(killer), victim_bot = IsBot(victim);
      if (victim_bot && !killer_bot) pressure.human_kills[vs] += 1;
      if (killer_bot && !victim_bot) pressure.bot_kills[ks] += 1;
    }
  }
  if (!REXCVAR_GET(server) || learn.map.empty() || !Readable(victim, 0x140)) return;
  const int vside = int(Load32(base, victim + 48));
  float vp[3] = {};
  const uint32_t vso = Load32(base, victim + 288);
  if (vso && Position(ctx, base, vso, vp) && (vside == 1 || vside == 2))
    Note([&](Learned& l) { l.deaths[vside - 1][CellKey(CellOf(vp[0]), CellOf(vp[2]))] += 1.0f; });
  if (!killer || killer == victim || !Readable(killer, 0x140)) return;
  const int kside = int(Load32(base, killer + 48));
  float kp[3] = {};
  const uint32_t kso = Load32(base, killer + 288);
  // A kill from a vehicle: the vehicle's (where and how far), kept out of the soldiers' kill spots and the players'
  // infantry style; the enemy's recent firing spot all the same.
  uint32_t kveh = 0;
  const std::string vkey = VehicleKey(base, killer, &kveh);
  if (!vkey.empty()) {
    float at[3];
    if (kveh && Position(ctx, base, kveh, at) && (kside == 1 || kside == 2) && kside != vside) {
      NoteRecent(recent_fire[kside - 1], CellKey(CellOf(at[0]), CellOf(at[2])), 1.0f);
      if (!IsBot(killer)) {
        Note([&](Learned& l) {
          auto& vu = l.vehicles[vkey];
          vu.kills += 1, vu.kill_dist += std::min(Dist2D(at, vp), 1000.0f);
          vu.kills_at[CellKey(CellOf(at[0]), CellOf(at[2]))] += 1.0f;
        });
        REXLOG_INFO("BF bots: a player's kill from {} at {:.0f} m", vkey, Dist2D(at, vp));
      }
    }
    return;
  }
  if (kso && kso != vso && Position(ctx, base, kso, kp) && (kside == 1 || kside == 2) && kside != vside) {
    const float kw = IsBot(killer) ? 0.5f : 1.0f;
    Note([&](Learned& l) { l.kills[kside - 1][CellKey(CellOf(kp[0]), CellOf(kp[2]))] += kw; });
    NoteRecent(recent_fire[kside - 1], CellKey(CellOf(kp[0]), CellOf(kp[2])), 1.0f);
    if (!IsBot(killer)) {
      // A human's kill: its range, and whether it came from the victim's side or back (the victim's facing: a bot's
      // own, a human's input's aim).
      style_match.kills += 1, style_match.kill_dist += std::min(Dist2D(kp, vp), 300.0f);
      float facing = 0;
      bool known = false;
      for (const Bot& b : g.bots)
        if (b.player == victim) facing = b.yaw, known = true;
      if (!known) {
        const uint32_t in = Load32(base, victim + 280), st = in && Readable(in, 360) ? Load32(base, in + 352) : 0;
        if (st && Readable(st, 176)) facing = LoadF(base, st + 136), known = true;
      }
      if (known && std::fabs(WrapAngle(YawTo(vp, kp) - facing)) > 1.75f) style_match.flank_kills += 1;
    }
  }
  if (vso && (vside == 1 || vside == 2)) NoteRecent(recent_deaths[vside - 1], CellKey(CellOf(vp[0]), CellOf(vp[2])), 1.0f);
}

// One of our bots (server_stats.cpp keeps them out of the players' stats). The server thread's.
bool BotIsPlayer(uint32_t player) { return player && IsBot(player); }

// server_stats.cpp, a player killed by the world or by themself (Santa's Air Raid: a crash): the other side's player
// who last hit the vehicle they drove, within `within` seconds.
bool LastEnemyHitOn(uint32_t victim, double within, uint32_t* shooter) {
  std::lock_guard lock(vehicle_hits_mutex);
  const auto it = driver_hits.find(victim);
  if (it == driver_hits.end() || !it->second.shooter) return false;
  if (std::chrono::duration<double>(Clock::now() - it->second.at).count() > within) return false;
  *shooter = it->second.shooter;
  driver_hits.erase(it);
  return true;
}

// The bots' load cap (BotsLoadCap): until when its windows say nothing. After a level change the bots spawn again and
// the work is low for a while (US Central, 1 Dec 2026: the cap went up 2 at each window after one, down again later).
static Clock::time_point load_cap_settle{};

// The human players on the server, as the bots' tick last counted them (Reborn Operations' rounds nobody played,
// server_rotation.cpp): -1 when not known (no bots running, so no count, for 5 s).
static std::atomic<int> humans_now{-1};
static std::atomic<int64_t> humans_at{0};
int BotsHumansNow() {
  const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
  return now - humans_at.load(std::memory_order_relaxed) > 5000 ? -1 : humans_now.load(std::memory_order_relaxed);
}

// A new level: the old one's spawn points and players are gone. On the server's thread, as the change is asked for.
void BotsLevelChange(PPCContext& ctx, uint8_t* base) {
  bf::reborn::after_level_change();  // ours: what the load takes goes back to the system after it (Linux)
  // Each bot's kit (soldier data at +500) was the old level's: taken off through the game's own assignment (D1801:
  // the reference the bot took given back), so the new level's setup reads none of the old level's memory, and chosen
  // again from the new level's kits before its next spawn. Before the lock: a release can run the game's destructors.
  for (const Bot& b : g.bots)
    if (b.player && Readable(b.player, 0x210) && Load32(base, b.player + 500)) SetPlayerKit(ctx, base, b.player, 0);
  load_cap_settle = Clock::now() + std::chrono::seconds(60);
  staging = Staging{};  // the benchmark's battle laid again on the new level (its old stage gone for the camera)
  hot = HotSpot{};
  assault = Assault{};  // its tank taken again on the new level; the last level's cue forgotten (and its file)
  if (StagingOn()) {
    std::remove((REXCVAR_GET(bf_benchmark_dir) + "/cue.txt").c_str());
    std::remove((REXCVAR_GET(bf_benchmark_dir) + "/actors.txt").c_str());
    std::remove((REXCVAR_GET(bf_benchmark_dir) + "/stage.txt").c_str());
    std::remove((REXCVAR_GET(bf_benchmark_dir) + "/hot.txt").c_str());
  }
  vehicle_kinds.clear();
  kit_weapons.clear();
  fresh::no_vault.clear(), fresh::held_places.clear(), fresh::pilots.clear(), fresh::gunners.clear(), fresh::tasks.clear();  // ours
  pressure = Pressure{};
  if (learn.dirty) SaveLearned();
  if (!learn.map.empty() && !nav.cells.empty()) SaveGrid();
  ShareLearned("level change");
  learn.map.clear();
  std::lock_guard lock(g.mutex);
  g.spawns.clear();
  // (g.team_data stays: the game's restart of a level keeps its TeamData, run kitcyc on US Central, 21 Nov 2026: no
  // constructor ran at three restarts of Wake; their constructors and destructor keep it.)
  g.vehicle_spawns.clear();
  // The bots stay: the game keeps its players through a level change, so a bot forgotten here stayed in its player
  // list undriven and was counted as a human (US Central, 0.4.8-test3, 20 Nov 2026: "room for 0 beside 22 human
  // player(s)" after Wake's second round). Each keeps its player, input, name and side and starts the level afresh.
  for (Bot& b : g.bots) {
    // (its kit taken off above)
    Bot fresh;
    fresh.player = b.player, fresh.input = b.input, fresh.state = b.state;
    fresh.index = b.index, fresh.team = b.team, fresh.name = b.name, fresh.leaving = b.leaving;
    fresh.made_at = b.made_at;
    std::memcpy(fresh.jitter, b.jitter, sizeof(fresh.jitter));
    fresh.died = Clock::now() - std::chrono::seconds(10);
    fresh.next_think = Clock::now() + std::chrono::milliseconds((b.index * 37) % 250);
    fresh.next_ride = Clock::now() + std::chrono::milliseconds((b.index * 53) % 500);
    b = fresh;
  }
  g.scanned_manager = 0;  // the new level's kits and flags found again
  g.flags.clear();
  g.orders.clear();  // (their flags were the old level's)
  g.leaders.clear();
  g.stranded.clear();
  g.level_seen = false;
  nav.cells.clear();
  nav.scan.clear(), nav.scanned.clear(), nav.scan_started = nav.scan_done = false;
  nav.stuck.clear();
  nav.breakable.clear(), nav.no_break.clear(), nav.knife_tries.clear();
  human_class.clear();
  std::memset(class_spawns, 0, sizeof(class_spawns));
  unstick_stats = UnstickStats{};
  botnav::Unload();
  // The new level's water found on it (0.4.8 kept the last level's: Wake's sea, 215 m, on Guadalcanal, whose sea is at
  // 173, and on Iwo Jima: their land "under water", mapped as sea in no time (139 cells in 0 s), and the bots swam it).
  nav.water = -1e9f;
  field::Reset();
  nav.scan_min[0] = nav.scan_min[1] = 1e9f, nav.scan_max[0] = nav.scan_max[1] = -1e9f;
#include <bf/reborn/game/bots_rush_sides.inc>  // ours: Rush's players have changed sides
}

// The bots on the server now, for the server browser's PLAYERS column (TekRantGaming, 21 Nov 2026: "(4)0/24", the
// bots in brackets before the players): every bot on the scoreboard, those waiting on an empty server and one that is
// leaving for a joining player included (it plays until it next dies). The in-game host (gm_host.cpp) reads it here;
// a dedicated server's host (server/gmhost.py) from <user data>/bots.txt, "<count>", written at once when it changes
// and again every 10 s so the host can tell a live count from one a stopped server left (it takes one older than
// 30 s for none). Written from the server's first tick, 0 on a server without bots.
static std::atomic<int> g_bots_playing{0};
int BotsPlaying() { return g_bots_playing.load(); }
static void NoteBotsPlaying() {
  static Clock::time_point next{}, rewrite{};
  static int written = -1;
  const auto now = Clock::now();
  if (now < next) return;
  next = now + std::chrono::seconds(1);
  const int n = WantedBots() > 0 ? int(g.bots.size()) : 0;
  g_bots_playing.store(n);
  if (n == written && now < rewrite) return;
  const std::filesystem::path dir = REXCVAR_GET(user_data_root);
  if (dir.empty()) return;
  if (!bf::reborn::tick_files::write_text(dir / "bots.txt", std::to_string(n) + "\n")) return;
  if (n != written) REXLOG_INFO("BF bots: {} bot(s) on the server (bots.txt, for the server browser)", n);
  written = n, rewrite = now + std::chrono::seconds(10);
}

// Beside the cost line, every 30 s: the game's input step by where the bots are (on foot, down, each vehicle's name:
// how many, and their share in ms a tick), and the dearest soldiers with where they are and how far they came in the
// 30 s (Guadalcanal's step grew from 7.7 to 13 ms a tick through a round on US Central, 27 Nov 2026, while Wake's
// stayed flat: which soldiers cost it).
static void StepCensus(PPCContext& ctx, uint8_t* base, double ticks) {
  struct Kind {
    int bots = 0;
    double ms = 0;
  };
  std::map<std::string, Kind> kinds;
  struct Dear {
    double ms;
    std::string text;
  };
  std::vector<Dear> dear;
  Kind moving, standing, pushing;  // on foot over the 30 s: came 3 m or more; less, asked to stand; less, asked to move
  for (Bot& b : g.bots) {
    const double ms = b.step_ms / ticks;
    b.step_ms = 0;
    std::string where = "down";
    float at[3] = {};
    bool placed = false;
    if (b.player && Readable(b.player, 0x140)) {
      const uint32_t soldier = Load32(base, b.player + 288), entity = Load32(base, b.player + 312);
      if (soldier && Readable(soldier, 0x140)) {
        where = !entity || entity == soldier ? "on foot" : VehicleName(base, entity);
        if (where.empty()) where = "a vehicle";
        placed = CachedPosition(ctx, base, entity && entity != soldier ? entity : soldier, at);
      }
    }
    Kind& k = kinds[where];
    ++k.bots, k.ms += ms;
    const float moved = placed && b.census_set ? Dist2D(at, b.census_at) : -1.0f;
    if (placed) std::copy(at, at + 3, b.census_at);
    b.census_set = placed;
    if (where == "on foot" && moved >= 0) {
      Kind& m = moved >= 3.0f ? moving : std::fabs(b.forward) > 0.3f || std::fabs(b.strafe) > 0.3f ? pushing : standing;
      ++m.bots, m.ms += ms;
    }
    if (placed)
      dear.push_back({ms, fmt::format("{} {} {:.2f} ms at {:.0f} {:.0f} {:.0f}{} (forward {:.1f}, path {}, goal {:.0f} m{}{})",
                                      b.name, where, ms, at[0], at[1], at[2],
                                      moved < 0 ? std::string() : fmt::format(", {:.0f} m in 30 s", moved), b.forward,
                                      b.path.size(), Dist2D(at, b.goal_pos), b.was_following ? ", following" : "",
                                      b.was_at_flag ? ", at its flag" : "")});
  }
  std::string by;
  for (const auto& [name, k] : kinds) by += fmt::format("{}{} {} ({:.2f} ms)", by.empty() ? "" : ", ", name, k.bots, k.ms);
  std::sort(dear.begin(), dear.end(), [](const Dear& a, const Dear& b) { return a.ms > b.ms; });
  std::string top;
  for (size_t i = 0; i < dear.size() && i < 6; ++i) top += fmt::format("{}{}", top.empty() ? "" : "; ", dear[i].text);
  auto each = [](const Kind& k) { return k.bots ? k.ms / k.bots : 0.0; };
  REXLOG_INFO("BF bots: the input step by place: {}; on foot moving {} ({:.2f} ms, {:.3f} each), standing {} ({:.2f} ms, "
              "{:.3f} each), pushing without moving {} ({:.2f} ms, {:.3f} each); the dearest: {}",
              by, moving.bots, moving.ms, each(moving), standing.bots, standing.ms, each(standing), pushing.bots, pushing.ms,
              each(pushing), top.empty() ? "none" : top);
}

// Wake Island Frozen (docs/CHRISTMAS-FROZEN.md): every 30 s on a frozen round, how many bots stand on the ice and
// how high (a bot in the water would be below it), and how many different bots have been on it since the level began.
static void IceCensus(PPCContext& ctx, uint8_t* base) {
  if (!g_learn_frozen || LastLevelFolder() != bf1943::frozen::kFolder) return;  // (ours: nor on Air Superiority's islands)
  static std::set<std::string> seen;
  static std::string seen_map;
  if (seen_map != learn.map) seen.clear(), seen_map = learn.map;
  int on_foot = 0, in_vehicles = 0;
  float low = 1e9f, high = -1e9f;
  for (const Bot& b : g.bots) {
    if (!b.player || !Readable(b.player, 0x140)) continue;
    const uint32_t soldier = Load32(base, b.player + 288), entity = Load32(base, b.player + 312);
    if (!soldier || !Readable(soldier, 0x140)) continue;
    const bool foot = !entity || entity == soldier;
    float at[3] = {};
    if (!CachedPosition(ctx, base, foot ? soldier : entity, at) || !bf1943::frozen::IceAt(at[0], at[2])) continue;
    ++(foot ? on_foot : in_vehicles);
    if (foot) low = std::min(low, at[1]), high = std::max(high, at[1]);
    seen.insert(b.name);
  }
  REXLOG_INFO("BF bots: Wake Island Frozen: on the ice now {} on foot ({}), {} in vehicles; {} different bots on it "
              "since the level began",
              on_foot, on_foot ? fmt::format("{:.2f} to {:.2f} m, the ice's top {:.2f}", low, high, bf1943::frozen::kIceTop)
                               : std::string("-"),
              in_vehicles, seen.size());
}

// Every server tick (server_rotation.cpp, after the game's own tick).
static void BotsTickImpl(PPCContext& ctx, uint8_t* base);
// Santa's Air Raid: planes for the players first (TekRantGaming's 0.4.8.10-test4 play, 14 Dec 2026: "The nanosecond a
// plane spawns in, a bot teleports into the plane, stopping real players from being able to get into planes"). Every
// bot took any free plane within 160 m of it the moment the plane was made (BotsTick: seated by the server, no walk),
// so on a full server a player on the deck never reached one. Now, worked out twice a second for the bots:
// - each player on foot (a human, alive, in no vehicle) has the free plane nearest to them within 250 m kept for them;
// - a plane made less than kNewPlaneHold ago is left to the players while its side has a player not in a vehicle (on
//   foot, or dead and about to spawn again): the one who sees it appear gets to it first.
// The bots take every other plane as before, so a server of bots alone flies as it did. BF_BOTS_PLANES_FIRST_OFF=1
// (tests): as before.
constexpr auto kNewPlaneHold = std::chrono::seconds(6);
constexpr float kKeptPlaneReach = 250.0f;
struct PlanesFirst {
  Clock::time_point at{};
  std::set<uint32_t> kept;   // free planes kept for a player on foot
  bool waiting[3] = {};      // side 1, 2: a player of that side not in a vehicle
  int on_foot = 0, waiting_players = 0, flying = 0;
  int skipped_kept = 0, skipped_new = 0;  // the bots' passes since the last line
  Clock::time_point said{};
} planes_first;

bool PlanesFirstOff() {
  static const bool off = [] {
    const char* v = std::getenv("BF_BOTS_PLANES_FIRST_OFF");
    return v && *v == '1';
  }();
  return off;
}

#include <bf/reborn/game/menu_scene_bots.inc>  // ours: the picture behind the main menu

void UpdatePlanesFirst(PPCContext& ctx, uint8_t* base, Clock::time_point now) {
  PlanesFirst& pf = planes_first;
  if (now - pf.at < std::chrono::milliseconds(500)) return;
  pf.at = now;
  pf.kept.clear();
  pf.waiting[1] = pf.waiting[2] = false;
  pf.on_foot = pf.waiting_players = pf.flying = 0;
  const uint32_t manager = Manager(base);
  if (!manager) return;
  struct Walker {
    float pos[3];
    int team;
  };
  std::vector<Walker> walkers;
  for (uint32_t p : ListedPlayers(base, manager)) {
    if (!Readable(p, 0x220) || IsBot(p) || base[p + 532] != 0) continue;
    const int team = int(Load32(base, p + 48));
    if (team != 1 && team != 2) continue;
    const uint32_t soldier = Load32(base, p + 288), controls = Load32(base, p + 312);
    if (soldier && Readable(soldier, 0x140) && controls && controls != soldier) {
      ++pf.flying;  // (or driving: in a vehicle of some kind)
      continue;
    }
    pf.waiting[team] = true, ++pf.waiting_players;
    Walker w{{}, team};
    if (soldier && Readable(soldier, 0x140) && CachedPosition(ctx, base, soldier, w.pos)) walkers.push_back(w), ++pf.on_foot;
  }
  if (walkers.empty()) return;
  struct Free {
    uint32_t v;
    float pos[3];
  };
  std::vector<Free> free;
  {
    std::vector<uint32_t> vs;
    {
      std::lock_guard lock(g.mutex);
      vs.assign(g.vehicles.begin(), g.vehicles.end());
    }
    for (uint32_t v : vs) {
      if (!IsPlane(VehicleName(base, v)) || SeatPlayer(base, v, 0)) continue;
      if (const float hp = VehicleHealth(base, v); hp >= 0.0f && hp < 0.4f) continue;
      Free f{v, {}};
      if (CachedPosition(ctx, base, v, f.pos)) free.push_back(f);
    }
  }
  for (const Walker& w : walkers) {
    const Free* best = nullptr;
    float best_d = kKeptPlaneReach;
    for (const Free& f : free) {
      if (pf.kept.count(f.v)) continue;
      const float d = Dist2D(f.pos, w.pos);
      if (d < best_d) best_d = d, best = &f;
    }
    if (best) pf.kept.insert(best->v);
  }
}

// Whether a bot of `team` leaves the free plane `v` to the players now (UpdatePlanesFirst).
bool PlaneForPlayers(uint32_t v, int team, Clock::time_point now) {
  PlanesFirst& pf = planes_first;
  if (pf.kept.count(v)) {
    ++pf.skipped_kept;
    return true;
  }
  if ((team == 1 || team == 2) && pf.waiting[team]) {
    Clock::time_point born{};
    {
      std::lock_guard lock(g.mutex);
      const auto it = g.vehicle_born.find(v);
      if (it != g.vehicle_born.end()) born = it->second;
    }
    if (born != Clock::time_point{} && now - born < kNewPlaneHold) {
      ++pf.skipped_new;
      return true;
    }
  }
  return false;
}

void BotsTick(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(server)) return;
  NoteBotsPlaying();
  // Once a second, the stats' lives against the players really on the server (server_stats.h NoteOnServer), with or
  // without bots.
  if (static Clock::time_point on_server_at{}; Clock::now() - on_server_at >= std::chrono::seconds(1)) {
    on_server_at = Clock::now();
    if (const uint32_t manager = Manager(base)) {
      const std::vector<uint32_t> listed = ListedPlayers(base, manager);
      bf1943::server_stats::NoteOnServer(base, listed);
      bf1943::careers::ServerTick(ctx, base, listed);  // the players' careers in and out
    }
  }
  if (WantedBots() <= 0) return;
#if defined(BF_DEV_TOOLS)
  // BF_BOT_DETAIL=1 (tests): bf_bots_log_detail on in a test's hosted server (its moves, sights, flags, deaths).
  static const bool detail = [] {
    const char* v = std::getenv("BF_BOT_DETAIL");
    if (v && *v == '1') rex::cvar::SetFlagByName("bf_bots_log_detail", "true");
    return true;
  }();
  (void)detail;
#endif
#if defined(BF_DEV_TOOLS)
  BoatsWatch(ctx, base);
#endif
  const auto t0 = Clock::now();
  BotsTickImpl(ctx, base);
  if (AuditOn()) fresh::Watch(ctx, base, Clock::now());
  const auto t1 = Clock::now();
  const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
  cost.total += ms, cost.worst = std::max(cost.worst, ms), ++cost.ticks;
  if (cost.since == Clock::time_point{}) cost.since = t1;
  if (t1 - cost.since >= std::chrono::seconds(30)) {
    const double n = std::max(1, cost.ticks);
    REXLOG_INFO("BF bots: cost over {:.0f} s with {} bots: {:.3f} ms a tick on average, {:.1f} ms the worst; learning "
                "{:.3f}, mapping {:.3f}, thinking {:.3f}, steering {:.3f} (the game's input step {:.3f}), saving {:.3f} ms a "
                "tick; {} path searches ({} cut short by the ray budget)",
                std::chrono::duration<double>(t1 - cost.since).count(), g.bots.size(), cost.total / n, cost.worst,
                cost.learn / n, cost.scan / n, cost.think / n, cost.drive / n, cost.input_step / n, cost.save / n, cost.searches,
                cost.cut_short);
    StepCensus(ctx, base, n);
    AuditLog(t1);
    BailCensus();
    {
      const UnstickStats& u = unstick_stats;
      REXLOG_INFO("BF bots: getting on since the level began: {} stuck checks ({} side steps, {} backed off, {} new "
                  "ways, {} walks back), {} pinned; knife {} times ({} planned), {} broke, {} did not break; {} squares "
                  "cleared of closed steps; paths {} over the navigation mesh, {} over the grid ({} mesh misses: {} from off it, "
                  "{} to a goal off it, {} no route, {} already there; {} walks back off it along the trail; {} trails cut at a fall; {} drops off it; {} steps back onto it); {} grenades thrown ({} looks); {} frozen tries",
                  u.stuck, u.side_steps, u.back_offs, u.replans, u.backtracks, u.pinned, u.melee, u.melee_planned,
                  u.broke, u.no_break, u.walls_cleared, u.mesh_paths, u.grid_paths, u.mesh_misses, u.miss[botnav::kMissStart],
                  u.miss[botnav::kMissEnd], u.miss[botnav::kMissRoute], u.miss[botnav::kMissHere], u.trail_routes, u.falls, u.drops, u.onto_mesh, u.grenades,
                  u.grenade_looks, u.frozen);
      ClassCensus(base);
      IceCensus(ctx, base);
    }
    cost = BotCost{};
    cost.since = t1;
  }
}

// The bots' load cap (srv-0486, 1 Dec 2026): a server whose processor cannot carry its bots at its tick rate gives some
// up rather than run late for everyone (US Central, a 4 vCPU VPS, 62 bots: the whole tick's work 14.6 to 16.5 ms of
// 16.7, 115 to 152 ticks a tick late every 30 s whatever the pacing; the same server on the development PC: ~5 ms).
// Each 30 s window (server_rotation.cpp's tick line): over bf_bots_tick_budget of the tick (0.85: ~14.2 ms at 60) the
// cap goes 4 below the bots playing (never under kLoadCapFloor); under 70% of it, it goes up 2 again, back to what the
// server asks for. A bot over the cap leaves at its next death, as for a joining player. 0 turns it off.
REXCVAR_DEFINE_DOUBLE(bf_bots_tick_budget, 0.85, "BF1943",
                      "Dedicated server: the share of a tick the whole tick's work may take before bots leave to keep the "
                      "tick rate (0: never)");
constexpr int kLoadCapFloor = 8;
int BotsLoadCap(int wanted) {
  static int cap = -1;
  static uint64_t seen = 0;
  const double share = REXCVAR_GET(bf_bots_tick_budget);
  if (!(share > 0)) return wanted;
  if (cap < 0) {  // the server's first level: its start as a level change's
    cap = wanted;
    if (load_cap_settle == Clock::time_point{}) load_cap_settle = Clock::now() + std::chrono::seconds(60);
  }
  uint64_t window = 0;
  const double work = bf1943::ServerTickWorkAverage(&window);
  if (window == seen) return std::min(cap, wanted);
  seen = window;
  if (Clock::now() < load_cap_settle) return std::min(cap, wanted);  // a window of the level's start
  const double budget = share * 1000.0 / std::max(1, bf1943::TickRate());
  int playing = 0;
  bool going = false;  // a cut still under way (its bots leave at their deaths): the next waits for it
  for (const Bot& b : g.bots) playing += b.leaving ? 0 : 1, going = going || b.leaving;
  const int was = cap;
  if (work > budget && playing > kLoadCapFloor && !going) {
    cap = std::max(kLoadCapFloor, std::min(cap, playing) - 4);
  } else if (work < budget * 0.7 && cap < wanted && playing >= cap) {  // only while the cap holds bots back
    cap = std::min(wanted, cap + 2);
  }
  if (cap != was)
    REXLOG_INFO("BF bots: the tick's work {:.1f} ms on average against a budget of {:.1f} ms: {} bots at most now ({} "
                "asked for{})",
                work, budget, cap, wanted, cap < wanted ? "; bf_bots_tick_budget 0 turns this off" : "");
  return std::min(cap, wanted);
}

// A bot out now, through the game's own removal of a player who left: the scoring's "player left", then the player
// manager's removal (its id and place freed, the player deleted). Its input is ours (Alloc): taken off the player
// first and freed after. The next bot in the list back.
#if defined(BF_DEV_TOOLS)
// BF_DEV_GONE_SOLDIERS=1 (tests): a bot taken out alive, its soldier watched for 20 s (still an object of its class,
// and where), to see what the game does with a living player's soldier when the player goes.
struct GoneSoldier {
  uint32_t soldier = 0, vtable = 0;
  Clock::time_point at{};
  int told = 0;
};
static std::vector<GoneSoldier> gone_soldiers;
#endif
static std::vector<Bot>::iterator RemoveBotNow(PPCContext& ctx, uint8_t* base, uint32_t manager,
                                               std::vector<Bot>::iterator it) {
  const uint32_t input = it->input, state = it->state;
#if defined(BF_DEV_TOOLS)
  if (static const bool watch = std::getenv("BF_DEV_GONE_SOLDIERS") != nullptr; watch)
    if (const uint32_t so = Load32(base, it->player + 288); so && Readable(so, 4))
      gone_soldiers.push_back({so, Load32(base, so), Clock::now(), 0});
#endif
  Store32(base, it->player + 280, 0);
  if (Load32(base, it->player + 288)) {  // alive (or its soldier not yet released): the game's own release first
    PPCContext release = ctx;
    release.r3.u64 = it->player;
    sub_8238EFC8(release, base);
  }
  if (const uint32_t scoring = Load32(base, kGameContext + 68); Readable(scoring, 16)) {
    PPCContext left = ctx;
    left.r3.u64 = scoring, left.r4.u64 = it->player;
    sub_82410950(left, base);
  }
  PPCContext call = ctx;
  call.r3.u64 = manager, call.r4.u64 = it->player;
  sub_82387FA0(call, base);
  if (input) REX_KERNEL_MEMORY()->SystemHeapFree(input);
  if (state) REX_KERNEL_MEMORY()->SystemHeapFree(state);
  g_bots_playing.store(std::max(0, g_bots_playing.load() - 1));
  return g.bots.erase(it);
}

// A join to a full player list (root cause A of the Community Night 1 crash report:
// Community Night #1 crashed at 12:23:10 on 4 Dec 2026, every player dropped). A connection's player is made by
// sub_82392658: the player manager's factory sub_82387EF0(manager, flag), which gives 0 when its list (+84) holds its
// capacity (+4, Game.MaxPlayerCount: 64, never raised, player ids being 6 bits), then the add sub_8238EFD8(manager,
// player, name) with no check for 0, which wrote the name into a player at 0. Bots take places in that list but no
// connection, and a backfill bot gave its place up only once dead: after a crash restart 32 bots joined at once, the
// players came back one a second, 31 bots were still alive at their spawns when the 32nd human was in, and the 65th
// entry got no player. Three guards:
//  - the factory, asked for a connection's player (not a bot's: MakeBot handles 0) with the list full, first takes a
//    bot out at once to make the place: one leaving already and dead first, then a dead one, then one leaving, then
//    any (the side with more players), never one made in the last 2 s;
//  - the game's own refusal of a connection (sub_823B59E0: "full", 3, past Network.MaxClientCount) also when the list
//    has no place for it: the players listed, plus the connections still loading (each takes a place when its player
//    is made), against the capacity, a bot counting as a place it can give up. A 64 server let 68 connections in
//    (its size + 4), so 64 players and a leaver still held (bf_server_ingame_timeout) could pass 64 with no bot at all.
//  - and, should the factory still give 0 (the backstop), the connection's join (sub_823AEF90) is not run: that player
//    waits on the loading screen (logged) instead of the server crashing.
REXCVAR_DEFINE_BOOL(bf_server_join_room_guard, true, "BF1943",
                    "Dedicated server: a player joining a full player list takes a bot's place at once, and a connection "
                    "with no place left is refused as full (false: the game's own, which crashed the server)");
namespace {
std::atomic<uint32_t> g_room_made{0}, g_refused_full{0}, g_join_skipped{0};
// The list's players and its capacity (0, 0 when not readable).
std::pair<uint32_t, uint32_t> ListAndCapacity(const uint8_t* base, uint32_t manager) {
  if (manager < 0x10000 || !Readable(manager, 92)) return {0, 0};
  const uint32_t begin = Load32(base, manager + 84), end = Load32(base, manager + 88), cap = Load32(base, manager + 4);
  if (end < begin || end - begin > uint32_t(bf1943::kPlayerListLimit) * 4 || cap == 0 || cap > 256) return {0, 0};
  return {(end - begin) / 4, cap};
}
}  // namespace

// Takes a bot out so a joining player gets its place (the factory's guard above). True when one went.
static bool MakeRoomForPlayer(PPCContext& ctx, uint8_t* base, uint32_t manager, uint32_t listed, uint32_t cap) {
  if (manager != g.manager || g.bots.empty()) return false;
  const auto now = Clock::now();
  int side[3] = {0, 0, 0};
  for (uint32_t p : ListedPlayers(base, manager)) {
    const uint32_t t = Readable(p, 0x40) ? Load32(base, p + 48) : 0;
    if (t == 1 || t == 2) ++side[t];
  }
  const int more = side[1] >= side[2] ? 1 : 2;
  auto it_best = g.bots.end();
  int best_rank = 99;
  for (auto it = g.bots.begin(); it != g.bots.end(); ++it) {
    if (!it->player || !Readable(it->player, 0x140) || now - it->made_at < std::chrono::seconds(2)) continue;
    const bool dead = !Load32(base, it->player + 288);
    int rank = it->leaving && dead ? 0 : dead ? 1 : it->leaving ? 2 : 3;
    if (rank >= 2 && int(Load32(base, it->player + 48)) != more) rank += 2;  // a living one: the bigger side's first
    if (rank < best_rank) best_rank = rank, it_best = it;
  }
  if (it_best == g.bots.end()) return false;
  const bool alive = Load32(base, it_best->player + 288) != 0;
  const uint32_t n = ++g_room_made;
  if (n <= 50 || n % 1000 == 0)
    REXLOG_INFO("BF bots: {} leaves at once{}: a player joins a full player list ({} of {} places; time {})",
                it_best->name, alive ? " (alive)" : "", listed, cap, n);
  RemoveBotNow(ctx, base, manager, it_best);
  return true;
}

REX_EXTERN(__imp__sub_82387EF0);
REX_HOOK_RAW(sub_82387EF0) {
  const uint32_t manager = ctx.r3.u32;
  if (REXCVAR_GET(server) && REXCVAR_GET(bf_server_join_room_guard) && !g.making) {
    const auto [listed, cap] = ListAndCapacity(base, manager);
    if (cap && listed >= cap) MakeRoomForPlayer(ctx, base, manager, listed, cap);
  }
  __imp__sub_82387EF0(ctx, base);
}

// The game's connection accept (sub_823B59E0(host, ...)): connections at host +520 to +524, the most at +828; each
// connection's player at +1712 once its join made one.
REX_EXTERN(__imp__sub_823B59E0);
REX_HOOK_RAW(sub_823B59E0) {
  if (REXCVAR_GET(server) && REXCVAR_GET(bf_server_join_room_guard)) {
    const uint32_t host = ctx.r3.u32;
    const auto [listed, cap] = ListAndCapacity(base, Load32(base, kGameContext + 40));
    if (cap && host >= 0x10000 && Readable(host, 832)) {
      const uint32_t begin = Load32(base, host + 520), end = Load32(base, host + 524);
      uint32_t loading = 0;
      if (end >= begin && end - begin <= 1024 && Readable(begin, end - begin))
        for (uint32_t at = begin; at < end; at += 4)
          if (const uint32_t c = Load32(base, at); Readable(c, 1716) && !Load32(base, c + 1712)) ++loading;
      const int bots = g_bots_playing.load(std::memory_order_relaxed);
      const int places = int(cap) - int(listed) - int(loading);  // left for this connection
      if (places < 1 && places + bots < 1) {
        const uint32_t n = ++g_refused_full;
        if (n <= 50 || n % 1000 == 0)
          REXLOG_WARN("BF server: a connection refused as full: the player list has no place for it ({} listed, {} "
                      "loading, {} places, {} bots; time {})",
                      listed, loading, cap, bots, n);
        ctx.r3.u64 = 3;  // the game's own answer for a full server
        return;
      }
    }
  }
  __imp__sub_823B59E0(ctx, base);
}

REX_EXTERN(__imp__sub_823AEF90);
REX_HOOK_RAW(sub_823AEF90) {
  const uint32_t connection = ctx.r3.u32;
  if (REXCVAR_GET(server) && REXCVAR_GET(bf_server_join_room_guard) && connection >= 0x10000 &&
      Readable(connection, 1716) && !Load32(base, connection + 1712)) {
    const uint32_t manager = Load32(base, kGameContext + 40);
    auto [listed, cap] = ListAndCapacity(base, manager);
    if (cap && listed >= cap && !g.making && MakeRoomForPlayer(ctx, base, manager, listed, cap))
      std::tie(listed, cap) = ListAndCapacity(base, manager);
    if (cap && listed >= cap) {
      const uint32_t n = ++g_join_skipped;
      if (n <= 50 || n % 1000 == 0)
        REXLOG_WARN("BF server: a player's join held: the player list is full ({} of {} places, no bot to make room; "
                    "connection {:08X}; time {})",
                    listed, cap, connection, n);
      return;
    }
  }
  __imp__sub_823AEF90(ctx, base);
}

// Bots after a server start (TekRantGaming's Community Night 1, 4 Dec 2026: after each crash restart 32 bots took the
// empty server at once while its players were still coming back, and the list filled before they could leave): no
// bot is made in the first bf_bots_start_grace seconds of the server's run, so the players coming back take their
// places first and the bots fill what is left. 0: at once, as before.
REXCVAR_DEFINE_DOUBLE(bf_bots_start_grace, 75.0, "BF1943/Server",
                      "Dedicated server: seconds after the server starts before any bot joins (players coming back after "
                      "a restart first)");

#include <bf/reborn/game/bots_board.inc>  // ours

static void BotsTickImpl(PPCContext& ctx, uint8_t* base) {
  g.base = base;
  const int wanted = WantedBots();
  const auto now = Clock::now();
  TickPositions();
  g.searches_left = kSearchesPerTick;
  static Clock::time_point last = now;
  const double dt = std::clamp(std::chrono::duration<double>(now - last).count(), 0.0, 0.1);
  last = now;
  const uint32_t manager = Manager(base);
  if (!manager) return;
  if (manager != g.manager) {  // a new manager: a new game; nothing of ours is in it
    g.manager = manager;
    g.bots.clear();
  }
  if (!g.level_seen) {
    size_t n;
    {
      std::lock_guard lock(g.mutex);
      n = g.spawns.size();
    }
    if (!n) return;
    g.level_seen = true, g.level_at = now;
    REXLOG_INFO("BF bots: a level with {} soldier spawn points; {} bots in 10 s", n, wanted);
  }
  if (now - g.level_at < std::chrono::seconds(menu_scene::On() ? 4 : 10)) return;  // ours: the menu waits for its soldier
  if (g.scanned_manager != manager) {
    // The level's kits and flags: scanned on a thread of their own (the optimization pass: the scans of guest memory
    // held the server's tick for about 2.3 s at each level's start); the bots wait for them.
    struct LevelScan {
      uint32_t manager = 0;
      std::map<uint32_t, std::vector<uint32_t>> kits;
      std::vector<Flag> flags;
      std::shared_ptr<LevelFiles> files;  // the level's bot files, read ahead (LevelFiles)
      std::atomic<bool> done{false};
    };
    static std::shared_ptr<LevelScan> scan;
    if (!scan || scan->manager != manager) {
      scan = std::make_shared<LevelScan>();
      scan->manager = manager;
      // The map the load below will take, if the rotation names it already (else its files are read there).
      std::string next = CurrentMapTitle();
      if (next == learn.map) next.clear();  // (the same map: nothing loaded)
      // BF_BOTS_LOAD_ON_TICK=1: read on the tick as before (an A/B of the read-ahead on one build).
      static const bool on_tick = std::getenv("BF_BOTS_LOAD_ON_TICK") && *std::getenv("BF_BOTS_LOAD_ON_TICK") == '1';
      if (on_tick) next.clear();
      std::thread([base, s = scan, next, dir = BotsDir()] {
        const auto t0 = Clock::now();
        ScanTeams(base, s->kits);
        ScanFlags(base, s->flags);
        REXLOG_INFO("BF bots: the level's kits and flags found in {:.0f} ms (on a thread of its own)",
                    std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
        if (!next.empty()) {
          s->files = ReadLevelFiles(next, dir);
          REXLOG_INFO("BF bots: {}'s bot files read in {:.0f} ms (on the same thread)", next, s->files->ms);
        }
        s->done = true;
      }).detach();
    }
    if (!scan->done) return;
    g.team_kits = scan->kits;
    g.flags = scan->flags;
    std::shared_ptr<LevelFiles> files = scan->files;
    scan.reset();
    // The kits of the live TeamData (LiveTeamKits above) in place of the scan's, which can find one left in freed
    // memory; the scan's only when no constructor was seen. Both logged, to tell them apart.
    {
      std::string where;
      const auto live = LiveTeamKits(base, &where);
      auto list = [](const std::map<uint32_t, std::vector<uint32_t>>& m) {
        std::string s;
        for (const auto& [team, kits] : m) {
          s += fmt::format(" team {}:", team);
          for (uint32_t k : kits) s += fmt::format(" {:08X}", k);
        }
        return s;
      };
      if (live.empty()) {
        REXLOG_WARN("BF bots: no live TeamData seen ({}): the scan's kits{}", where.empty() ? "none" : where,
                    list(g.team_kits));
      } else {
        REXLOG_INFO("BF bots: kits of the live TeamData ({}):{}; the scan's{}{}", where, list(live), list(g.team_kits),
                    live == g.team_kits ? " (the same)" : ": the scan's not taken");
        g.team_kits = live;
      }
      // The soldier data's vtable, when every kit's agrees (the first level's, kept: the class does not change).
      if (!g.soldier_data_vtable) {
        std::set<uint32_t> vtables;
        for (const auto& [team, kits] : g.team_kits)
          for (uint32_t k : kits)
            if (const uint32_t data = Readable(k, 0x40) ? Load32(base, k + 0x3C) : 0; Readable(data, 4))
              vtables.insert(Load32(base, data));
        if (vtables.size() == 1 && InImage(*vtables.begin())) g.soldier_data_vtable = *vtables.begin();
      }
      REXLOG_INFO("BF bots: the level's kits and their soldier data:{} (the soldier data's vtable {:08X})",
                  KitsText(base, g.team_kits), g.soldier_data_vtable);
      for (const auto& [team, kits] : g.team_kits)
        for (uint32_t k : kits)
          if (const uint32_t data = Readable(k, 0x40) ? Load32(base, k + 0x3C) : 0; data)
            REXLOG_INFO("BF bots: kit {} weapons:{}", GuestText(base, Load32(base, k + 0x0C), Load32(base, k + 0x10)),
                        WeaponsOf(base, data).text);
    }
    g.scanned_manager = manager;
    // What earlier matches learned here: by the map's title (the rotation's), else its first flag's name.
    std::string map = CurrentMapTitle();
    g.sit_out = SitsOut(map, g.flags);
    if (Airborne() && !bf1943::xmas_coral::BotsFly())
      REXLOG_INFO("BF bots: Air Superiority ({}): the bots fly", map.empty() ? "by its flag" : map);
    else if (g.sit_out && bf1943::xmas_coral::BotsFly())
      REXLOG_INFO("BF bots: Air Superiority ({}): Santa's Air Raid is on, the bots fly", map.empty() ? "by its flag" : map);
    else if (g.sit_out)
      REXLOG_INFO("BF bots: Air Superiority ({}): the bots sit this level out, they cannot fly",
                  map.empty() ? "no rotation, by its flag" : map);
    if (map.empty() && !g.flags.empty()) map = g.flags.front().name;
    // Ours: Air Superiority and Rush on an island have its title, and the walking data of the Conquest there stays as it is.
    const bool frozen = LastLevelFolder() == bf1943::frozen::kFolder, keeps = frozen || bf::reborn::air_levels::of_folder(LastLevelFolder()) || bf::reborn::rush::map_of(LastLevelFolder());
    if (!map.empty() && (map != learn.map || keeps != g_learn_frozen)) {
      // Each part's time in the log (the server optimisation run of 14 Dec 2026: this block held the server's tick for
      // 115-133 ms at each level change).
      const auto t_save = Clock::now();
      if (learn.dirty) SaveLearned();
      ShareLearned("level change");
      const auto t_load = Clock::now();
      // The level's water height known from the start: the server has no water mesh (a player's game logs it, "BF
      // level <name>: its water at ..."), and until a bot stood near the water the mapping took the seabed within a
      // step's reach for ground (run botrot2: Guadalcanal's scan box all ground, its sea included).
      if (const float known = KnownWater(MapFileName(map)); known > nav.water) nav.water = known;
      g_learn_frozen = keeps;  // (before the loads: they save nothing then)
      if (sea::Is(map) && !(files && files->map == map)) files = ReadLevelFiles(map, BotsDir());  // ours
      sea::chart = files && files->map == map ? files->chart : nullptr;
      kSwimCost = sea::Spread() ? 30.0f : 10.0f;
      if (sea::On())
        REXLOG_INFO("BF bots sea: {} bodies of land, {} boats' places of 8 m open, worked out in {:.0f} ms", sea::chart->lands,
                    std::count_if(sea::chart->room.begin(), sea::chart->room.end(), [](uint8_t r) { return r != 0; }), sea::chart->ms);
      LoadLearned(map, files.get());
      const auto t_grid = Clock::now();
      LoadGrid(files.get());
      const auto t_style = Clock::now();
      LoadStyle();
      const auto t_mesh = Clock::now();
      LoadNavMesh(map, files.get());
      if (frozen) FreezeLagoon();
      recent_deaths[0].clear(), recent_deaths[1].clear(), recent_fire[0].clear(), recent_fire[1].clear();
      auto ms = [](Clock::time_point a, Clock::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
      REXLOG_INFO("BF bots: level change to {} took {:.1f} ms on the tick{}: the old map's save {:.1f}, learned {:.1f}, "
                  "grid {:.1f}, style {:.1f}, navmesh {:.1f}",
                  map, ms(t_save, Clock::now()), files && files->map == map ? " (its files read ahead)" : "", ms(t_save, t_load), ms(t_load, t_grid), ms(t_grid, t_style),
                  ms(t_style, t_mesh), ms(t_mesh, Clock::now()));
    }
  }
#if defined(BF_DEV_TOOLS)
  for (auto gs = gone_soldiers.begin(); gs != gone_soldiers.end();) {
    const double age = std::chrono::duration<double>(now - gs->at).count();
    const int step = age >= 20 ? 3 : age >= 5 ? 2 : age >= 1 ? 1 : 0;
    if (step > gs->told) {
      gs->told = step;
      const bool there = Readable(gs->soldier, 4) && Load32(base, gs->soldier) == gs->vtable;
      float at[3] = {};
      const bool placed = there && Position(ctx, base, gs->soldier, at);
      REXLOG_INFO("BF dev: the soldier {:08X} of a bot taken out alive, {:.0f} s after: {}{}", gs->soldier, age,
                  there ? "still an object of its class" : "gone (its class's vtable no longer there)",
                  placed ? fmt::format(", at {:.1f} {:.1f} {:.1f}", at[0], at[1], at[2]) : std::string());
    }
    gs = gs->told >= 3 ? gone_soldiers.erase(gs) : std::next(gs);
  }
  // BF_DEV_SHARED_ID_TEST=1 (above): 40 s into the level the first bot is taken out, 30 s later the second (each
  // through the game's removal, alive or not), as a player's two players' teardowns.
  if (static const bool shared_test = std::getenv("BF_DEV_SHARED_ID_TEST") != nullptr; shared_test) {
    static int step = 0;
    const auto since = now - g.level_at;
    const int want_index = step == 0 && since > std::chrono::seconds(40) ? 0 : step == 1 && since > std::chrono::seconds(70) ? 1 : -1;
    if (want_index >= 0)
      for (auto it = g.bots.begin(); it != g.bots.end(); ++it)
        if (it->index == want_index) {
          REXLOG_INFO("BF dev: {} (index {}, id {:08X}{:08X}) taken out (BF_DEV_SHARED_ID_TEST step {})", it->name,
                      it->index, Load32(base, it->player + 0x28), Load32(base, it->player + 0x2C), step + 1);
          RemoveBotNow(ctx, base, manager, it);
          ++step;
          break;
        }
  }
#endif
  // Bots still listed (a player the game dropped is no longer ours to drive).
  std::vector<uint32_t> listed = ListedPlayers(base, manager);
  bool removed = false;
  for (auto it = g.bots.begin(); it != g.bots.end();) {
    if (std::find(listed.begin(), listed.end(), it->player) == listed.end()) {
      REXLOG_INFO("BF bots: {} is no longer in the player list", it->name);
      it = g.bots.erase(it);
    } else if (it->wedged && Load32(base, it->player + 288)) {
      // Ours: held fast for a minute, in spite of the knife, the side steps and three walks back. Its life is ended by the
      // game's own suicide (no score or stats), as a player's would be who presses "respawn", and it comes back elsewhere.
      const uint32_t soldier = Load32(base, it->player + 288);
      it->wedged = false, it->pin_level = 0, it->pin_since = {};
      REXLOG_INFO("BF bots: {} is held fast at {:.1f} {:.1f} {:.1f} for a minute: it ends its life to come back elsewhere", it->name,
                  it->pin_at[0], it->pin_at[1], it->pin_at[2]);
      bf1943::server_stats::ModeKill mode_kill;
      PPCContext call = ctx;
      call.r3.u64 = soldier;
      bf::reborn::rush::spare_ticket(true);  // (ours: in Rush the attackers pay a ticket for each death, but not for this one)
      sub_82303A68(call, base);
      if (bf::reborn::rush::spare_ticket(false)) REXLOG_INFO("BF bots rush: {}'s end takes no ticket", it->name);
      ++it;
    } else if (it->leaving && Load32(base, it->player + 288)) {
      // Leaving, still alive (opt-server, 14 Dec 2026, F3): a bot that does not die (a pilot circling, one stuck or out of
      // the fight) held its place, and the evening behind it, for as long as it lived. After kLeaveAliveSeconds its life
      // is ended by the game's own suicide (no score or stats: server_stats::ModeKill), and it leaves next tick.
      constexpr int kLeaveAliveSeconds = 45;
      if (it->leave_seen == Clock::time_point{}) it->leave_seen = now;
      if (!it->leave_ended && now - it->leave_seen > std::chrono::seconds(kLeaveAliveSeconds)) {
        it->leave_ended = true;
        const uint32_t soldier = Load32(base, it->player + 288);
        REXLOG_INFO("BF bots: {} still alive {} s after it was told to leave: its life ended for it to go", it->name,
                    kLeaveAliveSeconds);
        bf1943::server_stats::ModeKill mode_kill;
        PPCContext call = ctx;
        call.r3.u64 = soldier;
        sub_82303A68(call, base);
      }
      ++it;
    } else if (it->leaving && !Load32(base, it->player + 288)) {
      // Backfill: out through the game's own removal, as a player who left; dead, so no soldier of its own is left
      // behind. Its input is ours (Alloc): taken off the player first and freed after.
      REXLOG_INFO("BF bots: {} leaves ({})", it->name,
                  SitOutNow() ? "the bots sit this level out" : it->evening ? "to even the teams" : "room for a player");
      it = RemoveBotNow(ctx, base, manager, it);
      removed = true;
    } else {
      ++it;
    }
  }
  // (A bot that left is no longer listed: the list read again, or it would count as a human now.)
  if (removed) listed = ListedPlayers(base, manager);
  // As many as asked for, within the room the humans leave (the user's match of 19 Nov 2026: 23 bots and the player
  // made 24, the US side was full and the 23rd bot got no team and never spawned); each on the side with fewer players
  // as it joins (the humans' sides counted too).
  {
    int humans = 0, side[3] = {0, 0, 0};
    for (uint32_t p : listed) {
      if (!IsBot(p)) ++humans;
      const uint32_t t = Load32(base, p + 48);
      if (t == 1 || t == 2) ++side[t];
    }
    g.humans = humans;
    humans_now.store(humans, std::memory_order_relaxed);
    humans_at.store(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count(),
                    std::memory_order_relaxed);
    // Backfill (TekRantGaming, 20 Nov 2026: "when a player joins, they'll replace a bot that's in the game, and when
    // a player leaves, a bot will fill their slot"): the bots take the room the humans leave but kBackfillSpare slots,
    // so a joining player always gets in and gets a team; past that, bots leave (the side with more players first).
    int room = std::max(0, int(REXCVAR_GET(bf_gm_max_players)) - humans - kBackfillSpare);
    if (const int total = REXCVAR_GET(bf_bots_total); total > 0) room = std::min(room, std::max(0, total - humans));
    const int target = SitOutNow() ? 0 : std::min({wanted, room, BotsLoadCap(wanted)});
    {
      int staying = 0;
      for (const Bot& b : g.bots) staying += b.leaving ? 0 : 1;
      while (staying > target) {
        // The side with more players gives one up: a dead bot first (it leaves at once), else a living one (when it
        // next dies; until then it plays on).
        const int more = side[1] >= side[2] ? 1 : 2;
        Bot* pick = nullptr;
        for (Bot& b : g.bots) {
          if (b.leaving || int(Load32(base, b.player + 48)) != more) continue;
          if (!pick || (!Load32(base, b.player + 288) && Load32(base, pick->player + 288))) pick = &b;
        }
        if (!pick)
          for (Bot& b : g.bots)
            if (!b.leaving) {
              pick = &b;
              break;
            }
        if (!pick) break;
        pick->leaving = true;
        --side[int(Load32(base, pick->player + 48)) == 2 ? 2 : 1];
        --staying;
        if (!SitOutNow())
          REXLOG_INFO("BF bots: {} will leave for a player ({} humans, {} bots wanted, room for {})", pick->name, humans,
                      wanted, target);
      }
      // A player left again: a bot that was leaving and is still here stays after all.
      for (Bot& b : g.bots)
        if (b.leaving && !b.evening && staying < target) {
          b.leaving = false, b.leave_seen = {}, b.leave_ended = false, ++staying;
          REXLOG_INFO("BF bots: {} stays after all (a player left)", b.name);
        }
    }
    static int told = -1;
    if (!SitOutNow() && target < wanted && told != target) {
      told = target;
      REXLOG_INFO("BF bots: {} wanted, room for {} beside {} human player(s) ({} at most)", wanted, target, humans,
                  REXCVAR_GET(bf_gm_max_players));
    }
    // Even teams (TekRantGaming, 27 Nov 2026, hotfix 0.4.8.1: "one team can have lots of real players, and the other
    // team can have like 3 real players and the rest filled by bots. We need to be able to team balance between real
    // players and bots as well"): team balance (team_balance.cpp) evens the real players; the bots keep the totals even.
    // A side with 2 or more players more than the other gives up one bot (a dead one first, else one at its next
    // death), and the fill below puts a new bot on the other side once it has left. One at a time.
    // Only with real players on (the bots wait otherwise), at most one every 10 s, and never a bot that has not
    // spawned yet (test bal1: one taken out in the tick it was made crashed the server in the game's removal).
    if (!SitOutNow() && !menu_scene::On() && humans > 0 && now - g.evened_at >= std::chrono::seconds(10)) {
      bool pending = false;
      for (const Bot& b : g.bots) pending = pending || (b.leaving && b.evening);
      if (!pending && std::abs(side[1] - side[2]) >= 2) {
        const int more = side[1] > side[2] ? 1 : 2;
        Bot* pick = nullptr;
        for (Bot& b : g.bots) {
          if (b.leaving || b.life_at == Clock::time_point{} || int(Load32(base, b.player + 48)) != more) continue;
          if (!pick || (!Load32(base, b.player + 288) && Load32(base, pick->player + 288))) pick = &b;
        }
        if (pick) {
          pick->leaving = true, pick->evening = true, g.evened_at = now;
          REXLOG_INFO("BF bots: {} will leave to even the teams ({} US, {} Japan); a bot joins {} in its place", pick->name,
                      side[1], side[2], more == 1 ? "Japan" : "the US");
        }
      }
    }
    // The start's grace (bf_bots_start_grace, above): no bot made yet, from the server's first tick here.
    static const Clock::time_point started = now;
    const double grace = REXCVAR_GET(bf_bots_start_grace);
    const bool in_grace = grace > 0 && now - started < std::chrono::milliseconds(int64_t(grace * 1000));
    static bool grace_told = false;
    if (in_grace && !grace_told && int(g.bots.size()) < target) {
      grace_told = true;
      REXLOG_INFO("BF bots: the first bots join {:.0f} s after the server's start (bf_bots_start_grace): players coming "
                  "back after a restart take their places first", grace);
    }
    // No bot asked for while the player list holds its capacity (a player took a bot's place: the room guard above
    // gave it one; offline, a 2 place test asked again every tick, "made no player ... (full?)" 60 times a second).
    const auto [in_list, list_cap] = ListAndCapacity(base, manager);
    const bool list_full = list_cap && in_list >= list_cap;
    RenameForSides(ctx, base, listed);  // ours
    while (!in_grace && !list_full && int(g.bots.size()) < target) {  // (the leaving ones are counted: they are still in the list)
      int team = side[1] <= side[2] || menu_scene::On() ? 1 : 2;
#if defined(BF_DEV_TOOLS)
      if (const char* st = std::getenv("BF_BOT_SCENARIO_TEAM"); st && (*st == '1' || *st == '2')) team = *st - '0';
      // BF_BOT_SCENARIO_ENEMY=1: the stand-in (the second bot) on the other side, a real enemy (it spawns at the
      // observer's side's points all the same: below), so a trial's hits count whatever the friendly fire rules.
      if (std::getenv("BF_BOT_SCENARIO_ENEMY") && g.bots.size() == 1) team = 3 - team;
#endif
      g.making = true;
      const bool made = MakeBot(ctx, base, manager, int(g.bots.size()), team, listed);
      g.making = false;
      if (!made) break;
      ++side[team];
    }
  }
#if defined(BF_DEV_TOOLS)
  {  // BF_BOT_VEHLOG=1 (tests): the level's vehicles, their places and seats, every 20 s.
    static const bool dev = std::getenv("BF_BOT_VEHLOG") != nullptr;
    static Clock::time_point logged{};
    if (dev && now - logged > std::chrono::seconds(20)) {
      logged = now;
      std::vector<uint32_t> vs;
      {
        std::lock_guard lock(g.mutex);
        vs.assign(g.vehicles.begin(), g.vehicles.end());
      }
      for (uint32_t v : vs) {
        float at[3] = {};
        Position(ctx, base, v, at);
        const uint32_t n = SeatCount(ctx, base, v);
        std::string seats;
        for (uint32_t i = 0; i < n; ++i) seats += SeatPlayer(base, v, i) ? " taken" : " free";
        REXLOG_INFO("BF bots vehicle: {:08X} {} at {:.1f} {:.1f} {:.1f}, {} seats:{}", v, VehicleName(base, v), at[0],
                    at[1], at[2], n, seats);
      }
    }
  }
#endif
  if (menu_scene::On()) nav.scan_started = nav.scan_done = true;  // nobody walks there
  nav.rays_left = kRaysPerTick;
  nav.ray_deadline = {};  // no grid rays until the thinking's budget below (the scan has its own)
  // What every soldier shows the others this tick (Perceive), and the sight rays' time for this tick. Not while the bots
  // wait on an empty server (below): nothing looks then.
  {
    static const bool alone = std::getenv("BF_BOTS_PLAY_ALONE") && *std::getenv("BF_BOTS_PLAY_ALONE") == '1';
    if (g.humans > 0 || alone || REXCVAR_GET(bf_bots_play_alone)) BuildActors(ctx, base, listed, now), fresh::rushing::tick = &ctx, fresh::DealJobs(base, now);
    else actors.clear(), fresh::rushing::Rest();
  }
  g_sight_ms_left = fresh::SightBudget(kSightMsPerTick);
#if defined(BF_DEV_TOOLS)
  // BF_BOT_DAMAGE_LOG: the soldiers' class (vtable) and its methods round slot 50 (+0xC8, the vehicle's damage handler
  // sub_82316018 in ServerVehicleEntity's vtable 0x82013068), once per vtable: where a soldier takes its hits.
  if (static const bool dmg_log = std::getenv("BF_BOT_DAMAGE_LOG") != nullptr; dmg_log) {
    static std::set<uint32_t> told;
    for (const Bot& b : g.bots) {
      const uint32_t so = Readable(b.player, 0x140) ? Load32(base, b.player + 288) : 0;
      const uint32_t vt = so && Readable(so, 4) ? Load32(base, so) : 0;
      if (!vt || !Readable(vt, 0x200) || !told.insert(vt).second) continue;
      std::string m;
      for (uint32_t o = 0xB0; o <= 0xE0; o += 4) m += fmt::format(" +{:X}={:08X}", o, Load32(base, vt + o));
      REXLOG_INFO("BF bots dmg: soldier vtable {:08X}:{}", vt, m);
    }
  }
#endif
  static Clock::time_point ray_log{};
  if (now - ray_log > std::chrono::seconds(60)) {
    if (ray_log != Clock::time_point{})
      REXLOG_INFO("BF bots: {} ray tests in 60 s, {:.3f} ms each; {} grid cells known", g.rays,
                  g.rays ? g.ray_ms / double(g.rays) : 0.0, nav.cells.size());
    ray_log = now, g.rays = 0, g.ray_ms = 0;
  }
  // BF_BOT_INPUTLOG=1 (tests): each human's input as it changes, its digital concepts (the bits set) and its analog
  // ones not at rest: which concept each button is, for the bots' own crouch, zoom, reload and the style's measures.
  static const bool input_log = [] {
    const char* v = std::getenv("BF_BOT_INPUTLOG");
    return v && *v == '1';
  }();
  if (input_log) {
    static std::map<uint32_t, std::string> last_input;
    for (uint32_t p : listed) {
      if (IsBot(p) || !Readable(p, 0x140)) continue;
      const uint32_t in = Load32(base, p + 280), st = in && Readable(in, 360) ? Load32(base, in + 352) : 0;
      if (!st || !Readable(st, 176)) continue;
      std::string what;
      for (int c = 0; c < 64; ++c)
        if (base[st + 120 + 7 - c / 8] & (1 << (c % 8))) what += fmt::format(" d{}", c);
      for (int c = 0; c < 8; ++c) {
        const float v = LoadF(base, st + 8 + 4 * c);
        if (std::fabs(v) > 0.2f) what += fmt::format(" a{}={:.1f}", c, v);
      }
      // (and the weapon in its hands, HeldWeapon: which press brings out, throws or sets off what)
      const std::string held = HeldWeapon(base, Load32(base, p + 288));
      if (!held.empty()) what += fmt::format(" held '{}'", held);
      if (what != last_input[p]) {
        last_input[p] = what;
        REXLOG_INFO("BF bots input: {} {}", PlayerName(base, p), what.empty() ? "(rest)" : what);
      }
    }
  }
  // Learning from the match (Learned): every soldier on foot's walk (a human's counts 1, a bot's 0.5), and a
  // human's trail of the last 90 s and its waits near enemies.
  const auto learn_t0 = Clock::now();
  struct Seen {
    float pos[3];
    int side;
    bool human;
  };
  std::vector<Seen> seen;
  std::map<uint32_t, size_t> seen_of;
  for (uint32_t p : listed) {
    if (!Readable(p, 0x140)) continue;
    const uint32_t so = Load32(base, p + 288);
    Seen s{{}, int(Load32(base, p + 48)), !IsBot(p)};
    if (!so || Load32(base, p + 312) != so || !CachedPosition(ctx, base, so, s.pos)) continue;
    seen_of[p] = seen.size();
    seen.push_back(s);
  }
  static std::map<uint32_t, std::array<float, 3>> walked;
  static std::map<uint32_t, std::deque<std::pair<Clock::time_point, uint64_t>>> trails;
  static std::map<uint32_t, double> still;
  for (auto it = walked.begin(); it != walked.end();) it = seen_of.count(it->first) ? std::next(it) : walked.erase(it);
  for (const auto& [p, i] : seen_of) {
    const Seen& me = seen[i];
    auto& trail = trails[p];
    while (!trail.empty() && now - trail.front().first > std::chrono::seconds(90)) trail.pop_front();
    auto it = walked.find(p);
    if (it == walked.end()) {
      walked[p] = {me.pos[0], me.pos[1], me.pos[2]};
      continue;
    }
    const float moved = Dist2D(it->second.data(), me.pos);
    if (me.human) {
      NoteSharePlayer(base, p);  // (the hand-off's count of players: a hash, in memory only)
      // The style: its time on foot, sprinting, still, firing (and with the sights), its bursts, attacking or
      // defending (the nearest flag within 40 m its side holds or not), and its kit at each spawn.
      static std::map<uint32_t, double> firing;
      static std::map<uint32_t, uint32_t> last_soldier;
      const uint32_t in = Load32(base, p + 280), st = in && Readable(in, 360) ? Load32(base, in + 352) : 0;
      const bool fire = st && Readable(st, 176) && LoadF(base, st + 8 + 4 * 7) > 0.5f;
      const bool sights = st && Readable(st, 176) && (base[st + 126] & 0x08);
      style_match.time += dt;
      // Speed over half second windows (a player's position comes with its game's messages, not every tick: per tick
      // a walk looked like a sprint, run bots_learn5): faster than 5.8 m/s sprinting, slower than 0.3 m/s still.
      static std::map<uint32_t, std::array<double, 3>> window;  // distance, time, firing time
      static std::map<uint32_t, std::array<float, 3>> last_pos;  // this tick's step (the walk's point lags behind)
      auto lp = last_pos.find(p);
      const float step = lp == last_pos.end() ? 0.0f : std::min(Dist2D(lp->second.data(), me.pos), 10.0f);
      last_pos[p] = {me.pos[0], me.pos[1], me.pos[2]};
      auto& w = window[p];
      w[0] += step, w[1] += dt, w[2] += fire ? dt : 0.0;
      if (w[1] >= 0.5) {
        const double speed = w[0] / w[1];
        if (speed > 5.8) style_match.sprint += w[1];
        if (speed < 0.3 && w[2] == 0) style_match.still += w[1];
        w = {0, 0, 0};
      }
      if (fire) style_match.fire += dt, firing[p] += dt;
      if (fire && sights) style_match.ads += dt;
      if (!fire && firing[p] > 0) style_match.bursts += 1, style_match.burst_time += std::min(firing[p], 3.0), firing[p] = 0;
      int near_flag = -1;
      float near_d = 40.0f;
      for (size_t f = 0; f < g.flags.size(); ++f)
        if (g.flags[f].takeable && Dist2D(g.flags[f].pos, me.pos) < near_d)
          near_d = Dist2D(g.flags[f].pos, me.pos), near_flag = int(f);
      if (near_flag >= 0) (FlagOwner(base, g.flags[near_flag]) == me.side ? style_match.defend : style_match.attack) += dt;
      const uint32_t so = Load32(base, p + 288);
      if (so != last_soldier[p]) {
        last_soldier[p] = so;
        const auto kits = g.team_kits.find(uint32_t(me.side));
        if (kits != g.team_kits.end())
          for (size_t k = 0; k < kits->second.size() && k < 3; ++k)
            if (Load32(base, kits->second[k] + 0x3C) == Load32(base, p + 500)) {
              style_match.kit[k] += 1;
              if (kits->second.size() == 3) human_class[p] = int(k);
            }
      }
      // Waiting: still for 3 s and more with an enemy within 60 m.
      still[p] = moved < 0.05f ? still[p] + dt : 0.0;
      if (still[p] > 3.0 && (me.side == 1 || me.side == 2)) {
        bool enemy_near = false;
        for (const Seen& o : seen)
          if (o.side != me.side && (o.side == 1 || o.side == 2) && Dist2D(o.pos, me.pos) < 60.0f) enemy_near = true;
        if (enemy_near)
          Note([&](Learned& l) { l.waits[me.side - 1][CellKey(CellOf(me.pos[0]), CellOf(me.pos[2]))] += float(dt); });
      }
    }
    if (moved < 0.3f) continue;  // standing: keep the last point
    if (moved < 12.0f && std::fabs(me.pos[1] - it->second[1]) < 3.0f)  // a walk, not a spawn or a fall
      LearnWalk(it->second.data(), me.pos, me.human ? 1.0f : 0.5f, me.human ? &trail : nullptr);
    it->second = {me.pos[0], me.pos[1], me.pos[2]};
  }
  // The humans in vehicles: time in each vehicle and seat, and where it went (a sample every half second).
  {
    static std::map<uint32_t, Clock::time_point> sampled;
    for (uint32_t p : listed) {
      if (IsBot(p) || !Readable(p, 0x140)) continue;
      uint32_t veh = 0;
      const std::string key = VehicleKey(base, p, &veh);
      if (key.empty()) continue;
      Note([&](Learned& l) { l.vehicles[key].time += dt; });
      if (now - sampled[p] < std::chrono::milliseconds(500)) continue;
      sampled[p] = now;
      float at[3];
      if (!Position(ctx, base, veh, at)) continue;
      Note([&](Learned& l) {
        auto& c = l.vehicles[key].cells[CellKey(CellOf(at[0]), CellOf(at[2]))];
        c.first += at[1], c.second += 1;
      });
      static std::set<std::string> told;
      if (told.insert(key).second) REXLOG_INFO("BF bots: a player in {} (learning its way)", key);
    }
  }
  cost.learn += std::chrono::duration<double, std::milli>(Clock::now() - learn_t0).count();
  {
    CostTimer t(&cost.save);
    if (learn.dirty && now - learn.saved_at > std::chrono::seconds(20)) StartSave();
    SaveStep(false);  // a share of a save under way
  }
  if (REXCVAR_GET(bf_bots_share) &&
      now - shared_at > std::chrono::minutes(std::max(1, REXCVAR_GET(bf_bots_share_minutes)))) {
    CostTimer t(&cost.save);
    ShareLearned("every " + std::to_string(std::max(1, REXCVAR_GET(bf_bots_share_minutes))) + " minutes");
  }
  // The level's scan: once the water's height is known (a bot's physics), from every spawn point and flag.
  {
    uint32_t any_soldier = 0;
    for (const Bot& b : g.bots)
      if (const uint32_t so = Load32(base, b.player + 288)) {
        any_soldier = so;
        const uint32_t phys = Load32(base, so + 304);
        NoteWater(base, phys);
        break;
      }
    if (!nav.scan_started && !nav.scan_done && any_soldier && !learn.map.empty()) {
      nav.scan_started = true, nav.scan_began = now;
      nav.scanned.clear();  // a scan loaded in part: walked again from the start (its cells known: few rays)
      std::vector<uint32_t> spawns;
      {
        std::lock_guard lock(g.mutex);
        spawns.assign(g.spawns.begin(), g.spawns.end());
      }
      for (uint32_t e : spawns) {
        float at[3];
        if (Readable(e, 0x100) && Load32(base, e) == kSoldierSpawnVtable && Position(ctx, base, e, at)) ScanFrom(at);
      }
      for (const Flag& f : g.flags) ScanFrom(f.pos);
      for (const auto& [k, y] : learn.walk_y) {  // the cells already known go on from where they are
        if (nav.scanned.insert(k).second) nav.scan.push_back(k);
      }
      REXLOG_INFO("BF bots: mapping the level from {} places (water at {:.1f})", nav.scan.size(), nav.water);
    }
    static Clock::time_point grid_saved{};
    bool scanned;
    {
      CostTimer t(&cost.scan);
      scanned = ScanTick(ctx, base, any_soldier, g.humans > 0 ? kScanMsPlayed : kScanMsAlone);
    }
#if defined(BF_DEV_TOOLS)
    NavBuildTick(ctx, base, any_soldier, now);  // (BF_BOT_NAVBUILD=1 only)
#endif
    if (scanned && now - grid_saved > std::chrono::seconds(60)) {
      grid_saved = now;
      CostTimer t(&cost.save);
      SaveGrid();
      REXLOG_INFO("BF bots: mapping: {} cells known, {} to look at", nav.cells.size(), nav.scan.size());
    }
    CostTimer t(&cost.scan);
    field::Tick(learn.map);  // the ways to the flags over the whole level (its snapshot here, the work on a thread)
  }
  // Squads (the plan's step 2d; the vehicle bindings session for the user, 18 Nov 2026: "make bots join the game's own
  // squads ... so a human player ends up in a squad with bots"). The game's team pick looks only for an open squad
  // (sub_82394FE0) and makes one only for a player with +592 and +596 set, which a bot has not: every bot stayed in
  // squad 24 (none), and so did the players. Every 2 s: a bot in no squad goes into a squad of its side with room (4
  // a squad: TeamData's MaxPlayersPerSquad), one with a human first, then one with bots, else a squad no one uses; a
  // human in no squad goes into a squad of its side with bots and leads it (bf_bots_squad_humans, off by default:
  // players choose their own, and bots fill a squad a player made first). A squad with a human in it is led by a human:
  // a player who joins a squad a bot leads takes the lead from it.
  // The chat (bot_chat.cpp): the flags' owners once a second, then its own tick (answers, lines due).
  {
    static Clock::time_point flags_at{};
    const std::vector<botchat::Who> chat_bots = ChatBots(base);
    if (now - flags_at > std::chrono::seconds(1)) {
      flags_at = now;
      std::vector<std::pair<std::string, int>> owners;
      if (!fresh::rushing::On())  // (ours: in Rush they are the hidden starts, and the stations have words of their own)
        for (const Flag& f : g.flags)
          if (f.takeable) owners.push_back({CapturePointTitle(f.name), FlagOwner(base, f)});
      botchat::Flags(owners, chat_bots);
      fresh::rushing::Speak(base, chat_bots);
    }
    botchat::Tick(chat_bots, fresh::rushing::On());
  }
  static Clock::time_point squads_at{};
  if (now - squads_at > std::chrono::seconds(2)) {
    squads_at = now;
    constexpr int kSquadSize = 4;
    std::map<std::pair<int, uint32_t>, std::vector<uint32_t>> squads;  // (side, squad) -> members
    std::set<uint32_t> used;                                           // squad numbers in use by either side
    for (uint32_t p : listed) {
      if (!Readable(p, 0x140)) continue;
      const int side = int(Load32(base, p + 48));
      const uint32_t sq = Load32(base, p + 52);
      if ((side == 1 || side == 2) && sq < 24) squads[{side, sq}].push_back(p), used.insert(sq);
    }
    auto has_human = [&](const std::vector<uint32_t>& m) {
      return std::any_of(m.begin(), m.end(), [](uint32_t q) { return !IsBot(q); });
    };
    auto put = [&](uint32_t p, uint32_t sq, int side) {
      PPCContext call = ctx;
      call.r3.u64 = p, call.r4.u64 = sq;
      sub_8237B320(call, base);
      squads[{side, sq}].push_back(p), used.insert(sq);
    };
    for (uint32_t p : listed) {
      if (!Readable(p, 0x140) || Load32(base, p + 52) < 24) continue;
      const int side = int(Load32(base, p + 48));
      if (side != 1 && side != 2) continue;
      const bool human = !IsBot(p);
#if defined(BF_DEV_TOOLS)
      // BF_BOT_JOINSQUAD=1 (tests): the player joins a bot squad as a player would, its lead not given here (the
      // promotion below takes it).
      static const bool dev_join = std::getenv("BF_BOT_JOINSQUAD") != nullptr;
#else
      constexpr bool dev_join = false;
#endif
      if (human && !REXCVAR_GET(bf_bots_squad_humans) && !dev_join) continue;
      // The squad: for a human, its side's with bots and room (most bots first); for a bot, one with a human and
      // room, then one with bots and room, then a new one.
      int best_sq = -1, best_rank = -1;
      for (const auto& [key, m] : squads) {
        if (key.first != side || int(m.size()) >= kSquadSize) continue;
        if (bf1943::squads::ServerPrivate(side, int(key.second))) continue;  // a players' own squad (squads.cpp S6)
        const bool with_human = has_human(m);
        const int rank = human ? (with_human ? -1 : int(m.size())) : (with_human ? 10 : 5) + int(m.size());
        if (rank > best_rank) best_rank = rank, best_sq = int(key.second);
      }
      if (best_sq < 0) {
        if (human) continue;  // no bot squad of its side: the player chooses its own
        for (uint32_t sq = 0; sq < 24; ++sq)
          if (!used.count(sq)) {
            best_sq = int(sq);
            break;
          }
      }
      if (best_sq < 0) continue;
      put(p, uint32_t(best_sq), side);
      std::string who = PlayerName(base, p);  // +0x18 (a bot's is set there too, MakeBot)
      for (const Bot& b : g.bots)
        if (b.player == p) who = b.name;
      REXLOG_INFO("BF bots: {} joins squad {} of {}", who, best_sq, side == 1 ? "the US" : "Japan");
      if (human && !dev_join) {
        // The player leads it: the bots in it no longer do.
        for (uint32_t q : squads[{side, uint32_t(best_sq)}]) {
          if (q == p || !(base[q + 132] & 0x80)) continue;
          PPCContext call = ctx;
          call.r3.u64 = q, call.r4.u64 = 0, call.r5.u64 = (base[q + 132] >> 4) & 1;
          sub_82375280(call, base);
        }
        if (!(base[p + 132] & 0x80)) {
          PPCContext call = ctx;
          call.r3.u64 = p, call.r4.u64 = 1, call.r5.u64 = (base[p + 132] >> 4) & 1;
          sub_82375280(call, base);
        }
        REXLOG_INFO("BF bots: {} leads squad {} ({} in it)", PlayerName(base, p), best_sq,
                    squads[{side, uint32_t(best_sq)}].size());
      }
    }
    // The pressure on each side's bots and their aggression (Pressure), and a leader's call when it reaches half.
    {
      const double el = pressure.at == Clock::time_point{} ? 0.0 : std::chrono::duration<double>(now - pressure.at).count();
      pressure.at = now;
      const double keep = std::exp(-el / 173.0);  // half gone in 2 minutes
      int humans_on[3] = {}, held[3] = {}, takeable = 0;
      for (uint32_t q : listed) {
        const int t = int(Load32(base, q + 48));
        if ((t == 1 || t == 2) && !IsBot(q)) ++humans_on[t];
      }
      for (const Flag& f : g.flags)
        if (f.takeable) ++takeable, ++held[FlagOwner(base, f)];
      for (int side = 1; side <= 2; ++side) {
        pressure.human_kills[side] *= keep, pressure.bot_kills[side] *= keep;
        const int other = 3 - side;
        float want = 0;
        if (REXCVAR_GET(bf_bots_dynamic_aggression) && humans_on[other] > 0) {
          const double hk = pressure.human_kills[side], bk = pressure.bot_kills[side];
          const float kills = float((hk - bk) / (hk + bk + 4.0));
          const float flags = takeable ? float(held[other] - held[side]) / float(takeable) : 0.0f;
          want = std::clamp((0.6f * kills + 0.6f * flags - 0.15f) / 0.6f, 0.0f, 1.0f);
        }
        pressure.target[side] = want;
        float& lv = pressure.level[side];
        lv = want > lv ? std::min(want, lv + float(el) / 90.0f) : std::max(want, lv - float(el) / 180.0f);
#if defined(BF_DEV_TOOLS)
        // BF_BOT_AGGRO=<0..1> (tests): both sides' aggression held there (a test's player cannot get ahead of the bots).
        if (static const char* forced = std::getenv("BF_BOT_AGGRO"); forced)
          lv = std::clamp(float(std::atof(forced)), 0.0f, 1.0f);
#endif
        if (const int q = int(lv * 4.0f + 0.001f); q != pressure.quarter[side]) {
          pressure.quarter[side] = q;
          REXLOG_INFO("BF bots: {}'s aggression {:.2f} (the players' kills of its bots {:.1f}, its bots' of players {:.1f}; "
                      "flags {} to {} of {})",
                      side == 1 ? "the US" : "Japan", lv, pressure.human_kills[side], pressure.bot_kills[side],
                      held[side], held[other], takeable);
        }
        if (lv >= 0.5f && !pressure.rallied[side]) {
          for (const auto& [key, lead] : g.leaders)
            if (key.first == side && IsBot(lead)) {
              botchat::Rally(ChatWho(base, lead));
              pressure.rallied[side] = true;
              break;
            }
        } else if (lv < 0.25f) {
          pressure.rallied[side] = false;
        }
        auto& cs = pressure.contacts[side];
        cs.erase(std::remove_if(cs.begin(), cs.end(), [&](const Pressure::Contact& c) { return now - c.at > std::chrono::seconds(6); }),
                 cs.end());
      }
    }
    // Each squad's leader now, and a bot leader's order: the side's bot-led squads share the flags out, a flag no other
    // squad of the side has before one that one has (an enemy or nobody's to take, or one of the side's own with an
    // enemy within 60 m of it to hold), the nearest to the leader among those; an order holds until its flag is taken
    // (an attack) or quiet (a defence), or 45 s. A player's squad gets no order: its bots stay with the player.
    {
      g.leaders.clear();
      for (const auto& [key, m] : squads)
        for (uint32_t q : m)
          if (base[q + 132] & 0x80) g.leaders[key] = q;
      std::map<int, std::map<int, int>> taken;  // side -> flag -> squads on it
      for (auto it = g.orders.begin(); it != g.orders.end();) {
        const auto lead = g.leaders.find(it->first);
        if (lead == g.leaders.end() || !IsBot(lead->second) || it->second.flag < 0 || size_t(it->second.flag) >= g.flags.size())
          it = g.orders.erase(it);
        else
          ++it;
      }
      auto threatened = [&](int side, const Flag& f) {
        for (uint32_t q : listed) {
          const int t = int(Load32(base, q + 48));
          if (t == side || (t != 1 && t != 2)) continue;
          const uint32_t so = Load32(base, q + 288);
          float ep[3];
          if (so && Position(ctx, base, so, ep) && Dist2D(ep, f.pos) < 60.0f) return true;
        }
        return false;
      };
      for (auto& [key, order] : g.orders) {
        const Flag& f = g.flags[size_t(order.flag)];
        const int owner = FlagOwner(base, f);
        const bool done = order.defend ? !threatened(key.first, f) : owner == key.first;
        if (done || now >= order.until) order.flag = -1;
        else ++taken[key.first][order.flag];
      }
      for (const auto& [key, lead] : g.leaders) {
        if (!IsBot(lead)) continue;
        State::Order& order = g.orders[key];
        if (order.flag >= 0) continue;
        const uint32_t so = Load32(base, lead + 288);
        float lp[3];
        if (!so || !Position(ctx, base, so, lp)) continue;
        int best = -1;
        float best_score = 1e9f;
        bool best_defend = false;
        for (size_t i = 0; i < g.flags.size(); ++i) {
          const Flag& f = g.flags[i];
          if (!f.takeable) continue;
          const bool ours = FlagOwner(base, f) == key.first;
          if (ours && !threatened(key.first, f)) continue;
          // Pressing (the side's aggression, Pressure): squads join each other's attacks, and hold less.
          const float a = Aggression(key.first);
          const float score = Dist2D(lp, f.pos) + sea::Far(lp, f.pos) + (sea::Spread() ? sea::kSquad : 400.0f * (ours ? 1.0f : std::max(0.0f, 1.0f - 1.4f * a))) * float(taken[key.first][int(i)]) +
                              (ours ? -50.0f + 150.0f * a : 0.0f);
          if (score < best_score) best_score = score, best = int(i), best_defend = ours;
        }
        if (best < 0) continue;
        order.flag = best, order.defend = best_defend, order.until = now + std::chrono::seconds(45);
        ++taken[key.first][best];
        REXLOG_INFO("BF bots: squad {} of {} ({} leads): {} '{}'", key.second, key.first == 1 ? "the US" : "Japan",
                    PlayerName(base, lead), best_defend ? "hold" : "take", g.flags[size_t(best)].name);
      }
    }
    // A squad with a human in it that a bot leads (a player joined a squad the bots made): the first human there leads.
    for (const auto& [key, m] : squads) {
      uint32_t human = 0;
      bool human_leads = false, bot_leads = false;
      for (uint32_t q : m) {
        const bool leads = (base[q + 132] & 0x80) != 0;
        if (IsBot(q)) {
          bot_leads = bot_leads || leads;
        } else {
          if (!human) human = q;
          human_leads = human_leads || leads;
        }
      }
      if (!human || human_leads || !bot_leads) continue;
      if (bf1943::squads::ServerChosenLeader(key.first, int(key.second))) continue;  // the player chose it (squads.cpp S9)
      for (uint32_t q : m) {
        if (!IsBot(q) || !(base[q + 132] & 0x80)) continue;
        PPCContext call = ctx;
        call.r3.u64 = q, call.r4.u64 = 0, call.r5.u64 = (base[q + 132] >> 4) & 1;
        sub_82375280(call, base);
      }
      PPCContext call = ctx;
      call.r3.u64 = human, call.r4.u64 = 1, call.r5.u64 = (base[human + 132] >> 4) & 1;
      sub_82375280(call, base);
      REXLOG_INFO("BF bots: {} joined squad {} of {} and leads it now", PlayerName(base, human), key.second,
                  key.first == 1 ? "the US" : "Japan");
    }
  }
  sea::Report(ctx, base, now);  // ours
  // Each flag's holder, logged when it changes.
  static std::map<uint32_t, int> holders;
  for (const Flag& f : g.flags) {
    const int h = FlagOwner(base, f);
    auto it = holders.find(f.entity);
    if (it != holders.end() && it->second != h) {
      REXLOG_INFO("BF bots: flag '{}' now held by {}", f.name, h == 1 ? "US" : h == 2 ? "Japan" : "nobody");
      // Taken: the humans of the side that took it, there now, walked a way in that worked (their last minute).
      int learned = 0;
      for (const auto& [p, i] : seen_of) {
        if (!seen[i].human || seen[i].side != h || Dist2D(seen[i].pos, f.pos) > 25.0f) continue;
        for (const auto& [t, step] : trails[p])
          if (now - t < std::chrono::seconds(60)) Note([&](Learned& l) { l.ways_in[f.name][step] += 1.0f; }), ++learned;
      }
      if (learned) {
        learn.dirty = true;
        REXLOG_INFO("BF bots: learned a way into '{}' ({} steps)", f.name, learned);
      }
    }
    holders[f.entity] = h;
  }
  // The path searches' rays: a time budget for this tick's thinking as well as a count: the rays' own time
  // (g_path_ray_ms_left), not a clock deadline the bots' input steps would use up; the deadline only ends the tick's.
  g_path_ray_ms_left = kPathRayMs * fresh::Faster();
  nav.ray_deadline = Clock::time_point::max();
  // No human on the server (TekRantGaming, 20 Nov 2026: "Yes, pause them"): the bots stand still and do not think,
  // steer, spawn or learn until a player joins (about 10% of a core saved on an empty server with 24 bots; the bots
  // play as backfill all the time). The level's mapping goes on meanwhile, so a map is ready when players come.
  static const bool alone_env = [] {
    const char* v = std::getenv("BF_BOTS_PLAY_ALONE");
    return v && *v == '1';
  }();
  const bool pause = g.humans == 0 && !alone_env && !REXCVAR_GET(bf_bots_play_alone);
  static bool told_pause = false;
  if (pause != told_pause) {
    told_pause = pause;
    REXLOG_INFO("BF bots: {}", pause ? "no players on the server: the bots wait" : "a player is on the server: the bots play");
  }
  // The mapping's ray tests go through a soldier, so on an empty server at a level not mapped yet (a fresh server, or
  // the next level after the last player left) none could run and the level stayed unmapped until players came, who
  // then met bots routed over a part of it (hotfix 0.4.8.1). One bot spawns for it (and stands, paused like the rest).
  const Bot* mapper = nullptr;
  if (pause && !nav.scan_done && !learn.map.empty()) {
    bool any = false;
    for (const Bot& b : g.bots) any = any || Load32(base, b.player + 288) != 0;
    for (const Bot& b : g.bots)
      if (!any && !b.leaving) {
        mapper = &b;
        break;
      }
    static bool told_mapper = false;
    if (mapper && !told_mapper) {
      told_mapper = true;
      REXLOG_INFO("BF bots: no players and the level not mapped: {} spawns for the mapping", mapper->name);
    }
  }
#if defined(BF_DEV_TOOLS)
  if (!seat_test.fill.empty()) SeatTestTick(ctx, base, listed, now);
#endif
  for (Bot& bot : g.bots) {
    const uint32_t soldier = Load32(base, bot.player + 288);
    if (menu_scene::On()) {  // ours: whether a player is there or not
      menu_scene::Tick(ctx, base, bot, soldier, now, dt);
      continue;
    }
    if (pause && &bot != mapper) {
      // Its last orders let go once (no walking, firing or sprinting left held), then nothing until a player joins.
      if (!bot.paused && soldier && soldier == bot.last_soldier && Load32(base, bot.player + 312) == soldier) {
        bot.forward = bot.strafe = 0.0f;
        bot.fire = bot.sprint = bot.ads = false;
        bot.want_yaw = bot.yaw, bot.want_pitch = bot.pitch;
        Drive(ctx, base, bot, soldier, dt);
      }
      bot.paused = true;
      continue;
    }
    if (bot.paused) {  // a player joined: think again at once (spread over the ticks), a fresh plan
      bot.paused = false;
      bot.next_think = now + std::chrono::milliseconds((bot.index * 37) % 250);
      bot.replan_at = now;
      bot.died = std::min(bot.died, now - std::chrono::seconds(5));
    }
    if (soldier != bot.last_soldier) {
      if (!soldier) {
        bot.died = now;
        bot.kit_choice = -1;  // a kit chosen again for the next life
        bot.mount = 0, bot.wedged = false;  // ours: its vehicle is free again
        if (REXCVAR_GET(bf_bots_log_detail)) REXLOG_INFO("BF bots: {} died", bot.name);
      } else {
        bot.life_at = now, bot.boated = false, bot.mount = 0;
        bot.weapon_slot = 0, bot.select_slot = -1, bot.select_until = bot.switch_done = bot.heavy_next = {};
        bot.primary_name.clear(), bot.swap_rounds = 0, bot.slot_refused_until = {}, bot.swap_bits = 0, bot.swap_until = bot.swap_next = {}, bot.held_ok = true;
        // A new life knows nothing of the last one's enemies (it saw nothing yet), and has its kit's full equipment.
        bot.contacts.clear(), bot.target = 0, bot.enemy = 0, bot.under_fire = 0, bot.plan = 0, bot.plan_move = false;
        bot.plan_until = bot.pursue_until = bot.look_until = {}, bot.pack_vehicle = 0, bot.perceived_at = {};
        bot.peek_set = false;
        bot.frozen_tries = 0, bot.frozen_since = {}, bot.trail.clear(), bot.back_route.clear(), bot.backtrack_until = {};
        bot.crouch_press_until = bot.crouch_again_at = {}, bot.melee_until = {}, bot.melee_check = bot.melee_swing = false;
        bot.progress_flag = -1, bot.gren_until = {};
        bot.heavy_left[0] = 5, bot.heavy_left[1] = 6, bot.heavy_left[2] = 3, bot.heavy_left[3] = 2;
      }
      bot.last_soldier = soldier;
    }
    if (!soldier) {
      if (bot.leaving) continue;  // backfill: it leaves (above) instead of spawning again
      if (StagingOn() && AssaultSpawn(ctx, base, bot, now)) continue;  // the benchmark's assault: on its mark
      if (now - bot.died < std::chrono::seconds(5) || bot.spawn_tries > 20) continue;
      if (!bf::reborn::rush::may_come_back(bot.player)) continue;  // ours: Rush's wait after a death
      // Ours: a side's bots deploy one after the other, a quarter of a second apart, as players do. All at once they stood in
      // one throng at a match's start and shoved each other.
      static Clock::time_point deploy[3] = {};
      const uint32_t deploys = Load32(base, bot.player + 48);
      const bool in_turn = fresh::On(fresh::kWalk) && !StagingOn() && (deploys == 1 || deploys == 2);
      if (in_turn && now < deploy[deploys]) continue;
      if (!ChooseKit(ctx, base, bot)) {
        // No live kit for its team (freed with a level the scan saw): the level's kits found again, no spawn now.
        if (!bot.kit_warned) {
          bot.kit_warned = true;
          REXLOG_WARN("BF bots: {} has no live kit of team {}: not spawned; the level's kits found again", bot.name,
                      Load32(base, bot.player + 48));
        }
        bot.died = now;
        g.scanned_manager = 0;
        continue;
      }
      bot.kit_warned = false;
      if (!Load32(base, bot.player + 500)) continue;  // no kit: the spawn would read the null page
      int spawn_team = int(Load32(base, bot.player + 48));
#if defined(BF_DEV_TOOLS)
      if (bot.index == 1 && std::getenv("BF_BOT_SCENARIO_ENEMY"))
        if (const char* st = std::getenv("BF_BOT_SCENARIO_TEAM"); st && (*st == '1' || *st == '2')) spawn_team = *st - '0';
#endif
      uint32_t at = StagedSpawn(ctx, base, bot, spawn_team);  // the benchmark's battle (StagedBot)
      if (!at) at = SpawnFor(base, spawn_team, bot.spawn_tries, &ctx, &bot);
      ++bot.spawn_tries;
      bot.died = now;  // the next try 5 s on
      if (in_turn) deploy[deploys] = now + std::chrono::milliseconds(200 + int(Rand01() * 100));
      if (!at) {
        REXLOG_INFO("BF bots: no spawn point of team {} for {}", Load32(base, bot.player + 48), bot.name);
        continue;
      }
      PPCContext call = ctx;
      call.r3.u64 = at, call.r4.u64 = bot.player, call.r5.u64 = 1, call.r6.u64 = 1, call.r7.u64 = 0;
      // Ours: in Rush an attacker beside a squad mate: the spawn point stands there for the call (as in AssaultSpawn).
      float beside[3], beside_yaw = 0;
      const uint32_t xf = fresh::rushing::BesideMate(base, bot, spawn_team, beside, &beside_yaw) && Readable(at + 184, 40) ? TransformAt(ctx, base, at) : 0;
      if (xf) {
        uint32_t was[16];
        for (int i = 0; i < 16; ++i) was[i] = Load32(base, xf + 4 * i);
        const uint32_t queue_end = Load32(base, at + 208);
        const float c = std::cos(beside_yaw), sn = std::sin(beside_yaw);
        const float m[16] = {c, 0, sn, 0, 0, 1, 0, 0, -sn, 0, c, 0, beside[0], beside[1] + 0.1f, beside[2], 1};
        for (int i = 0; i < 16; ++i) StoreF(base, xf + 4 * i, m[i]);
        Store32(base, at + 208, Load32(base, at + 192));
        sub_8236B688(call, base);
        Store32(base, at + 208, queue_end);
        for (int i = 0; i < 16; ++i) Store32(base, xf + 4 * i, was[i]);
      } else {
        sub_8236B688(call, base);
      }
      float p[3] = {};
      Position(ctx, base, at, p);
      const uint32_t spawned = Load32(base, bot.player + 288);
      // Seated: the player controls something else than its soldier (+312): a spawn point that puts its soldier in a
      // vehicle (SoldierSpawnEntityData's Vehicle). Bots do not use it until they can drive (the spawn data logged).
      const uint32_t controls = Load32(base, bot.player + 312);
      const bool seated = spawned && controls && controls != spawned;
      if (seated) {
        g.vehicle_spawns.insert(at);
        std::string w;
        const uint32_t data = Load32(base, at + 20);
        for (uint32_t o = 0x80; o < 0x110 && Readable(data, 0x110); o += 4) w += fmt::format(" {:08X}", Load32(base, data + o));
        REXLOG_INFO("BF bots: spawn point {:08X} seats its soldier in {:08X} (vtable {:08X}); data +80..:{}", at, controls,
                    Readable(controls, 4) ? Load32(base, controls) : 0, w);
      }
      if (REXCVAR_GET(bf_bots_log_detail) || !spawned) {
        const uint32_t kit = Load32(base, bot.player + 500);
        REXLOG_INFO("BF bots: {} spawns at {:.1f} {:.1f} {:.1f}: {} (soldier data {:08X}, vtable {:08X})", bot.name, p[0],
                    p[1], p[2], !spawned ? "refused" : seated ? "in a vehicle" : "on foot", kit,
                    Readable(kit, 4) ? Load32(base, kit) : 0);
        static int told_refused = 0;
        if (!spawned && told_refused++ < 20) REXLOG_INFO("BF bots: the kits at that refusal:{}", KitsText(base, g.team_kits));
      }
      if (spawned) {
        bot.spawn_tries = 0;
        const uint32_t st = Load32(base, bot.player + 48);
        if ((st == 1 || st == 2) && bot.kit_class >= 0 && bot.kit_class <= 2) ++class_spawns[st][bot.kit_class];
      }
      continue;
    }
#if defined(BF_DEV_TOOLS)
    // BF_BOT_TANKTEST=1 (tests): the first bot is seated in the nearest Sherman's driver seat, then driven through set
    // inputs, 3 s each, its vehicle's place and heading logged (which analog concept steers, and which way).
    static const char* test_env = std::getenv("BF_BOT_VEHTEST");
    static const std::string test_vehicle = test_env ? test_env : (std::getenv("BF_BOT_TANKTEST") ? "Sherman" : "");
    static const bool tank_test = !test_vehicle.empty();
    if (tank_test && &bot == &g.bots.front()) {
      static Clock::time_point began{};
      const uint32_t controls = Load32(base, bot.player + 312);
      if (controls && controls != soldier) {
        if (began == Clock::time_point{}) began = now;
        const double t = std::chrono::duration<double>(now - began).count();
        static constexpr float kPhases[][8] = {
            {1, 0, 0, 0, 0, 0, 0, 0}, {1, 0, 0, 0, 1, 0, 0, 0}, {1, 0, 0, 0, -1, 0, 0, 0}, {1, 0, 0, 0, 0, 0, 1, 0},
            {1, 0, 0, 0, 0, 0, -1, 0}, {0, 0, 0, 0, 0, 1, 0, 0}, {-1, 0, 0, 0, 0, 0, 0, 0}, {0, 0, 0, 0, 0, 0, 0, 1}};
        // A plane: full throttle 10 s (the take-off run), then each stick 2 s with full throttle, level 2 s between.
        // (run plane1: input 5 at +1 put the nose down, the plane dived in: here a climb first, short rolls after.)
        static constexpr float kPlane[][8] = {
            {1, 0, 0, 0, 0, 0, 0, 0}, {1, 0, 0, 0, 0, 0, 0, 0}, {1, 0, 0, 0, 0, 0, 0, 0}, {1, 0, 0, 0, 0, 0, 0, 0},
            {1, 0, 0, 0, 0, -0.4f, 0, 0}, {1, 0, 0, 0, 0, -0.4f, 0, 0}, {1, 0, 0, 0, 0, 0, 0, 0}, {1, 0, 0, 0, 0, 0, 0.5f, 0},
            {1, 0, 0, 0, 0, 0, 0, 0}, {1, 0, 0, 0, 0, 0, -0.5f, 0}, {1, 0, 0, 0, 0, 0, 0, 0}, {1, 0, 0, 0, 0.5f, 0, 0, 0},
            {1, 0, 0, 0, 0, 0, 0, 0}, {1, 0, 0, 0, -0.5f, 0, 0, 0}, {1, 0, 0, 0, 0, 0, 0, 0}, {1, 0, 0, 0, 0, 0, 0, 1}};
        const bool plane = test_vehicle != "Sherman";
        const int count = plane ? int(std::size(kPlane)) : int(std::size(kPhases));
        const int phase = std::min(int(t / (plane ? 2.0 : 3.0)), count - 1);
        float a[8];
        if (plane) std::copy(std::begin(kPlane[phase]), std::end(kPlane[phase]), a);
        else std::copy(std::begin(kPhases[phase]), std::end(kPhases[phase]), a);
        VehicleDrive(ctx, base, bot, dt, a);
        static Clock::time_point logged{};
        if (now - logged > std::chrono::milliseconds(500)) {
          logged = now;
          float at[3] = {}, yaw = 0;
          Position(ctx, base, controls, at);
          Heading(ctx, base, controls, &yaw);
          PPCContext mc = ctx;
          mc.r3.u64 = controls;
          sub_822A7BB0(mc, base);
          const uint32_t m = mc.r3.u32;
          const float right_y = Readable(m, 64) ? LoadF(base, m + 4) : 0, fwd_y = Readable(m, 64) ? LoadF(base, m + 36) : 0;
          REXLOG_INFO("BF bots tank test: phase {} (a0 {} a4 {} a5 {} a6 {} a7 {}) at {:.2f} {:.2f} {:.2f} heading {:.3f} "
                      "nose {:.3f} right_y {:.3f}",
                      phase, a[0], a[4], a[5], a[6], a[7], at[0], at[1], at[2], yaw, fwd_y, right_y);
        }
        continue;
      }
      static bool seated_once = false;
      if (!seated_once) {
        std::vector<uint32_t> vs;
        {
          std::lock_guard lock(g.mutex);
          vs.assign(g.vehicles.begin(), g.vehicles.end());
        }
        float me[3] = {};
        Position(ctx, base, soldier, me);
        uint32_t best = 0;
        float best_d = 1e9f;
        for (uint32_t v : vs) {
          float at[3];
          if (VehicleName(base, v) != test_vehicle || SeatPlayer(base, v, 0) || !Position(ctx, base, v, at)) continue;
          if (Dist2D(at, me) < best_d) best_d = Dist2D(at, me), best = v;
        }
        if (best) {
          seated_once = true;
          PPCContext call = ctx;
          call.r3.u64 = bot.player, call.r4.u64 = best, call.r5.u64 = 0;
          sub_82398B98(call, base);
          REXLOG_INFO("BF bots tank test: {} into the Sherman {:08X} {:.0f} m off: {}", bot.name, best, best_d,
                      Load32(base, bot.player + 312) == best ? "seated" : "refused");
        }
      }
    }
#endif
    // In a vehicle: a tank's or a plane's driver drives it (TankTick, PlaneTick); a boat's driver and any passenger
    // ride (Ride: the landing craft driven to the beach, and off where a passenger would get off).
    if (const uint32_t controls = Load32(base, bot.player + 312); controls && controls != soldier) {
      bot.mount = 0, bot.walk = false;
#if defined(BF_DEV_TOOLS)
      if (ScenarioOn() && bot.player == scn.puppet && scn_tank.tank && controls == scn_tank.tank) {
        ScnTankDrive(ctx, base, bot, controls, now, dt);
        continue;
      }
#endif
      if (StagingOn() && AssaultDriver(ctx, base, bot, controls, now, dt)) continue;  // the benchmark's assault
      if (BailCheck(ctx, base, bot, controls, soldier, now))
        botchat::Bail(ChatWho(base, bot.player), IsPlane(VehicleName(base, controls)));
      if (Load32(base, bot.player + 292) == 0) {
        const std::string kind = VehicleName(base, controls);
#if defined(BF_DEV_TOOLS)
        // The seat test: tanks and planes wait for the player, who has to get there on foot.
        if (!seat_test.fill.empty() && !seat_test.done.count(controls) && (IsTank(kind) || IsPlane(kind))) continue;
#endif
        if (IsTank(kind)) {
          TankTick(ctx, base, bot, controls, soldier, listed, now, dt);
          continue;
        }
        if (IsPlane(kind)) {
          if (fresh::On(fresh::kFly) && !bf1943::xmas_coral::RaidOn()) fresh::FlyTick(ctx, base, bot, controls, soldier, now, dt);  // ours
          else PlaneTick(ctx, base, bot, controls, soldier, listed, now, dt);
          continue;
        }
        if (fresh::On(fresh::kGunner) && fresh::IsFixedGun(kind)) {  // ours
          fresh::GunTick(ctx, base, bot, controls, kind, now, dt);
          continue;
        }
      }
      Ride(ctx, base, bot, controls, now, dt);
      continue;
    }
    if (const uint32_t carrier = StandingIn(ctx, base, bot, soldier, now)) {  // in a vehicle with its own weapon in hand
      StandingRide(ctx, base, bot, carrier, soldier, now, dt);
      continue;
    }
    if (bot.hp_vehicle) {
      if (bot.bailing) REXLOG_INFO("BF bots: {} got out of {}", bot.name, VehicleName(base, bot.hp_vehicle));
      if (bot.doomed_since != Clock::time_point{}) {
        const int k = bot.doomed_plane ? 1 : 0;
        if (bot.bailing) {
          ++bail_stats.bailed[k];
          bail_stats.to_bail[k] += std::chrono::duration<double>(bot.bail_since - bot.doomed_since).count();
        } else {
          ++bail_stats.recovered[k];  // off it some other way (a landing craft at the beach)
        }
      }
      bot.hp_vehicle = 0, bot.bailing = false, bot.doomed_since = {};
    }
    if (bot.ride) {
      REXLOG_INFO("BF bots: {} is off {}", bot.name, VehicleName(base, bot.ride));
      bot.off_vehicle = bot.ride, bot.off_until = now + std::chrono::seconds(30);
      bot.ride = 0, bot.press_until = {};
      bot.boat_check = now + std::chrono::seconds(sea::On() ? 10 : 60);  // on its feet a while: no boat back out
      if (sea::On()) bot.goal = -1, bot.goal_until = now;  // (ours: where it is now decides)
    }
    // A free tank close by (it spawned at its base, by its side's tanks): the bot takes its driver's seat, two bots of
    // a side at most driving tanks. Looked for every 2 s.
#if defined(BF_DEV_TOOLS)
    static const bool no_ride_test = std::getenv("BF_BOT_WEAPONTEST") != nullptr;  // the test's bot stays on foot
    if (no_ride_test && &bot == &g.bots.front()) bot.next_ride = now + std::chrono::hours(1);
#endif
#if defined(BF_DEV_TOOLS)
    // The perception scenarios: no bot gets into a vehicle by itself (the tank trials seat the stand-in themselves).
    if (ScenarioOn()) bot.next_ride = now + std::chrono::hours(1), bot.boated = true;
#endif
    if (NavBuildActive()) bot.next_ride = now + std::chrono::hours(1);  // (making a mesh: no vehicles)
    // Santa's Air Raid (xmas_coral.cpp): every bot flies, a plane on its own carrier's deck taken at once.
    const bool air_raid = Airborne();
    // The Christmas boss's fight (xmas_boss.cpp) refuses every plane's and boat's seat: no tries (a refused line each).
    const bool boss_fight = xmas_boss::FightOn();
    if (air_raid && !PlanesFirstOff()) {
      UpdatePlanesFirst(ctx, base, now);
      PlanesFirst& pf = planes_first;
      if (now - pf.said >= std::chrono::seconds(30)) {
        pf.said = now;
        REXLOG_INFO("BF bots: planes for the players first: {} players in vehicles, {} on foot, {} waiting to spawn; {} "
                    "planes kept for them now; bots passed over a kept plane {} times, a new one {} times (30 s)",
                    pf.flying, pf.on_foot, pf.waiting_players - pf.on_foot, pf.kept.size(), pf.skipped_kept,
                    pf.skipped_new);
        pf.skipped_kept = pf.skipped_new = 0;
      }
    }
    // Ours (bots_board.inc): it walks to the tank or plane it wants and gets in there, as a player does.
    const bool walks = fresh::On(fresh::kBoard);
    bot.errand = false, bot.doing = "";
    if (walks && !fresh::Carries(bot) && boarding::Board(ctx, base, bot, soldier, listed, now, boss_fight, air_raid)) continue;
    if (!walks && now >= bot.next_ride && !boss_fight && (air_raid || Rand01() < 0.25f)) {
      int driving = 0, flying = 0;
      for (const Bot& o : g.bots) {
        const uint32_t oc = Load32(base, o.player + 312), os = Load32(base, o.player + 288);
        if (oc && oc != os && Load32(base, o.player + 292) == 0 && Load32(base, o.player + 48) == Load32(base, bot.player + 48))
          ++(IsPlane(VehicleName(base, oc)) ? flying : driving);
      }
      float me[3] = {};
      const int tank_cap = Aggression(int(Load32(base, bot.player + 48))) >= 0.5f ? 3 : 2;
      const int plane_cap = air_raid ? 64 : sea::On() && !fresh::rushing::On() ? 5 : 1;
      if ((driving < tank_cap || flying < plane_cap) && Position(ctx, base, soldier, me)) {
        std::vector<uint32_t> vs;
        {
          std::lock_guard lock(g.mutex);
          vs.assign(g.vehicles.begin(), g.vehicles.end());
        }
        for (uint32_t v : vs) {
          float vp[3];
          const std::string kind = VehicleName(base, v);
          const bool tank = IsTank(kind), plane = IsPlane(kind);
          if ((!tank || driving >= tank_cap) && (!plane || flying >= plane_cap)) continue;
          if (v == bot.off_vehicle && now < bot.off_until) continue;  // just got out of it
          if (const float hp = VehicleHealth(base, v); hp >= 0.0f && hp < 0.4f) continue;  // burning, or nearly
          if (SeatPlayer(base, v, 0) || !Position(ctx, base, v, vp) ||
              Dist2D(vp, me) > (plane ? (air_raid ? 160.0f : 40.0f) : 20.0f))
            continue;
          if (EnemyAboard(base, v, Load32(base, bot.player + 48))) {  // an enemy in a gun seat
            if (REXCVAR_GET(bf_bots_log_detail))
              REXLOG_INFO("BF bots: {} leaves the {} alone: an enemy is aboard", bot.name, VehicleName(base, v));
            continue;
          }
          if (plane && air_raid && !PlanesFirstOff() && PlaneForPlayers(v, int(Load32(base, bot.player + 48)), now)) {
            if (REXCVAR_GET(bf_bots_log_detail))
              REXLOG_INFO("BF bots: {} leaves the {} to the players", bot.name, VehicleName(base, v));
            continue;
          }
          bot.plane_flying = false, bot.plane_last_at = {};
          PPCContext call = ctx;
          call.r3.u64 = bot.player, call.r4.u64 = v, call.r5.u64 = 0;
          sub_82398B98(call, base);
          REXLOG_INFO("BF bots: {} takes the {}'s driver's seat ({:.0f} m off): {}", bot.name, VehicleName(base, v),
                      Dist2D(vp, me), Load32(base, bot.player + 312) == v ? "seated" : "refused");
          break;
        }
      }
    }
    float pos[3] = {};
    if (!CachedPosition(ctx, base, soldier, pos)) continue;
    if (!bot.mount || fresh::Carries(bot)) bot.mount = 0, fresh::PlayFlag(base, bot, pos, now);  // ours
    // Riding along (the user, 19 Nov 2026: "get into friendly boats passing by close enough if a seat is available"):
    // a vehicle of its own side that a human drives, within 6 m (a swimmer's reach, or a step to it), gets the bot into
    // its first free seat other than the driver's, by the server's own seating (sub_82398B98, as a client's request).
    // Checked twice a second.
    if (now >= bot.next_ride) {
      bot.next_ride = now + std::chrono::milliseconds(500);
      std::vector<uint32_t> vs;
      {
        std::lock_guard lock(g.mutex);
        vs.assign(g.vehicles.begin(), g.vehicles.end());
      }
      const uint32_t side = Load32(base, bot.player + 48);
      for (uint32_t v : vs) {
        if (v == bot.off_vehicle && now < bot.off_until) continue;  // just got off it
        if (const float hp = VehicleHealth(base, v); hp >= 0.0f && hp < 0.3f) continue;  // about to go up
        const uint32_t driver = SeatPlayer(base, v, 0);
        if (!driver || IsBot(driver) || !Readable(driver, 0x40) || Load32(base, driver + 48) != side) continue;
        if (EnemyAboard(base, v, side)) continue;  // an enemy in another seat
        float at[3];
        if (!CachedPosition(ctx, base, v, at) || std::fabs(at[1] - pos[1]) > 4.0f) continue;
        if (Dist2D(at, pos) > 6.0f && !(IsBoat(base, v) && fresh::rushing::Beside(ctx, base, v, at, pos))) continue;  // (ours: Rush, at its bow)
        // Every free seat in turn (the game refuses some: US Central 20 Nov, a landing craft's seats 3 to 5); none
        // taken: the enter/exit button, as a player at the boat's side would press it, the game's own pick.
        const uint32_t n = IsBoat(base, v) ? std::min<uint32_t>(SeatCount(ctx, base, v), 3) : SeatCount(ctx, base, v);
        bool seated = false, tried = false;
        for (uint32_t seat = 1; seat < n && !seated; ++seat) {
          if (SeatPlayer(base, v, seat)) continue;
          PPCContext call = ctx;
          call.r3.u64 = bot.player, call.r4.u64 = v, call.r5.u64 = seat;
          sub_82398B98(call, base);
          seated = Load32(base, bot.player + 312) == v;
          if (seated || !tried)
            REXLOG_INFO("BF bots: {} rides in {} (seat {}), {}", bot.name, VehicleName(base, v), seat,
                        seated ? "seated" : "refused");
          tried = true;
        }
        if (!seated && tried && now >= bot.next_press && !IsBoat(base, v)) {  // (a boat: see the boats below)
          bot.press_until = now + std::chrono::milliseconds(250);
          bot.next_press = now + std::chrono::milliseconds(1500);
          REXLOG_INFO("BF bots: {} presses enter at {}", bot.name, VehicleName(base, v));
        }
        break;
      }
      if (const uint32_t controls = Load32(base, bot.player + 312); controls && controls != soldier) continue;
    }
    // Boats, in the first 45 s of a life and once (the way off a carrier; ashore, a beached boat taken again was
    // driven at the land, run boatdrive8): a bot whose way to its flag swims 60 m or more (or with its flag 250 m
    // off, has no way there yet, or 150 m of the straight line is sea) takes a boat within 60 m instead (one with no driver and
    // no human player within 6 m of it, to drive; or one a bot of its side drives, to ride), walks to it and gets in
    // (the driver's seat if free, else a passenger's; refused: the enter/exit button). 25 s to reach it.
    // Issue 82: on its carrier's deck (8 m or more over the water, no shore within 40 m), its flag 250 m off and 150 m
    // of the way sea, a bot that has not boarded waits there for a boat for up to 90 s of its life, still looking for
    // one, instead of walking off the deck and swimming 500 m to the island (run bot86_2: two that found their boats
    // gone swam from the US carrier for over a minute each).
    // The Christmas boss's fight: no boats (locked) and no waiting for one, which went on before the fight's aim below.
    // Polish pass, 13 Dec 2026, run b1: bots walked down the ramps for the boats into the well dock, and the deck lock
    // sent them back (499 suicides in the kill feed in 12 minutes); those waiting on the deck never fired at the tree.
    if (boss_fight) bot.boat = 0;
    bool on_deck = false;
    // (Ours: not on Coral Sea with the new pilots. Who waited here did not think, so it neither saw nor shot, and OnDeck holds it anyway.)
    if (!boss_fight && !(air_raid && fresh::On(fresh::kFly)) && !bot.boat && !bot.boated && bot.goal >= 0 && !bot.enemy && nav.water > -1e8f && pos[1] > nav.water + 8.0f &&
        (air_raid || now - bot.life_at < std::chrono::seconds(90)) && Dist2D(pos, bot.goal_pos) > 250.0f &&
        !(sea::On() && !sea::Between(pos, bot.goal_pos)) &&  // (ours: on a hill of the same land it stood for 90 s as if on a deck)
        StraightWater(pos, bot.goal_pos) > 150.0f) {
      if (now >= bot.shore_at) bot.shore_at = now + std::chrono::seconds(1), bot.shore_near = ShoreNear(pos, 40.0f);
      on_deck = !bot.shore_near;
    }
    // Ours: on Large Conquest whenever its flag lies over the sea.
    const float* aim = sea::On() ? SeaAim(bot) : nullptr;
    const bool over = aim && (!bot.enemy || fresh::rushing::On()) && now >= bot.no_boat_until && (fresh::rushing::On() ? !bot.mount && fresh::rushing::Sails(bot, pos) : sea::Between(pos, aim) && !(sea::Apart() && sea::Close(pos, aim)));
    if (!over && !bot.boat) bot.no_boat_since = {};
    if (!boss_fight && !bot.boat && (!bot.boated || over) && !(air_raid && fresh::On(fresh::kFly)) &&  // (ours: no boats where all is in the air)
        !(bot.mount && sea::Apart() && !fresh::rushing::On()) &&  // (ours: on the Isle of Arran nobody on his way to a plane, a tank or a gun)
        (now - bot.life_at < std::chrono::seconds(45) || on_deck || over) &&
        now >= bot.boat_check && (bot.goal >= 0 || over)) {
      bot.boat_check = now + std::chrono::seconds(over && fresh::rushing::On() ? 1 : 3);
      // Only for a long way (the beach's shallows count as water: a bot just landed 100 m from its flag took the
      // next beached boat back out, run boatdrive5).
      const bool far_off = over || Dist2D(pos, bot.goal_pos) > 250.0f;
      const bool no_way = bot.path.empty() || Dist2D(bot.path.back().data(), bot.goal_pos) > 50.0f;
      const bool by_land = bot.errand && !no_way && !(over && fresh::rushing::On()) && SwimAhead(bot, pos) < 30.0f;  // (ours: the flag's bearers have a way on foot)
      if (far_off && !by_land && (over || no_way || SwimAhead(bot, pos) > 60.0f || StraightWater(pos, bot.goal_pos) > 150.0f)) {
        std::vector<uint32_t> vs;
        {
          std::lock_guard lock(g.mutex);
          vs.assign(g.vehicles.begin(), g.vehicles.end());
        }
        const uint32_t side = Load32(base, bot.player + 48);
        float best = over ? (fresh::rushing::On() ? 75.0f : sea::Spread() ? sea::kBoatWalk : 350.0f) : 60.0f;
        const int land = over ? sea::Land(pos) : 0;
        // Ours: in Rush no boat that lies where it wants to go already, and whoever swims turns round for none.
        const int there = over && fresh::rushing::On() && sea::Land(aim) != land ? sea::Land(aim) : 0;
        if (there && fresh::rushing::Swims(pos)) best = 15.0f;
        const float reach = best;
        float liked = 1e9f;  // (ours) in Rush a boat that others take is better than a nearer one alone: who lands alone dies alone
        for (uint32_t v : vs) {
          if ((v == bot.off_vehicle && now < bot.off_until) || !IsBoat(base, v)) continue;
          if (const auto st = g.stranded.find(v); st != g.stranded.end() && now < st->second) continue;
          float at[3];
          if (!CachedPosition(ctx, base, v, at)) continue;
          const float d = Dist2D(at, pos);
          if (d >= (fresh::rushing::On() ? reach : best)) continue;
          if (there ? sea::Land(at) == there : over && fresh::rushing::On() && Dist2D(at, aim) < Dist2D(pos, aim) - 45.0f) continue;  // (ours)
          const uint32_t driver = SeatPlayer(base, v, 0);
          if (d > 60.0f && (driver || !land || sea::Land(at) != land)) continue;  // (ours)
          if (driver && (!IsBot(driver) || !Readable(driver, 0x40) || Load32(base, driver + 48) != side)) continue;
          if (EnemyAboard(base, v, side)) continue;  // an enemy in a gun seat or a passenger's
          const uint32_t n = SeatCount(ctx, base, v);
          uint32_t taken = 0;
          for (uint32_t i = 0; i < n; ++i) taken += SeatPlayer(base, v, i) ? 1 : 0;
          if (sea::Spread() || fresh::rushing::On())  // ours: no more go to a boat than it has places
            for (const Bot& b : g.bots) taken += b.boat == v && b.player != bot.player ? 1 : 0;
          if (taken >= n) continue;
          const float like = d - (fresh::rushing::On() ? fresh::rushing::Company(taken) : 0.0f);
          if (like >= liked) continue;
          bool human_near = false;
          for (uint32_t q : listed) {
            if (driver || IsBot(q) || !Readable(q, 0x140)) continue;
            const uint32_t so = Load32(base, q + 288);
            float qp[3];
            if (so && CachedPosition(ctx, base, so, qp) && Dist2D(qp, at) < 6.0f) human_near = true;
          }
          if (human_near) continue;  // a player at its side is about to take it
          best = d, liked = like, bot.boat = v;
        }
        if (bot.boat) {
          bot.boat_until = now + std::chrono::seconds(25 + (over ? int(best * 0.35f) : 0)), bot.presses = 0;
          bot.no_boat_since = {};
          REXLOG_INFO("BF bots: {} heads for {} ({:.0f} m): its flag {:.0f} m off, {:.0f} m of it sea", bot.name,
                      VehicleName(base, bot.boat), best, Dist2D(pos, bot.goal_pos), StraightWater(pos, bot.goal_pos));
        } else if (over && !on_deck) {
          // Ours: no boat for 20 s: it holds its island for a while.
          if (bot.no_boat_since == Clock::time_point{}) bot.no_boat_since = now;
          else if (now - bot.no_boat_since > std::chrono::seconds(20))
            bot.no_boat_until = now + std::chrono::seconds(45), bot.no_boat_since = {}, bot.goal = -1, bot.goal_until = now;
        }
      }
    }
    if (bot.boat) {
      bool keep = now < bot.boat_until;
      {
        std::lock_guard lock(g.mutex);
        keep = keep && g.vehicles.count(bot.boat);
      }
      float at[3] = {};
      keep = keep && CachedPosition(ctx, base, bot.boat, at);
      const uint32_t driver = keep ? SeatPlayer(base, bot.boat, 0) : 0;
      keep = keep && (!driver || IsBot(driver));
      keep = keep && !EnemyAboard(base, bot.boat, Load32(base, bot.player + 48));  // an enemy got in on the way
      const bool hangs = keep && fresh::rushing::Hangs(bot, at, pos, now);  // ours: Rush
      keep = keep && !hangs;
      if (keep && (Dist2D(at, pos) < 5.0f || fresh::rushing::Beside(ctx, base, bot.boat, at, pos)) && std::fabs(at[1] - pos[1]) < 6.0f) {
        // Seats 0 to 2 only (the driver's and the two guns'): the server's seating sometimes takes a landing craft's
        // places 3 to 5 too, where the soldier keeps its own weapon and no button gets it out (run fx_boat5).
        // (Ours: the passengers' places too. Standing, above, has a way out of them since: over seat 1 or 2 once those got off.)
        const uint32_t n = std::min<uint32_t>(SeatCount(ctx, base, bot.boat), fresh::On(fresh::kGunner) ? 8 : 3);
        for (uint32_t seat = 0; seat < n; ++seat) {
          if (SeatPlayer(base, bot.boat, seat)) continue;
          PPCContext call = ctx;
          call.r3.u64 = bot.player, call.r4.u64 = bot.boat, call.r5.u64 = seat;
          sub_82398B98(call, base);
          if (Load32(base, bot.player + 312) == bot.boat) {
            REXLOG_INFO("BF bots: {} gets in {} (seat {})", bot.name, VehicleName(base, bot.boat), seat);
            bot.boated = true;
            break;
          }
        }
        if (Load32(base, bot.player + 312) == bot.boat) {
          bot.boat = 0;
          continue;
        }
        // Every seat the server's seating takes is full (it refuses a landing craft's places 3 to 5): no enter button
        // either, the game's own pick, which put the bot in a place where it keeps its own weapon and which it then
        // never left (27 Nov 2026, run fx_boat2: pressed to get off for three minutes on the beach). It walks or swims.
        // BF_BOT_STANDTEST=1 (developer builds, tests of the way out of such a place): the button as before.
        bool stand_test = false;
#if defined(BF_DEV_TOOLS)
        static const bool stand_env = std::getenv("BF_BOT_STANDTEST") != nullptr;
        stand_test = stand_env;
#endif
        if (!stand_test) keep = false;
        else if (now >= bot.next_press) {
          bot.press_until = now + std::chrono::milliseconds(250);
          bot.next_press = now + std::chrono::milliseconds(1500);
          if (++bot.presses > 4) keep = false;
          else REXLOG_INFO("BF bots: {} presses enter at {} (BF_BOT_STANDTEST)", bot.name, VehicleName(base, bot.boat));
        }
      }
      if (!keep) {
        REXLOG_INFO("BF bots: {} gives up on {}{}", bot.name, VehicleName(base, bot.boat),
                    fresh::rushing::On() && AuditOn() ? fmt::format(", from {:.1f} {:.1f} {:.1f}, it lies at {:.1f} {:.1f}, {:.1f} m off{}", pos[0], pos[1], pos[2], at[0], at[2], Dist2D(at, pos),
                                                                    hangs ? ": came no nearer" : now >= bot.boat_until ? ": the time was over" : ": no place in it") : std::string());
        bot.off_vehicle = bot.boat, bot.off_until = now + std::chrono::minutes(3);
        bot.boat = 0;
      } else if (walks && !on_deck) {
        // Ours: on its way there it thinks as on any way (it sees, it shoots, it goes round things). On its carrier's
        // deck it goes straight, over the edge, as before.
        bot.errand = true, bot.errand_vehicle = bot.boat, std::copy(at, at + 3, bot.errand_at);
      } else {
        bot.doing = "walks off its carrier to a boat";
        bot.want_yaw = YawTo(pos, at), bot.want_pitch = 0;
        bot.forward = Dist2D(at, pos) < 2.0f ? 0.0f : 1.0f, bot.strafe = 0, bot.fire = false, bot.ads = false;
        bot.sprint = Dist2D(at, pos) > 8.0f;
        CostTimer t(&cost.drive);
        Drive(ctx, base, bot, soldier, dt);
        continue;
      }
    }
    if (on_deck && !bot.boat && !bot.errand) {  // (above) waiting on the deck for a boat
      bot.doing = "waits on its carrier";
      if (!bot.deck_waiting) {
        bot.deck_waiting = true;
        REXLOG_INFO("BF bots: {} waits on the deck for a boat ({:.0f} m to its flag, {:.0f} m of it sea)", bot.name,
                    Dist2D(pos, bot.goal_pos), StraightWater(pos, bot.goal_pos));
      }
      bot.forward = bot.strafe = 0, bot.sprint = false, bot.fire = false, bot.ads = false;
      bot.pin_since = {};  // (ours: it stands because it waits)
      CostTimer t(&cost.drive);
      Drive(ctx, base, bot, soldier, dt);
      continue;
    }
    bot.deck_waiting = false;
#if defined(BF_DEV_TOOLS)
    // BF_BOT_WEAPONTEST=1 (tests): the first bot, on foot, stands and presses each weapon concept in turn (5 s apart, 8 s
    // after the match starts: Y, the pad's weapon swap (the user, 23 Nov 2026; concepts 9 AltFire and 19
    // CycleSecondaryInventory together in run bots_calib), then 19, 9, 18 CyclePrimaryInventory, 20 SelectMeleeWeapon,
    // 21 Reload, 30 to 33 SelectWeapon1 to 4, then Y twice more), firing a second after each; what changed in its
    // soldier and in the objects the soldier points to is logged after the press and after the shot (small numbers, and
    // pointers with the name of their data): which concept picks which weapon, where the weapon in hand and its ammo are.
    static const bool weapon_test = std::getenv("BF_BOT_WEAPONTEST") != nullptr;
    if (weapon_test && &bot == &g.bots.front() && soldier && Load32(base, bot.player + 312) == soldier) {
      static constexpr uint64_t kY = 1ull << 9 | 1ull << 19;
      static constexpr uint64_t kAll[] = {kY, 1ull << 19, 1ull << 9, 1ull << 18, 1ull << 20, 1ull << 21, 1ull << 30,
                                          1ull << 31, 1ull << 32, 1ull << 33, kY, kY};
      // BF_BOT_WEAPONTEST=y (the pad's Y six times) or a list of steps, each concepts joined by '+' ("17,18,17+9"):
      // those presses instead, the snapshot two pointers deep: the field that steps (30 Nov 2026: SelectWeapon does
      // nothing on the server, run heavy2; a player's presses in run pady1: 17 took the rifle, 18 a grenade).
      static const std::vector<uint64_t> custom = [] {
        std::vector<uint64_t> out;
        const char* v = std::getenv("BF_BOT_WEAPONTEST");
        if (!v) return out;
        if (*v == 'y' || *v == 'Y') return std::vector<uint64_t>(6, kY);
        uint64_t bits = 0;
        for (const char* q = v;; ++q) {
          if (*q >= '0' && *q <= '9') {
            char* end = nullptr;
            const long c = std::strtol(q, &end, 10);
            if (c >= 8 && c < 64) bits |= 1ull << c;
            q = end - 1;
          } else if (*q == ',' || !*q) {
            if (bits) out.push_back(bits);
            bits = 0;
            if (!*q) break;
          }
        }
        return out;
      }();
      const bool y_only = !custom.empty();
      const uint64_t* kConcepts = y_only ? custom.data() : kAll;
      const size_t kSteps = y_only ? custom.size() : std::size(kAll);
      static Clock::time_point began{};
      static std::map<uint32_t, std::vector<uint32_t>> before;
      static int marks = 0;  // the step's snapshots logged: bit 0 the press's, bit 1 the shot's
      static int step_at = -1;
      static std::map<uint32_t, std::string> holder;  // where each snapshot object is pointed to from
      if (began == Clock::time_point{}) began = now + std::chrono::seconds(8);
      auto name_of = [&](uint32_t ptr) {
        if (!Readable(ptr, 0x18)) return std::string();
        const uint32_t data = Load32(base, ptr + 0x14);
        std::string n = Readable(data, 0x10) ? DataText(base, Load32(base, data + 0xC)) : std::string();
        if (n.empty() && Readable(ptr, 0x10)) n = DataText(base, Load32(base, ptr + 0xC));
        return n;
      };
      auto snapshot = [&]() {
        std::map<uint32_t, std::vector<uint32_t>> m;
        auto take = [&](uint32_t obj, uint32_t words) {
          if (!Readable(obj, words * 4) || m.count(obj)) return;
          auto& v = m[obj];
          v.resize(words);
          for (uint32_t k = 0; k < words; ++k) v[k] = Load32(base, obj + 4 * k);
        };
        take(soldier, 0x400);
        std::vector<uint32_t> first;
        for (uint32_t k = 0; k < 0x400; ++k) {
          const uint32_t ptr = Load32(base, soldier + 4 * k);
          if (ptr != soldier && ptr >= 0x40000000 && !InImage(ptr) && Readable(ptr, 0x200) && !m.count(ptr)) {
            take(ptr, 0x80);
            first.push_back(ptr);
          }
        }
        if (y_only)
          for (const uint32_t o : first)
            for (uint32_t k = 0; k < 0x80; ++k) {
              const uint32_t ptr = Load32(base, o + 4 * k);
              if (ptr != soldier && ptr >= 0x40000000 && !InImage(ptr) && Readable(ptr, 0x200) && m.size() < 6000) {
                if (!m.count(ptr)) holder[ptr] = fmt::format("{:08X}+{:#x}", o, 4 * k);
                take(ptr, 0x80);
              }
            }
        for (uint32_t k = 0; k < 0x400; ++k) {
          const uint32_t ptr = Load32(base, soldier + 4 * k);
          if (m.count(ptr) && !holder.count(ptr)) holder[ptr] = fmt::format("soldier+{:#x}", 4 * k);
        }
        return m;
      };
      auto diff = [&](const char* when, uint64_t which) {
        const auto now_m = snapshot();
        std::string out;
        int n = 0;
        for (const auto& [obj, v] : now_m) {
          const auto it = before.find(obj);
          if (it == before.end()) continue;
          for (size_t k = 0; k < v.size() && k < it->second.size() && n < 120; ++k) {
            const uint32_t a = it->second[k], b = v[k];
            if (a == b) continue;
            const bool small = a < 64 && b < 64;
            const std::string na = small ? std::string() : name_of(a), nb = small ? std::string() : name_of(b);
            if (!small && na.empty() && nb.empty()) continue;
            const auto hd = holder.find(obj);
            out += fmt::format(" [{}{:08X}{}+{:#x}: {:X}{} -> {:X}{}]", obj == soldier ? "soldier " : "", obj,
                               hd != holder.end() ? " (" + hd->second + ")" : std::string(), 4 * k, a,
                               na.empty() ? "" : " " + na, b, nb.empty() ? "" : " " + nb);
            ++n;
          }
        }
        std::string bits;
        for (int c = 0; c < 64; ++c)
          if (which >> c & 1) bits += fmt::format("{}{}", bits.empty() ? "" : "+", c);
        REXLOG_INFO("BF bots weapon test: concept {} {}: held '{}';{}", bits, when, HeldWeapon(base, soldier),
                    out.empty() ? " nothing" : out);
        before = now_m;
      };
      bot.forward = bot.strafe = 0, bot.sprint = bot.ads = false, bot.fire = false, bot.test_bits = 0;
      bot.want_pitch = 0, bot.want_yaw = bot.yaw;
      const double t = std::chrono::duration<double>(now - began).count();
      const int step = t >= 0 ? int(t / 5.0) : -1;
      if (step >= 0 && step < int(kSteps)) {
        const double in = t - step * 5.0;
        if (step != step_at) {
          step_at = step, marks = 0;
          before = snapshot();
        }
        if (in >= 0.2 && in < 0.45) bot.test_bits = kConcepts[step];
        if (in >= 1.5 && !(marks & 1)) marks |= 1, diff("after the press", kConcepts[step]);
        if (in >= 2.0 && in < 2.6) bot.fire = true;
        if (in >= 4.0 && !(marks & 2)) marks |= 2, diff("after the shot", kConcepts[step]);
      }
      Drive(ctx, base, bot, soldier, dt);
      continue;
    }
#endif
    // Out of a plane (BailCheck): its fall speed, and A for the parachute once it falls (over 5 m/s, from 0.4 s after
    // it got out), again 1.5 s on while still over 12 m/s (an open parachute comes down at 8.7, run bail3), three
    // tries; its fall logged every half second (tests' detail).
    if (now < bot.chute_until) {
      if (bot.chute_y_at == Clock::time_point{}) {
        bot.chute_y = pos[1], bot.chute_y_at = now;
      } else if (const double el = std::chrono::duration<double>(now - bot.chute_y_at).count(); el >= 0.2) {
        bot.fall_speed = float((bot.chute_y - pos[1]) / el);
        bot.chute_y = pos[1], bot.chute_y_at = now;
      }
      if (now >= bot.chute_next && bot.fall_speed > (bot.chute_tries ? 12.0f : 5.0f) && bot.chute_tries < 3) {
        ++bot.chute_tries;
        bot.chute_press_until = now + std::chrono::milliseconds(250);
        bot.chute_next = now + std::chrono::milliseconds(1500);
        REXLOG_INFO("BF bots: {} opens its parachute (try {}), falling {:.0f} m/s at {:.0f} m", bot.name, bot.chute_tries,
                    bot.fall_speed, pos[1]);
      }
      if (REXCVAR_GET(bf_bots_log_detail) && now >= bot.chute_log) {
        bot.chute_log = now + std::chrono::milliseconds(500);
        REXLOG_INFO("BF bots: {} falls at {:.1f} m/s, {:.1f} m", bot.name, bot.fall_speed, pos[1]);
      }
      if (bot.chute_tries > 0 && bot.fall_speed < 1.0f && now >= bot.chute_next) bot.chute_until = {};  // down
    }
    if (StagedBot(ctx, base, bot, soldier, pos, now, dt)) continue;  // the benchmark's firefight (its match only)
#if defined(BF_DEV_TOOLS)
    if (ScenarioOn() && ScenarioBot(ctx, base, bot, soldier, pos, listed, now, dt)) {
      if (AuditOn()) AuditBot(ctx, base, bot, soldier, pos, listed, now);
      continue;
    }
#endif
    // (Not in the Christmas boss fight: its brain would walk it to the boats and planes, and off the deck, run xb2.)
    if (now >= bot.next_think && !xmas_boss::FightOn()) {
      bot.next_think = fresh::NextThought(bot.next_think, now, bot.index);
      CostTimer t(&cost.think);
      Think(ctx, base, bot, soldier, pos, listed, now);
    }
    fresh::Falls(bot, pos, now);
    if (!xmas_boss::FightOn()) fresh::Steer(bot, pos, now);  // ours: the way between two thoughts
    if (air_raid) fresh::OnDeck(ctx, base, bot, soldier, pos, now);  // ours: nobody walks off a carrier
    // The Christmas boss fight (xmas_boss.cpp): the bot stands on its carrier and shoots the presents thrown at it, else
    // the tree.
    if (xmas_boss::FightOn()) {
      const float eye[3] = {pos[0], pos[1] + 1.6f, pos[2]};
      float yaw = 0, pitch = 0;
      bool fire = false;
      if (xmas_boss::BotAim(bot.team, eye, &yaw, &pitch, &fire)) {
        bot.want_yaw = yaw, bot.want_pitch = pitch, bot.fire = fire, bot.fire_tol = 0.06f;
        bot.forward = 0, bot.strafe = 0, bot.sprint = false, bot.boat = 0;
      }
    }
    {
      CostTimer t(&cost.drive);
      Drive(ctx, base, bot, soldier, dt);
    }
    if (AuditOn()) AuditBot(ctx, base, bot, soldier, pos, listed, now);
    if (now >= bot.next_log && REXCVAR_GET(bf_bots_log_detail)) {
      bot.next_log = now + std::chrono::seconds(3);
      REXLOG_INFO("BF bots: {} (team {}) at {:.1f} {:.1f} {:.1f}, heading {:.2f}{}{}", bot.name,
                  Load32(base, bot.player + 48), pos[0], pos[1], pos[2], bot.yaw, bot.enemy ? ", fighting" : "",
                  bot.fire ? ", firing" : "");
    }
  }
}

}  // namespace bf1943

// The Christmas boss mode's view of the world (xmas_boss.h): the players, spawn points, vehicles and flags as the bots
// read them.
namespace bf1943::xmas_boss {

std::vector<WorldPlayer> WorldPlayers(PPCContext& ctx, uint8_t* base) {
  std::vector<WorldPlayer> out;
  const uint32_t manager = Manager(base);
  if (!manager) return out;
  std::unordered_map<uint32_t, const Bot*> bots;
  for (const Bot& b : g.bots) bots[b.player] = &b;
  const auto now = Clock::now();
  for (uint32_t p : ListedPlayers(base, manager)) {
    if (!Readable(p, 0x220)) continue;
    WorldPlayer w;
    w.player = p, w.team = int(Load32(base, p + 48));
    if (w.team != 1 && w.team != 2) continue;
    w.name = PlayerName(base, p);
    const auto bit = bots.find(p);
    w.bot = bit != bots.end() || base[p + 532] != 0;
    const uint32_t so = Load32(base, p + 288);
    if (so && Readable(so, 0x140)) {
      w.soldier = so;
      const uint32_t ctl = Load32(base, p + 312);
      if (ctl && ctl != so && Readable(ctl, 0x20)) w.controlled = ctl, w.vehicle = VehicleName(base, ctl);
      if (!Position(ctx, base, w.controlled ? w.controlled : so, w.pos)) w.soldier = 0;
      // A plane's pilot (Santa's Air Raid, xmas_coral.cpp): its nose, the transform's third row (as PlaneTick's).
      if (w.soldier && w.controlled && Load32(base, p + 292) == 0 && IsPlane(w.vehicle)) {
        PPCContext mc = ctx;
        mc.r3.u64 = w.controlled;
        sub_822A7BB0(mc, base);
        const uint32_t mt = mc.r3.u32;
        if (Readable(mt, 64)) {
          const float f[3] = {LoadF(base, mt + 32), LoadF(base, mt + 36), LoadF(base, mt + 40)};
          const float l = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
          if (l > 0.5f && std::isfinite(l)) {
            w.pilot = true;
            for (int i = 0; i < 3; ++i) w.fwd[i] = f[i] / l;
          }
        }
      }
    }
    if (bit != bots.end()) {
      const Bot& b = *bit->second;
      w.firing = now - b.fired_at < std::chrono::milliseconds(150);
      w.yaw = b.yaw, w.pitch = b.pitch, w.aim = true;
    } else {
      const uint32_t in = Load32(base, p + 280), st = in && Readable(in, 360) ? Load32(base, in + 352) : 0;
      if (st && Readable(st, 176)) {
        w.firing = LoadF(base, st + 8 + 4 * 7) > 0.5f;
        w.bomb = w.pilot && LoadF(base, st + 8 + 4 * 8) > 0.5f;  // (a pilot's right bumper: mnk_actions.cpp's c8)
        w.yaw = LoadF(base, st + 136), w.pitch = LoadF(base, st + 140);
        w.aim = std::isfinite(w.yaw) && std::isfinite(w.pitch);
      }
    }
    if (w.pilot) {  // (a pilot's aim is its plane's nose, a bot's or a player's)
      w.yaw = std::atan2(-w.fwd[0], w.fwd[2]), w.pitch = std::asin(std::clamp(w.fwd[1], -1.0f, 1.0f));
      w.aim = true;
    }
    out.push_back(std::move(w));
  }
  return out;
}

std::vector<WorldSpawn> WorldSpawns(PPCContext& ctx, uint8_t* base) {
  std::vector<WorldSpawn> out;
  std::vector<uint32_t> spawns;
  std::set<uint32_t> vehicle_spawns;
  {
    std::lock_guard lock(g.mutex);
    spawns.assign(g.spawns.begin(), g.spawns.end());
    vehicle_spawns = g.vehicle_spawns;
  }
  for (uint32_t e : spawns) {
    if (!Readable(e, 0x100) || Load32(base, e) != kSoldierSpawnVtable || !Readable(Load32(base, e + 20), 0x110)) continue;
    WorldSpawn w;
    w.entity = e, w.team = int(Load32(base, e + 52)), w.vehicle = vehicle_spawns.count(e) != 0;
    if (!Position(ctx, base, e, w.pos)) continue;
    out.push_back(w);
  }
  return out;
}

int GroundAt(PPCContext& ctx, uint8_t* base, float x, float z, float top, float bottom, float* y) {
  // The soldier that cast last, else the first listed one with a physics world (the bots' own first: they are many).
  static uint32_t last = 0;
  auto cast = [&](uint32_t soldier) -> int {  // 1 hit, 0 nothing hit, -1 no ray through this soldier
    const float from[3] = {x, top, z}, to[3] = {x, bottom, z};
    float frac = 1.0f;
    bool failed = true;
    const bool got = Ray(ctx, base, soldier, from, to, &frac, nullptr, &failed);
    if (failed) return -1;
    if (!got || frac >= 1.0f) return 0;
    *y = top + (bottom - top) * frac;
    return 1;
  };
  if (last && Readable(last, 0x140)) {
    const int r = cast(last);
    if (r >= 0) return r;
  }
  last = 0;
  const uint32_t manager = Manager(base);
  if (!manager) return -1;
  for (uint32_t p : ListedPlayers(base, manager)) {
    if (!Readable(p, 0x140)) continue;
    const uint32_t so = Load32(base, p + 288);
    if (!so || !Readable(so, 0x140)) continue;
    const int r = cast(so);
    if (r < 0) continue;
    last = so;
    return r;
  }
  return -1;
}

bool LockedVehicle(const uint8_t* base, uint32_t vehicle, std::string* name) {
  const VehicleKind& k = KindOf(base, vehicle);
  if (name) *name = k.name;
  return k.boat || IsPlane(k.name);
}

std::vector<WorldVehicle> WorldVehicles(PPCContext& ctx, uint8_t* base) {
  std::vector<WorldVehicle> out;
  std::vector<uint32_t> vs;
  {
    std::lock_guard lock(g.mutex);
    vs.assign(g.vehicles.begin(), g.vehicles.end());
  }
  for (uint32_t v : vs) {
    if (!Readable(v, 0x200)) continue;
    WorldVehicle w;
    w.vehicle = v;
    const VehicleKind& k = KindOf(base, v);
    w.name = k.name, w.boat = k.boat, w.plane = IsPlane(k.name);
    const uint32_t seats = SeatCount(ctx, base, v);
    for (uint32_t i = 0; i < seats && !w.occupied; ++i) w.occupied = SeatPlayer(base, v, i) != 0;
    if (!Position(ctx, base, v, w.pos)) continue;
    out.push_back(w);
  }
  return out;
}

std::vector<uint32_t> FindGuestWords(const uint8_t* base, const uint32_t* words, size_t count, size_t max) {
  std::vector<uint32_t> found;
  if (!base || !words || !count) return found;
  ForEachGuestRange(base, [&](uint64_t start, uint64_t end) {
    if (found.size() >= max) return;
    for (uint64_t a64 = (start + 3) & ~3ull; a64 + 4 * count <= end && found.size() < max; a64 += 4) {
      const uint32_t a = uint32_t(a64);
      if (Load32(base, a) != words[0]) continue;
      size_t k = 1;
      while (k < count && Load32(base, a + uint32_t(4 * k)) == words[k]) ++k;
      if (k == count) found.push_back(a);
    }
  });
  return found;
}

bool WorldFlags(uint8_t* base, std::vector<WorldFlag>& out) {
  out.clear();
  // The bots' own scan when they run; else the mode's own, once a level (on a thread: it reads all guest memory).
  static std::vector<Flag> own;
  static uint32_t own_manager = 0;
  static std::shared_ptr<std::pair<std::vector<Flag>, std::atomic<bool>>> scan;
  const std::vector<Flag>* flags = &g.flags;
  if (g.flags.empty()) {
    const uint32_t manager = Manager(base);
    if (!manager) return false;
    if (own_manager != manager) {
      if (!scan) {
        scan = std::make_shared<std::pair<std::vector<Flag>, std::atomic<bool>>>();
        scan->second = false;
        std::thread([base, s = scan] {
          ScanFlags(base, s->first);
          s->second = true;
        }).detach();
      }
      if (!scan->second) return false;
      own = scan->first, own_manager = manager;
      scan.reset();
    }
    flags = &own;
  }
  if (flags->empty()) return false;
  for (const Flag& f : *flags) {
    WorldFlag w;
    w.entity = f.entity, w.name = f.name, w.takeable = f.takeable, w.owner = FlagOwner(base, f);
    std::copy(f.pos, f.pos + 3, w.pos);
    out.push_back(std::move(w));
  }
  return true;
}

}  // namespace bf1943::xmas_boss

// Ours: whoever gets into Large Conquest's bomber sees it from behind first (TekRantGaming, 30 December 2026). The game takes up the
// number of the view that the player had in the last vehicle (the player's +92), whichever that was, and the bomber's second view is
// the bomb sight. The number is put back after it, so a jeep or a tank still keeps the player's choice.
namespace bf1943 {
namespace {
bool SeatOfBomber(const uint8_t* base, uint32_t seat, uint32_t player) {
  const auto of = [&](uint32_t vehicle) {
    if (vehicle == seat || !Readable(vehicle & ~3u, 0x98) || (vehicle & 3)) return false;
    const uint32_t seats = Load32(base, vehicle + 144);
    if ((seats & 3) || !Readable(seats, 4) || Load32(base, seats) != seat) return false;
    const uint32_t data = Load32(base, vehicle + 0x14);
    return !(data & 3) && Readable(data, 0x10) && DataText(base, Load32(base, data + 0xC)).find("omber") != std::string::npos;
  };
  if (!Readable(seat, 0x130) || !Readable(player, 0x140)) return false;
  if (of(Load32(base, player + 304)) || of(Load32(base, player + 312))) return true;
  for (uint32_t at = 4; at < 0x130; at += 4)
    if (of(Load32(base, seat + at))) return true;
  return false;
}
}  // namespace
}  // namespace bf1943
REX_HOOK_RAW(sub_822E6310) {
  // (The number of the view goes on being read while the player sits there, so it stays 0. The one that the player had in the vehicle before
  // comes back with the next vehicle.)
  static std::mutex mutex;
  static std::map<uint32_t, uint32_t> kept;
  const uint32_t player = ctx.r4.u32;
  const bool bomber = bf1943::SeatOfBomber(base, ctx.r3.u32, player);
  if (player >= 0x00100000u && !(player & 3)) {
    std::lock_guard lock(mutex);
    if (bomber) {
      const uint32_t was = Load32(base, player + 92);
      kept.try_emplace(player, was);
      REXLOG_INFO("BF bomber: a player gets in: seen from behind (the view before was {})", was);
      Store32(base, player + 92, 0);
    } else if (const auto it = kept.find(player); it != kept.end()) {
      Store32(base, player + 92, it->second);
      kept.erase(it);
    }
  }
  __imp__sub_822E6310(ctx, base);
}

#if defined(BF_DEV_TOOLS)
namespace bf1943 {
// Ours: the bots' ray for the placing tool of Rush (rush_placer.inc), in the player's own game. There a soldier has its character
// physics elsewhere than on the server: it is the one among its pointers whose world casts rays.
bool DevLevelRay(PPCContext& ctx, uint8_t* base, uint32_t soldier, const float from[3], const float to[3], float hit[3], bool* failed) {
  static uint32_t at = 0;
  const auto fits = [&](uint32_t offset) {
    const uint32_t phys = Load32(base, soldier + offset);
    if (!Readable(phys, 0x140) || !InImage(Load32(base, phys))) return false;
    const uint32_t world = Load32(base, phys + 104);
    if (!Readable(world, 16) || !InImage(Load32(base, world)) || !InImage(Load32(base, Load32(base, world) + 144))) return false;
    const uint32_t data = Load32(base, phys + 148);
    return Readable(data, 0x48) && LoadF(base, data + 0x44) > 0.5f && LoadF(base, data + 0x44) < 3.0f;  // how deep it can wade
  };
  if (failed) *failed = true;
  if (!at || !fits(at)) {
    at = 0;
    for (uint32_t o = 16; o < 0x600 && !at; o += 4)
      if (Readable(soldier + o, 4) && fits(o)) at = o;
    static uint32_t said = 0;
    if (at != said) {
      said = at;
      REXLOG_INFO("BF rush places: the soldier's physics are at +{}", at);
    }
    if (!at) return false;
  }
  float fraction = 1;
  return PhysicsRay(ctx, base, Load32(base, soldier + at), from, to, &fraction, hit, failed) && fraction < 1.0f;
}
}  // namespace bf1943
#endif
