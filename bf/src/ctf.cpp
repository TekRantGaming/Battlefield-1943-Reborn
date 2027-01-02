// Capture the Flag (decision D322): the server's side and a player's (the rules in ctf_rules.h, the HUD in ctf_ui.cpp).
// The user, 12 Dec 2026: "BF1942 had a native CTF game mode. Could we add that to 1943? I would test it on
// Guadalcanal, with the CTF points being the USMC and JP airfields on each side of the island."
//
// The server (--bf_match_mode=ctf, which Custom Match passes; any server may set it):
//   - the flags: each team's own base, the level's capture point a team holds from the start and can never lose
//     (CapturePointEntityData, vtable 0x8205CF60: Team +0x128, UnableToChangeTeam +0x135 set, its place +0x60). On
//     Guadalcanal: CQ_MP_BASE_CANAL_ALLIED_BASE (the US airfield) and CQ_MP_BASE_CANAL_AXIS_BASE (Japan's), 790 m apart;
//   - the Conquest points stay as the level starts them (UnableToChangeTeam set on each), and the flags' bleed is off (TicketCounterEntityData's TicketLossPerMin +0xA4 and
//     TicketLossWhenLostAllBases +0xA0 made 0): players spawn at their airfield and at any point their team holds;
//   - a team's tickets are its captures still to concede: each counter starts at the captures that win
//     (match_rules.cpp), every change of a counter is held (the ticket hook, xmas_boss.cpp) but ours, and a capture
//     takes one from the flag's team through the game's own sub_82335388, which ends the round at 0 (the end of round
//     screen, the winner, the rotation's next map). The time limit (match_rules.cpp) still ends a round: the team with
//     more captures wins, a tie goes on to the next capture;
//   - the players' places: the player manager's list (game context +40, its +84..+88), each player's team (+48), name
//     (+0x18), soldier (+288) and what he controls (+312: his soldier, or his vehicle's entity), the place through the
//     game's own transform (sub_822A7BB0), ten times a second; the rules (ctf_rules.h) do the rest. Each event is
//     logged ("BF ctf: ...").
// The data objects are found by a scan of guest memory for their vtables, on a thread of its own (every 5 s until
// both flags are found, then every 20 s), as the bots find theirs.
//
// The players' games: our GameManager host (gm_host.cpp) sends HostBody to every player (comms kind 21) twice a second
// and at once on a change; comms.cpp hands it to NoteFromHost; the HUD (ctf_ui.cpp) draws it.

#include "ctf.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "bf1943_pch.h"

#include <bf/reborn/guest_walk.h>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

#include "comms.h"
#include "guest_readable.h"
#include "player_limits.h"
#include "server_stats.h"  // ours: Rush
#include "lang.h"  // ours: Rush
#include <bf/reborn/ctf_places.h>  // ours: Wake Island's and Iwo Jima's bases
#include <bf/reborn/game_letters.h>  // ours
#include <bf/reborn/rush.h>  // ours
#include <bf/reborn/tick_files.h>  // ours: the small files, off the server's tick

REXCVAR_DECLARE(bool, server);  // server_mode.cpp
REXCVAR_DECLARE(std::string, user_data_root);
REXCVAR_DECLARE(std::string, bf_gm_backend);  // empty: this program is not the players' host
REXCVAR_DEFINE_STRING(bf_match_mode, "", "BF1943/Server",
                      "The match's mode: empty or conquest, the level's own (Conquest, Air Superiority); ctf, Capture the "
                      "Flag at the two teams' bases (D322)");
REXCVAR_DEFINE_BOOL(bf_ctf_places, true, "BF1943/Server",
                    "Capture the Flag on Wake Island and Iwo Jima: bases on land, as bf/reborn/ctf_places.h has them; false: "
                    "the level's own bases, the two aircraft carriers");
REXCVAR_DEFINE_INT32(bf_ctf_captures, 3, "BF1943/Server", "Capture the Flag: the captures that win a round (1 to 99)");
REXCVAR_DEFINE_DOUBLE(bf_ctf_return_seconds, 30.0, "BF1943/Server",
                      "Capture the Flag: seconds a dropped flag lies before it goes home by itself");
REXCVAR_DEFINE_DOUBLE(bf_ctf_return_hold_seconds, 10.0, "BF1943/Server",
                      "Capture the Flag: seconds one player of the flag's own team must stay in its zone, on end, to "
                      "send it home");
REXCVAR_DEFINE_DOUBLE(bf_ctf_return_radius, 2.0, "BF1943/Server",
                      "Capture the Flag: the radius in metres of the zone around a dropped flag where its own team "
                      "returns it (0.2 to 10)");
REXCVAR_DEFINE_INT32(bf_ctf_return_speedup_percent, 100, "BF1943/Server",
                     "Capture the Flag: how much faster a flag is returned for each more of its team in its zone, in "
                     "percent (0 to 200)");
REXCVAR_DEFINE_INT32(bf_ctf_return_most, 3, "BF1943/Server",
                     "Capture the Flag: the most players of a team counted in a flag's zone for its return (1 to 16)");

REX_EXTERN(sub_822A7BB0);  // an entity's transform (4 x 4 floats, the position at +48)
REX_EXTERN(sub_82335388);  // a ticket counter's tickets (counter, f1): the network, the round's end at 0

namespace bf1943 {
bool IsBotPlayer(uint32_t player);  // bots.cpp
struct MatchClock {  // match_rules.cpp: the match's rules and the round's clock (as gm_host.cpp declares it)
  int tickets = 0;
  int time_limit = 0;
  float seconds_left = -1;
  uint32_t round = 0;
  float left = 1;
};
MatchClock CurrentMatchClock();
void SetRoundTickets(uint8_t* base, int tickets);  // match_rules.cpp
}

