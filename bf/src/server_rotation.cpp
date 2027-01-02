// A dedicated server's map rotation (bf_map_rotation; static study: side-session note map_rotation_study.md).
//
// The game itself loads no next level when a round ends on a dedicated server (EA's rotation lived in its Linux
// servers' Lua scripts, not in this executable): RoundOver (sub_82413900, once per player result) is followed by
// nothing. But it can change level inside a running server, with the players kept: sub_823F7168(eastl string* level,
// 1) posts the change level request it uses for its own restarts; the server's player connections go to the exit
// level state and back, and each client goes from the match back to loading the new level.
//
// So a round's end starts a timer (bf_round_end_delay, the end of round screen), and the server's own tick
// (sub_824123F0, on the server thread, the only safe place for the request) posts the next level of the list. The
// level now running is written to <user data>\current_map.txt, which gmhost.py reports to the backend's server list.
// With one map in the list the same level is loaded again.
//
// Reborn Operations (TekRantGaming, 1 Dec 2026: Night Ops and Daybreak in one kind of server, with "a good rotation"):
// with bf_rotation_times set, each round is a map and a time (night or dawn), dealt from a shuffled deck with rules
// (rotation_deck.h). The pair is written to <user data>\rotation_event.txt the moment the next level is asked for, so
// gmhost.py switches the world (its hour, storm, fog) while the players' games load the new map, behind the loading
// screen; the next round's pair is in it from the round's start, for the browser's "Next" and the round's chat line.

#include <algorithm>
#include <atomic>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <thread>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>

#include "xmas_boss.h"
#include "xmas_coral.h"
#include <bf/reborn/air_levels.h>  // ours
#include <bf/reborn/arran.h>  // ours
#include <bf/reborn/large_conquest.h>  // ours
#include <bf/reborn/rush.h>  // ours
#include "xmas_presents.h"
#include "ctf.h"
#include "xmas_frozen.h"
#include "xmas_frozen_shared.h"
#include "level_variants.h"  // LastLevelFolder: the server's first level, Wake Island Frozen in its place
#include "rotation_deck.h"
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>  // GetThreadTimes (the server's stall notes)
#include <psapi.h>    // K32GetProcessMemoryInfo (the server's memory, each 30 s)
#else
#include <unistd.h>  // sysconf (the server's memory, each 30 s)
#include <sys/resource.h>
#include <sys/stat.h>  // the guest memory file's size (GuestMemoryText)
#include <time.h>
#endif
#if defined(BF_DEV_TOOLS)
#include "dev_guest_memory.h"  // windows.h: VirtualQuery
#endif

#include "custom_maps.h"
#include <bf/reborn/host.h>  // ours
#include <bf/reborn/tick_files.h>  // ours: the small files, off the server's tick

namespace bf1943 {
bool MapSkipped();   // ours: match_rules.cpp, an admin ended this match
void MapSkipDone();  // ours: match_rules.cpp, the map that an admin skipped is left
}  // namespace bf1943
REXCVAR_DECLARE(bool, server);  // server_mode.cpp
REXCVAR_DECLARE(std::string, bf_editor_control);  // map_editor.cpp
REXCVAR_DECLARE(std::string, user_data_root);
REXCVAR_DEFINE_STRING(bf_map_rotation, "", "BF1943",
                      "A dedicated server's maps in turn, separated by commas: wake, guadalcanal, iwo, coral, and Air Superiority on the "
                      "islands: wake-air, guadalcanal-air, iwo-air; Capture the Flag: wake-ctf, guadalcanal-ctf, iwo-ctf; Large "
                      "Conquest: large; Rush: wake-rush, guadalcanal-rush, iwo-rush, sea-rush; the Isle of Arran: arran, arran-large, arran-rush "
                      "(or level paths). Modes may be mixed. "
                      "Empty: the -level of the command line only");
REXCVAR_DEFINE_STRING(bf_rotation_times, "", "BF1943",
                      "Reborn Operations: the times its rounds are played at, separated by commas: night, dawn (Night Ops "
                      "and Daybreak). Empty: no times (Classic, or an event server of one kind the old way)");
REXCVAR_DEFINE_STRING(bf_rotation_style, "deck", "BF1943",
                      "Reborn Operations: deck (a shuffled deck of map and time pairs with rules), alternate (night and "
                      "dawn in turn, the maps shuffled) or list (bf_map_rotation's own order, entries like wake:night)");
REXCVAR_DEFINE_STRING(bf_rotation_skip, "", "BF1943",
                      "Reborn Operations: pairs never dealt, separated by commas: coral (at every time) or coral:night");
REXCVAR_DEFINE_BOOL(bf_rotation_unplayed_back, true, "BF1943",
                    "Reborn Operations: a round no player was on the server for most of goes back into the deck");
REXCVAR_DEFINE_STRING(bf_benchmark_dir, "", "BF1943",
                      "The benchmark's own match server (benchmark.cpp): the folder it shares with the game running the "
                      "benchmark (the next scene's level, asked in level.txt). Empty: none");
REXCVAR_DEFINE_DOUBLE(bf_round_end_delay, 45.0, "BF1943",
                      "Seconds between a round's end and the next map of bf_map_rotation (the end of round screen)");
REXCVAR_DEFINE_DOUBLE(bf_server_start_hang_seconds, 600.0, "BF1943",
                      "A dedicated server that has not reached its first tick this long after its start (its first level's "
                      "load) ends its process, so its manager starts it again (0: never)");
REXCVAR_DEFINE_DOUBLE(bf_server_hang_seconds, 120.0, "BF1943",
                      "A dedicated server that has not ticked for this long ends its process, so its manager starts "
                      "it again (0: never)");

