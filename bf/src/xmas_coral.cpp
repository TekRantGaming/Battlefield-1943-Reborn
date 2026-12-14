// Santa's Air Raid: the Christmas event's second custom mode, on Coral Sea (TekRantGaming's idea, 9 Dec 2026;
// docs/CHRISTMAS-CORAL.md). A 20 minute team points race in the air: gifts hanging under balloons (1 point), seven
// Christmas crackers flying their loops (5), Krampus's coal depots on the islands, three at a time (20), and Santa's
// sleigh crossing the map at 5:00 and 12:30 (50; his sack spills five golden gifts at half his health, 3 each). The
// team with more points when the match's 20 minutes are up wins; equal points are a draw.
//
// Only on the event server's word: gmhost.py (server/xmas_coral.py) writes <user data>/coral_mode.txt ("coral 1") from
// its events.json, and the mode starts with the next Coral Sea round (known by its carriers' spawn points), never by a
// date or in normal play. Its state goes to <user data>/coral_state.bin every 100 ms, which gmhost.py sends to every
// player as comms kind 19. Games without the mode see a normal round of 20 minutes whose winner the server decides.
//
// The game's hooks it uses: the match's time limit (match_rules.cpp: LimitSeconds, TimeUp), the ticket setter
// (xmas_boss.cpp's hook: the tickets stand still while the mode runs, until it ends the round itself: the losing team's
// to 0, or both at once for a draw). Hits are the mode's own (as mode 1's): rays along a pilot's nose and a soldier's
// aim at its gun's pace, and bombs (a pilot's right bumper) falling from the plane with its speed.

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
#include <thread>
#include <vector>

#include "bf1943_pch.h"

#include <rex/cvar.h>
#include <rex/logging.h>

#include "xmas_boss.h"
#include "xmas_coral.h"
#include "xmas_coral_shared.h"

REXCVAR_DECLARE(bool, server);
REXCVAR_DECLARE(std::string, user_data_root);

REX_EXTERN(sub_82335388);  // the game's ticket setter (counter, f1): the round's end at 0 (xmas_boss.cpp's hook)

