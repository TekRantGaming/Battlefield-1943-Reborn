// Driving the game's own menus under ours (TekRantGaming, 4 Nov 2026: our menu replaces BF's, King Kong style).
//
// The game boots as usual and the player presses Start on its title (tests: we do); from the profile's settings on
// we press through BF's sign in on player 1's pad until the online menu is up, then empty BF's button list (loadMovie("", "_root.menuMC.startMc") on its
// Flash player) so its animated scene and logo stay under our menu
// (game_menu.cpp) is drawn over it. While our menu is open the game's pad reads come back empty, so BF's hidden
// menu never moves. Joining a picked server: A (online: the EA login, then "presenceConnected"), A (Quick Match:
// "queryBegin"), done when loading starts ("onStartLoading"); the backend has already reserved the server for the
// player's next Quick Match. Steps timed by the menu's own events, as the dev pad script that joined in runs ded10
// and mp1. BF_AUTO_JOIN=1 joins at once (test runs).

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <algorithm>
#include <string>
#include <vector>
#include <array>
#include <cstdio>
#include <cmath>

#include <bf/reborn/exports.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/input/mnk/mnk_input_driver.h>
#include <rex/ui/keybinds.h>
#include <native_x_renderer/native_x_renderer.h>
#include <rex/logging.h>
#include <rex/ppc/context.h>
#include <rex/system/kernel_state.h>

#include "world_sync.h"
#include <bf/reborn/menu_scene.h>
#include <bf/reborn/game_letters.h>  // ours
#include <bf/reborn/rush.h>  // ours
namespace bf::reborn::rush { void place_tick(PPCContext& ctx, uint8_t* base, uint8_t* pad); }  // ours: rush_placer.inc
#include <bf/reborn/split_screen.h>
#include "input_device.h"  // the rumble stop at a switch to the keyboard and mouse
#include "diagnostics.h"  // the log's scene: the end of round screen
#include "capture_points.h"
#include "colour_vision.h"
#include "compat/sdk_module.h"
#include "port/buffet_input.h"  // the buffeting's stick nudge (WeatherSphere: LICENSE-WeatherSphere.md)
#include "clan_tags.h"
#include "voice_mute.h"
#include "comms.h"
#include "flash_spawn.h"
#include "flash_keys.h"
#include "squads.h"
#include "free_cam.h"
#include "benchmark.h"  // the benchmark: its camera, its spawns
#include "ctf.h"  // Capture the Flag: the ticket bars hidden (D322)

#include "seat_info.h"
#include "mnk_actions.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

REXCVAR_DEFINE_BOOL(bf_skip_loading_complete, true, "BF1943",
                    "After a join, the game's Loading complete goes straight on to the deploy screen (its own Start)");
REXCVAR_DEFINE_BOOL(bf_fast_hidden_menu, true, "BF1943",
                    "Behind our launcher and the joining page the game's own menu passes quickly");
REXCVAR_DEFINE_BOOL(bf_join_open_squad, false, "BF1943",
                    "Entering a match joins an open squad (the game's Start in open squad at Loading complete)");