namespace {
using Clock = std::chrono::steady_clock;

struct Map {
  const char* key;
  const char* level;
  const char* title;
};
constexpr Map kMaps[] = {{"wake", "Levels/Wake_island_s", "Wake Island"},
                         {"guadalcanal", "Levels/Guadal_Canal", "Guadalcanal"},
                         {"iwo", "Levels/Iwo_Jima_s", "Iwo Jima"},
                         {"coral", "Levels/Coral_sea", "Coral Sea"},
                         // Ours: Air Superiority on the islands (bf/reborn/air_levels.h), a level of its own each.
                         {bf::reborn::air_levels::kIslands[0].key, bf::reborn::air_levels::kIslands[0].level, "Wake Island"},
                         {bf::reborn::air_levels::kIslands[1].key, bf::reborn::air_levels::kIslands[1].level, "Guadalcanal"},
                         {bf::reborn::air_levels::kIslands[2].key, bf::reborn::air_levels::kIslands[2].level, "Iwo Jima"},
                         {bf::reborn::large_conquest::kKey, bf::reborn::large_conquest::kLevel, bf::reborn::large_conquest::kTitle},  // ours
                         // Ours: the Isle of Arran, a level of its own for each mode (Rush's is among those of Rush).
                         {bf::reborn::arran::kConquest.key, bf::reborn::arran::kConquest.level, bf::reborn::arran::kTitle},
                         {bf::reborn::arran::kLarge.key, bf::reborn::arran::kLarge.level, bf::reborn::arran::kTitle},
                         // Ours: a round of Capture the Flag plays the Conquest's level, so its mode stands behind the level.
                         {"wake-ctf", "Levels/Wake_island_s#ctf", "Wake Island"},
                         {"guadalcanal-ctf", "Levels/Guadal_Canal#ctf", "Guadalcanal"},
                         {"iwo-ctf", "Levels/Iwo_Jima_s#ctf", "Iwo Jima"},
};
// Ours: "#ctf" behind a level of the rotation: that round is Capture the Flag. The level itself, without it.
constexpr std::string_view kCtfTail = "#ctf";
bool PlaysCtf(const std::string& level) { return level.ends_with(kCtfTail); }
std::string Plain(const std::string& level) { return PlaysCtf(level) ? level.substr(0, level.size() - kCtfTail.size()) : level; }
// Ours: the round's mode as gmhost.py and the server lists name it. Coral Sea's own mode is Air Superiority.
const char* ModeOf(const std::string& level) {
  if (PlaysCtf(level)) return "ctf";
  if (bf::reborn::rush::map_of_level(level)) return "rush";
  if (level == bf::reborn::large_conquest::kLevel) return "large";
  if (const auto* arran = bf::reborn::arran::way_of_level(level)) return arran->mode;
  for (const auto& island : bf::reborn::air_levels::kIslands)
    if (level == island.level) return "air";
  return level == "Levels/Coral_sea" ? "air" : "conquest";
}
std::atomic<int> g_ctf_round{-1};  // ours: this round is Capture the Flag by the rotation (-1: the rotation not read yet)
std::atomic<bool> g_has_ctf{false};  // ours: some of its rounds are

struct State {
  std::mutex mutex;
  std::vector<std::string> levels;
  size_t index = 0;
  bool parsed = false, pending = false, started_logged = false;
  Clock::time_point due{}, first_tick{};
  Clock::time_point changed_at{};  // our last level change, and the level it left (a restart of it just after: dropped)
  std::string changed_from;
  // Reborn Operations (bf_rotation_times): the round now and the next, as map and time pairs.
  bool events = false, list_style = false;
  bf1943::rotation::Deck deck;
  std::vector<bf1943::rotation::Card> list;  // the list style's pairs, in the owner's order
  size_t list_index = 0;
  bf1943::rotation::Card now_card, next_card;
  bool second = false;  // ours: the second of Rush's two rounds on a map: the players have changed sides
  uint32_t seq = 0;                             // counts the pairs written to rotation_event.txt
  double round_seconds = 0, human_seconds = 0;  // this round: its seconds, and those with a player on the server
  bool round_over = false;
  Clock::time_point sampled{};
};
// Never destroyed: the GM host's detached thread asks for the current map until the process ends (gm_host.cpp).
State& g = *new State;

// A rotation entry's key and its time, if it has one ("wake:night": wake, night).
std::string KeyOf(std::string key, std::string* time = nullptr) {
  key.erase(0, key.find_first_not_of(" \t"));
  key.erase(key.find_last_not_of(" \t") + 1);
  // "custom:<id>" is a custom map's key, not "custom" at a time: only a colon after its id gives one ("custom:<id>:day").
  const size_t from = key.rfind("custom:", 0) == 0 ? 7 : 2;
  if (const size_t colon = key.rfind(':'); colon != std::string::npos && colon >= from) {  // (not a drive's "C:")
    if (time) *time = bf1943::rotation::TimeOf(key.substr(colon + 1));
    key.erase(colon);
  }
  return key;
}
std::string LevelOf(std::string key) {
  key = KeyOf(key);
  for (const Map& m : kMaps) {
    if (key == m.key) return m.level;
  }
  for (const auto& m : bf::reborn::rush::kMaps)  // ours
    if (key == m.key) return m.level;
  // A custom map (the map editor's, custom_maps.cpp): "custom:<id>".
  if (key.rfind("custom:", 0) == 0) return bf1943::maps::LevelOf(key.substr(7));
  return key;
}
const char* TimeTitle(const std::string& time) {
  return time == "night" ? "Night Ops" : time == "dawn" ? "Daybreak" : time == "plain" ? "Daytime (Classic)" : "?";
}
std::string TitleOf(const std::string& of) {
  const std::string level = Plain(of);  // ours
  for (const Map& m : kMaps) {
    if (level == m.level) return m.title;
  }
  if (const auto* m = bf::reborn::rush::map_of_level(level)) return m->title;  // ours
  // Wake Island Frozen is Wake Island to the bots' data, the map art and the browser (xmas_frozen.cpp).
  if (std::string lower = level; true) {
    for (char& c : lower) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (lower == "levels/wake_island_frozen") return bf1943::frozen::kTitle;  // (frozen::kLevel)
  }
  if (level.size() > 14 && (level.rfind("Levels/Custom_", 0) == 0 || level.rfind("levels/custom_", 0) == 0)) {
    std::string folder = level.substr(7);
    for (char& c : folder) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (const bf1943::LevelVariant* v = bf1943::maps::CustomMapVariant(folder)) return v->title;
  }
  return level;
}

std::filesystem::path DeckFile() {
  const std::filesystem::path dir = REXCVAR_GET(user_data_root);
  return dir.empty() ? std::filesystem::path() : dir / "rotation_deck.txt";
}

void Parse() {
  namespace rot = bf1943::rotation;
  if (g.parsed) return;
  g.parsed = true;
  std::stringstream in(REXCVAR_GET(bf_map_rotation));
  std::string item;
  std::vector<rot::Card> timed;
  while (std::getline(in, item, ',')) {
    std::string time;
    KeyOf(item, &time);
    const std::string level = LevelOf(item);
    if (level.empty()) continue;
    // A custom map with no map file here would leave the server with a level it cannot load: left out, and said.
    if (level.rfind("Levels/Custom_", 0) == 0) {
      std::string id = level.substr(14);
      for (char& c : id) c = char(std::tolower(static_cast<unsigned char>(c)));
      const std::filesystem::path file = bf1943::maps::FindMapFile(id);
      if (file.empty()) {
        REXLOG_WARN("BF rotation: {} left out: no map file {}.bfmap in the maps folders", item, id);
        continue;
      }
      bf1943::maps::Map m;
      std::string why;
      if (!bf1943::maps::Load(file, m, &why)) {
        REXLOG_WARN("BF rotation: {} left out: {} cannot be played: {}", item, file.string(), why);
        continue;
      }
    }
    g.levels.push_back(level);
    timed.push_back({level, time});
    if (PlaysCtf(level)) g_has_ctf = true;  // ours
  }
  g_ctf_round = !g.levels.empty() && PlaysCtf(g.levels[0]) ? 1 : 0;  // ours: the server starts with its first map
  // Reborn Operations: the times its rounds are played at.
  std::stringstream times_in(REXCVAR_GET(bf_rotation_times));
  while (std::getline(times_in, item, ','))
    if (const std::string t = rot::TimeOf(item);
        !t.empty() && std::find(g.deck.times.begin(), g.deck.times.end(), t) == g.deck.times.end())
      g.deck.times.push_back(t);
  if (g.deck.times.empty() || g.levels.empty()) return;
  g.events = true;
  const std::string style = REXCVAR_GET(bf_rotation_style);
  // The list style: the owner's own order; an entry with no time (or one not played here) takes the times in turn.
  if (style == "list") {
    g.list_style = true;
    size_t k = 0;
    for (rot::Card c : timed) {
      if (std::find(g.deck.times.begin(), g.deck.times.end(), c.time) == g.deck.times.end())
        c.time = g.deck.times[k++ % g.deck.times.size()];
      g.list.push_back(c);
    }
  }
  for (const std::string& l : g.levels)
    if (std::find(g.deck.levels.begin(), g.deck.levels.end(), l) == g.deck.levels.end()) g.deck.levels.push_back(l);
  g.deck.max_run = style == "alternate" ? 1 : 2;
  std::stringstream skip_in(REXCVAR_GET(bf_rotation_skip));
  while (std::getline(skip_in, item, ',')) {
    std::string time;
    const std::string key = KeyOf(item, &time);
    if (!key.empty()) g.deck.skip.push_back({LevelOf(key), time});
  }
  if (const std::filesystem::path file = DeckFile(); !file.empty()) {
    std::ifstream f(file);
    std::stringstream text;
    text << f.rdbuf();
    g.deck.Load(text.str());
  }
  std::string said;
  for (const rot::Card& c : g.list_style ? g.list : g.deck.All())
    said += fmt::format("{}{} {}", said.empty() ? "" : ", ", TitleOf(c.level), c.time);
  REXLOG_INFO("BF rotation: Reborn Operations, {} of {} ({} left in the deck, {} rounds remembered)",
              g.list_style ? "the owner's list" : style == "alternate" ? "night and dawn in turn" : "a shuffled deck", said,
              g.deck.cards.size(), g.deck.history.size());
}

void WriteCurrent(const std::string& level) {
  const std::filesystem::path dir = REXCVAR_GET(user_data_root);
  if (dir.empty()) return;
  std::ofstream(dir / "current_map.txt", std::ios::trunc) << TitleOf(level) << "\n";
  REXLOG_INFO("BF rotation: now {}", TitleOf(level));
}

}  // namespace
namespace bf1943::ctf {
void ServerTick(PPCContext& ctx, uint8_t* base);  // ctf.cpp: Capture the Flag's rules (D322)
void RoundChange();  // ours: ctf.cpp, the rotation's next round is about to load (or the first one runs)
// Ours: for ctf.cpp. Asked while the first level is made, before the server's first tick.
bool RotationRound() {
  if (g_ctf_round.load(std::memory_order_relaxed) < 0) {
    std::lock_guard lock(g.mutex);
    Parse();
  }
  return g_ctf_round.load(std::memory_order_relaxed) == 1;
}
bool RotationHasRounds() { return g_has_ctf.load(std::memory_order_relaxed); }
}  // namespace bf1943::ctf
namespace {
// Ours: the level that is played (under g.mutex).
const std::string& NowLevelLocked() { return g.events && !g.now_card.level.empty() ? g.now_card.level : g.levels[g.index % g.levels.size()]; }
// Ours: Rush plays each of its maps twice in a row, the second time with the players on the other side (docs/r2d/rush.md). One entry
// of the rotation is both rounds, at the same hour. True: the first of the two is on.
// An admin who skips the map leaves it, both rounds of it.
bool SidesChangeLocked() { return !g.second && !bf1943::MapSkipped() && ModeOf(NowLevelLocked()) == std::string_view("rush"); }
// The next level, as the rotation has it (under g.mutex). Ours: leaves: the one that comes when this map is skipped.
std::string NextLevelLocked(bool leaves = false) {
  if (!leaves && SidesChangeLocked()) return NowLevelLocked();
  if (g.events) return g.next_card.level.empty() ? g.levels[0] : g.next_card.level;
  return g.levels[(g.index + 1) % g.levels.size()];
}
std::string NextSaid(bool leaves = false) {
  const std::string next = NextLevelLocked(leaves);
  if (!leaves && SidesChangeLocked()) return TitleOf(next) + " (Rush, the sides change)";  // ours
  // Ours: with its mode where the map's name does not say it.
  const std::string title = TitleOf(next) + (PlaysCtf(next) ? " (Capture the Flag)"
                                             : ModeOf(next) == std::string_view("rush") ? " (Rush)"
                                             : ModeOf(next) == std::string_view("large") && next != bf::reborn::large_conquest::kLevel ? " (Large Conquest)"
                                             : ModeOf(next) == std::string_view("air") && next != "Levels/Coral_sea" ? " (Air Superiority)" : "");
  return g.events ? fmt::format("{} on {}", TimeTitle(g.next_card.time), title) : title;
}
// Ours: the round's mode is known before its level loads: to the server's own rules (ctf.cpp) and, as rotation_now.txt, to
// the players' host when that is a program of its own (gmhost.py): "<number> <title> <mode> <time> <next title> <next mode>
// <next time> <round on this map> <the title, mode and time of the map that a skip brings>", tab separated: the round is 1 or 2 in
// Rush and empty elsewhere. Under g.mutex, on the server's thread.
void SayRoundLocked(bool new_round);
void RoundModeLocked() {
  if (g.levels.empty()) return;
  const std::string now = NowLevelLocked(), next = NextLevelLocked();
  const bf::reborn::rush::Map* rush = bf::reborn::rush::map_of_level(now);
  g_ctf_round = PlaysCtf(now) ? 1 : 0;
  bf1943::ctf::RoundChange();
  bf::reborn::rush::round_change(rush, g.second);
  REXLOG_INFO("BF rotation: this round's mode is {} ({}); the next is {} ({})", ModeOf(now), TitleOf(now), ModeOf(next), TitleOf(next));
  SayRoundLocked(true);
}
void SayRoundLocked(bool new_round) {
  static uint32_t number = 0;
  number += new_round;
  const std::filesystem::path dir = REXCVAR_GET(user_data_root);
  if (dir.empty() || g.levels.empty()) return;
  const std::string now = NowLevelLocked(), next = NextLevelLocked(), skip = NextLevelLocked(true);
  const bf::reborn::rush::Map* rush = bf::reborn::rush::map_of_level(now);
  bf::reborn::tick_files::write_bytes(dir / "rotation_now.txt",
      fmt::format("{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\t{}\n", number, TitleOf(now), ModeOf(now), g.events ? g.now_card.time : "",
                  TitleOf(next), ModeOf(next), !g.events ? "" : rush && !g.second ? g.now_card.time : g.next_card.time,
                  !rush ? "" : g.second ? "2" : "1", TitleOf(skip), ModeOf(skip), g.events ? g.next_card.time : ""));
}

// rotation_event.txt (gmhost.py reads it twice a second): "<seq> <time> <title> <next time> <next title>", tab
// separated, written whole (a new file renamed over the old). And the deck's file. Under g.mutex.
void WriteEventLocked() {
  const std::filesystem::path dir = REXCVAR_GET(user_data_root);
  if (dir.empty() || !g.events) return;
  const bf1943::rotation::Card& next = SidesChangeLocked() ? g.now_card : g.next_card;  // ours: Rush's second round
  const std::string line = fmt::format("{}\t{}\t{}\t{}\t{}\n", g.seq, g.now_card.time, TitleOf(g.now_card.level), next.time, TitleOf(next.level));
  const std::filesystem::path tmp = dir / "rotation_event.tmp", file = dir / "rotation_event.txt";
  std::ofstream(tmp, std::ios::trunc | std::ios::binary) << line;
  std::error_code ec;
  std::filesystem::rename(tmp, file, ec);
  if (ec) std::ofstream(file, std::ios::trunc | std::ios::binary) << line;  // (a reader holding it open) in place
  if (const std::filesystem::path deck = DeckFile(); !deck.empty()) std::ofstream(deck, std::ios::trunc) << g.deck.Save();
}

// The pair after now_card (under g.mutex).
bf1943::rotation::Card DealNextLocked() {
  if (g.list_style) return g.list[(g.list_index + 1) % g.list.size()];
  return g.deck.Deal();
}

// The server's first round (its -level, the rotation's first map): its time, and the next pair. Under g.mutex.
void StartEventsLocked(const std::string& level) {
  if (!g.events) return;
  if (g.list_style) {
    g.list_index = 0;
    g.now_card = g.list[0];
  } else {
    g.now_card = g.deck.Deal(level);
  }
  g.deck.Played(g.now_card);
  g.next_card = DealNextLocked();
  ++g.seq;
  g.round_seconds = g.human_seconds = 0, g.round_over = false;
  WriteEventLocked();
  REXLOG_INFO("BF rotation: Reborn Operations: the first round is {} on {}; next {}", TimeTitle(g.now_card.time),
              TitleOf(g.now_card.level), NextSaid());
}

// The level changes to the next pair (under g.mutex): the round just played back into the deck if nobody played it.
void AdvanceLocked() {
  if (SidesChangeLocked()) {  // ours: the same map and hour once more
    g.second = true, g.round_over = false;
    ++g.seq, WriteEventLocked();  // the host begins the hour again
    REXLOG_INFO("BF rotation: {} once more, the players on the other side", TitleOf(NowLevelLocked()));
    return;
  }
  g.second = false;  // ours
  bf1943::MapSkipDone();  // (here, for what is written about the round after the new one)
  if (!g.events) {
    g.index = (g.index + 1) % g.levels.size();
    return;
  }
  const bool nobody = g.round_seconds >= 120 && g.human_seconds < g.round_seconds * 0.5;
  if (nobody && !g.list_style && REXCVAR_GET(bf_rotation_unplayed_back)) {
    g.deck.Unplayed(g.now_card);
    REXLOG_INFO("BF rotation: {} on {} had a player on for {:.0f} s of its {:.0f}: back in the deck",
                TimeTitle(g.now_card.time), TitleOf(g.now_card.level), g.human_seconds, g.round_seconds);
  }
  g.now_card = g.next_card;
  if (g.list_style) g.list_index = (g.list_index + 1) % g.list.size();
  g.deck.Played(g.now_card);
  g.next_card = DealNextLocked();
  for (size_t i = 0; i < g.levels.size(); ++i)
    if (g.levels[i] == g.now_card.level) g.index = i;
  ++g.seq;
  g.round_seconds = g.human_seconds = 0, g.round_over = false;
  WriteEventLocked();
  REXLOG_INFO("BF rotation: Reborn Operations: {} on {} (the time switches as the level loads); next {}",
              TimeTitle(g.now_card.time), TitleOf(g.now_card.level), NextSaid());
}

// A level's name as an eastl string in guest memory {begin, end, capacity end} with its text after it, for the change
// level request (sub_823F7168 copies it into its message at once). 0 when no memory could be had.
uint32_t LevelNameString(uint8_t* base, const std::string& level) {
  static uint32_t scratch = 0;
  if (!scratch) scratch = REX_KERNEL_MEMORY()->SystemHeapAlloc(128);
  if (!scratch) return 0;
  uint8_t* p = base + scratch;
  std::memset(p, 0, 128);
  const uint32_t text = scratch + 16, size = uint32_t(std::min<size_t>(level.size(), 100));
  std::memcpy(p + 16, level.data(), size);
  auto store32 = [&](uint32_t at, uint32_t v) {
    p[at] = uint8_t(v >> 24), p[at + 1] = uint8_t(v >> 16), p[at + 2] = uint8_t(v >> 8), p[at + 3] = uint8_t(v);
  };
  store32(0, text), store32(4, text + size), store32(8, text + size + 1);
  return scratch;
}

// The same level, whatever the case ("Levels/Wake_island_s" and "levels/wake_island_s").
bool SameLevel(const std::string& a, const std::string& b) {
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
           return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
         });
}