namespace bf1943::xmas_coral {
namespace {

using Clock = std::chrono::steady_clock;
using xmas_boss::WorldPlayer;
using xmas_boss::RaySphere;

double EnvDouble(const char* name, double fallback) {
  const char* v = std::getenv(name);
  return v && *v ? std::atof(v) : fallback;
}

struct Config {
  bool on = false;
  double minutes = 20.0;      // the match's length
  double santa_scale = 1.0;   // Santa's health times this
  double cracker_scale = 1.0;
  double depot_scale = 1.0;
  int kill_points = kPointsKill;  // an enemy player killed
  bool tie_test = false;      // tests: the points made equal 20 s before the end
};

struct Shooter {
  Clock::time_point next{};
  bool bomb_down = false;
  Clock::time_point bomb_next{};
  float last[3] = {};
  Clock::time_point last_at{};
  float vel[3] = {};
  float miss = 1e9f;  // a bot pilot's bomb sight a moment before
};

struct Bomb {
  double land = 0;  // the mode's clock when it lands
  float at[3] = {};
  int team = 0, site = -1;  // the depot's site (not its place in the list: a wrecked depot is taken out of it 6 s on,
                            // while a bomb falls 4 to 8 s, so an index could land on another depot)
  float damage = 0;
  std::string name;
};

struct BotGoal {
  int kind = -1, index = -1;  // 0 gift, 1 cracker, 2 Santa, 3 golden, 4 depot
  Clock::time_point until{};
};

struct Mode {
  std::recursive_mutex mutex;
  Config cfg;
  Clock::time_point cfg_looked{};
  std::string cfg_text;
  bool round_on = false;
  uint32_t round = ~0u;
  Clock::time_point round_at{}, detect_at{}, last_tick{}, wrote_at{};
  std::atomic<bool> running{false};      // a round of the mode is on (match or over)
  std::atomic<bool> holding{false};      // the tickets stand still
  std::atomic<double> length{0.0};       // the match's seconds while running
  bool allow_end = false, ended = false;
  State st;
  double clock = 0;                      // the match's seconds (the round's, from match_rules)
  double gift_down[kGiftCount] = {};     // when each gift was popped (the clock)
  double santa_hp_logged = 0;
  int santa_runs_done = 0;
  bool snow_said = false, snow_end_said = false, final_said = false;
  uint16_t next_event = 1, next_golden = 1;
  std::map<uint32_t, Shooter> shooters;
  std::vector<Bomb> bombs;
  std::map<uint32_t, BotGoal> goals;
  int scores[3][7] = {};  // per team: gifts, crackers, depots, Santa, golden, bombs landed by a depot, kills
  int last_hitter_team = 0;
  std::string last_hitter;
  bool team1_japan = false;  // team 1's spawn points by the Japanese carriers (the state's flags bit 2)
  std::mt19937 rng{20261225};
  uint32_t not_coral_said = ~0u;  // D427: the round whose "not on Coral Sea" was logged (once a round, not every 2 s)
  bool not_coral = false;          // D427: this round's spawn points were read and are not Coral Sea's: not looked again
} m;

// ---- D427: planes for a full server (TekRantGaming's playtest of 10 Dec 2026: with 62 bots and players, half stood on
// the carriers; run c1 of D427: 16 planes out, all manned, 46 of 62 soldiers on foot all match). Coral Sea's plane
// spawners (four by each team's carriers: SpawnDelay 2 s, 8 at once each) allow 8 of their kind on the whole map
// (MaxVehiclesPerMap 8): eight planes a side. While the mode runs, that number is 32 (four spawners of eight) on the
// server. The spawners' data (VehicleSpawnEntityData, 256 bytes each in the level's memory) found by their fields in a
// row, from KeepAliveRadius: 20, WreckDuration 30, BotBailWhenHealthBelow -1, BotBailOutDelay 0.5, MaxVehicles 8, 125,
// 0, MaxVehiclesPerMap 8 (runs c2, c3: the anti-aircraft guns' have MaxVehicles 1 at the fifth word, the empty
// spawners' MaxVehiclesPerMap 4 at the eighth), with SpawnDelay 2 nine words before the row and TimeUntilAbandoned 10
// seventeen after it. Set at the mode's round start, put back to 8 when its round ends or the next round starts (only
// where the row still stands, with 32: never into memory the level gave up). Classic Coral Sea is never changed.
constexpr uint32_t kPlaneRow[8] = {0x41A00000u, 0x41F00000u, 0xBF800000u, 0x3F000000u, 8u, 0x42FA0000u, 0u, 8u};
constexpr uint32_t kPerMapAt = 28;  // (MaxVehiclesPerMap: the row's eighth word)
constexpr uint32_t kPlanesPerMap = 32;
struct PlaneCap {
  std::mutex mutex;
  std::vector<uint32_t> raised;           // the rows whose MaxVehiclesPerMap is kPlanesPerMap now
  std::atomic<uint32_t> generation{0};    // a scan's results are used only if no round started since
} g_planes;

uint32_t Word(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
void PutWord(uint8_t* base, uint32_t a, uint32_t v) {
  uint8_t* p = base + a;
  p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
}
// A plane spawner's row at `a` with `per_map` as its MaxVehiclesPerMap (and its SpawnDelay and TimeUntilAbandoned).
bool RowAt(const uint8_t* base, uint32_t a, uint32_t per_map) {
  if (a < 64) return false;
  for (uint32_t k = 0; k < 7; ++k)
    if (Word(base, a + 4 * k) != kPlaneRow[k]) return false;
  return Word(base, a + kPerMapAt) == per_map && Word(base, a - 32) == 0x40000000u && Word(base, a + 68) == 0x41200000u;
}

void PlanesBack(uint8_t* base, const char* why) {
  ++g_planes.generation;  // (a scan still running finds its round gone)
  std::lock_guard lock(g_planes.mutex);
  if (g_planes.raised.empty()) return;
  int back = 0;
  for (uint32_t a : g_planes.raised)
    if (RowAt(base, a, kPlanesPerMap)) PutWord(base, a + kPerMapAt, kPlaneRow[7]), ++back;
  REXLOG_INFO("BF xmas coral: the planes back to {} of a kind on the map ({}: {} of {} spawners' data)", kPlaneRow[7], why,
              back, g_planes.raised.size());
  g_planes.raised.clear();
}

void PlanesUp(uint8_t* base) {
  const uint32_t generation = ++g_planes.generation;
  std::thread([base, generation] {
    const auto t0 = Clock::now();
    const std::vector<uint32_t> found = xmas_boss::FindGuestWords(base, kPlaneRow, 8, 64);
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    std::lock_guard lock(g_planes.mutex);
    if (generation != g_planes.generation.load()) return;
    int up = 0;
    for (uint32_t a : found)
      if (RowAt(base, a, kPlaneRow[7])) PutWord(base, a + kPerMapAt, kPlanesPerMap), g_planes.raised.push_back(a), ++up;
    if (up)
      REXLOG_INFO("BF xmas coral: the planes: {} of a kind on the map, not {} ({} spawners' data, found in {:.0f} ms)",
                  kPlanesPerMap, kPlaneRow[7], up, ms);
    else
      REXLOG_WARN("BF xmas coral: the planes' spawners' data not found ({:.0f} ms): 8 of a kind on the map, as the level has it",
                  ms);
  }).detach();
}

const char* Side(int team) { return (team == 1) != m.team1_japan ? "US" : "Japan"; }

float Rand(float a, float b) { return std::uniform_real_distribution<float>(a, b)(m.rng); }
float Dist(const float a[3], const float b[3]) { return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2])); }
float Dist2(const float a[2], float x, float z) { return std::hypot(a[0] - x, a[1] - z); }
float Len(const float v[3]) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

void AddEvent(uint8_t type, int team, int points, const float* pos, const std::string& name = {}) {
  Event e;
  e.id = m.next_event++, e.type = type, e.team = uint8_t(team), e.points = uint8_t(points), e.name = name;
  if (pos) std::copy(pos, pos + 3, e.pos);
  m.st.events.push_back(e);
}

double Scale() { return m.st.length / kMatchSeconds; }

