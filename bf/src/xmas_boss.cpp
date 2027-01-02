// The Christmas boss mode on the dedicated server (TekRantGaming, 9 Dec 2026: the Christmas event's first custom game
// mode; its three stage fight, 10 Dec 2026; docs/CHRISTMAS-BOSS.md). A Wake Island round in two phases:
//   1. The match: every flag a team takes gives it a wrench (each 5 % more health for its carrier later and a bigger
//      repair at each of the fight's stage changes; 10 at most).
//   2. At no tickets the round goes on: every soldier is sent to its own team's carrier (the game's own suicide, then
//      every spawn on the carrier), boats and planes are locked, the decks are walled in (a soldier who leaves its deck
//      is sent back), and a giant Christmas tree rises from the sea between the carriers. Its health bar has three
//      thirds, each a stage with its own attacks:
//        stage 1, the thrower: presents and bauble bombs thrown at both carriers, swarms of bauble bats;
//        stage 2, the tide: waves at BOTH carriers at once (weakened by fire while it charges them), the gingerbread
//          men they wash up the hulls, fewer throws;
//        stage 3, the storm: a hurricane over its head throwing ice shards, lightning at the decks, dark angels.
//      Each stage change hardens the tree for 9 s while it transforms, and the carriers' crews repair them. Endings:
//      the tree killed, Christmas is saved and the round is a draw; a carrier sunk (only possible in stage 3: before it
//      the crews keep each carrier over a fifth of its health), the tree laughs and sinks, and the other team wins.
// Only on the event server's word: gmhost.py writes <user data>/event_mode.txt ("boss 1") from its events.json, and the
// mode starts with the next Wake Island round (never by date, never in normal play). The state goes to
// <user data>/boss_state.bin every 100 ms, which gmhost.py sends to every player as comms kind 18.
//
// The game's hooks: its ticket setter (sub_82335388) is held at 1 or more while the mode runs, so the game never sees
// a team run out until the mode ends the round itself; its seating (sub_82398B98) refuses boats and planes in the
// fight; its spawn (game_fixes.cpp) is moved to the carrier; a soldier is killed by sub_82303A68 (what the game's own
// suicide, sub_8239DDA0, calls with the player's soldier).

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "bf1943_pch.h"

#include <rex/cvar.h>
#include <rex/logging.h>

#include "server_stats.h"
#include "ctf.h"  // Capture the Flag holds the other ticket changes (D322)
#include <bf/reborn/rush.h>  // ours
#include "xmas_boss.h"
#include "xmas_frozen.h"  // Wake Island Frozen's rounds: the boss on them too (D610)
#include "xmas_boss_shared.h"
#include "xmas_coral.h"
#include "xmas_presents.h"
#include <bf/reborn/christmas_host.h>  // ours: the Christmas event in a match of this PC
#include <bf/reborn/tick_files.h>  // ours: the small files, off the server's tick

REXCVAR_DECLARE(bool, server);
REXCVAR_DECLARE(std::string, user_data_root);

REX_EXTERN(sub_82303A68);           // a soldier's death by its own hand (the game's suicide, sub_8239DDA0, calls it)
REX_EXTERN(__imp__sub_82335388);   // the game's ticket setter (counter, f1): the round's end at 0
REX_EXTERN(__imp__sub_82398B98);   // the server's seating (player, vehicle, seat)