// Where the Mission entity (sub_8232EEE8) asks for its next level after a round's end: the return address of its call.
constexpr uint32_t kRoundEndRestart = 0x8232F1BC;
}  // namespace

namespace bf1943 {
int TickRate();         // tick_rate.cpp
void NoteLevelChange();  // modern_mode.cpp: the new level's data gets the server's movement and aiming values again
void TeamBalanceRoundOver();    // team_balance.cpp: nothing moves between a round's end and the next level
void TeamBalanceLevelChange();  // team_balance.cpp: a new level, a new round
void TeamBalanceTick(PPCContext& ctx, uint8_t* base);  // team_balance.cpp: once a second
namespace squads {
void ServerTick(PPCContext& ctx, uint8_t* base);  // squads.cpp: the players' squad requests
}
void BotsLevelChange(PPCContext& ctx, uint8_t* base);  // bots.cpp: the old level's spawn points, bots' kits
void BotsTick(PPCContext& ctx, uint8_t* base);        // bots.cpp: every tick
void BenchExplodeTick(PPCContext& ctx, uint8_t* base);  // bench_explode.cpp
void BenchExplodeLevelChange();                        // bench_explode.cpp: the old level's props gone
namespace careers { void ServerStart(); }  // careers.cpp: the players' careers, their threads
void MatchRulesRoundOver();                         // match_rules.cpp: the round's clock stops
void MatchRulesTick(PPCContext& ctx, uint8_t* base);  // match_rules.cpp: the time limit
bool MapSkipped();   // ours: match_rules.cpp, an admin ended this match
void MapSkipDone();  // ours: match_rules.cpp, the map that an admin skipped is left
int BotsHumansNow();  // bots.cpp: the human players on the server now; -1 not known (no bots running)
}  // namespace bf1943

namespace bf1943 {
// For our GameManager host (gm_host.cpp): the rotation's maps by title, and the one running now ("" before the
// server's first tick, or with no rotation).
std::vector<std::string> RotationTitles() {
  std::lock_guard lock(g.mutex);
  Parse();
  std::vector<std::string> out;
  for (const std::string& level : g.levels) out.push_back(TitleOf(level));
  return out;
}
// Ours: for the host (gm_host.cpp): the map after this round by its title, and whether some of the rotation's rounds are Rush.
std::string RotationNextTitle() {
  std::lock_guard lock(g.mutex);
  Parse();
  return g.levels.empty() ? std::string() : TitleOf(NextLevelLocked());
}
bool RotationHasRush() {
  std::lock_guard lock(g.mutex);
  Parse();
  return std::any_of(g.levels.begin(), g.levels.end(), [](const std::string& l) { return bf::reborn::rush::map_of_level(l) != nullptr; });
}
// Ours: the round's mode as the server lists name it: "conquest", "ctf", "rush", "air" or "large", empty without a rotation. Coral
// Sea is "conquest" there, as gmhost.py says it: planes alone are the original game's own mode for it.
std::string RotationMode() {
  std::lock_guard lock(g.mutex);
  Parse();
  if (g.levels.empty()) return {};
  const std::string& now = NowLevelLocked();
  return now == "Levels/Coral_sea" ? "conquest" : ModeOf(now);
}
// Ours: the oldest game that knows every map and mode of the rotation, empty for every game. manager.py says the same. `flags`:
// all of the match is Capture the Flag, by its setting and not by its maps.
std::string RotationNeeds(bool flags) {
  std::lock_guard lock(g.mutex);
  Parse();
  std::string needs = flags ? "0.4.9" : "";
  for (const std::string& level : g.levels) {
    const std::string_view mode = ModeOf(level);
    if (mode == "rush") return bf::reborn::rush::kNeedsVersion;
    if (bf::reborn::arran::way_of_level(level)) return bf::reborn::arran::kNeedsVersion;
    if (mode != "conquest" && level != "Levels/Coral_sea") needs = "0.4.9";
  }
  return needs;
}
// Ours: for a match's admin who skips the map (match_rules.cpp): what comes next, whether a round is over or the next
// map has only just been asked for, and the next map without waiting for a round's end.
std::string NextMapSaid() {
  std::lock_guard lock(g.mutex);
  Parse();
  return g.levels.empty() ? std::string() : NextSaid(true);
}
bool OnlySidesChange() {  // ours: Rush's first round on this map is over, and the second one comes
  std::lock_guard lock(g.mutex);
  return g.pending && SidesChangeLocked();
}
bool RotationChanging() {
  std::lock_guard lock(g.mutex);
  return g.pending || (g.changed_at != Clock::time_point{} && Clock::now() - g.changed_at < std::chrono::seconds(10));
}
void RotationNextNow() {
  std::lock_guard lock(g.mutex);
  Parse();
  if (g.levels.empty() || g.pending) return;
  g.pending = true, g.round_over = true, g.due = Clock::now();
}
std::string CurrentMapTitle() {
  std::lock_guard lock(g.mutex);
  if (!g.started_logged || g.levels.empty()) return {};
  return TitleOf(g.levels[g.index % g.levels.size()]);
}
}  // namespace bf1943

// RoundOver's per player result: the round has ended. The game itself then restarts the same level, 20 s later (its
// Mission entity's next level, empty: run roundend4), and on TekRantGaming's playtest of 10 Nov 2026 Wake Island loaded
// again and was played until our timer, 45 s after the round's end, loaded the next map. So that restart is held
// (sub_823F7168 below) and the next map loads once the pause between rounds (bf_round_end_delay) is over: one load,
// from the end of round screen to the next map.
REX_EXTERN(__imp__sub_82413900);
REX_HOOK_RAW(sub_82413900) {
  __imp__sub_82413900(ctx, base);
  if (!REXCVAR_GET(server)) return;
  bf1943::TeamBalanceRoundOver();
  bf1943::MatchRulesRoundOver();
  bf1943::xmas_boss::RoundOver();
  bf1943::xmas_coral::RoundOver();
  bf1943::xmas_presents::RoundOver();
  std::lock_guard lock(g.mutex);
  Parse();
  // One map: the same one again (else the server stayed on the end of round screen).
  if (g.levels.empty() || g.pending) return;
  g.pending = true;
  g.round_over = true;  // (the seconds after it are not the round's: unplayed rounds)
  double pause = std::max(0.0, REXCVAR_GET(bf_round_end_delay));
  if (SidesChangeLocked()) pause = std::min(pause, 15.0);  // ours: half time, the same map again
  if (bf1943::MapSkipped()) pause = std::min(pause, 15.0);  // ours: an admin who skips a map waits no 45 s for the next
  g.due = Clock::now() + std::chrono::milliseconds(int64_t(pause * 1000));
  REXLOG_INFO("BF rotation: the round is over; {} in {:.0f} s", NextSaid(), pause);
}

// Every level change the server asks for (the game's own; ours call the original directly): sub_823F7168(eastl
// string* level, flag), called from four places: the Mission entity's next level after a round's end (lr 0x8232F1BC,
// an empty name: this level again), the PreRound entity's restart when there are not enough players (0x82326580), the
// backend's reload of the current level (0x823C2DC8) and Game::loadLevel (0x82405800). After a round's end every
// request is held until the pause between rounds is over (the server's tick then loads the next map), or, once it is
// over, becomes the next map at once. In the 30 s after one of our changes the round end's restart, or a request for
// the map we left, is dropped (a pause shorter than the game's 20 s); anything else goes as the game asks.
REX_EXTERN(__imp__sub_823F7168);
REX_HOOK_RAW(sub_823F7168) {
  if (!REXCVAR_GET(server)) return __imp__sub_823F7168(ctx, base);
  auto load = [&](uint32_t a) {
    return uint32_t(base[a]) << 24 | uint32_t(base[a + 1]) << 16 | uint32_t(base[a + 2]) << 8 | base[a + 3];
  };
  std::string asked;
  if (const uint32_t s = ctx.r3.u32) {
    const uint32_t b = load(s), e = load(s + 4);
    if (b && e > b && e - b < 200) asked.assign(reinterpret_cast<const char*>(base + b), e - b);
  }
  std::string next;
  {
    std::lock_guard lock(g.mutex);
    Parse();
    const auto now = Clock::now();
    if (g.pending && !g.levels.empty()) {
      next = bf1943::frozen::LevelFor(Plain(NextLevelLocked()));  // Wake Island Frozen in Wake Island's place when it is on
      if (now < g.due) {
        REXLOG_INFO("BF rotation: the game restarts {} after the round's end (lr {:08X}): held, {} in {:.0f} s",
                    asked.empty() ? "its level" : TitleOf(asked), uint32_t(ctx.lr), TitleOf(next),
                    std::chrono::duration<double>(g.due - now).count());
        return;
      }
    } else if (g.changed_at != Clock::time_point{} && now - g.changed_at < std::chrono::seconds(30) &&
               (uint32_t(ctx.lr) == kRoundEndRestart || (!asked.empty() && SameLevel(asked, Plain(g.changed_from))))) {
      REXLOG_INFO("BF rotation: the game restarts {} just after our change to {} (lr {:08X}): dropped",
                  asked.empty() ? "its level" : TitleOf(asked), TitleOf(g.levels[g.index % g.levels.size()]),
                  uint32_t(ctx.lr));
      return;
    }
  }
  const uint32_t name = next.empty() ? 0 : LevelNameString(base, next);
  if (!name) {
    REXLOG_INFO("BF rotation: the game changes the level to {} (lr {:08X})", asked.empty() ? "its own" : asked,
                uint32_t(ctx.lr));
    bf1943::xmas_presents::LevelChange();  // before the unload (run p3's "*** STOP")
    bf1943::ctf::LevelChange();
    bf::reborn::rush::level_change();  // ours
    bf1943::TeamBalanceLevelChange();
    bf1943::BotsLevelChange(ctx, base);
    bf1943::BenchExplodeLevelChange();
    return __imp__sub_823F7168(ctx, base);
  }
  {
    std::lock_guard lock(g.mutex);
    g.pending = false;
    g.changed_from = g.levels[g.index % g.levels.size()], g.changed_at = Clock::now();
    AdvanceLocked();  // Reborn Operations: the new pair to rotation_event.txt as the load starts
    RoundModeLocked();  // ours
  }
  REXLOG_INFO("BF rotation: the game restarts {} after the round's end (lr {:08X}): {} ({}) instead",
              asked.empty() ? "its level" : TitleOf(asked), uint32_t(ctx.lr), TitleOf(next), next);
  bf1943::xmas_presents::LevelChange();
  bf1943::ctf::LevelChange();
  bf::reborn::rush::level_change();  // ours
  PPCContext call = ctx;
  call.r3.u64 = name;
  __imp__sub_823F7168(call, base);
  ctx.r3 = call.r3;
  bf1943::NoteLevelChange();  // the new level's data: the modern mode's values again (modern_mode.cpp)
  bf1943::TeamBalanceLevelChange();
  bf1943::BotsLevelChange(ctx, base);
  bf1943::BenchExplodeLevelChange();
  WriteCurrent(next);
}

// A damaged server restarts between rounds (the Community Night 1 crash report, 4 Dec
// 2026: each of that day's four crashes came 48 s to 4.7 minutes after a guard of game_fixes.cpp had passed over damage,
// a block freed twice, a freed node still in a scene tree, a released object: the guard saves that moment, but the
// server plays on with a stale pointer somewhere, and its crash then dropped every player mid-round). Once a guard has
// passed over damage (bf1943::ServerDamageSeen) the server ends its process when the round is over, at the end of the
// pause between rounds where the next level would load, and its manager starts it again within seconds (on the
// rotation's first map); with no player on (the bots' count) it ends at once. Players are dropped either way, but
// between rounds rather than in a crash in the middle of one. false: it plays on.
REXCVAR_DEFINE_BOOL(bf_server_restart_when_damaged, true, "BF1943",
                    "Dedicated server: once a crash guard has passed over damage, the server restarts at the round's end "
                    "(at once when no player is on)");