namespace bf1943 {
// Map editor tests (map_editor.cpp): start the match script's clock now (BF_MATCH_SCRIPT_WAIT=1 holds it until then).
std::atomic<bool> g_match_script_start{false}, g_match_script_started{false};
// When the pad hook last saw the soldier come into the world (on foot or seated; steady clock ticks, 0 while out of
// it): the spawn retry's test, so a value left from the level before (the hook may not run while one loads) never
// counts for the next.
std::atomic<int64_t> g_local_in_world_since{0};
// Levels the game has finished loading in this run (its gameIsReady, a join's and each change of the server's level):
// the benchmark knows its next scene's level is in (benchmark.cpp).
std::atomic<uint64_t> g_level_loads{0};
// Ours: a level is in and is played. Only then may the game shake the controller (input_settings.cpp).
std::atomic<bool> g_level_in{false};
void NoteLevelIn(bool in) {
  if (g_level_in.exchange(in) && !in) bf1943::input_device::StopRumble();
}
// Ours: since when the server's next level loads, in ticks of the steady clock; 0 while none does.
std::atomic<int64_t> g_next_level_since{0};
}  // namespace bf1943
namespace bf1943 {

void ApplyControllerSettings(uint8_t* gamepad, bool menu_open, bool seated);  // input_settings.cpp
bool EditorApp();  // game_menu.cpp: the map editor as an application of its own
void LookPad(uint8_t* gamepad, bool seated);                     // look.cpp
bool LocalOnFoot();                                              // look.cpp: the vehicle seeker
void SpotMarkTick(const uint8_t* base, bool level_loaded);     // spot_mark.cpp: bf_spot_mark (test builds)
void SandDrawingTick();                                         // sand_drawing.cpp: Wake Island's sand drawing
bool LocalSeated(const uint8_t* base);                           // look.cpp: in a vehicle, any seat
void HudGlyphsTick(bool seated);                                 // hud_glyphs.cpp: the prompts drawn again on a change
void SharpTextTick();                                            // sharp_text.cpp: Enhancements > HUD scale
void SquadColorsTick(uint8_t* base);                             // squad_colors.cpp: the squad's icons in green
void NoteLevelChange();                                          // modern_mode.cpp: scan the new level's values
void WeatherRoundOver();     // weather_audio.cpp: between two rounds the weather is silent, and a new round's
void WeatherLevelLoading();  // world is taken at once (D221)
void WeatherLevelIn();
void SkinMatchRoundOver();   // fov.cpp: the electric skin's unlock, one full Night Ops match
void SkinMatchNewLevel();
void SpawnMouseRoundOver();  // flash_mouse.cpp: the end of round scoreboard is not the deploy screen
void SeatZoomPad(uint8_t left_trigger);  // fov.cpp: a gun seat's zoom
void SeatKeysPad(uint8_t* gamepad);      // vehicle_binds.cpp: the seat keys
#if defined(BF_DEV_TOOLS)
extern std::atomic<float> g_dev_camera[3];                       // look.cpp: the local camera's position
extern std::atomic<float> g_dev_view_pos[3];                     // dev_matscan.cpp: the rendered camera's
void DevTeamScan(const uint8_t* base, bool in_world);              // dev_team_scan.cpp: BF_DEV_TEAMSCAN
void DevPlayerScan(const uint8_t* base, bool in_world);            // dev_player_scan.cpp: BF_DEV_PLAYERSCAN
#endif
bool TickBlendNearestTree(uint32_t parts, const float from[3], float out[3], double* dist);  // tick_blend.cpp
// game_menu.cpp
bool GameMenuOpen();
void SpawnMousePad(uint8_t* gamepad, bool allowed, bool out_of_world);  // flash_mouse.cpp: the deploy screen's pointer
bool SpawnMouseActive();
bool SpawnMouseCommand(const char* name, const char* args);    // flash_mouse.cpp: true, not to be passed on
bool GameMenuEnabled();
void GameMenuPad(uint16_t buttons, int16_t lx, int16_t ly);
void GameMenuPadRaw(const uint8_t* gamepad);  // game_menu.cpp: the controller's whole state, for the controller page
void ShowGameMenu();
void ShowPauseMenu();
void PressBf(const std::vector<uint16_t>& presses);
bool OnlineBackendSwitchedLately();  // online_services.cpp: a backend switch (or its sign in) in the last 20 s
bool OnlineBackendReady();           // online_services.cpp: signed in again since the last switch
bool OnlineConnected();              // ours: the connection to the match's backend stands
double OnlineBackendSignInWait(int64_t* mark);  // online_services.cpp: seconds a switch has waited for its sign in
bool GameDialogsOpen();              // below: one of the game's dialogs is up (its numDialogs)
bool GameMenuPassing();
void NoteMatchDevice(bool keyboard);  // game_menu.cpp: the device used in the match, for the HUD's prompts
void NoteGameMenuSignal();  // game_menu.cpp: BF's own menu screen is up
void ShowLostNotice();
extern std::atomic<bool> g_smg_tune_hold;  // fov.cpp: the pause menu's sight sliders are open
bool LauncherLetsGameSignIn();  // game_menu.cpp: BF signs in behind the launcher

namespace {

using Clock = std::chrono::steady_clock;

PPCFunc* RuntimeExport(const char* name) {
  return ::bf::reborn::original_export(name);
}

constexpr uint16_t kStart = 0x0010, kA = 0x1000, kB = 0x2000;

// The film of the game's menu (30 pictures a second) passes faster than the clock behind our pages, by at most this
// many pictures in a stage: the films and the title at the start, then each step of the sign in and the join. A wait of
// the film's own for a server so stays almost as long as it was.
constexpr int kFilmAheadAtStart = 600, kFilmAhead = 120, kFilmInAFrame = 8;

enum class Stage { kBoot, kTitleDone, kAtMenu, kOnline, kQuickMatch, kInGame, kFailed, kReturning };

struct Driver {
  std::mutex mutex;
  Stage stage = Stage::kBoot;
  Clock::time_point stage_at = Clock::now(), press_until, next_press;
  uint64_t film = 0;                  // the pictures of the game's menu film that have passed (NoteFilmPicture)
  uint64_t stage_film = 0;            // and when this stage began
  int film_ahead = kFilmAheadAtStart;  // how many it may still be ahead of the clock in this stage
  uint16_t press = 0;
  int step = 0, tries = 0;
  std::string server;
  bool seen_settings = false, seen_presence = false, seen_query = false, seen_loading = false;
  bool seen_ready = false;            // "gameIsReady" after the level started loading
  bool load_screen = false;           // the level's loading screen is up (its first loadTimeUpdate after the load began)
  bool entered = false;               // Loading complete's Start sent for the player (bf_skip_loading_complete)
  bool spawning = false;              // the spawn presses are queued (LevelReady)
  Clock::time_point spawn_at, ready_at;
  Clock::time_point last_load_update;  // the loading screen's last "loadTimeUpdate"
  std::deque<std::pair<double, uint16_t>> script;  // presses for BF's pause menu: seconds to wait, buttons
  Clock::time_point script_at;
  bool left = false;              // EA's layer left the game (we left, were kicked, or the connection dropped)
  uint32_t disconnect_reason = 0;  // the game client's disconnect reason: 0 ok, 4 kicked, ...
  bool ended = false, lost = false;  // the connection ended; and without BF leaving (the server went away)
  bool exit_chosen = false;          // the player chose Exit Game (no notice follows)
  // The level loading now cannot be played (a custom map this game could not have: custom_maps.cpp loads a stand in
  // so the load completes): Exit Game as soon as it is loaded, with no Loading complete press or spawn before it.
  // At a map change in a match the old level's Loading complete is already seen: a Loading complete after the ask.
  bool leave_when_loaded = false;
  Clock::time_point leave_asked_at{};
  bool player_ok = false;            // the player's own A on BF's autosave notice (the sign in's A)
  int dialogs = 0;                    // the game's dialogs open now (its menu's numDialogs command)
  Clock::time_point dialog_at{};      // when the first of them opened
  Clock::time_point online_at{};      // ours: when the game's menu said last that it is online (presenceConnected)
  uint64_t dialog_film = 0;           // the film's picture then
  int notice_presses = 0;             // our A presses on the autosave notice in this start
  Clock::time_point notice_at{};      // the last of them
  int64_t login_switch = 0;           // the backend switch whose sign in we asked the game for (its mark)
  int login_asks = 0;                 // how many times, for that switch
  Clock::time_point login_at{};       // the last time
  Clock::time_point login_cmd_at{};   // the last presenceRestartLogin the game's menu sent (its own, or ours)
  Clock::time_point ended_at;
  std::deque<std::string> flash_calls;  // ActionScript calls to make, from the next pad read
  uint32_t ui = 0;                      // the UI object, from the game's own calls
  // Ours: a match that nobody asked for begins behind our menu (a press of ours reached the game's Quick Match). It is left
  // as soon as its level is in, and a join waits for that: the game takes no other server meanwhile.
  bool stray = false, stray_loads = false, stray_leaves = false;
  Clock::time_point stray_at{}, stray_next{};
} g;

std::atomic<bool> g_walking{false};  // pressing buttons for the player (signing in, joining)
// The team the game's scoreboard names are for (TeamNamesTick); 0 until the level's first team is read.
std::atomic<int> g_names_team{0};

// TekRantGaming, 7 Nov 2026: the player sees the game's own films and title and presses Start themselves (no bare menu over
// them), and spawns from BF's own screens after its own loading screen (picking a class). Test runs (BF_AUTO_JOIN=1,
// dev builds) still press through the title and spawn by themselves.
bool AutoTest() {
#if defined(BF_DEV_TOOLS)
  static const bool on = [] {
    const char* v = std::getenv("BF_AUTO_JOIN");
    const char* s = std::getenv("BF_SPAWN_PRESSES");
    return (v && *v == '1') || (s && *s);
  }();
  return on;
#else
  return false;
#endif
}

void Enter(Stage s) {
  g.stage = s;
  if (s != Stage::kInGame) NoteLevelIn(false), g_next_level_since.store(0);
  g.stage_at = Clock::now();
  g.stage_film = g.film, g.film_ahead = kFilmAhead;
  g.step = 0;
  g.tries = 0;
  g.notice_presses = 0;
  REXLOG_INFO("BF menu driver: stage {}", static_cast<int>(s));
}

// Ours: the match that nobody asked for (g.stray). Under the lock.
bool AtOurMenu() { return !EditorApp() && (g.stage == Stage::kAtMenu || g.stage == Stage::kReturning || g.stage == Stage::kFailed); }
void StrayBegins(bool loads) {
  if (g.stray ? !loads || g.stray_loads : !AtOurMenu()) return;
  if (!g.stray) g.stray_leaves = false;
  g.stray = true, g.stray_loads = loads, g.stray_at = Clock::now();
  REXLOG_WARN("BF menu driver: the game {} behind our menu, and nobody asked for it: it is left", loads ? "loads a match" : "looks for a match");
}
void StrayEnds(const char* why) {
  g.stray = g.stray_loads = g.stray_leaves = false;
  g.seen_query = g.seen_loading = g.seen_ready = false;
  REXLOG_INFO("BF menu driver: the match that nobody asked for is over: {}", why);
  if (g.stage != Stage::kOnline) return;
  g.stage_at = Clock::now(), g.stage_film = g.film, g.tries = 0;  // the join that waited for it
  g.flash_calls.push_back("_root.exitMainMenu");
  g.flash_calls.push_back("_root.enterMainMenu");
}

void Press(uint16_t buttons, int ms = 300) {
  g.press = buttons;
  g.press_until = Clock::now() + std::chrono::milliseconds(ms);
}

double Since(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

// The same for a step that waits for the menu's film: the seconds of the film where it passes quickly.
double SinceInFilm(Clock::time_point t, uint64_t picture) { return std::max(Since(t), double(g.film - picture) / 30); }

uint16_t Step() {
  std::lock_guard<std::mutex> lock(g.mutex);
  const auto now = Clock::now();
  // Its level is in: the game takes no Exit Game before its Loading complete is answered, so that first. Then until it goes.
  if (g.stray && g.stray_leaves && now >= g.stray_next) {
    g.flash_calls.push_back(g.stray_next == Clock::time_point{} ? "cmd:enterInGame|" : "cmd:doExitLevel|");
    g.stray_next = now + std::chrono::milliseconds(1500);
  }
  if (g.stray && Since(g.stray_at) > (g.stray_loads ? 60 : 15)) StrayEnds(g.stray_loads ? "nothing came of its load" : "it found none");
  if (!g.stray && g.seen_loading && (g.stage == Stage::kOnline || g.stage == Stage::kQuickMatch)) {
    Enter(Stage::kInGame);
    g_walking = false;
  }
  if (!g.script.empty() && Since(g.script_at) >= g.script.front().first) {
    Press(g.script.front().second, 200);  // the dev pad's hold, which BF's pause menu took (run pz2)
    REXLOG_INFO("BF menu driver: press {:04X} ({} left)", g.script.front().second, g.script.size() - 1);
    g.script.pop_front();
    g.script_at = now;
  }
  // The level is loaded: BF waits on "Loading complete" for A, then the spawn screen (A, A): the presses of the pause
  // test that spawned in every test run. Without them the server ends the connection about 50 s later (run lj1).
  // The joining screen stays up until they are done (LevelReady). BF_PAUSE_TEST runs press on their own.
  static const bool pause_test = [] {
    const char* v = std::getenv("BF_PAUSE_TEST");
    return v && *v;
  }();
  // BF_PLAYER_SPAWN=1 (tests): joined by the test, spawned as a player would (nothing pressed).
  static const bool player_spawn = [] {
    const char* v = std::getenv("BF_PLAYER_SPAWN");
    return v && *v == '1';
  }();
  if (g.stage == Stage::kInGame && g.seen_ready && g.leave_when_loaded && g.ready_at > g.leave_asked_at) {
    g.leave_when_loaded = false;
    g.entered = g.spawning = true;  // nothing more for this level
    g.script.clear();
    g.exit_chosen = true;
    g.flash_calls.push_back("cmd:doExitLevel|");
    REXLOG_INFO("BF menu driver: the level loaded is a stand in for a map this game could not have: Exit Game");
  }
  // The map editor app spawns its soldier itself as each of its levels loads (after every build too): the editor comes
  // on at once, with nothing for the person to press on the spawn screen.
  if (g.stage == Stage::kInGame && g.seen_ready && !g.spawning && !pause_test && (AutoTest() || EditorApp() || benchmark::WantsSpawn()) && !player_spawn &&
      (Since(g.last_load_update) > 1.0 || Since(g.ready_at) > (bf::reborn::menu_scene::mine() ? 0.3 : 4.0))) {  // ours: 0.3
    g.spawning = true;
    g.spawn_at = now;
    // BF_SPAWN_PRESSES (dev builds, tests): the spawn screen's presses instead, buttons separated by commas (a, b, up,
    // down, left, right), 2 s apart: another spawn point than the default, the carrier.
    std::string presses = "a,a,a";
#if defined(BF_DEV_TOOLS)
    if (const char* v = std::getenv("BF_SPAWN_PRESSES"); v && *v) presses = v;
#endif
    for (size_t pos = 0, i = 0; pos <= presses.size(); ++i) {
      const size_t comma = std::min(presses.find(',', pos), presses.size());
      const std::string b = presses.substr(pos, comma - pos);
      // lsr, lsl: the left stick right or left (the spawn screen's kit choice), carried in the two button bits XInput
      // leaves unused and turned into the stick where the driver's press joins the pad (13 Nov 2026).
      // y: the deploy screen's Set to flag spawn.
      const uint16_t button = b == "b" ? 0x2000 : b == "y" ? 0x8000 : b == "x" ? 0x4000 : b == "up" ? 0x0001
                              : b == "down" ? 0x0002 : b == "left" ? 0x0004 : b == "right" ? 0x0008
                              : b == "lsr" ? 0x0400 : b == "lsl" ? 0x0800 : kA;
      g.script.push_back({bf::reborn::menu_scene::mine() ? (i ? 0.8 : 0.1) : i ? 2.0 : 0.5, button});
      pos = comma + 1;
    }
    g.script_at = now;
    g_walking = true;
    REXLOG_INFO("BF menu driver: level loaded, spawning");
  }
  // Tests and the editor app: the spawn presses done but the deploy screen still up (a heavy level after a build: the
  // presses came before it was ready, and the soldier never spawned, me424): A again every 4 s, ten times. Only until
  // the soldier first leaves the deploy screen: after a death it is the person's (or the test's) own to spawn again.
  // Never into a stand in level's Exit Game. A player's own game presses nothing.
  {
    static Clock::time_point retry_at{};
    static int retries = 0;
    static bool spawned = false;  // the soldier was in the world (on foot or seated) since this level's spawn presses
    static Clock::time_point level_spawn_at{};  // whose: a new level's spawn presses start it all again
    if (!g.spawning || g.spawn_at != level_spawn_at) retries = 0, spawned = false, retry_at = now, level_spawn_at = g.spawn_at;
    // On foot, or seated (a plane's seat on Coral Sea too) with the deploy screen down, both for 2 s on end since the
    // spawn presses (the pad hook's test alone read true on the deploy screen after a reload: me460, me461).
    static Clock::time_point seated_from{};
    const int64_t in_world_since = g_local_in_world_since.load();
    const bool seated_now = in_world_since && in_world_since > g.spawn_at.time_since_epoch().count() && !SpawnMouseActive();
    if (!seated_now) seated_from = now;
    const bool seated_settled = seated_now && Since(seated_from) > 2.0;
    if (g.spawning && !spawned && (LocalOnFoot() || seated_settled)) {
      spawned = true;
      REXLOG_INFO("BF menu driver: in the world ({}): no more deploy screen presses for this level",
                  LocalOnFoot() ? "on foot" : "seated");
    }
    if ((AutoTest() || EditorApp() || benchmark::WantsSpawn()) && !player_spawn && g.spawning && !g.exit_chosen &&
        !spawned && g.script.empty() &&
        Since(g.spawn_at) > 8.0 && SpawnMouseActive() && retries < 10 && Since(retry_at) > 4.0) {
      retry_at = now, ++retries;
      g.script.push_back({0.2, kA});
      g.script_at = now;
      REXLOG_INFO("BF menu driver: still on the deploy screen: A again ({} of 10)", retries);
    }
    // The benchmark (benchmark.cpp): a soldier killed during it spawns again (the deploy screen is not its picture).
    {
      static Clock::time_point bench_respawn_at{};
      if (benchmark::WantsSpawn() && g.spawning && spawned && g.script.empty() && SpawnMouseActive() &&
          Since(bench_respawn_at) > 4.0) {
        bench_respawn_at = now;
        g.script.push_back({0.2, kA});
        g.script_at = now;
        REXLOG_INFO("BF menu driver: the deploy screen after a death during the benchmark: A");
      }
    }
#if defined(BF_DEV_TOOLS)
    // BF_DEV_RESPAWN=1 (tests): after a death too, A every 4 s while the deploy screen is up (the Christmas boss mode's
    // tests: its switch to the fight kills every soldier, and the player then spawns on their carrier).
    static const bool respawn = [] {
      const char* v = std::getenv("BF_DEV_RESPAWN");
      return v && *v == '1';
    }();
    static Clock::time_point respawn_at{};
    if (respawn && AutoTest() && g.spawning && spawned && g.script.empty() && SpawnMouseActive() &&
        Since(respawn_at) > 4.0) {
      respawn_at = now;
      g.script.push_back({0.2, kA});
      g.script_at = now;
      REXLOG_INFO("BF menu driver: the deploy screen after a death: A (BF_DEV_RESPAWN)");
    }
    // BF_SUICIDE_AT=<s> (tests): the soldier dies that long after the first level's spawn presses, wherever he is (in a
    // vehicle's seat too, where the editor's own steps do not run): the deploy screen is the test's own after it.
    static const double suicide_at = [] {
      const char* v = std::getenv("BF_SUICIDE_AT");
      return v && *v ? std::atof(v) : 0.0;
    }();
    static bool suicided = false;
    if (suicide_at > 0 && !suicided && g.spawning && Since(g.spawn_at) > suicide_at) {
      suicided = true;
      REXLOG_INFO("BF menu driver: test suicide ({})", spawned ? "in the world" : "not in the world");
      g.flash_calls.push_back("cmd:suicide|");  // (as SuicideNow, whose lock this step already holds)
    }
#endif
  }
  // Loading complete for the player: the game's own Start (enterInGame), or Start in open squad, once the level is
  // ready after a join (TekRantGaming, 10 Nov 2026: a join loads straight into the server; docs/MENUS-PLAN.md). Test runs
  // press through it as before.
  if (g.stage == Stage::kInGame && g.seen_ready && !g.entered && (!AutoTest() || player_spawn) && !pause_test &&
      REXCVAR_GET(bf_skip_loading_complete) && Since(g.ready_at) > 0.5) {
    g.entered = true;
    if (REXCVAR_GET(bf_join_open_squad)) {
      g.flash_calls.push_back("cmd:svSetKey|autoLookForSquad,1");
      g.flash_calls.push_back("cmd:svSetValue|1");
    }
    g.flash_calls.push_back("cmd:enterInGame|");
    REXLOG_INFO("BF menu driver: Loading complete: on to the deploy screen{}",
                REXCVAR_GET(bf_join_open_squad) ? " in an open squad" : "");
  }
  if (g.stage == Stage::kInGame && g.script.empty() && now >= g.press_until) g_walking = false;
  // The connection ended and BF did not leave on its own (run pz11, the server stopped): BF went back to its menu
  // with a "Connection problem" notice.
  if (g.ended && !g.left && g.stage == Stage::kInGame && Since(g.ended_at) > 2) {
    g.lost = true;
    g.left = true;
    REXLOG_INFO("BF menu driver: connection to the server lost");
    ShowLostNotice();
  }
  if (g.left && g.stage == Stage::kInGame) {  // out of the match: back to our menu once BF's menu is up again
    g.left = g.ended = false;
    g.script.clear();
    Enter(Stage::kReturning);
    g_walking = true;
  }
  // A backend switch (online_services.cpp SwitchOnlineBackend, 1 Dec 2026): the game says its connection to EA was
  // lost, signs in to the new backend at once, and leaves the notice up. The player never chose that: A takes it away
  // behind our menu (the user: "should automatically be accepted in the background"), but only once the sign in is
  // done: an A while it ran stopped it (run of 1 Dec 17:51, A 0.3 s after the cut: no Theater again, the join waited).
  if (bf1943::OnlineBackendSwitchedLately() && bf1943::OnlineBackendReady() && g.stage != Stage::kInGame &&
      g.stage != Stage::kBoot && g.dialogs > 0 && now >= g.next_press) {
    Press(kA), g.next_press = now + std::chrono::seconds(1);
    REXLOG_INFO("BF menu driver: the backend switch's lost connection notice taken away ({} dialog(s) open)", g.dialogs);
  }
  // Ours: with no server the game's sign in fails every 16 s, and its notice (Retry or Cancel) opens over its menu. Before
  // the training is picked the A below answers it. Once it is picked (kInGame at once, the game says that it loads) nobody
  // did: the game loads nothing before the answer, behind our page the player saw no notice for some 10 s, and then had to
  // answer one that they never asked for (26 December 2026: 5 of 5 picks in that second, no load in 32 and in 72 s). So
  // its Cancel goes for them, again after 2 s while a notice is up, and only until the level's loading screen.
  if (g.stage == Stage::kInGame && g.server == "Tutorial" && !g.load_screen && g.dialogs > 0 && Since(g.dialog_at) > 0.5 &&
      now >= g.next_press) {
    Press(kB), g.next_press = now + std::chrono::seconds(2);
    REXLOG_INFO("BF menu driver: the game's notice in front of the training: its Cancel ({} dialog(s) open)", g.dialogs);
  }
  // A backend switch that found no connection to end (online_services.cpp OnlineBackendSignInWait: the game was not
  // signed in, offline or after a LAN match): 8 s on with no Theater (a switch that ended live connections has it in
  // about 3 s), the game is asked to sign in as its own sign in notice's A asks it (presenceRequestOnline 1, then
  // presenceRestartLogin: run r0410h's command log), again every 16 s (an offline sign in gives up in about that), at
  // most 6 times a switch. Without it a Custom Match hosted on LAN with no internet waited on "Joining your match"
  // until its 150 s limit every time after the first (15 Dec 2026, players' "stuck on Starting Match"): the first
  // match's switch is met by the sign in notice's own A, pressed again and again before the game's menu (kTitleDone),
  // but once a match was played the game is at its menu, its sign in to the unreachable main backend failed, and
  // nothing asked again (runs r0410f and t7a: 0.4.8.10 and 0.4.8.11-test7).
  {
    int64_t mark = 0;
    const double waited = bf1943::OnlineBackendSignInWait(&mark);
    if (mark != g.login_switch) g.login_switch = mark, g.login_asks = 0;
    // Only at the game's own menu (kAtMenu, or after a failed join): before it (kTitleDone) the sign in notice's A
    // asks again by itself, and a second ask while one sign in ran signed in twice and froze the join's load (run fix1:
    // "CmTest" in, out, "CmTest2" in, then no frame for 21 s). Never within 16 s of any sign in asked (ours or the
    // game's menu's own).
    // Ours: of a split screen's further games one that has no connection left to end asks at once: the first player loads already.
    const double least = bf::reborn::split_screen::second() && !OnlineConnected() ? 1 : 8;
    if (waited > least && g.login_asks < 6 && (g.stage == Stage::kAtMenu || g.stage == Stage::kFailed) &&
        Since(g.login_cmd_at) > 16 && Since(g.notice_at) > 16 && (g.login_asks == 0 || Since(g.login_at) > 16)) {
      ++g.login_asks, g.login_at = now;
      g.flash_calls.push_back("cmd:presenceRequestOnline|1");
      g.flash_calls.push_back("cmd:presenceRestartLogin|undefined");  // (its argument as the menu sends it)
      REXLOG_INFO("BF menu driver: no sign in {:.0f} s after the backend switch (the game was not signed in): the "
                  "game asked to sign in (try {} of 6)", waited, g.login_asks);
    }
  }
  switch (g.stage) {
#if defined(BF_DEV_TOOLS)
    case Stage::kAtMenu: {
      // BF_DEV_STRAY=<s> (tests): so long after a match the game's Quick Match is asked for, as nobody did.
      static const double after = [] { const char* v = std::getenv("BF_DEV_STRAY"); return v ? std::atof(v) : 0; }();
      static bool sent = false;
      if (after > 0 && !sent && g.exit_chosen && Since(g.stage_at) > after) sent = true, g.flash_calls.push_back("cmd:startQuickMatch|1");
      break;
    }
#endif
    case Stage::kReturning:
      // A kick or a lost connection leaves a notice over BF's online menu: A dismisses it (one A only, the next one
      // would start a Quick Match, run pz12). Then BF's list is emptied again.
      // Any way out but Exit Game leaves one: an autokick at Loading complete gives reason 0 and BF's Kicked notice,
      // which our menu covered (run rot1mapb; its UI sends no event for it, run kicktrace1).
      if (g.step == 0 && (g.lost || g.disconnect_reason != 0 || !g.exit_chosen) && Since(g.stage_at) > 5)
        Press(kA), g.step = 1;
      // Ours: Exit Game leaves no notice, and the game's menu is up and online again a second or two later. It says so
      // itself. The ten seconds are for the other ways out.
      else if (Since(g.stage_at) > 10 ||
               (REXCVAR_GET(bf_fast_hidden_menu) && g.exit_chosen && !g.lost && g.disconnect_reason == 0 &&
                g.dialogs == 0 && g.online_at > g.stage_at && Since(g.online_at) > 0.3 && OnlineBackendReady())) {
        g.lost = false;
        // BF's own list stays (our list is drawn over it, and its rows are pressed for the player).
        Enter(Stage::kAtMenu);
        g_walking = false;
        ShowGameMenu();
      }
      break;
    case Stage::kBoot:  // the films and the title screen: the player's Start (tests: ours every 2 s) until the profile's
                        // settings are loaded; then the sign in is ours, the player's pad held back meanwhile
      // The player's pad stays theirs: BF's autosave notice ("When you see this icon...", A OK) comes next, and the
      // player's A on it is the sign in's A (TekRantGaming, 7 Nov: the notice would not let him pass while we held the pad).
      // Behind the launcher's pages (game_menu_launcher.inc) the films and the title are skipped for the player once a
      // name is chosen, and the sign in goes on by itself: Play then finds BF's online menu up.
      if (g.seen_settings) Enter(Stage::kTitleDone), g_walking = AutoTest() || LauncherLetsGameSignIn();
      else if ((AutoTest() || LauncherLetsGameSignIn()) && now >= g.next_press)
        Press(kStart, REXCVAR_GET(bf_fast_hidden_menu) ? 100 : 300),
            g.next_press = now + std::chrono::milliseconds(REXCVAR_GET(bf_fast_hidden_menu) ? 200 : 500);
#if defined(BF_DEV_TOOLS)
      else if (const char* v = std::getenv("BF_PLAYER_START"); v && *v) {
        // BF_PLAYER_START=<s>,<s>... (tests of the start): Start at those seconds after the driver began, as the
        // player's own press.
        static const auto began = now;
        static size_t next = 0;
        std::vector<double> at;
        for (const char* c = v; *c;) {
          at.push_back(std::atof(c));
          while (*c && *c != ',') ++c;
          if (*c) ++c;
        }
        if (next < at.size() && Since(began) >= at[next]) {
          ++next;
          Press(kStart, 200);
          REXLOG_INFO("BF menu driver: test press of Start, as the player's");
        }
      }
#endif
      break;
    case Stage::kTitleDone:  // Start at 3 s and 7 s, A at 15 s (online: the EA login), as in runs ded10 and aj1
#if defined(BF_DEV_TOOLS)
      // BF_PLAYER_OK=<s> (tests of the start): the player's A on the autosave notice that long after it came.
      if (const char* v = std::getenv("BF_PLAYER_OK"); v && *v && g.step < 3 && !g.player_ok &&
          Since(g.stage_at) > std::atof(v)) {
        Press(kA, 200), g.player_ok = true;
        REXLOG_INFO("BF menu driver: test press of A on the autosave notice, as the player's");
      }
#endif
      // Ours: looked at again as our own press is (below). The notice did not always take that one A, or came back when the match of
      // the first start's test had its sign in cut off, and nothing pressed it any more: the test waited for good.
      if (g.step < 3 && std::exchange(g.player_ok, false)) g.step = 3, g_walking = true, g.notice_presses = 1, g.notice_at = now;  // signed in by the player's A: ours now
      // A hidden sign in (our launcher, tests): the autosave notice opens with the profile's settings (numDialogs 1,
      // 0.4 s after the title's Start, run boottrace1), so its A goes one second after it is seen instead of at 15 s
      // (the two Starts before it did nothing there): about 14 s off every start. The timed presses below stay for a
      // start that shows no notice, and the player's own sign in keeps them (the notice stays up to be read).
      // Not in the stage's first second either: started from our launcher's Play the notice can be up before the
      // title is done, and an A at the stage's first moment was not taken; the sign in then waited 45 s for the
      // retry below and TekRantGaming gave up on "can't connect" (11 Nov, run pcopy2: 56 s from Play to the sign in). While
      // the notice stays up after our A, it is pressed again every 4 s (up to four times).
      else if (g.step < 3 && g_walking && g.dialogs > 0 && SinceInFilm(g.dialog_at, g.dialog_film) > 1.0 &&
               SinceInFilm(g.stage_at, g.stage_film) > 1.0) {
        Press(kA), g.step = 3, g.notice_presses = 1, g.notice_at = now;
        REXLOG_INFO("BF menu driver: the autosave notice is up: its A");
      }
      else if (g.step == 3 && !g.seen_presence && g.notice_presses > 0 && g.notice_presses < 4 && g.dialogs > 0 &&
               Since(g.notice_at) > 4.0) {
        Press(kA), ++g.notice_presses, g.notice_at = now;
        REXLOG_INFO("BF menu driver: the autosave notice is still up: its A again");
      }
      else if (g.step == 0 && Since(g.stage_at) > 3) Press(kStart), g.step = 1;
      else if (g.step == 1 && Since(g.stage_at) > 7) Press(kStart), g.step = 2;
      else if (g.step == 2 && Since(g.stage_at) > 15) Press(kA), g.step = 3, g_walking = true;
      else if (g.step == 3 && Since(g.stage_at) > 45) g.step = 2, g.stage_at = now - std::chrono::seconds(10);
      else if (g.step == 3 && g.seen_presence) {
        // Online, with BF's Quick Match row selected underneath: hide BF's content and open our menu.
        if (const char* v = std::getenv("BF_FLASH_TEST"); v && *v) {  // dev experiments: paths separated by commas
          const std::string list = v;
          for (size_t at = 0; at < list.size();) {
            const size_t comma = std::min(list.find(','), list.size()) == list.size() ? list.size() : list.find(',', at);
            const size_t end = comma == std::string::npos ? list.size() : comma;
            if (end > at) g.flash_calls.push_back(list.substr(at, end - at));
            at = end + 1;
          }
        }
        // BF's button list (menuMC.startMc) is emptied; its animated scene and logo stay, our menu sits over them.
        // BF's own list stays (our list is drawn over it, and its rows are pressed for the player).
        Enter(Stage::kAtMenu);
        g_walking = false;
        ShowGameMenu();
      }
      break;
    case Stage::kOnline:  // BF's menu is reloaded (StartAutoJoin); then the game's own Quick Match command until the
                          // query starts (the backend's reservation makes it the server picked; docs/MENUS-PLAN.md)
      // The command goes 1 s after the reload (it was 4 s while our driver pressed BF's own Quick Match row; the
      // command itself needs no row), then again 5 s apart until the query starts.
      if (g.stray) g.stage_at = now, g.stage_film = g.film;  // ours: first the match that nobody asked for has to go
      else if (g.seen_query) Enter(Stage::kQuickMatch);
      else if ((g.tries ? Since(g.stage_at) > 1 + 5.0 * g.tries : SinceInFilm(g.stage_at, g.stage_film) > 1) && g.tries < 4)
#if defined(BF_DEV_TOOLS)
        // BF_DEV_JOIN_FAILS=1 (tests): the game is not asked, so that the join does not go through. =once: it is asked again only
        // after a sign in anew, as when its connection had ended unseen.
        if (static const std::string v = [] { const char* e = std::getenv("BF_DEV_JOIN_FAILS"); return std::string(e ? e : ""); }();
            v == "1" || (v == "once" && !bf1943::OnlineBackendSwitchedLately())) ++g.tries;
        else
#endif
        g.flash_calls.push_back("cmd:startQuickMatch|1"), ++g.tries;
      else if (g.tries >= 4 && Since(g.stage_at) > 30) Enter(Stage::kFailed), g_walking = false;
      break;
    case Stage::kQuickMatch:  // waiting for the level to start loading
      if (Since(g.stage_at) > 60) Enter(Stage::kFailed), g_walking = false;
      break;
    default:
      break;
  }
  return now < g.press_until ? g.press : 0;
}

bool TraceOn() {
  static const bool on = [] {
    const char* v = std::getenv("BF_NET_TRACE");
    return v && *v && *v != '0';
  }();
  return on;
}

}  // namespace

// Ours: whether the player sees one of our pages at the start or in a join, and not the game behind it. Under the lock.
static bool BehindOurPages() {
  return g.stage == Stage::kBoot || g.stage == Stage::kTitleDone ? AutoTest() || LauncherLetsGameSignIn()
         : g.stage == Stage::kInGame ? g.seen_loading && !g.load_screen  // our joining page is still up
                                     : g.stage == Stage::kOnline || g.stage == Stage::kQuickMatch;
}
// For frame_rate.cpp (the menu film's clock): how many pictures more than the clock's may pass in this frame of the
// game. None where the player sees the game.
int HiddenFilmPictures() {
  if (!REXCVAR_GET(bf_fast_hidden_menu)) return 0;
  std::lock_guard<std::mutex> lock(g.mutex);
  return BehindOurPages() ? std::min(g.film_ahead, kFilmInAFrame) : 0;
}
// For frame_rate.cpp (the frame limit): a join is on its way, and our page is over the game.
bool JoinBehindOurPage() {
  if (!REXCVAR_GET(bf_fast_hidden_menu)) return false;
  std::lock_guard<std::mutex> lock(g.mutex);
  // The menu's scene is never seen on its way: its title goes as fast.
  return (bf::reborn::menu_scene::mine() || (g.stage != Stage::kBoot && g.stage != Stage::kTitleDone)) && BehindOurPages();
}
void NoteFilmPicture(bool extra) {
  std::lock_guard<std::mutex> lock(g.mutex);
  ++g.film, g.film_ahead -= extra;
}

// For game_menu.cpp: a click on the title screen, as the pad's Start (the game reads only the
// pad there).
void PressStartForPlayer() {
  std::lock_guard<std::mutex> lock(g.mutex);
  if (g.stage == Stage::kBoot) Press(kStart, 200);
  else if (g.stage == Stage::kTitleDone && g.step < 3) Press(kA, 200), g.player_ok = true;  // the autosave notice's OK
}

// The real pad's A during the sign in (the pad read): the autosave notice's OK, pressed as ours (the pad is held
// from then on, which blanked the player's own A in 0.1.9: the notice never closed, TekRantGaming), so ours is not pressed
// again.
void NotePlayerButtons(uint16_t pressed) {
  const bool ours = GameMenuOpen();
  std::lock_guard<std::mutex> lock(g.mutex);
  // Ours: not under our own page. An A in the first start's boxes is that box's, and signed the game in before its soldier had a name.
  if (g.stage == Stage::kTitleDone && g.step < 3 && (pressed & kA) && !g_walking && !ours) g.player_ok = true, Press(kA, 200);
}

// For game_menu.cpp: join (the server is reserved already), and the overlay's status.
void StartAutoJoin(const std::string& server) {
  std::lock_guard<std::mutex> lock(g.mutex);
  g.server = server;
  g.seen_query = g.seen_loading = g.seen_ready = g.spawning = g.entered = g.load_screen = false;
  g.ended = g.lost = g.exit_chosen = g.leave_when_loaded = false;
  g.disconnect_reason = 0;
  // Our menu emptied BF's button list; reload BF's menu (as leaving a match does) so Quick Match is there again.
  g.flash_calls.push_back("_root.exitMainMenu");
  g.flash_calls.push_back("_root.enterMainMenu");
  Enter(Stage::kOnline);
  g_walking = true;
}

// Ours: the player goes back from a join that did not go through. The driver is at the menu again: it stayed at the failed
// join until the next one, and the loading screen took that for a match (loading_page.inc), so it never ended.
void DropFailedJoin() {
  std::lock_guard<std::mutex> lock(g.mutex);
  if (g.stage != Stage::kFailed && g.stage != Stage::kOnline && g.stage != Stage::kQuickMatch) return;
  std::erase_if(g.flash_calls, [](const std::string& call) { return call.rfind("cmd:start", 0) == 0; });
  Enter(Stage::kAtMenu);
  g_walking = false;
}

// Ours: the join stands still. The game answers a join within a tenth of a second, so one that says nothing for this long is
// signed in to nothing (its connection to the servers ended unseen), and asking again does not help it.
bool JoinStandsStill() {
  std::lock_guard<std::mutex> lock(g.mutex);
  return (g.stage == Stage::kOnline && !g.stray && !g.seen_query && g.tries >= 1 && Since(g.stage_at) > 5) ||
         (g.stage == Stage::kQuickMatch && g.server != "Tutorial" && Since(g.stage_at) > 15);
}

// For game_menu.cpp: the game's own tutorial (its Help & Options > Tutorial: the startTutorial command loads the
// training level, Levels/Wake_island_tutorial, run tutorial1), then the match's stages as after a join: its load,
// Loading complete, in the level.
void StartTutorial() {
  std::lock_guard<std::mutex> lock(g.mutex);
  g.server = "Tutorial";
  g.seen_query = g.seen_loading = g.seen_ready = g.spawning = g.entered = g.load_screen = false;
  g.ended = g.lost = g.exit_chosen = g.leave_when_loaded = false;
  g.disconnect_reason = 0;
  g.flash_calls.push_back("cmd:startTutorial|");
  Enter(Stage::kQuickMatch);  // its load next (onStartLoading), as a join's
  g_walking = true;
}

// For our menus: a command as the game's own menu sends it (sub_826B6628: "startQuickMatch", "1"), run on the game's
// thread at its next pad read (FlashCalls).
void GameCommand(const std::string& name, const std::string& args) {
  std::lock_guard<std::mutex> lock(g.mutex);
  g.flash_calls.push_back("cmd:" + name + "|" + args);
}

// The scoreboard's team names after a change of team (TekRantGaming's 13 Nov note, and team balance's moves, 16 Nov
// 2026). The level's HUD movie (hud_root_cq) makes _root.factionSIDs, the scoreboard's [friendly, enemy] headings
// (USMC, IJN), once as it loads, from the game's extern.teamFactions; the in game menu's scoreboard (igm_mp_cq,
// updateBackground) sets its flags from extern.playerTeam every time but its headings from that array, so after a
// switch the flags were right and the names the old ones (run v41team2; tb_move4's shot 36). When the player's team
// changes, the array is reversed, and the end of round screen's two (factionSIDsWIN, factionSIDsLOSE) with it.
bool InMatch();
#if defined(BF_DEV_TOOLS)
void BenchFreeCam(PPCContext& ctx, uint8_t* base, bool hidden);  // bench_freecam.cpp
#endif
void TeamNamesTick() {
  if (!InMatch()) return;
  const int team = comms::Team();
  if (team != 1 && team != 2) return;
  const int shown = g_names_team.exchange(team);
  if (shown == 0 || shown == team) return;
  REXLOG_INFO("BF scoreboard: team {} now (the names were for team {}): its team names swapped", team, shown);
  std::lock_guard<std::mutex> lock(g.mutex);
  for (const char* a : {"_root.factionSIDs", "_root.factionSIDsWIN", "_root.factionSIDsLOSE"})
    g.flash_calls.push_back(std::string("reverse:") + a);
}

// For our menus: an ActionScript function of the game's menu called with no arguments ("_root.enterMainMenu").
void FlashCall(const std::string& path) {
  std::lock_guard<std::mutex> lock(g.mutex);
  g.flash_calls.push_back(path);
}

// Ours, for a split screen: the player's team changed while the deploy screen was up. That screen reads the team when it
// opens and never again, so its kits stayed the other side's. Left and opened anew, as a player would: B to the Frontline
// Report, up to its last row, Respawn, and A. False: the screen is not up.
bool DeployScreenAgain() {
  if (!SpawnMouseActive()) return false;
  std::lock_guard<std::mutex> lock(g.mutex);
  if (!g.script.empty()) return false;
  g.script = {{0.05, uint16_t(0x2000)}, {0.7, uint16_t(0x0001)}, {0.4, kA}};
  g.script_at = Clock::now();
  g_walking = true;
  return true;
}

// For the pause menu (game_menu.cpp): BF's own pause menu ("Frontline Report": My Squad, Scoreboard, Help & Options,
// Leaderboards, Achievements, Exit Game, Suicide; B resumes), walked from Start. 1: its scoreboard, 2: leave the
// match (Exit Game, then A on its confirmation, run pz2).
void RunPauseAction(int action) {
  std::lock_guard<std::mutex> lock(g.mutex);
  constexpr uint16_t kDown = 0x0002;
  g.script.clear();
  g.script.push_back({0.2, kStart});
  if (action == 1) {
    g.script.push_back({0.8, kDown});
    g.script.push_back({0.5, kA});
  } else if (action == 3) {  // dev test: spawn from Loading complete (no Start)
    g.script.clear();
    for (int i = 0; i < 3; ++i) g.script.push_back({i ? 2.0 : 0.1, kA});
  } else if (action == 4) {
    // Exit Game from BF's pause that is already open (our list over it): its sixth row, then the confirmation.
    g.script.clear();
    for (int i = 0; i < 5; ++i) g.script.push_back({i ? 0.45 : 0.15, kDown});
    g.script.push_back({1.0, kA});
    g.script.push_back({3.0, kA});
    g.script.push_back({4.0, kA});
  } else if (action == 2) {
    // The timing of run pz2: BF's pause menu takes presses about a second apart.
    for (int i = 0; i < 5; ++i) g.script.push_back({i ? 1.0 : 3.0, kDown});
    // Exit Game, then its confirmation: it comes up about 2.5 s later (run pz2). A second A in case the first came
    // early; leaving clears the rest of the script (Step), so it never reaches BF's menu.
    g.script.push_back({2.0, kA});
    g.script.push_back({4.0, kA});
    g.script.push_back({4.0, kA});
  }
  g.script_at = Clock::now();
  g_walking = true;
}

// Leaving the match (Exit Game) and Suicide, as the game's own pause rows do: their commands.
void LeaveMatch() {
  std::lock_guard<std::mutex> lock(g.mutex);
  g.exit_chosen = true;
  g.flash_calls.push_back("cmd:doExitLevel|");
}
// The level loading now is a stand in (custom_maps.cpp): leave as soon as it is loaded (Step).
void LeaveWhenLoaded() {
  std::lock_guard<std::mutex> lock(g.mutex);
  g.leave_when_loaded = true;
  g.leave_asked_at = Clock::now();
}
void SuicideNow() {
  std::lock_guard<std::mutex> lock(g.mutex);
  g.flash_calls.push_back("cmd:suicide|");
}

// The player chose Exit Game in the pause (game_menu.cpp): no notice is left to dismiss after it.
void MarkExitChosen() {
  std::lock_guard<std::mutex> lock(g.mutex);
  g.exit_chosen = true;
}

// BF's own buttons, one after another (our pause list over BF's: its row's presses). 0.45 s apart: BF's pause list
// took presses 2 s apart in run origpause3 and about 1 s apart in run pz2; checked faster in run menu1a.
void PressBfTimed(const std::vector<std::pair<double, uint16_t>>& presses) {
  std::lock_guard<std::mutex> lock(g.mutex);
  g.script.clear();
  for (const auto& p : presses) g.script.push_back(p);
  g.script_at = Clock::now();
  g_walking = true;
}
bool BfPressesDone() {
  std::lock_guard<std::mutex> lock(g.mutex);
  return g.script.empty() && Clock::now() >= g.press_until;
}
void PressBf(const std::vector<uint16_t>& presses) {
  std::vector<std::pair<double, uint16_t>> timed;
  for (size_t i = 0; i < presses.size(); ++i) timed.push_back({i ? 0.3 : 0.15, presses[i]});
  PressBfTimed(timed);
}

bool InMatch() {
  std::lock_guard<std::mutex> lock(g.mutex);
  return g.stage == Stage::kInGame;
}

// For the joining page: the level's loading screen is up (until then the game's own menu, its "Joining game" box,
// is still on screen for a second or two after the load began: our page stays over it).
bool LoadingScreenShown() {
  std::lock_guard<std::mutex> lock(g.mutex);
  return g.seen_loading && g.load_screen;
}

// The level has loaded (BF's Loading complete, or later): for the dev pause test.
uint64_t LevelLoadCount() { return g_level_loads.load(); }

bool LevelLoaded() {
  std::lock_guard<std::mutex> lock(g.mutex);
  return g.stage == Stage::kInGame && g.seen_ready && (Since(g.last_load_update) > 1.0 || Since(g.ready_at) > 4.0);
}

// For the joining screen: the level has loaded and the spawn presses are done (Step), or a minute has gone by in the
// match.
bool LevelReady() {
  std::lock_guard<std::mutex> lock(g.mutex);
  if (g.stage != Stage::kInGame) return false;
  return (g.spawning && g.script.empty() && Since(g.spawn_at) > 5.5) || Since(g.stage_at) > 60;
}

int MenuDriverStage() {
  std::lock_guard<std::mutex> lock(g.mutex);
  return static_cast<int>(g.stage);
}
// Ours: the connection to the match has ended and the stage does not say so yet (it waits 2 s for the game to leave by
// itself; the loading screen is up at once, so that the game's old menu is not seen behind it: loading_page.inc).
bool MenuDriverCutOff() {
  std::lock_guard<std::mutex> lock(g.mutex);
  return g.ended && g.stage == Stage::kInGame;
}
// Ours: the level is in and nothing ended it: the game's rumble is the player's (input_settings.cpp).
bool RumbleBelongs() { return g_level_in.load(std::memory_order_relaxed); }
// Ours: how long the server's next level loads already, in seconds; -1 while none does (join_page.inc).
double NextLevelLoads() {
  const int64_t since = g_next_level_since.load();
  return since ? std::chrono::duration<double>(Clock::now().time_since_epoch() - Clock::duration(since)).count() : -1;
}
bool GameDialogsOpen() {
  std::lock_guard<std::mutex> lock(g.mutex);
  return g.dialogs > 0;
}

// A Custom match waits to be joined and one of the game's notices stands behind our page (game_menu_launcher.inc):
// after a match the game says its connection to the backend of that match was lost. Our menu has the pad, so only
// this A reaches the notice.
void CloseGameDialog() {
  std::lock_guard<std::mutex> lock(g.mutex);
  const auto now = Clock::now();
  if (g.dialogs <= 0 || g.stage == Stage::kBoot || g.stage == Stage::kInGame || now < g.next_press) return;
  // When the backend of the last match goes away, the game shows a first notice and tries for 16 s to sign in again by
  // itself. Then a second notice opens, and only its A asks for a sign in (24 December 2026: numDialogs 1 a second after
  // our server ended, 2 at 17.1 s). An A before that took the first one away, the join began without a sign in, and the
  // second one opened in front of it: "The join did not go through", in 3 of 3 matches hosted 16 s after the last. So
  // wait for the second, and 20 s at most.
  if (g.stage == Stage::kAtMenu && g.dialogs == 1 && Since(g.dialog_at) < 20) return;
  Press(kA), g.next_press = now + std::chrono::seconds(1);
  REXLOG_INFO("BF menu driver: the game's notice in front of the Custom match taken away ({} dialog(s) open)", g.dialogs);
}

}  // namespace bf1943

// Ours: before the game lets a level load, and before its menu comes back from one, the menu fades to black. It moves by 1.5
// a second (sub_8244FBE0), so that is 0.67 s in which nothing else is done: sub_82472C30, once a frame, goes on only when
// the fade is where it should go. Behind our pages (a join, the way out of a match, the start) nobody sees it, and it is
// there at once.
REX_EXTERN(sub_8241EA00);  // whether the menu can fade now: without it the game takes the fade back
REX_EXTERN(__imp__sub_82472C30);
REX_HOOK_RAW(sub_82472C30) {
  uint8_t* const fade = base + ctx.r3.u32 + 0x42370;  // how black it is, and how black it shall be
  if (std::memcmp(fade, fade + 4, 4) != 0 && REXCVAR_GET(bf_fast_hidden_menu)) {
    bool hidden;
    {
      std::lock_guard<std::mutex> lock(bf1943::g.mutex);
      hidden = bf1943::BehindOurPages() || (bf1943::g.stage == bf1943::Stage::kReturning && bf1943::g.exit_chosen);
    }
    PPCContext c = ctx;
    if (hidden && (sub_8241EA00(c, base), c.r3.u32 & 0xFF)) std::memcpy(fade, fade + 4, 4);
  }
  __imp__sub_82472C30(ctx, base);
}

// EA's layer leaves the game (sub_824BDC50(game)): after Exit Game, a kick or a lost connection.
REX_EXTERN(__imp__sub_824BDC50);
REX_HOOK_RAW(sub_824BDC50) {
  {
    std::lock_guard<std::mutex> lock(bf1943::g.mutex);
    if (bf1943::g.stray) bf1943::StrayEnds("the game left it");  // ours
    else bf1943::g.left = true;
  }
  REXLOG_INFO("BF menu driver: left the game");
  __imp__sub_824BDC50(ctx, base);
}

// The game client's connection to the server ends (sub_8237CE40(connection, reason)): 0 ok, 4 kicked, 6 error.
REX_EXTERN(__imp__sub_8237CE40);
REX_HOOK_RAW(sub_8237CE40) {
  {
    std::lock_guard<std::mutex> lock(bf1943::g.mutex);
    if (!bf1943::g.stray) {  // ours: the end of a match that nobody asked for is none of the player's
      bf1943::g.disconnect_reason = ctx.r4.u32;
      bf1943::g.ended = true;
      bf1943::g.ended_at = bf1943::Clock::now();
    }
  }
  // Who ended it (17 Nov 2026: when the backend restarts, every player's match ends here with reason 0, while the
  // server and its host go on): the caller and the guest's return addresses above it.
  const auto load = [base](uint32_t at) {
    uint32_t v;
    std::memcpy(&v, base + at, 4);
    return __builtin_bswap32(v);
  };
  std::string callers = fmt::format("{:08X}", uint32_t(ctx.lr));
  for (uint32_t sp = ctx.r1.u32, i = 0; i < 6 && sp >= 0x70000000u && sp < 0x80000000u; ++i) {
    const uint32_t back = load(sp);
    if (back <= sp || back >= 0x80000000u) break;
    callers += fmt::format(" {:08X}", load(back - 8));
    sp = back;
  }
  REXLOG_INFO("BF menu driver: game connection ended, reason {} (from {})", ctx.r4.u32, callers);
  __imp__sub_8237CE40(ctx, base);
}

// The client's online events (sub_823ACE78(this, ?, event, data)): for event 23 its status (data +40, 0 to 6) decides;
// every status but 3 sets the game session's state to 3, and the session update (sub_823ACA80) then ends the match
// ("game connection ended, reason 0" above). Logged, to see which status a lost backend link brings (17 Nov 2026:
// every player's match ended at a backend restart while the server and its host went on).
// Runs bounce3 and keep1 (17 Nov 2026): status 3 when the game comes online (at the join), status 4 the moment its
// backend link drops, and the match ends a millisecond later. Passing status 4 over does not keep the match: the
// online layer also closes the game's own socket to the host and unregisters its network keys, so the client sat in a
// dead match instead of going back to the menu. Logged only.
REX_EXTERN(__imp__sub_823ACE78);
REX_HOOK_RAW(sub_823ACE78) {
  if (ctx.r5.u32 == 23 && ctx.r6.u32 >= 0x10000 && ctx.r3.u32 >= 0x10000) {
    const auto load = [base](uint32_t at) {
      uint32_t v;
      std::memcpy(&v, base + at, 4);
      return __builtin_bswap32(v);
    };
    REXLOG_INFO("BF menu driver: online event 23, status {} (session state {}, lr {:08X})", load(ctx.r6.u32 + 40),
                load(ctx.r3.u32 + 84), uint32_t(ctx.lr));
  }
  __imp__sub_823ACE78(ctx, base);
}

REX_EXTERN(sub_82434578);  // a call message from the UI's pool
REX_EXTERN(sub_821D51C8);  // string assign
REX_EXTERN(sub_8242F710);  // queue a call message
REX_EXTERN(sub_82958C20);  // dev probe: an APT string from text
REX_EXTERN(sub_82986340);  // dev probe: the root scope
REX_EXTERN(sub_8297DD10);  // dev probe: look a path up
REX_EXTERN(sub_8295C470);  // dev probe: release an APT string
REX_EXTERN(sub_82954348);  // the Flash player's loadMovie(player, url, target)
REX_EXTERN(sub_824253A0);  // resolve a call (ui, text, &flag, &target): marks the message valid
REX_EXTERN(sub_82958700);  // the script heap's allocation (the "call:" form's text values)
REX_EXTERN(sub_8295CA08);  // a text value made in place
REX_EXTERN(sub_8295B1A0);  // a number value (the "call:" form's arguments)
REX_EXTERN(sub_82986450);  // call a script function (name, &result, scope: `this`, argc, argv)

// The game's calls into its Flash menu by function name (sub_8243BB70(ui, name)), e.g. presenceConnected. Our own
// calls (hideContent) go out right after one of the game's, on the same thread with the same UI object.
// The menu's commands to the game: the Flash player's FSCommand callback sub_826B6628(name, args) (the pointer at
// 0x82D13C78, called by the APT runtime's GetURL for "FSCommand:<name>"). It hands the name to sub_826B5B10, which
// runs a few itself (sounds, the 3D scene) and passes the others to the game's handler sub_8246D918 (the UI object's
// method +0x28), which looks the name up in the table at 0x82020080 (name, number: startQuickMatch 0x75, suicide
// 0x84, doExitLevel 0x18, ...) and acts on its number. Our menus call it the same way (GameCommand below), so a
// button of ours does what the game's own does. BF_NET_TRACE or BF_DEV_CMDLOG: each command logged.
REX_EXTERN(__imp__sub_826B6628);
REX_HOOK_RAW(sub_826B6628) {
  static const bool log = [] {
    const char* v = std::getenv("BF_DEV_CMDLOG");
    return (v && *v == '1') || bf1943::TraceOn();
  }();
  // numDialogs <n>: how many of the game's dialogs are open (the sign in's autosave notice, MenuDriver's kTitleDone).
  if (const uint32_t n = ctx.r3.u32; n && std::memcmp(base + n, "numDialogs", 11) == 0) {
    const int open = ctx.r4.u32 ? std::atoi(reinterpret_cast<const char*>(base + ctx.r4.u32)) : 0;
    std::lock_guard<std::mutex> lock(bf1943::g.mutex);
    if (open > 0 && bf1943::g.dialogs == 0)
      bf1943::g.dialog_at = std::chrono::steady_clock::now(), bf1943::g.dialog_film = bf1943::g.film;
    bf1943::g.dialogs = open;
  }
  // Ours: Exit Game on one of the game's own screens (the deploy screen's) is the player's choice as much as our pause's.
  // Without this the driver took it for a kick and sent an A for a notice that was not there. That A was the Quick Match of
  // the game's menu behind ours: it went back into the same server, and the next join never began (27 December 2026).
  if (const uint32_t n = ctx.r3.u32; n && std::memcmp(base + n, "doExitLevel", 12) == 0) {
    std::lock_guard<std::mutex> lock(bf1943::g.mutex);
    if (bf1943::g.stage == bf1943::Stage::kInGame && !bf1943::g.ended && !bf1943::g.exit_chosen) {
      bf1943::g.exit_chosen = true;
      REXLOG_INFO("BF menu driver: Exit Game on the game's own screen");
    }
  }
  // A sign in asked (the notice's A, or the driver's own ask after a backend switch): the next ask waits for it.
  if (const uint32_t n = ctx.r3.u32; n && std::memcmp(base + n, "presenceRestartLogin", 21) == 0) {
    std::lock_guard<std::mutex> lock(bf1943::g.mutex);
    bf1943::g.login_cmd_at = std::chrono::steady_clock::now();
  }
  if (log) {
    auto text = [&](uint32_t p) {
      std::string out;
      for (uint32_t i = 0; p && i < 120 && base[p + i]; ++i) out += char(base[p + i]);
      return out;
    };
    const std::string name = text(ctx.r3.u32), args = text(ctx.r4.u32);
    static const std::set<std::string> noisy = {"getPressedKeys", "enableAnalog", "refreshArray", "setArrayIndex"};
    static std::atomic<int> lines{0};
    if (!noisy.count(name) && lines.fetch_add(1) < 3000)
      REXLOG_INFO("BF menu command {} ({}) lr {:08X}", name, args, uint32_t(ctx.lr));
  }
  // The scoreboards' Y (the console's gamer card, which the PC never had): mute or unmute that player (voice_mute.h).
  if (ctx.r3.u32 && std::strcmp(reinterpret_cast<const char*>(base + ctx.r3.u32), "showGamerCard") == 0 &&
      bf1943::mute::TakeGamerCard(ctx.r4.u32 ? reinterpret_cast<const char*>(base + ctx.r4.u32) : nullptr))
    return;
  // Ours, Rush: whoever was killed waits a while. Deploy pressed before that is kept, and sent when the wait is over.
  if (ctx.r3.u32 && std::strcmp(reinterpret_cast<const char*>(base + ctx.r3.u32), "doSpawn") == 0 && bf::reborn::rush::keeps_deploy()) return;
  if (bf1943::SpawnMouseCommand(ctx.r3.u32 ? reinterpret_cast<const char*>(base + ctx.r3.u32) : nullptr,
                                ctx.r4.u32 ? reinterpret_cast<const char*>(base + ctx.r4.u32) : nullptr))
    return;
  __imp__sub_826B6628(ctx, base);
}

// The engine's startup cards (the ESRB notice and the island pictures, with the logo sound): sub_824364D8(sequence,
// target, f1 the frame time) adds the frame time to its clock at +8 and draws the card that clock is on, 2.0 s a
// card, 10.7 s before the menu movie starts (runs bootfiles1 to 5). Our launcher plays the same cards before Home, so
// in a hidden boot (behind our Getting ready page, and test runs) that clock runs 20 times as fast.
REXCVAR_DEFINE_BOOL(bf_fast_startup_cards, true, "BF1943",
                    "Behind our launcher the game's own startup cards pass quickly (ours were shown before Home)");
REX_EXTERN(__imp__sub_824364D8);
REX_HOOK_RAW(sub_824364D8) {
  if (REXCVAR_GET(bf_fast_startup_cards) && (bf1943::AutoTest() || bf1943::LauncherLetsGameSignIn()))
    ctx.f1.f64 *= 20.0;
  __imp__sub_824364D8(ctx, base);
}

// The HUD's score events, sub_8244DE18(f1 the points, r3 the HUD, r4 the label, r6 the event): each of the local
// player's, for our Stats & Awards (docs/MENUS-PLAN.md). Strings are (begin, end, capacity) words. BF_DEV_SCORELOG=1:
// each one logged.
namespace bf1943 {
namespace {
std::mutex g_score_mutex;
std::map<std::string, std::pair<int, double>> g_score_events;  // label -> (events, points) since the last take
}  // namespace
// For our menu (game_menu.cpp): the score events since the last call, by label (suicide, CQ_StringForFlagCapture...).
std::map<std::string, std::pair<int, double>> TakeScoreEvents() {
  std::lock_guard lock(g_score_mutex);
  std::map<std::string, std::pair<int, double>> out;
  out.swap(g_score_events);
  return out;
}
}  // namespace bf1943

REX_EXTERN(__imp__sub_8244DE18);
REX_EXTERN(sub_829B3750);  // the game's text table: the words for a key
REX_HOOK_RAW(sub_8244DE18) {
  std::string label;
  {  // the player's totals for Stats & Awards
    const uint32_t at = ctx.r4.u32;
    if (at >= 0x1000) {
      const uint32_t b = uint32_t(base[at]) << 24 | uint32_t(base[at + 1]) << 16 | uint32_t(base[at + 2]) << 8 | base[at + 3];
      const uint32_t e = uint32_t(base[at + 4]) << 24 | uint32_t(base[at + 5]) << 16 | uint32_t(base[at + 6]) << 8 | base[at + 7];
      if (b >= 0x1000 && e >= b && e - b <= 60)
        for (uint32_t i = b; i < e; ++i) label += char(base[i]);
    }
    if (!label.empty()) {
      std::lock_guard lock(bf1943::g_score_mutex);
      auto& v = bf1943::g_score_events[label];
      ++v.first, v.second += ctx.f1.f64;
    }
  }
#if defined(BF_DEV_TOOLS)
  static const bool log = std::getenv("BF_DEV_SCORELOG") != nullptr;
  if (log) {
    auto word = [&](uint32_t a) {
      return a < 0x1000 ? 0u : uint32_t(base[a]) << 24 | uint32_t(base[a + 1]) << 16 | uint32_t(base[a + 2]) << 8 | base[a + 3];
    };
    auto str = [&](uint32_t at) {  // a string object at `at`
      std::string out;
      const uint32_t b = word(at), e = word(at + 4);
      if (!b || e < b || e - b > 80) return out;
      for (uint32_t i = b; i < e; ++i) out += char(base[i]);
      return out;
    };
    const uint32_t ev = ctx.r6.u32 >= 0x1000 ? ctx.r6.u32 : 0;  // the event (r6: f1 is the first argument)
    REXLOG_INFO("BF score event: {:.0f} points, label \"{}\"; event {:08X}: {:02X} {:08X} \"{}\" \"{}\" \"{}\" {:02X} {:08X} {:08X}",
                ctx.f1.f64, str(ctx.r4.u32), ev, ev ? base[ev] : 0, ev ? word(ev + 4) : 0, ev ? str(ev + 8) : "",
                ev ? str(ev + 0x14) : "", ev ? str(ev + 0x20) : "", ev ? base[ev + 0x2C] : 0, ev ? word(ev + 0x30) : 0,
                ev ? word(ev + 0x34) : 0);
  }
#endif
  // Issue 140, D664: a flag capture's label (and its assist's) is the key of its words, "FLAG CAPTURE +30", but the
  // lookup tells capitals apart and the game's text table has its keys in capitals: the key itself was shown. The HUD is
  // given the words here instead, without their "+30": it writes the points behind every label itself.
  std::string words = bf::reborn::game_letters(base, bf::reborn::rush::award_words(label));  // ours: what was done at a station of Rush
  if (!words.empty() || label.rfind("CQ_", 0) == 0) {
    std::transform(label.begin(), label.end(), label.begin(), [](char c) { return c >= 'a' && c <= 'z' ? char(c - 32) : c; });
    // On the game's stack, under its caller's frame: the string object at +112, its letters at +128.
    const uint32_t caller = ctx.r1.u32, frame = (caller - 512) & ~15u, text = frame + 128;
    if (words.empty()) {
      std::memcpy(base + text, label.c_str(), label.size() + 1);
      PPCContext look = ctx;
      look.r1.u64 = frame;
      look.r3.u64 = text;
      look.r4.u64 = 0;
      sub_829B3750(look, base);  // the words for a key, or 0
      for (uint32_t at = look.r3.u32; at >= 0x1000 && words.size() < 300 && base[at]; ++at) words += char(base[at]);
    }
    size_t cut = words.size();
    while (cut && words[cut - 1] >= '0' && words[cut - 1] <= '9') --cut;
    if (cut && cut < words.size() && words[cut - 1] == '+') words.resize(words.find_last_not_of(" +", cut - 1) + 1);
    if (!words.empty()) {
      std::memcpy(base + text, words.c_str(), words.size() + 1);
      const uint32_t object[3] = {text, text + uint32_t(words.size()), text + uint32_t(words.size()) + 1};
      for (int i = 0; i < 12; ++i) base[frame + 112 + i] = uint8_t(object[i / 4] >> (24 - 8 * (i % 4)));
      ctx.r1.u64 = frame;
      ctx.r4.u64 = frame + 112;
      __imp__sub_8244DE18(ctx, base);
      ctx.r1.u64 = caller;
      return;
    }
  }
  __imp__sub_8244DE18(ctx, base);
}

REX_EXTERN(__imp__sub_8243BB70);
REX_HOOK_RAW(sub_8243BB70) {
  std::string name;
  for (uint32_t i = 0, p = ctx.r4.u32; p && i < 64 && base[p + i]; ++i) name += char(base[p + i]);
#if defined(BF_DEV_TOOLS)
  {  // BF_DEV_UICALL=<name>: that call's argument registers and the 64 bytes at each, every 5 s (the scoreboard's data)
    static const std::string want = [] {
      const char* v = std::getenv("BF_DEV_UICALL");
      return std::string(v ? v : "");
    }();
    static auto at = std::chrono::steady_clock::now();
    if (!want.empty() && name == want && std::chrono::steady_clock::now() - at > std::chrono::seconds(5)) {
      at = std::chrono::steady_clock::now();
      auto dump = [&](uint32_t a) {
        std::string out;
        if (a < 0x1000 || a >= 0xF0000000u) return out;
        for (uint32_t i = 0; i < 64; ++i) out += fmt::format("{:02X}", base[a + i]) + (i % 4 == 3 ? " " : "");
        return out;
      };
      REXLOG_INFO("BF dev UI call {}: r5 {:08X} [{}] r6 {:08X} [{}] r7 {:08X}", name, ctx.r5.u32, dump(ctx.r5.u32),
                  ctx.r6.u32, dump(ctx.r6.u32), ctx.r7.u32);
    }
  }
#endif
  if (bf1943::TraceOn()) {
    // The frequent ones (load progress, the match's objects, the analog sticks) are left out, so the menu's own
    // events (screens opening and closing) stay in the log.
    static const std::set<std::string> noisy = {"loadTimeUpdate", "uMPObj", "autoJoinUpdate", "couch", "leftAnalog",
                                               "rightAnalog", "uS", "vBarAmt", "cqTickets"};
    static std::atomic<int> calls{0};
    if (!noisy.count(name) && calls.fetch_add(1) < 2000)
      REXLOG_INFO("BF UI call {} (lr {:08X})", name, static_cast<uint32_t>(ctx.lr));
  }
#if defined(BF_DEV_TOOLS)
  // BF_UI_RATES=1 (investigation): each second, how often the game called each of its UI's functions.
  static const bool rates = [] {
    const char* v = std::getenv("BF_UI_RATES");
    return v && *v == '1';
  }();
  if (rates) {
    static std::mutex m;
    static std::map<std::string, int> counts;
    static auto since = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(m);
    ++counts[name];
    if (std::chrono::steady_clock::now() - since > std::chrono::seconds(1)) {
      std::string text;
      for (const auto& [n, c] : counts) text += " " + n + "=" + std::to_string(c);
      REXLOG_INFO("BF UI rates:{}", text);
      counts.clear();
      since = std::chrono::steady_clock::now();
    }
  }
#endif
  // BF's own menu screens (its pause, Help & Options and the screens under them) call "couch" about once a second
  // while one is up, and never in play (run pausehelp6): the pause menu's sign that BF's own pause is open.
  if (name == "couch") bf1943::NoteGameMenuSignal();
  {
    std::lock_guard<std::mutex> lock(bf1943::g.mutex);
    if (name == "settingsLoaded") bf1943::g.seen_settings = true;
    if (name == "presenceConnected") bf1943::g.seen_presence = true, bf1943::g.online_at = bf1943::Clock::now();
    if (name == "queryBegin") bf1943::StrayBegins(false), bf1943::g.seen_query = true;
    if (name == "onStartLoading") bf1943::StrayBegins(true);  // ours
    if (name == "gameIsReady" && bf1943::g.stray && !bf1943::g.stray_leaves) {
      bf1943::g.stray_leaves = true, bf1943::g.stray_next = {};
    }
    if (name == "onStartLoading") {
      bf1943::g.seen_loading = true, bf1943::diagnostics::NoteRoundOver(false);
      // D640: a join's load (BF sends none on a server's own change of map): what the last server's weather left on
      // the ground (its wetness, its lying snow) is not carried into this one.
      native_x_renderer::ClearGroundWeather("another server's map is loading");
    }
    // Between two rounds (weather_audio.cpp): the round's end (the game's WinningTeamIsSet, the end of round screen's
    // winner) and, in a match, the next level's load (playerRoleReady, as on a join's load: runs endnames10, sb_round3,
    // m0472b, the last a change of map with no round's end).
    if (bf1943::g.stage == bf1943::Stage::kInGame && bf1943::g.seen_ready) {
      if (name == "WinningTeamIsSet")
        bf1943::WeatherRoundOver(), bf1943::SkinMatchRoundOver(), bf1943::SpawnMouseRoundOver(),
            bf1943::diagnostics::NoteRoundOver(true);
      // Ours: 2 s, it was 10. In 550 logs a second call of the same level came within 0.3 s, a new level's never before 3 s. A server that
      // changed its map right after a join showed the game's own screen, and at 5 s the change was not noticed at all.
      if (name == "playerRoleReady" && std::chrono::steady_clock::now() - bf1943::g.ready_at > std::chrono::seconds(2))
        bf1943::WeatherLevelLoading(), bf1943::SkinMatchNewLevel(), bf1943::diagnostics::NoteRoundOver(false),
            bf1943::NoteLevelIn(false), bf1943::g_next_level_since.store(bf1943::Clock::now().time_since_epoch().count());
    }
    if (name == "gameIsReady" && bf1943::g.seen_loading && !bf1943::g.stray) {
      const auto now = std::chrono::steady_clock::now();
      bf1943::NoteLevelIn(true), bf1943::g_next_level_since.store(0);
      bf1943::g_names_team = 0;  // the level's HUD made its team names again (TeamNamesTick)
      if (!bf1943::g.seen_ready) {
        bf1943::g.seen_ready = true, bf1943::g.ready_at = now;
        ++bf1943::g_level_loads;
        // The game's own Loading complete (its time from the loading screen is a level load's length; the driver's
        // spawn follows later, after the loading screen's last update).
        REXLOG_INFO("BF menu driver: Loading complete (the game's gameIsReady)");
      } else if (bf1943::g.stage == bf1943::Stage::kInGame && now - bf1943::g.ready_at > std::chrono::seconds(2)) {
        // A second Loading complete in the same match: the server changed the level (its map rotation). BF sends no
        // onStartLoading then, only playerRoleReady and, once the new level is in, gameIsReady (run rottrace1).
        // Modern mode scans the new level's values (its last scan's addresses were the old level's), and test runs
        // press through Loading complete again (without, BF's autokick drops them 20 s later: runs rotperf1,
        // rotplay1).
        bf1943::g.ready_at = now;
        ++bf1943::g_level_loads;
        bf1943::g.spawning = false;
        bf1943::g.entered = false;
        bf1943::NoteLevelChange();
        bf1943::WeatherLevelIn();
        REXLOG_INFO("BF menu driver: the server changed the level");
      }
    }
    if (name == "loadTimeUpdate") {
      bf1943::g.last_load_update = std::chrono::steady_clock::now();
      if (bf1943::g.seen_loading && !bf1943::g.load_screen) {
        bf1943::g.load_screen = true;  // our joining page may give way now: the game's own menu is gone (runs launchaudio)
        REXLOG_INFO("BF menu driver: the level's loading screen is up");
      }
    }
    bf1943::g.ui = ctx.r3.u32;
  }
  __imp__sub_8243BB70(ctx, base);
}

namespace bf1943 {
namespace {

// Our ActionScript calls (_root.hideContent), made on the game's thread from its pad read. sub_8243BB70 always
// calls _root.gameEvent(name), an event for the menu's listeners; we build the same message with our own function
// path instead: sub_82434578 takes a message from the pool, sub_821D51C8 sets its function path (+0x0C), +0x04 is
// the UI's movie (ui + 0x41A78), and sub_8242F710 queues it (ui + 0x41A6C) for the menu, no arguments.
void FlashCalls(PPCContext& ctx, uint8_t* base) {
  std::string path;
  uint32_t ui;
  {
    std::lock_guard<std::mutex> lock(g.mutex);
    if (g.flash_calls.empty() || !g.ui) return;
    path = g.flash_calls.front();
    g.flash_calls.pop_front();
    ui = g.ui;
  }
  path = bf::reborn::game_letters(base, path);  // ours: É was an empty box in a prompt of ours, and Japanese was nonsense
  static uint32_t scratch = 0;  // 64 bytes of text, then the message pointer for the queue call
  if (!scratch) scratch = REX_KERNEL_MEMORY()->SystemHeapAlloc(128);
  std::memset(base + scratch, 0, 128);
  std::memcpy(base + scratch, path.c_str(), std::min<size_t>(path.size(), 63));
  PPCContext call = ctx;
  if (path.rfind("probe:", 0) == 0) {
    // Dev: does a path resolve in BF's Flash player? As sub_82986450 does: an APT string (sub_82958C20), the root
    // scope (sub_82986340(0)), the lookup (sub_8297DD10(stack 0x82D13BB8, scope, 0, &string, 1, 1, 0)), with the
    // player made current like the API wrappers do (0x82D135E8, 0x82D135EC).
    const std::string target = path.substr(6);
    std::memset(base + scratch, 0, 128);
    std::memcpy(base + scratch + 16, target.c_str(), std::min<size_t>(target.size(), 100));
    auto load = [&](uint32_t a) { return uint32_t(base[a]) << 24 | base[a + 1] << 16 | base[a + 2] << 8 | base[a + 3]; };
    auto store = [&](uint32_t a, uint32_t v) { for (int i = 0; i < 4; ++i) base[a + i] = uint8_t(v >> (24 - 8 * i)); };
    const uint32_t holder = load(ui + 0x14);
    if (!holder) return;
    const uint32_t player = load(holder + 4), was_e8 = load(0x82D135E8), was_ec = load(0x82D135EC);
    store(0x82D135E8, player);
    store(0x82D135EC, player);
    call.r3.u64 = scratch;  // the APT string
    call.r4.u64 = scratch + 16;
    sub_82958C20(call, base);
    call = ctx;
    call.r3.u64 = 0;
    sub_82986340(call, base);
    const uint32_t scope = call.r3.u32;
    call = ctx;
    call.r3.u64 = 0x82D13BB8;
    call.r4.u64 = scope;
    call.r5.u64 = 0;
    call.r6.u64 = scratch;
    call.r7.u64 = 1;
    call.r8.u64 = 1;
    call.r9.u64 = 0;
    sub_8297DD10(call, base);
    const uint32_t found = call.r3.u32;
    REXLOG_INFO("BF menu driver: probe {} -> {:08X} [{:08X} {:08X} {:08X}]", target, found, found ? load(found) : 0,
                found ? load(found + 4) : 0, found ? load(found + 8) : 0);
    call = ctx;
    call.r3.u64 = load(scratch);
    sub_8295C470(call, base);
    store(0x82D135E8, was_e8);
    store(0x82D135EC, was_ec);
    return;
  }
  if (path.rfind("reverse:", 0) == 0) {
    // An array of the menu's reversed in place ("reverse:<path>"): its own reverse(), the array the scope
    // (TeamNamesTick: the scoreboard's two team names). The lookup as for "method:".
    const std::string object = path.substr(8);
    auto load = [&](uint32_t a) { return uint32_t(base[a]) << 24 | base[a + 1] << 16 | base[a + 2] << 8 | base[a + 3]; };
    auto store = [&](uint32_t a, uint32_t v) { for (int i = 0; i < 4; ++i) base[a + i] = uint8_t(v >> (24 - 8 * i)); };
    const uint32_t holder = load(ui + 0x14);
    if (!holder) return;
    std::memset(base + scratch, 0, 128);
    std::memcpy(base + scratch + 16, object.c_str(), std::min<size_t>(object.size(), 60));
    std::memcpy(base + scratch + 80, "reverse", 7);
    const uint32_t player = load(holder + 4), was_e8 = load(0x82D135E8), was_ec = load(0x82D135EC);
    store(0x82D135E8, player);
    store(0x82D135EC, player);
    call.r3.u64 = scratch;
    call.r4.u64 = scratch + 16;
    sub_82958C20(call, base);
    call = ctx;
    call.r3.u64 = 0;
    sub_82986340(call, base);
    const uint32_t root = call.r3.u32;
    call = ctx;
    call.r3.u64 = 0x82D13BB8;
    call.r4.u64 = root;
    call.r5.u64 = 0;
    call.r6.u64 = scratch;
    call.r7.u64 = 1;
    call.r8.u64 = 1;
    call.r9.u64 = 0;
    sub_8297DD10(call, base);
    const uint32_t found = call.r3.u32;
    call = ctx;
    call.r3.u64 = load(scratch);
    sub_8295C470(call, base);
    // Only an array (the class of _root.factionSIDs and its two, run sb_names1).
    const bool ok = root >= 0x10000 && found >= 0x10000 && found < 0xF0000000 && load(found) == 0x820BEBACu;
    if (ok) {
      call = ctx;
      call.r3.u64 = scratch + 80;
      call.r4.u64 = 0;
      call.r5.u64 = found;
      call.r6.u64 = 0;
      call.r7.u64 = 0;
      sub_82986450(call, base);
    }
    REXLOG_INFO("BF scoreboard: {} reversed ({:08X}, class {:08X}): {}", object, found,
                found >= 0x10000 && found < 0xF0000000 ? load(found) : 0, ok ? "done" : "not found");
    store(0x82D135E8, was_e8);
    store(0x82D135EC, was_ec);
    return;
  }
  if (path.rfind("method:", 0) == 0) {
    // A method of one of the menu's objects, run on that object ("method:<object path>|<function>", no arguments).
    // The queued call below runs a function with `this` the movie's root (sub_82986450 hands its scope to the call as
    // `this`, and the queue gives it none), which is right for a function that only uses names in scope and wrong for
    // one compiled to use `this`: the deploy screen's onSpawnDown played its sound and changed nothing (13 Nov 05:00).
    // So here the object is looked up first (as the probe above does) and given as the scope: sub_82986450(function
    // name, no result, the object, 0 arguments).
    const std::string body = path.substr(7);
    const size_t bar = body.find('|');
    if (bar == std::string::npos) return;
    const std::string object = body.substr(0, bar), function = body.substr(bar + 1);
    auto load = [&](uint32_t a) { return uint32_t(base[a]) << 24 | base[a + 1] << 16 | base[a + 2] << 8 | base[a + 3]; };
    auto store = [&](uint32_t a, uint32_t v) { for (int i = 0; i < 4; ++i) base[a + i] = uint8_t(v >> (24 - 8 * i)); };
    const uint32_t holder = load(ui + 0x14);
    if (!holder) return;
    std::memset(base + scratch, 0, 128);
    std::memcpy(base + scratch + 16, object.c_str(), std::min<size_t>(object.size(), 60));
    std::memcpy(base + scratch + 80, function.c_str(), std::min<size_t>(function.size(), 40));
    const uint32_t player = load(holder + 4), was_e8 = load(0x82D135E8), was_ec = load(0x82D135EC);
    store(0x82D135E8, player);
    store(0x82D135EC, player);
    call.r3.u64 = scratch;  // the APT string of the object's path
    call.r4.u64 = scratch + 16;
    sub_82958C20(call, base);
    call = ctx;
    call.r3.u64 = 0;
    sub_82986340(call, base);
    const uint32_t root = call.r3.u32;
    call = ctx;
    call.r3.u64 = 0x82D13BB8;
    call.r4.u64 = root;
    call.r5.u64 = 0;
    call.r6.u64 = scratch;
    call.r7.u64 = 1;
    call.r8.u64 = 1;
    call.r9.u64 = 0;
    sub_8297DD10(call, base);
    const uint32_t found = call.r3.u32;
    call = ctx;
    call.r3.u64 = load(scratch);
    sub_8295C470(call, base);
    // Only a movie clip is taken as a scope: an object of the root's own class, or of the class the deploy screen's
    // clips have (0x820BEDB0: the probe of _root.contentMC.loader1.spawnmap, 13 Nov).
    const bool ok = root >= 0x10000 && found >= 0x10000 && found < 0xF0000000 &&
                    (load(found) == load(root) || load(found) == 0x820BEDB0u);
    if (ok) {
      call = ctx;
      call.r3.u64 = scratch + 80;  // the function's name
      call.r4.u64 = 0;
      call.r5.u64 = found;
      call.r6.u64 = 0;
      call.r7.u64 = 0;
      sub_82986450(call, base);
    }
    static int logged = 0;
    if (!ok || logged < 4) {
      ++logged;
      REXLOG_INFO("BF menu driver: method {} on {} ({:08X}, class {:08X}; the root {:08X}, class {:08X}): {}", function,
                  object, found, found >= 0x10000 && found < 0xF0000000 ? load(found) : 0, root,
                  root >= 0x10000 ? load(root) : 0, ok ? "called" : "not called, not a clip of the root's kind");
    }
    store(0x82D135E8, was_e8);
    store(0x82D135EC, was_ec);
    return;
  }
  if (path.rfind("call:", 0) == 0) {
    // A method of one of the movie's clips with arguments ("call:<clip path>|<function>|<arg>|..."), run on that clip
    // as "method:" does. Each argument is made a script value, held for the call, which sub_82986450(name, no result,
    // the clip, count, the array) pushes (last first; a value's retain is at its vtable +0, its release at +4): a
    // whole number a number value (sub_8295B1A0, as SetClipMembers makes them), anything else a text value as the
    // interpreter makes one (sub_8295CA08 on 16 bytes of its heap, sub_82958700(*0x82D13940): type 1, the string data
    // at +8). (A bare APT string, sub_82958C20's, is string data with no vtable: pushing one crashed the game, run
    // ctfprompt1.) Capture the Flag's take prompt shows the HUD's own interaction prompt with it
    // (_root.interactives).
    std::vector<std::string> parts;
    for (size_t at = 5; at <= path.size();) {
      size_t bar = path.find('|', at);
      if (bar == std::string::npos) bar = path.size();
      parts.push_back(path.substr(at, bar - at));
      at = bar + 1;
    }
    if (parts.size() < 2 || parts.size() > 6) return;
    static uint32_t big = 0;  // the clip's and function's names, the arguments' texts and their values
    if (!big) big = REX_KERNEL_MEMORY()->SystemHeapAlloc(1024);
    if (!big) return;
    auto load = [&](uint32_t a) { return uint32_t(base[a]) << 24 | base[a + 1] << 16 | base[a + 2] << 8 | base[a + 3]; };
    auto store = [&](uint32_t a, uint32_t v) { for (int i = 0; i < 4; ++i) base[a + i] = uint8_t(v >> (24 - 8 * i)); };
    const uint32_t holder = load(ui + 0x14);
    if (!holder) return;
    std::memset(base + big, 0, 1024);
    std::memcpy(base + big + 64, parts[0].c_str(), std::min<size_t>(parts[0].size(), 95));
    std::memcpy(base + big + 160, parts[1].c_str(), std::min<size_t>(parts[1].size(), 63));
    const uint32_t player = load(holder + 4), was_e8 = load(0x82D135E8), was_ec = load(0x82D135EC);
    store(0x82D135E8, player);
    store(0x82D135EC, player);
    call.r3.u64 = big;  // the clip's path as an APT string
    call.r4.u64 = big + 64;
    sub_82958C20(call, base);
    call = ctx;
    call.r3.u64 = 0;
    sub_82986340(call, base);
    const uint32_t root = call.r3.u32;
    call = ctx;
    call.r3.u64 = 0x82D13BB8;
    call.r4.u64 = root;
    call.r5.u64 = 0;
    call.r6.u64 = big;
    call.r7.u64 = 1;
    call.r8.u64 = 1;
    call.r9.u64 = 0;
    sub_8297DD10(call, base);
    const uint32_t found = call.r3.u32;
    call = ctx;
    call.r3.u64 = load(big);
    sub_8295C470(call, base);
    const bool ok = root >= 0x10000 && found >= 0x10000 && found < 0xF0000000 && load(found) == load(root);
    const int argc = int(parts.size()) - 2;
    if (ok) {
      // The values at big + 32 + 4i, each held (its vtable's retain) until the call is done.
      auto reference = [&](uint32_t value, uint32_t slot) {
        if (value < 0x10000 || value >= 0xF0000000) return false;
        auto* function = REX_KERNEL_STATE()->function_dispatcher()->GetFunction(load(load(value) + slot));
        if (!function) return false;
        call = ctx;
        call.r3.u64 = value;
        (*function)(call, base);
        return true;
      };
      bool held = true;
      for (int i = 0; i < argc; ++i) {
        const std::string& a = parts[2 + i];
        const bool number = !a.empty() && a.size() < 10 && a.find_first_not_of("-0123456789") == std::string::npos;
        call = ctx;
        if (number) {
          call.r3.u64 = uint32_t(std::atoi(a.c_str()));
          sub_8295B1A0(call, base);
        } else {
          std::memcpy(base + big + 224 + 128 * i, a.c_str(), std::min<size_t>(a.size(), 127));  // (zeroed above)
          call.r3.u64 = load(0x82D13940);
          call.r4.u64 = 16;
          sub_82958700(call, base);
          const uint32_t object = call.r3.u32;
          if (object) {
            call = ctx;
            call.r3.u64 = object;
            call.r4.u64 = big + 224 + 128 * i;
            sub_8295CA08(call, base);
          }
        }
        store(big + 32 + 4 * i, call.r3.u32);
        held = reference(call.r3.u32, 0) && held;
      }
      if (held) {
        call = ctx;
        call.r3.u64 = big + 160;  // the function's name
        call.r4.u64 = 0;
        call.r5.u64 = found;
        call.r6.u64 = uint64_t(argc);
        call.r7.u64 = argc ? big + 32 : 0;
        sub_82986450(call, base);
      }
      for (int i = 0; i < argc; ++i) reference(load(big + 32 + 4 * i), 4);
    }
    static int logged = 0;
    if (!ok || logged < 8) {
      ++logged;
      REXLOG_INFO("BF menu driver: call {} on {} with {} argument(s): {}", parts[1], parts[0], argc,
                  ok ? "called" : "not called, not a clip of the root's kind");
    }
    store(0x82D135E8, was_e8);
    store(0x82D135EC, was_ec);
    return;
  }
  if (path.rfind("cmd:", 0) == 0) {
    // A command as the game's own menu sends it ("cmd:<name>|<args>"): sub_826B6628(name, args), on the game's thread.
    const std::string body = path.substr(4);
    const size_t bar = body.find('|');
    const std::string name = body.substr(0, bar), args = bar == std::string::npos ? "" : body.substr(bar + 1);
    std::memset(base + scratch, 0, 128);
    std::memcpy(base + scratch, name.c_str(), std::min<size_t>(name.size(), 47));
    std::memcpy(base + scratch + 48, args.c_str(), std::min<size_t>(args.size(), 79));
    call.r3.u64 = scratch;
    call.r4.u64 = scratch + 48;
    sub_826B6628(call, base);
    REXLOG_INFO("BF game command {} ({}) sent", name, args);
    return;
  }
  if (path.rfind("unload:", 0) == 0) {
    // loadMovie("", target) on BF's Flash player (sub_82954348(player, url, target), as the UI's shutdown does with
    // _level0): empties that clip. The player is *(ui + 0x14) + 4.
    const std::string target = path.substr(7);
    std::memset(base + scratch, 0, 128);
    std::memcpy(base + scratch + 8, target.c_str(), std::min<size_t>(target.size(), 100));
    const uint32_t holder = uint32_t(base[ui + 0x14]) << 24 | base[ui + 0x15] << 16 | base[ui + 0x16] << 8 | base[ui + 0x17];
    if (!holder) return;
    const uint32_t player = uint32_t(base[holder + 4]) << 24 | base[holder + 5] << 16 | base[holder + 6] << 8 | base[holder + 7];
    call.r3.u64 = player;
    call.r4.u64 = scratch;      // ""
    call.r5.u64 = scratch + 8;  // target
    sub_82954348(call, base);
    REXLOG_INFO("BF menu driver: emptied {} in the Flash menu", target);
    return;
  }
  call.r3.u64 = ui;  // the pool is the UI's own
  sub_82434578(call, base);
  const uint32_t msg = call.r3.u32;
  if (!msg) {
    REXLOG_WARN("BF menu driver: no call message for {}", path);
    return;
  }
  call = ctx;
  call.r3.u64 = msg + 0x0C;
  call.r4.u64 = scratch;
  sub_821D51C8(call, base);
  std::memcpy(base + msg + 4, base + ui + 0x41A78, 4);
  call = ctx;  // the call's text (+0x18), resolved as sub_8243BB70 does; only a resolved message is run
  call.r3.u64 = msg + 0x18;
  call.r4.u64 = scratch;
  sub_821D51C8(call, base);
  call = ctx;
  call.r3.u64 = ui;
  call.r4.u64 = msg + 0x18;
  call.r5.u64 = scratch + 72;  // flag byte
  call.r6.u64 = scratch + 76;  // target word
  sub_824253A0(call, base);
  if (call.r3.u8 != 0) {
    base[msg + 2] = base[scratch + 72];
    base[msg + 1] = 1;
    std::memcpy(base + msg + 8, base + scratch + 76, 4);
  }  // else: not one of the names the menu treats specially, nothing to mark
  for (int i = 0; i < 4; ++i) base[scratch + 64 + i] = uint8_t(msg >> (24 - 8 * i));
  call = ctx;
  call.r3.u64 = ui + 0x41A6C;
  call.r4.u64 = scratch + 64;
  sub_8242F710(call, base);
  REXLOG_INFO("BF menu driver: called {} in the Flash menu", path);
}

}  // namespace
}  // namespace bf1943

// XamInputGetState(user, flags, state): our presses on player 1's pad; while our menu is open the game gets an
// empty pad and our menu gets the real one. X_INPUT_STATE (big endian): u32 packet number, u16 buttons, u8 left
// trigger, u8 right trigger, four i16 sticks.
namespace bf1943 {
#if defined(BF_DEV_TOOLS)
void DevTypesTick(const uint8_t* base);  // dev_types.cpp: BF_DEV_TYPES
#endif
void ModernModeTick(uint8_t* base);  // modern_mode.cpp
uint16_t PulsedButtons();             // input_settings.cpp: our presses on the player's pad
bool TakeEscapePress();               // game_menu.cpp: the keyboard's Esc with our menu closed
void WheelNotch(int direction);                    // look.cpp: a notch of the mouse wheel
void PressEscapeForTest();            // game_menu.cpp: the keyboard's Esc, for the match script
#if defined(BF_DEV_TOOLS) && defined(_WIN32)
void TriggerRenderDocCapture();       // dev_renderdoc.cpp: the match script's "rdoc"
#endif
}  // namespace bf1943
#if defined(BF_DEV_TOOLS)
namespace native_x_renderer {
extern std::atomic<bool> g_frame_dump_now;  // device.cpp: NXR_FRAME_DUMP=<dir>,rain,<frames> starts when set
}  // namespace native_x_renderer
namespace {
// The tests' keys (the scripts' "key=<name>" words): the keys held now against those held before.
void ScriptKeys(std::set<std::string>& down, const std::set<std::string>& now) {
  if (now == down) return;
  for (const std::string& k : down)
    if (!now.count(k)) rex::input::mnk::SetTestKey(uint16_t(rex::ui::ParseVirtualKey(k)), false);
  for (const std::string& k : now)
    if (!down.count(k)) {
      const auto key = rex::ui::ParseVirtualKey(k);
      // The names are the SDK's, exactly ("E", "Space", "LShift"): "e" names no key and pressed nothing, silently
      // (29 Nov 2026, the 0.4.8.5 sweep's keyboard runs).
      if (uint16_t(key) == 0) REXLOG_WARN("BF script: \"{}\" is not a key name (the SDK's names: E, Space, LShift...)", k);
      rex::input::mnk::SetTestKey(uint16_t(key), true);
      REXLOG_INFO("BF script: key {} down", k);
    }
  down = now;
}
}  // namespace
#endif
extern "C" REX_FUNC(__imp__XamInputGetState) {
#if defined(BF_DEV_TOOLS)
  bf1943::DevTypesTick(base);
  {  // BF_DEV_PEEK=<addr>[,<addr>...]: the words at those guest addresses, at 20 s and 60 s after the first pad read;
     // <addr>><offset>>... follows pointers (the word read, plus the offset, read again: 82CAE5BC>14>0>28).
    static const std::vector<std::vector<uint32_t>> peek = [] {
      std::vector<std::vector<uint32_t>> out;
      for (const char* c = std::getenv("BF_DEV_PEEK"); c && *c;) {
        std::vector<uint32_t> chain;
        const char* end = std::strchr(c, ',');
        const std::string item(c, end ? end : c + std::strlen(c));
        for (size_t pos = 0; pos <= item.size();) {
          const size_t gt = std::min(item.find('>', pos), item.size());
          chain.push_back(uint32_t(std::strtoul(item.substr(pos, gt - pos).c_str(), nullptr, 16)));
          pos = gt + 1;
        }
        out.push_back(chain);
        c = end ? end + 1 : nullptr;
      }
      return out;
    }();
    static const auto first = std::chrono::steady_clock::now();
    static int done = 0;
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - first).count();
    // BF_DEV_COMMANDS=<s>:<name>[|<args>],...: game commands sent that many seconds after the first pad read.
    static std::vector<std::pair<double, std::string>> commands = [] {
      std::vector<std::pair<double, std::string>> out;
      for (const char* c = std::getenv("BF_DEV_COMMANDS"); c && *c;) {
        const char* end = std::strchr(c, ',');
        const std::string item(c, end ? end : c + std::strlen(c));
        const size_t colon = item.find(':');
        if (colon != std::string::npos) out.push_back({std::atof(item.substr(0, colon).c_str()), item.substr(colon + 1)});
        c = end ? end + 1 : nullptr;
      }
      return out;
    }();
    for (auto it = commands.begin(); it != commands.end();) {
      if (t < it->first) {
        ++it;
        continue;
      }
      if (it->second.rfind("flash:", 0) == 0) {  // an ActionScript function of the menu's ("flash:_root.enterMainMenu")
        bf1943::FlashCall(it->second.substr(6));
      } else {
        const size_t bar = it->second.find('|');
        bf1943::GameCommand(it->second.substr(0, bar), bar == std::string::npos ? "" : it->second.substr(bar + 1));
      }
      it = commands.erase(it);
    }
    if (!peek.empty() && done < 2 && t > (done ? 60.0 : 20.0)) {
      ++done;
      std::string line;
      auto word = [&](uint32_t a) {
        return a < 0x1000 ? 0u : uint32_t(base[a]) << 24 | uint32_t(base[a + 1]) << 16 | uint32_t(base[a + 2]) << 8 | base[a + 3];
      };
      for (const auto& chain : peek) {
        uint32_t v = word(chain[0]);
        line += fmt::format(" {:08X}={:08X}", chain[0], v);
        for (size_t i = 1; i < chain.size() && v; ++i) {
          v = word(v + chain[i]);
          line += fmt::format(">+{:X}={:08X}", chain[i], v);
        }
      }
      REXLOG_INFO("BF dev peek ({:.0f} s):{}", t, line);
    }
  }
#endif
  bf1943::ModernModeTick(base);
  static PPCFunc* original = bf1943::RuntimeExport("__imp__XamInputGetState");
  // The driver runs with our menu, and not under the dev pad's scripts (they walk the menus themselves).
  static const bool driver = [] {
    const char* pad = std::getenv("BF_DEV_PAD");
    return bf1943::GameMenuEnabled() && !(pad && *pad);
  }();
  const uint32_t user = ctx.r3.u32, state = ctx.r5.u32;
  if (bf1943::TraceOn()) {  // each caller once: which user index and flags BF reads with
    static std::mutex mutex;
    static std::set<uint64_t> seen;
    const uint64_t key = uint64_t(user) << 48 ^ uint64_t(ctx.r4.u32) << 32 ^ ctx.lr;
    std::lock_guard<std::mutex> lock(mutex);
    if (seen.insert(key).second)
      REXLOG_INFO("BF pad read: user {:X} flags {:X} (lr {:08X})", user, ctx.r4.u32, uint32_t(ctx.lr));
  }
  if (original) original(ctx, base);
  // Our calls into the game's menu (Flash calls, game commands) run on every player 1 read, with or without our menu.
  if (user == 0 && state) bf1943::TeamNamesTick(), bf1943::FlashCalls(ctx, base);
#if defined(BF_DEV_TOOLS)
  // (Before the driver's return: the dev pad's runs have no driver.) BF_DEV_WORLD_HOST=<address:port> (tests, 28 Nov 2026: the clouds on Night Ops): a match joined through the game's own
  // menus (the dev pad's Quick Match, no launcher) never reaches the menu's JoinReserved, so its world (clock, clouds,
  // storm) never came from the host. Once the soldier is in the level, the world is asked of that host as a join would.
  if (static bool world_host_done = false; !world_host_done && (bf1943::LocalSeated(base) || bf1943::LocalOnFoot())) {  // the soldier is in
    world_host_done = true;
    if (const char* h = std::getenv("BF_DEV_WORLD_HOST"); h && *h) {
      // The menu's join said whether it is a Reborn (official) server (world_sync.h JoinedReborn): kept. A join by the
      // dev pad's own Quick Match never passed the menu: its server stands for an official one.
      const bool menu_joined = !bf1943::world::JoinedHost().empty(), reborn = bf1943::world::JoinedReborn();
      bf1943::world::NoteJoined(h);
      bf1943::comms::NoteJoined(h);  // and its voice and chat relay (Community Night 1's song comes on it)
      bf1943::world::SetJoinedReborn(menu_joined ? reborn : true);
      REXLOG_INFO("BF dev world host: the world asked of {}, its chat relay joined", h);
    }
  }
#endif
#if defined(BF_DEV_TOOLS)
  // BF_DEV_CVAR_SETS=<file>,<seconds> (renderer-stability tests, 16 Dec 2026: a player's graphics change in the middle
  // of a match): with the soldier in the level, every that many seconds the file's next line, "name=value;name=value"
  // (a preset's settings, say), is set as the renderer's settings, round again after the last. The menu's own
  // BF_DEV_CVAR_AT needs the launcher, which the dev pad's test runs leave off.
  if (user == 0 && state) {
    struct CvarSets {
      std::vector<std::vector<std::pair<std::string, std::string>>> lines;
      double every = 0;
    };
    static const CvarSets sets = [] {
      CvarSets s;
      const char* v = std::getenv("BF_DEV_CVAR_SETS");
      const std::string arg = v ? v : "";
      const size_t comma = arg.rfind(',');
      if (comma == std::string::npos) return s;
      s.every = std::atof(arg.c_str() + comma + 1);
      if (FILE* f = std::fopen(arg.substr(0, comma).c_str(), "rb")) {
        char buf[4096];
        while (std::fgets(buf, sizeof(buf), f)) {
          std::string line = buf;
          while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
          std::vector<std::pair<std::string, std::string>> one;
          size_t start = 0;
          while (start < line.size()) {
            size_t end = line.find(';', start);
            if (end == std::string::npos) end = line.size();
            const std::string kv = line.substr(start, end - start);
            if (const size_t eq = kv.find('='); eq != std::string::npos) one.push_back({kv.substr(0, eq), kv.substr(eq + 1)});
            start = end + 1;
          }
          if (!one.empty()) s.lines.push_back(std::move(one));
        }
        std::fclose(f);
      }
      REXLOG_INFO("BF dev cvar sets: {} lines, one every {:.0f} s in the level", s.lines.size(), s.every);
      return s;
    }();
    if (!sets.lines.empty() && sets.every > 0 && (bf1943::LocalOnFoot() || bf1943::LocalSeated(base))) {
      static auto next_at = std::chrono::steady_clock::time_point{};
      static size_t next = 0;
      const auto now = std::chrono::steady_clock::now();
      if (next_at == std::chrono::steady_clock::time_point{}) next_at = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(sets.every));
      if (now >= next_at) {
        next_at = now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(sets.every));
        const auto& one = sets.lines[next % sets.lines.size()];
        for (const auto& [name, value] : one) rex::cvar::SetFlagByName(name, value);
        REXLOG_INFO("BF dev cvar sets: line {} set ({} settings, {}={} first)", next % sets.lines.size() + 1, one.size(),
                    one.front().first, one.front().second);
        ++next;
      }
    }
  }
  // BF_DEV_POS_TRACE=<file> (tests, issue 81: rubber banding at a real ping): each pad read, the time and the local
  // camera's position (look.cpp) as a line of the file, for the jumps back a server's corrections make.
  if (user == 0 && state) {
    static FILE* trace = [] {
      const char* f = std::getenv("BF_DEV_POS_TRACE");
      return f && *f ? std::fopen(f, "w") : nullptr;
    }();
    if (trace) {
      static const auto t0 = std::chrono::steady_clock::now();
      std::fprintf(trace, "%.4f %.3f %.3f %.3f\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(),
                   bf1943::g_dev_camera[0].load(), bf1943::g_dev_camera[1].load(), bf1943::g_dev_camera[2].load());
      static int lines = 0;
      if (++lines % 300 == 0) std::fflush(trace);
    }
  }