namespace bf1943::xmas_boss {
namespace {

using Clock = std::chrono::steady_clock;

uint32_t Load32(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

double EnvDouble(const char* name, double fallback) {
  const char* v = std::getenv(name);
  return v && *v ? std::atof(v) : fallback;
}

// The event server's switch and its tuning (event_mode.txt, gmhost.py): "boss 1", then "key value" lines.
struct Config {
  bool on = false;
  double hp_scale = 1.0;        // the tree's health times this
  double carrier_scale = 1.0;   // the carriers' health times this
  double attack_scale = 1.0;    // the throws' and waves' pace times this
  double start_at = -1;         // tests: phase 2 this many seconds into the round, whatever the tickets
  double match_limit = kMatchLimit;  // phase 1's length (events.json "match_seconds"; a test's start_at)
  std::string end_test;         // tests: "save" or "sink" a little into the fight
  int start_stage = 1;          // tests: the fight begun in this stage
  bool test_fire = false;       // tests: every human fires at the tree (its face every other second): the hit marker
};

struct Shot {
  Clock::time_point next{};
};

// The fight's numbers (docs/CHRISTMAS-BOSS.md "Balance": since 12 Dec 2026 about 4 to 5 minutes for an average lobby,
// 3 at the fastest, under 6 for a weak one or a server of bots; TekRantGaming: "it seems like the fight goes on for
// too long". The model: Recomp\xmas-boss2\scripts\balance_sim.py).
namespace tune {
// The tree's health: a base and a share for each human and each bot on. (A human puts about 5 damage a second on the
// tree. Until 12 Dec 2026 bots counted as humans: 133 000 on the 64 bot test server, every stage dragged to its crack
// and the storm to the clock. A bot was measured at 0.3 then, runs b2 to b16, while most of them stood waiting for a
// boat and never fired; since the polish pass, 13 Dec 2026, they all fire: 61 bots about 105 a second, 1.7 each, run
// b4, and the fight of a server of bots hit the soft cap's floor, 2.8 minutes with its carriers at 90 %. A bot is a
// quarter of a human here, and in the attacks' density and a present's hits.)
constexpr double kHpBase = 3000.0, kHpPerHuman = 1200.0, kHpPerBot = 300.0;
// No melting: past this share of its health a second (over a few seconds), fire does a third of its damage. A third
// of the bar then takes at least about 60 s, however many fire at it (the fight about 3 minutes at the fastest).
constexpr double kSoftCap = 0.0055, kSoftCapRest = 0.33;
// The carriers: health, each wrench's share, the floor they are held at before stage 3, the most one hit can take.
constexpr double kCarrierHp = 4000.0, kPerWrench = 0.05, kFloor = 0.20, kMostOneHit = 0.04;
// Before stage 3, unseen (TekRantGaming, 10 Dec 2026: no carrier lost before the storm, "without the player realizing
// it", and a fighting chance throughout): under kTaperFrom of its health a carrier's hits shrink toward kTaperLeast as
// it nears its floor, so its bar still creeps down and never stops dead; at the storm its crews' patch brings it to
// kStormLeast at least.
constexpr double kTaperFrom = 0.55, kTaperLeast = 0.12, kStormLeast = 0.45;
// A stage change's repair: a base and a share for each wrench (of the carrier's full health).
constexpr double kRepairBase = 0.02, kRepairPerWrench = 0.025;
// Damage to a carrier by what reaches it.
constexpr float kPresentDmg = 40, kBaubleDmg = 100, kShardDmg = 45, kBatDmg = 25, kGingerDmg = 45, kAngelDmg = 80,
                kWaveDmg = 120, kBoltDmg = 50;
// Hits to bring things down, in a present's (whose own grows with the players on): see ProjectileHits.
constexpr float kBaubleHits = 3.0f, kShardHits = 0.8f, kBatHits = 0.6f, kGingerHits = 0.8f, kAngelHits = 2.5f;
// A wave's charge broken by this share of the tree's health in damage: both waves of the pair weakened. (0.04 was
// out of reach: in a 6 s charge it needs more than the soft cap lets through. 0.015 is about 66 damage a second at
// 16 players: most of both teams on the tree, or a few AA guns.)
constexpr double kBreak = 0.015;
// The pace of each attack, seconds between (each carrier's own), by stage 1, 2, 3 (0 none in that stage).
constexpr double kThrow[4] = {0, 8.5, 11.0, 12.0};
constexpr double kBauble[4] = {0, 0.2, 0.3, 0.35};  // the share of throws that are bauble bombs
constexpr double kBats[4] = {0, 26.0, 34.0, 40.0};
constexpr double kWaves[4] = {0, 0, 32.0, 40.0};  // (both carriers at once)
constexpr double kGinger[4] = {0, 0, 40.0, 52.0};  // a pair climbing between the waves' own
// (The storm's own a little thicker since 12 Dec 2026: shorter, it is still the fight where a carrier can be lost.)
constexpr double kShards[4] = {0, 0, 0, 9.0};
constexpr double kBolts[4] = {0, 0, 0, 18.0};
constexpr double kAngels[4] = {0, 0, 0, 22.0};
// The fight's last two minutes (of kFightLimit): the tree throws and summons this much faster.
constexpr double kEnrageAt = 480.0, kEnrage = 1.5;
// Stage 1 or 2 dragging (a server whose players hardly hurt it, or all bots): past this long in it its bark cracks
// and every hit counts for more, a 1 more each kCrackEvery seconds, at most kCrackMost times. Without it a fight whose
// carriers sit at their floor (stages 1 and 2) would never end.
// Cracked, it also bleeds a third of its health (a stage) over kCrackBleed seconds by itself (run b3: 16 bots alone do
// about 2 damage a second): stages 1 and 2 end within about kCrackAfter + kCrackBleed, whoever plays.
constexpr double kCrackAfter = 80.0, kCrackEvery = 30.0, kCrackMost = 3.0, kCrackBleed = 70.0;
// The storm cracks too since 12 Dec 2026, later and slower (it bleeds its third over kCrack3Bleed): a weak lobby still
// finishes the fight in about 6 minutes, unless a carrier sinks first; the 10 minute clock stays as the backstop.
constexpr double kCrack3After = 90.0, kCrack3Bleed = 120.0;
// The share of bots that keep shooting the tree while things fly at their carrier (as players would split up; run b2:
// every bot chasing presents, the tree lost 568 of 27800 in 90 s).
constexpr double kBotsOnTree = 0.4;
}  // namespace tune

struct BoltMark {
  int carrier = 0;
  float pos[3] = {};
  double left = 0;
};

struct Mode {
  // Re-entrant: the mode's own calls into the game (the round's end, a kill) can come back into its hooks (RoundOver,
  // SpawnInstead) on the same thread (run xb1: a plain std::mutex taken again there threw, and the server crashed as
  // the round ended).
  std::recursive_mutex mutex;
  Config cfg;
  Clock::time_point cfg_looked{};
  std::string cfg_text;
  bool round_on = false;     // this round runs the mode (decided at its start)
  uint32_t round = ~0u;
  Clock::time_point round_at{}, phase_at{}, last_tick{}, wrote_at{}, deck_at{}, flags_at{};
  std::atomic<uint8_t> phase{kOff};
  State st;
  std::map<uint32_t, int> holders;  // flag entity -> its last holder (1, 2), for the wrenches
  bool flags_known = false;
  std::vector<WorldSpawn> carrier_spawns[2];
  size_t next_spawn[2] = {};
  std::map<uint32_t, Shot> shots;    // per player: its next shot
  std::map<uint32_t, Clock::time_point> hit_at;  // per HitName: its last hit (State::hits, kept 1 s)
  std::map<uint32_t, Clock::time_point> spawned_at;  // per soldier: when first seen (the deck lock's grace)
  // Each attack's clock (seconds to its next), per carrier where it has one.
  double next_throw[2] = {}, next_bats[2] = {}, next_ginger[2] = {}, next_shard[2] = {}, next_bolt[2] = {},
         next_angel[2] = {};
  double next_wave = 0, next_sea_bolt = 0;
  double charge_damage = 0;
  double shift_left = 0;      // a stage's change running: seconds left (the tree hardened)
  double rate = 0;            // the damage's running sum over about 3 s (the soft cap's)
  std::vector<BoltMark> marks;
  bool allow_end = false;     // our own call of the ticket setter (the round's end)
  std::atomic<bool> zero_hit{false};  // the game set a team's tickets under 1 in phase 1 (held at 1): phase 2 now
  Clock::time_point detect_at{};  // the last look for Wake Island's carriers this round
  bool ended = false;
  double fight_time = 0, anim_left = 0;
  double stage_at[kStages + 2] = {};    // the fight time each stage began
  double damage_in[kStages + 1] = {};   // the tree's damage in each stage
  uint16_t next_id = 1, next_event = 1;
  double damage_by[3] = {};   // the tree's damage by team (logged)
  int shot_down_by[3] = {}, minions_down_by[3] = {};
  int landed[2] = {}, reached[2] = {};  // projectiles that hit each carrier; minions that did
  double carrier_damage[2][8] = {};      // each carrier's damage by source (logged at the end)
  int people = 8;             // players on at the awakening (the tree's health; the attacks' density)
  double density = 1.0;
  bool swapped = false;  // team 1 spawns on the Japanese carrier (found from the spawn points; flags bit 4)
  std::mt19937 rng{12345};
} m;

enum Source { kSrcPresent, kSrcBauble, kSrcShard, kSrcBat, kSrcGinger, kSrcAngel, kSrcWave, kSrcBolt };
constexpr const char* kSourceNames[8] = {"presents", "bauble bombs", "shards", "bats", "gingerbread", "angels", "waves",
                                         "lightning"};

// A team's carrier (0 the US one, 1 the Japanese one): the state's lists are by carrier, the game's by team (1, 2).
int CarrierOf(int team) { return m.swapped ? (team == 1 ? 1 : 0) : team - 1; }

float Rand(float a, float b) { return std::uniform_real_distribution<float>(a, b)(m.rng); }

void SetAnim(uint8_t anim, double seconds) { m.st.anim = anim, m.st.anim_time = 0, m.anim_left = seconds; }

void AddEvent(uint8_t type, int team, const float* pos) {
  Event e;
  e.id = m.next_event++, e.type = type, e.team = uint8_t(team);
  if (pos) std::copy(pos, pos + 3, e.pos);
  m.st.events.push_back(e);
}

void ReadConfig() {
  const auto now = Clock::now();
  if (now - m.cfg_looked < std::chrono::seconds(2)) return;
  m.cfg_looked = now;
  Config c;
  std::string text;
#if defined(BF_DEV_TOOLS)
  // BF_DEV_BOSS=1 (tests without a host's events.json): the mode on.
  if (const char* v = std::getenv("BF_DEV_BOSS"); v && *v == '1') text = "boss 1\n";
#endif
  const std::filesystem::path dir = REXCVAR_GET(user_data_root);
  if (text.empty() && !dir.empty()) text = bf::reborn::tick_files::read(dir / "event_mode.txt");
  std::istringstream in(text);
  std::string key;
  double value;
  while (in >> key >> value) {
    if (key == "boss") c.on = value >= 1;
    else if (key == "hp_scale") c.hp_scale = std::clamp(value, 0.01, 20.0);
    else if (key == "carrier_scale") c.carrier_scale = std::clamp(value, 0.05, 20.0);
    else if (key == "attack_scale") c.attack_scale = std::clamp(value, 0.2, 5.0);
    else if (key == "match_seconds") c.match_limit = std::clamp(value, 60.0, 3600.0);
  }
#if defined(BF_DEV_TOOLS)
  // Tests: BF_DEV_BOSS_HP_SCALE, BF_DEV_BOSS_AT=<s> (phase 2 that far into the round), BF_DEV_BOSS_END=save|sink|time,
  // BF_DEV_BOSS_STAGE=<2|3> (the fight begins in that stage, its health at that stage's top).
  c.hp_scale *= EnvDouble("BF_DEV_BOSS_HP_SCALE", 1.0);
  c.carrier_scale *= EnvDouble("BF_DEV_BOSS_CARRIER_SCALE", 1.0);
  c.start_at = EnvDouble("BF_DEV_BOSS_AT", -1.0);
  c.start_stage = int(EnvDouble("BF_DEV_BOSS_STAGE", 1.0));
  if (const char* v = std::getenv("BF_DEV_BOSS_END")) c.end_test = v;
  c.test_fire = EnvDouble("BF_DEV_BOSS_FIRE", 0.0) > 0.5;
  if (c.start_at >= 0) c.match_limit = std::max(c.start_at, 5.0);  // (its countdown shown to the test's time)
#endif
  if (text != m.cfg_text) {
    REXLOG_INFO("BF xmas boss: the event server's mode is {} (hp x{:.2f}, carriers x{:.2f}, attacks x{:.2f}){}",
                c.on ? "on" : "off", c.hp_scale, c.carrier_scale, c.attack_scale,
                c.on ? ": from the next Wake Island round" : "");
    m.cfg_text = text;
  }
  m.cfg = c;
}

void WriteState(bool force) {
  const auto now = Clock::now();
  if (!force && now - m.wrote_at < std::chrono::milliseconds(100)) return;
  m.wrote_at = now;
  const std::filesystem::path dir = REXCVAR_GET(user_data_root);
  if (dir.empty()) return;
  ++m.st.seq;
  const std::string body = Encode(m.st);
  // Ours: the host is in this program when the match is of this PC, and needs no file.
  if (!bf::reborn::christmas_host::state(bf::reborn::christmas_host::kBoss, body))
    bf::reborn::tick_files::write_bytes(dir / "boss_state.bin", body);
}

// (No suicide's -10 for the player, nor a death in the stats: server_stats::ModeKill.)
void Kill(PPCContext& ctx, uint8_t* base, uint32_t soldier) {
  server_stats::ModeKill mode_kill;
  PPCContext call = ctx;
  call.r3.u64 = soldier;
  sub_82303A68(call, base);
}

void SetPhase(uint8_t phase) {
  m.phase = phase;
  m.st.phase = phase;
  m.phase_at = Clock::now();
  m.st.phase_time = 0;
}

// The round's start: the mode runs it when the event server's switch is on and the level is Wake Island (its carriers'
// spawn points where Wake Island's are).
void RoundStarts(PPCContext& ctx, uint8_t* base) {
  const bool ran = m.round_on;
  m.st = State{};
  // The last round ran the mode: one state saying it is off, at once (the players' games had kept the last round's
  // ending, and the game's ticket bars hidden, for up to 8 s into the next round: the host's 3 s and their own 5).
  if (ran) WriteState(true);
  m.holders.clear(), m.flags_known = false, m.shots.clear(), m.spawned_at.clear(), m.marks.clear(), m.hit_at.clear();
  m.zero_hit = false;
  m.allow_end = false, m.ended = false, m.fight_time = 0, m.charge_damage = 0, m.shift_left = 0, m.rate = 0;
  m.damage_by[1] = m.damage_by[2] = 0, m.shot_down_by[1] = m.shot_down_by[2] = 0;
  m.minions_down_by[1] = m.minions_down_by[2] = 0;
  for (int c = 0; c < 2; ++c) {
    m.landed[c] = m.reached[c] = 0;
    for (double& d : m.carrier_damage[c]) d = 0;
  }
  for (double& d : m.damage_in) d = 0;
  for (double& d : m.stage_at) d = 0;
  for (auto& v : m.carrier_spawns) v.clear();
  m.round_at = Clock::now();
  m.round_on = false;
  if (!m.cfg.on) {
    SetPhase(kOff);
    return;
  }
  // D610 (TekRantGaming, 14 Dec 2026): the boss fight runs on Wake Island Frozen too: the two are one (its spawn points
  // and carriers are Wake Island's; the tree stands in the sea, clear of the ice). Before it, frozen rounds had no boss.
  if (frozen::LevelLoaded()) {
    static uint32_t told_round = ~0u;
    if (told_round != m.round) REXLOG_INFO("BF xmas boss: round {} is Wake Island Frozen: the boss fight on the ice (D610)", m.round);
    told_round = m.round;
  }
  const std::vector<WorldSpawn> spawns = WorldSpawns(ctx, base);
  // Which team's spawn points are on which carrier: team 1 on the US one is the usual way round; the other is taken
  // too (the state says so, flags bit 4, for the players' HUD).
  int straight = 0, crossed = 0;
  for (const WorldSpawn& s : spawns) {
    if (s.vehicle || (s.team != 1 && s.team != 2)) continue;
    if (DeckInside(s.team - 1, s.pos) > -2.0f) ++straight;
    if (DeckInside(2 - s.team, s.pos) > -2.0f) ++crossed;
  }
  m.swapped = crossed > straight;
  for (const WorldSpawn& s : spawns) {
    if (s.vehicle || (s.team != 1 && s.team != 2)) continue;
    const int c = CarrierOf(s.team);
    if (DeckInside(c, s.pos) > -2.0f) m.carrier_spawns[c].push_back(s);
  }
  if (m.swapped) m.st.flags |= 4;
  if (m.carrier_spawns[0].empty() || m.carrier_spawns[1].empty()) {
    REXLOG_INFO("BF xmas boss: round {} is not on Wake Island ({} spawn points, {} and {} on the carriers): not run",
                m.round, spawns.size(), m.carrier_spawns[0].size(), m.carrier_spawns[1].size());
    SetPhase(kOff);
    return;
  }
  m.round_on = true;
  SetPhase(kMatch);
  REXLOG_INFO("BF xmas boss: round {} on Wake Island runs the boss mode (carrier spawn points: US {}, Japan {}; team 1 "
              "is {})",
              m.round, m.carrier_spawns[0].size(), m.carrier_spawns[1].size(), m.swapped ? "Japan" : "the US");
}

// Phase 1: a wrench for each flag a team takes (its holder changes to that team from anyone else).
void Wrenches(uint8_t* base) {
  std::vector<WorldFlag> flags;
  if (!WorldFlags(base, flags)) return;
  for (const WorldFlag& f : flags) {
    if (!f.takeable) continue;
    auto it = m.holders.find(f.entity);
    if (it == m.holders.end()) {
      m.holders[f.entity] = f.owner;  // as the round found it: no wrench
      continue;
    }
    if (f.owner == 0 || f.owner == it->second) continue;
    it->second = f.owner;
    if (f.owner != 1 && f.owner != 2) continue;
    const int c = CarrierOf(f.owner);
    uint8_t& w = m.st.wrenches[c];
    if (w < 99) ++w;
    AddEvent(kEvWrench, c + 1, f.pos);
    REXLOG_INFO("BF xmas boss: {} took flag '{}': a wrench ({} now)", c == 0 ? "the US" : "Japan", f.name, w);
  }
  m.flags_known = true;
}

// Phase 2 begins: every soldier to its carrier (by death and a spawn there), the tree's health by the players on.
void Awaken(PPCContext& ctx, uint8_t* base, const char* why) {
  const std::vector<WorldPlayer> players = WorldPlayers(ctx, base);
  int killed = 0, people = 0, humans = 0;
  for (const WorldPlayer& p : players) {
    ++people;
    if (!p.bot) ++humans;
    if (!p.soldier) continue;
    Kill(ctx, base, p.soldier);
    ++killed;
  }
  // Players by what they shoot: a bot a quarter of a human, as in the tree's health (polish pass, 13 Dec 2026: the
  // attacks' density and the hits a present takes counted bots whole, so on a server of 62 bots each present took 43
  // hits and the attacks came 1.5 times as thick, run b1: a carrier sunk 100 s into the storm, the tree at 19 %).
  const double shooters = humans + (people - humans) * (tune::kHpPerBot / tune::kHpPerHuman);
  m.people = std::max(int(std::lround(shooters)), 8);
  // More players, more on each carrier to shoot things down: the attacks come thicker (0.6 to 1.5 times).
  m.density = std::clamp(shooters / 16.0, 0.6, 1.5);
  m.st.boss_max = float(m.cfg.hp_scale * (tune::kHpBase + tune::kHpPerHuman * humans + tune::kHpPerBot * (people - humans)));
  m.st.boss_hp = m.st.boss_max;
  for (int c = 0; c < 2; ++c) {
    const int w = std::min<int>(m.st.wrenches[c], 10);
    m.st.carrier_max[c] = float(m.cfg.carrier_scale * tune::kCarrierHp * (1.0 + tune::kPerWrench * w));
    m.st.carrier_hp[c] = m.st.carrier_max[c];
  }
  m.st.flags |= 2;
  SetPhase(kAwaken);
  SetAnim(kAnimRise, kBossRiseSeconds);
  m.st.rise = 0, m.st.wet = 1, m.st.stage = 0;
  AddEvent(kEvRedeploy, 0, nullptr);
  REXLOG_INFO("BF xmas boss: {}: the tree awakes. {} soldiers sent to their carriers; {} players ({} human; {} by their "
              "shooting), density {:.2f}; the tree {:.0f} health, the carriers {:.0f} (US, {} wrenches) and {:.0f} (Japan, {} wrenches)",
              why, killed, people, humans, m.people, m.density, m.st.boss_max, m.st.carrier_max[0], m.st.wrenches[0],
              m.st.carrier_max[1], m.st.wrenches[1]);
  std::string spawns;
  for (int c = 0; c < 2; ++c)
    for (const WorldSpawn& s : m.carrier_spawns[c])
      spawns += fmt::format(" {}:{:.0f},{:.0f},{:.0f}", c ? "JP" : "US", s.pos[0], s.pos[1], s.pos[2]);
  REXLOG_INFO("BF xmas boss: carrier spawn points:{}", spawns);
}

// The boss's hands (where a throw leaves from): its sides, two thirds up, by how far it has risen.
void HandAt(int side, float out[3]) {
  out[0] = kBossAt[0] + (side ? 24.0f : -24.0f) * kBossScale;
  out[1] = kSeaLevel + 66.0f * kBossScale * m.st.rise;
  out[2] = kBossAt[2];
}

// A point on the deck to aim at: anywhere along it, a little in from its edges.
void DeckTarget(int c, float out[3]) {
  const Carrier& k = kCarriers[c];
  DeckPoint(c, Rand(-k.half_len * 0.8f, k.half_len * 0.8f), Rand(-k.half_wid * 0.6f, k.half_wid * 0.6f), out);
}

// A carrier hurt: at most a share of its health at once, and before stage 3 over its floor, its hits shrinking as it
// nears it (tune::kTaperFrom: unseen, so every fight reaches the storm with its carriers in danger but afloat).
// Logged by its source.
void HurtCarrier(int c, float dmg, int source) {
  State& s = m.st;
  dmg = std::min(dmg, float(tune::kMostOneHit * s.carrier_max[c]) + 0.01f);
  float floor = 0.0f;
  const float before = s.carrier_hp[c];
  if (s.stage < 3 && s.carrier_max[c] > 0) {
    floor = float(tune::kFloor * s.carrier_max[c]);
    const double left = before / s.carrier_max[c];
    const double t = (left - tune::kFloor) / (tune::kTaperFrom - tune::kFloor);
    dmg *= float(std::clamp(t, tune::kTaperLeast, 1.0));
  }
  s.carrier_hp[c] = std::max(std::min(before, std::max(floor, before - dmg)), 0.0f);
  m.carrier_damage[c][source] += before - s.carrier_hp[c];
}

void Throw(int target) {
  // (As the shard volleys: past the message's 28 a throw was drawn by nobody but still landed on a carrier.)
  if (m.st.projectiles.size() >= kMaxProjectiles) return;
  Projectile p;
  p.id = m.next_id++;
  p.target = uint8_t(target);
  const bool bauble = Rand(0, 1) < tune::kBauble[m.st.stage];
  p.kind = bauble ? kBauble : kPresent;
  HandAt(target == 0 ? 0 : 1, p.from);
  DeckTarget(target, p.to);
  p.flight = bauble ? Rand(9.5f, 11.0f) : Rand(7.0f, 8.5f);
  p.hp = 1;
  m.st.projectiles.push_back(p);
  m.st.target = uint8_t(target);
  if (m.st.anim == kAnimIdle || m.st.anim == kAnimThrow) SetAnim(kAnimThrow, 1.4);
  AddEvent(kEvThrow, target + 1, p.from);
}

// Stage 3: a volley of ice shards from the storm's rim on the carrier's side, falling on its deck.
void ShardVolley(int target, int count) {
  const Carrier& k = kCarriers[target];
  const float dx = k.origin[0] - kStormAt[0], dz = k.origin[2] - kStormAt[2];
  const float l = std::max(std::hypot(dx, dz), 1.0f);
  float at[3] = {};
  for (int i = 0; i < count; ++i) {
    if (m.st.projectiles.size() >= kMaxProjectiles) break;
    Projectile p;
    p.id = m.next_id++;
    p.target = uint8_t(target);
    p.kind = kShard;
    const float a = Rand(-0.5f, 0.5f);
    const float ux = dx / l * std::cos(a) - dz / l * std::sin(a), uz = dz / l * std::cos(a) + dx / l * std::sin(a);
    p.from[0] = kStormAt[0] + ux * kStormRadius * 0.85f;
    p.from[1] = kStormAt[1] - 25.0f;
    p.from[2] = kStormAt[2] + uz * kStormRadius * 0.85f;
    DeckTarget(target, p.to);
    p.flight = Rand(6.5f, 8.0f);
    p.hp = 1;
    m.st.projectiles.push_back(p);
    std::copy(p.from, p.from + 3, at);
  }
  AddEvent(kEvShardVolley, target + 1, at);
}

// Minions set out at carrier c.
void Spawn(uint8_t kind, int c, int count) {
  State& s = m.st;
  const Carrier& k = kCarriers[c];
  float cry[3] = {};
  int made = 0;
  for (int i = 0; i < count; ++i) {
    if (s.minions.size() >= kMaxMinions) break;
    Minion n;
    n.id = m.next_id++;
    n.kind = kind, n.target = uint8_t(c), n.seed = uint8_t(m.rng() & 0xFF), n.hp = 1;
    const float toward = std::atan2(k.origin[0] - kBossAt[0], k.origin[2] - kBossAt[2]);
    if (kind == kBat) {
      // From the tree's branches on the carrier's side, 60 to 110 m up.
      const float a = toward + Rand(-0.9f, 0.9f);
      const float h = Rand(60.0f, 110.0f);
      const float r = std::max(8.0f, (1.0f - h / kBossHeight) * 30.0f * kBossScale);
      n.from[0] = kBossAt[0] + std::sin(a) * r, n.from[1] = kSeaLevel + h, n.from[2] = kBossAt[2] + std::cos(a) * r;
      DeckTarget(c, n.to);
    } else if (kind == kGinger) {
      // From the sea by the hull on the side facing the tree, then over the deck.
      float along, across, up;
      DeckLocal(c, kBossAt, &along, &across, &up);
      const float side = across < 0 ? -1.0f : 1.0f;
      const float a = Rand(-k.half_len * 0.75f, k.half_len * 0.75f);
      DeckPoint(c, a, side * (k.half_wid + 2.5f), n.from);
      n.from[1] = kSeaLevel;
      DeckPoint(c, a * 0.7f + Rand(-12.0f, 12.0f), Rand(-k.half_wid * 0.4f, k.half_wid * 0.4f), n.to);
    } else {
      // From the storm, on the carrier's side.
      const float a = toward + Rand(-0.6f, 0.6f);
      n.from[0] = kStormAt[0] + std::sin(a) * kStormRadius * 0.6f, n.from[1] = kStormAt[1] - 10.0f;
      n.from[2] = kStormAt[2] + std::cos(a) * kStormRadius * 0.6f;
      DeckTarget(c, n.to);
    }
    n.length = MinionLength(kind, n.from, n.to);
    s.minions.push_back(n);
    std::copy(n.from, n.from + 3, cry);
    ++made;
  }
  if (made > 0) AddEvent(kEvSwarm, kind + 1, cry);
}

float PresentHits() {
  // Hits to bring a present down (a rifle's shot 1, an AA gun's 3): more with more players on (a bot a quarter), so a
  // full server still has to aim.
  return 6.0f + 0.6f * float(m.people);
}
float ProjectileHits(const Projectile& p) {
  return PresentHits() * (p.kind == kBauble ? tune::kBaubleHits : p.kind == kShard ? tune::kShardHits : 1.0f);
}
float MinionHits(const Minion& n) {
  return PresentHits() * (n.kind == kBat ? tune::kBatHits : n.kind == kGinger ? tune::kGingerHits : tune::kAngelHits);
}

// The stage change: the tree hardens for kShiftSeconds and transforms; the carriers' crews repair them.
void BeginStage(int stage) {
  State& s = m.st;
  s.stage = uint8_t(stage);
  s.stage_time = 0;
  m.stage_at[stage] = m.fight_time;
  if (stage == 1) {
    m.next_throw[0] = 5, m.next_throw[1] = 9.5;
    m.next_bats[0] = 16, m.next_bats[1] = 28;
    return;
  }
  m.shift_left = kShiftSeconds;
  s.flags |= 8;
  if (stage == 3) s.flags |= 1;  // (the music's rage)
  SetAnim(stage == 2 ? kAnimShift2 : kAnimShift3, kShiftSeconds);
  const float face[3] = {kBossAt[0], kSeaLevel + kFace.y, kBossAt[2]};
  AddEvent(kEvStage, stage, face);
  AddEvent(kEvRoar, 0, face);
  for (int c = 0; c < 2; ++c) {
    const int w = std::min<int>(s.wrenches[c], 10);
    const float add = float((tune::kRepairBase + tune::kRepairPerWrench * w) * s.carrier_max[c]);
    const float before = s.carrier_hp[c];
    s.carrier_hp[c] = std::min(s.carrier_max[c], s.carrier_hp[c] + add);
    // Into the storm with a fighting chance (tune::kStormLeast), as the crews' patch.
    if (stage == 3) s.carrier_hp[c] = std::max(s.carrier_hp[c], float(tune::kStormLeast * s.carrier_max[c]));
    float at[3];
    DeckPoint(c, 0, 0, at);
    AddEvent(kEvRepair, c + 1, at);
    REXLOG_INFO("BF xmas boss: the {} carrier's crews repair it: {:.0f} -> {:.0f} of {:.0f} ({} wrenches)",
                c ? "Japanese" : "US", before, s.carrier_hp[c], s.carrier_max[c], w);
  }
  // The new stage's first attacks, after the change.
  const double after = kShiftSeconds;
  m.next_throw[0] = after + 3, m.next_throw[1] = after + 7;
  m.next_bats[0] = after + 14, m.next_bats[1] = after + 22;
  m.next_wave = after + (stage == 2 ? 2.0 : 16.0);
  m.next_ginger[0] = after + 24, m.next_ginger[1] = after + 30;
  m.next_shard[0] = after + 4, m.next_shard[1] = after + 9;
  m.next_bolt[0] = after + 8, m.next_bolt[1] = after + 19;
  m.next_angel[0] = after + 12, m.next_angel[1] = after + 25;
  m.next_sea_bolt = 1.0;
  const double took = m.fight_time - m.stage_at[stage - 1];
  REXLOG_INFO("BF xmas boss: stage {} begins {:.0f} s into the fight (stage {} took {:.0f} s; the tree {:.0f} of {:.0f}; "
              "carriers US {:.0f} of {:.0f}, Japan {:.0f} of {:.0f})",
              stage, m.fight_time, stage - 1, took, s.boss_hp, s.boss_max, s.carrier_hp[0], s.carrier_max[0],
              s.carrier_hp[1], s.carrier_max[1]);
}

// Damage to the tree from `team` (1, 2): nothing while it changes stage; past the soft cap's rate, a third; never past
// its stage's third of the bar (the next stage begins there).
void DamageTree(float d, int team) {
  State& s = m.st;
  if (m.phase != kFight || s.boss_hp <= 0 || m.shift_left > 0) return;
  const double cap = tune::kSoftCap * s.boss_max;
  if (m.rate / 3.0 > cap) d *= float(tune::kSoftCapRest);
  if (s.flags & 64)
    d *= float(std::clamp(1.0 + (s.stage_time - (s.stage < kStages ? tune::kCrackAfter : tune::kCrack3After)) / tune::kCrackEvery,
                          1.0, tune::kCrackMost));
  m.rate += d;
  const float floor = s.stage < kStages ? s.boss_max * float(kStages - s.stage) / float(kStages) : 0.0f;
  const float before = s.boss_hp;
  s.boss_hp = std::max(floor, s.boss_hp - d);
  const float done = before - s.boss_hp;
  m.damage_by[team] += done;
  m.damage_in[s.stage] += done;
  for (Wave& w : s.waves)
    if (w.state == 0) {
      m.charge_damage += done;
      break;
    }
  if (s.stage < kStages && s.boss_hp <= floor) BeginStage(s.stage + 1);
}

// A hit by a player (its HitName; 0 a bot's: none listed) for its hit marker: its line moved to the front.
void NoteHit(uint32_t who, uint8_t kind) {
  if (!who) return;
  std::vector<Hit>& hits = m.st.hits;
  Hit h;
  h.who = who;
  for (auto it = hits.begin(); it != hits.end(); ++it)
    if (it->who == who) {
      h = *it;
      hits.erase(it);
      break;
    }
  h.count = uint8_t(h.count + 1), h.kind = kind;
  if (m.hit_at.empty() && hits.empty())
    REXLOG_INFO("BF xmas boss: a player's hit (its name's hash {:06x}, kind {}): the hit marker's list", who, kind);
  hits.insert(hits.begin(), h);
  m.hit_at[who] = Clock::now();
}

// A shot along a ray: the nearest projectile or minion it passes through, else the tree. `who`: the shooter's
// HitName (0 for a bot).
void ShootRay(const float eye[3], const float dir[3], float damage, int team, uint32_t who) {
  float best = 1e9f;
  Projectile* hit = nullptr;
  Minion* hit_minion = nullptr;
  for (Projectile& p : m.st.projectiles) {
    if (p.state != kFlying) continue;
    float at[3];
    ArcAt(p.from, p.to, p.flight, ApexOf(p.kind), p.age, at);
    const float t = RaySphere(eye, dir, at, p.kind == kBauble ? 7.0f : p.kind == kShard ? 4.5f : 5.0f);
    if (t >= 0 && t < best && t < 900) best = t, hit = &p;
  }
  for (Minion& n : m.st.minions) {
    if (n.state != kMinLive) continue;
    float at[3], fwd[3];
    MinionAt(n.kind, n.from, n.to, n.seed, n.length, n.age, at, fwd);
    const float t = RaySphere(eye, dir, at, MinionRadius(n.kind));
    if (t >= 0 && t < best && t < 900) best = t, hit = nullptr, hit_minion = &n;
  }
  if (hit_minion) {
    Minion& n = *hit_minion;
    NoteHit(who, kHitThing);
    n.hp -= damage / MinionHits(n);
    if (n.hp <= 0) {
      n.hp = 0, n.state = kMinDown, n.since = 0;
      float at[3], fwd[3];
      MinionAt(n.kind, n.from, n.to, n.seed, n.length, n.age, at, fwd);
      AddEvent(kEvMinionDown, n.kind + 1, at);
      ++m.minions_down_by[team];
    }
    return;
  }
  if (hit) {
    NoteHit(who, kHitThing);
    hit->hp -= damage / ProjectileHits(*hit);
    if (hit->hp <= 0) {
      hit->hp = 0, hit->state = kShotDown, hit->since = 0;
      float at[3];
      ArcAt(hit->from, hit->to, hit->flight, ApexOf(hit->kind), hit->age, at);
      AddEvent(kEvShotDown, team, at);
      ++m.shot_down_by[team];
    }
    return;
  }
  if (m.phase != kFight || m.st.boss_hp <= 0) return;
  const float lift = BossLift(m.st.rise);
  float c[3] = {kBossAt[0], kSeaLevel + kFace.y + lift, kBossAt[2]};
  float mult = 0;
  if (RaySphere(eye, dir, c, kFace.r) >= 0) mult = 2.0f;
  for (const Ball& b : kBody) {
    if (mult > 0) break;
    c[1] = kSeaLevel + b.y + lift;
    if (RaySphere(eye, dir, c, b.r) >= 0) mult = 1.0f;
  }
  if (mult <= 0) return;
  NoteHit(who, m.shift_left > 0 ? kHitShielded : mult > 1.5f ? kHitFace : kHitBody);
  DamageTree(damage * mult, team);
}

// Every soldier with its trigger down fires at its gun's pace along its aim (the eye 1.6 m over a soldier's feet, a
// gunner's 2 m over its gun). A bot hits about half its shots (its spread at these distances).
void Shooting(const std::vector<WorldPlayer>& players) {
  const auto now = Clock::now();
  for (const WorldPlayer& q : players) {
    WorldPlayer p = q;
#if defined(BF_DEV_TOOLS)
    if (m.cfg.test_fire && !p.bot && p.soldier && m.phase == kFight) {  // (BF_DEV_BOSS_FIRE: the hit marker's test)
      const bool face = (int(m.fight_time) & 1) != 0;
      const float to[3] = {kBossAt[0], kSeaLevel + BossLift(m.st.rise) + (face ? kFace.y : kBody[0].y), kBossAt[2]};
      const float eye_y = p.pos[1] + (p.vehicle.empty() ? 1.6f : 2.0f);
      const float dx = to[0] - p.pos[0], dy = to[1] - eye_y, dz = to[2] - p.pos[2];
      p.yaw = std::atan2(-dx, dz), p.pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz)), p.aim = p.firing = true;
    }
#endif
    if (!p.soldier || !p.firing || !p.aim) continue;
    Shot& s = m.shots[p.player];
    if (now < s.next) continue;
    const bool gun = !p.vehicle.empty();
    s.next = now + std::chrono::milliseconds(gun ? 80 : 110);
    if (p.bot && Rand(0, 1) > 0.5f) continue;
    const float eye[3] = {p.pos[0], p.pos[1] + (gun ? 2.0f : 1.6f), p.pos[2]};
    const float cp = std::cos(p.pitch);
    const float dir[3] = {-std::sin(p.yaw) * cp, std::sin(p.pitch), std::cos(p.yaw) * cp};
    ShootRay(eye, dir, gun ? 3.0f : 1.0f, CarrierOf(p.team) + 1, p.bot ? 0u : HitName(p.name));
  }
}

// The decks' walls: a soldier who leaves its own carrier's deck (or falls into the sea) is sent back by a death and a
// spawn on the deck. 2 s of grace after it is first seen (a spawn).
void DeckLock(PPCContext& ctx, uint8_t* base, const std::vector<WorldPlayer>& players) {
  const auto now = Clock::now();
  if (now - m.deck_at < std::chrono::milliseconds(250)) return;
  m.deck_at = now;
  std::set<uint32_t> seen;
  for (const WorldPlayer& p : players) {
    if (!p.soldier) continue;
    seen.insert(p.soldier);
    auto [it, fresh] = m.spawned_at.emplace(p.soldier, now);
    if (now - it->second < std::chrono::seconds(2)) continue;
    if (p.team != 1 && p.team != 2) continue;
    const int c = CarrierOf(p.team);
    const float in = DeckInside(c, p.pos);
    if (in >= 0) continue;
    REXLOG_INFO("BF xmas boss: {} left the {} carrier's deck ({:.0f} {:.0f} {:.0f}, {:.1f} m out): sent back", p.name,
                c == 0 ? "US" : "Japanese", p.pos[0], p.pos[1], p.pos[2], -in);
    AddEvent(kEvRedeploy, c + 1, p.pos);
    Kill(ctx, base, p.soldier);
    m.spawned_at[p.soldier] = now + std::chrono::seconds(10);
  }
  for (auto it = m.spawned_at.begin(); it != m.spawned_at.end();)
    it = seen.count(it->first) ? std::next(it) : m.spawned_at.erase(it);
}

void LogSummary(const char* how) {
  const State& s = m.st;
  std::string stages;
  for (int k = 1; k <= kStages; ++k) {
    if (k > s.stage) break;
    const double end = k < s.stage ? m.stage_at[k + 1] : m.fight_time;
    stages += fmt::format(" stage {} {:.0f} s ({:.0f} damage);", k, end - m.stage_at[k], m.damage_in[k]);
  }
  REXLOG_INFO("BF xmas boss: the fight's timings ({}): {:.0f} s in all;{} {} players", how, m.fight_time, stages,
              m.people);
  for (int c = 0; c < 2; ++c) {
    std::string by;
    for (int k = 0; k < 8; ++k)
      if (m.carrier_damage[c][k] > 0) by += fmt::format(" {} {:.0f},", kSourceNames[k], m.carrier_damage[c][k]);
    REXLOG_INFO("BF xmas boss: the {} carrier ends at {:.0f} of {:.0f}; its damage:{} ({} projectiles landed, {} minions "
                "reached it)",
                c ? "Japanese" : "US", s.carrier_hp[c], s.carrier_max[c], by, m.landed[c], m.reached[c]);
  }
}

// Ours: a match's admin skips the round (match_rules.cpp): a draw, whatever the tree did.
void EndSkipped(uint8_t* base, PPCContext& ctx) {
  m.allow_end = true;
  for (const Counter& c : RoundCounters(base)) {
    if ((c.team != 1 && c.team != 2) || c.out) continue;
    PPCContext call = ctx;
    call.r3.u64 = c.counter;
    call.f1.f64 = 0.0;
    __imp__sub_82335388(call, base);
  }
  m.allow_end = false;
  m.ended = true;
  SetPhase(kOver);
  REXLOG_INFO("BF xmas boss: the round ends: an admin skipped it, a draw");
}

void EndRound(uint8_t* base, PPCContext& ctx) {
  const std::vector<Counter> counters = RoundCounters(base);
  m.allow_end = true;
  for (const Counter& c : counters) {
    // The saved ending: both teams to 0 in the same tick (a draw); else the sunk carrier's team alone.
    if (c.team != 1 && c.team != 2) continue;
    const int carrier = CarrierOf(c.team);
    const bool lose = m.st.ending == 1 || m.st.ending == 4 || (m.st.ending == 2 && carrier == 1) ||
                      (m.st.ending == 3 && carrier == 0);
    if (!lose || c.out) continue;
    PPCContext call = ctx;
    call.r3.u64 = c.counter;
    call.f1.f64 = 0.0;
    __imp__sub_82335388(call, base);
  }
  m.allow_end = false;
  m.ended = true;
  SetPhase(kOver);
  REXLOG_INFO("BF xmas boss: the round ends: {} (the tree's damage: US {:.0f}, Japan {:.0f}; presents shot down: US {}, "
              "Japan {}; minions: US {}, Japan {})",
              m.st.ending == 1   ? "Christmas saved, a draw"
              : m.st.ending == 4 ? "the time ran out: the tree won, both teams lose"
              : m.st.ending == 2 ? "the US wins"
                                 : "Japan wins",
              m.damage_by[1], m.damage_by[2], m.shot_down_by[1], m.shot_down_by[2], m.minions_down_by[1],
              m.minions_down_by[2]);
}

// An attack's clock: down by the pace; true (and set again) when it is due. `every` 0: not in this stage.
bool Due(double& left, double every, double dt, double pace) {
  if (every <= 0) return false;
  left -= dt * pace;
  if (left > 0) return false;
  left = every * (1.0 + Rand(-0.15f, 0.15f));
  return true;
}

void Fight(PPCContext& ctx, uint8_t* base, double dt, const std::vector<WorldPlayer>& players) {
  State& s = m.st;
  m.fight_time += dt;
  s.fight_time = float(m.fight_time);
  s.stage_time += float(dt);
  m.rate *= std::exp(-dt / 3.0);
  // Every 30 s, how the fight goes (the balance's evidence: docs/CHRISTMAS-BOSS.md, "Balance").
  if (std::floor(m.fight_time / 30.0) != std::floor((m.fight_time - dt) / 30.0)) {
    REXLOG_INFO("BF xmas boss: {:.0f} s: stage {}, the tree {:.0f} of {:.0f} (damage US {:.0f}, Japan {:.0f}); carriers "
                "US {:.0f}, Japan {:.0f}; shot down US {}, Japan {}; minions down US {}, Japan {}; landed {} and {}, "
                "minions reached {} and {}",
                m.fight_time, int(s.stage), s.boss_hp, s.boss_max, m.damage_by[1], m.damage_by[2], s.carrier_hp[0],
                s.carrier_hp[1], m.shot_down_by[1], m.shot_down_by[2], m.minions_down_by[1], m.minions_down_by[2],
                m.landed[0], m.landed[1], m.reached[0], m.reached[1]);
  }
  const int st = std::clamp<int>(s.stage, 1, kStages);
  // The storm gathers in stage 3's change and stays; the tree dries from the sea (wet again from its waves' slams, and
  // kept damp by the storm's rain).
  s.storm = st < 3 ? 0.0f : std::min(1.0f, s.stage_time / float(kShiftSeconds));
  s.wet = std::max(std::max(0.0f, s.wet - float(dt) / 70.0f), 0.35f * s.storm);
  if (m.shift_left > 0 && (m.shift_left -= dt) <= 0) {
    m.shift_left = 0;
    s.flags &= uint8_t(~8);
    SetAnim(kAnimRoar, 2.5);
    REXLOG_INFO("BF xmas boss: stage {}'s change is done: the tree can be hurt again", st);
  }
  // (Every stage: every fight reaches the storm, and the storm ends in about 6 minutes of fight unless a carrier sinks.)
  if (s.stage_time > (st < kStages ? tune::kCrackAfter : tune::kCrack3After)) s.flags |= 64;  // (said on players' HUD)
  else s.flags &= uint8_t(~64);
  const bool attacking = m.shift_left <= 0;
  if (attacking && (s.flags & 64) && s.boss_hp > 0) {
    const float floor = st < kStages ? s.boss_max * float(kStages - st) / float(kStages) : 0.0f;
    const double bleed = st < kStages ? tune::kCrackBleed : tune::kCrack3Bleed;
    s.boss_hp = std::max(floor, s.boss_hp - float(s.boss_max / kStages / bleed * dt));
    if (st < kStages && s.boss_hp <= floor) BeginStage(st + 1);  // (at 0 in the storm: the fall, below)
  }
  const double pace = m.cfg.attack_scale * (m.fight_time > tune::kEnrageAt ? tune::kEnrage : 1.0);
  const double dense = pace * m.density;
  const bool charging = std::any_of(s.waves.begin(), s.waves.end(), [](const Wave& w) { return w.state == 0; });
  if (attacking) {
    for (int c = 0; c < 2; ++c) {
      if (Due(m.next_throw[c], tune::kThrow[st], dt, dense) && !charging) Throw(c);
      if (Due(m.next_bats[c], tune::kBats[st], dt, pace)) Spawn(kBat, c, 2 + int(std::lround(m.density)));
      if (Due(m.next_ginger[c], tune::kGinger[st], dt, pace)) Spawn(kGinger, c, 2);
      if (Due(m.next_shard[c], tune::kShards[st], dt, dense)) ShardVolley(c, 2);
      if (Due(m.next_angel[c], tune::kAngels[st], dt, pace)) Spawn(kAngel, c, 1 + (m.density > 1.2 ? 1 : 0));
      if (Due(m.next_bolt[c], tune::kBolts[st], dt, pace)) {
        BoltMark b;
        b.carrier = c, b.left = kBoltWarn;
        DeckTarget(c, b.pos);
        m.marks.push_back(b);
        AddEvent(kEvBoltMark, c + 1, b.pos);
      }
    }
    // The waves: a pair, one at each carrier, charged (its roots glow; its arms in the sea), then rolled out to arrive
    // together.
    if (Due(m.next_wave, tune::kWaves[st], dt, pace) &&
        std::none_of(s.waves.begin(), s.waves.end(), [](const Wave& w) { return w.state < 2; })) {
      for (int c = 0; c < 2; ++c) {
        Wave w;
        w.id = m.next_id++;
        w.target = uint8_t(c);
        w.state = 0, w.length = 6.0f;
        s.waves.push_back(w);
      }
      m.charge_damage = 0;
      SetAnim(kAnimCharge, 6.0);
      s.wet = std::max(s.wet, 0.6f);
      const float foot[3] = {kBossAt[0], kSeaLevel, kBossAt[2]};
      AddEvent(kEvWaveCharge, 0, foot);
    }
  }
  // The storm's own lightning into the sea round the tree (no harm: its look and its thunder).
  if (s.storm > 0.3f) {
    m.next_sea_bolt -= dt;
    if (m.next_sea_bolt <= 0) {
      m.next_sea_bolt = Rand(2.0f, 5.0f) / std::max(0.4f, s.storm);
      const float a = Rand(0.0f, 6.2831853f), r = Rand(70.0f, 260.0f);
      const float at[3] = {kBossAt[0] + std::sin(a) * r, kSeaLevel, kBossAt[2] + std::cos(a) * r};
      AddEvent(kEvBolt, 0, at);
    }
  }
  for (BoltMark& b : m.marks) {
    if ((b.left -= dt) > 0) continue;
    AddEvent(kEvBolt, b.carrier + 1, b.pos);
    HurtCarrier(b.carrier, tune::kBoltDmg, kSrcBolt);
  }
  m.marks.erase(std::remove_if(m.marks.begin(), m.marks.end(), [](const BoltMark& b) { return b.left <= 0; }),
                m.marks.end());
  // The waves.
  for (Wave& w : s.waves) {
    w.age += float(dt);
    if (w.state == 0 && !w.weak && m.charge_damage >= s.boss_max * tune::kBreak) {
      for (Wave& o : s.waves)
        if (o.state == 0) o.weak = true;
      SetAnim(kAnimStagger, 3.0);
      const float face[3] = {kBossAt[0], kSeaLevel + kFace.y, kBossAt[2]};
      AddEvent(kEvStagger, 0, face);
      REXLOG_INFO("BF xmas boss: the waves' charge broken ({:.0f} damage): both waves weakened", m.charge_damage);
    }
    if (w.state == 0 && w.age >= w.length) {
      w.state = 1, w.age = 0, w.length = 11.0f;
      if (w.target == 0) {
        SetAnim(kAnimWave, 2.0);
        const float face[3] = {kBossAt[0], kSeaLevel + kFace.y, kBossAt[2]};
        AddEvent(kEvRoar, 0, face);
      }
    } else if (w.state == 1 && w.age >= w.length) {
      w.state = 3, w.age = 0, w.length = 3.0f;
      HurtCarrier(w.target, w.weak ? tune::kWaveDmg * 0.5f : tune::kWaveDmg, kSrcWave);
      float at[3];
      WaveFront(w.target, 1.0f, at);
      AddEvent(kEvWaveHit, w.target + 1, at);
      // It washes gingerbread men up against the hull.
      Spawn(kGinger, w.target, w.weak ? 1 : 2 + (m.density > 1.2 ? 1 : 0));
      REXLOG_INFO("BF xmas boss: a {}wave hits the {} carrier: {:.0f} health left", w.weak ? "weakened " : "",
                  w.target ? "Japanese" : "US", s.carrier_hp[w.target]);
    }
  }
  s.waves.erase(std::remove_if(s.waves.begin(), s.waves.end(),
                               [](const Wave& w) { return w.state >= 2 && w.age >= w.length; }),
                s.waves.end());
  // Projectiles in flight: shot down, or landed on their carrier.
  for (Projectile& p : s.projectiles) {
    if (p.state != kFlying) {
      p.since += float(dt);
      continue;
    }
    p.age += float(dt);
    if (p.age < p.flight) continue;
    p.state = kLanded, p.since = 0, p.age = p.flight;
    const float dmg = p.kind == kBauble ? tune::kBaubleDmg : p.kind == kShard ? tune::kShardDmg : tune::kPresentDmg;
    HurtCarrier(p.target, dmg, p.kind == kBauble ? kSrcBauble : p.kind == kShard ? kSrcShard : kSrcPresent);
    ++m.landed[p.target];
    AddEvent(kEvImpact, p.target + 1, p.to);
  }
  s.projectiles.erase(std::remove_if(s.projectiles.begin(), s.projectiles.end(),
                                     [](const Projectile& p) { return p.state != kFlying && p.since > 2.0f; }),
                      s.projectiles.end());
  // Minions on their way: shot down, or at their carrier.
  for (Minion& n : s.minions) {
    if (n.state != kMinLive) {
      n.since += float(dt);
      continue;
    }
    n.age += float(dt);
    if (n.age < n.length) continue;
    n.state = kMinBoom, n.since = 0, n.age = n.length;
    HurtCarrier(n.target, n.kind == kBat ? tune::kBatDmg : n.kind == kGinger ? tune::kGingerDmg : tune::kAngelDmg,
                n.kind == kBat ? kSrcBat : n.kind == kGinger ? kSrcGinger : kSrcAngel);
    ++m.reached[n.target];
    AddEvent(kEvMinionBoom, n.target + 1, n.to);
  }
  s.minions.erase(std::remove_if(s.minions.begin(), s.minions.end(),
                                 [](const Minion& n) { return n.state != kMinLive && n.since > 2.5f; }),
                  s.minions.end());
  Shooting(players);
  DeckLock(ctx, base, players);
#if defined(BF_DEV_TOOLS)
  // Tests: an ending a little into the fight (BF_DEV_BOSS_END=save|sink|time).
  if (m.cfg.end_test == "save" && m.fight_time > 75) s.boss_hp = 0;
  if (m.cfg.end_test == "sink" && m.fight_time > 75) s.carrier_hp[1] = 0;
  // (time: 75 s into the fight its clock jumps to 70 s before the limit, so the countdown's last minute shows.)
  if (m.cfg.end_test == "time" && m.fight_time > 75 && m.fight_time < kFightLimit - 80) {
    m.fight_time = kFightLimit - 70, s.fight_time = float(m.fight_time);
    REXLOG_INFO("BF xmas boss: the test's time jump: {:.0f} s left", kFightLimit - m.fight_time);
  }
#endif
  // The endings.
  if (s.boss_hp <= 0) {
    s.ending = 1;
    SetPhase(kSaved);
    SetAnim(kAnimDie, 10.0);
    const float top[3] = {kBossAt[0], kSeaLevel + kBossHeight, kBossAt[2]};
    AddEvent(kEvDeath, 0, top);
    s.projectiles.clear(), s.waves.clear(), s.minions.clear(), m.marks.clear();
    REXLOG_INFO("BF xmas boss: the tree falls after {:.0f} s: Christmas is saved", m.fight_time);
    LogSummary("saved");
  } else if (s.carrier_hp[0] <= 0 || s.carrier_hp[1] <= 0) {
    const int sunk = s.carrier_hp[0] <= 0 ? 0 : 1;
    s.ending = uint8_t(sunk == 1 ? 2 : 3);
    SetPhase(kLost);
    SetAnim(kAnimLaugh, 12.0);
    const float face[3] = {kBossAt[0], kSeaLevel + kFace.y, kBossAt[2]};
    AddEvent(kEvCarrierSunk, sunk + 1, kCarriers[sunk].origin);
    AddEvent(kEvLaugh, 0, face);
    s.projectiles.clear(), s.waves.clear(), s.minions.clear(), m.marks.clear();
    REXLOG_INFO("BF xmas boss: the {} carrier is sunk after {:.0f} s: the tree laughs; {} wins", sunk ? "Japanese" : "US",
                m.fight_time, sunk ? "the US" : "Japan");
    LogSummary("a carrier sunk");
  } else if (m.fight_time >= kFightLimit) {
    // The time is up with the tree standing: it wins, both teams lose (their tickets to 0 together, as the draw's).
    s.ending = 4;
    SetPhase(kLost);
    SetAnim(kAnimLaugh, 12.0);
    const float face[3] = {kBossAt[0], kSeaLevel + kFace.y, kBossAt[2]};
    AddEvent(kEvLaugh, 0, face);
    AddEvent(kEvRoar, 0, face);
    s.projectiles.clear(), s.waves.clear(), s.minions.clear(), m.marks.clear();
    REXLOG_INFO("BF xmas boss: the time is up after {:.0f} s with the tree at {:.0f} of {:.0f} (stage {}): the tree "
                "wins, Christmas is ruined", m.fight_time, s.boss_hp, s.boss_max, int(s.stage));
    LogSummary("the time ran out");
  }
}

void Tick(PPCContext& ctx, uint8_t* base) {
  ReadConfig();
  const uint32_t round = RoundNumber();
  const auto t0 = Clock::now();
  if (round != m.round) {
    m.round = round;
    m.detect_at = t0;
    RoundStarts(ctx, base);
  } else if (!m.round_on && m.cfg.on && t0 - m.round_at < std::chrono::seconds(40) &&
             t0 - m.detect_at > std::chrono::seconds(2)) {
    // The level's spawn points may come after its counters: looked for again, the round's first 40 s.
    m.detect_at = t0;
    const auto at = m.round_at;
    RoundStarts(ctx, base);
    m.round_at = at;
  }
  if (!m.round_on) {
    if (m.phase != kOff) SetPhase(kOff);
    return;
  }
  const auto now = Clock::now();
  double dt = m.last_tick == Clock::time_point{} ? 0.0 : std::chrono::duration<double>(now - m.last_tick).count();
  m.last_tick = now;
  dt = std::clamp(dt, 0.0, 0.25);
  State& s = m.st;
  s.phase_time = float(std::chrono::duration<double>(now - m.phase_at).count());
  s.anim_time += float(dt);
  for (Event& e : s.events) e.age += float(dt);
  s.match_limit = float(m.cfg.match_limit);
  for (auto it = m.hit_at.begin(); it != m.hit_at.end();) {
    if (now - it->second < std::chrono::seconds(1)) {
      ++it;
      continue;
    }
    const uint32_t who = it->first;
    s.hits.erase(std::remove_if(s.hits.begin(), s.hits.end(), [&](const Hit& h) { return h.who == who; }), s.hits.end());
    it = m.hit_at.erase(it);
  }
  s.events.erase(std::remove_if(s.events.begin(), s.events.end(), [](const Event& e) { return e.age > 1.5f; }),
                 s.events.end());
  if (m.anim_left > 0 && (m.anim_left -= dt) <= 0 && s.phase == kFight) SetAnim(kAnimIdle, 0);
  switch (s.phase) {
    case kMatch: {
      if (now - m.flags_at > std::chrono::milliseconds(250)) {
        m.flags_at = now;
        Wrenches(base);
      }
      bool out = m.zero_hit.load();
      for (const Counter& c : RoundCounters(base))
        if (c.out) out = true;
      const double since = std::chrono::duration<double>(now - m.round_at).count();
      if (out) Awaken(ctx, base, "no tickets left");
      else if (m.cfg.start_at >= 0 && since >= m.cfg.start_at) Awaken(ctx, base, "the test's time");
      else if (s.phase_time >= m.cfg.match_limit) Awaken(ctx, base, "the match's time is up");
      break;
    }
    case kAwaken: {
      s.rise = float(std::clamp(s.phase_time / kBossRiseSeconds, 0.0f, 1.0f));
      s.wet = 1.0f;
      const std::vector<WorldPlayer> players = WorldPlayers(ctx, base);
      if (s.phase_time > 6.0f) DeckLock(ctx, base, players);
      if (s.phase_time >= kBossRiseSeconds) {
        s.rise = 1;
        SetPhase(kFight);
        SetAnim(kAnimRoar, 3.5);
        const float face[3] = {kBossAt[0], kSeaLevel + kFace.y, kBossAt[2]};
        AddEvent(kEvRoar, 0, face);
        BeginStage(1);
#if defined(BF_DEV_TOOLS)
        // Tests: the fight begun in a later stage (BF_DEV_BOSS_STAGE=2|3), its health at that stage's top.
        for (int k = 2; k <= std::min(m.cfg.start_stage, kStages); ++k) {
          s.boss_hp = s.boss_max * float(kStages - k + 1) / float(kStages);
          BeginStage(k);
        }
#endif
        REXLOG_INFO("BF xmas boss: the tree has risen and roars: the fight begins (stage {})", int(s.stage));
      }
      break;
    }
    case kFight:
      Fight(ctx, base, dt, WorldPlayers(ctx, base));
      break;
    case kSaved:
      s.rise = std::max(0.0f, 1.0f - std::max(0.0f, s.phase_time - 4.0f) / 6.0f);
      s.storm = std::max(0.0f, s.storm - float(dt) / 6.0f);
      if (s.phase_time >= 10.0f && !m.ended) EndRound(base, ctx);
      break;
    case kLost:
      s.rise = std::max(0.0f, 1.0f - std::max(0.0f, s.phase_time - 3.0f) / 9.0f);
      s.storm = std::max(0.0f, s.storm - float(dt) / 9.0f);
      if (s.phase_time >= 12.0f && !m.ended) EndRound(base, ctx);
      break;
    default:
      break;
  }
  WriteState(false);
}

}  // namespace

