// Each player's stats on our dedicated server (server_stats.h).
//
// What the original game does not count itself (kills with each kind of vehicle, time in each kit, bots killed, ...): kept by
// player name and taken every 10 s by careers.cpp, which sends them with the original's own values as "r_..." counters.
//
// Where they come from: the game's own bookkeeping on the server, read from the generated code on 16 Nov 2026
// (docs/STATS.md). Every hook below acts on the dedicated server only (players' games run the same code).
//   sub_823F8960  every score award: (r3 scoring, r4 player, f1 points, r6 label string, r7 category). The score, and
//                 melee kills, assists, flag captures, defends, repairs and heals by their label.
//   sub_82409708  the kill handler: (r3 scoring, r4 killer or 0, r5 victim, r7 weapon, r9 & 0xFF headshot). Kills,
//                 deaths, team kills, suicides, headshots, and the kills made from a vehicle.
//   sub_823F7518  a player's round result: (r3 scoring, r4 player, r5 & 0xFF lost). Rounds, wins and losses.
//   sub_824144A0  the server's event dispatcher (r3, r4 event: +136 type, +144 player, +156 a name): spawn (17, with
//                 the kit), into (15) and out of (16) a vehicle, a player gone (1). The time in each kit and vehicle.
// A player the game marks at +532 (it gets no score record) is left out. The best kill streak is counted here.

#include "server_stats.h"
#include "careers.h"
#include "xmas_coral.h"
#include "xmas_presents.h"
#include <bf/reborn/rush.h>
#include <bf/reborn/rush_station.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <string>

#include "bf1943_pch.h"
#include "guest_readable.h"

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>

REXCVAR_DECLARE(bool, server);
REXCVAR_DEFINE_STRING(bf_stats_file, "", "BF1943/Server",
                      "The players' careers: the file the messages for the backend go to, one JSON line each, for the "
                      "server's host to send (gmhost.py --stats-file; the server manager sets both). The backend's "
                      "lines come back in the same name with .in");

namespace bf1943 {
std::string CurrentMapTitle();  // server_rotation.cpp
bool BotIsPlayer(uint32_t player);  // bots.cpp: one of the server's bots
void BotsNoteKill(PPCContext& ctx, uint8_t* base, uint32_t killer, uint32_t victim);  // bots.cpp: what bots learn
bool LastEnemyHitOn(uint32_t victim, double within, uint32_t* shooter);               // bots.cpp: a crash's kill
}  // namespace bf1943

