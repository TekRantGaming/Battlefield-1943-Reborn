// A match's rules (the user, 19 Nov 2026: "add match time and team ticket amount settings, including disabling match
// time, which then the match only ends if one team loses all their tickets"): each team's tickets and a time limit,
// on a dedicated server (Create Match passes them, private_match.cpp).
//
// What the game has (static study, D209): each level holds two TicketCounterEntityData (one a team; TeamId at +156,
// InitialTicketCount at +136: 130 on Wake Island, Guadalcanal and Iwo Jima, 100 on Coral Sea). The server's
// ServerTicketCounterEntity (vtable 0x820150A0, 160 bytes, made by sub_8232C780, destroyed by sub_82321E88; its data
// at +20) keeps the team's tickets as a float at +132 (0x84, as BF_DEV_TICKETS found), and +140 is set once the team
// has run out. Its reset at a round's start (vtable +0x78, sub_8232C890) reads the data's InitialTicketCount again.
// Every loss goes through sub_82335388(counter, tickets): it marks the counter for the network (16 bits a team, so
// up to 65535), keeps it at 0 or more, and sub_82332748 then sends the game's own "tickets gone" event at 0, which
// ends the round (the end of round screen, the winner, the rotation's next map: server_rotation.cpp).
// The game has no time limit of its own (no level has one, and nothing in the image ends a round on time), so a
// match without one ends only on tickets, as before.
//
// So: the tickets are written into the server's copy of each counter's InitialTicketCount as the counter is made
// (its own start and every reset read it, and so do the ticket percentages its bleed and its "tickets low" voice
// use), and once the time limit has passed the team with fewer tickets loses the rest through sub_82335388(counter,
// 0): the game's own end. With both teams level the next ticket lost decides. The clock starts with the round's
// counters (a level's load, or its restart) and stops at the round's end.
//
// A player's game: the HUD's ticket bars are each team's tickets over its own copy of the level's InitialTicketCount
// (sub_824083E8, through the getter sub_8222B120), so with the host's count from the match's world (world_sync.cpp)
// the getter answers that count there.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#include "bf1943_pch.h"

#include <rex/cvar.h>
#include <rex/logging.h>

#include "ctf.h"
#include <bf/reborn/rush.h>  // ours
#include "world_sync.h"
#include "xmas_boss.h"
#include "xmas_coral.h"
#include "xmas_presents.h"
#include <bf/reborn/tick_files.h>  // ours: the small files, off the server's tick

REXCVAR_DECLARE(bool, server);  // server_mode.cpp
REXCVAR_DECLARE(std::string, user_data_root);
REXCVAR_DECLARE(int32_t, bf_gm_max_players);  // gm_host.cpp: the server's size (server.json max_players)
REXCVAR_DEFINE_INT32(bf_match_tickets, 0, "BF1943/Server",
                     "Each team's tickets at a round's start; 0: automatic, the level's own (130, Coral Sea 100) "
                     "scaled to the server's size past 24 players; -1: the level's own, never scaled");
REXCVAR_DEFINE_DOUBLE(bf_match_time_limit, 0.0, "BF1943/Server",
                      "Minutes a round lasts before the team with fewer tickets loses; 0: no limit (a round ends only "
                      "when a team has no tickets left)");

REX_EXTERN(sub_82335388);  // the game's tickets of a counter (counter, f1 tickets): the network, the round's end at 0