void ServerTick(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(server)) return;
  std::lock_guard lock(m.mutex);
  Tick(ctx, base);
}

void RoundOver() {
  std::lock_guard lock(m.mutex);
  if (m.round_on && m.phase != kOff && m.phase != kOver) {
    REXLOG_INFO("BF xmas boss: the round is over (phase {})", int(m.phase.load()));
    SetPhase(kOver);
  }
  if (m.round_on) WriteState(true);
}

bool SkipRound(PPCContext& ctx, uint8_t* base) {
  std::lock_guard lock(m.mutex);
  if (!m.round_on || m.phase == kOff || m.phase == kOver) return false;
  EndSkipped(base, ctx);
  return true;
}

bool FightOn() {
  const uint8_t p = m.phase.load();
  return p >= kAwaken && p <= kLost;
}

uint32_t SpawnInstead(PPCContext& ctx, uint8_t* base, uint32_t entity, uint32_t player) {
  (void)ctx;
  std::lock_guard lock(m.mutex);
  const int team = int(Load32(base, player + 48));
  if (team != 1 && team != 2) return entity;
  const int c = CarrierOf(team);
  auto& list = m.carrier_spawns[c];
  if (list.empty()) return entity;
  for (const WorldSpawn& s : list)
    if (s.entity == entity) return entity;
  const uint32_t to = list[m.next_spawn[c]++ % list.size()].entity;
  return to;
}

