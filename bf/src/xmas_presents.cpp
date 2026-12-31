// Present Run: the Christmas event's third custom mode, on Iwo Jima (TekRantGaming's idea and rulings, 13 Dec 2026;
// docs/CHRISTMAS-PRESENTS.md). Every flag is a Christmas tree. Presents lie all over the island; a player picks one up
// by running over it and carries it to a tree: +1 for their team. Only a tree its team holds takes it (or the team's
// own home tree at its base), so taking flags still counts. A carrier killed drops its present where it fell: anybody
// may take it in the next 30 s (a steal, or a recovery), and the killer's team scores +1 (the intercept). Santa's sleigh
// drops a golden present (5) at 7:00 and 14:00; one present in ten is Krampus's coal; the final 2 minutes count double.
// The team with more presents delivered when the 15 minutes are up wins (20 until 14 Dec 2026); equal points are a draw.
//
// Only on the event server's word: gmhost.py (server/xmas_presents.py) writes <user data>/presents_mode.txt
// ("presents 1") from its events.json, and the mode starts with the next Iwo Jima round (known by its flags' names),
// never by a date or in normal play. Its state goes to <user data>/presents_state.bin every 100 ms, which gmhost.py
// sends to every player as comms kind 20. Games without the mode see a normal round of 20 minutes whose winner the
// server decides.
//
// The game's hooks it uses (as Santa's Air Raid's): the match's time limit (match_rules.cpp: LimitSeconds, TimeUp), the
// ticket setter (xmas_boss.cpp's hook: the tickets stand still while the mode runs, until it ends the round itself),
// the game's kills (server_stats.cpp: NoteKill). Vehicles have no rules of their own (TekRantGaming's ruling): a player
// in one picks up, carries and delivers by where the player is, as on foot.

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

#include "xmas_boss.h"
#include "xmas_coral.h"  // RoundElapsed (match_rules.cpp)
#include "xmas_presents.h"
#include "xmas_presents_shared.h"
#include <bf/reborn/christmas_host.h>  // ours: the Christmas event in a match of this PC
#include <bf/reborn/tick_files.h>  // ours: the small files, off the server's tick

REXCVAR_DECLARE(bool, server);
REXCVAR_DECLARE(std::string, user_data_root);

REX_EXTERN(sub_82335388);  // the game's ticket setter (counter, f1): the round's end at 0 (xmas_boss.cpp's hook)