void ReadConfig() {
  const auto now = Clock::now();
  if (now - m.cfg_looked < std::chrono::seconds(2)) return;
  m.cfg_looked = now;
  Config c;
  std::string text;
#if defined(BF_DEV_TOOLS)
  if (const char* v = std::getenv("BF_DEV_CORAL"); v && *v == '1') text = "coral 1\n";
#endif
  const std::filesystem::path dir = REXCVAR_GET(user_data_root);
  if (text.empty() && !dir.empty()) {
    std::ifstream f(dir / "coral_mode.txt");
    if (f) {
      std::stringstream ss;
      ss << f.rdbuf();
      text = ss.str();
    }
  }
  std::istringstream in(text);
  std::string key;
  double value;
  while (in >> key >> value) {
    if (key == "coral") c.on = value >= 1;
    else if (key == "minutes") c.minutes = std::clamp(value, 2.0, 60.0);
    else if (key == "santa_scale") c.santa_scale = std::clamp(value, 0.05, 20.0);
    else if (key == "cracker_scale") c.cracker_scale = std::clamp(value, 0.05, 20.0);
    else if (key == "depot_scale") c.depot_scale = std::clamp(value, 0.05, 20.0);
    else if (key == "kill_points") c.kill_points = int(std::clamp(value, 0.0, 20.0) + 0.5);
  }
#if defined(BF_DEV_TOOLS)
  // Tests: BF_DEV_CORAL_MINUTES=<m> (a shorter match: the schedule scaled), BF_DEV_CORAL_TIE=1 (the points made equal
  // 20 s before the end), BF_DEV_CORAL_SANTA_SCALE.
  if (const double v = EnvDouble("BF_DEV_CORAL_MINUTES", 0.0); v > 0) c.minutes = std::clamp(v, 1.0, 60.0);
  c.santa_scale *= EnvDouble("BF_DEV_CORAL_SANTA_SCALE", 1.0);
  if (const char* v = std::getenv("BF_DEV_CORAL_TIE"); v && *v == '1') c.tie_test = true;
#endif
  if (text != m.cfg_text) {
    REXLOG_INFO("BF xmas coral: the event server's mode is {} ({:.0f} minutes, Santa x{:.2f}, crackers x{:.2f}, depots "
                "x{:.2f}, {} a kill){}",
                c.on ? "on" : "off", c.minutes, c.santa_scale, c.cracker_scale, c.depot_scale, c.kill_points,
                c.on ? ": from the next Coral Sea round" : "");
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
  const std::filesystem::path file = dir / "coral_state.bin", tmp = dir / "coral_state.bin.new";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return;
    f.write(body.data(), std::streamsize(body.size()));
  }
  std::error_code ec;
  std::filesystem::rename(tmp, file, ec);
}

// ---- depots: the next site, fair to both teams: of the sites free, the one that keeps the standing depots' sum of
// (distance from the US carriers - distance from the Japanese ones) nearest 0, one of the best three at random.
float Lean(int site) { return Dist2(kUsBase, kDepotSites[site][0], kDepotSites[site][2]) - Dist2(kJpBase, kDepotSites[site][0], kDepotSites[site][2]); }

int PickSite(int just_gone) {
  std::set<int> taken;
  float sum = 0;
  for (const Depot& d : m.st.depots) {
    if (d.state == kDepotWrecked) continue;
    taken.insert(d.site);
    sum += Lean(d.site);
  }
  std::vector<std::pair<float, int>> c;
  for (int i = 0; i < kSiteCount; ++i)
    if (!taken.count(i) && i != just_gone) c.push_back({std::fabs(sum + Lean(i)), i});
  if (c.empty())
    for (int i = 0; i < kSiteCount; ++i)
      if (!taken.count(i)) c.push_back({std::fabs(sum + Lean(i)), i});
  if (c.empty()) return 0;
  std::sort(c.begin(), c.end());
  const size_t k = std::min<size_t>(c.size(), 3);
  return c[size_t(std::uniform_int_distribution<int>(0, int(k) - 1)(m.rng))].second;
}

float DepotMax() { return float(420.0 * m.cfg.depot_scale); }

void NewDepot(int just_gone, bool at_once) {
  Depot d;
  d.site = uint8_t(PickSite(just_gone));
  d.state = at_once ? kDepotStanding : kDepotComing;
  d.max = DepotMax(), d.hp = d.max, d.t = 0;
  m.st.depots.push_back(d);
  const float* p = kDepotSites[d.site];
  AddEvent(at_once ? kEvDepotUp : kEvDepotNext, 0, 0, p);
  REXLOG_INFO("BF xmas coral: a depot {} at site {} ({:.0f} {:.0f} {:.0f})", at_once ? "stands" : "comes in 10 s",
              int(d.site), p[0], p[1], p[2]);
}

// ---- the round
void RoundStarts(PPCContext& ctx, uint8_t* base) {
  const bool ran = m.round_on;
  m.st = State{};
  // The last round ran the mode: one state saying it is off, at once (the players' games had kept the last round's
  // ending, and the game's ticket bars hidden, for up to 8 s into the next round: the host's 3 s and their own 5).
  if (ran) WriteState(true);
  m.round_on = false, m.ended = false, m.allow_end = false;
  m.running = false, m.holding = false, m.length = 0.0;
  m.shooters.clear(), m.bombs.clear(), m.goals.clear();
  m.santa_runs_done = 0, m.snow_said = m.snow_end_said = m.final_said = false;
  std::fill(std::begin(m.gift_down), std::end(m.gift_down), 0.0);
  for (auto& t : m.scores) std::fill(std::begin(t), std::end(t), 0);
  m.round_at = Clock::now();
  PlanesBack(base, "a new round");  // D427
  if (!m.cfg.on) return;
  // Coral Sea: spawn points by both teams' carriers.
  int us = 0, jp = 0, straight = 0, crossed = 0;
  const std::vector<xmas_boss::WorldSpawn> spawns = xmas_boss::WorldSpawns(ctx, base);
  for (const xmas_boss::WorldSpawn& s : spawns) {
    const bool by_us = Dist2(kUsBase, s.pos[0], s.pos[2]) < 260.0f, by_jp = Dist2(kJpBase, s.pos[0], s.pos[2]) < 260.0f;
    us += by_us, jp += by_jp;
    // Which team is which: team 1 by the US carriers is the usual way round (the game's Pacific levels have it either way).
    if ((s.team == 1 && by_us) || (s.team == 2 && by_jp)) ++straight;
    if ((s.team == 1 && by_jp) || (s.team == 2 && by_us)) ++crossed;
  }
  m.team1_japan = crossed > straight;
  if (!us || !jp) {
    // D427: logged once a round (it was every 2 s of the 40 the round's start is looked at, on every Wake Island
    // round); and once the level's spawn points are there and none is by a carrier, not looked at again.
    if (m.not_coral_said != m.round) {
      m.not_coral_said = m.round;
      REXLOG_INFO("BF xmas coral: round {} is not on Coral Sea ({} spawn points; {} by the US carriers, {} by the Japanese "
                  "ones): not run",
                  m.round, spawns.size(), us, jp);
    }
    m.not_coral = spawns.size() >= 4 && !us && !jp;
    return;
  }
  m.round_on = true;
  PlanesUp(base);  // D427
  m.st.phase = kMatch;
  if (m.team1_japan) m.st.flags |= 2;
  m.st.length = float(m.cfg.minutes * 60.0);
  m.length = m.st.length;
  m.running = true, m.holding = true;
  for (int i = 0; i < kGiftCount; ++i) m.st.SetGift(i, true);
  for (int i = 0; i < kCrackerCount; ++i) m.st.crackers[i] = Cracker{0, 0.0f, 1.0f};
  for (int i = 0; i < kDepotsStanding; ++i) NewDepot(-1, true);
  AddEvent(kEvStart, 0, 0, nullptr);
  REXLOG_INFO("BF xmas coral: round {} on Coral Sea runs Santa's Air Raid: {:.0f} minutes ({} and {} spawn points by "
              "the carriers; team 1 is {}); {} gifts, {} crackers, {} depots",
              m.round, m.st.length / 60.0, us, jp, Side(1), kGiftCount, kCrackerCount, m.st.depots.size());
}