bool RefuseSeat(const uint8_t* base, uint32_t player, uint32_t vehicle) {
  if (!FightOn() || !vehicle) return false;
  std::string name;
  if (!LockedVehicle(base, vehicle, &name)) return false;
  static std::atomic<int> said{0};
  if (said++ < 20) REXLOG_INFO("BF xmas boss: player {:08X} refused the {} (the carriers are locked)", player, name);
  return true;
}

bool BotAim(int team, const float eye[3], float* yaw, float* pitch, bool* fire) {
  if (!FightOn() || (team != 1 && team != 2)) return false;
  std::lock_guard lock(m.mutex);
  // The nearest threat to its own carrier (a projectile or a minion coming), then any in reach, else the tree (its
  // body; not while it changes stage).
  const int own = CarrierOf(team);
  float best = 1e9f, at[3] = {};
  bool have = false;
  // Some bots stay on the tree (by where each stands on its deck, which hardly changes in the fight): only a threat
  // close to them turns them.
  const uint32_t spot = uint32_t(int(std::floor(eye[0] / 5.0f)) * 73856093) ^ uint32_t(int(std::floor(eye[2] / 5.0f)) * 19349663);
  const bool on_tree = m.phase == kFight && m.shift_left <= 0 && Hash01(spot) < tune::kBotsOnTree;
  const float reach = on_tree ? 60.0f : 1e9f;
  for (const Projectile& p : m.st.projectiles) {
    if (p.state != kFlying || p.age < 1.0f) continue;
    float q[3];
    ArcAt(p.from, p.to, p.flight, ApexOf(p.kind), std::min(p.age + 0.25f, p.flight), q);
    const float d = std::hypot(q[0] - eye[0], q[1] - eye[1], q[2] - eye[2]) * (p.target == own ? 0.5f : 1.0f);
    if (d < best && d < 450 && d < reach) best = d, std::copy(q, q + 3, at), have = true;
  }
  for (const Minion& n : m.st.minions) {
    if (n.state != kMinLive || n.age < 0.6f) continue;
    float q[3], f[3];
    MinionAt(n.kind, n.from, n.to, n.seed, n.length, std::min(n.age + 0.2f, n.length), q, f);
    if (n.kind == kGinger) q[1] += 1.2f;
    // (Minions at its own carrier first: a gingerbread man on the deck most of all.)
    const float d = std::hypot(q[0] - eye[0], q[1] - eye[1], q[2] - eye[2]) *
                    (n.target == own ? (n.kind == kGinger ? 0.3f : 0.45f) : 1.0f);
    if (d < best && d < 400 && d < reach) best = d, std::copy(q, q + 3, at), have = true;
  }
  if (!have && m.phase == kFight && m.shift_left <= 0) {
    // A height of the tree's body each bot keeps (from where it stands): a new one each tick never let its aim settle
    // within its tolerance, and it hardly fired (run xb2: the tree lost 6 health to 16 bots in 75 s).
    at[0] = kBossAt[0], at[2] = kBossAt[2];
    at[1] = kSeaLevel + (48.0f + 16.0f * std::sin(eye[0] * 0.37f + eye[2] * 0.21f)) * kBossScale;
    have = true;
  }
  if (!have) {
    *fire = false;
    *yaw = std::atan2(-(kBossAt[0] - eye[0]), kBossAt[2] - eye[2]);
    *pitch = 0.15f;
    return true;
  }
  const float dx = at[0] - eye[0], dy = at[1] - eye[1], dz = at[2] - eye[2];
  *yaw = std::atan2(-dx, dz);
  *pitch = std::atan2(dy, std::sqrt(dx * dx + dz * dz));
  *fire = m.phase == kFight;
  return true;
}