#endif
  if (!driver || user != 0 || !state) return;
  const bool connected = ctx.r3.u32 == 0;
  static int was_connected = -1;
  if (int(connected) != was_connected) {
    was_connected = connected;
    REXLOG_INFO("BF menu driver: real pad {}", connected ? "connected" : "not connected");
  }
  uint8_t* p = base + state;
  static uint16_t last_real = 0;
#if defined(BF_DEV_TOOLS)
  // BF_REAL_PAD=<s>:<button>[/<hold s>],... (tests): buttons on the real pad's state, from the process start, as if
  // pressed on the controller (a, b, x, y, start, back, up, down), before anything of ours reads it. BF_REAL_PAD_FROM=seated: from the
  // moment the soldier first sits in a vehicle instead (BF_SEEK_VEHICLE gets it there), and from then on each time it
  // gets in or out of one is logged.
  if (connected) {
    struct Item {
      double at, hold;
      uint16_t button;
    };
    static const std::vector<Item> real_script = [] {
      std::vector<Item> out;
      const char* v = std::getenv("BF_REAL_PAD");
      for (const char* c = v ? v : ""; *c;) {
        Item it{std::atof(c), 0.15, 0};
        while (*c && *c != ':') ++c;
        if (*c) ++c;
        it.button = !std::strncmp(c, "start", 5) ? 0x0010
                    : !std::strncmp(c, "up", 2)   ? 0x0001
                    : !std::strncmp(c, "down", 4) ? 0x0002
                    : !std::strncmp(c, "back", 4) ? 0x0020  // held: the game's scoreboard in a match
                    : *c == 'b'                   ? 0x2000
                    : *c == 'x'                   ? 0x4000  // the end of round screen's next info screen
                    : *c == 'y'                   ? 0x8000
                                                  : 0x1000;
        while (*c && *c != ',' && *c != '/') ++c;
        if (*c == '/') it.hold = std::atof(++c);
        while (*c && *c != ',') ++c;
        if (*c) ++c;
        out.push_back(it);
      }
      return out;
    }();
    static const bool from_seated = [] {
      const char* v = std::getenv("BF_REAL_PAD_FROM");
      return v && std::string(v) == "seated";
    }();
    using RClock = std::chrono::steady_clock;
    static RClock::time_point began = from_seated ? RClock::time_point{} : RClock::now();
    const bool clock_on = began != RClock::time_point{};
    double t = clock_on ? std::chrono::duration<double>(RClock::now() - began).count() : -1.0;
    if (from_seated) {
      static int was_seated = -1;
      const bool seated = bf1943::LocalSeated(base);
      if (seated && !clock_on) {
        began = RClock::now(), t = 0;
        REXLOG_INFO("BF real pad: the soldier is in a vehicle: the script's clock starts");
      }
      if (began != RClock::time_point{} && int(seated) != was_seated)
        REXLOG_INFO("BF real pad: {} ({:.1f} s on the script's clock)", seated ? "in a vehicle" : "out of the vehicle", t);
      was_seated = seated;
    }
    uint16_t fake = 0;
    for (const Item& it : real_script)
      if (t >= 0 && t >= it.at && t < it.at + it.hold) fake |= it.button;
    static uint16_t logged_fake = 0;
    if (fake != logged_fake) {
      if (fake) REXLOG_INFO("BF real pad: {:04X} down ({:.1f} s)", fake, t);
      logged_fake = fake;
    }
    // A change bumps the packet number, as the controller's own does.
    static uint16_t last_fake = 0;
    static uint32_t fake_packets = 0;
    if (fake != last_fake) ++fake_packets, last_fake = fake;
    const uint16_t b = uint16_t(p[4] << 8 | p[5]) | fake;
    p[4] = uint8_t(b >> 8), p[5] = uint8_t(b);
    const uint32_t n = (uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]) + fake_packets;
    p[0] = uint8_t(n >> 24), p[1] = uint8_t(n >> 16), p[2] = uint8_t(n >> 8), p[3] = uint8_t(n);
  }