void Score(int team, int kind, int points, const float* at, const std::string& name, uint8_t ev, const char* what) {
  if (team != 1 && team != 2) return;
#if defined(BF_DEV_TOOLS)
  if (m.st.flags & 0x80) {  // the tie test: the points stay equal to the end
    REXLOG_INFO("BF xmas coral: {} ({}) {} (the tie test: not counted)", name, Side(team), what);
    return;
  }
#endif
  m.st.points[team - 1] = uint16_t(std::min<int>(60000, m.st.points[team - 1] + points));
  ++m.scores[team][kind];
  AddEvent(ev, team, points, at, name);
  REXLOG_INFO("BF xmas coral: {} ({}) +{} {}: {} {} - {} {}", name, Side(team), points, what, Side(1),
              m.st.points[0], Side(2), m.st.points[1]);
}

// ---- hits: a ray against every target; the nearest one it passes through takes the damage.
struct Hit {
  int kind = -1, index = -1;
  float t = 1e9f;
};
void Shoot(const float eye[3], const float dir[3], float damage, float spread, int team, const std::string& name) {
  Hit h;
  const double now = m.clock;
  auto test = [&](int kind, int index, const float c[3], float r) {
    const float d = Dist(eye, c);
    if (d > 900.0f) return;
    const float t = RaySphere(eye, dir, c, r + spread * d);
    if (t >= 0 && t < h.t) h.kind = kind, h.index = index, h.t = t;
  };
  for (int i = 0; i < kGiftCount; ++i) {
    if (!m.st.GiftUp(i)) continue;
    float p[3];
    GiftAt(i, now, p);
    p[1] += 2.5f;  // (the present and its balloons)
    test(0, i, p, 4.5f);
  }
  for (int i = 0; i < kCrackerCount; ++i) {
    if (m.st.crackers[i].state != 0) continue;
    float p[3], f[3];
    CrackerAt(i, m.st.crackers[i].t, p, f);
    test(1, i, p, 6.0f);
  }
  const Santa& sa = m.st.santa;
  if (sa.state == kSantaFlying) {
    float p[3], f[3];
    SantaAt(sa.run, sa.t, p, f);
    for (const auto& b : kSantaBalls) {
      const float c[3] = {p[0] + f[0] * b[0], p[1] + f[1] * b[0], p[2] + f[2] * b[0]};
      test(2, 0, c, b[1]);
    }
  }
  for (size_t i = 0; i < m.st.golden.size(); ++i) {
    const Golden& g = m.st.golden[i];
    if (g.state != 0) continue;
    float p[3];
    GoldenAt(g, g.age, p);
    test(3, int(i), p, 4.0f);
  }
  for (size_t i = 0; i < m.st.depots.size(); ++i) {
    const Depot& d = m.st.depots[i];
    if (d.state != kDepotStanding) continue;
    const float c[3] = {kDepotSites[d.site][0], kDepotSites[d.site][1] + 3.0f, kDepotSites[d.site][2]};
    test(4, int(i), c, kDepotRadius);
  }
  if (h.kind < 0) return;
  switch (h.kind) {
    case 0: {
      float p[3];
      GiftAt(h.index, now, p);
      m.st.SetGift(h.index, false);
      m.gift_down[h.index] = now;
      Score(team, 0, kPointsGift, p, name, kEvGift, "a gift");
      break;
    }
    case 1: {
      Cracker& c = m.st.crackers[h.index];
      const float max = float(45.0 * m.cfg.cracker_scale);
      c.hp -= damage / max;
      if (c.hp <= 0) {
        float p[3], f[3];
        CrackerAt(h.index, c.t, p, f);
        c.state = 1, c.t = 0, c.hp = 0;
        Score(team, 1, kPointsCracker, p, name, kEvCracker, "a cracker");
      }
      break;
    }
    case 2: {
      Santa& s = m.st.santa;
      s.hp = std::max(0.0f, s.hp - damage);
      m.last_hitter_team = team, m.last_hitter = name;
      break;
    }
    case 3: {
      Golden& g = m.st.golden[size_t(h.index)];
      float p[3];
      GoldenAt(g, g.age, p);
      g.state = 1;
      Score(team, 4, kPointsGolden, p, name, kEvGolden, "a golden gift");
      break;
    }
    case 4: {
      Depot& d = m.st.depots[size_t(h.index)];
      d.hp = std::max(0.0f, d.hp - damage);
      if (d.hp <= 0) {
        d.state = kDepotWrecked, d.t = 0;
        Score(team, 2, kPointsDepot, kDepotSites[d.site], name, kEvDepot, "a depot");
        NewDepot(d.site, false);
      }
      break;
    }
    default:
      break;
  }
}