namespace bf1943 {
uint32_t ServerDamageSeen(std::string* what);  // game_fixes.cpp: damage its guards passed over (0: none)
}
[[noreturn]] static void EndDamagedServer(const char* when) {
  std::string what;
  bf1943::ServerDamageSeen(&what);
  REXLOG_ERROR("BF server: ending the process {} so its manager starts it again: its crash guards passed over damage "
               "({}; bf_server_restart_when_damaged)",
               when, what);
  bf::reborn::tick_files::finish_all();  // what the tick handed over
  rex::log::Flush();
  // (Windows: TerminateProcess, not _Exit, as bots.cpp's navbuild exit. _Exit still unloads the DLLs: the null GPU's
  // teardown aborted in one, and the crash report it set off hung under the loader lock, the process left standing with
  // its port and its manager waiting: xmas-crash soak2, 14 Dec 2026, 6 minutes until it was closed by hand.)
#if defined(_WIN32)
  TerminateProcess(GetCurrentProcess(), 3u);
#endif
  std::_Exit(3);
}
// Each tick: a damaged server with nobody on ends at once (checked once a second).
static void EndDamagedServerIfEmpty() {
  if (!REXCVAR_GET(bf_server_restart_when_damaged)) return;
  static Clock::time_point next{};
  const auto now = Clock::now();
  if (now < next) return;
  next = now + std::chrono::seconds(1);
  if (!bf1943::ServerDamageSeen(nullptr)) return;
  static Clock::time_point damaged_at{};
  if (damaged_at == Clock::time_point{}) {
    damaged_at = now;
    std::string what;
    bf1943::ServerDamageSeen(&what);
    REXLOG_WARN("BF server: crash guards passed over damage ({}): the server restarts at the round's end, or at once "
                "with nobody on (bf_server_restart_when_damaged)",
                what);
    // gmhost.py tells the players (the chat and the broadcast box) when this file's time changes.
    std::error_code ec;
    const std::filesystem::path dir = REXCVAR_GET(user_data_root);
    if (!dir.empty() && std::filesystem::is_directory(dir, ec))
      std::ofstream(dir / "restart_notice.txt", std::ios::trunc) << what << "\n";
  }
  // 10 s after it was first seen (a player's join that counted none yet), and only with the bots' count known as none.
  if (now - damaged_at > std::chrono::seconds(10) && bf1943::BotsHumansNow() == 0) EndDamagedServer("now, with no player on");
}

// ---- Ours: the maps that this PC makes itself (level_variants.h) ----
// The game's loader ends the program on a level that is not there. So the first map is had before the game starts, the others are made
// behind it by a thread that stays out of the way, and each is looked at once more before the change to it. One that this PC cannot make
// leaves the rotation with a line in the log that says why, and the server goes on with the others. With none left it ends (exit code 4),
// and the page of the game that started it says the reason, or the server manager.
REXCVAR_DECLARE(std::string, cl);
namespace bf1943 {
void GmHostNoMap(const std::string& why, const std::string& trouble);  // gm_host.cpp
}
namespace {
std::string FolderOf(const std::string& of) {  // "Levels/Wake_island_rush": wake_island_rush
  std::string level = Plain(of);
  for (char& c : level) c = char(std::tolower(static_cast<unsigned char>(c)));
  return level.rfind("levels/", 0) == 0 ? level.substr(7) : level;
}
std::mutex g_cannot_mutex;
std::vector<std::string> g_cannot;  // the folders of those that the thread behind the first map could not make

[[noreturn]] void EndWithoutMaps(const bf::reborn::level_making::Trouble& trouble) {
  const std::string why = bf::reborn::level_making::words(trouble);
  REXLOG_ERROR("BF server: ending the process: this PC cannot make any of its maps. {}", why);
  bf1943::GmHostNoMap(why, bf::reborn::level_making::packed(trouble));
  bf::reborn::tick_files::finish_all();  // what the tick handed over
  rex::log::Flush();
#if defined(_WIN32)
  TerminateProcess(GetCurrentProcess(), 4u);
#endif
  std::_Exit(4);
}

// Under g.mutex: this level comes no more. With the one that is played now it is the one before it, so that the next is the right one.
void LeaveOutLocked(const std::string& folder) {
  const auto trouble = bf1943::LevelTrouble(folder);
  const auto level_is = [&](const std::string& level) { return FolderOf(level) == folder; };
  const auto card_is = [&](const bf1943::rotation::Card& c) { return level_is(c.level); };
  const auto leave = [](auto& list, size_t& index, const auto& is) {
    const size_t before = size_t(std::count_if(list.begin(), list.begin() + std::ptrdiff_t(std::min(index + 1, list.size())), is));
    std::erase_if(list, is);
    index = index >= before ? index - before : list.empty() ? 0 : list.size() - 1;
  };
  const size_t had = g.levels.size();
  leave(g.levels, g.index, level_is);
  if (g.levels.size() == had) return;
  REXLOG_ERROR("BF rotation: {} left out: this PC cannot make it. {}", folder, bf::reborn::level_making::words(trouble));
  if (g.levels.empty()) EndWithoutMaps(trouble);
  if (g.events) {
    leave(g.list, g.list_index, card_is);
    std::erase_if(g.deck.levels, level_is), std::erase_if(g.deck.cards, card_is);
    if (card_is(g.next_card) && !g.now_card.level.empty() && (!g.list_style || !g.list.empty())) g.next_card = DealNextLocked();
  }
  if (g.started_logged) SayRoundLocked(false), WriteEventLocked();
}
}  // namespace
namespace bf1943 {
std::string RotationNextLevel() {  // the folder of the level after this round's (rush_server.inc tells the players)
  std::lock_guard lock(g.mutex);
  Parse();
  return g.levels.empty() ? std::string() : FolderOf(NextLevelLocked());
}
void RotationFirstMap() {
  std::string line = REXCVAR_GET(cl);
  const size_t word = line.find("-level ");
  if (word == std::string::npos) return;
  const size_t from = word + 7, size = std::min(line.find(' ', from), line.size()) - from;
  std::string first = line.substr(from, size);
  std::vector<std::string> later;
  std::unique_lock lock(g.mutex);
  Parse();
  // The one that it is to begin with, and then as the rotation goes on.
  while (!HaveLevel(FolderOf(first))) {
    if (g.levels.empty()) EndWithoutMaps(LevelTrouble(FolderOf(first)));
    const std::string gone = FolderOf(first);
    LeaveOutLocked(gone);
    g.index = g.list_index = 0;
    if (g.levels.empty() || FolderOf(g.levels[0]) == gone) EndWithoutMaps(LevelTrouble(gone));  // (named by the command line alone)
    first = Plain(g.levels[0]);
    REXCVAR_SET(cl, line.replace(from, line.size() > from ? std::min(line.find(' ', from), line.size()) - from : 0, first));
    if (g_ctf_round >= 0) g_ctf_round = PlaysCtf(g.levels[0]) ? 1 : 0;
    REXLOG_WARN("BF rotation: the server begins with {}", TitleOf(first));
  }
  for (const std::string& level : g.levels)
    if (const std::string folder = FolderOf(level); folder != FolderOf(first) && std::find(later.begin(), later.end(), folder) == later.end()) later.push_back(folder);
  lock.unlock();
  if (later.empty()) return;
  std::thread([later] {
    for (const std::string& folder : later)
      if (!HaveLevel(folder, true) && LevelTrouble(folder)) {
        std::lock_guard hold(g_cannot_mutex);
        g_cannot.push_back(folder);
      }
  }).detach();
}
}  // namespace bf1943

// The server's tick: the next level when the round end's delay is over and the game did not restart the level.
REX_EXTERN(__imp__sub_824123F0);
namespace bf1943 {
void ModernModeTick(uint8_t* base);  // modern_mode.cpp: the movement and aiming values for this server's mode
void GmHostStart();  // gm_host.cpp: our GameManager host, once (bf_gm_backend)
void InstallNullPageGuardOnce();  // crash_report.cpp: a server draws no frame, so the guard comes with its first tick
void TickProbeBegin();  // server_tick_probe.cpp: a long tick's stack (Linux, BF_TICK_PROBE)
void TickProbeEnd();
#if defined(BF_DEV_TOOLS)
void RunGameFixTest(PPCContext& ctx, uint8_t* base);  // game_fixes.cpp: the empty slot guard, tested once
void DevFrameTraceTick();                             // dev_call_rate.cpp: BF_DEV_FRAME_TRACE
#endif
}  // namespace bf1943
// What the calling thread has cost so far (14 Nov 2026, the 60 Hz servers' "desyncing, rubber banding": the US
// server's log had single ticks of 100 to 300 ms among ticks of half a millisecond, with nothing to say what they
// waited for): its time on the processor, and how often it stopped running, by its own choice (a wait) and because
// the system took the processor away. A tick that took long with little processor time was waiting, not working.
struct ThreadCost {
  double cpu_ms = 0;
  long waits = 0, taken = 0;  // voluntary and involuntary context switches (Linux; 0 on Windows)
};
static ThreadCost ThreadCostNow() {
  ThreadCost c;
#if defined(_WIN32)
  FILETIME made, ended, kernel, user;
  if (GetThreadTimes(GetCurrentThread(), &made, &ended, &kernel, &user)) {
    const auto ticks = [](const FILETIME& t) { return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    c.cpu_ms = double(ticks(kernel) + ticks(user)) / 10000.0;
  }
#else
  timespec ts{};
  if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) == 0) c.cpu_ms = double(ts.tv_sec) * 1000.0 + double(ts.tv_nsec) / 1e6;
#if defined(RUSAGE_THREAD)
  rusage u{};
  if (getrusage(RUSAGE_THREAD, &u) == 0) c.waits = u.ru_nvcsw, c.taken = u.ru_nivcsw;
#endif
#endif
  return c;
}
// The machine's processors as Linux counts them (/proc/stat's first line): all their time, and the part the host of
// a virtual machine gave to others ("steal"). False elsewhere.
static bool MachineTimes(double& total, double& stolen) {
#if defined(_WIN32)
  (void)total, (void)stolen;
  return false;
#else
  std::ifstream stat("/proc/stat");
  std::string name;
  double v[8] = {};
  if (!(stat >> name) || name != "cpu") return false;
  for (double& x : v)
    if (!(stat >> x)) return false;
  total = 0;
  for (double x : v) total += x;
  stolen = v[7];
  return true;
#endif
}

// The process's memory in MB (17 Nov 2026: servers run for days and nothing showed whether they grow): Windows' private
// bytes (what the process has committed, the guest's memory included), Linux's resident set. 0 when not known.
static double ProcessMemoryMb() {
#if defined(_WIN32)
  PROCESS_MEMORY_COUNTERS_EX pmc{};
  if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc)))
    return double(pmc.PrivateUsage) / (1024.0 * 1024.0);
  return 0;
#else
  std::ifstream statm("/proc/self/statm");
  double size = 0, resident = 0;
  if (!(statm >> size >> resident)) return 0;
  return resident * double(sysconf(_SC_PAGESIZE)) / (1024.0 * 1024.0);
#endif
}

// The guest's memory, every 5 minutes (1 Dec 2026: a Linux server holds ~2.6 GB of guest memory, the console had 512
// MB): what the title has committed (its pages and the heaps' committed pages) against what the process holds. The SDK
// gives no memory back when the title decommits (only the pages' protection changes), so what was ever touched stays.
static std::string GuestMemoryText() {
  auto* state = rex::system::kernel_state();
  if (!state || !state->memory()) return {};
  auto* memory = state->memory();
  constexpr double kMb = 1024.0 * 1024.0;
  std::string text = fmt::format("the title's pages {:.0f} MB", double(memory->space().GetTitlePages()) * 4096 / kMb);
  for (uint32_t a : {0x40000000u, 0x80000000u, 0x90000000u, 0xA0000000u})
    if (auto* heap = memory->LookupHeap(a))
      text += fmt::format(", heap {:08X} {:.0f} MB committed", a, double(heap->GetCommittedPages()) * heap->GetPageSize() / kMb);
#if !defined(_WIN32)
  // The guest memory's file (memfd): the pages it holds, whatever maps them.
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator("/proc/self/fd", ec)) {
    std::error_code ec2;
    const std::string target = std::filesystem::read_symlink(entry.path(), ec2).string();
    if (ec2 || target.find("memfd:bf1943_guest_memory") == std::string::npos) continue;  // our runtime's name for it
    struct stat st{};
    if (stat(entry.path().c_str(), &st) == 0)
      text += fmt::format("; its memory file holds {:.0f} MB of {:.0f}", double(st.st_blocks) * 512 / kMb,
                          double(st.st_size) / kMb);
    break;
  }
#endif
  if (const double mb = ProcessMemoryMb(); mb > 0) text += fmt::format("; the process {:.0f} MB", mb);
  return text;
}