namespace {
using Clock = std::chrono::steady_clock;

constexpr uint32_t kCounterVtable = 0x820150A0;  // ServerTicketCounterEntity
constexpr uint32_t kHudInitialTicketsReturn = 0x8240848C;  // sub_824083E8's call of sub_8222B120 (the HUD's bars)

uint32_t Load32(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
void Store32(uint8_t* base, uint32_t a, uint32_t v) {
  uint8_t* p = base + a;
  p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
}
float LoadF(const uint8_t* base, uint32_t a) {
  const uint32_t bits = Load32(base, a);
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}
void StoreF(uint8_t* base, uint32_t a, float f) {
  uint32_t bits;
  std::memcpy(&bits, &f, 4);
  Store32(base, a, bits);
}
bool Plausible(uint32_t a) { return a >= 0x00100000u && a < 0xFFF00000u && !(a & 3); }

const char* TeamName(int team) { return team == 1 ? "the US" : team == 2 ? "Japan" : "a team"; }

struct State {
  std::mutex mutex;
  std::vector<uint32_t> counters;  // the server's ticket counters now
  Clock::time_point round_start{};
  bool running = false;  // a round runs (its counters made or reset, its end not yet)
  bool ended = false;    // the time limit ended it
  bool tie_said = false;
} g;

std::atomic<uint32_t> g_round{0};         // counts the rounds started (the match's world restarts its storm)
std::atomic<float> g_seconds_left{-1.0f};  // the round's time left; -1: no limit or no round
std::atomic<float> g_left{1.0f};          // the share of its tickets the team with fewer still has this round (1 at its start)
std::atomic<int> g_tickets_now{0};        // each team's tickets at this round's start; 0: no round's counters yet

// The setting: > 0 a count the server's owner chose, 0 automatic, -1 the level's own.
// Capture the Flag (ctf.cpp, D322): each team's tickets are the captures that win (a capture takes one off the other).
int TicketsSetting() {
  if (bf::reborn::rush::on()) return bf::reborn::rush::tickets_setting();  // ours
  return bf1943::ctf::On() ? bf1943::ctf::Captures() : std::clamp(REXCVAR_GET(bf_match_tickets), -1, 9999);
}
double LimitSeconds() {
  // Santa's Air Raid (xmas_coral.cpp): its own match length (20 minutes) while a round of it runs.
  if (const double own = bf1943::xmas_coral::LimitSeconds(); own > 0.0) return own;
  // Present Run (xmas_presents.cpp): the same, its 20 minutes.
  if (const double own = bf1943::xmas_presents::LimitSeconds(); own > 0.0) return own;
  // The Christmas event's Capture the Flag on Guadalcanal (TekRantGaming, 14 Dec 2026: "15 min or 3 captures"): at
  // the time, the team whose flag was taken more often loses (the time-up rule below: captures are the tickets).
  // A community Reborn Operations CTF server (18 Dec 2026, TekRantGaming: "there should be no timer"): ctf_mode.txt's
  // "minutes 0" leaves the round to its captures (and bf_match_time_limit, 0 by default).
  if (bf1943::ctf::EventRound()) {
#if defined(BF_DEV_TOOLS)
    if (const char* v = std::getenv("BF_DEV_CTF_MINUTES"); v && std::atof(v) > 0) return std::atof(v) * 60.0;
#endif
    const double minutes = bf1943::ctf::EventMinutes();
    if (minutes < 0.0) return 15.0 * 60.0;
    if (minutes > 0.0) return minutes * 60.0;
  }
  return std::clamp(REXCVAR_GET(bf_match_time_limit), 0.0, 600.0) * 60.0;
}

// Automatic tickets (TekRantGaming, 24 Nov 2026: "if the server owner was to select, for example, 64 players, but not
// change the ticket count from the game's default, the matches would run pretty quick, because more players equals
// more death equals more ticket drop ... implement automatic ticket scaling based on what the server's running at ...
// But it shouldn't take away the ability for the server owner to then customize it"): a team loses one ticket for each
// of its soldiers who dies, so the level's own count, made for 24 players, goes up with the server's size: 130 at 24,
// 175 at 32, 345 at 64 (Coral Sea's 100: 135 and 265), to the nearest 5. 24 and smaller keep the level's own, as the
// original game did. The flags' bleed (about 4 a minute) is the level's and stays as it is.
int AutoTickets(int own) {
  const int size = std::clamp(int(REXCVAR_GET(bf_gm_max_players)), 2, 64);  // player_limits.h kMaxServerSize
  if (own <= 0 || size <= 24) return own;
  return std::clamp(int(std::lround(double(own) * size / 24.0 / 5.0)) * 5, 1, 9999);
}

// The level's own count of a counter's data. The data keeps what we write into it (the game's own reset reads it
// again), so each data's own count is remembered with what was written: a reset finds ours there and takes the own.
struct OwnCount {
  uint32_t data;
  int own, written;
};
std::vector<OwnCount> g_own;  // under g.mutex
int LevelOwn(uint8_t* base, uint32_t data) {
  const int now = int(Load32(base, data + 136));
  for (OwnCount& o : g_own) {
    if (o.data != data) continue;
    if (now != o.written) o.own = now, o.written = -1;  // a new level's data where the old one was
    return o.own;
  }
  g_own.push_back({data, now, -1});
  return now;
}

// A counter just made or reset: the match's tickets into its data (and its count), and the round's clock from now.
void CounterStarts(uint8_t* base, uint32_t counter, bool reset) {
  const uint32_t data = Load32(base, counter + 20);
  const int team = Plausible(data) ? int(Load32(base, data + 156)) : 0;
  const int setting = TicketsSetting();
  int own = 0, tickets = 0;
  {
    std::lock_guard lock(g.mutex);
    if (Plausible(data)) {
      own = LevelOwn(base, data);
      tickets = setting > 0 ? setting : setting == 0 ? AutoTickets(own) : own;
      Store32(base, data + 136, uint32_t(tickets));
      StoreF(base, counter + 132, float(tickets));
      for (OwnCount& o : g_own)
        if (o.data == data) o.written = tickets;
    }
    if (tickets > 0) g_tickets_now = tickets;
    if (!reset && std::find(g.counters.begin(), g.counters.end(), counter) == g.counters.end())
      g.counters.push_back(counter);
    const auto now = Clock::now();
    // The two counters of a round start within the same moment: one new round.
    if (!g.running || now - g.round_start > std::chrono::seconds(5)) {
      g_round.fetch_add(1);
      g_left = 1.0f;
      g.tie_said = false;
    }
    g.round_start = now, g.running = true, g.ended = false;
  }
  const char* why = setting > 0 ? "the server's choice" : setting < 0 ? "the level's own" : tickets == own
                        ? "automatic: the level's own at this size" : "automatic for this size";
  REXLOG_INFO("BF match rules: {}'s tickets {} ({}; the level's {}, a server of {}){}", TeamName(team), tickets, why, own,
              REXCVAR_GET(bf_gm_max_players), reset ? ", the round's reset" : "");
}
}  // namespace

namespace bf1943 {

// For our GameManager host (gm_host.cpp): the rules and the round's clock, to tell every player's game.
struct MatchClock {
  int tickets = 0;          // each team's tickets at this round's start (the players' HUD bars); 0: the level's own
  int time_limit = 0;       // minutes; 0: none
  float seconds_left = -1;  // -1: no limit, or no round running
  uint32_t round = 0;       // counts the rounds started
  float left = 1;           // the share of its tickets the team with fewer still has (Night Ops' and Daybreak's build)
};
// The event's CTF (ctf.cpp): the running round's counters set to `tickets` once it knows the round plays it (its
// counters may have started before, at Conquest's count). Not a new round: the clock and the round's number kept.
void SetRoundTickets(uint8_t* base, int tickets) {
  if (!base || tickets < 1) return;
  std::lock_guard lock(g.mutex);
  int set = 0;
  for (uint32_t counter : g.counters) {
    if (Load32(base, counter) != kCounterVtable) continue;
    const uint32_t data = Load32(base, counter + 20);
    if (!Plausible(data)) continue;
    Store32(base, data + 136, uint32_t(tickets));
    StoreF(base, counter + 132, float(tickets));
    for (OwnCount& o : g_own)
      if (o.data == data) o.written = tickets;
    ++set;
  }
  if (set) g_tickets_now = tickets;
  REXLOG_INFO("BF match rules: the round's tickets {} for each team ({} counters; Capture the Flag's captures)", tickets, set);
}

MatchClock CurrentMatchClock() {
  MatchClock c;
  // The count this round's counters were given (automatic tickets differ from map to map); before a round's counters
  // are made, the owner's count if they chose one, else 0 (the players' own level).
  const int now = g_tickets_now.load(), setting = TicketsSetting();
  c.tickets = now > 0 ? now : std::max(setting, 0);
  c.time_limit = int(std::lround(LimitSeconds() / 60.0));
  c.seconds_left = g_seconds_left.load();
  c.round = g_round.load();
  c.left = g_left.load();
  return c;
}

// A round's end (server_rotation.cpp RoundOver): the clock stops.
void MatchRulesRoundOver() {
  std::lock_guard lock(g.mutex);
  if (g.running) REXLOG_INFO("BF match rules: the round is over");
  g.running = false;
  g_seconds_left = -1.0f;
}

// How far a round has gone, for the server's host (TekRantGaming, 20 Nov 2026, Night Ops: "the games tickets are used
// to start the weather so when the game has reached its halfway point the rain should start"): each second, the round's
// number and the tickets the team with fewer left still has, over its count at the round's start (1 at the start, 0
// when a team is out), into <user data>/match.txt as "<round> <left>", which gmhost.py --match-file reads. Written only
// when it changes; a round with no counters running writes nothing. Third (24 Nov 2026): each team's tickets at the
// round's start, which gmhost.py tells the players' games for their HUD's ticket bars (automatic tickets, a count
// chosen by the server's owner). Fourth and fifth (9 Dec 2026): the time limit in minutes (0: none) and the round's
// seconds left (-1: none), which gmhost.py tells the players' games for the time above the ticket bars; it had sent
// "not told" since 19 Nov, so a dedicated server's players never saw a round's time (a hosted match's did, gm_host.cpp).
// With a limit the line changes each second; the log line below only when its first three values do.
void WriteMatchProgress(uint8_t* base) {
  static Clock::time_point next{};
  static std::string written, logged;
  const auto now = Clock::now();
  if (now < next) return;
  next = now + std::chrono::seconds(1);
  std::vector<uint32_t> counters;
  {
    std::lock_guard lock(g.mutex);
    if (!g.running) return;
    counters = g.counters;
  }
  double left = 1.0;
  int found = 0, most = 0;
#if defined(BF_DEV_TOOLS)
  // Ours: BF_DEV_BOT_TRACE=1: each side's tickets every ten seconds (scripts/r2d/conquest_rounds.py).
  static const bool trace = std::getenv("BF_DEV_BOT_TRACE") != nullptr;
  static Clock::time_point said{};
  if (trace && now - said > std::chrono::seconds(10)) {
    std::string both;
    for (uint32_t c : counters)
      if (const uint32_t data = Load32(base, c) == kCounterVtable ? Load32(base, c + 20) : 0; Plausible(data))
        both += fmt::format(" {}={:.0f}", Load32(base, data + 156), Load32(base, c + 140) != 0 ? 0.0f : std::max(0.0f, LoadF(base, c + 132)));
    REXLOG_INFO("BF match rules: tickets{}", both);
    said = now;
  }
#endif
  for (uint32_t c : counters) {
    if (Load32(base, c) != kCounterVtable) continue;
    const uint32_t data = Load32(base, c + 20);
    const double start = Plausible(data) ? double(Load32(base, data + 136)) : 0.0;
    if (start <= 0) continue;
    most = std::max(most, int(start));
    const double t = Load32(base, c + 140) != 0 ? 0.0 : std::max(0.0, double(LoadF(base, c + 132)));
    left = std::min(left, std::clamp(t / start, 0.0, 1.0));
    ++found;
  }
  if (!found) return;
  if (bf::reborn::rush::on()) left = bf::reborn::rush::round_left();  // ours: by its bases, its tickets are full again after each
  g_left = float(left);  // the game's own host (gm_host.cpp) reads it here; gmhost.py from match.txt
  const std::filesystem::path dir = REXCVAR_GET(user_data_root);
  if (dir.empty()) return;
  char progress[48], line[96];
  std::snprintf(progress, sizeof(progress), "%u %.3f %d", g_round.load(), left, most);
  std::snprintf(line, sizeof(line), "%s %d %.0f\n", progress, int(std::lround(LimitSeconds() / 60.0)),
                std::ceil(double(g_seconds_left.load())));
  if (written == line) return;
  if (!bf::reborn::tick_files::write_text(dir / "match.txt", line)) return;
  written = line;
  if (logged == progress) return;
  logged = progress;
  REXLOG_INFO("BF match rules: round {}, the team with fewer tickets has {:.0f}% of its count left ({} counters)",
              g_round.load(), left * 100, found);
}

bool RotationChanging();             // ours: server_rotation.cpp
bool OnlySidesChange();              // ours: the same
void RotationNextNow();              // ours: server_rotation.cpp
bool RequestMapSkip(const std::string& who);

// Ours: a match's admin ends the match (F9, "Skip to the next map"): it ends as at the time limit, the team with fewer
// tickets loses, equal ones are a draw. The rotation then loads its next map with everybody in it, as after any round.
// Asked by the host in this program (gm_host.cpp), or by gmhost.py in <user data>/skip_map.txt ("<number> <who>").
namespace {
std::atomic<bool> g_skip_wanted{false}, g_skip_coming{false};
Clock::time_point g_skip_at{};  // (the server's thread only, as all below)
bool g_skip_forced = false;

void SkipFile() {
  static Clock::time_point looked{};
  static bool first = true;
  static std::string seen;
  if (Clock::now() - looked < std::chrono::milliseconds(500)) return;
  looked = Clock::now();
  const std::filesystem::path dir = REXCVAR_GET(user_data_root);
  if (dir.empty()) return;
  const std::string now = bf::reborn::tick_files::read(dir / "skip_map.txt");
  if (now == seen && !first) return;
  const bool old = first;  // (what lies there as the server starts was for its earlier run)
  first = false, seen = now;
  if (!old && !now.empty()) RequestMapSkip("the host");
}

void SkipTick(PPCContext& ctx, uint8_t* base) {
  SkipFile();
  if (g_skip_coming && !g_skip_wanted && !g_skip_forced && !RotationChanging() &&
      Clock::now() - g_skip_at > std::chrono::seconds(8)) {
    g_skip_forced = true;
    REXLOG_WARN("BF match rules: the skipped match did not end by its tickets: the next map at once");
    RotationNextNow();
  }
  if (!g_skip_wanted.exchange(false)) return;
  g_skip_at = Clock::now(), g_skip_forced = false;
  std::vector<uint32_t> counters;
  {
    std::lock_guard lock(g.mutex);
    if (g.running) counters = g.counters;
    g.ended = true;
  }
  if (bf::reborn::rush::on() && bf::reborn::rush::skip_round()) return;  // ours
  // The Christmas event's rounds end by their own rules.
  if (xmas_boss::SkipRound(ctx, base) || xmas_coral::TimeUp(ctx, base) || xmas_presents::TimeUp(ctx, base)) return;
  struct Left {
    uint32_t counter;
    float tickets;
  };
  std::vector<Left> live;
  for (uint32_t c : counters)
    if (Load32(base, c) == kCounterVtable && Load32(base, c + 140) == 0) live.push_back({c, LoadF(base, c + 132)});
  if (live.empty()) {
    g_skip_forced = true;
    REXLOG_INFO("BF match rules: the match is skipped before it ran: the next map at once");
    return RotationNextNow();
  }
  float fewest = live[0].tickets, most = live[0].tickets;
  for (const Left& l : live) fewest = std::min(fewest, l.tickets), most = std::max(most, l.tickets);
  REXLOG_INFO("BF match rules: the match is skipped at {:.0f} to {:.0f} tickets{}", most, fewest,
              fewest == most ? ": a draw" : "");
  bf1943::ctf::AllowTicketChange(true);
  for (const Left& l : live) {
    if (l.tickets != fewest) continue;
    PPCContext call = ctx;
    call.r3.u64 = l.counter;
    call.f1.f64 = 0.0;
    sub_82335388(call, base);
  }
  bf1943::ctf::AllowTicketChange(false);
}
}  // namespace

bool MapSkipComing() { return g_skip_coming.load() || RotationChanging(); }
bool RequestMapSkip(const std::string& who) {
  // Rush, the pause between its two rounds: the map is left without the second one, and nothing has to be ended for it.
  const bool half_time = OnlySidesChange();
  if ((RotationChanging() && !half_time) || g_skip_coming.exchange(true)) return false;
  if (!half_time) g_skip_wanted = true;
  REXLOG_INFO("BF match rules: {} skips this match", who.empty() ? "an admin" : who);
  return true;
}
bool MapSkipped() { return g_skip_coming.load(); }
void MapSkipDone() { g_skip_coming = false; }

// The server's tick (server_rotation.cpp): the time limit, and the round's progress for the host.
void MatchRulesTick(PPCContext& ctx, uint8_t* base) {
  SkipTick(ctx, base);
  WriteMatchProgress(base);
  const double limit = LimitSeconds();
  std::vector<uint32_t> counters;
  {
    std::lock_guard lock(g.mutex);
    if (!g.running || limit <= 0) {
      g_seconds_left = -1.0f;
      return;
    }
    const double elapsed = std::chrono::duration<double>(Clock::now() - g.round_start).count();
    g_seconds_left = float(std::max(0.0, limit - elapsed));
    if (elapsed < limit || g.ended) return;
    counters = g.counters;
  }
  // Ours: Rush at its time limit: the defenders have held, but not while a station is armed.
  if (bf::reborn::rush::on() && bf::reborn::rush::time_up()) {
    std::lock_guard lock(g.mutex);
    g.ended = true;
    return;
  }
  // Santa's Air Raid decides by its points, not the tickets (it ends the round itself).
  if (xmas_coral::TimeUp(ctx, base) || xmas_presents::TimeUp(ctx, base)) {
    std::lock_guard lock(g.mutex);
    g.ended = true;
    return;
  }
  // Time is up: the team with fewer tickets loses the rest.
  uint32_t loser = 0;
  float fewest = 0, most = 0;
  int found = 0;
  for (uint32_t c : counters) {
    if (Load32(base, c) != kCounterVtable || Load32(base, c + 140) != 0) continue;
    const float t = LoadF(base, c + 132);
    if (!found || t < fewest) fewest = t, loser = c;
    if (!found || t > most) most = t;
    ++found;
  }
  if (found < 2) return;  // a team already out: the game ends the round itself
  if (fewest == most && bf1943::ctf::EventRound()) {
    // The event's Capture the Flag (TekRantGaming, 14 Dec 2026: "A draw at 15:00"): equal captures at the time, a
    // draw: both teams' tickets to 0 in the same tick (as Present Run's draw).
    REXLOG_INFO("BF match rules: time is up ({:.0f} min) with equal captures ({:.0f} left each): a draw", limit / 60, most);
    {
      std::lock_guard lock(g.mutex);
      g.ended = true;
    }
    bf1943::ctf::AllowTicketChange(true);
    for (uint32_t c : counters) {
      if (Load32(base, c) != kCounterVtable || Load32(base, c + 140) != 0) continue;
      PPCContext call = ctx;
      call.r3.u64 = c;
      call.f1.f64 = 0.0;
      sub_82335388(call, base);
    }
    bf1943::ctf::AllowTicketChange(false);
    return;
  }
  if (fewest == most) {
    std::lock_guard lock(g.mutex);
    if (!g.tie_said) REXLOG_INFO("BF match rules: time is up with both teams at {:.0f} tickets: the next ticket lost decides", most);
    g.tie_said = true;
    return;
  }
  const uint32_t data = Load32(base, loser + 20);
  REXLOG_INFO("BF match rules: time is up ({:.0f} min): {} has {:.0f} tickets to {:.0f} and loses the round", limit / 60,
              TeamName(Plausible(data) ? int(Load32(base, data + 156)) : 0), fewest, most);
  {
    std::lock_guard lock(g.mutex);
    g.ended = true;
  }
  PPCContext call = ctx;
  call.r3.u64 = loser;
  call.f1.f64 = 0.0;
  bf1943::ctf::AllowTicketChange(true);  // (Capture the Flag holds every change but its own and this)
  sub_82335388(call, base);
  bf1943::ctf::AllowTicketChange(false);
}

}  // namespace bf1943

// The server's ticket counter is made (sub_8232C780(counter, ?, data)): the match's tickets.
REX_EXTERN(__imp__sub_8232C780);
REX_HOOK_RAW(sub_8232C780) {
  const uint32_t counter = ctx.r3.u32;
  __imp__sub_8232C780(ctx, base);
  if (REXCVAR_GET(server) && Load32(base, counter) == kCounterVtable) CounterStarts(base, counter, false);
}

// Its reset at a round's start (vtable +0x78): the match's tickets again (its data keeps them), the clock from now.
REX_EXTERN(__imp__sub_8232C890);
REX_HOOK_RAW(sub_8232C890) {
  const uint32_t counter = ctx.r3.u32;
  __imp__sub_8232C890(ctx, base);
  if (REXCVAR_GET(server) && Load32(base, counter) == kCounterVtable) CounterStarts(base, counter, true);
}

// Its destructor: no longer one of the round's.
REX_EXTERN(__imp__sub_82321E88);
REX_HOOK_RAW(sub_82321E88) {
  if (REXCVAR_GET(server)) {
    std::lock_guard lock(g.mutex);
    g.counters.erase(std::remove(g.counters.begin(), g.counters.end(), ctx.r3.u32), g.counters.end());
    if (g.counters.empty()) g.running = false, g_seconds_left = -1.0f, g_tickets_now = 0;  // the next level's own
  }
  __imp__sub_82321E88(ctx, base);
}

// A player's game: the HUD's ticket bars over the match's tickets (the host's, from the match's world) rather than the
// level's own count. Only for that one call: the getter is shared with other data types (sub_82468EF8's).
REX_EXTERN(__imp__sub_8222B120);
REX_HOOK_RAW(sub_8222B120) {
  const uint32_t lr = uint32_t(ctx.lr);
  __imp__sub_8222B120(ctx, base);
  if (lr != kHudInitialTicketsReturn || REXCVAR_GET(server)) return;
  const bf1943::world::Status s = bf1943::world::Current();
  if (!s.answered || s.tickets <= 0) return;
  static std::atomic<int> said{-1};
  if (said.exchange(s.tickets) != s.tickets)
    REXLOG_INFO("BF match rules: the HUD's ticket bars over the match's {} tickets (the level's {})", s.tickets, ctx.r3.u32);
  ctx.r3.u64 = uint32_t(s.tickets);
}

// Ours, for Rush (bf/reborn/rush.h): the round's counters.
namespace bf1943::match_rules {
std::vector<RoundCounter> round_counters(uint8_t* base) {
  std::vector<uint32_t> counters;
  {
    std::lock_guard lock(g.mutex);
    if (g.running) counters = g.counters;
  }
  std::vector<RoundCounter> out;
  for (uint32_t c : counters) {
    if (Load32(base, c) != kCounterVtable) continue;
    const uint32_t data = Load32(base, c + 20);
    out.push_back({c, Plausible(data) ? int(Load32(base, data + 156)) : 0, LoadF(base, c + 132), Load32(base, c + 140) != 0});
  }
  return out;
}
}  // namespace bf1943::match_rules

// The Christmas boss mode (xmas_boss.cpp): the round's counters and its number.
namespace bf1943::xmas_boss {
std::vector<Counter> RoundCounters(uint8_t* base) {
  std::vector<uint32_t> counters;
  {
    std::lock_guard lock(g.mutex);
    if (!g.running) return {};
    counters = g.counters;
  }
  std::vector<Counter> out;
  for (uint32_t c : counters) {
    if (Load32(base, c) != kCounterVtable) continue;
    const uint32_t data = Load32(base, c + 20);
    Counter k;
    k.counter = c, k.team = Plausible(data) ? int(Load32(base, data + 156)) : 0;
    k.tickets = LoadF(base, c + 132), k.out = Load32(base, c + 140) != 0;
    out.push_back(k);
  }
  return out;
}
uint32_t RoundNumber() { return g_round.load(); }
}  // namespace bf1943::xmas_boss

// Santa's Air Raid (xmas_coral.cpp): the round's clock.
namespace bf1943::xmas_coral {
double RoundElapsed() {
  std::lock_guard lock(g.mutex);
  if (!g.running) return -1.0;
  return std::chrono::duration<double>(Clock::now() - g.round_start).count();
}
}  // namespace bf1943::xmas_coral