#endif
  // Our own presses on the player's pad (the mouse wheel's weapon switch: input_settings.cpp), the packet number
  // bumped when they change so the game sees them.
  if (connected) {
    static uint16_t last_pulse = 0;
    static uint32_t pulse_packets = 0;
    const uint16_t pulse = bf1943::PulsedButtons();
    if (pulse != last_pulse) ++pulse_packets, last_pulse = pulse;
    if (pulse || pulse_packets) {
      const uint16_t b = uint16_t(p[4] << 8 | p[5]) | pulse;
      p[4] = uint8_t(b >> 8), p[5] = uint8_t(b);
      const uint32_t n = (uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]) + pulse_packets;
      p[0] = uint8_t(n >> 24), p[1] = uint8_t(n >> 16), p[2] = uint8_t(n >> 8), p[3] = uint8_t(n);
    }
  }
  if (connected) {
    const uint16_t buttons = uint16_t(p[4] << 8 | p[5]);
    const bool passing = bf1943::GameMenuPassing();  // BF's own pause screen has the pad: its Start is BF's
    // Our menu reads the keyboard itself (arrows, Enter, Esc, the mouse): the buttons and sticks the keys gave the
    // pad (Keyboard & mouse's bindings: E is B, Space is A) are left out of what it takes, so a key bound to a game
    // action does not also act in the menu.
    const bool key_axes = rex::input::mnk::LastKeyAxes();
    // Whether our menu was open before it gets this read's presses: the Start that closes it must not open it again
    // if the menu closes between here and the check below.
    // The chat box's Enter or Esc (comms_ui.cpp) is not the pause's Start.
    const bool menu_was_open = bf1943::GameMenuOpen() || bf1943::comms::TypingOrJustClosed();
    // The device the player uses in the match (TekRantGaming, 12 Nov 2026: the prompts follow the keyboard and mouse
    // or the controller as they change hands mid match; game_menu.cpp NoteMatchDevice, the HUD's prompts): a key or a
    // mouse button through the keyboard and mouse driver (the buttons, sticks and triggers it gives), else a press on
    // the controller itself or a push of its sticks or triggers (not our own pulses, nor a stick's drift). With our
    // menu open the menu decides (TrackDevice). The mouse's movement counts in look.cpp.
    if (!menu_was_open) {
      const uint16_t key_buttons = rex::input::mnk::LastKeyButtons();
      const uint8_t key_lt = rex::input::mnk::LastKeyTrigger(false), key_rt = rex::input::mnk::LastKeyTrigger(true);
      const auto pushed = [&](int at) { return std::abs(int(int16_t(p[at] << 8 | p[at + 1]))) > 12000; };
      const bool pad_buttons = (buttons & ~key_buttons & ~bf1943::PulsedButtons()) != 0;
      const bool pad_axes = (!key_axes && (pushed(8) || pushed(10) || pushed(12) || pushed(14))) ||
                            (!key_lt && p[6] > 60) || (!key_rt && p[7] > 60);  // p[6], p[7]: the triggers
      if (key_buttons || key_axes || key_lt || key_rt) bf1943::NoteMatchDevice(true);
      else if (pad_buttons || pad_axes) bf1943::NoteMatchDevice(false);
    }
    // The keyboard and mouse took over: the controller's motors stopped here, on the thread the game sets them from
    // (input_device.cpp).
    bf1943::input_device::PadReadTick();
    bf1943::GameMenuPad(uint16_t(buttons & ~rex::input::mnk::LastKeyButtons()), key_axes ? 0 : int16_t(p[8] << 8 | p[9]),
                        key_axes ? 0 : int16_t(p[10] << 8 | p[11]));
    bf1943::GameMenuPadRaw(p + 4);
    // Start in a match: our pause opens (game_menu.cpp, PausePage), in place of the game's, which never opens (the
    // Start is taken from the game's pad). The keyboard's Esc too (game_menu.cpp sees it while our menu is closed).
    const bool esc = bf1943::TakeEscapePress();
    if (esc) bf1943::NoteMatchDevice(true);  // the keyboard's Esc is the keyboard in use too (the switch notice, rumble)
    const bool start = ((buttons & 0x0010) && !(last_real & 0x0010)) || esc;
    bf1943::NotePlayerButtons(uint16_t(buttons & ~last_real));
    last_real = buttons;
    // Only with the soldier in the world (on foot or seated): at BF's loading screen, Loading complete and the
    // spawn screen, which are the player's own now, Start stays BF's.
    const bool in_world = bf1943::LocalOnFoot() || bf1943::LocalSeated(base);
    // Just after the soldier comes into the world BF ignores Start (run pausehelp2: 0.7 s after the spawn its pause
    // never opened, and ours sat over the match): for 2 s Start does nothing (TekRantGaming, 9 Nov: "if you press pause too
    // quickly at the start of a game ... some hitching").
    static std::chrono::steady_clock::time_point in_world_since{};
    static bool was_in_world = false;
    if (in_world && !was_in_world) in_world_since = std::chrono::steady_clock::now();
    if (in_world != was_in_world)
      bf1943::g_local_in_world_since.store(in_world ? int64_t(in_world_since.time_since_epoch().count()) : 0);
    was_in_world = in_world;
    const bool settled = std::chrono::steady_clock::now() - in_world_since > std::chrono::seconds(2);
    if (start && in_world && !settled && !passing && !menu_was_open)
      REXLOG_INFO("BF menu driver: Start in the first 2 s after the spawn: left to the game (it ignores it)");
    if (start && !passing && !menu_was_open && !bf1943::GameMenuOpen() && !bf1943::g_walking && bf1943::InMatch() &&
        in_world && settled) {
      REXLOG_INFO("BF menu driver: the pause opens ({})", esc ? "the keyboard's Esc" : "Start");
#if defined(BF_DEV_TOOLS)
      // BF_DEV_GAME_PAUSE=1 (investigation): the game's own pause instead of ours, to trace its rows' commands.
      static const bool game_pause = std::getenv("BF_DEV_GAME_PAUSE") != nullptr;
      if (game_pause) {
        bf1943::PressBf({0x0010});
      } else {
        bf1943::ShowPauseMenu();
      }
#else
      bf1943::ShowPauseMenu();
#endif
      p[5] &= ~0x10;
    }
  }
  // While the chat box is open (and just after it closes) the game gets no input, as with our menus open: the keys
  // typed are the chat's.
  const bool menu = bf1943::GameMenuOpen() || bf1943::comms::TypingOrJustClosed();
  const uint16_t press = bf1943::Step();
  // No real pad: always a connected one with only our presses, as the dev pad does. BF keeps the state in its pad
  // object (sub_821CEF88) and drops the pad on an error.
  if (!connected) {
    ctx.r3.u64 = 0;
    std::memset(p, 0, 16);
  }
  static uint16_t last = 0;
  static uint32_t packet = 0x10000;
  // The game sees only our presses while our menu is open or the driver walks BF's menus. The packet number always
  // carries our offset, so it never goes back.
  const bool hidden = menu || bf1943::g_walking;
  // The buttons and triggers held as our menu closes stay hidden from the game until they are let go: it read an empty
  // pad while the menu was open, so the B or Start that closed the menu would be a new press to it (TekRantGaming, 10 Nov
  // 2026: B out of our pause got him out of his vehicle, and a second Start showed the game's own pause; the A on
  // RESUME would jump). BF_DEV_PAD_LEAK=1 (tests): passed on as before, to show those bugs.
  {
    static bool was_hidden = false, held_lt = false, held_rt = false;
    static uint16_t held = 0;
    constexpr uint8_t kTriggerDown = 30;  // XInput's trigger threshold
#if defined(BF_DEV_TOOLS)
    static const bool leak = std::getenv("BF_DEV_PAD_LEAK") != nullptr;
#else
    constexpr bool leak = false;
#endif
    const uint16_t real = uint16_t(p[4] << 8 | p[5]);
    if (was_hidden && !hidden && !leak) {
      held = real, held_lt = p[6] > kTriggerDown, held_rt = p[7] > kTriggerDown;
      if (held || held_lt || held_rt)
        REXLOG_INFO("BF menu driver: our menu closed with {:04X}{}{} held: kept from the game until let go", held,
                    held_lt ? " LT" : "", held_rt ? " RT" : "");
    }
    was_hidden = hidden;
    held &= real;
    held_lt = held_lt && p[6] > kTriggerDown, held_rt = held_rt && p[7] > kTriggerDown;
    if (!hidden && (held || held_lt || held_rt)) {
      const uint16_t b = real & ~held;
      p[4] = uint8_t(b >> 8), p[5] = uint8_t(b);
      if (held_lt) p[6] = 0;
      if (held_rt) p[7] = 0;
    }
  }
  if (hidden) std::memset(p + 4, 0, 12);
  // The pause menu's SMG sight sliders (fov.cpp): the aim held while they are open, so the gun stays at the eye.
  if (hidden && bf1943::g_smg_tune_hold.load(std::memory_order_relaxed)) p[6] = 255;
  static const bool input_off = [] {
    const char* v = std::getenv("BF_AB_OFF");
    return v && std::string(v).find("input") != std::string::npos;
  }();
  bf1943::diagnostics::OursTimer ours_timer(bf1943::diagnostics::Ours::kPadHook);  // the black box's account
  const bool seated = bf1943::LocalSeated(base);
  // The game's own screens (flash_keys.cpp): out of the world, or the game's own page from our pause, with our menu,
  // the chat and the free camera away, the keys are the UI's own buttons.
  {
    uint32_t ui;
    { std::lock_guard lock(bf1943::g.mutex); ui = bf1943::g.ui; }
    // In the world as the log's scene has it (game_menu.cpp): on foot or in a vehicle's seat. After a death the seat
    // test above stays true for some seconds under the deploy screen (run mnk_fk_deploy: its keys did nothing for 5 s).
    bf1943::SeatInfo seat_info;
    const bool in_world = bf1943::LocalOnFoot() || (bf1943::LocalSeat(seat_info) && seat_info.vehicle);
    bf1943::flash_keys::Tick(ctx, base, ui,
                             !hidden && !bf1943::freecam::Active() &&
                                 (!in_world || bf1943::GameMenuPassing()));
  }
  // Native keyboard and mouse (mnk_actions.cpp): in the world the keys stop pressing the pad, from the next read.
  bf1943::mnk::PadRead(hidden, seated || bf1943::LocalOnFoot());
  // And the scoreboard's key held (Tab) is the controller's Back to the game's HUD, which shows it (flash_keys.cpp).
  bf1943::flash_keys::PlayTick(ctx, base, bf1943::mnk::Playing(),
                               bf1943::mnk::Playing() ? bf1943::mnk::ScoreboardKeys() : std::string());
  native_x_renderer::NightVehicleSeated(seated);  // D178: a vehicle's lamps are on while someone is in it
  native_x_renderer::SetEyeOnFoot(!seated && bf1943::LocalOnFoot());  // D193: the storm shakes the view only on foot
  native_x_renderer::SetEyeInWorld(seated || bf1943::LocalOnFoot());  // the sea splashes only on a living player's view
  // D269, D286: rough air in cloud (WeatherSphere's port/buffet_input.cpp): seated in a vehicle inside a cloud
  // (the renderer's CloudBuffet, 0 to 1: the cloud's density at the eye), the sticks are nudged as the bumps come. Not
  // while a menu has the pad.
  if (seated && !hidden) {
    const float rough = native_x_renderer::CloudBuffet();
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    auto get = [&](int at) { return int16_t(p[at] << 8 | p[at + 1]); };
    auto put = [&](int at, int16_t v) { p[at] = uint8_t(uint16_t(v) >> 8), p[at + 1] = uint8_t(uint16_t(v)); };
    const weathersphere::Sticks s = weathersphere::BuffetSticks({get(8), get(10), get(12), get(14)}, t, rough);
    put(8, s.lx), put(10, s.ly), put(12, s.rx), put(14, s.ry);
  }
  bf1943::comms::NoteInWorld(seated || bf1943::LocalOnFoot());  // voice goes out only from the world
  bf1943::comms::ReadTeam(base, bf1943::LevelLoaded());  // team and squad chat (comms.cpp), the deploy screen too
  bf1943::squads::ReadPlayers(base);  // the Squads page and the deploy screen's squads (squads.cpp)
  bf1943::CapturePointsTick(base, bf1943::LevelLoaded());  // the flags' letters and the pause menu's map
  bf1943::MapPlayersTick(base, bf1943::LevelLoaded());  // the pause menu's map: team mates and seen enemies
  bf1943::SpotMarkTick(base, bf1943::LevelLoaded());    // bf_spot_mark: where the soldier stands (spot_mark.cpp)
  bf1943::SandDrawingTick();  // Wake Island's sand drawing given to the renderer (sand_drawing.cpp)
  bf1943::clan::GameNamesTick(&ctx, base, bf1943::LevelLoaded());  // clan tags: "[TAG]Name" in the game's player list