// The server's own tick rate, logged every 30 s (a dedicated server only): how many ticks a second, the longest gap
// between two and the tick's own time, so a server on a slow machine shows in its log (TekRantGaming's 7 Nov 2026 play test:
// the frame rate fell on the larger maps of the official server, a Hetzner machine, and not on Wake Island).
// 14 Nov 2026: each stall is said as it happens too (a tick of 50 ms or more, or as long between two ticks), with
// what the thread cost meanwhile, and each 30 s how many there were, the machine's processors, its load and what its
// host took away.
// The server's tick watchdog (17 Nov 2026): a server that stops ticking with its process alive (a deadlock, a loop
// with no fault) keeps its players and its place in the list and nothing restarts it, since the manager and systemd
// only see a process end. A thread started with the first tick checks every 5 s; after bf_server_hang_seconds with no
// tick it logs and ends the process (a crash report with a minidump on Windows, a core dump on Linux), and the
// manager starts the server again. A level load ticks too (its longest tick on the official servers is under a second).
// 30 Nov 2026 (srv-0486): the watchdog begins at the server's start (ServerStarting, server_mode.cpp), so a server that
// hangs in its first level's load, before any tick, is ended too, after bf_server_start_hang_seconds.
std::atomic<int64_t> g_last_tick_ms{0};
std::atomic<bool> g_ticked{false};  // the first tick has come (the watchdog's limit is then bf_server_hang_seconds)
int64_t SteadyMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}
void StartTickWatchdogOnce() {
  static const bool started = [] {
    const double limit = REXCVAR_GET(bf_server_hang_seconds), start_limit = REXCVAR_GET(bf_server_start_hang_seconds);
    if (limit <= 0 && start_limit <= 0) return true;
    if (!g_last_tick_ms.load()) g_last_tick_ms.store(SteadyMs());
    std::thread([limit, start_limit] {
      for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(5));
        const bool ticked = g_ticked.load(std::memory_order_relaxed);
        const double lim = ticked ? limit : start_limit;
        if (lim <= 0) continue;
        const int64_t seen = g_last_tick_ms.load(std::memory_order_relaxed);
        double quiet = double(SteadyMs() - seen) / 1000.0;
        if (quiet < lim) continue;
        // Still no tick 3 s later: a machine that slept or a paused virtual machine wakes this thread and the tick's
        // at once, and the tick then runs within milliseconds.
        std::this_thread::sleep_for(std::chrono::seconds(3));
        if (g_last_tick_ms.load(std::memory_order_relaxed) != seen) continue;
        quiet = double(SteadyMs() - seen) / 1000.0;
        {
          if (ticked)
            REXLOG_ERROR("BF server hang: no tick for {:.0f} s (bf_server_hang_seconds {:.0f}): ending the process so "
                         "its manager starts it again",
                         quiet, limit);
          else
            REXLOG_ERROR("BF server hang: no first tick {:.0f} s after the start (bf_server_start_hang_seconds {:.0f}): "
                         "ending the process so its manager starts it again",
                         quiet, start_limit);
          bf::reborn::tick_files::finish_all();  // what the tick handed over
          rex::log::Flush();
#if defined(_WIN32)
          // An exception of our own, so the crash report and its minidump (every thread's stack, the stuck tick's
          // included) are written; abort() is a fail fast that ends the process before any report.
          RaiseException(0xE0000BF1, EXCEPTION_NONCONTINUABLE, 0, nullptr);
#endif
          std::abort();  // Linux: SIGABRT, the abort's stack in game.out and a core dump
        }
      }
    }).detach();
    REXLOG_INFO("BF server: tick watchdog on ({:.0f} s without a tick ends the process; {:.0f} s to the first tick)", limit,
                start_limit);
    return true;
  }();
  (void)started;
}
namespace bf1943 {
void StartTickWatchdogEarly() { StartTickWatchdogOnce(); }  // server_mode.cpp: at the dedicated server's start
}  // namespace bf1943

// The machine's witness (20 Nov 2026, the US Central test server, a Contabo KVM VPS): its stalls came in the first six
// seconds of every minute and said "it was working", yet with the game server stopped a plain Python loop on the same
// machine stood still at the same seconds, every processor at once, idle ones too. The host stops running the whole
// machine and tells it nothing (it gives no steal time), so the paused time counts as the tick thread's own processor
// time. A thread that only sleeps, waking every 20 ms, is held as well when the machine stands still: a stall it was
// silent through is the machine's, not the tick's. It costs 50 wakes a second.
constexpr int64_t kWitnessPeriodUs = 20000;
std::atomic<int64_t> g_witness_seen_us{0};                         // its latest wake
std::atomic<int64_t> g_witness_from_us{0}, g_witness_to_us{0};     // its latest late wake: silent from, to
std::atomic<uint32_t> g_witness_stands{0};                         // late wakes of 50 ms or more
std::atomic<int64_t> g_witness_still_us{0};                        // their time held, all of them
static int64_t SteadyUs() {
  return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count();
}
static void StartMachineWitnessOnce() {
  static const bool started = [] {
    g_witness_seen_us.store(SteadyUs(), std::memory_order_relaxed);
    std::thread([] {
      auto next = Clock::now();
      for (;;) {
        next += std::chrono::microseconds(kWitnessPeriodUs);
        std::this_thread::sleep_until(next);
        const int64_t now = SteadyUs(), seen = g_witness_seen_us.load(std::memory_order_relaxed);
        const int64_t held = now - seen - kWitnessPeriodUs;
        if (held >= 30000) {
          g_witness_from_us.store(seen + kWitnessPeriodUs, std::memory_order_relaxed);
          g_witness_to_us.store(now, std::memory_order_release);  // after "from": a reader that sees it sees both
          if (held >= 50000) {
            g_witness_stands.fetch_add(1, std::memory_order_relaxed);
            g_witness_still_us.fetch_add(held, std::memory_order_relaxed);
          }
        }
        g_witness_seen_us.store(now, std::memory_order_relaxed);
        if (const auto t = Clock::now(); next < t) next = t;  // no wakes to catch up after a stand
      }
    }).detach();
    return true;
  }();
  (void)started;
}
// How much of [from, to] the witness was held through (beyond its own 20 ms): the machine stood still that long.
static double MachineStillMs(int64_t from_us, int64_t to_us) {
  const auto overlap = [&](int64_t a, int64_t b) { return std::max<int64_t>(0, std::min(b, to_us) - std::max(a, from_us)); };
  const int64_t to = g_witness_to_us.load(std::memory_order_acquire), from = g_witness_from_us.load(std::memory_order_relaxed);
  const int64_t seen = g_witness_seen_us.load(std::memory_order_relaxed);
  // Its latest late wake, and a stand it is still in (not woken yet as the tick goes on).
  return double(std::max(overlap(from, to), overlap(seen + kWitnessPeriodUs, to_us))) / 1000.0;
}

// work_ms: the whole tick, the game's own and ours after it (bots, team balance, rules: 30 Nov 2026, until then the line
// said the game's own only, and a server's bots, often the larger part, were nowhere in it); ours_ms: ours alone.
// The last 30 s window's whole tick work, average ms, and a count of windows (bots.cpp: the bots' load cap).
std::atomic<double> g_window_work_ms{0.0};
std::atomic<uint64_t> g_window_count{0};
namespace bf1943 {
double ServerTickWorkAverage(uint64_t* window) {
  if (window) *window = g_window_count.load(std::memory_order_acquire);
  return g_window_work_ms.load(std::memory_order_relaxed);
}
}  // namespace bf1943
static void NoteServerTick(double work_ms, double ours_ms, const ThreadCost& before, const ThreadCost& after) {
  bf1943::InstallNullPageGuardOnce();
  g_last_tick_ms.store(SteadyMs(), std::memory_order_relaxed);
  g_ticked.store(true, std::memory_order_relaxed);
  StartTickWatchdogOnce();
  StartMachineWitnessOnce();
  static Clock::time_point window{}, last{};
  static uint32_t ticks = 0, slow25 = 0, slow100 = 0, gaps50 = 0, said = 0, machine_stalls = 0;
  static double longest_gap = 0, work_total = 0, work_longest = 0, ours_total = 0, ours_longest = 0;
  // The gaps between tick starts in quarter milliseconds (up to 100 ms; longer ones in the last bucket), for how even
  // the ticks are (30 Nov 2026: the players' view of a 60 tick server is its evenness as much as its rate).
  static std::array<uint32_t, 401> gaps{};
  static uint32_t missed = 0;  // gaps of one and a half ticks or more: a tick that came a whole tick late
  static ThreadCost last_after;
  static double machine_total = 0, machine_stolen = 0;
  static bool machine = false;
  constexpr double kStallMs = 50.0;
  constexpr uint32_t kSaidPerWindow = 20;
  const auto now = Clock::now();
  const int64_t now_us = std::chrono::duration_cast<std::chrono::microseconds>(now.time_since_epoch()).count();
  const int64_t work_us = int64_t(work_ms * 1000.0);
  // A stall the witness was held through for half its time or more: the whole machine stood still, not the thread.
  const auto still_words = [&](double stall_ms, int64_t from_us, int64_t to_us) -> std::string {
    const double still = MachineStillMs(from_us, to_us);
    if (still < stall_ms * 0.5) return {};
    ++machine_stalls;
    return fmt::format("the whole machine stood still for {:.0f} ms of it (a thread that only sleeps was held as long: "
                       "the machine's host did not run it)",
                       still);
  };
  if (last != Clock::time_point{}) {
    // From the last tick's end to this one's start: the game's own wait for the next tick, and whatever held it.
    const double gap = std::chrono::duration<double, std::milli>(now - last).count();
    longest_gap = std::max(longest_gap, gap);
    const double between = gap - work_ms;
    if (between >= kStallMs) {
      ++gaps50;
      const int64_t last_us = std::chrono::duration_cast<std::chrono::microseconds>(last.time_since_epoch()).count();
      const std::string still = still_words(between, last_us, now_us - work_us);
      if (said++ < kSaidPerWindow)
        REXLOG_WARN("BF server stall: {:.0f} ms between two ticks ({:.1f} ms of it on the processor; the thread waited {} "
                    "times and had the processor taken {} times){}{}",
                    between, before.cpu_ms - last_after.cpu_ms, before.waits - last_after.waits,
                    before.taken - last_after.taken, still.empty() ? "" : ": ", still);
    }
  } else {
    window = now;
    machine = MachineTimes(machine_total, machine_stolen);
    REXLOG_INFO("BF server: {} processors on this machine", std::thread::hardware_concurrency());
  }
  if (work_ms >= kStallMs) {
    std::string why = still_words(work_ms, now_us - work_us, now_us);
    if (why.empty()) why = after.cpu_ms - before.cpu_ms >= work_ms * 0.7 ? "it was working" : "it was waiting";
    if (said++ < kSaidPerWindow)
      REXLOG_WARN("BF server stall: a tick took {:.0f} ms, {:.1f} ms of it on the processor (the thread waited {} times "
                  "and had the processor taken {} times): {}",
                  work_ms, after.cpu_ms - before.cpu_ms, after.waits - before.waits, after.taken - before.taken, why);
  }
  // Evenness: from one tick's start to the next's (the game's own tick starts it; its sends to the players are in it).
  static Clock::time_point last_start{};
  const auto start = now - std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double, std::milli>(work_ms));
  if (last_start != Clock::time_point{}) {
    const double between_starts = std::chrono::duration<double, std::milli>(start - last_start).count();
    ++gaps[std::min<size_t>(400, size_t(std::max(0.0, between_starts) * 4.0))];
    missed += between_starts >= 1500.0 / bf1943::TickRate();
  }
  last_start = start;
  last = now;
  last_after = after;
  ++ticks;
  slow25 += work_ms >= 25.0, slow100 += work_ms >= 100.0;
  work_total += work_ms;
  work_longest = std::max(work_longest, work_ms);
  ours_total += ours_ms;
  ours_longest = std::max(ours_longest, ours_ms);
  const double seconds = std::chrono::duration<double>(now - window).count();
  if (seconds < 30.0) return;
  std::string host;
  double total = 0, stolen = 0;
  if (machine && MachineTimes(total, stolen) && total > machine_total) {
    host = fmt::format("; the machine's host took {:.1f}% of its processor time", 100.0 * (stolen - machine_stolen) / (total - machine_total));
    machine_total = total, machine_stolen = stolen;
  }
#if !defined(_WIN32)
  double load[3] = {};
  if (getloadavg(load, 3) >= 1) host += fmt::format(", load {:.2f}", load[0]);