// A bomb from a plane at `p` moving at `v`: where it lands at each standing depot's height (a fall with the plane's
// speed, no drag), the nearest within 24 m of a depot hit by it then (its damage by that distance).
// How near a bomb dropped now would land to the nearest standing depot (m; 1e9 none): a bot pilot's bomb sight.
float BombMiss(const float p[3], const float v[3]) {
  float best = 1e9f;
  for (const Depot& d : m.st.depots) {
    if (d.state != kDepotStanding) continue;
    const float* s = kDepotSites[d.site];
    const float drop = p[1] - (s[1] + 1.0f);
    if (drop <= 0) continue;
    const float t = (v[1] + std::sqrt(v[1] * v[1] + 2.0f * 9.81f * drop)) / 9.81f;
    best = std::min(best, std::hypot(p[0] + v[0] * t - s[0], p[2] + v[2] * t - s[2]));
  }
  return best;
}

void DropBomb(const float p[3], const float v[3], int team, const std::string& name) {
  float best = 1e9f;
  Bomb b;
  for (size_t i = 0; i < m.st.depots.size(); ++i) {
    const Depot& d = m.st.depots[i];
    if (d.state != kDepotStanding) continue;
    const float* s = kDepotSites[d.site];
    const float drop = p[1] - (s[1] + 1.0f);
    if (drop <= 0) continue;
    const float t = (v[1] + std::sqrt(v[1] * v[1] + 2.0f * 9.81f * drop)) / 9.81f;
    const float at[3] = {p[0] + v[0] * t, s[1] + 1.0f, p[2] + v[2] * t};
    const float off = std::hypot(at[0] - s[0], at[2] - s[2]);
    if (off < best) {
      best = off;
      b.land = m.clock + t, b.site = int(d.site), b.team = team, b.name = name;
      std::copy(at, at + 3, b.at);
      const float u = std::clamp(1.0f - off / 24.0f, 0.0f, 1.0f);
      b.damage = 160.0f * u * std::sqrt(u);
    }
  }
  REXLOG_INFO("BF xmas coral: {} drops a bomb at {:.0f} {:.0f} {:.0f} ({:.0f} m/s){}", name, p[0], p[1], p[2],
              std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]),
              best < 24.0f ? fmt::format(": lands {:.0f} m from a depot in {:.1f} s", best, b.land - m.clock) : "");
  if (best < 24.0f) m.bombs.push_back(b);
}

void Shooting(const std::vector<WorldPlayer>& players) {
  const auto now = Clock::now();
  std::set<uint32_t> seen;
  for (const WorldPlayer& p : players) {
    if (!p.soldier) continue;
    seen.insert(p.player);
    Shooter& s = m.shooters[p.player];
    // The plane's speed, from its last places (a bomb falls with it).
    if (s.last_at != Clock::time_point{}) {
      const double dt = std::chrono::duration<double>(now - s.last_at).count();
      if (dt >= 0.05) {
        for (int i = 0; i < 3; ++i) s.vel[i] = float((p.pos[i] - s.last[i]) / dt);
        std::copy(p.pos, p.pos + 3, s.last), s.last_at = now;
      }
    } else {
      std::copy(p.pos, p.pos + 3, s.last), s.last_at = now;
    }
    if (p.pilot && p.bomb && !s.bomb_down && now >= s.bomb_next) {
      s.bomb_next = now + std::chrono::milliseconds(1200);
      DropBomb(p.pos, s.vel, p.team, p.name);
    }
    s.bomb_down = p.bomb;
    // Bot pilots have no bomb button of their own (their controls stop at the guns): theirs drops at the nearest its
    // sum gets to a standing depot (the miss growing again) when that is within 14 m, at most every 2.5 s.
    if (p.pilot && p.bot && Len(s.vel) > 20.0f) {
      const float miss = BombMiss(p.pos, s.vel);
      if (now >= s.bomb_next && s.miss < 14.0f && (miss >= s.miss || s.miss < 4.0f)) {
        s.bomb_next = now + std::chrono::milliseconds(2500);
        DropBomb(p.pos, s.vel, p.team, p.name);
      }
      s.miss = miss;
    }
    if (!p.firing || !p.aim || now < s.next) continue;
    const bool gun = !p.vehicle.empty();
    s.next = now + std::chrono::milliseconds(gun ? 80 : 110);
    if (p.bot && Rand(0, 1) > 0.6f) continue;
    float eye[3], dir[3];
    const float cp = std::cos(p.pitch);
    dir[0] = -std::sin(p.yaw) * cp, dir[1] = std::sin(p.pitch), dir[2] = std::cos(p.yaw) * cp;
    if (p.pilot) {
      std::copy(p.fwd, p.fwd + 3, dir);
      for (int i = 0; i < 3; ++i) eye[i] = p.pos[i] + dir[i] * 5.0f;
    } else {
      eye[0] = p.pos[0], eye[1] = p.pos[1] + (gun ? 2.0f : 1.6f), eye[2] = p.pos[2];
    }
    // Bots' shots spread with the distance (their aim is only within a few degrees); the players' own as they aim.
    Shoot(eye, dir, gun ? 3.0f : 1.0f, p.bot ? 0.025f : 0.004f, p.team, p.name);
  }
  for (auto it = m.shooters.begin(); it != m.shooters.end();) it = seen.count(it->first) ? std::next(it) : m.shooters.erase(it);
}