#if defined(BF_DEV_TOOLS)
  bf1943::DevTeamScan(base, seated || bf1943::LocalOnFoot());  // BF_DEV_TEAMSCAN (dev_team_scan.cpp)
  bf1943::DevPlayerScan(base, seated || bf1943::LocalOnFoot());  // BF_DEV_PLAYERSCAN (dev_player_scan.cpp)
#endif
#if defined(BF_DEV_TOOLS)
  // BF_DEV_PAD_TRACE=1 (developer builds; issue 90): each change of the left stick and the triggers as the game's read
  // gave them and as our controller settings left them, beside what the keyboard says its keys gave.
  static const bool pad_trace = std::getenv("BF_DEV_PAD_TRACE") != nullptr;
  const int16_t trace_lx_in = int16_t(p[8] << 8 | p[9]), trace_ly_in = int16_t(p[10] << 8 | p[11]);
#endif
  if (!input_off)  // Settings > Controls
    bf1943::ApplyControllerSettings(p + 4, menu || bf1943::g_walking, seated);
#if defined(BF_DEV_TOOLS)
  if (pad_trace) {
    static std::string last;
    const std::string now = fmt::format("{} {} | lx {} -> {}, ly {} -> {}, lt {}, keys lx {} ly {} buttons {:04X}",
                                        connected ? "read" : "NOT READ", seated ? "seated" : "on foot", trace_lx_in,
                                        int16_t(p[8] << 8 | p[9]), trace_ly_in, int16_t(p[10] << 8 | p[11]), p[6],
                                        rex::input::mnk::LastKeyLeftStick(false), rex::input::mnk::LastKeyLeftStick(true),
                                        rex::input::mnk::LastKeyButtons());
    if (now != last) {
      last = now;
      REXLOG_INFO("BF pad trace: {}", now);
    }
  }