#endif
  if (const double mb = ProcessMemoryMb(); mb > 0) host += fmt::format("; memory {:.0f} MB", mb);
  // The witness's stands since the last report: how often the whole machine stood still, ticks or not.
  const uint32_t stands = g_witness_stands.exchange(0, std::memory_order_relaxed);
  const double still_ms = double(g_witness_still_us.exchange(0, std::memory_order_relaxed)) / 1000.0;
  if (stands > 0 || machine_stalls > 0)
    host += fmt::format("; the whole machine stood still {} times (50 ms or more, {:.0f} ms in all), {} of the stalls in "
                        "those",
                        stands, still_ms, machine_stalls);
  // The gap below which a share of all gaps falls (a bucket's upper edge, in ms).
  const auto gap_at = [&](double share) {
    uint64_t total = 0, seen = 0;
    for (uint32_t c : gaps) total += c;
    for (size_t i = 0; i < gaps.size(); ++i)
      if ((seen += gaps[i]) >= share * double(total)) return double(i + 1) / 4.0;
    return longest_gap;
  };
  REXLOG_INFO("BF server ticks: {:.1f} a second over {:.0f} s, longest gap {:.1f} ms; gaps p50 {:.2f} p99 {:.2f} p99.9 {:.2f} ms, "
              "{} a tick late; the tick's work {:.2f} ms average ({:.2f} of it ours: bots, balance, rules), {:.1f} ms longest "
              "({:.1f} ours); {} ticks of 25 ms or more, {} of 100 ms or more, {} waits of 50 ms or more between ticks{}",
              ticks / seconds, seconds, longest_gap, gap_at(0.5), gap_at(0.99), gap_at(0.999), missed, work_total / ticks,
              ours_total / ticks, work_longest, ours_longest, slow25, slow100, gaps50, host);
  g_window_work_ms.store(work_total / ticks, std::memory_order_relaxed);
  if (g_window_count.fetch_add(1, std::memory_order_release) % 10 == 1)
    if (const std::string mem = GuestMemoryText(); !mem.empty()) REXLOG_INFO("BF server memory: {}", mem);
  window = now, ticks = slow25 = slow100 = gaps50 = said = machine_stalls = missed = 0;
  longest_gap = work_total = work_longest = ours_total = ours_longest = 0;
  gaps.fill(0);
}

#if defined(BF_DEV_TOOLS)
namespace {
// BF_DEV_MOVE_SPAWNS=<x,y,z>[;<x,y,z>...]><x,y,z>[|<more>...] (tests, a dedicated server): every copy in memory of a position
// given first (spawn points' positions, the level file's exact values: three floats together) becomes the last
// position, so the test's soldier spawns there (Wake Island: the carrier's spawn points moved to the airfield's flag,
// to take it and reach the air raid bunker). Looked for every 3 s in the server's first 5 minutes.
// A test aid only: it writes over every match in memory, not only the spawn points. On 16 Nov 2026 (the US carrier's 7
// moved onto the Japanese carrier) two servers crashed 24 and 26 s after a player's game was killed ("Unhandled guest
// access violation: write", sub_826230C8 in the free sub_82624D90, from the server tick); the same steps without it,
// on the same build and on 0.4.6.7, never crashed (runs killtest1 to 3, oldsrv1, drop1). Do not read a crash in a run
// that used it as the game's.
void DevMoveSpawns(uint8_t* base) {
  // Groups separated by "|", each its own target (the test's two teams to two places).
  struct Group {
    std::vector<std::array<uint32_t, 3>> from;
    std::array<uint32_t, 3> to{};
  };
  struct Config {
    std::vector<Group> groups;
    bool on = false;
  };
  static const Config cfg = [] {
    Config c;
    const char* v = std::getenv("BF_DEV_MOVE_SPAWNS");
    if (!v || !*v) return c;
    auto parse = [](const std::string& item, std::array<uint32_t, 3>& out) {
      float f[3] = {};
      if (std::sscanf(item.c_str(), "%f,%f,%f", &f[0], &f[1], &f[2]) != 3) return false;
      for (int i = 0; i < 3; ++i) std::memcpy(&out[i], &f[i], 4);
      return true;
    };
    const std::string all = v;
    for (size_t g0 = 0; g0 <= all.size();) {
      const size_t g1 = std::min(all.find('|', g0), all.size());
      const std::string text = all.substr(g0, g1 - g0);
      g0 = g1 + 1;
      const size_t arrow = text.find('>');
      if (arrow == std::string::npos) continue;
      Group g;
      for (size_t pos = 0; pos < arrow;) {
        const size_t semi = std::min(text.find(';', pos), arrow);
        std::array<uint32_t, 3> a{};
        if (parse(text.substr(pos, semi - pos), a)) g.from.push_back(a);
        pos = semi + 1;
      }
      if (parse(text.substr(arrow + 1), g.to) && !g.from.empty()) c.groups.push_back(g);
    }
    c.on = !c.groups.empty();
    return c;
  }();
  if (!cfg.on) return;
  static Clock::time_point first{}, next{};
  const auto now = Clock::now();
  if (first == Clock::time_point{}) first = now;
  if (now < next || now - first > std::chrono::minutes(5)) return;
  next = now + std::chrono::seconds(3);
  auto be = [](const uint8_t* m) { return uint32_t(m[0]) << 24 | uint32_t(m[1]) << 16 | uint32_t(m[2]) << 8 | m[3]; };
  int moved = 0;
  std::string where;
  static const bool near_on = [] {
    const char* v = std::getenv("BF_DEV_MOVE_SPAWNS_NEAR");
    return v && *v == '1';
  }();
  static int near_said = 0;
#if !defined(_WIN32)
  (void)be;
  static bool told = false;
  if (!told) {
    told = true;
    REXLOG_INFO("BF dev move spawns: the memory scan is Windows only");
  }
  return;
#else
  for (uint64_t a = 0x00100000; a < 0x100000000ull;) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(base + a, &mbi, sizeof(mbi))) break;
    const uint64_t start = uint64_t(static_cast<const uint8_t*>(mbi.BaseAddress) - base);
    const uint64_t end = start + mbi.RegionSize;
    const bool writable = mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
                          (mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE));
    // The physical memory's other views (0xA0000000 and up) alias the same bytes: one pass is enough.
    if (writable && start >= 0x00100000ull && start < 0xA0000000ull)
      for (uint64_t p = (std::max<uint64_t>(start, 0x00100000ull) + 3) & ~3ull; p + 12 <= end; p += 4) {
        uint8_t* m = base + p;
        const uint32_t x = be(m);
        for (const Group& g : cfg.groups)
        for (const auto& f : g.from) {
          if (x != f[0] || be(m + 4) != f[1] || be(m + 8) != f[2]) {
            // BF_DEV_MOVE_SPAWNS_NEAR=1: the scans also name every three floats within 15 m of a given position (and its height to 5 cm) (the copies
            // the game spawns from, when they are not the level file's exact values).
            if (near_on && near_said < 80) {
              float q[3];
              for (int i = 0; i < 3; ++i) {
                const uint32_t u = be(m + i * 4), t = f[i];
                float a, b;
                std::memcpy(&a, &u, 4), std::memcpy(&b, &t, 4);
                q[i] = std::abs(a - b) < (i == 1 ? 0.05f : 15.0f) ? a : NAN;
              }
              if (!std::isnan(q[0]) && !std::isnan(q[1]) && !std::isnan(q[2])) {
                ++near_said;
                REXLOG_INFO("BF dev spawns: near a given position at {:08X}: {:.4f} {:.4f} {:.4f} ({:08X} {:08X} {:08X})", uint32_t(p), q[0], q[1], q[2], be(m), be(m + 4), be(m + 8));
              }
            }
            continue;
          }
          for (int i = 0; i < 3; ++i) {
            const uint32_t w = g.to[i];
            m[i * 4] = uint8_t(w >> 24), m[i * 4 + 1] = uint8_t(w >> 16), m[i * 4 + 2] = uint8_t(w >> 8),
                    m[i * 4 + 3] = uint8_t(w);
          }
          ++moved;
          if (where.size() < 600) where += fmt::format(" {:08X}", uint32_t(p));
          break;
        }
      }
    a = end;
  }
#endif
  if (moved)
    REXLOG_INFO("BF dev spawns: {} copies of the spawn points moved ({:.0f} s after the first tick):{}", moved,
                std::chrono::duration<double>(now - first).count(), where);
}

// BF_DEV_FIND_SPAWNS=<x>,<z>,<r> (tests, a dedicated server): once, 10 s after the first tick, every three floats in
// memory whose x and z lie within r of (x, z) and whose y lies between 150 and 300, logged with their exact values (up
// to 80): the spawn points of a base, for BF_DEV_MOVE_SPAWNS (Japan's carrier on Wake Island). Only reads.
void DevFindSpawns(uint8_t* base) {
  static float want[3] = {};
  static const bool on = [] {
    const char* v = std::getenv("BF_DEV_FIND_SPAWNS");
    return v && std::sscanf(v, "%f,%f,%f", &want[0], &want[1], &want[2]) == 3;
  }();
  static Clock::time_point first{};
  static bool done = false;
  if (!on || done) return;
  const auto now = Clock::now();
  if (first == Clock::time_point{}) first = now;
  if (now - first < std::chrono::seconds(10)) return;
  done = true;
#if defined(_WIN32)
  auto fl = [](const uint8_t* m) {
    const uint32_t w = uint32_t(m[0]) << 24 | uint32_t(m[1]) << 16 | uint32_t(m[2]) << 8 | m[3];
    float f;
    std::memcpy(&f, &w, 4);
    return f;
  };
  int found = 0;
  for (uint64_t a = 0x00100000; a < 0x100000000ull && found < 80;) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(base + a, &mbi, sizeof(mbi))) break;
    const uint64_t start = uint64_t(static_cast<const uint8_t*>(mbi.BaseAddress) - base);
    const uint64_t end = start + mbi.RegionSize;
    const bool readable = mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD));
    if (readable && start >= 0x00100000ull && start < 0xA0000000ull)
      for (uint64_t p = (std::max<uint64_t>(start, 0x00100000ull) + 3) & ~3ull; p + 12 <= end && found < 80; p += 4) {
        const float x = fl(base + p), y = fl(base + p + 4), z = fl(base + p + 8);
        if (!(std::fabs(x - want[0]) < want[2] && std::fabs(z - want[1]) < want[2] && y > 150.0f && y < 300.0f)) continue;
        REXLOG_INFO("BF dev find spawns: {:08X}: {:.17g},{:.17g},{:.17g}", uint32_t(p), x, y, z);
        ++found;
      }
    a = end;
  }
  REXLOG_INFO("BF dev find spawns: {} near {} {} (within {} m)", found, want[0], want[1], want[2]);
#endif
}

// BF_DEV_TICKETS=<after s>[,<offset hex>,<value>] (tests, a dedicated server: a round's end on demand): <after s>
// after the first tick, and 4 s and 10 s after it, each of the server's ticket counters (ServerTicketCounterEntity:
// vtable 0x820150A0, found from its type record 0x82D568B0, one a team) logged, its first 0x94 bytes as words; with an
// offset and a value, that float of every counter is set to the value once (+84 is the team's tickets: set to 1, the
// next death, a suicide from the pause, ends the round; set to 0 nothing happens until a ticket is lost).
void DevTickets(uint8_t* base) {
  struct Config {
    double after = -1;
    uint32_t offset = 0;
    float value = 0;
    bool set = false;
  };
  static const Config cfg = [] {
    Config c;
    const char* v = std::getenv("BF_DEV_TICKETS");
    if (!v || !*v) return c;
    c.after = std::atof(v);
    if (const char* comma = std::strchr(v, ',')) {
      c.offset = uint32_t(std::strtoul(comma + 1, nullptr, 16));
      if (const char* second = std::strchr(comma + 1, ',')) c.value = float(std::atof(second + 1)), c.set = true;
    }
    return c;
  }();
  if (cfg.after < 0) return;
  static Clock::time_point first{};
  static int step = 0;
  const auto now = Clock::now();
  if (first == Clock::time_point{}) first = now;
  static constexpr double kAt[] = {0, 4, 10};
  if (step >= 3 || now - first < std::chrono::duration<double>(cfg.after + kAt[step])) return;
  const int this_step = step++;
  auto be = [](const uint8_t* m) { return uint32_t(m[0]) << 24 | uint32_t(m[1]) << 16 | uint32_t(m[2]) << 8 | m[3]; };
  std::vector<uint32_t> found;
#if defined(_WIN32)
  for (uint64_t a = 0x00100000; a < 0xA0000000ull && found.size() < 8;) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(base + a, &mbi, sizeof(mbi))) break;
    const uint64_t start = uint64_t(static_cast<const uint8_t*>(mbi.BaseAddress) - base);
    const uint64_t end = std::min<uint64_t>(start + mbi.RegionSize, 0xA0000000ull);
    const bool writable = mbi.State == MEM_COMMIT && !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
                          (mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE));
    if (writable && start >= 0x00100000ull)
      for (uint64_t p = (start + 15) & ~15ull; p + 0x94 <= end && found.size() < 8; p += 16)
        if (be(base + p) == 0x820150A0u) found.push_back(uint32_t(p));
    a = start + mbi.RegionSize;
  }