namespace bf1943::ctf {
namespace {

using Clock = std::chrono::steady_clock;
double NowS() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }

constexpr uint32_t kGameContext = 0x82AF56F0;
constexpr uint32_t kPointDataVtable = 0x8205CF60;   // CapturePointEntityData
constexpr uint32_t kTicketDataVtable = 0x8205CEC0;  // TicketCounterEntityData
constexpr uint32_t kCounterVtable = 0x820150A0;     // ServerTicketCounterEntity

uint32_t Load32(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
void Store32(uint8_t* base, uint32_t a, uint32_t v) {
  uint8_t* p = base + a;
  p[0] = uint8_t(v >> 24), p[1] = uint8_t(v >> 16), p[2] = uint8_t(v >> 8), p[3] = uint8_t(v);
}
float LoadF(const uint8_t* base, uint32_t a) {
  const uint32_t u = Load32(base, a);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
bool Plausible(uint32_t a) { return a >= 0x00100000u && a < 0xFFF00000u && !(a & 3); }
bool Readable(uint32_t address, uint32_t size) {
  if (!Plausible(address) || address + size < address) return false;
  auto* state = rex::system::kernel_state();
  rex::memory::Memory* memory = state ? state->memory() : nullptr;
  return memory && bf1943::GuestCommittedReadable(memory, address, size);
}
std::string GuestText(const uint8_t* base, uint32_t b, uint32_t e, size_t most = 64) {
  if (e <= b || e - b > most || !Readable(b & ~3u, ((e - (b & ~3u)) + 3) & ~3u)) return {};
  std::string s(reinterpret_cast<const char*>(base + b), e - b);
  for (char c : s)
    if (static_cast<unsigned char>(c) < 32) return {};
  return s;
}
const char* TeamName(int team) { return team == 1 ? "the US" : team == 2 ? "Japan" : "nobody"; }
const char* FlagName(int team) { return team == 1 ? "the US flag" : "the Japanese flag"; }

// Ours: what the game holds (bf/reborn/guest_walk.h), on Linux too, so a server there plays Capture the Flag as well.
template <typename Fn>
void ForEachGuestRange(const uint8_t* base, Fn&& fn) {
  bf::reborn::each_held_run(base, 0x00010000, 0x100000000ull, fn);
}

// ---- the server's state

struct Base {
  std::string name;
  float pos[3] = {};
};

struct Server {
  std::mutex mutex;  // the scan's results and the host's body; the rest is the server thread's
  // From the scan:
  std::vector<uint32_t> points, ticket_data, counters;
  Base bases[2];  // [0] the US's, [1] Japan's (name empty: not found)
  std::set<uint32_t> point_set;
  uint64_t level = 0;  // counts the levels the scan has seen (a new set of points)
  bool found = false;
  // The server thread's:
  Rules rules;
  uint64_t level_seen = 0;
  uint32_t round_seen = 0;
  int captured[2] = {};
  double step_at = 0;
  std::map<uint32_t, std::string> names;  // last seen names by player (a carrier who left)
  std::map<std::string, double> drop_asks;  // (under the mutex) the players' drop keys, by plain name, and when
  std::map<std::string, double> take_asks;  // (under the mutex) the players' use keys at a flag (kind 22), the same way
  std::map<uint32_t, double> bot_takes, bot_drops;  // the bots' own (BotWantsTake, BotWantsDrop), by player object
#if defined(BF_DEV_TOOLS)
  bool near_done = false;
#endif
  // For the host:
  uint32_t version = 0;
  std::string body;
  uint16_t event_id = 0;
  Event last{kTaken, 0, "", 0};
  bool has_event = false;
  int held = 0;
} s;

std::atomic<uint8_t*> g_base{nullptr};
std::atomic<bool> g_asked{false};
// The Christmas event's CTF (TekRantGaming, 14 Dec 2026: "Fix it so CTF works", on the official servers): gmhost.py
// (server/xmas_ctf.py) writes <user data>/ctf_mode.txt ("ctf 1", "captures N") from the events file; the server then
// plays Capture the Flag on Guadalcanal's rounds alone (its two airfields, CQ_MP_BASE_CANAL_*), Conquest on the rest.
// Its state goes to <user data>/ctf_state.bin (the host relays it as comms kind 21); the players' drop and take asks
// come back as files in <user data>/ctf_asks (kinds 22 and 23).
std::atomic<bool> g_event_wanted{false};   // ctf_mode.txt says so (read every 2 s)
std::atomic<int> g_event_captures{0};      // its captures, 0: the cvar's
// Its round's length (18 Dec 2026, TekRantGaming on the Capture the Flag Community Night server: "there should be no
// timer"): "minutes N" in ctf_mode.txt, 0 none (bf_match_time_limit's, 0 by default); no line, the event's own 15.
std::atomic<double> g_event_minutes{-1.0};
std::atomic<bool> g_event_level{false};    // this level is Guadalcanal: the event's CTF plays here
bool CvarOn() {
  const std::string m = REXCVAR_GET(bf_match_mode);
  return m == "ctf" || m == "CTF" || (REXCVAR_GET(server) && RotationRound());  // ours: or the rotation's round is one
}
// Ours: counts the rounds that the rotation began. A scan that began before one says nothing about the level after it.
std::atomic<uint32_t> g_round_change{0};
std::atomic<double> g_look_often{0};  // until then the scan looks for the new level's flags every 2 s
constexpr char kNoCtf = 5;  // ours: the host's word to the players' games that this round is another mode
std::filesystem::path EventDir() { return std::filesystem::path(REXCVAR_GET(user_data_root)); }
bool EventWanted() {
  static std::atomic<int64_t> read_at{0};
  const int64_t now = std::chrono::steady_clock::now().time_since_epoch().count();
  const int64_t last = read_at.load(std::memory_order_relaxed);
  if (last == 0 || now - last > int64_t(2'000'000'000)) {
    read_at.store(now, std::memory_order_relaxed);
    bool on = false;
    int captures = 0;
    double minutes = -1.0;
    const std::filesystem::path dir = EventDir();
    if (REXCVAR_GET(server) && !dir.empty()) {
      std::istringstream f(bf::reborn::tick_files::read(dir / "ctf_mode.txt"));
      std::string key;
      double value;
      while (f >> key >> value) {
        if (key == "ctf") on = value > 0.5;
        else if (key == "captures") captures = int(value);
        else if (key == "minutes") minutes = std::clamp(value, 0.0, 600.0);
      }
    }
    if (on != g_event_wanted.exchange(on))
      REXLOG_INFO("BF ctf: the event server's Capture the Flag is {} (ctf_mode.txt): {}", on ? "on" : "off",
                  on ? "Guadalcanal's rounds play it" : "Conquest on every map");
    g_event_captures.store(std::clamp(captures, 0, 99));
    if (minutes != g_event_minutes.exchange(minutes))
      REXLOG_INFO("BF ctf: the event server's Capture the Flag round: {}", minutes < 0.0 ? "15 minutes (the event's)"
                  : minutes == 0.0 ? "no time limit of its own" : std::to_string(minutes) + " minutes");
  }
  return g_event_wanted.load(std::memory_order_relaxed);
}
std::atomic<bool> g_allow{false};

// The scan: the capture points' data (the bases, and the Conquest points to hold), the ticket counters' data (their
// bleed) and the server's counters. Every value written is checked again before each write (the class's vtable).
void Scan(uint8_t* base) {
  const uint32_t change = g_round_change.load();  // ours
  if (!CvarOn() && !g_event_wanted.load()) {  // ours: another mode's round: nothing to look for, nothing to write
    std::lock_guard lock(s.mutex);
    s.found = false;
    return;
  }
  struct PointSeen {
    uint32_t a;
    std::string name;
    int team;
    bool fixed, shown;
    float pos[3];
  };
  std::vector<PointSeen> seen;
  std::vector<uint32_t> ticket_data, counters;
  ForEachGuestRange(base, [&](uint64_t start, uint64_t end) {
    for (uint64_t a64 = start; a64 + 0x140 <= end; a64 += 4) {
      const uint32_t a = uint32_t(a64), w = Load32(base, a);
      if (w == kPointDataVtable) {
        const uint32_t team = Load32(base, a + 0x128);
        if (team > 2 || base[a + 0x135] > 1) continue;
        PointSeen p{a, GuestText(base, Load32(base, a + 0x11C), Load32(base, a + 0x120)), int(team), base[a + 0x135] != 0,
                    base[a + 0x12E] != 0, {LoadF(base, a + 0x60), LoadF(base, a + 0x64), LoadF(base, a + 0x68)}};
        if (std::isfinite(p.pos[0]) && std::isfinite(p.pos[2])) seen.push_back(p);
      } else if (w == kTicketDataVtable) {
        const uint32_t team = Load32(base, a + 0x9C), count = Load32(base, a + 0x88);
        if (team >= 1 && team <= 2 && count >= 1 && count <= 99999) ticket_data.push_back(a);
      } else if (w == kCounterVtable) {
        const uint32_t data = Load32(base, a + 20);
        if (Plausible(data) && Load32(base, data) == kTicketDataVtable) counters.push_back(a);
      }
    }
  });
  // The bases: a point fixed to a team from the start (the level holds its data more than once: the first of a name).
  Base bases[2];
  std::set<uint32_t> point_set;
  std::vector<uint32_t> points;
  // Ours: on a level with a table of places its bases are the table's, and its free points go on being taken.
  namespace places = bf::reborn::ctf_places;
  const places::Level* table = CvarOn() ? places::wanted() : nullptr;
  for (const PointSeen& p : seen) {
    point_set.insert(p.a);
    if (table) {
      const places::Point* place = places::point_of(table, p.name);
      const places::Role role = place ? place->role : places::Role::kNone;
      if (role != places::Role::kFree) points.push_back(p.a);
      if (role == places::Role::kBase) bases[place->team - 1].name = p.name, std::memcpy(bases[place->team - 1].pos, p.pos, sizeof(p.pos));
      continue;
    }
    points.push_back(p.a);
    if (!p.fixed || (p.team != 1 && p.team != 2) || p.name.empty()) continue;
    Base& b = bases[p.team - 1];
    // A level with more than one fixed point a team: the one named a base.
    if (b.name.empty() || (b.name.find("BASE") == std::string::npos && p.name.find("BASE") != std::string::npos)) {
      b.name = p.name;
      std::memcpy(b.pos, p.pos, sizeof(b.pos));
    }
  }
  std::lock_guard lock(s.mutex);
  if (change != g_round_change.load()) return;  // ours: the next round began meanwhile
  const bool found = !bases[0].name.empty() && !bases[1].name.empty();
  // The event's CTF (ctf_mode.txt): Guadalcanal's two airfields alone; any other level stays Conquest, untouched.
  const bool canal = found && bases[0].name.find("_CANAL_") != std::string::npos &&
                     bases[1].name.find("_CANAL_") != std::string::npos;
  const bool plays = CvarOn() || (g_event_wanted.load() && canal);
  if (canal != g_event_level.exchange(canal && !CvarOn()) && g_event_wanted.load())
    REXLOG_INFO("BF ctf: {} (the event's Capture the Flag)", canal ? "Guadalcanal's airfields found: this round plays it"
                                                                  : "not Guadalcanal: Conquest here");
  if (!plays) {
    s.found = false;
    return;
  }
  if (point_set != s.point_set) {
    s.point_set = point_set;
    ++s.level;
    if (found)
      REXLOG_INFO("BF ctf: the level's flags: the US at {} ({:.1f} {:.1f} {:.1f}), Japan at {} ({:.1f} {:.1f} {:.1f}); {} "
                  "capture point data held as they start, {} ticket counter data without bleed",
                  bases[0].name, bases[0].pos[0], bases[0].pos[1], bases[0].pos[2], bases[1].name, bases[1].pos[0],
                  bases[1].pos[1], bases[1].pos[2], points.size(), ticket_data.size());
    else if (!seen.empty())
      REXLOG_WARN("BF ctf: this level has no fixed base for each team ({} capture points): no Capture the Flag here",
                  seen.size());
  }
  s.points = points, s.ticket_data = ticket_data, s.counters = counters, s.found = found;
  s.bases[0] = bases[0], s.bases[1] = bases[1];
  // Conquest held (the points as the level starts them) and the bleed off.
  for (uint32_t a : s.points)
    if (Load32(base, a) == kPointDataVtable) base[a + 0x135] = 1;
  for (uint32_t a : s.ticket_data)
    if (Load32(base, a) == kTicketDataVtable) Store32(base, a + 0xA4, 0), Store32(base, a + 0xA0, 0);
}

void Scanner() {
  for (;;) {
    if (uint8_t* base = g_base.load()) Scan(base);
    bool found;
    {
      std::lock_guard lock(s.mutex);
      found = s.found;
    }
    for (int i = 0; i < (found ? 40 : 10) && !g_asked.exchange(false); ++i) {
      if (i >= 4 && NowS() < g_look_often.load()) break;  // ours
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
  }
}

bool Position(PPCContext& outer, uint8_t* base, uint32_t entity, float out[3], float fwd[3] = nullptr) {
  PPCContext call = outer;
  call.r3.u64 = entity;
  sub_822A7BB0(call, base);
  const uint32_t m = call.r3.u32;
  if (!Readable(m, 64)) return false;
  for (int i = 0; i < 3; ++i) out[i] = LoadF(base, m + 48 + 4 * i);
  if (fwd)  // the third row, the way it faces (BF_DEV_CTF_NEAR's "ahead")
    for (int i = 0; i < 3; ++i) {
      const float v = LoadF(base, m + 32 + 4 * i);
      fwd[i] = std::isfinite(v) ? v : 0.0f;
    }
  return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
}

// A vehicle's class (its data, +0x14; the class at +0x80, an object whose name comes first, as bots.cpp KindOf reads
// it: "Medium_Tank", "Light_Jeep", "Light_Boat", "Aircraft_Airframe", "Stationary_Metal" for the air raid's bunker)
// and name (+0xC), kept by its data. A stationary gun's one seat is a gunner's, not a driver's (the user, 14 Dec 2026:
// the carrier may take "passenger or gunner seats, but cannot drive").
struct VehicleClass {
  std::string name, cls;
  bool stationary = false;
};
std::string DataName(const uint8_t* base, uint32_t at) {
  std::string out;
  if (!at || !Readable(at & ~3u, 48)) return out;
  for (uint32_t i = 0; i < 40; ++i) {
    const char ch = char(base[at + i]);
    if (!ch) break;
    out += std::isprint(static_cast<unsigned char>(ch)) ? ch : '_';
  }
  return out;
}
const VehicleClass& ClassOf(const uint8_t* base, uint32_t vehicle) {
  static std::map<uint32_t, VehicleClass> known;
  static const VehicleClass none;
  const uint32_t data = Readable(vehicle, 0x18) ? Load32(base, vehicle + 0x14) : 0;
  if (!Readable(data, 0x84)) return none;
  const auto it = known.find(data);
  if (it != known.end()) return it->second;
  VehicleClass k;
  k.name = DataName(base, Load32(base, data + 0xC));
  const uint32_t cls = Load32(base, data + 0x80);
  k.cls = Readable(cls, 4) ? DataName(base, Load32(base, cls)) : std::string();
  if (k.cls.empty()) k.cls = DataName(base, cls);
  k.stationary = k.cls.rfind("Stationary", 0) == 0 || k.cls.rfind("stationary", 0) == 0;
  return known.emplace(data, k).first->second;
}

// The players on the server and where each is (the dead and the not yet spawned are not alive).
std::vector<Who> ReadPlayers(PPCContext& ctx, uint8_t* base, std::vector<uint32_t>* soldiers = nullptr,
                             std::map<uint32_t, uint32_t>* vehicles = nullptr) {
  std::vector<Who> out;
  if (!(Load32(base, 0x82AF574C) & 1)) return out;  // the game context not made yet
  const uint32_t manager = Load32(base, kGameContext + 40);
  if (!Readable(manager, 128)) return out;
  const uint32_t begin = Load32(base, manager + 84), end = Load32(base, manager + 88);
  if (begin >= end || end - begin > uint32_t(kPlayerListLimit) * 4 || !Readable(begin, end - begin)) return out;
  for (uint32_t at = begin; at < end; at += 4) {
    const uint32_t p = Load32(base, at);
    if (!Readable(p, 0x140)) continue;
    Who w;
    w.id = p;
    w.name = GuestText(base, Load32(base, p + 0x18), Load32(base, p + 0x1C));
    const uint32_t team = Load32(base, p + 48);
    w.team = team <= 2 ? int(team) : 0;
    w.bot = IsBotPlayer(p);
    const uint32_t soldier = Load32(base, p + 288), ctl = Load32(base, p + 312);
    if (soldier && Readable(soldier, 0x140)) {
      const uint32_t at_entity = ctl && Readable(ctl, 0x20) ? ctl : soldier;
      w.alive = Position(ctx, base, at_entity, w.pos, w.fwd);
      // In a vehicle (what he controls is not his soldier): its first seat's player (ServerVehicleEntity's seats at
      // +144, each entry's player at +284, as bots.cpp reads them) is the driver or pilot; a stationary gun's one
      // seat is its gunner's (ClassOf).
      if (ctl && ctl != soldier && Readable(ctl, 0x100)) {
        w.seated = true;
        const uint32_t seats = Load32(base, ctl + 144);
        const uint32_t first = Readable(seats, 4) ? Load32(base, seats) : 0;
        w.driving = Readable(first, 288) && Load32(base, first + 284) == p && !ClassOf(base, ctl).stationary;
        if (vehicles) (*vehicles)[p] = ctl;
      }
    }
    if (soldiers) soldiers->push_back(w.alive ? soldier : 0);
    out.push_back(std::move(w));
  }
  return out;
}

void Rebuild();  // below (under s.mutex)

// A capture: one ticket off the flag's team, through the game's own call (the network, the round's end at 0).
void TakeTicket(PPCContext& ctx, uint8_t* base, int team) {
  std::vector<uint32_t> counters;
  {
    std::lock_guard lock(s.mutex);
    counters = s.counters;
  }
  for (uint32_t c : counters) {
    if (Load32(base, c) != kCounterVtable) continue;
    const uint32_t data = Load32(base, c + 20);
    if (!Plausible(data) || Load32(base, data) != kTicketDataVtable || int(Load32(base, data + 0x9C)) != team) continue;
    const float now = LoadF(base, c + 132);
    PPCContext call = ctx;
    call.r3.u64 = c;
    call.f1.f64 = std::max(0.0, double(now) - 1.0);
    AllowTicketChange(true);
    sub_82335388(call, base);
    AllowTicketChange(false);
    REXLOG_INFO("BF ctf: {} has {:.0f} ticket(s) left (a capture against it)", TeamName(team), std::max(0.0f, now - 1.0f));
    return;
  }
  REXLOG_WARN("BF ctf: no ticket counter of {} found for the capture", TeamName(team));
}

void Rebuild() {
  // The players' state: version, captures to win, each team's captures, the two flags (each with its return's
  // countdown and how far its own team has returned it), the last event.
  std::string b;
  auto u8 = [&](int v) { b += char(uint8_t(v)); };
  auto u16 = [&](uint32_t v) { b += char(uint8_t(v >> 8)), b += char(uint8_t(v)); };
  auto f32 = [&](float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    u16(u >> 16), u16(u & 0xFFFF);
  };
  auto text = [&](const std::string& t) {
    const std::string c = t.substr(0, 64);
    u8(int(c.size()));
    b += c;
  };
  u8(4);
  u8(std::clamp(Captures(), 1, 99));
  u8(int(std::lround(std::clamp(s.rules.return_reach, 0.0f, 25.0f) * 10.0f)));  // the return zone, decimetres
  u8(std::min(s.captured[0], 255)), u8(std::min(s.captured[1], 255));
  const double now = NowS();
  for (const Flag& f : s.rules.flags) {
    u8(f.team), u8(f.state);
    for (float v : f.pos) f32(v);
    const double left = f.state == kDropped ? std::max(0.0, s.rules.return_seconds - (now - f.dropped_at)) : 0.0;
    u16(uint32_t(std::min(left * 10.0, 65535.0)));
    u8(int(std::lround(f.ReturnProgress() * 100.0f)));
    u8(f.state == kDropped ? std::min(f.returners, 255) : 0);
    u8(f.state == kCarried && f.carrier_seated ? 1 : 0);  // (version 4) his carrier sits in a vehicle or a gun
    text(f.carrier_name);
  }
  u16(s.has_event ? s.event_id : 0);
  u8(s.last.kind), u8(s.last.flag_team), u8(s.last.team);
  text(s.last.name);
  // Ours, after all that 0.4.8.14's games read: which flags a bot carries (a real team mate may take them off it), and
  // whether the level goes by the table of places, and whether every round here is Capture the Flag (the event's is not).
  u8((s.rules.flags[0].state == kCarried && s.rules.flags[0].carrier_bot ? 1 : 0) |
     (s.rules.flags[1].state == kCarried && s.rules.flags[1].carrier_bot ? 2 : 0) | (REXCVAR_GET(bf_ctf_places) ? 4 : 0) | (CvarOn() ? 8 : 0));
  if (b != s.body) s.body = b, ++s.version;
}

}  // namespace

bool On() { return CvarOn() || (g_event_level.load(std::memory_order_relaxed) && EventWanted()); }
int Captures() {
  const int event = g_event_captures.load(std::memory_order_relaxed);
  return std::clamp(!CvarOn() && event > 0 ? event : int(REXCVAR_GET(bf_ctf_captures)), 1, 99);
}

bool EventRound() { return !CvarOn() && g_event_level.load(std::memory_order_relaxed) && EventWanted(); }
double EventMinutes() { return g_event_minutes.load(std::memory_order_relaxed); }

void LevelChange() {
  if (!g_event_level.exchange(false)) return;
  std::lock_guard lock(s.mutex);
  s.found = false;
  g_asked = true;
  REXLOG_INFO("BF ctf: the level changes: the event's Capture the Flag waits for Guadalcanal's airfields again");
}

// Ours: the rotation's next round is about to load, or the first one runs. Its mode is known now: the state that the
// players' games get is the new round's at once, so they know the mode before they make their level.
void RoundChange() {
  const bool on = CvarOn();
  std::string body;
  {
    std::lock_guard lock(s.mutex);
    g_round_change.fetch_add(1);
    g_look_often.store(NowS() + 60.0);
    s.found = false;
    s.point_set.clear(), s.points.clear(), s.ticket_data.clear(), s.counters.clear();
    s.drop_asks.clear(), s.take_asks.clear();
    if (on) {
      for (int t = 0; t < 2; ++t) s.rules.flags[t].team = t + 1;
      s.rules.Reset();
      s.captured[0] = s.captured[1] = 0, s.has_event = false;
      Rebuild();
      body = s.body;
    } else if (RotationHasRounds()) {
      body = kNoCtf;
    }
  }
  // The players' host is a program of its own (gmhost.py): the same through its file.
  const std::filesystem::path dir = EventDir();
  if (dir.empty() || !REXCVAR_GET(bf_gm_backend).empty()) return;
  if (!body.empty()) {
    bf::reborn::tick_files::write_bytes(dir / "ctf_state.bin", body);
  } else {
    std::error_code ec;
    std::filesystem::remove(dir / "ctf_state.bin", ec);
  }
}

bool HoldsTicketChange() {
  if (!On() || g_allow.load(std::memory_order_relaxed)) return false;
  const int held = ++s.held;  // (the server's thread only)
  if (held <= 5 || held % 200 == 0) REXLOG_INFO("BF ctf: a ticket change held ({} so far): only captures count", held);
  return true;
}
void AllowTicketChange(bool allow) { g_allow.store(allow, std::memory_order_relaxed); }

namespace {
// The players' asks from gmhost.py (EventFiles), on the thread of the files.
void ReadAsks() {
  if (!CvarOn() && !EventWanted()) return;
  std::error_code ec;
  const std::filesystem::path inbox = EventDir() / "ctf_asks";
  if (!std::filesystem::is_directory(inbox, ec)) return;
  int n = 0;
  for (const auto& e : std::filesystem::directory_iterator(inbox, ec)) {
    if (++n > 64) break;
    if (e.path().extension() != ".txt") continue;
    std::string what, name;
    {
      std::ifstream f(e.path());
      std::getline(f, what, '\t');
      std::getline(f, name);
    }
    std::filesystem::remove(e.path(), ec);
    if (name.empty()) continue;
    if (what == "drop") AskedToDrop(name);
    else if (what == "take") AskedToTake(name);
  }
}

// The event's files (EventWanted): the players' asks from gmhost.py in, the state out (every 100 ms, the body as the
// players' games read it from our own host).
void EventFiles(double now) {
  static double written_at = 0;
  static uint32_t written = 0;
  const std::filesystem::path dir = EventDir();
  if (dir.empty()) return;
  bf::reborn::tick_files::repeat(ReadAsks, std::chrono::milliseconds(100));
  uint32_t version = 0;
  const std::string body = HostBody(&version);
  if (body.empty() || (version == written && now - written_at < 1.0)) return;
  written = version, written_at = now;
  bf::reborn::tick_files::write_bytes(dir / "ctf_state.bin", body);
}
}  // namespace

void ServerTick(PPCContext& ctx, uint8_t* base) {
  if (!REXCVAR_GET(server) || !(CvarOn() || EventWanted())) return;
  if (!g_base.exchange(base)) {
    REXLOG_INFO("BF ctf: Capture the Flag on this server: {} captures win, a dropped flag goes home after {:.0f} s "
                "or {:.0f} s of one of its team within {:.1f} m ({}% faster for each more, up to {})",
                Captures(), REXCVAR_GET(bf_ctf_return_seconds), REXCVAR_GET(bf_ctf_return_hold_seconds),
                REXCVAR_GET(bf_ctf_return_radius), REXCVAR_GET(bf_ctf_return_speedup_percent),
                REXCVAR_GET(bf_ctf_return_most));
    std::thread(Scanner).detach();
  }
  const double now = NowS();
  if (now - s.step_at < 0.1) return;
  s.step_at = now;
  Base bases[2];
  uint64_t level;
  bool found;
  {
    std::lock_guard lock(s.mutex);
    bases[0] = s.bases[0], bases[1] = s.bases[1], level = s.level, found = s.found;
  }
  if (!found || !On()) return;
  // Ours: also with --bf_match_mode=ctf when no host of this program tells the players (the server packages' host is a
  // program of its own, gmhost.py): without the files nobody saw a flag there and no key reached the server.
  if (!CvarOn() || REXCVAR_GET(bf_gm_backend).empty()) EventFiles(now);
  s.rules.return_seconds = std::clamp(double(REXCVAR_GET(bf_ctf_return_seconds)), 3.0, 600.0);
  s.rules.return_hold = std::clamp(double(REXCVAR_GET(bf_ctf_return_hold_seconds)), 0.5, 120.0);
  s.rules.return_reach = float(std::clamp(double(REXCVAR_GET(bf_ctf_return_radius)), 0.2, 10.0));
  s.rules.return_speedup = float(std::clamp(REXCVAR_GET(bf_ctf_return_speedup_percent), 0, 200)) / 100.0f;
  s.rules.return_most = std::clamp(REXCVAR_GET(bf_ctf_return_most), 1, 16);
  // A new level, or a new round: both flags home, no captures yet.
  const uint32_t round = CurrentMatchClock().round;
  if (level != s.level_seen || round != s.round_seen) {
    s.level_seen = level, s.round_seen = round;
    for (int t = 0; t < 2; ++t) {
      s.rules.flags[t].team = t + 1;
      std::memcpy(s.rules.flags[t].home, bases[t].pos, sizeof(bases[t].pos));
    }
    s.rules.Reset();
    s.captured[0] = s.captured[1] = 0;
    REXLOG_INFO("BF ctf: round {}: both flags at home, 0 captures each", round);
    // The event's CTF: the round's counters may have started before Guadalcanal's airfields were found (Conquest's
    // tickets): each team's to the captures that win, now.
    if (!CvarOn()) SetRoundTickets(base, Captures());
#if defined(BF_DEV_TOOLS)
    s.near_done = false;
#endif
  }
  std::map<uint32_t, uint32_t> vehicles;  // each seated player's vehicle
  std::vector<Who> players = ReadPlayers(ctx, base, nullptr, &vehicles);
  for (const Who& w : players)
    if (!w.name.empty()) s.names[w.id] = w.name;
  {
    // The players' drop keys (a game asks twice: one ask in 2 s counts).
    std::lock_guard lock(s.mutex);
    for (auto it = s.drop_asks.begin(); it != s.drop_asks.end();) {
      if (now - it->second > 2.0) {
        it = s.drop_asks.erase(it);
        continue;
      }
      bool used = false;
      for (Who& w : players)
        if (comms::PlainName(w.name) == it->first) {
          for (const Flag& f : s.rules.flags)
            if (f.state == kCarried && f.carrier == w.id) w.wants_drop = used = true;
        }
      it = used ? s.drop_asks.erase(it) : std::next(it);
    }
    // The players' use keys at a flag (the user, 14 Dec 2026: "we need a prompt with the use key to take or pickup
    // the flag"): an ask holds for a second, so a player still stepping into reach takes it (a game asks twice).
    for (auto it = s.take_asks.begin(); it != s.take_asks.end();) {
      if (now - it->second > 1.0) {
        it = s.take_asks.erase(it);
        continue;
      }
      for (Who& w : players)
        if (comms::PlainName(w.name) == it->first) w.wants_take = true;
      ++it;
    }
  }
  for (Who& w : players) {
    if (!w.bot) continue;
    if (const auto it = s.bot_takes.find(w.id); it != s.bot_takes.end()) w.wants_take = now - it->second <= 1.0;
    if (const auto it = s.bot_drops.find(w.id); it != s.bot_drops.end()) w.wants_drop = now - it->second <= 1.0;
  }
  s.bot_drops.clear();
  std::erase_if(s.bot_takes, [&](const auto& ask) { return now - ask.second > 1.0; });
  static std::map<uint32_t, int> was_seat;  // 0 on foot, 1 a gunner's or passenger's seat, 2 driving
  for (const Who& w : players) {
    bool carrying = false;
    for (const Flag& f : s.rules.flags) carrying = carrying || (f.state == kCarried && f.carrier == w.id);
    const int seat = w.driving ? 2 : w.seated ? 1 : 0;
    if (carrying && seat && seat != was_seat[w.id]) {
      const auto v = vehicles.find(w.id);
      const VehicleClass& k = v != vehicles.end() ? ClassOf(base, v->second) : VehicleClass{};
      REXLOG_INFO("BF ctf: {} with the flag in {} of '{}' (class '{}'){}", w.name,
                  seat == 2 ? "the driver's seat" : "a gunner's or passenger's seat", k.name, k.cls,
                  seat == 2 ? ": it drops there" : ": kept, on his back");
    }
    if (carrying && w.wants_drop) REXLOG_INFO("BF ctf: {} dropped the flag by the key", w.name);
    was_seat[w.id] = seat;
  }
#if defined(BF_DEV_TOOLS)
  // BF_DEV_CTF_NEAR=<m> (tests): the first human player seen alive has his team's flag moved to his feet and the
  // other's that far ahead of him, so a scripted walk takes, carries and captures. BF_DEV_CTF_NEAR_TEAM=<1|2>: only once
  // he is on that team and at its base (after the pause's Change Team: Japan's soldier with the US flag).
  if (static const char* near_m = std::getenv("BF_DEV_CTF_NEAR"); near_m && *near_m && !s.near_done) {
    static const char* near_team = std::getenv("BF_DEV_CTF_NEAR_TEAM");
    for (const Who& w : players) {
      if (!w.alive || IsBotPlayer(w.id) || (w.team != 1 && w.team != 2)) continue;
      if (near_team && (*near_team == '1' || *near_team == '2')) {
        if (w.team != *near_team - '0') continue;
        // (Spawned at that team's base: the switch comes while he still stands at the other's, run ctfjp2.)
        const float* home = s.rules.Of(w.team).home;
        const float hx = w.pos[0] - home[0], hz = w.pos[2] - home[2];
        if (hx * hx + hz * hz > 120.0f * 120.0f) continue;
      }
      PPCContext call = ctx;
      const uint32_t soldier = Load32(base, w.id + 288);
      call.r3.u64 = soldier;
      sub_822A7BB0(call, base);
      const uint32_t m = call.r3.u32;
      float fx = Readable(m, 64) ? LoadF(base, m + 32) : 0.0f, fz = Readable(m, 64) ? LoadF(base, m + 40) : 1.0f;
      const float len = std::sqrt(fx * fx + fz * fz);
      if (len < 1e-3f) fx = 0, fz = 1;
      else fx /= len, fz /= len;
      const float ahead = float(std::atof(near_m));
      Flag& own = s.rules.Of(w.team);
      Flag& other = s.rules.Of(3 - w.team);
      // Ours, BF_DEV_CTF_OWN_KEPT=1: his own flag stays at its base, so he scores at the real pole.
      static const char* kept = std::getenv("BF_DEV_CTF_OWN_KEPT");
      if (!kept || *kept != '1') std::memcpy(own.home, w.pos, sizeof(w.pos));
      other.home[0] = w.pos[0] + fx * ahead, other.home[1] = w.pos[1], other.home[2] = w.pos[2] + fz * ahead;
      s.rules.Reset();
      s.near_done = true;
      // BF_DEV_CTF_OWN_DROPPED=<m> (tests of the return): his own flag lies that far in front of him, as if dropped.
      if (const char* dropped = std::getenv("BF_DEV_CTF_OWN_DROPPED"); dropped && *dropped) {
        const float m_ahead = float(std::atof(dropped));
        own.state = kDropped, own.dropped_at = now;
        own.pos[0] = w.pos[0] + fx * m_ahead, own.pos[1] = w.pos[1], own.pos[2] = w.pos[2] + fz * m_ahead;
        REXLOG_INFO("BF ctf: test (BF_DEV_CTF_OWN_DROPPED): {}'s flag lies {:.1f} m in front of him", TeamName(w.team),
                    m_ahead);
      }
      REXLOG_INFO("BF ctf: test (BF_DEV_CTF_NEAR): {}'s flag at {} ({:.1f} {:.1f} {:.1f}), the other {:.0f} m ahead "
                  "({:.1f} {:.1f} {:.1f})", TeamName(w.team), w.name, own.home[0], own.home[1], own.home[2], ahead,
                  other.home[0], other.home[1], other.home[2]);
      break;
    }
  }
  // Ours, BF_DEV_CTF_BOT_CARRIES=1 (tests of the prompt at a bot): until a real player has it, the other team's flag is
  // with whichever bot of his team is nearest to the first real player. =2: the rules see that bot 2 m in front of him.
  if (static const char* bot = std::getenv("BF_DEV_CTF_BOT_CARRIES"); bot && (*bot == '1' || *bot == '2')) {
    static bool taken = false;
    for (const Who& w : players) {
      if (!w.alive || w.bot || (w.team != 1 && w.team != 2)) continue;
      Flag& other = s.rules.Of(3 - w.team);
      taken = taken || (other.state == kCarried && !other.carrier_bot);
      const Who* near_bot = nullptr;
      float best = 60.0f * 60.0f;
      for (const Who& b : players) {
        const float dx = b.pos[0] - w.pos[0], dz = b.pos[2] - w.pos[2], d = dx * dx + dz * dz;
        if (b.alive && b.bot && b.team == w.team && !b.seated && !b.driving && d < best) near_bot = &b, best = d;
      }
      if (taken || !near_bot) break;
      if (*bot == '2') {
        const float away[3] = {w.pos[0] + 2 * w.fwd[0], w.pos[1], w.pos[2] + 2 * w.fwd[2]};
        std::memcpy(const_cast<Who*>(near_bot)->pos, away, sizeof(away));
      }
      if (other.state == kCarried && other.carrier == near_bot->id) break;
      other.state = kCarried, other.carrier = near_bot->id, other.carrier_name = near_bot->name, other.carrier_bot = true;
      for (int i = 0; i < 3; ++i) other.pos[i] = near_bot->pos[i];
      REXLOG_INFO("BF ctf: test (BF_DEV_CTF_BOT_CARRIES): {} carries the flag, {:.1f} m from {}", near_bot->name, std::sqrt(best), w.name);
      break;
    }
  }
#endif
  const std::vector<Event> events = s.rules.Step(now, players);
  static int zone_said[2] = {0, 0};
  for (int t = 0; t < 2; ++t) {
    const Flag& f = s.rules.flags[t];
    const int n = f.state == kDropped ? f.returners : 0;
    if (n != zone_said[t])
      REXLOG_INFO("BF ctf: {} of its team in {}'s zone ({:.0f}% returned)", n, FlagName(f.team),
                  f.ReturnProgress() * 100.0f);
    zone_said[t] = n;
  }
  for (const Event& e : events) {
    switch (e.kind) {
      case kTaken: {
        if (e.from.empty())
          REXLOG_INFO("BF ctf: {} ({}) took {} ({})", e.name, TeamName(e.team), FlagName(e.flag_team),
                      s.rules.Of(e.flag_team).carrier_bot ? "a bot" : "the use key");
        else
          REXLOG_INFO("BF ctf: {} ({}) took {} off the bot {} (the use key)", e.name, TeamName(e.team),
                      FlagName(e.flag_team), e.from);
        std::lock_guard lock(s.mutex);
        s.take_asks.erase(comms::PlainName(e.name));  // used
        break;
      }
      case kDrop:
        REXLOG_INFO("BF ctf: {} ({}) dropped {} at {:.1f} {:.1f} {:.1f}", e.name, TeamName(e.team), FlagName(e.flag_team),
                    s.rules.Of(e.flag_team).pos[0], s.rules.Of(e.flag_team).pos[1], s.rules.Of(e.flag_team).pos[2]);
        break;
      case kReturned:
        REXLOG_INFO("BF ctf: {} ({}) returned {} ({:.0f} s in its zone)", e.name, TeamName(e.team),
                    FlagName(e.flag_team), s.rules.return_hold);
        break;
      case kReturnedByTime:
        REXLOG_INFO("BF ctf: {} went home by itself ({:.0f} s untouched)", FlagName(e.flag_team), s.rules.return_seconds);
        break;
      case kCaptured:
        s.captured[e.team - 1]++;
        REXLOG_INFO("BF ctf: {} ({}) captured {}: {} {} - {} Japan", e.name, TeamName(e.team), FlagName(e.flag_team),
                    "the US", s.captured[0], s.captured[1]);
        TakeTicket(ctx, base, e.flag_team);
        break;
    }
  }
  std::lock_guard lock(s.mutex);
  if (!events.empty()) {
    s.last = events.back();
    s.event_id = uint16_t(s.event_id % 0xFFFF + 1);
    s.has_event = true;
  }
  Rebuild();
}

bool ForBots(BotRound* out) {
  if (!On() || s.rules.flags[0].team != 1 || s.level_seen == 0) return false;
  {
    std::lock_guard lock(s.mutex);
    if (!s.found || s.level != s.level_seen) return false;  // (the next level's flags are not set yet)
  }
  if (!out) return true;
  const double now = NowS();
  for (int t = 0; t < 2; ++t) {
    const Flag& f = s.rules.flags[t];
    BotFlag& b = out->flags[t];
    b.team = f.team, b.state = f.state;
    std::memcpy(b.home, f.home, sizeof(b.home));
    std::memcpy(b.pos, f.pos, sizeof(b.pos));
    b.carrier = f.carrier, b.carrier_bot = f.carrier_bot, b.carrier_seated = f.carrier_seated;
    b.return_left = f.state == kDropped ? float(std::max(0.0, s.rules.return_seconds - (now - f.dropped_at))) : 0.0f;
    b.return_progress = f.ReturnProgress();
    b.returners = f.state == kDropped ? f.returners : 0;
  }
  out->reach = s.rules.reach, out->reach_up = s.rules.reach_up;
  out->return_radius = s.rules.return_reach, out->return_hold = s.rules.return_hold;
  out->captures_to_win = Captures();
  out->captured[0] = s.captured[0], out->captured[1] = s.captured[1];
  return true;
}
void BotWantsTake(uint32_t player) { s.bot_takes[player] = NowS(); }
void BotWantsDrop(uint32_t player) { s.bot_drops[player] = NowS(); }

void AskedToDrop(const std::string& name) {
  if (!On()) return;
  std::lock_guard lock(s.mutex);
  s.drop_asks[comms::PlainName(name)] = NowS();
}

void AskedToTake(const std::string& name) {
  if (!On()) return;
  std::lock_guard lock(s.mutex);
  s.take_asks[comms::PlainName(name)] = NowS();
}

std::string HostBody(uint32_t* version) {
  if (!On()) {
    if (version) *version = 0xFFFFFFFF;  // ours
    return RotationHasRounds() ? std::string(1, kNoCtf) : std::string();
  }
  std::lock_guard lock(s.mutex);
  if (version) *version = s.version;
  return s.body;
}

// ---- a player's game

namespace {
struct Client {
  std::mutex mutex;
  View view;
  double at = -100;
  int says = -1;  // ours: HostSays, and when
  double says_at = -100;
} c;
std::atomic<int> g_drop_asks{0};  // the drop key's asks for comms.cpp to send
std::atomic<int> g_take_asks{0};  // the use key's asks at a flag, the same way
std::atomic<double> g_prompt_at{-10.0};  // when the HUD last showed the take prompt (TakePromptShown)
std::atomic<bool> g_on_foot{false};      // the local player was on foot at the last input tick (OnFoot)
}  // namespace

bool Carrying() {
  std::lock_guard lock(c.mutex);
  if (!c.view.on || NowS() - c.at > 6.0) return false;
  for (const Flag& f : c.view.flags)
    if (f.state == kCarried && comms::IsMe(f.carrier_name)) return true;
  return false;
}

// The carrier's input (the user, 12 Dec 2026: "the capturer can't use a weapon while holding the flag"; 13 Dec:
// "Instead of making the carrier slower, just make it so they can't sprint"): after the game's own mapping and the
// keys' (native_input.cpp's mapper hook, so both a controller's and the keyboard's), his fire, aim, reload, weapon
// and grenade choices, knife and sprint are cleared; on foot his weapon switch (CyclePrimaryInventory, 17) asks the
// host to drop the flag. In a vehicle's or a gun's seat nothing is cleared: a gunner fires his gun with the flag on his
// back (the user, 14 Dec 2026: "players with the flag can get in passenger or gunner seats ... When in a gunner seat,
// the flag is placed on the player models back, like in Halo"); the driver's seat drops the flag at the host. The concepts: docs/input-concepts.md (the analog fire 7 at +8+4c, the digital bits in the u64 at +120).
void CarrierInput(uint8_t* base, uint32_t state, bool on_foot) {
  static bool was = false, switch_was = false, swallow = false, use_was = false, use_swallow = false;
  static double asked_at = -10, take_at = -10;
  g_on_foot.store(on_foot, std::memory_order_relaxed);
  const bool carrying = Carrying();
  if (carrying != was) {
    was = carrying;
    REXLOG_INFO("BF ctf: {}", carrying ? "carrying the flag: no weapon, no sprint, weapon switch drops it"
                                       : "not carrying the flag (weapons back)");
  }
  auto digital = [&](int concept_id) -> uint8_t& { return base[state + 120 + 7 - concept_id / 8]; };
  const bool switch_down = (digital(17) >> (17 % 8)) & 1;
  const bool pressed = switch_down && !switch_was;
  switch_was = switch_down;
  auto clear = [&](int concept_id) {
    digital(concept_id) &= uint8_t(~(1u << (concept_id % 8)));
    base[state + 40 + 2 * concept_id] = base[state + 40 + 2 * concept_id + 1] = 0;  // how long held
  };
  // The drop key's press is never the game's (run ctf20: still held when the host's drop came back, it switched to
  // the next weapon): kept from it until released.
  if (!switch_down) swallow = false;
  if (swallow) clear(17);
  // The use key at a flag (the user, 14 Dec 2026: "we need a prompt with the use key to take or pickup the flag"):
  // while the HUD shows the prompt (TakePromptShown), on foot and not carrying, Interact's press (16) asks the host to
  // take it. That press, and the vehicle key on the same button (ChangeVehicle, 13: no jeep entered beside the flag),
  // are kept from the game until released.
  const bool use_down = (digital(16) >> (16 % 8)) & 1;
  const bool use_pressed = use_down && !use_was;
  use_was = use_down;
  if (!use_down) use_swallow = false;
  if (use_pressed && on_foot && !carrying && NowS() - g_prompt_at.load() < 0.25) {
    use_swallow = true;
    if (NowS() - take_at > 0.3) {
      take_at = NowS();
      g_take_asks.fetch_add(1);
      REXLOG_INFO("BF ctf: the use key at a flag: take asked of the host");
    }
  }
  if (use_swallow) clear(16), clear(13);
  if (!carrying || !on_foot) return;
  std::memset(base + state + 8 + 4 * 7, 0, 4);  // fire (analog, one-sided)
  base[state + 40 + 14] = base[state + 40 + 15] = 0;
  clear(9);  // alternative fire
  for (int k : {11, 17, 18, 19, 20, 22, 30, 31, 32, 33}) clear(k);  // aim, switch, grenade, knife, reload, sprint, 1-4
  const double now = NowS();
  if (pressed) swallow = true;
  if (pressed && now - asked_at > 0.5) {
    asked_at = now;
    g_drop_asks.fetch_add(1);
    REXLOG_INFO("BF ctf: drop pressed: sent to the host");
  }
}

bool TakeDropAsk() { return g_drop_asks.exchange(0) > 0; }
bool TakeTakeAsk() { return g_take_asks.exchange(0) > 0; }
void TakePromptShown() { g_prompt_at.store(NowS()); }
bool OnFoot() { return g_on_foot.load(std::memory_order_relaxed); }

void NoteFromHost(const uint8_t* p, size_t n) {
  size_t at = 0;
  bool ok = true;
  auto need = [&](size_t k) { return ok = ok && at + k <= n; };
  auto u8 = [&]() -> int { return need(1) ? p[at++] : 0; };
  auto u16 = [&]() -> uint32_t {
    if (!need(2)) return 0;
    const uint32_t v = uint32_t(p[at]) << 8 | p[at + 1];
    at += 2;
    return v;
  };
  auto f32 = [&]() {
    const uint32_t u = u16() << 16 | u16();
    float f;
    std::memcpy(&f, &u, 4);
    return f;
  };
  auto text = [&]() {
    const size_t k = size_t(u8());
    if (!need(k)) return std::string();
    std::string t(reinterpret_cast<const char*>(p + at), k);
    at += k;
    return t;
  };
  const int kind = u8();
  if (kind == kNoCtf) {  // ours: this round is another mode
    std::lock_guard lock(c.mutex);
    if (c.view.on) REXLOG_INFO("BF ctf: this round is not Capture the Flag");
    c.view = View{}, c.at = -100, c.says = 0, c.says_at = NowS();
    return;
  }
  if (kind != 4) return;
  View v;
  v.on = true;
  v.captures_to_win = u8();
  v.return_radius = float(u8()) / 10.0f;
  v.captured[0] = u8(), v.captured[1] = u8();
  for (int i = 0; i < 2; ++i) {
    Flag& f = v.flags[i];
    f.team = u8();
    f.state = State(std::min(u8(), 2));
    for (float& x : f.pos) x = f32();
    v.return_left[i] = float(u16()) / 10.0f;
    v.return_progress[i] = float(std::min(u8(), 100)) / 100.0f;
    v.returners[i] = u8();
    f.carrier_seated = u8() != 0;
    f.carrier_name = text();
  }
  v.event_id = uint16_t(u16());
  v.event.kind = EventKind(u8());
  v.event.flag_team = u8(), v.event.team = u8();
  v.event.name = text();
  if (!ok) return;
  const int more = at < n ? p[at] : 0;  // ours: a server of 0.4.8.14 ends here
  v.flags[0].carrier_bot = more & 1, v.flags[1].carrier_bot = more & 2, v.places = more & 4, v.every_round = more & 8;
  std::lock_guard lock(c.mutex);
  if (!c.view.on) REXLOG_INFO("BF ctf: this match plays Capture the Flag ({} captures win)", v.captures_to_win);
  if (v.event_id && v.event_id != c.view.event_id) {
    static const char* kWhat[] = {"?", "took", "dropped", "returned", "went home by itself:", "captured"};
    REXLOG_INFO("BF ctf: the host says: {} {} the {} flag", v.event.name.empty() ? std::string("-") : v.event.name,
                kWhat[std::min<int>(v.event.kind, 5)], v.event.flag_team == 1 ? "US" : "Japanese");
  }
  c.says = v.every_round ? 1 : -1, c.says_at = NowS();  // ours
  c.view = std::move(v);
  c.at = NowS();
}

int HostSays() {
  std::lock_guard lock(c.mutex);
  return NowS() - c.says_at > 60.0 ? -1 : c.says;
}

View Current() {
  std::lock_guard lock(c.mutex);
  if (NowS() - c.at > 6.0) return View{};
  return c.view;
}

bool HideConquestFlags() {
  std::lock_guard lock(c.mutex);
  return c.view.on && NowS() - c.at < 6.0;
}

bool WorldIsCtf() { return (REXCVAR_GET(server) && On()) || HideConquestFlags(); }
bool ServerSide() { return REXCVAR_GET(server); }
bool PlacesOn() {
  if (REXCVAR_GET(server)) return REXCVAR_GET(bf_ctf_places);
  std::lock_guard lock(c.mutex);
  return c.view.places;
}

}  // namespace bf1943::ctf

#include <bf/reborn/game/rush_server.inc>  // ours: Rush