namespace bf1943::xmas_presents {
namespace {

using Clock = std::chrono::steady_clock;
using xmas_boss::WorldPlayer;

double EnvDouble(const char* name, double fallback) {
  const char* v = std::getenv(name);
  return v && *v ? std::atof(v) : fallback;
}

struct Config {
  bool on = false;
  double minutes = 15.0;  // TekRantGaming, 14 Dec 2026: "The game is supposed to end after 15 minutes" (was 20)
  int presents = kPresentsOut;
  int carry_max = kCarryMax;
  int kill_points = kPointsKill;
  int intercept_points = kPointsIntercept;
  int golden_points = kPointsGolden;
  int coal_every = kCoalEvery;  // 0: no coal
  bool neutral_trees = true;    // a tree nobody holds takes either team's presents (polish pass, 13 Dec 2026)
  bool tie_test = false;
  bool all_sites = false;  // (tests: BF_DEV_PRESENTS_ALLSITES)
  int pile_test = 0;       // (tests: BF_DEV_PRESENTS_PILE)
};

// A present on the island (the state's Present) and what only the server knows of it.
struct Gift {
  Present p;
  bool coal = false;
  int site = -1;
  int by_team = 0;  // dropped: the carrier's team (a steal or a recovery)
  bool grounded = false;  // its height put on the level's real ground (Ground below)
};

struct Carry {
  uint32_t soldier = 0;
  int team = 0, count = 0, golden = 0;
  std::string name;
  std::string vehicle;  // the one it rides ("" on foot): logged as it boards and leaves (no rules: it keeps the present)
  float pos[3] = {}, vel[2] = {}, yaw = 0;
  Clock::time_point at{};
};

struct Seen {  // every player's last soldier and place (a carrier's drop when it is gone)
  uint32_t soldier = 0;
  int team = 0;
  float pos[3] = {};
  Clock::time_point at{};
  // The soldier the game just named killed, and when: still listed for a few frames after its death, it picks nothing
  // up (run p4: a killed carrier "recovered" its own present in the same tick and dropped it again).
  uint32_t dead = 0;
  Clock::time_point dead_at{};
};

struct BotPlan {
  int kind = 0;  // 0 none (flags), 1 a present, 2 a tree, 3 a carrier
  uint16_t present = 0;
  uint32_t carrier = 0;
  Clock::time_point until{};
};

struct Mode {
  std::recursive_mutex mutex;
  Config cfg;
  Clock::time_point cfg_looked{};
  std::string cfg_text;
  bool round_on = false;
  uint32_t round = ~0u;
  Clock::time_point round_at{}, detect_at{}, last_tick{}, wrote_at{}, flags_at{};
  std::atomic<bool> running{false};
  std::atomic<bool> holding{false};
  std::atomic<double> length{0.0};
  bool allow_end = false, ended = false, not_iwo = false;
  uint32_t not_iwo_said = ~0u;
  State st;
  double clock = 0;
  std::vector<Gift> gifts;
  std::vector<double> respawn_at;  // the clock when each present taken comes back
  std::vector<std::string> tree_names;  // (the flags' names, the trees' order)
  std::map<uint32_t, Carry> carriers;   // by the game's player object
  std::map<uint32_t, Seen> seen;
  std::map<uint32_t, BotPlan> plans;
  uint16_t next_event = 1, next_present = 1;
  int sleighs_done = 0;
  bool double_said = false;
  int scores[3][7] = {};  // per team: delivered, golden delivered, intercepts, steals, recoveries, coal, kills
  bool team1_japan = false;
  std::mt19937 rng{20261213};
  // The level's ground under each site (NaN: not found yet) and whether each tree's ground is known (Ground below).
  float site_y[kSiteCount] = {};
  bool site_known[kSiteCount] = {};
  bool site_bad[kSiteCount] = {};  // an object stands there (Ground): not used
  std::vector<bool> tree_grounded;
} m;

const char* Side(int team) { return (team == 1) != m.team1_japan ? "US" : "Japan"; }
float Rand(float a, float b) { return std::uniform_real_distribution<float>(a, b)(m.rng); }
int RandInt(int n) { return n <= 1 ? 0 : std::uniform_int_distribution<int>(0, n - 1)(m.rng); }
float Dist(const float a[3], const float b[3]) {
  return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
}

void AddEvent(uint8_t type, int team, int points, const float* pos, const std::string& name = {}) {
  Event e;
  e.id = m.next_event++, e.type = type, e.team = uint8_t(team), e.points = uint8_t(std::clamp(points, 0, 255)), e.name = name;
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
  if (const char* v = std::getenv("BF_DEV_PRESENTS"); v && *v == '1') text = "presents 1\n";
#endif
  const std::filesystem::path dir = REXCVAR_GET(user_data_root);
  if (text.empty() && !dir.empty()) text = bf::reborn::tick_files::read(dir / "presents_mode.txt");
  std::istringstream in(text);
  std::string key;
  double value;
  while (in >> key >> value) {
    if (key == "presents") c.on = value >= 1;
    else if (key == "minutes") c.minutes = std::clamp(value, 2.0, 60.0);
    else if (key == "count") c.presents = int(std::clamp(value, 4.0, 60.0));
    else if (key == "carry_max") c.carry_max = int(std::clamp(value, 1.0, 3.0));
    else if (key == "kill_points") c.kill_points = int(std::clamp(value, 0.0, 20.0) + 0.5);
    else if (key == "intercept_points") c.intercept_points = int(std::clamp(value, 0.0, 20.0) + 0.5);
    else if (key == "golden_points") c.golden_points = int(std::clamp(value, 1.0, 50.0) + 0.5);
    else if (key == "coal_every") c.coal_every = int(std::clamp(value, 0.0, 100.0) + 0.5);
    else if (key == "neutral_trees") c.neutral_trees = value >= 0.5;
  }
#if defined(BF_DEV_TOOLS)
  // Tests: BF_DEV_PRESENTS_MINUTES=<m> (a shorter match: the sleigh's times scaled), BF_DEV_PRESENTS_TIE=1 (the points
  // made equal 20 s before the end), BF_DEV_PRESENTS_COAL=<n> (one in n is coal).
  if (const double v = EnvDouble("BF_DEV_PRESENTS_MINUTES", 0.0); v > 0) c.minutes = std::clamp(v, 1.0, 60.0);
  if (const char* v = std::getenv("BF_DEV_PRESENTS_TIE"); v && *v == '1') c.tie_test = true;
  if (const double v = EnvDouble("BF_DEV_PRESENTS_COAL", -1.0); v >= 0) c.coal_every = int(v);
  // The ground checks (polish pass, 14 Dec 2026): BF_DEV_PRESENTS_ALLSITES=1, a present at every site, none of them
  // taken up (a dropped one still is) and no coal; BF_DEV_PRESENTS_PILE=<n>, every tree's pile n from the start.
  if (const char* v = std::getenv("BF_DEV_PRESENTS_ALLSITES"); v && *v == '1')
    c.all_sites = true, c.presents = kSiteCount, c.coal_every = 0;
  if (const double v = EnvDouble("BF_DEV_PRESENTS_PILE", 0.0); v > 0) c.pile_test = int(std::clamp(v, 0.0, 30.0));
#endif
  if (text != m.cfg_text) {
    REXLOG_INFO("BF xmas presents: the event server's mode is {} ({:.0f} minutes, {} presents, carry {}, {} an intercept, {} "
                "a kill, golden {}, coal one in {}, {}){}",
                c.on ? "on" : "off", c.minutes, c.presents, c.carry_max, c.intercept_points, c.kill_points, c.golden_points,
                c.coal_every, c.neutral_trees ? "trees nobody holds take presents" : "only held trees take presents", c.on ? ": from the next Iwo Jima round" : "");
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
  // The state's presents and carriers from the server's own lists.
  m.st.presents.clear();
  for (const Gift& g : m.gifts) m.st.presents.push_back(g.p);
  m.st.carriers.clear();
  for (const auto& [player, c] : m.carriers) {
    Carrier k;
    std::copy(c.pos, c.pos + 3, k.pos), k.vel[0] = c.vel[0], k.vel[1] = c.vel[1], k.yaw = c.yaw;
    k.team = uint8_t(c.team), k.count = uint8_t(c.count), k.golden = uint8_t(c.golden), k.name = c.name;
    m.st.carriers.push_back(k);
  }
  const std::string body = Encode(m.st);
  // Ours: the host is in this program when the match is of this PC, and needs no file.
  if (!bf::reborn::christmas_host::state(bf::reborn::christmas_host::kPresents, body))
    bf::reborn::tick_files::write_bytes(dir / "presents_state.bin", body);
}

// ---- the trees (the level's flags; a fixed one is a team's home tree)
bool IsIwo(const std::vector<xmas_boss::WorldFlag>& flags) {
  int iwo = 0;
  for (const auto& f : flags) iwo += f.name.find("_IWO_") != std::string::npos;
  return iwo >= 3;
}

// A base's team by its name when its holder is not read (ALLIED: the US; AXIS: Japan).
int HomeTeam(const xmas_boss::WorldFlag& f) {
  if (f.takeable) return 0;
  if (f.owner) return f.owner;
  if (f.name.find("ALLIED") != std::string::npos) return m.team1_japan ? 2 : 1;
  if (f.name.find("AXIS") != std::string::npos) return m.team1_japan ? 1 : 2;
  return 0;
}

void ReadTrees(uint8_t* base, bool first) {
  std::vector<xmas_boss::WorldFlag> flags;
  if (!xmas_boss::WorldFlags(base, flags)) return;
  if (first) {
    m.st.trees.clear(), m.tree_names.clear();
    for (const auto& f : flags) {
      Tree t;
      std::copy(f.pos, f.pos + 3, t.pos);
      t.owner = uint8_t(f.owner);
      t.home = uint8_t(HomeTeam(f));
      m.st.trees.push_back(t), m.tree_names.push_back(f.name);
    }
    return;
  }
  for (const auto& f : flags)
    for (size_t i = 0; i < m.tree_names.size(); ++i) {
      if (m.tree_names[i] != f.name) continue;
      Tree& t = m.st.trees[i];
      if (t.owner != uint8_t(f.owner))
        REXLOG_INFO("BF xmas presents: the tree at '{}' is now {}'s ({} presents under it)", f.name,
                    f.owner ? Side(f.owner) : "nobody", t.pile);
      t.owner = uint8_t(f.owner);
      if (t.home == 0) t.home = uint8_t(HomeTeam(f));
    }
}

// A tree takes a team's presents while the team holds it, at its home, and (neutral_trees, the default since the polish
// pass) while nobody holds it: run p7 (20 minutes, 62 bots, held trees only) scored nothing for the first 200 s, while
// the first flags were taken, and a team holding no flag on the island could not score at all.
bool TakesFrom(const Tree& t, int team) {
  return t.owner == team || t.home == team || ((m.st.flags & 4) && t.owner == 0 && t.home == 0);
}

// ---- present sites: free (no present within 25 m), away from every tree (45 m) and every player (30 m); one at random
// of those, or the least crowded if none is.
int PickSite(const std::vector<WorldPlayer>& players, bool middle) {
  std::vector<int> ok;
  int best = -1;
  float best_room = -1.0f;
  for (int i = 0; i < kSiteCount; ++i) {
    if ((middle && !kMiddle[i]) || m.site_bad[i]) continue;
    const float* s = kSites[i];
    float room = 1e9f;
    for (const Gift& g : m.gifts) room = std::min(room, Level(s, g.p.pos) / 25.0f);
    for (const Tree& t : m.st.trees) room = std::min(room, Level(s, t.pos) / 45.0f);
    for (const WorldPlayer& p : players)
      if (p.soldier) room = std::min(room, Level(s, p.pos) / 30.0f);
    if (room >= 1.0f) ok.push_back(i);
    if (room > best_room) best_room = room, best = i;
  }
  if (!ok.empty()) return ok[size_t(RandInt(int(ok.size())))];
  return best;
}

void NewPresent(const std::vector<WorldPlayer>& players) {
  const int site = PickSite(players, false);
  if (site < 0) return;
  Gift g;
  g.p.id = m.next_present++, g.p.state = kLying, g.p.colour = uint8_t(RandInt(4));
  std::copy(kSites[site], kSites[site] + 3, g.p.pos);
  g.site = site;
  g.coal = m.cfg.coal_every > 0 && RandInt(m.cfg.coal_every) == 0;
  m.gifts.push_back(g);
}

// Presents at the island's sites and those coming back to them (a present picked up there is replaced 15 s later; a
// carried or dropped one is extra, and a dropped one left 30 s just goes): the plan's "about 24 lie on the island".
int Presents() {
  int n = int(m.respawn_at.size());
  for (const Gift& g : m.gifts) n += !g.p.golden && g.p.state == kLying;
  return n;
}

// ---- the round
void RoundStarts(PPCContext& ctx, uint8_t* base) {
  (void)ctx;
  const bool ran = m.round_on;
  m.st = State{};
  // The last round ran the mode: one state saying it is off, at once (the players' games had kept the last round's
  // ending, and the game's ticket bars hidden, for up to 8 s into the next round: the host's 3 s and their own 5).
  if (ran) WriteState(true);
  m.round_on = false, m.ended = false, m.allow_end = false;
  m.running = false, m.holding = false, m.length = 0.0;
  m.gifts.clear(), m.respawn_at.clear(), m.carriers.clear(), m.seen.clear(), m.plans.clear(), m.tree_names.clear();
  m.sleighs_done = 0, m.double_said = false;
  m.tree_grounded.clear();
  for (auto& t : m.scores) std::fill(std::begin(t), std::end(t), 0);
  m.round_at = Clock::now();
  if (!m.cfg.on) return;
  std::vector<xmas_boss::WorldFlag> flags;
  if (!xmas_boss::WorldFlags(base, flags)) return;  // (not known yet: looked at again in 2 s)
  if (!IsIwo(flags)) {
    if (m.not_iwo_said != m.round) {
      m.not_iwo_said = m.round;
      REXLOG_INFO("BF xmas presents: round {} is not on Iwo Jima ({} flags): not run", m.round, flags.size());
    }
    m.not_iwo = flags.size() >= 3;
    return;
  }
  // Which team is which: the US base's flag ("ALLIED") held by team 1 is the usual way round.
  m.team1_japan = false;
  for (size_t i = 0; i < flags.size(); ++i)
    if (!flags[i].takeable && flags[i].owner && flags[i].name.find("ALLIED") != std::string::npos)
      m.team1_japan = flags[i].owner == 2;
  ReadTrees(base, true);
  m.round_on = true;
  m.st.phase = kMatch;
  if (m.team1_japan) m.st.flags |= 2;
  if (m.cfg.neutral_trees) m.st.flags |= 4;
  m.st.length = float(m.cfg.minutes * 60.0);
  m.length = m.st.length;
  m.running = true, m.holding = true;
  const std::vector<WorldPlayer> none;
  if (m.cfg.all_sites) {
    for (int i = 0; i < kSiteCount; ++i) {
      Gift g;
      g.p.id = m.next_present++, g.p.state = kLying, g.p.colour = uint8_t(i % 4), g.site = i;
      std::copy(kSites[i], kSites[i] + 3, g.p.pos);
      m.gifts.push_back(g);
    }
  } else {
    for (int i = 0; i < m.cfg.presents; ++i) NewPresent(none);
  }
  if (m.cfg.pile_test > 0)
    for (Tree& t : m.st.trees) t.pile = uint16_t(m.cfg.pile_test);
  AddEvent(kEvStart, 0, 0, nullptr);
  std::string trees;
  for (size_t i = 0; i < m.st.trees.size(); ++i) {
    const Tree& t = m.st.trees[i];
    trees += fmt::format(" '{}' ({:.0f} {:.0f} {:.0f}, {}{})", m.tree_names[i], t.pos[0], t.pos[1], t.pos[2],
                         t.owner ? Side(t.owner) : "nobody", t.home ? ", home" : "");
  }
  REXLOG_INFO("BF xmas presents: round {} on Iwo Jima runs Present Run: {:.0f} minutes, {} presents out, team 1 is {}; "
              "trees:{}",
              m.round, m.st.length / 60.0, m.gifts.size(), Side(1), trees);
}

void Score(int team, int kind, int points, const float* at, const std::string& name, uint8_t ev, const char* what) {
  if (team != 1 && team != 2) return;
  ++m.scores[team][kind];
#if defined(BF_DEV_TOOLS)
  if (m.st.flags & 0x80) {  // the tie test: the points stay equal to the end
    AddEvent(ev, team, 0, at, name);
    REXLOG_INFO("BF xmas presents: {} ({}) {} (the tie test: not counted)", name, Side(team), what);
    return;
  }
#endif
  m.st.points[team - 1] = uint16_t(std::min<int>(60000, m.st.points[team - 1] + points));
  AddEvent(ev, team, points, at, name);
  REXLOG_INFO("BF xmas presents: {} ({}) +{} {}: {} {} - {} {}", name, Side(team), points, what, Side(1), m.st.points[0],
              Side(2), m.st.points[1]);
}

// A carrier's presents fall where it is (a death, leaving, a change of side).
void Drop(uint32_t player, const char* why) {
  const auto it = m.carriers.find(player);
  if (it == m.carriers.end()) return;
  Carry& c = it->second;
  const int n = c.count + c.golden;
  for (int i = 0; i < n; ++i) {
    Gift g;
    g.p.id = m.next_present++, g.p.state = kDropped, g.p.colour = uint8_t(RandInt(4));
    g.p.golden = uint8_t(i < c.golden);
    const float a = Rand(0.0f, 2.0f * kPi), r = n > 1 ? 0.9f : 0.0f;
    g.p.pos[0] = c.pos[0] + std::sin(a) * r, g.p.pos[1] = c.pos[1], g.p.pos[2] = c.pos[2] + std::cos(a) * r;
    g.by_team = c.team;
    m.gifts.push_back(g);
  }
  AddEvent(kEvDrop, c.team, n, c.pos, c.name);
  REXLOG_INFO("BF xmas presents: {} ({}) drops {} present{}{} at {:.0f} {:.0f} {:.0f} ({})", c.name, Side(c.team), n,
              n == 1 ? "" : "s", c.golden ? " (golden)" : "", c.pos[0], c.pos[1], c.pos[2], why);
  m.carriers.erase(it);
}

void EndRound(PPCContext& ctx, uint8_t* base) {
  if (m.ended) return;
  State& s = m.st;
  s.result = s.points[0] > s.points[1] ? kResultTeam1 : s.points[1] > s.points[0] ? kResultTeam2 : kResultDraw;
  AddEvent(kEvEnd, s.result == kResultDraw ? 0 : s.result, 0, nullptr);
  REXLOG_INFO("BF xmas presents: time is up: {} {} - {} {}: {} (team 1 then team 2: delivered {}/{}, golden {}/{}, intercepts "
              "{}/{}, steals {}/{}, recoveries {}/{}, coal {}/{}, kills {}/{})",
              Side(1), s.points[0], Side(2), s.points[1],
              s.result == kResultDraw ? "a draw" : s.result == kResultTeam1 ? (m.team1_japan ? "Japan wins" : "the US wins")
                                                                            : (m.team1_japan ? "the US wins" : "Japan wins"),
              m.scores[1][0], m.scores[2][0], m.scores[1][1], m.scores[2][1], m.scores[1][2], m.scores[2][2], m.scores[1][3],
              m.scores[2][3], m.scores[1][4], m.scores[2][4], m.scores[1][5], m.scores[2][5], m.scores[1][6], m.scores[2][6]);
  const std::vector<xmas_boss::Counter> counters = xmas_boss::RoundCounters(base);
  m.allow_end = true;
  // The loser's tickets to 0 (the game's own end of round); on a draw both in the same tick (the players' games show
  // the draw plate and ribbon over the game's own screen, as Santa's Air Raid's).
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
  m.carriers.clear();
  WriteState(true);
}

// ---- players: who carries what, pick ups, deliveries, drops
void Players(const std::vector<WorldPlayer>& players, double dt) {
  const auto now = Clock::now();
  const bool twice = (m.st.flags & 1) != 0;
  std::set<uint32_t> here;
  for (const WorldPlayer& p : players) {
    here.insert(p.player);
    Seen& was = m.seen[p.player];
    // A carrier whose soldier is gone or changed died (NoteKill drops it first when the game names a killer), or whose
    // side changed: its presents fall where it was last.
    if (const auto it = m.carriers.find(p.player); it != m.carriers.end()) {
      if (!p.soldier || p.soldier != it->second.soldier || p.team != it->second.team)
        Drop(p.player, !p.soldier ? "its soldier died" : p.team != it->second.team ? "it changed sides" : "a new soldier");
    }
    if (!p.soldier) {
      was.soldier = 0, was.dead = 0;
      continue;
    }
    if (was.dead && p.soldier == was.dead && now - was.dead_at < std::chrono::seconds(5)) continue;
    was.soldier = p.soldier, was.team = p.team, was.at = now;
    std::copy(p.pos, p.pos + 3, was.pos);
    Carry* c = nullptr;
    if (const auto it = m.carriers.find(p.player); it != m.carriers.end()) {
      c = &it->second;
      const double since = std::chrono::duration<double>(now - c->at).count();
      if (since >= 0.05) {
        for (int k = 0; k < 2; ++k) c->vel[k] = float((p.pos[k * 2] - c->pos[k * 2]) / since);
        c->at = now;
        std::copy(p.pos, p.pos + 3, c->pos);
      }
      if (p.aim) c->yaw = p.yaw;
      if (p.vehicle != c->vehicle) {
        REXLOG_INFO("BF xmas presents: {} ({}) carrying a present {} at {:.0f} {:.0f} {:.0f}", p.name, Side(p.team),
                    p.vehicle.empty() ? fmt::format("leaves the {}", c->vehicle) : fmt::format("boards a {}", p.vehicle),
                    p.pos[0], p.pos[1], p.pos[2]);
        c->vehicle = p.vehicle;
      }
      // Delivery: in the circle of a tree its team holds, or of its home tree.
      for (Tree& t : m.st.trees) {
        if (!TakesFrom(t, p.team) || Level(p.pos, t.pos) > kTreeReach || std::fabs(p.pos[1] - t.pos[1]) > 12.0f) continue;
        const int regular = c->count, golden = c->golden;
        const int points = (regular * 1 + golden * m.cfg.golden_points) * (twice ? 2 : 1);
        t.pile = uint16_t(std::min(9999, t.pile + regular + golden));
        if (golden) ++m.scores[p.team][1];
        Score(p.team, 0, points, t.pos, p.name, golden ? kEvGoldenDeliver : kEvDeliver,
              golden ? (twice ? "the golden present delivered (double)" : "the golden present delivered")
                     : (twice ? "a present delivered (double)" : "a present delivered"));
        m.carriers.erase(p.player);
        c = nullptr;
        break;
      }
    }
    // Picking up: within reach of a present, room to carry it (one at a time by TekRantGaming's ruling).
    const int load = c ? c->count + c->golden : 0;
    if (load >= m.cfg.carry_max) continue;
    for (size_t i = 0; i < m.gifts.size(); ++i) {
      Gift& g = m.gifts[i];
      if (g.p.state == kFalling || (m.cfg.all_sites && g.p.state == kLying)) continue;
      if (Level(p.pos, g.p.pos) > kPickReach || std::fabs(p.pos[1] - g.p.pos[1]) > 2.5f) continue;
      if (g.coal && g.p.state == kLying) {
        AddEvent(kEvCoal, p.team, 0, g.p.pos, p.name);
        ++m.scores[p.team][5];
        REXLOG_INFO("BF xmas presents: {} ({}) found Krampus's coal at {:.0f} {:.0f} {:.0f}", p.name, Side(p.team), g.p.pos[0],
                    g.p.pos[1], g.p.pos[2]);
        m.respawn_at.push_back(m.clock + kRespawn);
        m.gifts.erase(m.gifts.begin() + long(i));
        break;
      }
      Carry& k = m.carriers[p.player];
      if (!c) {
        k = Carry{};
        k.soldier = p.soldier, k.team = p.team, k.name = p.name, k.at = now, k.vehicle = p.vehicle;
        std::copy(p.pos, p.pos + 3, k.pos);
        k.yaw = p.yaw;
      }
      if (g.p.golden) ++k.golden;
      else ++k.count;
      uint8_t ev = g.p.golden ? kEvGoldenPickup : kEvPickup;
      const char* what = g.p.golden ? "picks up the golden present" : "picks up a present";
      if (g.p.state == kDropped && g.by_team && g.by_team != p.team) {
        ev = kEvSteal, what = "steals a present", ++m.scores[p.team][3];
      } else if (g.p.state == kDropped && g.by_team == p.team) {
        ev = kEvRecover, what = "recovers a present", ++m.scores[p.team][4];
      }
      AddEvent(ev, p.team, g.p.golden ? m.cfg.golden_points : 1, g.p.pos, p.name);
      REXLOG_INFO("BF xmas presents: {} ({}{}) {} at {:.0f} {:.0f} {:.0f}{}", p.name, Side(p.team), p.bot ? ", a bot" : "",
                  what, g.p.pos[0], g.p.pos[1], g.p.pos[2], p.vehicle.empty() ? "" : fmt::format(" (in a {})", p.vehicle));
      if (g.p.state == kLying && !g.p.golden) m.respawn_at.push_back(m.clock + kRespawn);
      m.gifts.erase(m.gifts.begin() + long(i));
      break;
    }
  }
  // A carrier gone from the server: its presents fall where it was last seen.
  for (auto it = m.carriers.begin(); it != m.carriers.end();) {
    if (here.count(it->first)) {
      ++it;
      continue;
    }
    const uint32_t player = it->first;
    ++it;
    Drop(player, "it left");
  }
  for (auto it = m.seen.begin(); it != m.seen.end();) it = here.count(it->first) ? std::next(it) : m.seen.erase(it);
  (void)dt;
}

// ---- the sleigh: at 7:00 and 14:00 (scaled), it crosses the island and drops the golden present over one of the
// middle sites; it falls under a parachute and lies there, with a gold beam, until taken.
void SleighTick(double dt, const std::vector<WorldPlayer>& players) {
  Sleigh& g = m.st.sleigh;
  const double k = Scale();
  if (g.state == kSleighNone && m.sleighs_done < 2) {
    const double at = kSleighAt[m.sleighs_done] * k;
    if (m.clock >= at - kSleighWarn) {
      g = Sleigh{};
      g.state = kSleighComing, g.run = uint8_t(m.sleighs_done), g.t = float(m.clock - at);
      const int site = std::max(0, PickSite(players, true));
      std::copy(kSites[site], kSites[site] + 3, g.drop);
      g.dir = Rand(0.0f, 2.0f * kPi);
      AddEvent(kEvSleighComing, 0, m.cfg.golden_points, g.drop);
      REXLOG_INFO("BF xmas presents: the sleigh is coming (run {}): it drops the golden present at site {} ({:.0f} {:.0f} "
                  "{:.0f})",
                  g.run + 1, site, g.drop[0], g.drop[1], g.drop[2]);
    }
  }
  switch (g.state) {
    case kSleighComing:
      g.t += float(dt);
      if (g.t >= 0) g.state = kSleighFlying, g.t = 0;
      break;
    case kSleighFlying: {
      const float before = g.t;
      g.t += float(dt);
      if (std::fmod(g.t, 9.0f) < float(dt)) {
        float p[3], f[3];
        SleighAt(g, g.t, p, f);
        AddEvent(kEvHoHo, 0, 0, p);
      }
      if (before < 0.5f * kSleighSeconds && g.t >= 0.5f * kSleighSeconds) {
        Gift gift;
        gift.p.id = m.next_present++, gift.p.state = kFalling, gift.p.golden = 1, gift.p.colour = 4;
        std::copy(g.drop, g.drop + 3, gift.p.pos);
        m.gifts.push_back(gift);
        float p[3], f[3];
        SleighAt(g, g.t, p, f);
        AddEvent(kEvSleighDrop, 0, 0, p);
        REXLOG_INFO("BF xmas presents: the sleigh drops the golden present over {:.0f} {:.0f} {:.0f}", g.drop[0], g.drop[1],
                    g.drop[2]);
      }
      if (g.t >= kSleighSeconds) g.state = kSleighGone, g.t = 0, ++m.sleighs_done;
      break;
    }
    case kSleighGone:
      g.t += float(dt);
      if (g.t > 10.0f) g = Sleigh{};
      break;
    default:
      break;
  }
}

// ---- the ground under the presents (polish pass, 14 Dec 2026: TekRantGaming's "not all presents touch the ground.
// Some float in the air", the trees' piles too). The sites' heights come from the heightfield (layout.py), which
// knows nothing of the level's objects, and is smoothed between its samples; a dropped present took its carrier's
// height. Each present is now put on the level's real ground, the game's own ray test against its collision (terrain,
// bunkers, rocks, decks: xmas_boss::GroundAt), under its middle and 8 points round it 0.7 m out (a present's corners: 0.57 m, the golden one's 0.71):
// it stands at the lowest of them, 3 cm in, so on a slope it sinks into the high side and no corner hangs in the air
// (at most 0.3 m below its middle: a ledge's drop beside it is not followed down). A site's ground is found once and
// kept; a tree's 16 points round its foot go to the players' games (Tree::ground) for its pile.
constexpr float kFoot = 0.7f;
constexpr float kSeaY = 5.3f;  // Iwo Jima's water (layout.py's SEA)
// 1 found (*y), 0 no ground under it, -1 no ray could be cast yet.
int Footing(PPCContext& ctx, uint8_t* base, const float at[3], float above, float below, float* y) {
  float mid = 0.0f;
  const int r = xmas_boss::GroundAt(ctx, base, at[0], at[2], at[1] + above, at[1] - below, &mid);
  if (r <= 0) return r;
  float low = mid;
  for (int i = 0; i < 8; ++i) {
    const float a = 0.7853982f * float(i), x = at[0] + std::cos(a) * kFoot, z = at[2] + std::sin(a) * kFoot;
    float g = 0.0f;
    low = std::min(low, xmas_boss::GroundAt(ctx, base, x, z, mid + 1.0f, mid - 1.0f, &g) == 1 ? g : mid - 1.0f);
  }
  *y = std::max(low, mid - 0.3f) - 0.03f;
  return 1;
}

// A lying present at a site not used (site_bad): to another site (none free: it goes, and the count brings one back).
void Rehome(size_t gi) {
  Gift& g = m.gifts[gi];
  const std::vector<WorldPlayer> none;
  const int site = PickSite(none, g.p.golden != 0);
  if (site < 0 || m.cfg.all_sites) {
    m.gifts.erase(m.gifts.begin() + long(gi));
    return;
  }
  g.site = site, g.grounded = false;
  std::copy(kSites[site], kSites[site] + 3, g.p.pos);
}

int SiteAt(const float p[3]) {
  for (int i = 0; i < kSiteCount; ++i)
    if (std::fabs(kSites[i][0] - p[0]) < 0.5f && std::fabs(kSites[i][2] - p[2]) < 0.5f) return i;
  return -1;
}

// A tree's own foot. It stood at its flag's place, which is 0.9 to 1.2 m over the ground on the island (run ga3: the
// ground round all five island trees that much below; the trees and their piles a metre in the air), and on a carrier
// up on its island (run gb3: the home trees in the air over the deck, beyond a carrier's 12 m reach up or down from the
// deck, so nobody on the deck could deliver there). The ground under the flag is found: within 3 m of it, with ground
// round it too (run ga4: the US carrier's flag stands 3 m over a small top of the ship's island, nothing round it),
// the tree stands on it; else it goes to the lowest flat ground round it (5 to 18 m, 16 ways: a carrier's deck, the sea not
// being ground), the nearest such place. 1 done, -1 no ray yet.
int Settle(PPCContext& ctx, uint8_t* base, size_t t) {
  Tree& tr = m.st.trees[t];
  const float x0 = tr.pos[0], y0 = tr.pos[1], z0 = tr.pos[2];
  float y = 0.0f;
  // (From 0.3 m over the flag's foot: not its pole, which may block a ray, nor anything over it.)
  const int r = xmas_boss::GroundAt(ctx, base, x0, z0, y0 + 0.3f, y0 - 60.0f, &y);
  if (r < 0) return -1;
  int round_it = 0;  // ground round it too (2.6 m out, 4 ways, within 1.5 m of it): not the top of a carrier's island
  for (int k = 0; r == 1 && y > y0 - 3.0f && k < 4; ++k) {
    float g = 0.0f;
    const float a = 1.5707963f * float(k) + 0.39f;
    round_it += xmas_boss::GroundAt(ctx, base, x0 + std::cos(a) * 2.6f, z0 + std::sin(a) * 2.6f, y + 1.5f, y - 1.5f, &g) == 1;
  }
  if (round_it >= 3) {
    tr.pos[1] = y;
    return 1;
  }
  struct Spot {
    float x, y, z, d;
  };
  std::vector<Spot> flat;
  for (float d : {5.0f, 8.0f, 11.0f, 14.0f, 18.0f})
    for (int i = 0; i < 16; ++i) {
      const float a = 0.3926991f * float(i), x = x0 + std::cos(a) * d, z = z0 + std::sin(a) * d;
      float h = 0.0f;
      if (xmas_boss::GroundAt(ctx, base, x, z, y0 + 1.0f, y0 - 60.0f, &h) != 1 || h < kSeaY + 2.0f) continue;
      bool level = true;
      for (int k = 0; k < 4 && level; ++k) {
        float g = 0.0f;
        const float kx = x + (k == 0 ? 1.5f : k == 1 ? -1.5f : 0.0f), kz = z + (k == 2 ? 1.5f : k == 3 ? -1.5f : 0.0f);
        level = xmas_boss::GroundAt(ctx, base, kx, kz, h + 1.0f, h - 1.0f, &g) == 1 && std::fabs(g - h) < 0.25f;
      }
      if (level) flat.push_back({x, h, z, d});
    }
  if (flat.empty()) {
    REXLOG_INFO("BF xmas presents: the tree at '{}' ({:.1f} {:.1f} {:.1f}) has no ground under it nor flat ground round it: "
                "left at its flag", m.tree_names[t], x0, y0, z0);
    return 1;
  }
  float low = 1e9f;
  for (const Spot& f : flat) low = std::min(low, f.y);
  const Spot* best = nullptr;
  for (const Spot& f : flat)
    if (f.y < low + 0.5f && (!best || f.d < best->d)) best = &f;
  tr.pos[0] = best->x, tr.pos[1] = best->y, tr.pos[2] = best->z;
  REXLOG_INFO("BF xmas presents: the tree at '{}' moves from its flag ({:.1f} {:.1f} {:.1f}{}) to the ground {:.0f} m from it "
              "({:.1f} {:.2f} {:.1f})",
              m.tree_names[t], x0, y0, z0,
              r == 1 ? fmt::format(", the ground {:.1f} m under it, {} of 4 round it", y0 - y, round_it) : ", no ground under it",
              best->d, best->x, best->y, best->z);
  return 1;
}

// A few footings a tick (each 9 rays): the round's first ~60 presents and the trees are on the ground within a second.
void Ground(PPCContext& ctx, uint8_t* base) {
  int budget = 4;
  State& s = m.st;
  m.tree_grounded.resize(s.trees.size(), false);
  for (size_t t = 0; t < s.trees.size() && budget > 0; ++t) {
    if (m.tree_grounded[t]) continue;
    Tree& tr = s.trees[t];
    --budget;
    if (Settle(ctx, base, t) < 0) return;
    int got = 0;
    for (int j = 0; j < 2; ++j)
      for (int i = 0; i < 8; ++i) {
        const float a = 0.7853982f * float(i), x = tr.pos[0] + std::cos(a) * kPileRadius[j], z = tr.pos[2] + std::sin(a) * kPileRadius[j];
        float g = 0.0f;
        const int r = xmas_boss::GroundAt(ctx, base, x, z, tr.pos[1] + 2.5f, tr.pos[1] - 3.0f, &g);
        if (r < 0) return;  // no ray yet: next tick
        got += r;
        const float d = r == 1 ? std::clamp(g - tr.pos[1], -2.5f, 2.5f) : -0.3f;  // (none: a drop; sunk a little)
        tr.ground[j * 8 + i] = int8_t(std::lround(d / kPileGroundStep));
      }
    m.tree_grounded[t] = true;
    std::string ds;
    for (int8_t g : tr.ground) ds += fmt::format(" {:.2f}", g * kPileGroundStep);
    REXLOG_INFO("BF xmas presents: the ground round the tree at '{}' ({} of 16 found):{}", m.tree_names[t], got, ds);
  }
  for (size_t gi = 0; gi < m.gifts.size(); ++gi) {
    Gift& g = m.gifts[gi];
    if (g.grounded || budget <= 0) continue;
    if (g.site >= 0 && m.site_bad[g.site] && g.p.state == kLying) {  // (found so by another present: elsewhere)
      Rehome(gi);
      continue;
    }
    if (g.site < 0 && g.p.state != kDropped) g.site = SiteAt(g.p.pos);
    if (g.site >= 0 && m.site_bad[g.site]) g.site = -1;  // (the golden one falling there: the ground under it as found)
    if (g.site >= 0 && m.site_known[g.site]) {
      g.p.pos[1] = m.site_y[g.site], g.grounded = true;
      continue;
    }
    --budget;
    float y = 0.0f;
    // A site: its heightfield height give or take 4 m; a drop: from just over its carrier down to the sea's floor.
    const bool site = g.site >= 0;
    const int r = site ? Footing(ctx, base, kSites[g.site], 4.0f, 6.0f, &y) : Footing(ctx, base, g.p.pos, 1.5f, 400.0f, &y);
    if (r < 0) return;
    if (r == 0) y = site ? kSites[g.site][1] - 0.05f : std::max(kSeaY - 0.2f, std::min(g.p.pos[1], kSeaY + 0.5f));
    if (site && r == 1 && y > kSites[g.site][1] + 1.0f) {
      // Real ground over a metre above the height map's: an object stands there (runs gb3, ga3: sites 41 and 42 by a
      // hut's wall, half inside it, and the ray from 4 m up met its roof, 3.6 m up). Not used again.
      m.site_bad[g.site] = m.site_known[g.site] = true;
      REXLOG_INFO("BF xmas presents: site {} has an object on it (ground at {:.2f}, the heightfield's {:.2f}): not used",
                  g.site, y, kSites[g.site][1] - 0.05f);
      if (g.p.state == kLying) Rehome(gi);
      continue;
    }
    if (site) {
      m.site_y[g.site] = y, m.site_known[g.site] = true;
      REXLOG_INFO("BF xmas presents: site {} on the ground at {:.2f} (the heightfield's {:.2f}{})", g.site, y,
                  kSites[g.site][1] - 0.05f, r == 0 ? ", no ground found" : "");
    } else if (std::fabs(y - g.p.pos[1]) > 0.3f) {
      REXLOG_INFO("BF xmas presents: a dropped present at {:.0f} {:.1f} {:.0f} goes to the ground at {:.2f}{}", g.p.pos[0],
                  g.p.pos[1], g.p.pos[2], y, r == 0 ? " (none: the sea)" : "");
    }
    g.p.pos[1] = y, g.grounded = true;
  }
}

void Tick(PPCContext& ctx, uint8_t* base) {
  ReadConfig();
  const uint32_t round = xmas_boss::RoundNumber();
  const auto t0 = Clock::now();
  if (round != m.round) {
    m.round = round;
    m.detect_at = t0;
    m.not_iwo = false;
    RoundStarts(ctx, base);
  } else if (!m.round_on && !m.not_iwo && m.cfg.on && t0 - m.round_at < std::chrono::seconds(40) &&
             t0 - m.detect_at > std::chrono::seconds(2)) {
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
  const double elapsed = xmas_coral::RoundElapsed();
  if (elapsed >= 0) m.clock = elapsed;
  s.clock = float(m.clock);
  if (now - m.flags_at >= std::chrono::milliseconds(500)) m.flags_at = now, ReadTrees(base, false);
  const std::vector<WorldPlayer> players = xmas_boss::WorldPlayers(ctx, base);
  // Dropped presents: 30 s, then back to the sites (a golden one to another middle site). The golden one's fall.
  for (size_t i = 0; i < m.gifts.size();) {
    Gift& g = m.gifts[i];
    g.p.age += float(dt);
    if (g.p.state == kFalling && GoldenHeight(g.p, g.p.age) <= g.p.pos[1] + 0.01f) {
      g.p.state = kLying, g.p.age = 0;
      AddEvent(kEvGoldenLanded, 0, 0, g.p.pos);
      REXLOG_INFO("BF xmas presents: the golden present has landed at {:.0f} {:.0f} {:.0f}", g.p.pos[0], g.p.pos[1], g.p.pos[2]);
    }
    if (g.p.state == kDropped && g.p.age >= kDropKeep) {
      AddEvent(kEvReturned, g.by_team, 0, g.p.pos);
      REXLOG_INFO("BF xmas presents: a dropped {}present at {:.0f} {:.0f} {:.0f} goes back", g.p.golden ? "golden " : "",
                  g.p.pos[0], g.p.pos[1], g.p.pos[2]);
      if (g.p.golden) {
        const int site = std::max(0, PickSite(players, true));
        g.p.state = kLying, g.p.age = 0, g.by_team = 0, g.site = site, g.grounded = false;
        std::copy(kSites[site], kSites[site] + 3, g.p.pos);
        ++i;
      } else {
        m.gifts.erase(m.gifts.begin() + long(i));
      }
      continue;
    }
    ++i;
  }
  Players(players, dt);
#if defined(BF_DEV_TOOLS)
  static const bool no_ground = [] {  // BF_DEV_PRESENTS_NOGROUND=1: the heights as before (the before pictures)
    const char* v = std::getenv("BF_DEV_PRESENTS_NOGROUND");
    return v && *v == '1';
  }();
  if (!no_ground) Ground(ctx, base);
#else
  Ground(ctx, base);
#endif
  // Presents taken come back at other sites; the count kept to the tuning's (a carrier's and the dropped ones count).
  for (size_t i = 0; i < m.respawn_at.size();) {
    if (m.clock < m.respawn_at[i]) {
      ++i;
      continue;
    }
    m.respawn_at.erase(m.respawn_at.begin() + long(i));
    if (Presents() < m.cfg.presents) NewPresent(players);
  }
  for (int guard = 0; guard < 64 && Presents() < m.cfg.presents; ++guard) NewPresent(players);
  SleighTick(dt, players);
  if (!m.double_said && m.clock >= s.length - kDoubleFinal) {
    m.double_said = true, s.flags |= 1;
    AddEvent(kEvDouble, 0, 0, nullptr);
    REXLOG_INFO("BF xmas presents: double presents (the final 2 minutes): {} {} - {} {}", Side(1), s.points[0], Side(2),
                s.points[1]);
  }
  {  // every 30 s: the match so far
    static Clock::time_point said{};
    if (now - said >= std::chrono::seconds(30)) {
      said = now;
      int lying = 0, dropped = 0, bots = 0, alive = 0;
      for (const Gift& g : m.gifts) lying += g.p.state == kLying, dropped += g.p.state == kDropped;
      int ashore[3] = {};  // alive and off the carriers (120 m from both home trees), by team
      for (const WorldPlayer& p : players) {
        alive += p.soldier != 0, bots += p.bot;
        bool deck = false;
        for (const Tree& t : s.trees) deck |= t.home && Level(p.pos, t.pos) < 120.0f;
        if (p.soldier && !deck && (p.team == 1 || p.team == 2)) ++ashore[p.team];
      }
      std::string owners;
      for (size_t i = 0; i < s.trees.size(); ++i)
        owners += fmt::format(" {}:{}{}", m.tree_names[i].substr(m.tree_names[i].rfind('_') + 1),
                              s.trees[i].owner ? Side(s.trees[i].owner) : "-", s.trees[i].pile ? fmt::format("/{}", s.trees[i].pile) : "");
      REXLOG_INFO("BF xmas presents: at {:.0f} s: {} {} - {} {}; {} lying, {} dropped, {} carried; {} players ({} bots, {} "
                  "alive; ashore {} {}, {} {}); trees{}",
                  m.clock, Side(1), s.points[0], Side(2), s.points[1], lying, dropped, m.carriers.size(), players.size(), bots,
                  alive, Side(1), ashore[1], Side(2), ashore[2], owners);
    }
  }
#if defined(BF_DEV_TOOLS)
  if (m.cfg.tie_test && !(s.flags & 0x80) && m.clock >= s.length - 20.0) {
    s.flags |= 0x80;
    s.points[0] = s.points[1] = std::max(s.points[0], s.points[1]);
    REXLOG_INFO("BF xmas presents: the tie test: both teams at {} points", s.points[0]);
  }
#endif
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
    REXLOG_INFO("BF xmas presents: the round is over ({} {} - {} {})", Side(1), m.st.points[0], Side(2), m.st.points[1]);
    m.st.phase = kOver;
  }
  m.holding = false;
  if (m.round_on) WriteState(true);
}

// The game changes the level without a round's end first (an empty server's restart 2 min after its last player
// left, an admin's map change): stop the round at once. Run p3 (14 Dec 2026): the mode ticked on through the
// unload, a bot carrying a present "died" as its soldier went, and the dropped present's ground test (the game's ray
// test, xmas_boss::GroundAt) on the half loaded level stopped the server ("*** STOP"). Nothing more until the next
// round starts (RoundStarts, on the round number's change).
void LevelChange() {
  std::lock_guard lock(m.mutex);
  if (!m.round_on) return;
  REXLOG_INFO("BF xmas presents: the level changes ({} {} - {} {}): the round stops here", Side(1), m.st.points[0], Side(2),
              m.st.points[1]);
  m.st.phase = kOver;
  WriteState(true);
  m.round_on = false, m.running = false, m.holding = false, m.ended = true;
  m.gifts.clear(), m.respawn_at.clear(), m.carriers.clear(), m.plans.clear();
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
  const uint8_t* q = base + counter + 132;
  const uint32_t bits = uint32_t(q[0]) << 24 | uint32_t(q[1]) << 16 | uint32_t(q[2]) << 8 | q[3];
  float now;
  std::memcpy(&now, &bits, 4);
  *out = std::isfinite(now) && now >= 1.0f ? now : std::max(tickets, 1.0f);
  return true;
}

bool Running() { return m.running.load() && !m.ended; }

void NoteKill(int killer_team, const std::string& killer, uint32_t victim, int victim_team) {
  if (!m.running.load()) return;
  std::lock_guard lock(m.mutex);
  if (!m.round_on || m.st.phase != kMatch) return;
  if (Seen& was = m.seen[victim]; was.soldier) was.dead = was.soldier, was.dead_at = Clock::now();
  const auto it = m.carriers.find(victim);
  const bool enemy = (killer_team == 1 || killer_team == 2) && (victim_team == 1 || victim_team == 2) &&
                     killer_team != victim_team && !killer.empty();
  if (it != m.carriers.end()) {
    const std::string who = it->second.name;
    float at[3];
    std::copy(it->second.pos, it->second.pos + 3, at);
    Drop(victim, enemy ? "killed by the other team" : "killed");
    if (enemy && m.cfg.intercept_points > 0) {
      Score(killer_team, 2, m.cfg.intercept_points, at, killer, kEvIntercept,
            fmt::format("an intercept ({} carried a present)", who).c_str());
    }
    return;
  }
  if (enemy && m.cfg.kill_points > 0) {
    Score(killer_team, 6, m.cfg.kill_points, nullptr, killer, kEvKill, "a kill");
  }
}

// ---- bots: a share of each team runs for presents (fewer while its team holds under two flags), a share hunts the
// other team's carriers it is near, the rest take flags as before; a bot carrying a present runs for the nearest tree
// its team may deliver to. Everyone not fighting goes for a dropped present within 40 m and for the golden present
// within 250 m.
bool BotGoal(uint32_t player, int team, const float at[3], float goal[3], bool* carrying) {
  *carrying = false;
  if (!m.running.load() || (team != 1 && team != 2)) return false;
  std::lock_guard lock(m.mutex);
  if (!m.round_on || m.st.phase != kMatch) return false;
  const auto now = Clock::now();
  // Carrying: the nearest tree on the island its team holds; holding none, the nearest flag to take (its tree takes the
  // present once the flag is theirs). The home trees stand on the carriers' decks at sea, out of a soldier's walk:
  // only when it is already within 80 m of its own.
  if (const auto it = m.carriers.find(player); it != m.carriers.end()) {
    *carrying = true;
    float best = 1e9f;
    for (int pass = 0; pass < 2 && best > 1e8f; ++pass)
      for (const Tree& t : m.st.trees) {
        const bool ok = t.home ? (t.home == team && Level(at, t.pos) < 80.0f) : pass == 0 ? TakesFrom(t, team) : true;
        if (ok && Level(at, t.pos) < best) best = Level(at, t.pos), std::copy(t.pos, t.pos + 3, goal);
      }
    return best < 1e8f;
  }
  // Still on a carrier's deck (within 120 m of a home tree): no goal of the mode's, so it takes a boat or a plane to the
  // island as it would (run p2: runners sent from the deck toward a present on the island walked past the boats; in a
  // 4 minute match only 6 presents were picked up, none by the US).
  for (const Tree& t : m.st.trees)
    if (t.home && Level(at, t.pos) < 120.0f) {
      m.plans[player].kind = 0;
      return false;
    }
  int held = 0;
  for (const Tree& t : m.st.trees) held += t.home == 0 && t.owner == team;
  const uint32_t h = (player * 2654435761u) >> 8;
  const int share = int(h % 100);
  // (Held trees only: fewer run while their team holds under two flags. With trees nobody holds taking presents too,
  // half run from the start.)
  const int runners = held < 2 && !(m.st.flags & 4) ? 30 : 50;
  const bool runner = share < runners, hunter = share >= runners && share < runners + 20;
  BotPlan& plan = m.plans[player];
  // Which presents other bots already go for (two at most on one).
  std::map<uint16_t, int> wanted;
  for (const auto& [other, op] : m.plans)
    if (other != player && op.kind == 1 && now < op.until) ++wanted[op.present];
  const Gift* best_gift = nullptr;
  float best_d = 1e9f;
  for (const Gift& g : m.gifts) {
    if (g.p.state == kFalling) continue;
    const float d = Level(at, g.p.pos);
    const float reach = g.p.golden ? 250.0f : g.p.state == kDropped ? 40.0f : runner ? 400.0f : 0.0f;
    if (d > reach || wanted[g.p.id] >= (g.p.golden ? 8 : 2)) continue;
    const float score = g.p.golden ? d * 0.3f : d;
    if (score < best_d) best_d = score, best_gift = &g;
  }
  if (best_gift) {
    if (plan.kind != 1 || plan.present != best_gift->p.id) plan.kind = 1, plan.present = best_gift->p.id;
    plan.until = now + std::chrono::seconds(8);
    std::copy(best_gift->p.pos, best_gift->p.pos + 3, goal);
    return true;
  }
  if (hunter) {
    float bd = 250.0f;
    const Carry* prey = nullptr;
    for (const auto& [other, c] : m.carriers)
      if (c.team != team && Level(at, c.pos) < bd) bd = Level(at, c.pos), prey = &c;
    if (prey) {
      plan.kind = 3, plan.until = now + std::chrono::seconds(5);
      std::copy(prey->pos, prey->pos + 3, goal);
      return true;
    }
  }
  plan.kind = 0;
  return false;
}

}  // namespace bf1943::xmas_presents