#endif
  bf1943::HudGlyphsTick(seated);  // hud_glyphs.cpp: the keyboard prompts follow the seat's keys
  bf1943::SharpTextTick();        // sharp_text.cpp: the HUD's sharper copies drawn or not
  bf1943::SquadColorsTick(base);  // squad_colors.cpp: the squad's icons a brighter green
  bf1943::cv::Tick();             // colour_vision.cpp: the correction filter to the renderer
  if (!menu && !bf1943::g_walking) bf1943::LookPad(p + 4, seated);
  if (seated && !menu && !bf1943::g_walking) bf1943::SeatZoomPad(p[6]);  // fov.cpp: a gun seat's zoom (the left trigger)
  if (seated && !menu && !bf1943::g_walking) bf1943::SeatKeysPad(p + 4);  // vehicle_binds.cpp: the seat keys (issue 80)
  // The admin's free camera (free_cam.cpp, F9): while it flies it takes the pad and the game gets an empty one.
  bf::reborn::rush::place_tick(ctx, base, p + 4);  // ours: Rush's placing tool (developers' builds)
  bf1943::freecam::Pad(ctx, base, p + 4, !hidden);
  // The benchmark (benchmark.cpp): its camera, and the pad taken from the game while it runs (B, Back, Start cancel).
  bf1943::benchmark::Pad(ctx, base, p + 4, menu || hidden);
  // Capture native navigation before the mouse helper adds any kit/button pulses.
  const auto nav_axis = [&](int at) { return std::abs(int(int16_t(p[at] << 8 | p[at + 1]))) > 4915; };
  const bool spawn_navigation = (uint16_t(p[4] << 8 | p[5]) & 0xB01F) != 0 ||
                                nav_axis(8) || nav_axis(10) || nav_axis(12) || nav_axis(14) ||
                                bf1943::flash_keys::TakeNavigation();  // the keys, which are not on the pad there
  // The deploy screen's pointer (flash_mouse.cpp): a level is loaded and the player is in no seat and not on foot.
  bf1943::SpawnMousePad(p + 4, bf1943::LevelLoaded() && !menu && !hidden && !bf1943::g_walking,
                        !seated && !bf1943::LocalOnFoot());
  uint32_t spawn_ui;
  { std::lock_guard lock(bf1943::g.mutex); spawn_ui = bf1943::g.ui; }
  bf1943::ProcessSpawnSelection(ctx, base, spawn_ui,
                                bf1943::LevelLoaded() && !menu && !hidden && !bf1943::g_walking && bf1943::SpawnMouseActive(),
                                spawn_navigation);
  bf::reborn::rush::note_player(base, seated);  // ours: Rush's wait after a death, and its part of the HUD
  if (int place = -1; bf::reborn::rush::deploy_now(&place)) {  // ours: a press on Deploy that was kept
    if (place >= 0) bf1943::GameCommand("selectSpawnPoint", std::to_string(place));
    bf1943::GameCommand("doSpawn", "");
  }
  bf::reborn::rush::hud_tick(ctx, base, spawn_ui, bf1943::LevelLoaded());
  bf1943::ctf::HudTick(ctx, base, spawn_ui, bf1943::LevelLoaded());  // ctf_ui.cpp: Capture the Flag blinks a taken flag in the ticket bars
  if (press & 0x0C00) {  // the driver's left stick (BF_SPAWN_PRESSES lsr, lsl)
    const int v = press & 0x0400 ? 32767 : -32768;
    p[8] = uint8_t(uint16_t(v) >> 8), p[9] = uint8_t(v);
  }
  const uint16_t buttons = uint16_t(p[4] << 8 | p[5]) | uint16_t(press & ~0x0C00);
  p[4] = uint8_t(buttons >> 8);
  p[5] = uint8_t(buttons);