#else
  (void)be;  // the memory scan is Windows only
#endif
  for (uint32_t obj : found) {
    std::string words;
    for (uint32_t off = 0; off < 0x94; off += 4) words += fmt::format("{}{:08X}", off % 32 ? " " : fmt::format(" | +{:02X}:", off), be(base + obj + off));
    REXLOG_INFO("BF dev tickets ({:.0f} s): counter {:08X}{}", cfg.after + kAt[this_step], obj, words);
  }
  if (cfg.set && this_step == 0 && cfg.offset + 4 <= 0x94)
    for (uint32_t obj : found) {
      uint32_t bits;
      std::memcpy(&bits, &cfg.value, 4);
      uint8_t* m = base + obj + cfg.offset;
      m[0] = uint8_t(bits >> 24), m[1] = uint8_t(bits >> 16), m[2] = uint8_t(bits >> 8), m[3] = uint8_t(bits);
      REXLOG_INFO("BF dev tickets: counter {:08X} +{:X} set to {}", obj, cfg.offset, cfg.value);
    }
  if (found.empty()) REXLOG_INFO("BF dev tickets ({:.0f} s): no ticket counter found", cfg.after + kAt[this_step]);
}
}  // namespace
#endif

// The map editor's own server (map_editor.cpp; bf_editor_control is the folder it shares with the editor): after a
// build the editor writes reload.txt there with the level to load (its custom map, Levels/Custom_<id>), and the server
// loads it, the players kept, as a change of map in the rotation does. The rotation is then that level alone.
void EditorReload(PPCContext& ctx, uint8_t* base) {
  const std::string dir = REXCVAR_GET(bf_editor_control);
  if (dir.empty()) return;
  static Clock::time_point last{};
  const auto now = Clock::now();
  if (now - last < std::chrono::seconds(1)) return;
  last = now;
  const std::filesystem::path file = std::filesystem::path(dir) / "reload.txt";
  std::error_code ec;
  if (!std::filesystem::exists(file, ec)) return;
  std::string level;
  {
    std::ifstream in(file);
    std::getline(in, level);
  }
  std::filesystem::remove(file, ec);
  while (!level.empty() && std::isspace(static_cast<unsigned char>(level.back()))) level.pop_back();
  if (level.empty()) return;
  // A custom map this server cannot build would leave it with no level: refused.
  std::string folder = level.size() > 7 ? level.substr(7) : std::string();
  for (char& c : folder) c = char(std::tolower(static_cast<unsigned char>(c)));
  if (level.size() > 14 && (level.rfind("Levels/Custom_", 0) == 0 || level.rfind("levels/custom_", 0) == 0) &&
      bf1943::maps::FindMapFile(bf1943::maps::IdOfFolder(folder)).empty()) {
    REXLOG_WARN("BF map editor: the server has no map file for {}: not loaded", level);
    return;
  }
  const uint32_t name = LevelNameString(base, level);
  if (!name) return;
  {
    std::lock_guard lock(g.mutex);
    g.levels = {level};
    g.index = 0, g.pending = false, g.parsed = true;
    g.changed_from = level, g.changed_at = now;
  }
  PPCContext call = ctx;
  call.r3.u64 = name;
  call.r4.u64 = 1;
  __imp__sub_823F7168(call, base);
  bf1943::NoteLevelChange();
  bf1943::TeamBalanceLevelChange();
  REXLOG_INFO("BF map editor: the server loads {} again (the editor's build)", level);
  WriteCurrent(level);
  static int count = 0;
  std::ofstream(std::filesystem::path(dir) / "reloaded.txt", std::ios::trunc) << ++count << " " << level << '\n';
}

// The benchmark's match server (benchmark.cpp, docs/BENCHMARK.md): the game running the benchmark asks for the next
// scene's level in level.txt (a rotation key: wake, guadalcanal, iwo, coral, or one of the Christmas variants' level
// paths), and the server loads it as a change of map in the rotation does, its bots kept (they spawn again on the new
// level). The rotation is then that level alone, so a round that ends during a scene plays the same level again.
// loaded.txt says which ask was done ("<count> <level>"): the game knows its level came from it.
void BenchmarkLevel(PPCContext& ctx, uint8_t* base) {
  const std::string dir = REXCVAR_GET(bf_benchmark_dir);
  if (dir.empty()) return;
  static Clock::time_point last{};
  const auto now = Clock::now();
  if (now - last < std::chrono::milliseconds(250)) return;
  last = now;
  const std::filesystem::path file = std::filesystem::path(dir) / "level.txt";
  std::error_code ec;
  if (!std::filesystem::exists(file, ec)) return;
  std::string key;
  {
    std::ifstream in(file);
    std::getline(in, key);
  }
  std::filesystem::remove(file, ec);
  while (!key.empty() && std::isspace(static_cast<unsigned char>(key.back()))) key.pop_back();
  if (key.empty()) return;
  const std::string level = LevelOf(key);
  const uint32_t name = LevelNameString(base, level);
  if (!name) {
    REXLOG_WARN("BF benchmark: the server could not ask for {} ({})", level, key);
    return;
  }
  {
    std::lock_guard lock(g.mutex);
    g.levels = {level};
    g.index = 0, g.pending = false, g.parsed = true;
    g.changed_from = level, g.changed_at = now;
  }
  PPCContext call = ctx;
  call.r3.u64 = name;
  call.r4.u64 = 1;
  __imp__sub_823F7168(call, base);
  bf1943::NoteLevelChange();
  bf1943::TeamBalanceLevelChange();
  bf1943::BotsLevelChange(ctx, base);
  bf1943::BenchExplodeLevelChange();
  REXLOG_INFO("BF benchmark: the server loads {} ({}) for the next scene", TitleOf(level), level);
  WriteCurrent(level);
  static int count = 0;
  std::ofstream(std::filesystem::path(dir) / "loaded.txt", std::ios::trunc) << ++count << " " << level << '\n';
}