namespace {
using Clock = std::chrono::steady_clock;

struct Counts {
  std::map<std::string, long long> n;
  int streak = 0;                      // kills since the last death (this life)
  int best = 0;                        // the best streak since the last message
};
// A player's life: the kit since the spawn, the vehicle since getting in.
struct Life {
  const char* kit = nullptr;
  const char* vehicle = nullptr;
  Clock::time_point alive_since{}, kit_since{}, vehicle_since{};
  bool alive = false;
};
std::mutex g_mutex;
std::map<std::string, Counts> g_players;  // by name as the game has it
std::map<std::string, Life> g_lives;

void AddLocked(const std::string& name, const std::string& what, long long n) {
  if (name.empty() || n <= 0) return;
  if (g_players.size() >= 256 && !g_players.count(name)) return;  // (a guard: names leave the table, above)
  Counts& c = g_players[name];
  c.n[what] += n;
}

// Whole seconds from `since` to `now` into `what`; `since` moves on by them.
void TimeInto(const std::string& name, Clock::time_point& since, const std::string& what, Clock::time_point now) {
  const long long secs = std::chrono::duration_cast<std::chrono::seconds>(now - since).count();
  if (secs <= 0) return;
  since += std::chrono::seconds(secs);
  AddLocked(name, what, secs);
}
void CloseVehicle(const std::string& name, Life& l, Clock::time_point now) {
  if (l.vehicle) TimeInto(name, l.vehicle_since, std::string("veh_") + l.vehicle, now);
  l.vehicle = nullptr;
}
void TimeSoFar(const std::string& name, Life& l, Clock::time_point now) {
  if (!l.alive) return;
  if (l.vehicle) TimeInto(name, l.vehicle_since, std::string("veh_") + l.vehicle, now);
  if (l.kit) TimeInto(name, l.kit_since, std::string("kit_") + l.kit, now);
  TimeInto(name, l.alive_since, "seconds", now);
}
void CloseLife(const std::string& name, Life& l, Clock::time_point now) {
  TimeSoFar(name, l, now);
  l.vehicle = nullptr, l.kit = nullptr, l.alive = false;
}

std::string MapKey(const std::string& title) {
  std::string t;
  for (char c : title) t += char(std::tolower(static_cast<unsigned char>(c)));
  if (t.find("wake") != std::string::npos) return "wake";
  if (t.find("iwo") != std::string::npos) return "iwo";
  if (t.find("guadal") != std::string::npos) return "guadalcanal";
  if (t.find("coral") != std::string::npos) return "coral";
  return "";
}

// ---- guest memory

uint32_t L32(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
bool Plausible(uint32_t a) { return a >= 0x00100000u && a < 0xFFF00000u && !(a & 3); }
// Committed, readable guest memory (as team_balance.cpp).
bool Readable(uint32_t address, uint32_t size) {
  if (address < 0x00100000u || address + size < address) return false;
  auto* state = rex::system::kernel_state();
  rex::memory::Memory* memory = state ? state->memory() : nullptr;
  if (!memory) return false;
  return bf1943::GuestCommittedReadable(memory, address, size);  // guest_readable.h (was a QueryRegionInfo walk)
}
// An eastl string object (begin, end) as text.
std::string Eastl(const uint8_t* base, uint32_t obj, uint32_t max = 96) {
  if (!Plausible(obj) || !Readable(obj, 8)) return {};
  const uint32_t b = L32(base, obj), e = L32(base, obj + 4);
  if (!b || e <= b || e - b > max || !Readable(b, e - b)) return {};
  std::string s(reinterpret_cast<const char*>(base + b), e - b);
  if (const size_t z = s.find('\0'); z != std::string::npos) s.resize(z);
  return s;
}
// A real player (not one the game marks at +532, not one of our bots: bots.cpp) and its name.
std::string PlayerName(const uint8_t* base, uint32_t player) {
  if (!Plausible(player) || !Readable(player, 0x220) || base[player + 532] || bf1943::BotIsPlayer(player)) return {};
  return Eastl(base, player + 0x18, 64);
}
// Any player's name, a bot's too (Santa's Air Raid's kills: a bot's kill scores for its team as a player's does).
std::string AnyPlayerName(const uint8_t* base, uint32_t player) {
  if (!Plausible(player) || !Readable(player, 0x220)) return {};
  return Eastl(base, player + 0x18, 64);
}
// "CQ_StringForFlagCapture" -> "flagcapture", "melee kill" -> "meleekill"
std::string Squash(const std::string& s) {
  std::string t;
  for (char c : s)
    if (std::isalnum(static_cast<unsigned char>(c))) t += char(std::tolower(static_cast<unsigned char>(c)));
  for (const char* p : {"cqstringfor", "stringfor"})
    if (t.rfind(p, 0) == 0) t = t.substr(std::strlen(p));
  return t;
}
// Ours: the words of an award. "PE_CAPTUREFLAG" -> "captureflag", "PE_STRINGFORMELEEKILL" -> "meleekill". The game never writes
// them without the first letters: until 0.4.9.1 no flag, assist, defence or knife of a player counted.
std::string AwardWords(const std::string& s) {
  const std::string t = Squash(s);
  for (const char* p : {"pestringfor", "pe"})
    if (t.rfind(p, 0) == 0) return t.substr(std::strlen(p));
  return t;
}
bool Has(const std::string& t, std::initializer_list<const char*> keys) {
  for (const char* k : keys)
    if (t.find(k) != std::string::npos) return true;
  return false;
}
// The kits by the engine's names (Bad Company's: the game's strings have UIHudIcon_Kit Assault, Support, Recon,
// Demolition, Specialist). Seen in TekRantGaming's kill test of 16 Nov 2026: the deploy screen's first kit, Infantry,
// spawns as "Support"; Rifleman (the rifle with its grenade launcher) as "Assault"; Scout as Recon.
const char* KitKey(const std::string& name) {
  const std::string t = Squash(name);
  if (Has(t, {"scout", "sniper", "recon"})) return "scout";
  if (Has(t, {"rifle", "assault"})) return "rifleman";
  if (Has(t, {"infantry", "support"})) return "infantry";
  return nullptr;
}
const char* VehicleKey(const std::string& name) {
  const std::string t = Squash(name);
  if (Has(t, {"corsair", "zero", "plane", "f4u", "a6m", "fighter", "bomber", "aircraft", "dauntless"})) return "plane";
  if (Has(t, {"tank", "sherman", "chiha", "type97"})) return "tank";
  if (Has(t, {"jeep", "willys", "kurogane", "truck"})) return "jeep";
  if (Has(t, {"boat", "lcvp", "landing", "higgins", "daihatsu"})) return "boat";
  return nullptr;
}
void NoteName(const char* what, const std::string& name, const char* key) {  // each kit or vehicle name, once
  static std::set<std::string> seen;  // under g_mutex
  if (seen.size() < 200 && seen.insert(std::string(what) + "|" + name).second)
    REXLOG_INFO("BF server stats: {} \"{}\" counts as {}", what, name, key ? key : "none");
}
}  // namespace

namespace bf1943 {

void server_stats::Add(const std::string& name, const char* what, long long n) {
  std::lock_guard lock(g_mutex);
  AddLocked(name, what, n);
}

std::string server_stats::MapNow() {
  if (const std::string title = CurrentMapTitle(); !title.empty()) return MapKey(title);
  // No rotation: the one map the server was started with (--cl="-dedicated -level Levels/Iwo_Jima_s").
  static const std::string started = [] {
    const std::string line = rex::cvar::GetFlagByName("cl");
    const size_t at = line.find("-level ");
    return at == std::string::npos ? std::string() : MapKey(line.substr(at + 7));
  }();
  return started;
}

std::map<std::string, std::map<std::string, long long>> server_stats::TakeCounts() {
  std::map<std::string, std::map<std::string, long long>> taken;
  const std::string map = MapNow();
  std::lock_guard lock(g_mutex);
  const auto now = Clock::now();
  for (auto& [name, l] : g_lives) TimeSoFar(name, l, now);  // the lives still going, so far
  for (auto& [name, c] : g_players) {
    if (c.n.empty()) continue;
    if (const auto secs = c.n.find("seconds"); secs != c.n.end()) {
      if (!map.empty()) c.n["map_" + map] = secs->second;
      c.n.erase(secs);  // (the game's own "time" counts the whole time)
    }
    if (c.best > 0) c.n["streak"] = c.best;
    taken[name] = std::move(c.n);
    c.n.clear(), c.best = c.streak;  // the streak goes on in this life
  }
  // A name with nothing left to send that is no longer on the server is dropped (opt-server, 14 Dec 2026).
  for (auto it = g_players.begin(); it != g_players.end();)
    it = it->second.n.empty() && !g_lives.count(it->first) ? g_players.erase(it) : std::next(it);
  return taken;
}

// The server manager's servers: careers.cpp's messages go by a file to our host (gmhost.py --stats-file), and the backend's
// lines come back in <file>.in.
static std::atomic<uintmax_t> g_from{UINTMAX_MAX};  // what was in <file>.in as this process began is an earlier run's
void careers::StatsFileFromHere() {
  const std::string file = REXCVAR_GET(bf_stats_file);
  if (file.empty() || !REXCVAR_GET(server)) return;
  std::error_code ec;
  const uintmax_t size = std::filesystem::file_size(file + ".in", ec);
  g_from = ec ? 0 : size;
}
void StatsFileTurn() {  // once a second, on the careers' own thread
  const std::string file = REXCVAR_GET(bf_stats_file);
  if (file.empty() || !REXCVAR_GET(server)) return;
  std::error_code ec;
  static uintmax_t read_to = g_from.load();
  const std::string back = file + ".in";
  const uintmax_t size = std::filesystem::file_size(back, ec);
  if (read_to == UINTMAX_MAX) read_to = ec ? 0 : size;
  if (!ec && size < read_to) read_to = 0;
  if (!ec && size > read_to) {
    std::ifstream f(back, std::ios::binary);
    f.seekg(std::streamoff(read_to));
    std::string text(size_t(std::min<uintmax_t>(size - read_to, 1u << 20)), '\0');
    f.read(text.data(), std::streamsize(text.size()));
    text.resize(size_t(std::max<std::streamsize>(0, f.gcount())));
    const size_t whole = text.rfind('\n') + 1;
    read_to += whole;
    for (size_t at = 0; at < whole;) {
      const size_t nl = text.find('\n', at);
      careers::HostLine(text.substr(at, nl - at));
      at = nl + 1;
    }
  }
  if (careers::OwnLink()) return;
  const std::string line = careers::NextMessage();
  if (line.empty()) return;
  // Kept small: past 1 MB the file starts again (the host reads from its start when it shrinks).
  const bool fresh = std::filesystem::file_size(file, ec) > (1u << 20) && !ec;
  std::ofstream f(file, fresh ? std::ios::trunc : std::ios::app);
  f << line << '\n';
  if (!f) REXLOG_WARN("BF server stats: {} could not be written", file);
}

}  // namespace bf1943

namespace bf1943::server_stats {
void NoteOnServer(const uint8_t* base, const std::vector<uint32_t>& players) {
  std::vector<std::string> names;
  names.reserve(players.size());
  for (const uint32_t p : players)
    if (std::string n = PlayerName(base, p); !n.empty()) names.push_back(std::move(n));
  std::sort(names.begin(), names.end());
  std::lock_guard lock(g_mutex);
  if (g_lives.empty()) return;
  const auto now = Clock::now();
  for (auto it = g_lives.begin(); it != g_lives.end();) {
    if (std::binary_search(names.begin(), names.end(), it->first)) {
      ++it;
      continue;
    }
    CloseLife(it->first, it->second, now);
    it = g_lives.erase(it);
  }
}
}  // namespace bf1943::server_stats

// ---- the hooks

// Set while a mode's own kill runs (server_stats::ModeKill): its awards and its death are not the player's.
thread_local int g_mode_kill = 0;
// While a melee kill of an enemy is handled (dog tags, below): the player who gets the tag, and whether the kill earned anything
// (one from inside the own base earns nothing, the original's rule against camping).
thread_local std::string g_tag_for;
thread_local bool g_tag_earned = false;
thread_local bool g_place_bonus = false;  // ours: the game gave its own points for a kill beside a point (Rush gives them at a station)
namespace bf1943::server_stats {
ModeKill::ModeKill() { ++g_mode_kill; }
ModeKill::~ModeKill() { --g_mode_kill; }
}  // namespace bf1943::server_stats

REX_EXTERN(__imp__sub_823F8960);
REX_HOOK_RAW(sub_823F8960) {
  // A bot gets no award: the game would look up its score record, which a bot has none of (bots.cpp; run bots_s1d,
  // a null read after a bot's "flagcapture").
  if (REXCVAR_GET(server) && bf1943::BotIsPlayer(ctx.r4.u32)) return;
  if (REXCVAR_GET(server) && g_mode_kill > 0 && ctx.f1.f64 < 0.0) {
    static int said = 0;
    if (said < 5) {
      ++said;
      REXLOG_INFO("BF server stats: the mode's own kill: its award {:+.0f} made 0", ctx.f1.f64);
    }
    ctx.f1.f64 = 0.0;
  }
  // Ours: Rush. Who dies in the blast of a station loses no points by it. The game takes ten from whoever armed it and stayed.
  if (REXCVAR_GET(server) && ctx.f1.f64 < 0.0 && bf::reborn::rush::on() && bf::reborn::rush::in_a_blast(ctx.r4.u32)) {
    REXLOG_INFO("BF rush: a death in the blast of a station: its award {:+.0f} made 0", ctx.f1.f64);
    ctx.f1.f64 = 0.0;
  }
  if (REXCVAR_GET(server)) {
    const std::string name = PlayerName(base, ctx.r4.u32);
    if (!name.empty()) {
      const double points = ctx.f1.f64;
      const std::string label = AwardWords(Eastl(base, ctx.r6.u32));
      const char* what = nullptr;
      if (label == "meleekill") g_tag_earned = true;
      if (label == "defensivekillbonus") g_place_bonus = true;  // ours: Rush
      if (label == "meleekill") what = "melee";
      else if (label == "killassist" || label == "squadkillassist" || label == "captureflagassist" || label == "flagcaptureassist" || label == "capturedcapturepointassist") what = "assists";
      else if (label == "flagcapture" || label == "captureflag" || label == "capturedcapturepoint") what = "captures";
      else if (label == "defensivekillbonus") what = "defends";
      else if (label.find("repair") != std::string::npos) what = "repairs";
      else if (label.find("healing") != std::string::npos) what = "heals";
      std::lock_guard lock(g_mutex);
      if (what) AddLocked(name, what, 1);
      static std::set<std::string> logged;
      if (logged.size() < 64 && logged.insert(label).second)
        REXLOG_INFO("BF server stats: award \"{}\" ({:+.0f}){}", label, points, what ? std::string(" counts as ") + what : std::string());
    }
  }
  __imp__sub_823F8960(ctx, base);
}

// Dog tags for melee kills: in the original's code, never given; on for Reborn's matches (TekRantGaming, 22 Dec 2026), off for
// Classic's. The kill handler gives the killer "dogt", the victim "dogr",
// points for the victim's rank and tells both games, when the weapon is a member of the category pointsystemparams names
// ("melee"), and that one lists its weapons only in categories of its own (knife, bayonets, wrenches, sword: + 56), none in
// itself (+ 76). While a kill with one of those is handled, the parameters (+ 456) name the weapon's own category.
// A bot has no record, so the handler gives nothing for one but the 3 points; the message for it is ours (GiveBotTag).
struct MeleeTags {
  uint8_t* base;
  uint32_t slot = 0, was = 0;
  MeleeTags(uint8_t* b, uint32_t scoring, uint32_t weapon) : base(b) {
    if (!REXCVAR_GET(server) || !On() || !Readable(scoring, 4)) return;
    const uint32_t params = L32(base, scoring), melee = Readable(params, 460) ? L32(base, params + 456) : 0;
    const std::string name = Eastl(base, weapon);
    if (!melee || name.empty() || !Readable(melee, 96)) return;
    const uint32_t n = L32(base, melee + 68), list = L32(base, melee + 72);
    for (uint32_t i = 0; i < n && i < 32 && Readable(list + i * 4, 4); ++i) {
      const uint32_t kind = L32(base, list + i * 4);
      if (!Readable(kind, 96)) continue;
      for (uint32_t m = L32(base, kind + 84), end = L32(base, kind + 88); m < end && Readable(m, 12); m += 12)
        if (Eastl(base, m) == name) {
          slot = params + 456, was = melee;
          Put(slot, kind);
          return;
        }
    }
  }
  ~MeleeTags() {
    if (slot) Put(slot, was);
  }
  void Put(uint32_t a, uint32_t v) {
    for (int i = 0; i < 4; ++i) base[a + i] = uint8_t(v >> (24 - 8 * i));
  }
  static bool On() {
    return g_mode_kill == 0 && bf1943::careers::Reborn();
  }
};

void CallAt(PPCContext& ctx, uint8_t* base, uint32_t target) { REX_CALL_INDIRECT_FUNC(target); }

// The dog tag a player just took is counted by its metal, from the victim's rank as the original's message has it (the words
// "from rank 10" and "from rank 20" on the Medals page).
REX_EXTERN(__imp__sub_8239DD30);  // r3 a player's connection, r4 the other's name, r5 their rank, r6: 1 taken, 0 lost
REX_HOOK_RAW(sub_8239DD30) {
  if (REXCVAR_GET(server)) {
#if defined(BF_DEV_TOOLS)
    // BF_DEV_TAG_RANKS=9,10,...: the ranks of the players whose tags are taken, in turn (tests).
    static const std::string ranks = [] { const char* v = std::getenv("BF_DEV_TAG_RANKS"); return std::string(v ? v : ""); }();
    static size_t at = 0;
    if (!ranks.empty() && ctx.r6.u32 == 1) {
      ctx.r5.s64 = std::atoi(ranks.c_str() + at);
      at = ranks.find(',', at) == std::string::npos ? 0 : ranks.find(',', at) + 1;
    }
#endif
    if (ctx.r6.u32 == 1 && !g_tag_for.empty()) {
      const int rank = ctx.r5.s32;
      std::lock_guard lock(g_mutex);
      if (rank >= 20) AddLocked(g_tag_for, "tag_gold", 1);
      else if (rank >= 10) AddLocked(g_tag_for, "tag_silver", 1);
      else AddLocked(g_tag_for, "tag_bronze", 1);
      static int logged = 0;
      if (logged++ < 20) REXLOG_INFO("BF server stats: a dog tag taken, of a rank {} player", rank);
    }
  }
  __imp__sub_8239DD30(ctx, base);
}

// A bot's dog tag: bronze, with the original's message, counted apart from the players' ones.
REX_EXTERN(sub_823EEA10);
void GiveBotTag(PPCContext& ctx, uint8_t* base, uint32_t scoring, uint32_t killer, uint32_t bot) {
  const std::string name = PlayerName(base, killer);
  if (name.empty() || !Readable(killer, 4) || !Readable(L32(base, killer), 48) || AnyPlayerName(base, bot).empty()) return;
  {
    std::lock_guard lock(g_mutex);
    AddLocked(name, "bottags", 1);
    static int logged = 0;
    if (logged++ < 20) REXLOG_INFO("BF server stats: a dog tag taken, of a bot");
  }
  const PPCContext saved = ctx;
  ctx.r1.u64 = ctx.r1.u32 - 512;
  ctx.r3.u64 = killer;
  CallAt(ctx, base, L32(base, L32(base, killer) + 44));  // its index
  ctx.r4.u64 = ctx.r3.u32, ctx.r3.u64 = scoring;
  sub_823EEA10(ctx, base);  // its connection
  if (ctx.r3.u32) {
    ctx.r4.u64 = bot + 24, ctx.r5.u64 = 0, ctx.r6.u64 = 1;
    __imp__sub_8239DD30(ctx, base);
  }
  ctx = saved;
}

REX_EXTERN(__imp__sub_82409708);
REX_HOOK_RAW(sub_82409708) {
  if (REXCVAR_GET(server)) {
    const uint32_t killer = ctx.r4.u32, victim = ctx.r5.u32;
    const bool headshot = (ctx.r9.u32 & 0xFF) != 0;
    const std::string kname = killer ? PlayerName(base, killer) : std::string();
    const std::string vname = PlayerName(base, victim);
    const auto now = Clock::now();
    std::lock_guard lock(g_mutex);
    // Players and bots are counted apart (TekRantGaming, 22 Dec 2026: "you can see how many real players you killed, how many
    // bots"), and so is the streak of kills. Headshots and kills from a vehicle are of both, as the original's medals for them.
    if (!kname.empty() && killer != victim) {
      const bool bot = bf1943::BotIsPlayer(victim);
      if (bot) AddLocked(kname, "botkills", 1);
      if (L32(base, killer + 48) != L32(base, victim + 48)) {  // (the game's own "teamkills" counts those)
        if (!bot) g_players[kname].best = std::max(g_players[kname].best, ++g_players[kname].streak);
        if (headshot) AddLocked(kname, "headshots", 1);
        if (auto it = g_lives.find(kname); it != g_lives.end() && it->second.vehicle)
          AddLocked(kname, std::string("vk_") + it->second.vehicle, 1);
      }
    }
    // A death to a bot is no death for the stats either (a player's K/D stays the players' own), but it ends a streak.
    if (!vname.empty() && killer && bf1943::BotIsPlayer(killer)) AddLocked(vname, "botdeaths", 1), g_players[vname].streak = 0;
    if (!vname.empty() && !(killer && bf1943::BotIsPlayer(killer))) {
      if (g_mode_kill == 0) g_players[vname].streak = 0;
      if (killer == victim && g_mode_kill == 0) AddLocked(vname, "suicides", 1);
      CloseLife(vname, g_lives[vname], now);
    }
    static int logged = 0;
    if (logged < 20) {
      ++logged;
      REXLOG_INFO("BF server stats: {} killed {}{}", kname.empty() ? "(the world)" : kname, vname.empty() ? "?" : vname,
                  headshot ? " (headshot)" : "");
    }
  }
  // Santa's Air Raid (xmas_coral.cpp): an enemy killed scores points for the killer's team, bots' kills too (outside
  // this file's lock: the mode takes its own).
  // A pilot or driver killed by the world or by themself (a crash) within 10 s of a hit by the other side on their
  // vehicle is the kill of the one who hit it.
  if (REXCVAR_GET(server) && ctx.r5.u32) {
    uint32_t killer = ctx.r4.u32;
    const uint32_t victim = ctx.r5.u32;
    if (!killer || killer == victim) {
      uint32_t by = 0;
      if (bf1943::LastEnemyHitOn(victim, 10.0, &by)) {
        killer = by;
        if (::bf1943::xmas_coral::BotsFly())
          REXLOG_INFO("BF xmas coral: {} went down after a hit by {}: their kill", AnyPlayerName(base, victim),
                      AnyPlayerName(base, by));
      }
    }
    if (killer && killer != victim) {
      const std::string kname = AnyPlayerName(base, killer);
      if (!kname.empty())
        ::bf1943::xmas_coral::NoteKill(int(L32(base, killer + 48)), kname, int(L32(base, victim + 48)), nullptr);
    }
    // Present Run (xmas_presents.cpp): a carrier killed drops its present at once; by the other team, the intercept.
    {
      const bool by_other = killer && killer != victim;
      ::bf1943::xmas_presents::NoteKill(by_other ? int(L32(base, killer + 48)) : 0,
                                        by_other ? AnyPlayerName(base, killer) : std::string(), victim,
                                        int(L32(base, victim + 48)));
    }
  }
  bf1943::BotsNoteKill(ctx, base, ctx.r4.u32, ctx.r5.u32);  // where it happened: what the bots learn
  const uint32_t scoring = ctx.r3.u32, killer = ctx.r4.u32, victim = ctx.r5.u32;
  const bool enemies = killer && victim && killer != victim && L32(base, killer + 48) != L32(base, victim + 48);
  const MeleeTags tags(base, scoring, ctx.r7.u32);
  if (tags.slot && enemies && !bf1943::BotIsPlayer(killer)) g_tag_for = PlayerName(base, killer);
  g_tag_earned = false;
  const PPCContext before = ctx;
  g_place_bonus = false;
  __imp__sub_82409708(ctx, base);
  if (PPCContext call = before; g_mode_kill == 0 && !g_place_bonus) bf::reborn::rush::killed(call, base, before.r4.u32, before.r5.u32);  // ours: Rush
  const bool taken = !std::exchange(g_tag_for, {}).empty() && g_tag_earned;
  if (taken && bf1943::BotIsPlayer(victim)) GiveBotTag(ctx, base, scoring, killer, victim);
}

REX_EXTERN(__imp__sub_823F7518);
REX_HOOK_RAW(sub_823F7518) {
  if (REXCVAR_GET(server)) {
    const std::string name = PlayerName(base, ctx.r4.u32);
    if (!name.empty()) {
      const bool lost = (ctx.r5.u32 & 0xFF) != 0;
      std::lock_guard lock(g_mutex);
      AddLocked(name, "rounds", 1);
      REXLOG_INFO("BF server stats: round over, {} {}", name, lost ? "lost" : "won");
    }
  }
  __imp__sub_823F7518(ctx, base);
}

REX_EXTERN(__imp__sub_824144A0);
REX_HOOK_RAW(sub_824144A0) {
  if (REXCVAR_GET(server)) {
    bf1943::careers::NoteServer(ctx.r3.u32);
    const uint32_t ev = ctx.r4.u32;
    if (Plausible(ev) && Readable(ev, 192)) {
      const uint32_t type = L32(base, ev + 136);
      if (type == 17 || type == 15 || type == 16 || type == 1) {
        const std::string name = PlayerName(base, L32(base, ev + 144));
        if (!name.empty()) {
          const auto now = Clock::now();
          const std::string what = type == 1 ? std::string() : Eastl(base, ev + 156);
          std::lock_guard lock(g_mutex);
          Life& l = g_lives[name];
          if (type == 17) {  // a spawn, with its kit
            CloseLife(name, l, now);
            l.kit = KitKey(what), l.alive = true, l.alive_since = l.kit_since = now;
            NoteName("kit", what, l.kit);
          } else if (type == 15) {  // into a vehicle (a seat change: out, then in)
            CloseVehicle(name, l, now);
            l.vehicle = VehicleKey(what), l.vehicle_since = now;
            NoteName("vehicle", what, l.vehicle);
          } else if (type == 16) {
            CloseVehicle(name, l, now);
          } else {  // gone from the server
            CloseLife(name, l, now);
            g_lives.erase(name);
          }
        }
      }
    }
  }
  __imp__sub_824144A0(ctx, base);
}