#if defined(BF_DEV_TOOLS)
  // BF_LOOK_UP_TEST=<seconds>: from that many seconds after joining, the right stick held up for two seconds (the
  // camera looks up: the sky without terrain in view).
  {
    static const double look_after = [] {
      const char* v = std::getenv("BF_LOOK_UP_TEST");
      return v && *v ? std::atof(v) : -1.0;
    }();
    static std::chrono::steady_clock::time_point look_joined{};
    if (look_after >= 0 && bf1943::InMatch()) {
      if (!look_joined.time_since_epoch().count()) look_joined = std::chrono::steady_clock::now();
      const double since = std::chrono::duration<double>(std::chrono::steady_clock::now() - look_joined).count();
      if (since > look_after && since < look_after + 2.0) p[14] = 0x7F, p[15] = 0xFF;
    }
  }
#if defined(BF_DEV_TOOLS)
  // Benchmarks (tools/bench). BF_BENCH_TURN=<seconds>[,<strength>[,<swing>]]: from that many seconds after joining, the
  // right stick held to the right (default half way): the soldier turns on the spot at a steady rate, so a benchmark
  // sweeps the whole view around the spawn point the same way every run. With a swing (seconds), the stick goes from
  // right to left and back over that time instead, as a thumb does (the gun's lag follows the stick's changes); a
  // negative swing slams it full right and full left by turns. A fourth value, the stick's direction in degrees (0
  // right, 90 up, 45 up and right; fastturn-gun-0487 pitch), moves it along that line instead of across.
  {
    struct Turn {
      double at = -1, strength = 0.5, swing = 0, angle = 0;
    };
    static const Turn turn = [] {
      const char* v = std::getenv("BF_BENCH_TURN");
      Turn t;
      if (v && *v) std::sscanf(v, "%lf,%lf,%lf,%lf", &t.at, &t.strength, &t.swing, &t.angle);
      t.strength = std::clamp(t.strength, -1.0, 1.0);
      return t;
    }();
    static std::chrono::steady_clock::time_point turn_joined{};
    if (turn.at >= 0 && bf1943::InMatch() && !menu && !hidden) {
      if (!turn_joined.time_since_epoch().count()) turn_joined = std::chrono::steady_clock::now();
      const double since = std::chrono::duration<double>(std::chrono::steady_clock::now() - turn_joined).count();
      if (since > turn.at) {
        // A negative swing (fastturn-gun-0487): the stick slammed full one way and the other by turns over that time.
        const double wave = turn.swing != 0 ? std::sin(6.283185307 * (since - turn.at) / std::fabs(turn.swing)) : 1.0;
        const double held = turn.swing < 0 ? (wave >= 0 ? 1.0 : -1.0) : wave;
        const double rad = turn.angle * 3.14159265358979 / 180.0;
        const int16_t x = int16_t(std::clamp(turn.strength * held * std::cos(rad), -1.0, 1.0) * 32767);
        const int16_t y = int16_t(std::clamp(turn.strength * held * std::sin(rad), -1.0, 1.0) * 32767);
        p[12] = uint8_t(uint16_t(x) >> 8), p[13] = uint8_t(x);
        if (turn.angle != 0) p[14] = uint8_t(uint16_t(y) >> 8), p[15] = uint8_t(y);
      }
    }
  }
  bf1943::BenchFreeCam(ctx, base, menu || hidden);  // BF_BENCH_FREECAM (bench_freecam.cpp)