// Santa's health: 450 and 50 a player, at least 8 players' worth, a bot an eighth of a player (polish pass, 13 Dec
// 2026). Before, bots counted whole: on a full server of 62 bots he had 3550 and they took 207 and 642 off it in his
// two runs (run c1), so he always got away; a server of humans keeps its health as it was (16 humans: 1250).
void SantaTick(double dt, int humans, int bots) {
  const double people = humans + bots / 8.0;
  Santa& s = m.st.santa;
  const double k = Scale();
  if (s.state == kSantaNone && m.santa_runs_done < 2) {
    const double at = kSantaRuns[m.santa_runs_done] * k;
    if (m.clock >= at - kSantaWarn) {
      s = Santa{};
      s.state = kSantaComing, s.run = uint8_t(m.santa_runs_done), s.t = float(m.clock - at);
      s.max = float(m.cfg.santa_scale * (450.0 + 50.0 * std::max(people, 8.0)));
      s.hp = s.max;
      float p[3], f[3];
      SantaAt(s.run, 0.0, p, f);
      std::copy(p, p + 3, s.pos);
      AddEvent(kEvSantaComing, 0, 0, p);
      REXLOG_INFO("BF xmas coral: Santa is coming (run {}, {:.0f} health for {} players and {} bots)", s.run + 1, s.max,
                  humans, bots);
    }
  }
  switch (s.state) {
    case kSantaComing:
      s.t += float(dt);
      if (s.t >= 0) {
        s.state = kSantaFlying, s.t = 0;
        AddEvent(kEvSantaSpotted, 0, 0, s.pos);
        REXLOG_INFO("BF xmas coral: Santa spotted: run {} begins", s.run + 1);
      }
      break;
    case kSantaFlying: {
      s.t += float(dt);
      float f[3];
      SantaAt(s.run, s.t, s.pos, f);
      // A "ho ho ho" now and then (the players hear it from where he is).
      if (std::fmod(s.t + float(dt), 14.0f) < float(dt)) AddEvent(kEvHoHo, 0, 0, s.pos);
      if (!s.sack && s.hp < s.max * 0.5f) {
        s.sack = 1;
        for (int i = 0; i < kGoldenCount; ++i) {
          Golden g;
          g.id = m.next_golden++;
          g.from[0] = s.pos[0] + Rand(-14, 14), g.from[1] = s.pos[1] - 2.0f - float(i) * 3.0f, g.from[2] = s.pos[2] + Rand(-14, 14);
          m.st.golden.push_back(g);
        }
        AddEvent(kEvSack, 0, 0, s.pos);
        REXLOG_INFO("BF xmas coral: Santa's sack spills {} golden gifts ({:.0f} of {:.0f} health)", kGoldenCount, s.hp, s.max);
      }
      if (s.hp <= 0) {
        s.state = kSantaDown, s.t = 0;
        Score(m.last_hitter_team, 3, kPointsSanta, s.pos, m.last_hitter, kEvSanta, "Santa shot down");
        ++m.santa_runs_done;
      } else if (s.t >= kSantaSeconds) {
        s.state = kSantaAway, s.t = 0;
        AddEvent(kEvSantaAway, 0, 0, s.pos);
        REXLOG_INFO("BF xmas coral: Santa got away ({:.0f} of {:.0f} health left)", s.hp, s.max);
        ++m.santa_runs_done;
      }
      break;
    }
    case kSantaDown:
    case kSantaAway:
      s.t += float(dt);
      if (s.t > 10.0f) s = Santa{};
      break;
    default:
      break;
  }
  for (Golden& g : m.st.golden) g.age += float(dt);
  m.st.golden.erase(std::remove_if(m.st.golden.begin(), m.st.golden.end(),
                                   [](const Golden& g) {
                                     float p[3];
                                     GoldenAt(g, g.age, p);
                                     return g.state != 0 || p[1] < kSea + 3.0f || g.age > 60.0f;
                                   }),
                    m.st.golden.end());
}

void EndRound(PPCContext& ctx, uint8_t* base) {
  if (m.ended) return;
  State& s = m.st;
  s.result = s.points[0] > s.points[1] ? kResultTeam1 : s.points[1] > s.points[0] ? kResultTeam2 : kResultDraw;
  AddEvent(kEvEnd, s.result == kResultDraw ? 0 : s.result, 0, nullptr);
  REXLOG_INFO("BF xmas coral: time is up: {} {} - {} {}: {} (team 1 then team 2: gifts {}/{}, crackers {}/{}, depots {}/{}, "
              "Santa {}/{}, golden gifts {}/{}, kills {}/{})",
              Side(1), s.points[0], Side(2), s.points[1],
              s.result == kResultDraw ? "a draw" : s.result == kResultTeam1 ? (m.team1_japan ? "Japan wins" : "the US wins")
                                                                            : (m.team1_japan ? "the US wins" : "Japan wins"),
              m.scores[1][0],
              m.scores[2][0], m.scores[1][1], m.scores[2][1], m.scores[1][2], m.scores[2][2], m.scores[1][3],
              m.scores[2][3], m.scores[1][4], m.scores[2][4], m.scores[1][6], m.scores[2][6]);
  const std::vector<xmas_boss::Counter> counters = xmas_boss::RoundCounters(base);
  m.allow_end = true;
  // The loser's tickets to 0 (the game's own end of round); on a draw both in the same tick (the game still names
  // one; the players' games show the draw ribbon over its screen, as mode 1's saved ending).
  for (const xmas_boss::Counter& c : counters) {
    if ((c.team != 1 && c.team != 2) || c.out) continue;
    const bool lose = s.result == kResultDraw || (s.result == kResultTeam1 && c.team == 2) || (s.result == kResultTeam2 && c.team == 1);
    if (!lose) continue;
    PPCContext call = ctx;
    call.r3.u64 = c.counter;
    call.f1.f64 = 0.0;
    sub_82335388(call, base);
  }
  m.allow_end = false;
  m.ended = true;
  s.phase = kOver;
  m.holding = false;
  WriteState(true);
  PlanesBack(base, "the mode's round is over");  // D427
}