float HoldTickets(uint8_t* base, uint32_t counter, float tickets) {
  // Santa's Air Raid (xmas_coral.cpp) holds them too, while it runs (one hook on the setter: this one).
  if (float held; xmas_coral::HoldTickets(base, counter, tickets, &held)) return held;
  if (float held; xmas_presents::HoldTickets(base, counter, tickets, &held)) return held;  // and Present Run
  const uint8_t p = m.phase.load();
  // (Over: the mode has ended the round, its losing counter set to 0; holding it then raised it back to 1.)
  if (p == kOff || p == kOver || m.allow_end) return tickets;
  if (p == kMatch) {
    if (tickets < 1.0f) m.zero_hit = true;
    return std::max(tickets, 1.0f);
  }
  // Phase 2 on: the tickets stand still (deaths on the carriers cost nothing) until the mode ends the round.
  const uint8_t* q = base + counter + 132;
  const uint32_t bits = uint32_t(q[0]) << 24 | uint32_t(q[1]) << 16 | uint32_t(q[2]) << 8 | q[3];
  float now;
  std::memcpy(&now, &bits, 4);
  return std::isfinite(now) && now >= 1.0f ? now : 1.0f;
}

}  // namespace bf1943::xmas_boss

// The game's ticket setter: held while the mode runs (HoldTickets). Capture the Flag (ctf.cpp, D322): a team's
// tickets are its captures still to concede, so every change but its own and the time limit's is dropped.
REX_HOOK_RAW(sub_82335388) {
  if (REXCVAR_GET(server) && bf1943::ctf::HoldsTicketChange()) return;
  if (REXCVAR_GET(server) && bf::reborn::rush::holds_ticket_change(base, ctx.r3.u32, uint32_t(ctx.lr))) return;  // ours
  if (REXCVAR_GET(server)) ctx.f1.f64 = bf1943::xmas_boss::HoldTickets(base, ctx.r3.u32, float(ctx.f1.f64));
  __imp__sub_82335388(ctx, base);
}

// The server's seating: no boats or planes while the carriers are locked. A bot in the seat a player asks for makes
// way (bots.cpp).
namespace bf1943 {
void SeatOverBot(PPCContext& ctx, uint8_t* base, void (*seat)(PPCContext&, uint8_t*));
}
REX_HOOK_RAW(sub_82398B98) {
  if (REXCVAR_GET(server) && bf1943::xmas_boss::RefuseSeat(base, ctx.r3.u32, ctx.r4.u32)) return;
  if (REXCVAR_GET(server)) return bf1943::SeatOverBot(ctx, base, [](PPCContext& c, uint8_t* b) { __imp__sub_82398B98(c, b); });
  __imp__sub_82398B98(ctx, base);
}