REX_HOOK_RAW(sub_824123F0) {
  const auto tick_start = Clock::now();
  const bool is_server = REXCVAR_GET(server);
#if defined(BF_DEV_TOOLS)
  if (is_server) bf1943::DevFrameTraceTick();  // dev_call_rate.cpp: BF_DEV_FRAME_TRACE
#endif
  const ThreadCost cost_before = is_server ? ThreadCostNow() : ThreadCost{};
  if (is_server) bf1943::TickProbeBegin();
  const uint32_t server_object = ctx.r3.u32;  // ours
  __imp__sub_824123F0(ctx, base);
  if (!is_server) return;
#if defined(BF_DEV_TOOLS)
  // BF_DEV_SERVER_SLOW=<ms> (tests): each server tick takes that much longer, as on a slow machine.
  static const double slow_ms = [] {
    const char* v = std::getenv("BF_DEV_SERVER_SLOW");
    return v && *v ? std::atof(v) : 0.0;
  }();
  if (slow_ms > 0) std::this_thread::sleep_for(std::chrono::microseconds(int64_t(slow_ms * 1000)));
  // BF_DEV_SERVER_HANG_AT=<s> (tests of the tick watchdog): that long after the first tick, the tick stops for good.
  static const double hang_at = [] {
    const char* v = std::getenv("BF_DEV_SERVER_HANG_AT");
    return v && *v ? std::atof(v) : -1.0;
  }();
  static const auto first_tick = Clock::now();
  if (hang_at >= 0 && std::chrono::duration<double>(Clock::now() - first_tick).count() > hang_at) {
    REXLOG_WARN("BF dev: the server's tick stops now (BF_DEV_SERVER_HANG_AT)");
    for (;;) std::this_thread::sleep_for(std::chrono::hours(1));
  }
  DevMoveSpawns(base);
  DevFindSpawns(base);
  DevTickets(base);
  // The null page guard first, as in a real tick: on Linux a read of reserved guest memory gives zeros, and the
  // self test's walks then read the null page (without the guard that read faults again and again).
  bf1943::InstallNullPageGuardOnce();
  bf1943::RunGameFixTest(ctx, base);  // game_fixes.cpp: BF_DEV_FIX_TEST=1, once
#endif
  // The tick's report once our own work below is done too, whichever way it returns.
  bf1943::InstallNullPageGuardOnce();
  const auto ours_start = Clock::now();
  struct Note {
    Clock::time_point start, ours;
    ThreadCost before;
    ~Note() {
      bf1943::TickProbeEnd();  // the probe (BF_TICK_PROBE) watches the whole tick, ours too (bots, rules)
      const auto end = Clock::now();
      NoteServerTick(std::chrono::duration<double, std::milli>(end - start).count(),
                     std::chrono::duration<double, std::milli>(end - ours).count(), before, ThreadCostNow());
    }
  } note{tick_start, ours_start, cost_before};
  bf1943::ModernModeTick(base);
  EndDamagedServerIfEmpty();
  bf1943::GmHostStart();
  bf1943::careers::ServerStart();
  bf1943::TeamBalanceTick(ctx, base);  // team_balance.cpp: an uneven match evened, a player who has died at a time
  bf1943::BotsTick(ctx, base);  // bots.cpp: the bots made, spawned and driven
  bf1943::squads::ServerTick(ctx, base);  // squads.cpp: the players' squad requests (docs/SQUADS.md)
  bf1943::ctf::ServerTick(ctx, base);  // ctf.cpp: Capture the Flag (D322), on a server that plays it
  bf::reborn::rush::server_tick(ctx, base, server_object);  // ours: Rush, on its own levels
  bf1943::BenchExplodeTick(ctx, base);  // bench_explode.cpp: the benchmark's props (BF_BENCH_EXPLODE in dev builds too)
  bf1943::MatchRulesTick(ctx, base);  // match_rules.cpp: a round's time limit
  bf1943::xmas_boss::ServerTick(ctx, base);  // xmas_boss.cpp: the Christmas boss mode (the event server's)
  bf1943::xmas_coral::ServerTick(ctx, base);  // xmas_coral.cpp: Santa's Air Raid (the event server's)
  bf1943::xmas_presents::ServerTick(ctx, base);  // xmas_presents.cpp: Present Run (the event server's)
  EditorReload(ctx, base);
  BenchmarkLevel(ctx, base);
  std::string next;
  bool refreeze = false;  // the server's first level again, as Wake Island Frozen (below)
  {
    std::lock_guard lock(g.mutex);
    Parse();
    if (g.levels.empty()) return;
    const auto now = Clock::now();
    if (!g.started_logged) {
      g.started_logged = true, g.first_tick = now;
      bf::reborn::after_level_change();  // ours: the first map, the others by BotsLevelChange
      WriteCurrent(g.levels[0]);
      StartEventsLocked(g.levels[0]);  // Reborn Operations: the first round's time
      RoundModeLocked();  // ours
    }
    // Ours: the maps that the thread behind the first one could not make.
    {
      std::vector<std::string> cannot;
      if (std::unique_lock hold(g_cannot_mutex, std::try_to_lock); hold) cannot.swap(g_cannot);
      for (const std::string& folder : cannot) LeaveOutLocked(folder);
    }
    // And one that went between the look at it and its load: another level stands in for it, so that the load completes, and the next map
    // comes at once.
    if (const std::string folder = bf1943::LastLevelFolder(); !g.pending && bf1943::LevelStandsIn(folder) && FolderOf(NowLevelLocked()) == folder) {
      LeaveOutLocked(folder);
      g.second = true, g.pending = true, g.round_over = true, g.due = now;  // (not its second round)
    }
    // Wake Island Frozen for the server's first round too (TekRantGaming, 15 Dec 2026: "the frozen ice lagoon is missing
    // from wake island"): the first level is the server's -level, never asked through frozen::LevelFor, so a server
    // that starts on Wake Island played its first round unfrozen. In the first 60 s (the host writes the switch file
    // once it starts), a plain Wake Island with the switch on loads again as Wake Island Frozen, the same round: the
    // rotation does not move on.
    static bool first_checked = false;
    if (!first_checked && !g.pending && now - g.first_tick < std::chrono::seconds(60)) {
      const std::string here = g.levels[g.index % g.levels.size()];
      const std::string folder = bf1943::LastLevelFolder();
      if (folder.empty()) {
        // (the level's archive not opened yet: the rotation's first tick can come before it; asked again next tick)
      } else if (folder != bf1943::frozen::kBaseFolder) {
        first_checked = true;  // not Wake Island: nothing to do
        REXLOG_INFO("BF rotation: the first level's folder is {}: no Wake Island Frozen to put in its place", folder);
      } else if (const std::string want = bf1943::frozen::LevelFor(Plain(here)); !SameLevel(want, Plain(here))) {
        first_checked = true, refreeze = true, next = want;
        g.changed_from = here, g.changed_at = now;  // the game's own restart of plain Wake Island is dropped
      }
    } else if (!first_checked) {
      first_checked = true;
      if (now - g.first_tick >= std::chrono::seconds(60))
        REXLOG_INFO("BF rotation: 60 s after the first tick: the first level stays as it is (folder {}, Frozen {})",
                    bf1943::LastLevelFolder(), bf1943::frozen::ModeOn() ? "on" : "off");
    }
    // Reborn Operations: once a second, whether a player is on (bots.cpp counts them; a server without bots says not
    // known, and its rounds count as played), for the rounds nobody played.
    if (g.events && now - g.sampled >= std::chrono::seconds(1)) {
      const double step = g.sampled == Clock::time_point{} ? 0.0 : std::min(5.0, std::chrono::duration<double>(now - g.sampled).count());
      g.sampled = now;
      if (!g.round_over) {
        const int humans = bf1943::BotsHumansNow();
        g.round_seconds += step;
        if (humans != 0) g.human_seconds += step;
      }
    }
#if defined(BF_DEV_TOOLS)
    // BF_DEV_ROTATE_AFTER=<s> (tests): the next level that long after the server's first tick, as if a round ended.
    static const double dev_after = [] {
      const char* v = std::getenv("BF_DEV_ROTATE_AFTER");
      return v && *v ? std::atof(v) : -1.0;
    }();
    static bool dev_done = false;
    if (dev_after >= 0 && !dev_done && !g.levels.empty() &&
        now - g.first_tick > std::chrono::milliseconds(int64_t(dev_after * 1000))) {
      dev_done = true, g.pending = true, g.due = now;
    }
    // BF_DEV_ROTATE_EVERY=<s> (tests, Reborn Operations' round changes): the next level every <s> seconds after the
    // last level change (or the first tick), as if a round ended then, after bf_round_end_delay. The game's own round
    // end (its end screen) does not run; the level change and its rotation pair do.
    static const double dev_every = [] {
      const char* v = std::getenv("BF_DEV_ROTATE_EVERY");
      return v && *v ? std::atof(v) : -1.0;
    }();
    if (dev_every > 0 && !g.pending) {
      const auto from = std::max(g.first_tick, g.changed_at);
      if (now - from > std::chrono::milliseconds(int64_t(dev_every * 1000))) {
        g.pending = true, g.round_over = true;
        g.due = now + std::chrono::milliseconds(int64_t(std::max(0.0, REXCVAR_GET(bf_round_end_delay)) * 1000));
        REXLOG_INFO("BF rotation: BF_DEV_ROTATE_EVERY: the round counts as over; {} next", NextSaid());
      }
    }
#endif
    if (!refreeze) {
      if (!g.pending || now < g.due) return;
      next = bf1943::frozen::LevelFor(Plain(NextLevelLocked()));  // Wake Island Frozen in Wake Island's place when it is on
    }
  }
  // Ours: a level that this PC makes is there before the game is asked for it. Not under g.mutex: the players' host asks for the map's name.
  // It is made on a thread of its own, and the world goes on meanwhile. It is made ahead, so this waits for it only after a skip.
  if (!refreeze) {
    static std::string asked;
    static Clock::time_point since;
    const std::string folder = FolderOf(next);
    if (asked != folder) asked = folder, since = Clock::now(), bf1943::PrepareLevel(folder, false);
    if (bf1943::PreparedLevel(folder) == bf1943::LevelNow::kMaking && Clock::now() - since < std::chrono::seconds(100)) return;
    asked.clear();
  }
  while (!bf1943::HaveLevel(FolderOf(next))) {
    std::lock_guard lock(g.mutex);
    if (refreeze) return;
    const std::string plain = Plain(NextLevelLocked());
    if (!SameLevel(plain, next)) {  // the ice cannot be had: the island as it is
      next = plain;
      continue;
    }
    if (SidesChangeLocked()) g.second = true;  // the round that is over was its first: the second does not come
    LeaveOutLocked(FolderOf(plain));
    next = bf1943::frozen::LevelFor(Plain(NextLevelLocked()));
  }
  if (refreeze) {
    const uint32_t name = LevelNameString(base, next);
    if (!name) return;
    PPCContext call = ctx;
    call.r3.u64 = name;
    call.r4.u64 = 1;
    __imp__sub_823F7168(call, base);
    bf1943::NoteLevelChange();
    bf1943::TeamBalanceLevelChange();
    bf1943::BotsLevelChange(ctx, base);
    REXLOG_INFO("BF rotation: the server started on Wake Island with Wake Island Frozen on: its first round loads again "
                "as {} ({})", TitleOf(next), next);
    WriteCurrent(next);
    return;
  }
  // The name first: the game's own restart was held, so without this change the server would stay on the end of
  // round screen (no guest memory: tried again on the next tick).
  const uint32_t name = LevelNameString(base, next);
  if (!name) return;
  {
    std::lock_guard lock(g.mutex);
    if (!g.pending) return;
    g.pending = false;
    g.changed_from = g.levels[g.index % g.levels.size()], g.changed_at = Clock::now();
    AdvanceLocked();  // Reborn Operations: the new pair to rotation_event.txt as the load starts
    RoundModeLocked();  // ours
  }
  bf::reborn::rush::level_change();  // ours
  if (REXCVAR_GET(bf_server_restart_when_damaged) && bf1943::ServerDamageSeen(nullptr))
    EndDamagedServer(fmt::format("at the round's end (instead of {})", TitleOf(next)).c_str());
  PPCContext call = ctx;
  call.r3.u64 = name;
  call.r4.u64 = 1;
  __imp__sub_823F7168(call, base);
  bf1943::NoteLevelChange();  // the new level's data: the modern mode's values again (modern_mode.cpp)
  bf1943::TeamBalanceLevelChange();
  bf1943::BotsLevelChange(ctx, base);
  bf1943::BenchExplodeLevelChange();
  REXLOG_INFO("BF rotation: changing level to {} ({}), the pause between rounds over", TitleOf(next), next);
  WriteCurrent(next);
}


// A dedicated server's frame pace (srv-0486, 30 Nov 2026). The frame limit is the game timer sub_822C7388 called from
// the main loop at 0x82397540, in its mode 1: a fixed grid (the next frame's deadline at timer+104 = the last + 1 /
// Game.MaxFps), waited for with whole millisecond sleeps (sub_82652130) while more than 10 ms are left, and only while
// more than 5 ms are left: with 10 ms or less left it does not wait at all. On the console something else took the rest
// (the display); on a server the frame then starts up to 10 ms early, the game's clock (the other timer, the ticks) has
// no tick due yet, and the frame after runs two: with 62 bots (7 ms of work a frame) 1.5 to 11% of the ticks started a
// whole tick late (p99 gap 26 ms), Windows and Linux alike; with 8 bots (1 ms of work) almost none.
// Here, on a server, the frame waits for its deadline: a high resolution sleep to 0.7 ms before it, then the timer's own
// clock read until it is reached (the clock is the guest's: sub_82651F68 updates it, sub_82651FE8 is its time).
REXCVAR_DEFINE_BOOL(bf_server_frame_pace, true, "BF1943",
                    "Dedicated server: each frame waits for its deadline (the game's own limit leaves up to 10 ms early)");
REX_EXTERN(sub_82651F68);
REX_EXTERN(sub_82651FE8);
namespace bf1943 {
void ServerFramePace(PPCContext& ctx, uint8_t* base, uint32_t timer, uint32_t caller) {
  if (caller != 0x82397540 || !REXCVAR_GET(server) || !REXCVAR_GET(bf_server_frame_pace) || timer < 0x10000) return;
  const auto be32 = [&](uint32_t a) {
    return uint32_t(base[a]) << 24 | uint32_t(base[a + 1]) << 16 | uint32_t(base[a + 2]) << 8 | base[a + 3];
  };
  if (be32(timer + 40) != 1) return;  // mode 1 only (the fixed grid)
  const uint64_t bits = uint64_t(be32(timer + 104)) << 32 | be32(timer + 108);
  double deadline;
  std::memcpy(&deadline, &bits, 8);
  PPCContext c = ctx;
  const auto now = [&] {
    c.r3.u64 = timer;
    sub_82651F68(c, base);
    c.r3.u64 = timer;
    sub_82651FE8(c, base);
    return c.f1.f64;
  };
  double left = deadline - now();
  if (!(left > 0.0) || left > 0.02) return;  // late already, or not a frame's wait (a pause, a level load)
  // The sleep goes to the deadline itself (1 Dec 2026: 0.7 ms short of it and a spin for the rest cost an empty server
  // 4.4% of a core, 7.4 against 3.0 without the pace). Waking a little after it costs nothing: the grid is fixed (the
  // next deadline is this one + 1 / MaxFps), so a late start does not add up; only an early one loses the tick.
  static const bool stats = std::getenv("BF_DEV_PACE_STATS") != nullptr;
  const double sleep_from = stats ? deadline - left : 0.0;
  if (left > 0.0002) {
    const double sleep_s = left;
#if defined(_WIN32)
    static thread_local HANDLE wait = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                                             TIMER_ALL_ACCESS);
    LARGE_INTEGER due;
    due.QuadPart = -std::max<long long>(1, (long long)(sleep_s * 1e7));
    if (wait && SetWaitableTimer(wait, &due, 0, nullptr, nullptr, FALSE))
      WaitForSingleObject(wait, INFINITE);
    else
      std::this_thread::sleep_for(std::chrono::microseconds(int64_t(sleep_s * 1e6)));
#else
    std::this_thread::sleep_for(std::chrono::microseconds(int64_t(sleep_s * 1e6)));
#endif
  }
  int spins = 0;
  for (; spins < 100000 && deadline - now() > 0.0; ++spins) std::this_thread::yield();
  if (stats) {
    // BF_DEV_PACE_STATS: how late the frames start after their deadline, and how many had to spin, every 1800 frames.
    static int frames = 0, spun = 0;
    static double late_sum = 0, late_max = 0, waited = 0;
    const double t = now(), late = t - deadline;
    ++frames, spun += spins > 0, late_sum += late, late_max = std::max(late_max, late), waited += t - sleep_from;
    if (frames >= 1800) {
      REXLOG_INFO("BF frame pace: {} frames started {:.3f} ms after their deadline on average, {:.3f} ms the latest; "
                  "{} spun for the rest; {:.2f} ms a frame waited",
                  frames, late_sum / frames * 1e3, late_max * 1e3, spun, waited / frames * 1e3);
      frames = spun = 0, late_sum = late_max = waited = 0;
    }
  }
}
}  // namespace bf1943

// The frame limit's hook, in every build (opt-server, 14 Dec 2026). The pace above was called only from the hook in
// dev_call_rate.cpp, a file built with BF_DEV_TOOLS alone, so no released server ever had it (0.4.8.6 to 0.4.8.10:
// up to 76 ticks a tick late per 30 s at 62 bots, the case the pace's A/B called "off"). The hook lives here now;
// developer builds still get their timer trace and call rates from dev_call_rate.cpp after it. The pace returns at once
// for anything but a dedicated server's main loop, so a player's game pays one compare a frame.
// Before the step, tick_rate.cpp keeps a main timer's most ticks a frame and its rate after a switch (D319, D320).
namespace bf1943 {
void TimerBeforeStep(uint8_t* base, uint32_t timer);  // tick_rate.cpp
}
#if defined(BF_DEV_TOOLS)
namespace bf1943 {
void DevFrameTimerStep(uint8_t* base, uint32_t timer, uint32_t caller,
                       std::chrono::steady_clock::time_point in);  // dev_call_rate.cpp
}
#endif
REX_EXTERN(__imp__sub_822C7388);
REX_HOOK_RAW(sub_822C7388) {
  const uint32_t timer = ctx.r3.u32;
  const uint32_t caller = uint32_t(ctx.lr);
#if defined(BF_DEV_TOOLS)
  const auto in = std::chrono::steady_clock::now();
#endif
  bf1943::TimerBeforeStep(base, timer);
  __imp__sub_822C7388(ctx, base);
  bf1943::ServerFramePace(ctx, base, timer, caller);
#if defined(BF_DEV_TOOLS)
  bf1943::DevFrameTimerStep(base, timer, caller, in);
#endif
}