void Tick(PPCContext& ctx, uint8_t* base) {
  ReadConfig();
  const uint32_t round = xmas_boss::RoundNumber();
  const auto t0 = Clock::now();
  if (round != m.round) {
    m.round = round;
    m.detect_at = t0;
    m.not_coral = false;
    RoundStarts(ctx, base);
  } else if (!m.round_on && !m.not_coral && m.cfg.on && t0 - m.round_at < std::chrono::seconds(40) && t0 - m.detect_at > std::chrono::seconds(2)) {
    m.detect_at = t0;
    const auto at = m.round_at;
    RoundStarts(ctx, base);
    m.round_at = at;
  }
  if (!m.round_on) return;
  const auto now = Clock::now();
  double dt = m.last_tick == Clock::time_point{} ? 0.0 : std::chrono::duration<double>(now - m.last_tick).count();
  m.last_tick = now;
  dt = std::clamp(dt, 0.0, 0.25);
  State& s = m.st;
  for (Event& e : s.events) e.age += float(dt);
  s.events.erase(std::remove_if(s.events.begin(), s.events.end(), [](const Event& e) { return e.age > 1.5f; }), s.events.end());
  if (s.phase != kMatch) {
    WriteState(false);
    return;
  }
  const double elapsed = RoundElapsed();
  if (elapsed >= 0) m.clock = elapsed;
  s.clock = float(m.clock);
  const std::vector<WorldPlayer> players = xmas_boss::WorldPlayers(ctx, base);
  {  // D427: every 30 s, the planes out and manned and the soldiers on foot (with the plane cap raised: PlanesUp).
    static Clock::time_point said{};
    if (now - said >= std::chrono::seconds(30)) {
      said = now;
      int planes = 0, manned = 0, on_foot = 0, alive = 0;
      for (const xmas_boss::WorldVehicle& v : xmas_boss::WorldVehicles(ctx, base))
        if (v.plane) ++planes, manned += v.occupied;
      for (const WorldPlayer& p : players)
        if (p.soldier) ++alive, on_foot += p.vehicle.empty();
      REXLOG_INFO("BF xmas coral: at {:.0f} s: {} planes out, {} manned; {} soldiers alive, {} on foot", m.clock, planes,
                  manned, alive, on_foot);
    }
  }
  // Gifts back 10 s after they popped.
  for (int i = 0; i < kGiftCount; ++i)
    if (!s.GiftUp(i) && m.clock - m.gift_down[i] >= kRespawn) s.SetGift(i, true);
  // Crackers: on their loops; 10 s after one is destroyed a new one at its loop's start.
  for (Cracker& c : s.crackers) {
    c.t += float(dt);
    if (c.state == 1 && c.t >= kRespawn) c = Cracker{0, 0.0f, 1.0f};
  }
  // Depots: the next one rises 10 s after it was told; a wreck goes after 6 s.
  for (Depot& d : s.depots) {
    d.t += float(dt);
    if (d.state == kDepotComing && d.t >= kRespawn) {
      d.state = kDepotStanding, d.t = 0;
      AddEvent(kEvDepotUp, 0, 0, kDepotSites[d.site]);
    }
  }
  s.depots.erase(std::remove_if(s.depots.begin(), s.depots.end(), [](const Depot& d) { return d.state == kDepotWrecked && d.t > 6.0f; }),
                 s.depots.end());
  // Bombs landing.
  for (Bomb& b : m.bombs) {
    if (m.clock < b.land) continue;
    b.land = 1e18;
    const auto it = std::find_if(s.depots.begin(), s.depots.end(),
                                 [&b](const Depot& d) { return d.state == kDepotStanding && int(d.site) == b.site; });
    if (it == s.depots.end()) continue;
    Depot& d = *it;
    AddEvent(kEvBomb, b.team, 0, b.at);
    ++m.scores[b.team == 2 ? 2 : 1][5];
    d.hp = std::max(0.0f, d.hp - b.damage);
    REXLOG_INFO("BF xmas coral: {}'s bomb lands by the depot at site {}: {:.0f} damage, {:.0f} left", b.name, int(d.site),
                b.damage, d.hp);
    if (d.hp <= 0) {
      d.state = kDepotWrecked, d.t = 0;
      Score(b.team, 2, kPointsDepot, kDepotSites[d.site], b.name, kEvDepot, "a depot (bombed)");
      NewDepot(d.site, false);
    }
  }
  m.bombs.erase(std::remove_if(m.bombs.begin(), m.bombs.end(), [](const Bomb& b) { return b.land > 1e17; }), m.bombs.end());
  int bots = 0;
  for (const auto& p : players) bots += p.bot;
  SantaTick(dt, int(players.size()) - bots, bots);
  Shooting(players);
  // The schedule's moments.
  const double k = Scale();
  if (!m.snow_said && m.clock >= kSnowFrom * k) {
    m.snow_said = true, AddEvent(kEvSnow, 0, 0, nullptr);
    REXLOG_INFO("BF xmas coral: the snow begins ({:.0f} s)", m.clock);
  }
  if (!m.snow_end_said && m.clock >= kSnowTo * k) {
    m.snow_end_said = true, AddEvent(kEvSnowEnd, 0, 0, nullptr);
    REXLOG_INFO("BF xmas coral: the snow stops ({:.0f} s)", m.clock);
  }
  if (!m.final_said && m.clock >= s.length - kFinalMinute) {
    m.final_said = true, s.flags |= 1;
    AddEvent(kEvFinalMinute, 0, 0, nullptr);
    REXLOG_INFO("BF xmas coral: the final minute: {} {} - {} {}", Side(1), s.points[0], Side(2), s.points[1]);
  }
#if defined(BF_DEV_TOOLS)
  if (m.cfg.tie_test && !(s.flags & 0x80) && m.clock >= s.length - 20.0) {
    s.flags |= 0x80;  // (said: the test's own bit)
    s.points[0] = s.points[1] = std::max(s.points[0], s.points[1]);
    REXLOG_INFO("BF xmas coral: the tie test: both teams at {} points", s.points[0]);
  }
#endif
  // (The end: match_rules.cpp's time limit calls TimeUp; a fallback here a second after, should it not.)
  if (m.clock >= s.length + 1.0) EndRound(ctx, base);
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
  if (m.round_on && m.st.phase == kMatch) {
    REXLOG_INFO("BF xmas coral: the round is over ({} {} - {} {})", Side(1), m.st.points[0], Side(2), m.st.points[1]);
    m.st.phase = kOver;
  }
  m.holding = false;
  if (m.round_on) WriteState(true);
}