#endif
  // BF_WALK_TEST=<seconds>: in a match, the left stick full right from that many seconds after joining (frame rate
  // tests: how the soldier moves at different rates).
  static const double walk_after = [] {
    const char* v = std::getenv("BF_WALK_TEST");
    return v && *v ? std::atof(v) : -1.0;
  }();
  static std::chrono::steady_clock::time_point joined{};
  if (walk_after >= 0 && bf1943::InMatch()) {
    if (!joined.time_since_epoch().count()) joined = std::chrono::steady_clock::now();
    if (std::chrono::steady_clock::now() - joined > std::chrono::duration<double>(walk_after)) {
      static bool logged = false;
      if (!logged) {
        logged = true;
        REXLOG_INFO("BF walk test: left stick right (pad connected {}, walking {}, menu {})", connected,
                    bool(bf1943::g_walking), menu);
      }
      // How the soldier moves while it walks (14 Nov 2026, 60 Hz servers "desyncing, rubber banding"): the camera's
      // position every pad read; each 5 s, the path's length, the speed, and the steps against the direction of travel
      // (a pull back by the server) with the largest.
      {
        static float last[3] = {}, from[3] = {};
        static bool have = false;
        static double path = 0, worst_back = 0, worst_jump = 0;
        static int backs = 0, reads = 0;
        static std::chrono::steady_clock::time_point window{};
        const auto t = std::chrono::steady_clock::now();
        const float v[3] = {bf1943::g_dev_view_pos[0].load(), bf1943::g_dev_view_pos[1].load(),
                            bf1943::g_dev_view_pos[2].load()};
        if (!have) {
          have = true, window = t;
          std::memcpy(last, v, sizeof(v)), std::memcpy(from, v, sizeof(v));
        } else if (v[0] != last[0] || v[2] != last[2]) {
          const double dx = v[0] - last[0], dz = v[2] - last[2];
          const double step = std::sqrt(dx * dx + dz * dz);
          // The direction of travel: from the window's start to the last position.
          const double tx = last[0] - from[0], tz = last[2] - from[2];
          const double tl = std::sqrt(tx * tx + tz * tz);
          if (tl > 0.5) {
            const double along = (dx * tx + dz * tz) / tl;
            if (along < -0.02) ++backs, worst_back = std::max(worst_back, -along);
          }
          worst_jump = std::max(worst_jump, step);
          path += step, ++reads;
          std::memcpy(last, v, sizeof(v));
        }
        const double seconds = std::chrono::duration<double>(t - window).count();
        if (seconds >= 5.0) {
          const double fx = last[0] - from[0], fz = last[2] - from[2];
          REXLOG_INFO("BF walk test: {:.1f} s: path {:.2f} m, {:.2f} m from the start ({:.2f} m/s), {} moves, {} steps back "
                      "(largest {:.2f} m), largest step {:.2f} m",
                      seconds, path, std::sqrt(fx * fx + fz * fz), std::sqrt(fx * fx + fz * fz) / seconds, reads, backs,
                      worst_back, worst_jump);
          window = t, path = worst_back = worst_jump = 0, backs = reads = 0;
          std::memcpy(from, last, sizeof(last));
        }
      }
      // BF_WALK_STICK: lx (default, strafe right: the open deck at the USMC carrier spawn), lxl (strafe left),
      // ly (forward), lyb (back), rx (turn right), ry (look up).
      static const std::string stick = [] {
        const char* v = std::getenv("BF_WALK_STICK");
        return std::string(v ? v : "lx");
      }();
      const int stick_offset = stick == "ly" || stick == "lyb" ? 10 : stick == "rx" ? 12 : stick == "ry" ? 14 : 8;
      // BF_WALK_AMOUNT=<0..1>: that much of the push (default all of it).
      static const double amount = [] {
        const char* v = std::getenv("BF_WALK_AMOUNT");
        return v && *v ? std::clamp(std::atof(v), 0.0, 1.0) : 1.0;
      }();
      const int16_t push = int16_t((stick == "lxl" || stick == "lyb" ? -32768.0 : 32767.0) * amount);
      p[stick_offset] = uint8_t(uint16_t(push) >> 8), p[stick_offset + 1] = uint8_t(uint16_t(push));
      ++packet;
    }
  }
  // BF_MATCH_SCRIPT=<seconds>:<input>[/<hold seconds>],... (tests): inputs from that many seconds after the match
  // began (the first in match pad read), each held 0.2 s or the given time. Inputs: a b x y lb rb lt rt up down left
  // right, and sticks held fully over: lsu lsd lsl lsr (left), rsu rsd rsl rsr (right). E.g. enter the carrier's
  // landing boat (b) and drive it (lsu) to Wake's beach.
  struct ScriptInput {
    double at, hold;
    std::string what;
  };
  static const std::vector<ScriptInput> match_script = [] {
    std::vector<ScriptInput> out;
    const char* v = std::getenv("BF_MATCH_SCRIPT");
    const std::string sc = v ? v : "";
    for (size_t pos = 0; pos < sc.size();) {
      const size_t comma = std::min(sc.find(',', pos), sc.size());
      const std::string item = sc.substr(pos, comma - pos);
      const size_t colon = item.find(':'), slash = item.find('/');
      if (colon != std::string::npos) {
        ScriptInput in;
        in.at = std::atof(item.substr(0, colon).c_str());
        in.what = item.substr(colon + 1, slash == std::string::npos ? std::string::npos : slash - colon - 1);
        in.hold = slash == std::string::npos ? 0.2 : std::atof(item.substr(slash + 1).c_str());
        out.push_back(in);
      }
      pos = comma + 1;
    }
    return out;
  }();
  // BF_SEEK_VEHICLE=1 (tests): from the first in match pad read, walk a square spiral (forward, a quarter turn right,
  // each leg 1.5 s longer) pressing B every 0.5 s until the soldier is in a vehicle (its on foot camera stops for
  // 1 s after a press); then BF_VEHICLE_SCRIPT (BF_MATCH_SCRIPT's form) from the moment it got in. The vehicles
  // stand near the bases' spawn points, so this reaches one without knowing the map.
  static const bool seek = [] {
    const char* v = std::getenv("BF_SEEK_VEHICLE");
    return v && *v == '1';
  }();
  static const std::vector<ScriptInput> vehicle_script = [] {
    std::vector<ScriptInput> out;
    const char* v = std::getenv("BF_VEHICLE_SCRIPT");
    const std::string sc = v ? v : "";
    for (size_t pos = 0; pos < sc.size();) {
      const size_t comma = std::min(sc.find(',', pos), sc.size());
      const std::string item = sc.substr(pos, comma - pos);
      const size_t colon = item.find(':'), slash = item.find('/');
      if (colon != std::string::npos) {
        ScriptInput in;
        in.at = std::atof(item.substr(0, colon).c_str());
        in.what = item.substr(colon + 1, slash == std::string::npos ? std::string::npos : slash - colon - 1);
        in.hold = slash == std::string::npos ? 0.2 : std::atof(item.substr(slash + 1).c_str());
        out.push_back(in);
      }
      pos = comma + 1;
    }
    return out;
  }();
  // BF_SEEK_AFTER=<s>: the seeker stands still that long first (Wake Island's air raid test: the airfield's flag
  // taken before it walks to the bunker).
  static const double seek_after = [] {
    const char* v = std::getenv("BF_SEEK_AFTER");
    return v && *v ? std::atof(v) : 0.0;
  }();
  static std::chrono::steady_clock::time_point seek_first{};
  bool seek_waiting = false;
  if (seek && bf1943::InMatch() && !menu && !bf1943::g_walking && seek_after > 0) {
    const auto now = std::chrono::steady_clock::now();
    if (!seek_first.time_since_epoch().count()) seek_first = now;
    seek_waiting = std::chrono::duration<double>(now - seek_first).count() < seek_after;
  }
  if (seek && !seek_waiting && bf1943::InMatch() && !menu && !bf1943::g_walking) {
    using SClock = std::chrono::steady_clock;
    static SClock::time_point began{}, last_press{}, off_foot_since{}, in_vehicle_at{};
    static bool in_vehicle = false;
    const auto now = SClock::now();
    if (!began.time_since_epoch().count()) began = now;
    const bool on_foot = bf1943::LocalOnFoot();
    // BF_SEEK_FAST=1: a fast vehicle (a jeep, not a tank): after getting in, the left trigger (drive) for 3 s, or until
    // 21 m (a Sherman makes 16.5 in 3 s, a jeep 21 in about 2.6); a slow one it gets out of again, and presses no B
    // within 7 m of where that vehicle stood or where the drive left it.
    static const bool seek_fast = [] {
      const char* v = std::getenv("BF_SEEK_FAST");
      return v && *v == '1';
    }();
    static std::vector<std::array<float, 3>> slow_vehicles;
    static SClock::time_point probe_until{};
    static float probe_from[3] = {};
    static bool probing = false;
    static bool walked_off = true;  // on foot for a while since the last slow vehicle
    // Getting out of a slow vehicle: B held 0.3 s (a frame's press can fall between the game's 30 Hz ticks), again
    // every 2 s while still seated.
    static SClock::time_point exit_at{};
    bool seek_busy = false;  // this read's input is the exit's or the probe's: no spiral, no vehicle script
    if (exit_at.time_since_epoch().count() && !in_vehicle) {
      const double since_exit = std::chrono::duration<double>(now - exit_at).count();
      if (on_foot && !bf1943::LocalSeated(base)) {
        exit_at = {};
      } else {
        if (since_exit > 2.0) exit_at = now;
        if (since_exit < 0.3) {
          const uint16_t b = uint16_t(p[4] << 8 | p[5]) | 0x2000;
          p[4] = uint8_t(b >> 8), p[5] = uint8_t(b);
        }
        ++packet;
        seek_busy = true;
      }
    }
    const float view[3] = {bf1943::g_dev_view_pos[0].load(), bf1943::g_dev_view_pos[1].load(),
                           bf1943::g_dev_view_pos[2].load()};
    if (in_vehicle && probing && !seek_busy) {
      const float pdx = view[0] - probe_from[0], pdz = view[2] - probe_from[2];
      if (now < probe_until && pdx * pdx + pdz * pdz < 21.0f * 21.0f) {
        p[6] = 0xFF;  // the left trigger: drive
        ++packet;
        seek_busy = true;
      } else {
        probing = false;
        const float dx = view[0] - probe_from[0], dz = view[2] - probe_from[2];
        const float moved = std::sqrt(dx * dx + dz * dz);
        if (moved < 21.0f) {
          // Where it stood, and where the drive left it.
          slow_vehicles.push_back({probe_from[0], probe_from[1], probe_from[2]});
          slow_vehicles.push_back({view[0], view[1], view[2]});
          in_vehicle = false;
          walked_off = false;
          last_press = now;
          exit_at = now;
          REXLOG_INFO("BF seek: {:.1f} m in 3 s, a slow vehicle: out again ({} passed over)", moved,
                      slow_vehicles.size() / 2);
          seek_busy = true;
        } else {
          in_vehicle_at = now;
          REXLOG_INFO("BF seek: {:.1f} m, a fast vehicle: the vehicle script starts (at {:.1f}, {:.1f}, {:.1f})", moved,
                      view[0], view[1], view[2]);
        }
      }
    }
    if (seek_busy) {
    } else if (!in_vehicle) {
      if (on_foot) off_foot_since = {};
      else if (!off_foot_since.time_since_epoch().count()) off_foot_since = now;
      const double since_press = std::chrono::duration<double>(now - last_press).count();
      // In a vehicle the camera stays where the soldier was; dead (the enlist screen) it goes far away.
      static float foot_pos[3] = {};
      const float cam[3] = {bf1943::g_dev_view_pos[0].load(), bf1943::g_dev_view_pos[1].load(),
                            bf1943::g_dev_view_pos[2].load()};
      if (on_foot) std::memcpy(foot_pos, cam, sizeof(cam));
      const float gx = cam[0] - foot_pos[0], gy = cam[1] - foot_pos[1], gz = cam[2] - foot_pos[2];
      const bool near_foot = gx * gx + gy * gy + gz * gz < 15.0f * 15.0f;
      // Seated (the soldier's character physics off, look.cpp): a vehicle for sure, not the enlist screen.
      static SClock::time_point seated_since{};
      if (!bf1943::LocalSeated(base)) seated_since = {};
      else if (!seated_since.time_since_epoch().count()) seated_since = now;
      const bool seated = seated_since.time_since_epoch().count() &&
                          std::chrono::duration<double>(now - seated_since).count() > 1.0;
      // After getting out of a slow vehicle: on foot again for 1.5 s before anything counts as getting in.
      static SClock::time_point foot_again{};
      if (on_foot && !bf1943::LocalSeated(base)) {
        if (!foot_again.time_since_epoch().count()) foot_again = now;
      } else {
        foot_again = {};
      }
      if (foot_again.time_since_epoch().count() && std::chrono::duration<double>(now - foot_again).count() > 1.5)
        walked_off = true;
      const bool settled = slow_vehicles.empty() || walked_off;
      if (!settled) {
      } else if (seated || (off_foot_since.time_since_epoch().count() && last_press.time_since_epoch().count() && near_foot &&
                     std::chrono::duration<double>(now - off_foot_since).count() > 1.0 && since_press < 3.0)) {
        in_vehicle = true;
        in_vehicle_at = now;
        REXLOG_INFO("BF seek: in a vehicle {:.1f} s after the match began",
                    std::chrono::duration<double>(now - began).count());
        if (seek_fast) {
          probing = true;
          probe_until = now + std::chrono::seconds(3);
          std::memcpy(probe_from, view, sizeof(view));
          in_vehicle_at = now + std::chrono::hours(1);  // the vehicle script waits for the probe
        }
      } else if (on_foot && !bf1943::LocalSeated(base)) {
        const float pos[3] = {bf1943::g_dev_camera[0].load(), bf1943::g_dev_camera[1].load(),
                              bf1943::g_dev_camera[2].load()};
        // BF_SEEK_PARTS=<n>: to the nearest vehicle whose part tree has n parts (the trees the game updates,
        // tick_blend.cpp; BF_DEV_TREELIST lists which count is where), not a spiral: walks 0.5 s at a time, takes its
        // heading from the walk, and turns toward the vehicle in between (0.45 s of full stick a quarter turn; which
        // way the stick turns in world terms is found from the first turn). Blocked (under 0.4 m in a walk), a quarter
        // turn right first.
        static const uint32_t seek_parts = [] {
          const char* v = std::getenv("BF_SEEK_PARTS");
          return v && *v ? uint32_t(std::atoi(v)) : 0u;
        }();
        float target[3] = {};
        double target_dist = 0;
        static float sought[3] = {};
        static bool have_sought = false;
        // BF_SEEK_POINT=<x,y,z>[;<x,y,z>...]: to that place instead (a vehicle that is not a part tree: Wake
        // Island's air raid bunker), by the places before it in turn (each passed within 3 m): a way round walls.
        static const std::vector<std::array<float, 3>> seek_points = [] {
          std::vector<std::array<float, 3>> out;
          const char* v = std::getenv("BF_SEEK_POINT");
          for (const char* c = v; c && *c;) {
            std::array<float, 3> pt{};
            if (std::sscanf(c, "%f,%f,%f", &pt[0], &pt[1], &pt[2]) == 3) out.push_back(pt);
            c = std::strchr(c, ';');
            if (c) ++c;
          }
          return out;
        }();
        static size_t seek_leg = 0;
        const std::array<float, 4> seek_point = [&] {
          std::array<float, 4> out{};
          if (seek_points.empty()) return out;
          while (seek_leg + 1 < seek_points.size()) {
            const float dx = seek_points[seek_leg][0] - pos[0], dz = seek_points[seek_leg][2] - pos[2];
            if (dx * dx + dz * dz > 9.0f) break;
            ++seek_leg;
            REXLOG_INFO("BF seek: at way point {} of {}", seek_leg, seek_points.size());
          }
          out[0] = seek_points[seek_leg][0], out[1] = seek_points[seek_leg][1], out[2] = seek_points[seek_leg][2];
          out[3] = 1;
          return out;
        }();
        if (seek_point[3] != 0) {
          std::memcpy(target, seek_point.data(), sizeof(target));
          double d2 = 0;
          for (int c = 0; c < 3; ++c) d2 += (double(target[c]) - pos[c]) * (double(target[c]) - pos[c]);
          target_dist = std::sqrt(d2);
          std::memcpy(sought, target, sizeof(target)), have_sought = true;
        } else if (seek_parts && bf1943::TickBlendNearestTree(seek_parts, pos, target, &target_dist)) {
          std::memcpy(sought, target, sizeof(target)), have_sought = true;
        } else if (have_sought) {  // a parked vehicle drops out of the game's updates after a while (run planelist1)
          std::memcpy(target, sought, sizeof(target));
          double d2 = 0;
          for (int c = 0; c < 3; ++c) d2 += (double(target[c]) - pos[c]) * (double(target[c]) - pos[c]);
          target_dist = std::sqrt(d2);
        }
        const bool steering = (seek_parts || seek_point[3] != 0) && have_sought;
        if (steering) {
          static bool started = false, have_heading = false, logged = false;
          static int phase = 0;  // 0 walking, 1 turning
          static SClock::time_point until{};
          static float from[2] = {};
          static double heading[2] = {}, sign = 1, commanded = 0;
          if (!logged) {
            logged = true;
            REXLOG_INFO("BF seek: walking to the nearest {} part vehicle, {:.1f} m away at {:.1f} {:.1f} {:.1f}",
                        seek_parts, target_dist, target[0], target[1], target[2]);
          }
          const double tx = double(target[0]) - pos[0], tz = double(target[2]) - pos[2];
          static SClock::time_point logged_at{};
          // BF_SEEK_LOG=<s>: the place logged that often (2 s without it).
          static const double log_every = [] {
            const char* v = std::getenv("BF_SEEK_LOG");
            return v && *v ? std::max(0.05, std::atof(v)) : 2.0;
          }();
          if (now - logged_at > std::chrono::duration<double>(log_every)) {
            logged_at = now;
            REXLOG_INFO("BF seek: at {:.1f} {:.1f} {:.1f}, {:.1f} m from {:.1f} {:.1f}", pos[0], pos[1], pos[2], target_dist,
                        target[0], target[2]);
          }
          if (!started || now >= until) {
            if (!started || phase == 1) {  // a turn ended (or the first walk): walk
              started = true, phase = 0;
              from[0] = pos[0], from[1] = pos[2];
              until = now + std::chrono::milliseconds(500);
            } else {  // a walk ended: its heading, and the turn toward the vehicle
              const double wx = double(pos[0]) - from[0], wz = double(pos[2]) - from[1];
              const double wl = std::sqrt(wx * wx + wz * wz);
              if (wl > 0.4) {
                const double hx = wx / wl, hz = wz / wl;
                if (commanded != 0 && have_heading) {  // the turn before this walk: which way did it go?
                  const double rot = std::atan2(heading[0] * hz - heading[1] * hx, heading[0] * hx + heading[1] * hz);
                  if (std::abs(rot) > 0.2 && (rot > 0) != (commanded > 0)) {
                    sign = -sign;
                    REXLOG_INFO("BF seek: the stick turns the other way ({:.2f} for {:.2f}): sign {}", rot, commanded,
                                sign);
                  }
                }
                heading[0] = hx, heading[1] = hz, have_heading = true;
                const double angle = std::atan2(hx * tz - hz * tx, hx * tx + hz * tz);
                if (std::abs(angle) > 0.3 && target_dist > 1.5) {
                  phase = 1, commanded = angle;
                  until = now + std::chrono::milliseconds(int(std::min(1.0, std::abs(angle) / 1.5708 * 0.45) * 1000));
                } else {
                  commanded = 0;
                  from[0] = pos[0], from[1] = pos[2];
                  until = now + std::chrono::milliseconds(500);
                }
              } else {  // blocked: a quarter turn right, then on
                phase = 1, commanded = 0, have_heading = false;
                until = now + std::chrono::milliseconds(450);
              }
            }
          }
          if (phase == 1) {
            const bool right = commanded == 0 || (commanded > 0) == (sign > 0);
            p[12] = right ? 0x7F : 0x80, p[13] = right ? 0xFF : 0x00;
          } else {
            p[10] = 0x7F, p[11] = 0xFF;  // left stick up
          }
        }
        // Stuck (a wall): under 0.3 m in 1.2 s of walking turns a quarter for 0.6 s.
        static SClock::time_point check_at{}, turn_until{};
        static float check_pos[3] = {};
        if (!check_at.time_since_epoch().count() || now - check_at > std::chrono::milliseconds(1200)) {
          const float dx = pos[0] - check_pos[0], dz = pos[2] - check_pos[2];
          if (check_at.time_since_epoch().count() && dx * dx + dz * dz < 0.09f && now > turn_until)
            turn_until = now + std::chrono::milliseconds(600);
          std::memcpy(check_pos, pos, sizeof(pos));
          check_at = now;
        }
        // The spiral: leg k (0, 1, 2...) lasts 1.5 + 1.5 k seconds forward, then 0.45 s of full right stick.
        // BF_SEEK_TURN=<s> first turns right that long (another vehicle than the nearest straight ahead).
        static const double first_turn = [] {
          const char* v = std::getenv("BF_SEEK_TURN");
          return v && *v ? std::atof(v) : 0.0;
        }();
        double t = std::chrono::duration<double>(now - began).count() - first_turn, leg = 1.5;
        bool turning = now < turn_until || t < 0;
        if (t < 0) t = 0;
        for (; !turning;) {
          if (t < leg) break;
          t -= leg;
          if (t < 0.45) {
            turning = true;
            break;
          }
          t -= 0.45;
          leg += 1.5;
        }
        if (steering) {
        } else if (turning) {
          p[12] = 0x7F, p[13] = 0xFF;  // right stick right
        } else {
          p[10] = 0x7F, p[11] = 0xFF;  // left stick up
        }
        uint16_t held = 0;
        bool near_slow = false;
        for (const auto& v : slow_vehicles) {
          const float dx = view[0] - v[0], dz = view[2] - v[2];
          near_slow = near_slow || dx * dx + dz * dz < 7.0f * 7.0f;
        }
        if (near_slow || (steering && target_dist > 8.0) ||
            (seek_point[3] != 0 && seek_leg + 1 < seek_points.size())) {  // not on the way: only at the vehicle sought
        } else if (since_press > 0.5) {
          last_press = now;
          held = 0x2000;  // B
        } else if (since_press < 0.15) {
          held = 0x2000;
        }
        const uint16_t b = uint16_t(p[4] << 8 | p[5]) | held;
        p[4] = uint8_t(b >> 8), p[5] = uint8_t(b);
        ++packet;
      }
    } else {
      const double t = std::chrono::duration<double>(now - in_vehicle_at).count();
      uint16_t held = 0;
#if defined(BF_DEV_TOOLS)
      // BF_VEHICLE_DRIVE_TO=<from s>,<to s>:<x>,<z>[;<x>,<z>...] (dev builds only; Wake Island Frozen's tank test, 13 Dec
      // 2026): between those seconds of the vehicle script, the left trigger (drive) toward each point in turn (passed
      // within 8 m; the last held straight on), steered with the left stick from the heading of the last 0.4 s. Which
      // way the stick turns is learnt from the first clear turn. The script's own inputs come after (they can add to it).
      // BF_VEHICLE_DRIVE_GAP=<from s>,<to s>: no drive meanwhile, still steered (a coast on the way: land's to compare).
      // BF_VEHICLE_DRIVE_GAS=<percent>, BF_VEHICLE_DRIVE_NEAR=<metres>: how far the trigger is pressed and how near a point
      // is passed (a landing craft in a narrow river: at full speed it turns in a circle of 100 m).
      static const auto drive = [] {
        struct Drive {
          double from = 0, to = 0, gap_from = 0, gap_to = 0, gas = 100, near_by = 8;
          std::vector<std::array<float, 2>> points;
        } d;
        if (const char* g = std::getenv("BF_VEHICLE_DRIVE_GAP")) std::sscanf(g, "%lf,%lf", &d.gap_from, &d.gap_to);
        if (const char* g = std::getenv("BF_VEHICLE_DRIVE_GAS")) d.gas = std::clamp(std::atof(g), 1.0, 100.0);
        if (const char* g = std::getenv("BF_VEHICLE_DRIVE_NEAR")) d.near_by = std::clamp(std::atof(g), 1.0, 100.0);
        const char* v = std::getenv("BF_VEHICLE_DRIVE_TO");
        if (!v || std::sscanf(v, "%lf,%lf", &d.from, &d.to) != 2) return d;
        for (const char* c = std::strchr(v, ':'); c && *++c;) {
          std::array<float, 2> pt{};
          if (std::sscanf(c, "%f,%f", &pt[0], &pt[1]) == 2) d.points.push_back(pt);
          c = std::strchr(c, ';');
          if (!c) break;
        }
        return d;
      }();
      if (!drive.points.empty() && t >= drive.from && t < drive.to) {
        static size_t leg = 0;
        static bool have_last = false, have_heading = false, learnt = false;
        static float last[2] = {};
        static double hx = 0, hz = 0, sign = 1, steer = 0, commanded = 0;
        static SClock::time_point last_at{}, told_at{};
        auto dist = [&](const std::array<float, 2>& pt) { return std::hypot(pt[0] - view[0], pt[1] - view[2]); };
        while (leg + 1 < drive.points.size() && dist(drive.points[leg]) < float(drive.near_by)) {
          ++leg;
          REXLOG_INFO("BF drive: at point {} of {} ({:.1f} {:.1f} {:.1f})", leg, drive.points.size(), view[0], view[1],
                      view[2]);
        }
        static bool arrived = false;  // the last point reached: straight on from then (no turning back to it)
        if (!arrived && leg + 1 == drive.points.size() && dist(drive.points[leg]) < float(drive.near_by)) {
          arrived = true;
          REXLOG_INFO("BF drive: at the last point ({:.1f} {:.1f} {:.1f}): straight on", view[0], view[1], view[2]);
        }
        if (!have_last || now - last_at >= std::chrono::milliseconds(400)) {
          const double dx = double(view[0]) - last[0], dz = double(view[2]) - last[1], l = std::hypot(dx, dz);
          if (have_last && l > 0.5) {
            const double nx = dx / l, nz = dz / l;
            if (have_heading && !learnt && std::abs(commanded) > 0.3) {
              const double rot = std::atan2(hx * nz - hz * nx, hx * nx + hz * nz);
              if (std::abs(rot) > 0.08) {
                learnt = true;
                if ((rot > 0) != (commanded > 0)) sign = -sign;
                REXLOG_INFO("BF drive: the stick turns {:.2f} for {:.2f}: sign {}", rot, commanded, sign);
              }
            }
            hx = nx, hz = nz, have_heading = true;
          }
          if (have_heading && !arrived) {
            const double tx = drive.points[leg][0] - view[0], tz = drive.points[leg][1] - view[2];
            commanded = std::atan2(hx * tz - hz * tx, hx * tx + hz * tz);
            steer = std::clamp(commanded * 1.5, -1.0, 1.0) * sign;
          } else {
            commanded = 0, steer = 0;
          }
          last[0] = view[0], last[1] = view[2], have_last = true, last_at = now;
        }
        if (now - told_at >= std::chrono::seconds(1)) {
          told_at = now;
          REXLOG_INFO("BF drive: at {:.1f} {:.1f} {:.1f}, to point {} at {:.1f} m, steer {:.2f}", view[0], view[1], view[2],
                      leg + 1, dist(drive.points[leg]), steer);
        }
        if (t < drive.gap_from || t >= drive.gap_to) p[6] = uint8_t(std::lround(drive.gas * 2.55));  // the left trigger: drive
        const int sv = int(std::clamp(steer, -1.0, 1.0) * 32767);
        p[8] = uint8_t(uint16_t(sv) >> 8), p[9] = uint8_t(sv);
      }
#endif
      static std::set<std::string> vehicle_keys_down;
      std::set<std::string> vehicle_keys_now;
      for (const ScriptInput& in : vehicle_script) {
        if (t < in.at || t >= in.at + in.hold) continue;
        const std::string& w = in.what;
        if (w.rfind("key=", 0) == 0) {
          vehicle_keys_now.insert(w.substr(4));
          continue;
        }
        if (w.size() >= 3 && (w[0] == 'l' || w[0] == 'r') && w[1] == 's' &&
            (w.size() == 3 || (w[3] >= '0' && w[3] <= '9'))) {
          const int axis = (w[0] == 'l' ? 8 : 12) + (w[2] == 'u' || w[2] == 'd' ? 2 : 0);
          const bool negative = w[2] == 'd' || w[2] == 'l';
          // "rsu": the stick all the way; "rsu25": a quarter of the way (a controller's gentle input, 13 Nov 2026).
          const int percent = w.size() > 3 ? std::clamp(std::atoi(w.c_str() + 3), 1, 100) : 100;
          const int v = (negative ? -32768 : 32767) * percent / 100;
          p[axis] = uint8_t(uint16_t(v) >> 8), p[axis + 1] = uint8_t(v);
          continue;
        }
        held |= w == "a" ? 0x1000 : w == "b" ? 0x2000 : w == "x" ? 0x4000 : w == "y" ? 0x8000 : w == "lb" ? 0x0100
                : w == "rb" ? 0x0200 : w == "up" ? 0x0001 : w == "down" ? 0x0002 : w == "left" ? 0x0004
                : w == "right" ? 0x0008 : w == "ls" ? 0x0040 : w == "rs" ? 0x0080 : w == "back" ? 0x0020 : 0;
        if (w == "lt") p[6] = 0xFF;
        if (w == "rt") p[7] = 0xFF;
      }
      ScriptKeys(vehicle_keys_down, vehicle_keys_now);
      const uint16_t b = uint16_t(p[4] << 8 | p[5]) | held;
      p[4] = uint8_t(b >> 8), p[5] = uint8_t(b);
      ++packet;
      if (seated) bf1943::SeatZoomPad(p[6]);  // (a test's left trigger too: put in after the read above)
    }
  }
  // BF_MATCH_SCRIPT_WAIT=1 (map editor tests): the script's clock starts when the editor's test script says
  // (map_editor.cpp "matchclock"), e.g. after a build's reload and the next spawn.
  static const bool script_waits = [] {
    const char* v = std::getenv("BF_MATCH_SCRIPT_WAIT");
    return v && *v == '1';
  }();
  const bool restart_clock = bf1943::g_match_script_start.exchange(false);
  if (!match_script.empty() && bf1943::InMatch() && !menu && !bf1943::g_walking &&
      (!script_waits || bf1943::g_match_script_started.load())) {
    static std::chrono::steady_clock::time_point began{};
    if (!began.time_since_epoch().count() || restart_clock) {
      began = std::chrono::steady_clock::now();
      REXLOG_INFO("BF match script: its clock starts ({} inputs)", match_script.size());
    }
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
    uint16_t held = 0;
    bool script_triggers = false;  // the script holds lt or rt now
    // "key=<name>" (the SDK's key names, keybinds.cpp: key=W, key=LMB, key=Space): that key held on the keyboard, through
    // Keyboard & mouse's bindings (tests: BF_TEST_MNK=1), from the next pad read.
    static std::set<std::string> keys_down;
    std::set<std::string> keys_now;
    for (const ScriptInput& in : match_script) {
      if (t < in.at || t >= in.at + in.hold) continue;
      const std::string& w = in.what;
      if (w.rfind("key=", 0) == 0) {
        keys_now.insert(w.substr(4));
        continue;
      }
      // "esc": the keyboard's Esc as our menu sees it (game_menu.cpp), once at that moment: the pause opens.
      if (w == "esc") {
        static std::vector<double> pressed;
        if (std::find(pressed.begin(), pressed.end(), in.at) == pressed.end()) {
          pressed.push_back(in.at);
          bf1943::PressEscapeForTest();
          REXLOG_INFO("BF match script: Esc");
        }
        continue;
      }
      // "cvar=<name>=<value>": a setting changed once at that moment (tests: a live switch during a match).
      if (w.rfind("cvar=", 0) == 0) {
        static std::vector<double> set_at;
        const size_t eq = w.find('=', 5);
        if (eq != std::string::npos && std::find(set_at.begin(), set_at.end(), in.at) == set_at.end()) {
          set_at.push_back(in.at);
          rex::cvar::SetFlagByName(w.substr(5, eq - 5), w.substr(eq + 1));
          REXLOG_INFO("BF match script: {} set to {}", w.substr(5, eq - 5), w.substr(eq + 1));
        }
        continue;
      }
      // "wheel": a notch of the mouse wheel, once at that moment (look.cpp WheelNotch).
      if (w == "wheel") {
        static std::vector<double> turned;
        if (std::find(turned.begin(), turned.end(), in.at) == turned.end()) {
          turned.push_back(in.at);
          bf1943::WheelNotch(1);
          REXLOG_INFO("BF match script: wheel notch");
        }
        continue;
      }
      // "dump" (ads-fire-0487): NXR_FRAME_DUMP=<dir>,rain,<frames>'s burst starts at that moment (frames of a shot).
      if (w == "dump") {
        if (!native_x_renderer::g_frame_dump_now.exchange(true)) REXLOG_INFO("BF match script: frame burst");
        continue;
      }
      // "rsr": the stick all the way; "rsr20": a fifth of the way, as BF_VEHICLE_SCRIPT takes it (17 Nov 2026: the
      // percentage was ignored here, and "40:rsr20/60" turned nothing).
      if (w.size() >= 3 && (w[0] == 'l' || w[0] == 'r') && w[1] == 's' &&
          (w.size() == 3 || (w[3] >= '0' && w[3] <= '9'))) {
        const int axis = (w[0] == 'l' ? 8 : 12) + (w[2] == 'u' || w[2] == 'd' ? 2 : 0);
        const bool negative = w[2] == 'd' || w[2] == 'l';
        const int percent = w.size() > 3 ? std::clamp(std::atoi(w.c_str() + 3), 1, 100) : 100;
        const int v = (negative ? -32768 : 32767) * percent / 100;
        p[axis] = uint8_t(uint16_t(v) >> 8), p[axis + 1] = uint8_t(v);
        continue;
      }
#if defined(_WIN32)
      // "rdoc": a RenderDoc capture at that moment (dev_renderdoc.cpp; the game started under RenderDoc).
      if (w == "rdoc") {
        static std::vector<double> fired;
        if (std::find(fired.begin(), fired.end(), in.at) == fired.end()) {
          fired.push_back(in.at);
          bf1943::TriggerRenderDocCapture();
        }
        continue;
      }
#endif
      held |= w == "a" ? 0x1000 : w == "b" ? 0x2000 : w == "x" ? 0x4000 : w == "y" ? 0x8000 : w == "lb" ? 0x0100
              : w == "rb" ? 0x0200 : w == "up" ? 0x0001 : w == "down" ? 0x0002 : w == "left" ? 0x0004
              : w == "right" ? 0x0008 : w == "ls" ? 0x0040 : w == "rs" ? 0x0080 : w == "back" ? 0x0020 : 0;
      if (w == "lt") p[6] = 0xFF, script_triggers = true;
      if (w == "rt") p[7] = 0xFF, script_triggers = true;
    }
    ScriptKeys(keys_down, keys_now);
    const uint16_t b = uint16_t(p[4] << 8 | p[5]) | held;
    p[4] = uint8_t(b >> 8), p[5] = uint8_t(b);
    ++packet;
    // The script's presses are the controller's (the HUD's prompts, the switch notice and the rumble): its triggers too
    // (17 Dec 2026: a scripted rt alone never made the controller the device in use again).
    if (held || script_triggers) bf1943::NoteMatchDevice(false);
  }
  // BF_DEV_PADLOG=1 (tests): each change of the buttons, triggers or left stick the game gets, on foot or seated
  // (the keyboard's mappings; the right stick is left out, the mouse moves it all the time in a vehicle).
  {
    static const bool padlog = std::getenv("BF_DEV_PADLOG") != nullptr;
    static uint8_t logged[8] = {};
    if (padlog && std::memcmp(logged, p + 4, 8)) {
      std::memcpy(logged, p + 4, 8);
      REXLOG_INFO("BF pad: buttons {:04X} lt {} rt {} lx {} ly {} ({})", uint16_t(p[4] << 8 | p[5]), p[6], p[7],
                  int16_t(p[8] << 8 | p[9]), int16_t(p[10] << 8 | p[11]),
                  bf1943::LocalSeated(base) ? "seated" : bf1943::LocalOnFoot() ? "on foot" : "neither");
    }
  }
#endif
  if (press != last) ++packet, last = press;
  const uint32_t n = (uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]) + packet;
  p[0] = uint8_t(n >> 24);
  p[1] = uint8_t(n >> 16);
  p[2] = uint8_t(n >> 8);
  p[3] = uint8_t(n);
}