double LimitSeconds() { return m.running.load() ? m.length.load() : 0.0; }

bool TimeUp(PPCContext& ctx, uint8_t* base) {
  if (!m.running.load()) return false;
  std::lock_guard lock(m.mutex);
  if (m.st.phase == kMatch) {
    m.clock = std::max(m.clock, double(m.st.length));
    m.st.clock = float(m.clock);
    EndRound(ctx, base);
  }
  return true;
}

bool HoldTickets(uint8_t* base, uint32_t counter, float tickets, float* out) {
  if (!m.holding.load() || m.allow_end) return false;
  // The tickets stand where they are (a plane lost costs nothing: points decide).
  const uint8_t* q = base + counter + 132;
  const uint32_t bits = uint32_t(q[0]) << 24 | uint32_t(q[1]) << 16 | uint32_t(q[2]) << 8 | q[3];
  float now;
  std::memcpy(&now, &bits, 4);
  *out = std::isfinite(now) && now >= 1.0f ? now : std::max(tickets, 1.0f);
  return true;
}

// (Before the polish pass only the switch: switched off mid-raid, every bot left the match at once.)
bool BotsFly() { return m.cfg.on || m.running.load(); }
bool RaidOn() { return m.running.load(); }

void NoteKill(int killer_team, const std::string& killer, int victim_team, const float* where) {
  if (killer_team != 1 && killer_team != 2) return;
  if (victim_team != 1 && victim_team != 2) return;
  if (killer_team == victim_team || killer.empty()) return;
  std::lock_guard lock(m.mutex);
  if (!m.round_on || m.st.phase != kMatch || m.cfg.kill_points <= 0) return;
  Score(killer_team, 6, m.cfg.kill_points, where, killer, kEvKill, "a kill");
}

bool PlaneTarget(uint32_t player, int team, const float at[3], float target[3]) {
  (void)team;
  std::lock_guard lock(m.mutex);
  if (m.st.phase != kMatch) return false;
  const auto now = Clock::now();
  BotGoal& g = m.goals[player];
  const double t = m.clock;
  // Where each kind of target is a moment from now (a lead of about 1.2 s for the moving ones), and whether it is up.
  auto where = [&](int kind, int index, float out[3]) -> bool {
    switch (kind) {
      case 0:
        if (index < 0 || index >= kGiftCount || !m.st.GiftUp(index)) return false;
        GiftAt(index, t, out), out[1] += 2.5f;
        return true;
      case 1: {
        if (index < 0 || index >= kCrackerCount || m.st.crackers[index].state != 0) return false;
        float f[3];
        CrackerAt(index, m.st.crackers[index].t + 1.2, out, f);
        return true;
      }
      case 2: {
        if (m.st.santa.state != kSantaFlying) return false;
        float f[3];
        SantaAt(m.st.santa.run, m.st.santa.t + 1.2, out, f);
        return true;
      }
      case 3:
        if (index < 0 || size_t(index) >= m.st.golden.size() || m.st.golden[size_t(index)].state != 0) return false;
        GoldenAt(m.st.golden[size_t(index)], m.st.golden[size_t(index)].age + 1.0f, out);
        return true;
      case 4: {
        if (index < 0 || size_t(index) >= m.st.depots.size() || m.st.depots[size_t(index)].state != kDepotStanding) return false;
        const float* p = kDepotSites[m.st.depots[size_t(index)].site];
        out[0] = p[0], out[1] = p[1] + 3.0f, out[2] = p[2];
        return true;
      }
      default:
        return false;
    }
  };
  if (now >= g.until || !where(g.kind, g.index, target)) {
    // A new goal: the nearest, Santa counting as if three times nearer, crackers and golden gifts twice, a depot
    // a little nearer than a gift (it is worth more and does not move).
    float best = 1e9f;
    g.kind = -1;
    auto offer = [&](int kind, int index, float weight) {
      float p[3];
      if (!where(kind, index, p)) return;
      const float d = Dist(at, p) * weight * Rand(0.85f, 1.15f);
      if (d < best) best = d, g.kind = kind, g.index = index;
    };
    for (int i = 0; i < kGiftCount; ++i) offer(0, i, 1.0f);
    for (int i = 0; i < kCrackerCount; ++i) offer(1, i, 0.5f);
    offer(2, 0, 0.33f);
    for (size_t i = 0; i < m.st.golden.size(); ++i) offer(3, int(i), 0.5f);
    for (size_t i = 0; i < m.st.depots.size(); ++i) offer(4, int(i), 0.8f);
    g.until = now + std::chrono::seconds(12);
    if (g.kind < 0 || !where(g.kind, g.index, target)) return false;
  }
  return true;
}

}  // namespace bf1943::xmas_coral
