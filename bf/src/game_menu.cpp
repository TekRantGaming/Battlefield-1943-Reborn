// Our main menu inside the running game, King Kong style (TekRantGaming, 4 Nov 2026; mockups in runs\mockups). Since 5 Nov
// (TekRantGaming: "Launcher is the main menu > click join server > game loads into the server instantly skipping its main
// menu and everything else") it is the main menu, over BF's own menu scene. Since 7 Nov (TekRantGaming: no bare menu over
// the films, and BF's own loading screens) it opens only once BF's online menu is up: the game's films and title are
// its own, the player presses Start, and the driver (auto_join.cpp) signs in under BF's own dialogs. A join covers BF's
// menu while the driver picks the server there, then BF's own loading screen, Loading complete and spawn screen
// (the class pick) are the player's. In a match the pause menu is drawn over the game. Pages:
// main (Play online, Server browser, Settings, Quit), the server browser (the backend's live list, Join), settings
// (frame rate, fullscreen; saved in <user>\bf1943-settings.txt) and the joining screen while the driver walks BF's
// menus into the picked server. Its own input: player 1's pad (the game gets an empty pad meanwhile), the
// keyboard (arrows, Enter, Esc) and the mouse.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <ctime>
#include <cctype>
#include <condition_variable>
#include <cmath>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <tuple>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>
#include <rex/cvar.h>
#include <rex/input/mnk/mnk_input_driver.h>  // the controller page: the keyboard's share of the pad (GameMenuPadRaw)
#include <rex/logging.h>
#include <rex/system/kernel_state.h>  // the achievements (AchievementsPage)
#include <rex/ui/display_mode.h>  // DesktopPixelsAnyTime (StartPicture)
#include <rex/ui/imgui_dialog.h>
#include <rex/ui/window.h>
#include <bf/reborn/christmas_host.h>  // ours: the Christmas event in a match of this PC
#include <bf/reborn/pad_in_hand.h>  // ours: the kind of controller on Linux (ClassifyPadPress)
#include <bf/reborn/pointer.h>      // ours: the mouse's arrow while a controller is used
#include <bf/reborn/player_file.h>  // ours: the settings file is whole or as it was
#include <bf/reborn/scripted_run.h>  // ours: a test opens no dialog of the system
#include <bf/reborn/rush_menu.h>     // ours: Rush in the menus and on the pause map
#include <bf/reborn/event_countdown.h>
#include <bf/reborn/next_level.h>
#include <bf/reborn/menu_scene.h>    // ours: the main menu's live picture (MenuSceneTick)
#include <bf/reborn/split_screen.h>  // ours: two players, each with a game of their own (SplitScreenTick)
#include <bf/reborn/start_guard.h>  // ours: a start without the overlays of other programs (OverlaysTick)
#include <bf/reborn/upscaler_files.h>  // ours: the upscalers' libraries beside the program
#if defined(BF_DEV_TOOLS)
#include <SDL3/SDL.h>  // the tests' mouse side buttons, pushed into the window's own SDL queue
#endif

#include <native_x_renderer/native_x_renderer.h>
#include <bf/reborn/resting_menu.h>  // ours: nobody is at the PC

#include "account_key.h"
#include "input_device.h"  // the device in use: the switch notice, the rumble (input_device.cpp)
#include "compat/cvar_bridge.h"
#include "audio_devices.h"
#include "mnk_actions.h"  // native keyboard and mouse: the action map's rows and their seeding
#include "voiceover_audio.h"  // the first start's narrator (game_menu_voiceover.inc)
#include "capture_points.h"
#include "colour_vision.h"  // the colour vision palette in our own maps (game_menu_map.inc)
#include "ctf.h"
#include <bf/reborn/air_levels.h>  // ours
#include <bf/reborn/arran.h>  // ours
#include <bf/reborn/large_conquest.h>  // ours
#include <bf/reborn/ctf_places.h>  // ours
#include <bf/reborn/media/decoders.h>  // ours: what EXTRAS plays
#include <bf/reborn/media/film.h>
#include <bf/reborn/media/pictures.h>
#include <bf/reborn/media/tune.h>
#include "clan_tags.h"
#include "display_modes.h"
#include "player_limits.h"
#include "game_install.h"
#include "achievement_toast.h"  // the achievement popup, the pictures (game_menu_progress.inc)
#include "reborn_achievements.h"  // Reborn's own achievements (NoteRebornAchievements)
#include "lang.h"
#include "launcher_kit.h"
#include "level_build.h"  // ours: the four maps' folders and names (MapOfLevel)
#include "level_variants.h"  // ours: the maps that this PC makes for itself (menu/made_maps.inc)
#include <bf/reborn/rush.h>  // ours: what the server said of its level
#include "private_match.h"
#include "benchmark.h"
#include "benchmark_report.h"
#include "regions.h"
#include "vehicle_binds.h"  // each vehicle kind's keys (game_menu_controls.inc)
#include "scope_pip.h"
#include "career_book.h"
#include "careers.h"
#include "round_medals.h"
#include "server_list.h"
#include "projects_art.h"
#include "steam_shortcut.h"
#include "comms.h"
#include "squads_ui.h"
#include "voice_mute.h"  // the scoreboard's voice mute
#include "scoreboard_ping.h"  // the scoreboards' ping (bars and ms), and the far server warning's limit
#include "discord_presence.h"
#include "custom_maps.h"
#include "world_sync.h"
#include "port/weather_presets.h"  // the weather's presets by category (WeatherSphere, MIT OR Apache-2.0)
#include "player_name.h"
#include "text_filter.h"
#include "changelog.h"
#include "http.h"            // the video tutorial's logo and thumbnail (game_menu_tutorial.inc)
#include "news.h"
#include "news_video.h"
#include "picture_decode.h"
#include "paste_keys.h"  // Ctrl+V and Shift+Insert, the clipboard (the name page, Direct connect)
#include "diagnostics.h"  // Settings > Diagnostics (DiagnosticsRows); the log's scene (NotePresence)
#include "seat_info.h"    // the log's scene: in a vehicle or not
#include "report.h"  // Report an issue (game_menu_report.inc)
#include "run_logs.h"  // the logs folder: the join's and the settings' lines
#include "update.h"
#include "hardware_info.h"  // the recommended settings for this PC (recommended_settings.h)

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <shlobj.h>  // ours: SHGetKnownFolderPath (BrowseKnownFolder)
#else
#include <dlfcn.h>
#include <unistd.h>  // fork and exec for the desktop's link opener (OpenUrl)
#include <SDL3/SDL.h>  // the launcher's controller read on Linux (HostPad): SDL, the runtime's own input backend
#endif

REXCVAR_DEFINE_BOOL(bf_launcher, true, "BF1943", "Our menu in place of BF's main menu (false: the original menus)");
REXCVAR_DEFINE_STRING(bf_button_prompts, "auto", "BF1943/Controls",
                      "Our menus' button hints: auto, xbox360, xbox_series, ps3, ps5, steam_deck, keyboard (ps2 reads as ps3)");
REXCVAR_DEFINE_STRING(bf_backend_registry, "", "BF1943",
                      "The backend's server list (host:port); empty: bf_online_host's, port 18250");
REXCVAR_DEFINE_STRING(bf_online_host, "127.0.0.1", "BF1943",
                      "The main backend players log in to and get the server list from (an address or a name)");
REXCVAR_DEFINE_STRING(bf_player_name, "", "BF1943",
                      "The name other players see (empty: the one saved in bf1943-settings.txt, made at the first start)");
// King Kong's Upscaler mode (TekRantGaming, 11 Nov 2026, v0.2.1: AMD FSR 1 and NVIDIA NIS "exactly" as King Kong has them): how
// many pixels the game draws before the upscaler (native_x_renderer_scaling fsr or nis) scales them to the screen.
REXCVAR_DEFINE_DOUBLE(bf_render_scale, 100.0, "BF1943",
                      "Render resolution in percent of the display's (50 to 150), with the Upscaler off: under 100 the "
                      "picture is drawn smaller and scaled up, over 100 larger and scaled down (supersampling). Never "
                      "below 720 lines");
// The Upscaling section (13 Nov 2026: "FSR, DLSS, XeSS, TAA should have their own section for Upscaling, and if
// enabled, they follow their own sharpness slider and disable other anti-aliasing options"): the temporal upscaler
// and its mode, and the antialiasing of the finished picture for when there is none. ApplyUpscaler makes the
// renderer's one setting (native_x_renderer_antialiasing) of them.
REXCVAR_DEFINE_BOOL(bf_wheel_bindable, false, "BF1943/Controls",
                    "The mouse wheel presses what the bindings name it for (WheelUp, WheelDown among a binding's keys); "
                    "false, as before the bindings had mouse columns: Toggle Weapon on foot");
REXCVAR_DEFINE_INT32(bf_menu_max_fps, 60, "BF1943",
                     "The launcher's pages before the game runs, at this many frames a second at most (0: no limit)");
REXCVAR_DEFINE_INT32(bf_menu_idle_fps, 30, "BF1943",
                     "The launcher's pages before the game runs, after 10 s without input (0: as bf_menu_max_fps)");
REXCVAR_DEFINE_STRING(bf_temporal, "off", "BF1943",
                      "The temporal upscaler: off, fsr (AMD FSR 3.1), xess (Intel XeSS), dlss (NVIDIA DLSS) or taa (the "
                      "renderer's own); fsr4 (AMD FSR 4) is no longer offered and becomes fsr");
REXCVAR_DEFINE_STRING(bf_temporal_mode, "quality", "BF1943",
                      "The temporal upscaler's mode: native (antialiasing at the display's resolution), "
                      "ultra_quality_plus and ultra_quality (Intel XeSS only), quality, "
                      "balanced, performance or ultra_performance");
REXCVAR_DEFINE_STRING(bf_post_aa, "", "BF1943",
                      "Antialiasing without a temporal upscaler: off, fxaa, smaa_low to smaa_ultra, cmaa or cmaa_ultra "
                      "(empty: the renderer's own setting as the start found it)");
REXCVAR_DEFINE_STRING(bf_upscaler_mode, "quality", "BF1943",
                      "With AMD FSR 1 or NVIDIA NIS (native_x_renderer_scaling): native, quality, balanced or "
                      "performance, the game drawn at the screen's size divided by 1, 1.5, 1.7 or 2 (never below 720p); "
                      "read at the start")
    .allowed({"native", "quality", "balanced", "performance"});
REXCVAR_DECLARE(bool, bf_unlock_fps);  // frame_rate.cpp
REXCVAR_DECLARE(bool, bf_flag_letters);  // capture_points.cpp: letters in the capture point flags (Enhancements)
REXCVAR_DECLARE(bool, server);         // server_mode.cpp: a dedicated server has no menu
REXCVAR_DECLARE(int32_t, bf_log_runs);  // run_logs.cpp: how many runs' logs the logs folder keeps
REXCVAR_DECLARE(bool, bf_scoreboard_ping);  // voice_mute.cpp: the scoreboards show players' pings
REXCVAR_DECLARE(bool, bf_weather_categories);  // gm_host.cpp: the weather by category and preset (13 Dec 2026)
REXCVAR_DECLARE(std::string, cache_root);  // the runtime's: the shader cache's folder (empty: user\cache)
REXCVAR_DECLARE(double, bf_max_fps);
REXCVAR_DECLARE(bool, native_x_renderer);  // NativeXRenderer: its own shader storage is made before the first draw
REXCVAR_DECLARE(bool, native_x_renderer_fill_screen);  // NativeXRenderer: ultrawide fill (Aspect ratio row)

void SetFrameRate(double fps);  // frame_rate.cpp

namespace bf1943 {
void SwitchOnlineBackend(const std::string& host);  // online_services.cpp: another backend, the game signs in again
bool OnlineBackendReady();                          // signed in again since the last switch
void SignInOnlineAgain(const char* why);            // ours: signed in anew at the same address
bool OnlineConnected();                             // ours: the connection to Theater stands
bool JoinStandsStill();                             // ours: auto_join.cpp, the game says nothing to a join
bool GameDialogsOpen();                             // auto_join.cpp: one of the game's dialogs is up
void CloseGameDialog();                             // auto_join.cpp: A for it

namespace {
// The menu's clock, in seconds: Dear ImGui's time inside a frame, as before. SDK v0.11+ makes the UI system's ImGui
// context current only while it builds a frame, and some of the menu's work runs outside one (the launcher's start,
// shader preparation after an update: ImGui::GetTime() read through a null context there, a crash at every first start
// after an update; the port's Linux client, 25 Nov 2026). Outside a frame: the steady clock, at the offset the last
// frame saw, so the timers keep one time base.
double MenuTime() {
  static std::atomic<double> offset{0.0};
  const double steady =
      std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
  if (ImGui::GetCurrentContext()) {
    const double imgui = ImGui::GetTime();
    offset.store(imgui - steady, std::memory_order_relaxed);
    return imgui;
  }
  return steady + offset.load(std::memory_order_relaxed);
}
}  // namespace

// The real Steam and Discord marks on the launcher's cards (TekRantGaming, 11 Nov 2026; King Kong's, Simple Icons, CC0).
namespace {
#include "discord_icon.inc"
#include "steam_icon.inc"
}  // namespace

// The upscaler modes (King Kong's launcher.cpp kUpscalerModes and settings.cpp RenderPresets): the screen's size over
// the drawn size. King Kong rounds the drawn size to its renderer's 720p steps; NativeXRenderer draws any size (D157).
struct UpscalerModeInfo {
  const char* value;
  const char* label;
  double ratio;
};
constexpr UpscalerModeInfo kUpscalerModes[] = {
    {"native", N_("Native"), 1.0}, {"quality", N_("Quality"), 1.5}, {"balanced", N_("Balanced"), 1.7}, {"performance", N_("Performance"), 2.0}};
double UpscalerRatio(const std::string& mode) {
  for (const auto& m : kUpscalerModes)
    if (mode == m.value) return m.ratio;
  return 1.5;  // the setting's default, Quality
}
// What NativeXRenderer draws for an output (renderer.cpp, D37 and D157): the game's 1280x720 at the largest scale that
// fits the output, divided by the ratio, at least 1.
// With Fill screen (native_x_renderer_fill_screen, 0.4.0) a screen of another shape gets the game's width times the
// screen's aspect over 16:9 (per axis scales, renderer.cpp's fill).
std::pair<int, int> DrawnSizeFor(int out_w, int out_h, double ratio) {
  const double w = double(std::max(out_w, 1)), h = double(std::max(out_h, 1));
  const double factor = REXCVAR_GET(native_x_renderer_fill_screen) && std::fabs((w / h) / (16.0 / 9.0) - 1.0) > 0.01
                            ? (w / h) / (16.0 / 9.0)
                            : 1.0;
  const double fit = std::min(w / (1280.0 * factor), h / 720.0);
  const double scale = std::max(1.0, fit / std::max(ratio, 1.0));
  return {int(std::lround(1280.0 * factor * scale)), int(std::lround(720.0 * scale))};
}
// Graphics presets (TekRantGaming, 12 Nov 2026: "graphic presets Potato, low, medium, high, ultra all with appropriate
// presets for players"): the Graphics page's settings that cost frame time. Low, Medium and High are the auto detect's
// slow, middle and fast tiers (TierSettings): Medium is the GTX 1060 or RX 580 at 1080p and 60 FPS, High an RTX 2060 or
// 3060 and up. Potato is below Low for integrated graphics (no antialiasing, no texture filtering), Ultra every setting
// at its most (since 0.4.8 with the upscaler on at Quality, as every preset). A setting a preset leaves out stays
// the player's: the look's own (AO strength, sharpness), AO's and GI's quality where they are off, HD textures above
// Low (they need a pack imported; Potato and Low turn them off for the graphics memory). Ultra's GI distance is Far:
// the most the menus offer (TekRantGaming, 13 Nov 2026: Full is the F8 panel's only).
struct GraphicsPreset {
  const char* name;
  std::vector<std::pair<const char*, const char*>> settings;
};
// The presets' upscaler, and a new install's: AMD FSR 1; on macOS Apple MetalFX, Apple's own for its GPUs (FSR 1 is
// still offered there, and runs as before).
#if defined(__APPLE__)
constexpr const char* kPresetUpscaler = "metalfx";
#else
constexpr const char* kPresetUpscaler = "fsr";
#endif
// A preset's temporal upscaler: the best this GPU runs (BestTemporal), put in when the preset is applied.
constexpr const char* kBestTemporal = "best";
// Whether the temporal upscalers (AMD FSR 3.1, Intel XeSS, NVIDIA DLSS, the renderer's TAA) and frame generation are
// offered. The history of the switch is at TemporalFallback below.
// 18 Dec 2026 (TekRantGaming, 0.4.8.12: "remove temporal upscalers from this branch. It's still not ready. Don't delete
// the work, as we'll attempt to continue it for the next hotfix"): off again. Every piece of the work stays in the code
// and the renderer (NativeXRenderer D801 to D843) and comes back by setting this true; with it false:
//  - the Upscaling section's Upscaler, Upscaler mode, Upscaler sharpness and Frame generation rows are not shown;
//  - the renderer never asks the vendors' libraries (native_x_renderer_check_temporal, native_x_renderer_xess_device);
//  - every saved choice of one becomes Off (TemporalFallback), once moved to AMD FSR 1 at the same drawn size
//    (DropTemporalUpscalers);
//  - the Medium, High and Ultra presets draw with AMD FSR 1 at Quality, as every preset did up to 0.4.8.11 (below);
//  - the packages leave the vendors' libraries out (tools/make_packages.ps1, tools/check_package.ps1 and
//    tools/linux/build_appimage.sh read this line: keep its form "inline constexpr bool kTemporalUpscalers = ...;").
inline constexpr bool kTemporalUpscalers = true;
// The Medium, High and Ultra presets' upscaling: with the temporal upscalers, the best of them this GPU runs (the
// spatial upscaler then Bilinear, the display's resolution); without them, AMD FSR 1 as Potato and Low.
// Ours, 28 Dec 2026 (TekRantGaming: off by default, AMD FSR 1 stays the standard): no preset takes a temporal upscaler, a
// player who wants one chooses it. 29 Dec 2026 (TekRantGaming: "when the temporal stuff is working correctly, it's planned
// to have them turned on automatically"): High and Ultra take AMD FSR 3.1 at Performance where that is at least as fast
// as AMD FSR 1 at Quality and the better picture, a picture from 4K up (UpscalerPays); all others stay on AMD FSR 1.
constexpr const char* kPresetTemporal = "off";
constexpr const char* kPresetTemporalMode = "bf_upscaler_mode";
constexpr const char* kPresetScaling = kPresetUpscaler;
const std::vector<GraphicsPreset>& GraphicsPresets() {
  // 0.4.8 (TekRantGaming, 26 Nov 2026: "graphic settings on by default on all presets"): every preset has the spatial
  // upscaler on, AMD FSR 1 at Quality (NVIDIA NIS stands in where this GPU is an NVIDIA card that runs it:
  // PresetValueMatches, ApplyGraphicsPreset, NoteNisSupport), Ultra too; Soft shadows and SSR reflections on High and
  // Ultra only. Transparent edges, Animation smoothing, HUD scale and Storm shake are the same on every preset, so
  // they are defaults instead (NewInstallDefaults, install_defaults 7) and a preset leaves the player's choice alone.
  // Since hotfix 0.4.8.1 (install_defaults 9) Transparent edges is Smooth and Animation smoothing off on every preset and
  // for everyone (0.4.8 had Original, install_defaults 8).
  // opt-win (14 Dec 2026): Ultra's antialiasing is bf_post_aa as the others' (13 Nov's rename from
  // native_x_renderer_antialiasing missed it; ApplyUpscaler rewrites that from bf_post_aa, so Potato then Ultra left the
  // picture without antialiasing while the row said Ultra).
  // opt-win (14 Dec 2026, TekRantGaming: "yes give fast clouds to low", after the main session's yes for Potato): Fast
  // clouds (native_x_renderer_cloud_checkerboard) on Potato and Low (the auto detect's slow tier), the presets that
  // trade looks for speed (the clouds' march about halved; ROG Ally storm at Low 34.3 -> 39.1 FPS), and off on Medium
  // to Ultra, so Low then Medium gives back the full clouds. A stock Potato or Low from before has it on once
  // (fast_clouds_potato, NewInstallDefaults).
  // The settings cleanup (16 Dec 2026; TekRantGaming: "our presets. Need to be better as well, as right now they haven't
  // been updated in a very long time", and their answers that day): Medium and up draw with the best temporal upscaler
  // this GPU runs at Quality ("best": NVIDIA DLSS on an RTX card, Intel XeSS on Intel graphics, AMD FSR 3.1 on any
  // other; BestTemporal), Potato and Low keep AMD FSR 1 at Quality. Frame generation off in every preset (an option of
  // its own). The settings added since the presets were last made are in them now: Reflections (the setting the row
  // sets, native_x_renderer_reflection_mode; the presets still set the old native_x_renderer_reflections, which the
  // renderer stops reading once the row has saved the new one), Sun rays, MSAA, Detail distance, the AO's resolution.
  // Transparent edges and Animation smoothing stay out (27 Nov 2026 ruling: Smooth and off for every player, at any
  // preset). Effects on from Medium where cheap (6 Nov 2026 ruling). Measured on an RTX 4070 Ti at 3200x1800 (Wake,
  // a palm grove held, runs pf_old and pf_new; docs/SETTINGS-LAYOUT.md); no GTX 1060 to time Medium on.
  // The presets before this (0.4.8 to 0.4.8.11) are kPresets0481 below: a player still on one of them unchanged moves
  // to its new one once (presets_v2, NewInstallDefaults).
  static const std::vector<GraphicsPreset> kPresets = {
      {N_("Potato"),
       {{"bf_temporal", "off"}, {"bf_post_aa", "off"}, {"native_x_renderer_scaling", kPresetUpscaler},
        {"bf_upscaler_mode", "quality"}, {"native_x_renderer_frame_generation", "false"},
        {"native_x_renderer_shadow_scale", "0.000000"}, {"anisotropic_override", "0"}, {"native_ao_mode", "0"},
        {"native_gi_mode", "0"}, {"native_x_renderer_hd_textures", "false"}, {"native_x_renderer_soft_shadows", "off"},
        {"native_x_renderer_reflection_mode", "0"}, {"native_x_renderer_sun_rays", "0"},
        {"native_x_renderer_cloud_checkerboard", "true"}, {"native_x_renderer_msaa", "1"}, {"bf_lod_distance", "1.000000"}}},
      {N_("Low"),
       {{"bf_temporal", "off"}, {"bf_post_aa", "fxaa"}, {"native_x_renderer_scaling", kPresetUpscaler},
        {"bf_upscaler_mode", "quality"}, {"native_x_renderer_frame_generation", "false"},
        {"native_x_renderer_shadow_scale", "0.000000"}, {"anisotropic_override", "2"}, {"native_ao_mode", "0"},
        {"native_gi_mode", "0"}, {"native_x_renderer_hd_textures", "false"}, {"native_x_renderer_soft_shadows", "off"},
        {"native_x_renderer_reflection_mode", "0"}, {"native_x_renderer_sun_rays", "0"},
        {"native_x_renderer_cloud_checkerboard", "true"}, {"native_x_renderer_msaa", "1"}, {"bf_lod_distance", "1.000000"}}},
      {N_("Medium"),
       {{"bf_temporal", kPresetTemporal}, {kPresetTemporalMode, "quality"}, {"bf_post_aa", "fxaa"},
        {"native_x_renderer_scaling", kPresetScaling}, {"native_x_renderer_frame_generation", "false"},
        {"native_x_renderer_shadow_scale", "0.000000"}, {"anisotropic_override", "4"}, {"native_ao_mode", "1"},
        {"native_ao_samples", "1"}, {"native_ao_quality", "half"}, {"native_gi_mode", "1"}, {"native_gi_quality", "1"},
        {"native_gi_distance", "1"}, {"native_x_renderer_soft_shadows", "off"}, {"native_x_renderer_reflection_mode", "1"},
        {"native_x_renderer_sun_rays", "1"}, {"native_x_renderer_cloud_checkerboard", "false"},
        {"native_x_renderer_msaa", "1"}, {"bf_lod_distance", "1.000000"}}},
      {N_("High"),
       {{"bf_temporal", kBestTemporal}, {kPresetTemporalMode, "quality"}, {"bf_post_aa", "fxaa"},
        {"native_x_renderer_scaling", kPresetScaling}, {"native_x_renderer_frame_generation", "false"},
        {"native_x_renderer_shadow_scale", "2.000000"}, {"anisotropic_override", "5"}, {"native_ao_mode", "1"},
        {"native_ao_samples", "2"}, {"native_ao_quality", "auto"}, {"native_gi_mode", "1"}, {"native_gi_quality", "2"},
        {"native_gi_distance", "2"}, {"native_x_renderer_soft_shadows", "soft"}, {"native_x_renderer_reflection_mode", "1"},
        {"native_x_renderer_sun_rays", "1"}, {"native_x_renderer_cloud_checkerboard", "false"},
        {"native_x_renderer_msaa", "1"}, {"bf_lod_distance", "2.000000"}}},
      {N_("Ultra"),
       {{"bf_temporal", kBestTemporal}, {kPresetTemporalMode, "quality"}, {"bf_post_aa", "fxaa"},
        {"native_x_renderer_scaling", kPresetScaling}, {"native_x_renderer_frame_generation", "false"},
        {"native_x_renderer_shadow_scale", "4.000000"}, {"anisotropic_override", "5"}, {"native_ao_mode", "1"},
        {"native_ao_samples", "3"}, {"native_ao_quality", "full"}, {"native_gi_mode", "1"}, {"native_gi_quality", "3"},
        {"native_gi_distance", "3"}, {"native_x_renderer_soft_shadows", "soft"}, {"native_x_renderer_reflection_mode", "1"},
        {"native_x_renderer_sun_rays", "1"}, {"native_x_renderer_cloud_checkerboard", "false"},
        {"native_x_renderer_msaa", "1"}, {"bf_lod_distance", "4.000000"}}},
  };
  return kPresets;
}
// The presets of 0.4.8 to 0.4.8.11 (GraphicsPresets before the settings cleanup): a player still on one of them, every
// setting as it set them, moves to its new one once (presets_v2, NewInstallDefaults).
const std::vector<GraphicsPreset>& GraphicsPresets0481() {
  static const std::vector<GraphicsPreset> kPresets0481 = {
      {N_("Potato"),
       {{"bf_post_aa", "off"}, {"native_x_renderer_scaling", kPresetUpscaler}, {"bf_upscaler_mode", "quality"},
        {"native_x_renderer_shadow_scale", "0.000000"}, {"anisotropic_override", "0"}, {"native_ao_mode", "0"},
        {"native_gi_mode", "0"}, {"native_x_renderer_hd_textures", "false"},
        {"native_x_renderer_soft_shadows", "off"}, {"native_x_renderer_reflections", "false"},
        {"native_x_renderer_cloud_checkerboard", "true"}}},
      {N_("Low"),
       {{"bf_post_aa", "fxaa"}, {"native_x_renderer_scaling", kPresetUpscaler}, {"bf_upscaler_mode", "quality"},
        {"native_x_renderer_shadow_scale", "0.000000"}, {"anisotropic_override", "2"}, {"native_ao_mode", "0"},
        {"native_gi_mode", "0"}, {"native_x_renderer_hd_textures", "false"},
        {"native_x_renderer_soft_shadows", "off"}, {"native_x_renderer_reflections", "false"},
        {"native_x_renderer_cloud_checkerboard", "true"}}},
      {N_("Medium"),
       {{"bf_post_aa", "fxaa"}, {"native_x_renderer_scaling", kPresetUpscaler}, {"bf_upscaler_mode", "quality"},
        {"native_x_renderer_shadow_scale", "0.000000"}, {"anisotropic_override", "4"}, {"native_ao_mode", "1"},
        {"native_ao_samples", "1"}, {"native_gi_mode", "1"}, {"native_gi_quality", "1"}, {"native_gi_distance", "1"},
        {"native_x_renderer_soft_shadows", "off"},
        {"native_x_renderer_reflections", "false"}, {"native_x_renderer_cloud_checkerboard", "false"}}},
      {N_("High"),
       {{"bf_post_aa", "fxaa"}, {"native_x_renderer_scaling", kPresetUpscaler}, {"bf_upscaler_mode", "quality"},
        {"native_x_renderer_shadow_scale", "2.000000"}, {"anisotropic_override", "5"}, {"native_ao_mode", "1"},
        {"native_ao_samples", "2"}, {"native_gi_mode", "1"}, {"native_gi_quality", "2"}, {"native_gi_distance", "2"},
        {"native_x_renderer_soft_shadows", "soft"},
        {"native_x_renderer_reflections", "true"}, {"native_x_renderer_cloud_checkerboard", "false"}}},
      {N_("Ultra"),
       {{"bf_post_aa", "fxaa"}, {"native_x_renderer_scaling", kPresetUpscaler}, {"bf_upscaler_mode", "quality"},
        {"native_x_renderer_shadow_scale", "4.000000"}, {"anisotropic_override", "5"}, {"native_ao_mode", "1"},
        {"native_ao_samples", "3"}, {"native_gi_mode", "1"}, {"native_gi_quality", "3"}, {"native_gi_distance", "3"},
        {"native_x_renderer_soft_shadows", "soft"},
        {"native_x_renderer_reflections", "true"}, {"native_x_renderer_cloud_checkerboard", "false"}}},
  };
  return kPresets0481;
}
// The best temporal upscaler this GPU runs, for a preset's kBestTemporal (the settings cleanup, 16 Dec 2026): NVIDIA
// DLSS where it runs (an RTX card), Intel XeSS on Intel graphics, AMD FSR 3.1 on any other; `supported` is the
// renderer's answer as kept (temporal_support, ",fsr,xess,dlss,taa,"), `gpu` its name (temporal_support_gpu). Before
// the first answer: AMD FSR 3.1 (it runs on every GPU the game does), and `*guessed` is set, so the answer can put
// the best one in its place (NoteTemporalSupport). None of the three: Off (the preset's spatial row then Off too: the
// display's resolution).
// Since the recommended settings (17 Dec 2026): the table's upscaler for this GPU first, where it runs
// (bf/hardware/recommended-settings.txt's upscaler lines: NVIDIA DLSS on RTX cards, Intel XeSS on Arc cards and
// Lunar Lake, AMD FSR 3.1 on every other, so Intel graphics without XMX cores take FSR 3.1), when `gpu` is the GPU
// the start found (the renderer names it as Vulkan does).
std::string BestTemporal(const std::string& supported, const std::string& gpu, bool* guessed = nullptr) {
  // Ours: what is told before the menus is Off, always. The screen and the upscalers of this GPU are known in the main
  // menu, and there it is chosen (UpscalerItself).
  (void)supported, (void)gpu;
  if (guessed) *guessed = false;
  return "off";
}
// A setting's value as a preset has it: "2" and "2.000000" are the same, and NVIDIA NIS stands in for AMD FSR 1 (the
// upscaler the player picked stays: ApplyGraphicsPreset).
bool PresetValueMatches(const std::string& name, const std::string& now, const std::string& want) {
  if (now == want) return true;
  // kBestTemporal: any of the three temporal upscalers (the best on this GPU when the preset was chosen; one the
  // player picked instead is still the preset's kind, as NIS is for FSR 1).
  // Ours: and Off, since the screen decides it and not the preset.
  if (want == kBestTemporal) return now == "off" || now == "dlss" || now == "xess" || now == "fsr" || now == "fsr4";
  if (name == "native_x_renderer_scaling" && want == "fsr" && now == "nis") return true;
  // The upscaler's mode is the screen's, not the preset's (the recommended settings, D1506): a bigger screen takes
  // Balanced or Performance for the same preset (recommended_settings.h), and that is still the preset.
  if ((name == "bf_temporal_mode" || name == "bf_upscaler_mode") && want == "quality")
    return now == "balanced" || now == "performance";
  char* e1 = nullptr;
  char* e2 = nullptr;
  const double a = std::strtod(now.c_str(), &e1), b = std::strtod(want.c_str(), &e2);
  return !now.empty() && !want.empty() && !*e1 && !*e2 && a == b;
}
// The sharpness for the upscaler Off (the settings file's, else the command line's or the renderer's default), as the
// start found it and the menu's Sharpness row changes it.
std::string g_plain_sharpness = "-1";
// The Upscaler (King Kong's, TekRantGaming 11 Nov 2026) into the renderer's settings, which it reads when it starts. The game
// draws at the display's resolution (TekRantGaming, 11 Nov 2026: no Render resolution row; "I want that resolution to match the
// render resolution", King Kong's Native): the largest 16:9 picture the screen or window holds, never above it. With
// AMD FSR 1 or NVIDIA NIS, that divided by the Upscaler mode's ratio (never below 720p, NativeXRenderer D157), and the
// upscaler sharpens as AMD and NVIDIA made it (RCAS at 0.2 stops, NIS at 0.5: King Kong offers no sharpness for them).
// NIS where this GPU was found not to run it (`nis_support` "0", the settings' last answer, D158) is FSR 1. Called at
// the start (ApplyStartupDisplaySettings) and when the menu's rows change before the game runs (Play takes them).
// 13 Nov 2026: with a temporal upscaler (bf_temporal) the renderer's antialiasing is that upscaler in its mode, the
// spatial upscaler is off and so is the sharpening at presenting (the temporal one has its own:
// native_x_renderer_upscaler_sharpness); without one, the antialiasing is the finished picture's (bf_post_aa).
// The temporal upscalers this GPU runs (14 Nov 2026, TekRantGaming: "all the upscalers that are offered only appear as
// an option in the game if the user has a valid vendor that supports each version"): the renderer's answer at the last
// start, kept in the settings as ",fsr,xess,dlss," (",fsr4," before 0.4.3) (those that run; TAA runs everywhere). Empty: not known yet.
// A choice this GPU does not run: anything else Off. FSR 4 is no longer offered at all (14 Nov 2026, TekRantGaming:
// "remove fsr 4", 0.4.3): a choice of it becomes FSR 3.1 where that runs (or before the first answer), else Off.
// 14 Nov 2026 (TekRantGaming, 0.4.4: "removes all temporal upscalers from the game u can keep fsr 1 and nvidia nis"):
// no temporal upscaler was offered, every choice of one became Off (the rows gone, kTemporalUpscalers false).
// 17 Nov 2026 (TekRantGaming: the upscalers done properly, FSR 3 only, Native by default): back. AMD FSR 3.1, Intel XeSS
// and NVIDIA DLSS only where this GPU runs them, as each vendor's own check answers; FSR 4 stays out (0.4.3). The
// vendors' libraries are asked once per GPU, not at every start: the answer is kept with the GPU's name
// (temporal_support, temporal_support_gpu) and asked again only when the GPU changes (NoteTemporalSupport); the chosen
// upscaler's own library is loaded only when it runs.
// 18 Dec 2026 (0.4.8.12): off again until the next hotfix (kTemporalUpscalers, defined above the presets).
std::string TemporalFallback(const std::string& t, const std::string& supported) {
  if (!kTemporalUpscalers) return "off";
  // Ours: AMD FSR 4 where AMD's library says so, else FSR 3.1. No TAA: our renderer has none of its own.
  if (t == "taa") return "off";
  if (t != "off" && bf::reborn::upscalers_with_files("," + t + ",", bf::reborn::upscaler_files()) == ",none,") return "off";
  if (supported.empty() || supported == ",?," || t == "off" || supported.find("," + t + ",") != std::string::npos) return t;
  if (t == "fsr4" && supported.find(",fsr,") != std::string::npos) return "fsr";
  return "off";
}
bool TemporalUpscalerOn() {
  const std::string t = rex::cvar::GetFlagByName("bf_temporal");
  return t == "fsr4" || t == "fsr" || t == "dlss" || t == "xess" || t == "taa";
}
void ApplyUpscaler(bool log, const std::string& nis_support) {
  const bool temporal = TemporalUpscalerOn();
  // Ours: the spatial upscaler that a temporal one stands in for comes back when that is off again.
  static std::string spatial;
  if (const std::string now = rex::cvar::GetFlagByName("native_x_renderer_scaling"); !temporal) {
    if (!spatial.empty() && now == "bilinear") rex::cvar::SetFlagByName("native_x_renderer_scaling", spatial);
    spatial.clear();
  } else if (now != "bilinear") {
    spatial = now;
  }
  if (temporal) {
    const std::string t = rex::cvar::GetFlagByName("bf_temporal");
    std::string mode = rex::cvar::GetFlagByName("bf_temporal_mode");
    // Intel XeSS's two modes above Quality are XeSS's own; another upscaler takes Quality for them.
    if ((mode == "ultra_quality_plus" || mode == "ultra_quality") && t != "xess") mode = "quality";
    if (mode != "quality" && mode != "balanced" && mode != "performance" && mode != "ultra_performance" &&
        mode != "ultra_quality_plus" && mode != "ultra_quality")
      mode = "native";
    const std::string name = t == "taa"    ? std::string("taa")  // at the display's resolution only
                             : t == "dlss" ? (mode == "native" ? std::string("dlaa") : "dlss_" + mode)
                                           : t + "_" + mode;
    rex::cvar::SetFlagByName("native_x_renderer_antialiasing", name);
    rex::cvar::SetFlagByName("native_x_renderer_scaling", "bilinear");
    if (log) REXLOG_INFO("BF upscaler: temporal, {} (its own sharpening; no other antialiasing)", name);
  } else {
    std::string aa = rex::cvar::GetFlagByName("bf_post_aa");
    if (aa != "off" && aa != "fxaa" && aa.rfind("smaa", 0) != 0 && aa.rfind("cmaa", 0) != 0) aa = "fxaa";
    rex::cvar::SetFlagByName("native_x_renderer_antialiasing", aa);
  }
  struct AfterAll {  // the temporal upscaler sharpens: none at presenting, whatever the rows below set
    bool temporal;
    ~AfterAll() {
      // (not our TAA: it has none of its own, the Sharpness row's stays)
      if (temporal && rex::cvar::GetFlagByName("bf_temporal") != "taa")
        rex::cvar::SetFlagByName("native_x_renderer_sharpness", "0");
    }
  } after{temporal};
  std::string scaling = rex::cvar::GetFlagByName("native_x_renderer_scaling");
  if (!REXCVAR_GET(server)) rex::cvar::SetFlagByName("native_x_renderer_check_nis", "true");  // D158, for the menu
  rex::cvar::SetFlagByName("native_x_renderer_resolution_scale", "0");  // the display's resolution
  if (scaling == "nis" && nis_support == "0") {
    rex::cvar::SetFlagByName("native_x_renderer_scaling", "fsr");
    if (log) REXLOG_INFO("BF upscaler: NVIDIA NIS does not run on this GPU (its last start found): AMD FSR 1 instead");
    scaling = "fsr";
  }
#if !defined(__APPLE__)
  if (scaling == "metalfx") {  // Apple MetalFX is macOS's (settings brought from a Mac)
    rex::cvar::SetFlagByName("native_x_renderer_scaling", "fsr");
    scaling = "fsr";
  }
#endif
  if (scaling == "fsr" || scaling == "nis" || scaling == "metalfx") {
    const std::string mode = rex::cvar::GetFlagByName("bf_upscaler_mode");
    const double ratio = UpscalerRatio(mode);
    rex::cvar::SetFlagByName("native_x_renderer_upscale_ratio", fmt::format("{:.6f}", ratio));
    rex::cvar::SetFlagByName("native_x_renderer_sharpness", "-1");
    if (log)
      REXLOG_INFO("BF upscaler: {} at {} (the display's size over {:.1f}, never below 720p), its own sharpening",
                  scaling == "fsr" ? "AMD FSR 1" : scaling == "nis" ? "NVIDIA NIS" : "Apple MetalFX", mode, ratio);
    return;
  }
  if (scaling != "bilinear") rex::cvar::SetFlagByName("native_x_renderer_scaling", "bilinear");
  // Render resolution (13 Nov 2026: "set at 100% on a slider that can be increased to 150%, and decreased to 50%"):
  // the display's size times the percentage, as the renderer's ratio (the size divided by it: 2 for 50%, 0.667 for
  // 150%). 100%: none.
  const double percent = std::clamp(REXCVAR_GET(bf_render_scale), 50.0, 150.0);
  const bool scaled = std::fabs(percent - 100.0) > 0.5;
  rex::cvar::SetFlagByName("native_x_renderer_upscale_ratio", scaled ? fmt::format("{:.6f}", 100.0 / percent) : "0");
  rex::cvar::SetFlagByName("native_x_renderer_sharpness", g_plain_sharpness);
  if (log)
    REXLOG_INFO("BF upscaler: Off, the game drawn at {:.0f}% of the display's resolution{}", percent,
                scaled ? " (never below 720 lines)" : "");
}
#if defined(BF_DEV_TOOLS)
const auto g_dev_began = std::chrono::steady_clock::now();  // the process start, for test scripts
#endif

// ---- which controller is in use, for the automatic button prompts (TekRantGaming, 8 Nov evening: like King Kong's launcher,
// the pictures of the controller in the player's hands, the manual choice kept). A press the game saw that no Xbox
// (XInput) controller made came from another kind: which kind, from the controllers Windows lists (Sony's maker ID
// 054C: PlayStation; Valve's 28DE: Steam Deck). Read here, not from the runtime (its device names are private).
namespace {
std::atomic<int> g_pad_family{0};    // 0 Xbox, 1 PlayStation, 2 Steam Deck
std::atomic<int> g_hid_family{0};    // the non Xbox kind connected, from the last scan
std::atomic<bool> g_hid_scanning{false};
std::atomic<double> g_hid_scanned_at{-100.0};

double FamilyClock() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

#if defined(_WIN32)
// The kinds of controller Windows lists now (setupapi, loaded when first needed): 1 a Sony one, 2 a Valve one.
int ScanHidFamily() {
  using GetDevs = void*(WINAPI*)(const GUID*, const wchar_t*, HWND, DWORD);
  using EnumIf = BOOL(WINAPI*)(void*, void*, const GUID*, DWORD, void*);
  using GetPath = BOOL(WINAPI*)(void*, void*, void*, DWORD, DWORD*, void*);
  using Destroy = BOOL(WINAPI*)(void*);
  static HMODULE m = LoadLibraryA("setupapi.dll");
  if (!m) return 0;
  static auto get = reinterpret_cast<GetDevs>(GetProcAddress(m, "SetupDiGetClassDevsW"));
  static auto next = reinterpret_cast<EnumIf>(GetProcAddress(m, "SetupDiEnumDeviceInterfaces"));
  static auto path = reinterpret_cast<GetPath>(GetProcAddress(m, "SetupDiGetDeviceInterfaceDetailW"));
  static auto done = reinterpret_cast<Destroy>(GetProcAddress(m, "SetupDiDestroyDeviceInfoList"));
  if (!get || !next || !path || !done) return 0;
  static const GUID kHid = {0x4D1E55B2, 0xF16F, 0x11CF, {0x88, 0xCB, 0x00, 0x11, 0x11, 0x00, 0x00, 0x30}};
  void* set = get(&kHid, nullptr, nullptr, 0x2 | 0x10);  // DIGCF_PRESENT | DIGCF_DEVICEINTERFACE
  if (!set || set == INVALID_HANDLE_VALUE) return 0;
  int found = 0;
  struct {
    DWORD size;
    GUID cls;
    DWORD flags;
    ULONG_PTR reserved;
  } iface{};
  for (DWORD i = 0; i < 256; ++i) {
    iface.size = sizeof(iface);
    if (!next(set, nullptr, &kHid, i, &iface)) break;
    alignas(8) unsigned char buffer[1024];
    *reinterpret_cast<DWORD*>(buffer) = sizeof(void*) == 8 ? 8 : 6;  // cbSize of SP_DEVICE_INTERFACE_DETAIL_DATA_W
    if (!path(set, &iface, buffer, sizeof(buffer), nullptr, nullptr)) continue;
    std::wstring p(reinterpret_cast<const wchar_t*>(buffer + 4));
    for (auto& c : p) c = wchar_t(towlower(c));
    if (p.find(L"vid_054c") != std::wstring::npos) found = 1;
    else if (p.find(L"vid_28de") != std::wstring::npos && found == 0) found = 2;
  }
  done(set);
  return found;
}

// Whether an Xbox (XInput) controller holds a button or trigger now.
bool XInputPressed() {
  using GetStateFn = DWORD(WINAPI*)(DWORD, void*);
  static const GetStateFn get_state = [] {
    HMODULE m = LoadLibraryA("xinput1_4.dll");
    if (!m) m = LoadLibraryA("xinput9_1_0.dll");
    return m ? reinterpret_cast<GetStateFn>(GetProcAddress(m, "XInputGetState")) : nullptr;
  }();
  // Ours: in a split screen Windows' own numbers say nothing of whose a controller is.
  if (bf::reborn::split_screen::first() || bf::reborn::split_screen::second()) return false;
  if (!get_state) return false;
  for (DWORD i = 0; i < 4; ++i) {
    struct {
      DWORD packet;
      WORD buttons;
      BYTE lt, rt;
      SHORT lx, ly, rx, ry;
    } st{};
    if (get_state(i, &st) != 0) continue;
    if (st.buttons || st.lt > 30 || st.rt > 30 || std::abs(st.lx) > 16000 || std::abs(st.ly) > 16000) return true;
  }
  return false;
}
#endif

// A controller press was seen (by the game's read, or the launcher's own XInput read): which kind made it.
void ClassifyPadPress(bool from_xinput) {
#if defined(_WIN32)
  const bool split = bf::reborn::split_screen::first() || bf::reborn::split_screen::second();
  const double now = FamilyClock();
  if (!split && now - g_hid_scanned_at.load() > 3.0 && !g_hid_scanning.exchange(true)) {
    g_hid_scanned_at = now;
    std::thread([] {
      g_hid_family = ScanHidFamily();
      g_hid_scanning = false;
    }).detach();
  }
  const int family = split ? bf::reborn::pad_in_hand(g_pad_family.load())  // ours: as SDL tells it of this game's own controllers
                     : from_xinput || XInputPressed() ? 0 : g_hid_family.load();
#else
  // Ours: on Linux too, as SDL tells it. The release shows an Xbox controller's pictures there, whatever the player holds.
  const int family = bf::reborn::pad_in_hand(g_pad_family.load());
#endif
  if (family != g_pad_family.exchange(family))
    REXLOG_INFO("BF prompts: the controller in use is {}", family == 1 ? "a PlayStation one" : family == 2 ? "a Steam Deck" : "an Xbox one");
}
}  // namespace

// For the automatic prompts (launcher_kit.cpp, hud_glyphs.cpp): the set of the controller in use.
std::string PadFamily() {
  const int f = g_pad_family.load();
  return f == 1 ? "ps5" : f == 2 ? "steam_deck" : "xbox_series";
}


std::filesystem::path ExecutableDir();  // shader_prep.cpp: the folder of bf1943.exe
std::string LoadedLevelFolder();        // shader_prep.cpp: the level the game has loaded (wake_island_s...)
bool LevelVariantLoaded();              // level_variants.cpp: that level is a variant (a custom map)
std::string MapPictureFolder(const std::string& folder);  // level_variants.cpp: a variant's or custom map's base level
std::string MapPictureFolder(const std::string& folder);
std::string LastLevelFolder();          // level_variants.cpp: the folder of the level loaded last
std::atomic<bool> g_level_is_made{false};  // ours: somebody waits for a level that this PC makes (menu/made_maps.inc)
const char* MapIconsFileName();         // shader_prep.cpp: the pause menu map's icons in cache\extracted\minimap
void PlayMenuMusic(const std::filesystem::path& wav, bool on, float track_gain = 1.0f);  // game_music.cpp
// game_music.cpp: the menu music's file, the game's own or (Christmas) ZALIAS's Holiday Mayhem; empty while being made
std::filesystem::path MenuMusicFile(const std::filesystem::path& user_dir, const std::filesystem::path& game_wav,
                                    bool christmas, float& track_gain);
void SetMusicGain(float gain);  // game_music.cpp: the menu music's and the startup cards' gain
void SetGameAudioMuted(bool muted);  // audio_settings.cpp: the game's own sound silent while our menus show
void PlaySoundOnce(const std::filesystem::path& wav);
// game_music.cpp: the original menus' sounds (0 scroll, 1 tick, 2 forward, 3 back), and the game's own kept quiet
// while ours show.
void PlayMenuSound(const std::filesystem::path& dir, int which, float gain, const char* why);
void SetMenuOwnsUiSound(bool ours);
}  // namespace bf1943
// The map editor as an application of its own (TekRantGaming, 19 Nov 2026: "this is meant to be a standalone
// application"): its package's bf1943.toml sets this. Straight to the editor's home (its start window) after the game's
// files and shaders: no setup pages, Home, news, music or update check; its match is a LAN match whose own server
// answers the sign in (lan_backend.cpp), so it needs no backend; leaving the match starts it again at its home.
namespace bf1943 {
bool EditorApp() { return false; }
void OpenMapEditorHome();  // map_editor.cpp (map_editor_stub.cpp): its start window, as the editor app's home
void MapEditorKeepWork();  // map_editor.cpp (stub): unsaved changes kept as the map's autosave (leaving its match)
}  // namespace bf1943
#if defined(BF_DEV_TOOLS)
REXCVAR_DEFINE_BOOL(bf_dev_auto_host, false, "BF1943",
                    "Tests (BF_AUTO_JOIN=1): host our Custom Match at the main menu");
REXCVAR_DEFINE_STRING(bf_dev_auto_editor, "", "BF1943",
                      "Tests (BF_AUTO_JOIN=1): open the map editor's own match on this map at the main menu (wake, "
                      "guadalcanal, iwo, coral or custom:<id>)");
namespace bf1943 {
bool StartMapEditor(const std::string& map_key, const std::string& title, std::string* why);  // map_editor.cpp
}
REXCVAR_DEFINE_STRING(bf_dev_auto_direct, "", "BF1943",
                      "Tests (BF_AUTO_JOIN=1): join this address by Direct connect at the main menu");
#endif
// The benchmark from the command line (docs/BENCHMARK.md "For builds and automation"): started once the main menu is
// up, never saved in the settings file. In every build (release too): scripts and players run it unattended.
REXCVAR_DEFINE_STRING(bf_benchmark, "", "BF1943",
                      "Run the benchmark once the main menu is up: full, classic, reborn, settings or features (empty: no)");
REXCVAR_DEFINE_INT32(bf_benchmark_passes, 1, "BF1943", "The benchmark's passes from the command line (1 to 5)");
REXCVAR_DEFINE_BOOL(bf_benchmark_quit, false, "BF1943", "Quit the game once the benchmark's report is written");
REXCVAR_DEFINE_STRING(bf_benchmark_out, "", "BF1943", "The benchmark's report folder (empty: user/benchmarks/<time>)");
REXCVAR_DEFINE_BOOL(bf_benchmark_features, false, "BF1943",
                    "The benchmark's Feature cost after the full run, from the command line (about 3 minutes more)");
REXCVAR_DEFINE_BOOL(bf_benchmark_keep_limit, false, "BF1943",
                    "The benchmark from the command line keeps the frame limit and VSync");
REXCVAR_DEFINE_BOOL(bf_dev_no_auto_join, false, "BF1943",
                    "Tests: no automatic Quick Match on our main menu (one client of two stays there)");
namespace bf1943 {
void StopSounds();
void StartAutoJoin(const std::string& server);  // auto_join.cpp
void StartTutorial();  // auto_join.cpp: the game's own tutorial
void NotePlayedLevel(const std::string& title);  // pipeline_upload.cpp: the levels sent with the pipelines
bool BfFontReady(const std::filesystem::path& game_dir, const std::filesystem::path& user_dir);  // bf_font.cpp
float BfTextWidth(const std::string& text, float cap);
void BfText(ImDrawList* d, ImVec2 top_left, float cap, ImU32 color, const std::string& text);
void BfText(ImDrawList* d, ImVec2 top_left, float cap, ImU32 color, const std::string& text, ImU32 edge);
void BfFontDebug(ImDrawList* d);
// bf_list_shot.cpp: BF's own lists (0 its main menu's, 1 its pause's), copied from the window once.
bool BfListShotTake(int list);
bool BfListShotReady(int list);
bool BfListShotLoad(int list);                      // a copy kept from an earlier start, if there is one for this size
bool BfListShotShowing(int list, int row);          // BF's own list on screen now, `row` selected
int BfListShotSelectedRow(int list);                // BF's own list on screen now: its selected row, or -1
void BfListShotSetDir(const std::filesystem::path& dir);
void BfListShotBar(int list, ImDrawList* d, ImVec2 a, ImVec2 b, bool selected);
void BfListShotLetters(int list, ImDrawList* d, ImVec2 a, ImVec2 b, int bf_row, ImU32 color, ImU32 edge);
bool BfListShotLabel(int list, ImDrawList* d, ImVec2 a, ImVec2 b, const std::string& text, ImU32 color, ImU32 edge);
void BfPaper(ImDrawList* d, ImVec2 a, ImVec2 b, float strength);
void RunPauseAction(int action);
void PressBf(const std::vector<uint16_t>& presses);  // auto_join.cpp: BF's own buttons, one after another
void PressBfTimed(const std::vector<std::pair<double, uint16_t>>& presses);  // each after its own wait (s)
bool BfPressesDone();
constexpr uint16_t kPadA = 0x1000, kPadB = 0x2000, kPadDown = 0x0002, kPadUp = 0x0001, kPadStart = 0x0010;
int MenuDriverStage();
bool MenuDriverCutOff();  // ours
bool InMatch();  // auto_join.cpp: the driver's in game stage
bool SquadColourChosen(uint8_t (&rgb)[3]);  // squad_colors.cpp: the Squad colour chosen (false: Radar green)
bool PlayerColourChosen(uint8_t (&rgb)[3]);  // squad_colors.cpp: the same for the player's own arrow
bool LevelReady();
uint64_t LevelLoadCount();  // auto_join.cpp: levels loaded so far in this run
void PressStartForPlayer();  // auto_join.cpp
void MarkExitChosen();
void DropFailedJoin();  // ours, auto_join.cpp: back from a join that did not go through
void LeaveMatch();  // auto_join.cpp: Exit Game, the game's own command (doExitLevel)
void LeaveWhenLoaded();  // auto_join.cpp: Exit Game as soon as the level loading now is loaded
void SuicideNow();  // the game's own suicide command
void ApplyLodDistance();  // frame_rate.cpp: the level of detail's distance written to the game's settings
std::string SmgSightTuneText();                                 // fov.cpp: the SMG's sight tuning, for the screen
std::string SmgSightTuneGun(double v[6]);                       // fov.cpp: the SMG held now and its values
void SmgSightTuneSet(const double v[6], bool reset);            // fov.cpp: its values set
extern std::atomic<bool> g_smg_tune_hold;                       // fov.cpp: the aim held for the pause menu's sliders
bool SmgSightTakeSave(std::string& name, std::string& value);  // fov.cpp: a tuned value to save
#if defined(BF_INTERNAL_TOOLS)
bool CtfHoldTuneShown();                                       // ctf_pose.cpp: the flag hold sliders' values
int CtfHoldTuneCount();
void CtfHoldTuneGet(double* v);
void CtfHoldTuneSet(const double* v, bool reset);
#endif
void GameCommand(const std::string& name, const std::string& args);  // auto_join.cpp: a command as the game's menu sends it
std::map<std::string, std::pair<int, double>> TakeScoreEvents();  // auto_join.cpp: the HUD's score events
bool LevelLoaded();
bool LocalOnFoot();  // look.cpp: the soldier's on foot camera ran in the last frames
double NextLevelLoads();     // ours, auto_join.cpp: the server's next level loads, for so many seconds; or -1
bool GameDialogsOpen();
bool LoadingScreenShown();  // auto_join.cpp: the level's loading screen is up after a join's load began

void NameChosen(const std::string& name);  // below: the name the player chose on the first start, in use at once
bool PollNameCheck(bool abandon);           // below: the backend's answer to a chosen name, applied once it is in
int64_t LastGuestPresentMs();               // frame_rate.cpp: when the game last presented a frame (steady ms)
// Protect your name (account_key.h): what the latest name check said, for the menu.
struct AccountNews {
  bool any = false, protected_name = false, other_owner = false;
  bool team_name = false;  // the name asked for is kept for the team (server/plasma.py TEAM_OWNERS)
  std::string name;        // the name the backend gave
  std::string progress;  // the account's progress (score|seconds|captures|stats|achievements), to take back
};
void SetAccount(const std::string& code, const std::string& name);  // below: the recovery code and its name
AccountNews TakeAccountNews();                                       // below: once each, from the name check
bool SignedRegistryRequest(const std::string& code, const std::string& op, const std::string& fields, std::string& reply,
                           const std::string& to = {});              // below; to: another backend (host:port)
std::string CareerCodeFor(const std::string& name);                  // below
uint32_t OnlinePlayerId();                                           // live_layers.cpp
void SendCareerVoucher(const std::string& registry);                 // below
void StopCareerVoucher();                                            // below
int CareerCounts();                                                  // below
const std::string& PlayerName();                                     // live_layers.cpp: the name played under
bool ShadersAfterUpdate();                  // below: the shaders are prepared again after an update
bool ShadersPreparedAtStart();              // below: this version's shaders were prepared before: no shader page
const char* BfVersion();                    // pipeline_upload.cpp

// Whether BF may sign in behind the launcher's pages (auto_join.cpp): a name was chosen and the backend answered.
std::atomic<bool>& LauncherWalks() {
  static std::atomic<bool> walks{false};
  return walks;
}

namespace {

namespace fs = std::filesystem;

std::atomic<bool> g_escape_press{false};  // the keyboard's Esc with our menu closed (TakeEscapePress)
// BF's own menu screen's last "couch" call (auto_join.cpp; steady clock ticks, 0: never): it comes about once a second
// while BF's pause or a screen under it is up, never in play.
std::atomic<int64_t> g_game_menu_signal_at{0};
double SecondsSinceGameMenuSignal() {
  const int64_t at = g_game_menu_signal_at.load(std::memory_order_relaxed);
  if (!at) return 1e9;
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch() -
                                       std::chrono::steady_clock::duration(at))
      .count();
}

constexpr ImU32 kGold = IM_COL32(214, 170, 92, 255), kCream = IM_COL32(234, 226, 208, 255);
constexpr ImU32 kText = IM_COL32(232, 232, 228, 255), kDim = IM_COL32(150, 152, 156, 255);
constexpr ImU32 kDark = IM_COL32(20, 22, 26, 255), kLine = IM_COL32(46, 50, 56, 255);
constexpr ImU32 kGreen = IM_COL32(120, 200, 120, 255);
// BF's own menus (TekRantGaming's pick, 6 Nov 2026: "Original, extended"), measured from screenshots of the original main
// menu and pause menu (runs origmenu1, origpause3): grey bars on the main menu, white ones in the pause, the selected
// one olive green; dialogs are a black title bar over paper; button hints are black tags.
constexpr ImU32 kBfPaper = IM_COL32(236, 235, 230, 255), kBfInk = IM_COL32(13, 13, 13, 255);
constexpr ImU32 kBfGreen = IM_COL32(85, 112, 59, 255), kBfGreenInk = IM_COL32(181, 181, 180, 255);
// BF's rows (runs origmenu3 and origpause2, sampled): the main menu's grey white paper and the pause's lighter one,
// opaque (BF's own list is under ours); the lines between rows near black, two pixels at 1800 lines.
constexpr ImU32 kBfMainBar = IM_COL32(216, 219, 220, 255), kBfPauseBar = IM_COL32(226, 232, 232, 255);
constexpr ImU32 kBfLine = IM_COL32(22, 22, 22, 255);
constexpr ImU32 kBfWhiteBar = IM_COL32(238, 238, 234, 255), kBfGreyBar = IM_COL32(140, 143, 147, 240);
constexpr ImU32 kBfEdge = IM_COL32(112, 112, 110, 255), kBfBlack = IM_COL32(12, 12, 12, 255);
constexpr ImU32 kBfFaint = IM_COL32(118, 116, 110, 255), kBfRed = IM_COL32(150, 36, 28, 255);

struct Fonts {
  ImFont* title = nullptr;   // Bahnschrift, the big BATTLEFIELD
  ImFont* header = nullptr;  // Bahnschrift, spaced capitals
  ImFont* item = nullptr;    // Segoe UI, menu rows
  ImFont* body = nullptr;    // Segoe UI, help and hints
  ImFont* bold = nullptr;    // Segoe UI Semibold
  ImFont* bf = nullptr;      // Oswald Bold (bin\fonts): BF's own menu lettering's look, its lists and titles
  ImFont* bf_med = nullptr;  // Oswald Medium: the settings' rows and help
} g_fonts;

// ---- settings: key = value lines

struct Settings {
  fs::path path;
  std::map<std::string, std::string> values;
  bool held = false;  // the file is there and could not be read: never written over with what a new player has
  void Load() {
    std::string text;
    held = bf::reborn::read_player_file(path, text) == bf::reborn::PlayerFile::held;
    std::istringstream f(text);
    std::string line;
    while (std::getline(f, line)) {
      const size_t eq = line.find('=');
      if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
      auto trim = [](std::string s) {
        s.erase(0, s.find_first_not_of(" \t"));
        s.erase(s.find_last_not_of(" \t\r") + 1);
        return s;
      };
      values[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
  }
  void Save() const {
    if (held) return;
    std::string text = "# Battlefield 1943 PC settings (our menu)\n";
    for (const auto& [k, v] : values) text += k + " = " + v + "\n";
    bf::reborn::save_player_file(path, text);
  }
  std::string Get(const std::string& k, const std::string& def) const {
    auto it = values.find(k);
    return it == values.end() ? def : it->second;
  }
};

// ---- the menu

// kSetup to kAllSet: the first time setup's pages 1 to 9 (game_menu_launcher.inc); kHome on every later start; kMain
// BF's own online menu with our list (Play); kPause in a match.
enum class Page {
  kIntro,  // the startup cards with the logo music (IntroPage), at every launch
  kStats,  // our Stats (StatsPage), from the main menu
  kMedals,  // the original's postcards and stamps, weapons and vehicles (MedalsPage), from Stats
  kOldStats,  // adding a record of the original game to Classic (OldStatsPage), from Stats and the setup
  kAchievements,  // our Achievements (AchievementsPage), from the main menu
  kUnlockables,   // our Unlockables (UnlockablesPage), from the main menu: what is unlocked, and worn or not
  kLeaderboards,  // our Leaderboards (LeaderboardsPage), from the main menu and the pause
  kFriends,  // our Join Match With Friends (FriendsPage), from the main menu
  kScoreboard,  // our Scoreboard (ScoreboardPage), from the pause
  kPrivateMatch,  // our Create Private Match (PrivateMatchPage), from the main menu
  kExtras,        // ours: films, a gallery, the music, the story (bf/reborn/menu/extras_page.inc)
  kOffline,       // ours: matches against bots, one press away (bf/reborn/menu/offline_page.inc)
  kHelp,          // our Help (HelpPage): the game's tutorial, its controls, the credits
  kSplitScreen,   // ours: two players on this PC (bf/reborn/menu/split_screen_page.inc)
  kControls,      // the game's controller layouts (ControlsPage), from Help and the pause
  kCredits,       // the credits (CreditsPage), from Help
  kSetup, kName, kShaders, kMain, kServers, kSettings, kJoining, kPause, kLeaving,
  kSetupSettings, kPrompts, kVoice, kAllSet, kHome, kProjects, kReport, kStarting, kUpdate,
  kLanguage,  // the first start's language page, before the game files (LanguagePage, game_menu_language.inc)
  kEditorHome,  // the map editor app's home (EditorHomePage): our backdrop under the editor's start window
  kBenchmark,         // the benchmark's choices and Start (BenchmarkPage, game_menu_benchmark.inc)
  kBenchmarkResults   // a run's results and its comparison (BenchmarkResultsPage)
};

#if defined(_WIN32)
// The first start's pickers: the player's package file, or a folder (a console drive's, or an unpacked game). Each
// picker is owned by our window (`owner`, its HWND): in front of it, and the focus back to it when the picker closes
// (GameMenu::Pick).
// UTF-8 (our translated text, lang.h) as Windows' UTF-16.
std::wstring Wide(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  std::wstring w(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
  return w;
}
// A file dialog's filter: (shown name, pattern) pairs, each ended by a NUL, the list by another.
std::wstring Filter(std::initializer_list<std::pair<std::string, const wchar_t*>> parts) {
  std::wstring f;
  for (const auto& [name, pattern] : parts) f += Wide(name), f += L'\0', f += pattern, f += L'\0';
  return f + L'\0';
}
// ours: the PC's drives for our own list of files ("C:", its name), without those that are empty, as card readers are.
std::vector<std::pair<fs::path, std::string>> BrowseDrives() {
  std::vector<std::pair<fs::path, std::string>> out;
  DWORD before = 0;
  SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &before);  // no box of Windows about an empty drive
  const DWORD there = GetLogicalDrives();
  for (int i = 0; i < 26; ++i) {
    if (!(there >> i & 1)) continue;
    const wchar_t root[] = {wchar_t(L'A' + i), L':', L'\\', 0};
    const UINT type = GetDriveTypeW(root);
    if (type == DRIVE_UNKNOWN || type == DRIVE_NO_ROOT_DIR) continue;
    wchar_t name[MAX_PATH + 1] = L"";
    // A drive in the network is not asked: one that is away would hold the page up.
    if (type != DRIVE_REMOTE && !GetVolumeInformationW(root, name, MAX_PATH + 1, nullptr, nullptr, nullptr, nullptr, 0)) continue;
    std::string label = {char('A' + i), ':'};
    if (*name) label += "   " + fs::path(name).string();
    out.push_back({fs::path(root), std::move(label)});
  }
  SetThreadErrorMode(before, nullptr);
  return out;
}
fs::path BrowseKnownFolder(int which) {  // 0 the player's own folder, 1 Downloads, 2 Desktop, also where they were moved to
  PWSTR text = nullptr;
  fs::path out;
  if (SUCCEEDED(SHGetKnownFolderPath(which == 0 ? FOLDERID_Profile : which == 1 ? FOLDERID_Downloads : FOLDERID_Desktop, 0, nullptr, &text))) out = text;
  CoTaskMemFree(text);
  return out;
}
// What Windows itself keeps out of sight ($Recycle.Bin). Not "Content": a console hides that folder on its own drives, and the
// game is in it.
bool BrowseLeavesOut(const fs::path& path) {
  constexpr DWORD kBoth = FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM;
  const DWORD a = GetFileAttributesW(path.c_str());
  return a != INVALID_FILE_ATTRIBUTES && (a & kBoth) == kBoth && _wcsicmp(path.filename().c_str(), L"Content") != 0;
}
fs::path BrowseForPackage(void* owner) {
  wchar_t file[MAX_PATH] = L"";
  OPENFILENAMEW ofn{};
  ofn.lStructSize = sizeof(ofn);
  ofn.hwndOwner = static_cast<HWND>(owner);
  const std::wstring filter = Filter({{TR("Battlefield 1943 package (any file)"), L"*.*"},
                                      {TR("Unpacked game (default.xex)"), L"default.xex"}});
  const std::wstring title = Wide(TR("Select your Battlefield 1943 package (in 5841097E\\000D0000)"));
  ofn.lpstrFilter = filter.c_str();
  ofn.lpstrFile = file;
  ofn.nMaxFile = MAX_PATH;
  ofn.lpstrTitle = title.c_str();
  ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
  return GetOpenFileNameW(&ofn) ? fs::path(file) : fs::path();
}
fs::path BrowseForFolder(void* owner) {
  fs::path out;
  IFileOpenDialog* dialog = nullptr;
  if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    dialog->SetTitle(Wide(TR("Select the folder that holds your Battlefield 1943")).c_str());
    if (SUCCEEDED(dialog->Show(static_cast<HWND>(owner)))) {
      IShellItem* item = nullptr;
      if (SUCCEEDED(dialog->GetResult(&item))) {
        PWSTR path = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) out = path, CoTaskMemFree(path);
        item->Release();
      }
    }
    dialog->Release();
  }
  return out;
}
// The HD texture pack's file (Settings > Graphics > Import HD texture pack).
fs::path BrowseForHdPack(void* owner) {
  wchar_t file[MAX_PATH] = L"";
  OPENFILENAMEW ofn{};
  ofn.lStructSize = sizeof(ofn);
  ofn.hwndOwner = static_cast<HWND>(owner);
  const std::wstring filter = Filter({{TR("Battlefield 1943 Reborn HD texture pack (*.bfhd)"), L"*.bfhd"},
                                      {TR("Any file"), L"*.*"}});
  const std::wstring title = Wide(TR("Select the HD texture pack"));
  ofn.lpstrFilter = filter.c_str();
  ofn.lpstrFile = file;
  ofn.nMaxFile = MAX_PATH;
  ofn.lpstrTitle = title.c_str();
  ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
  return GetOpenFileNameW(&ofn) ? fs::path(file) : fs::path();
}
#else
fs::path BrowseForPackage(void*) { return {}; }
fs::path BrowseForFolder(void*) { return {}; }
fs::path BrowseForHdPack(void*) { return {}; }
#endif

// Where an imported HD texture pack is kept (bf1943_app.h gives it to the renderer at the start).
fs::path HdPackPath(const fs::path& user_dir) { return user_dir / "hd" / "bf1943-hd.bfhd"; }

// The GPU plugin's shader storage progress (rex_gpu_shader_storage_progress, our SDK copy's rexgpu-xenos and
// rexgpu-bfnative): the pipelines made from the storage at start, which the shader screen shows. Null with a
// plugin that has no such export.
struct ShaderProgress {
  uint32_t queued = 0, done = 0, loading = 0, finished = 0;
};
using ShaderProgressFn = void (*)(uint32_t*, uint32_t*, uint32_t*, uint32_t*);
ShaderProgressFn FindShaderProgress() {
  return nullptr;  // no plugin: our renderer's own is native_x_renderer::StorageProgress
}

struct Input {
  bool up = false, down = false, left = false, right = false, accept = false, back = false;
  bool prev_tab = false, next_tab = false;  // LB and RB (Q and E): the settings' tabs
  bool x = false, y = false, start = false, view = false;  // the launcher's pages (F, R, P and Tab on the keyboard)
  bool page_up = false, page_down = false;  // LT and RT (Page Up and Page Down): a long list a page at a time
};

class GameMenu final : public rex::ui::ImGuiDialog {
 public:
  GameMenu(rex::ui::ImGuiDrawer* drawer, fs::path settings_path, std::function<void(bool)> fullscreen,
           std::function<void()> quit, std::function<rex::ui::Window*()> window, std::function<fs::path()> game_dir)
      : ImGuiDialog(drawer), fullscreen_(std::move(fullscreen)), quit_(std::move(quit)), window_(std::move(window)),
        game_dir_(std::move(game_dir)) {
    settings_.path = std::move(settings_path);
    settings_.Load();
    // Our menus in the player's language (lang.h): the game's own setting, user_language (1 English when never set).
    {
      const std::string ul = settings_.Get("cvar.user_language", "");
      const int v = ul.empty() ? std::atoi(rex::cvar::GetFlagByName("user_language").c_str()) : std::atoi(ul.c_str());
      lang::SetCurrent(v >= 1 && v <= 6 ? lang::FromGameValue(v) : lang::Lang::kEnglish);
    }
    MigrateInvert041();
    MigrateAirLook048();
    RefreshGameFlipY();
    BfListShotSetDir(settings_.path.parent_path() / "cache" / "extracted");
    kit::SetMenuArtDir(settings_.path.parent_path() / "cache" / "extracted" / "menu");  // the game's own menu art
    // A saved antialiasing mode no longer offered shows as FXAA, which applies (ApplyStartupDisplaySettings).
    if (auto it = settings_.values.find("cvar.native_x_renderer_antialiasing");
        it == settings_.values.end() || (it->second != "off" && it->second != "fxaa"))
      settings_.values["cvar.native_x_renderer_antialiasing"] = "fxaa";
    NoteStartValues();
    ApplyFrameRate();
    open_ = true;  // the launcher is the main menu: shown from the first frame
    // The SDK plugin's storage only runs on the Xenos path (under NativeXRenderer it never finishes); NativeXRenderer
    // reports its own: the stored pipelines (shader_prep.cpp writes them from the player's game files on a first
    // start) made at its first draw (D134).
    shader_progress_ = REXCVAR_GET(native_x_renderer) ? &native_x_renderer::StorageProgress : FindShaderProgress();
    page_ = Page::kShaders;  // until the storage's pipelines are made; then the setup or Home (AfterShaders)
    // Ours: a setup closed half way goes on with the first sheet that has no answer yet (setup_page.inc, FirstBegin).
    // Started again to join a server of the other tick rate (TickPopup, OwnBackendPopup): this run is at it.
    if (const char* tick = std::getenv("BF_JOIN_TICK"); tick && *tick) SetTickRate(std::atoi(tick));
    if (const char* address = std::getenv("BF_JOIN_ADDRESS"); address && *address) tick_join_address_ = address;
    // Started again to join a server on its own backend (OwnBackendPopup): this run is on that backend.
    if (const char* own = std::getenv("BF_OWN_BACKEND"); own && *own) {
      UseOwnBackend(own);
      if (const char* port = std::getenv("BF_OWN_BACKEND_JOIN"); port && *port) own_join_port_ = port;
    }
    // Read once: a later restart of this run (Restart to apply, an update) must not join that server again (the
    // review of pull request 16: the variables were passed on to every restart after).
    for (const char* name : {"BF_JOIN_TICK", "BF_JOIN_ADDRESS", "BF_OWN_BACKEND", "BF_OWN_BACKEND_JOIN"}) {
#if defined(_WIN32)
      _putenv_s(name, "");
#else
      unsetenv(name);
#endif
    }
    // What's new once after an update (King Kong's rule, launcher.cpp: the settings say the launcher has run before
    // and an older version ran last; never on a first install, whose setup's end notes this version). It opens on
    // the main menu once this version's shaders are prepared (WhatsNewTick).
    if (settings_.Get("launcher_setup", "") == "done" && settings_.Get("last_version", "") != BfVersion())
      whats_new_from_ = settings_.Get("last_version", ""), whats_new_pending_ = true;
#if defined(BF_DEV_TOOLS)
    if (!shader_progress_) {  // BF_MENU_PAGE / BF_MENU_TAB at once when there is no shader screen (screenshots)
      DevMenuPage();  // BF_MENU_PAGE / BF_MENU_TAB (screenshots and tests)
    }
#endif
    // The fullscreen mode (Borderless or a Fullscreen resolution) before the window first goes fullscreen; the
    // window mode itself was set before the window opened (ApplyStartupDisplaySettings).
    if (window_ && window_())
      ApplyFullscreenMode(window_(), std::atoi(settings_.Get("monitor", "0").c_str()),
                          settings_.Get("fullscreen_mode", "desktop"));
  }

  // A file picker over our window (TekRantGaming, 10 Nov 2026: picking the game files in the setup, with 0.1.30's exclusive
  // Fullscreen, left the game minimised behind the closed picker, looking crashed; the install itself had finished).
  // An exclusive Fullscreen steps down to Borderless while the picker is open (Windows minimises an exclusive window
  // that loses the focus) and back after; the picker is owned by our window, so the focus comes back to it.
  template <typename Browse>
  fs::path Pick(Browse browse) {
    if (bf::reborn::scripted_run()) {  // it would stand on the screen of whoever uses this PC; BF_DEV_SETUP_PICK picks
      setup_error_ = "A scripted run: the dialog of the system would open here.";
      REXLOG_INFO("BF launcher: a scripted run: the file picker of the system stays shut");
      return {};
    }
    rex::ui::Window* window = window_ ? window_() : nullptr;
    const std::string mode = settings_.Get("fullscreen_mode", "desktop");
    const int monitor = std::atoi(settings_.Get("monitor", "0").c_str());
    const bool exclusive = window && window->IsFullscreen() && ParseDisplayMode(mode).has_value();
    if (exclusive) ApplyFullscreenMode(window, monitor, "desktop");
    const fs::path picked = browse(window ? window->GetNativeWindowHandle() : nullptr);
    if (exclusive) ApplyFullscreenMode(window, monitor, mode);
    REXLOG_INFO("BF launcher: a file picker closed ({}{})", picked.empty() ? "nothing picked" : "picked",
                exclusive ? "; Fullscreen stepped down to Borderless while it was open" : "");
    return picked;
  }

  // The driver reached BF's online menu (or came back to it after a match). A join picked while the game was still
  // starting goes on from here (OnDraw).
  void Show() {
    open_ = true;
    // The game's own options as saved (it starts each run from its defaults): sent from our next draw, as this runs
    // in the menu driver's step, under its lock, which GameCommand takes too.
    const bool first_sign_in = !signed_in_once_;
    if (!signed_in_once_) send_game_settings_ = true;
    signed_in_once_ = true;
    if (page_ == Page::kJoining && !failed_) return;
    // Signed in under the launcher's pages (BF's menu is up behind them): they stay; Play goes on from here.
    if (LauncherPage(page_) && page_ != Page::kStarting) {
      main_cursor_ = 0;
      return;
    }
    // The game's first sign in of the run, while the player is on one of our menu's pages (the first start after an
    // update starts the game behind the shader page, PrepareShadersAtStart, and the player goes on to the server type
    // page, the browser, Stats...): that page stays. It was replaced by the main menu, and a player who had just opened
    // the server browser was put back on the main menu a few seconds later (0.4.8.11 on the ROG Ally, 27 Nov 2026).
    if (first_sign_in && page_ != Page::kStarting && page_ != Page::kShaders && page_ != Page::kMain &&
        page_ != Page::kPause && page_ != Page::kLeaving) {
      main_cursor_ = 0;
      return;
    }
    if (page_ == Page::kStarting) {
      page_ = Page::kMain, row_ = 0, main_cursor_ = 0;
      return;
    }
    // BF's menu reached while the shaders are still being made: the shader screen stays until they are done (its page
    // then goes on to ours).
    if (page_ == Page::kShaders) {
      main_cursor_ = 0;
      return;
    }
    page_ = Page::kMain, row_ = 0, from_pause_ = false, lost_ = false, rp_from_pause_ = false;
    main_cursor_ = 0;  // BF's own list, (re)entered, is on its first row
    // 0.4.2 ("upon exiting a LAN game, the game should reconnect to the master server instead of staying on
    // 127.0.0.1"): a match on a server's own backend is over. The game itself signs in once a run, so the game starts
    // again, on the main servers (OwnBackendLeaveTick, from our draw: this runs under the menu driver's lock).
    if (own_match_joined_ && !own_backend_.empty() && !failed_) own_leave_ = true;
  }
  void ShowLost() { open_ = true, page_ = Page::kLeaving, lost_ = true; }  // the server went away during the match
  void ShowPause() {
    open_ = true, page_ = Page::kPause, pause_row_ = 0, pause_focus_panel_ = false, handing_over_ = -1;
    pause_confirm_ = -1;
    pause_page_ = 0, pause_map_wide_ = true;  // the map first, the whole battle (TekRantGaming, 18 Nov 2026)
    pause_opened_at_ = MenuTime();
  }
  bool open() const { return open_; }
  // For the graphics panel (f8_panel.cpp): the launcher's own pages are up; the settings file.
  bool ShowingLauncher() const { return open_ && LauncherPage(page_); }
  // The shader page is up: nothing else is drawn over it (achievement_toast.cpp waits).
  bool ShowingShaders() const { return open_ && (page_ == Page::kShaders || first_on_); }  // ours: nor over the first start
  bool DrawFit(ImGuiIO& io) { return FitOn() && (FitCover(ImGui::GetForegroundDrawList(), io), true); }  // ours: menu/preset_test.inc
  bool LoadingCovers() const { return open_ && loading_ == Loading::kUp && load_over_ >= 1; }  // ours: menu/loading_page.inc
  void QuitNow() {  // the map editor app's Quit
    REXLOG_INFO("BF map editor app: quit");
    settings_.Save();
    if (quit_) quit_();
  }
  // No input on the launcher's pages for `seconds` (the frame limiter then draws them at bf_menu_idle_fps).
  static int64_t SteadyMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
  }
  bool IdleFor(double seconds) const {
    return SteadyMs() - last_input_ms_.load(std::memory_order_relaxed) > int64_t(seconds * 1000);
  }
  // The launcher's pages before the game sends frames (15 Nov 2026): the window's own loop asks for a new paint after
  // each one and presents at once, so an idle Home page was drawn as fast as the GPU went (measured 19 to 46% of an RTX
  // 4070 Ti, whatever the frame rate setting). Each such frame now waits for its turn: bf_menu_max_fps a second, and
  // bf_menu_idle_fps after 10 s without a key, the mouse or a controller. Once the game sends frames (one in the last
  // 250 ms) they pace the menu, as before.
  void PaceLauncher() {
    const int menu = REXCVAR_GET(bf_menu_max_fps);
    if (menu <= 0 || !ShowingLauncher() || SteadyMs() - LastGuestPresentMs() < 250) return;
    const int idle = REXCVAR_GET(bf_menu_idle_fps);
    const bool idling = idle > 0 && idle < menu && IdleFor(10.0) && bf::reborn::menu_scene::shown() <= 0;  // ours: a picture that moves
    if (idling != launcher_idling_) {
      launcher_idling_ = idling;
      REXLOG_INFO("BF launcher: {}", idling ? fmt::format("idle (no input for 10 s): {} frames a second", idle)
                                            : fmt::format("{} frames a second", menu));
    }
    using Clock = std::chrono::steady_clock;
    const auto period = std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / (idling ? idle : menu)));
    const auto now = Clock::now();
    if (launcher_next_.time_since_epoch().count() == 0 || now > launcher_next_ + period) launcher_next_ = now;
    if (now < launcher_next_) std::this_thread::sleep_for(launcher_next_ - now);
    launcher_next_ += period;
  }
  bool KeyboardLast() const { return device_.load(std::memory_order_relaxed) == Device::kKeyboard; }
  // The game's own Vertical look is Inverted (GstInput Scheme2FlipY; RefreshGameFlipY keeps it), for look.cpp.
  bool GameFlipY() const { return game_flip_y_.load(std::memory_order_relaxed); }
  bool FootFlipY() const { return foot_flip_y_.load(std::memory_order_relaxed); }
  bool FootSouthpaw() const { return foot_southpaw_.load(std::memory_order_relaxed); }
  // In a match with our menu closed (open, TrackDevice decides): the device the player uses, from the game's own pad
  // reads (auto_join.cpp: a press or a push on the controller itself, or a key or mouse button through the keyboard
  // and mouse driver) and the mouse's movement (look.cpp). The prompts in the game's HUD follow it (hud_glyphs.cpp
  // StyleSet, checked twice a second), so a player who picks up the mouse mid match sees keys, and the chosen
  // controller's buttons again as soon as the controller is used (TekRantGaming, 12 Nov 2026).
  void NoteMatchDevice(bool keyboard) {
    input_device::Note(keyboard);  // the notice and the rumble follow the same device (input_device.cpp)
    if (!keyboard) bf::reborn::pointer::controller_used();  // ours
    const Device to = keyboard ? Device::kKeyboard : Device::kPad;
    if (device_.load(std::memory_order_relaxed) == to) return;
    device_.store(to, std::memory_order_relaxed);
    REXLOG_INFO("BF prompts: now the {}'s (in the match)", keyboard ? "keyboard and mouse" : "controller");
  }
  std::string Setting(const std::string& key, const std::string& def) const { return settings_.Get(key, def); }
  void SetSetting(const std::string& key, const std::string& value) {
    settings_.values[key] = value;
    settings_.Save();
  }
  fs::path UserDir() const { return settings_.path.parent_path(); }
  bool passing() {
    std::lock_guard<std::mutex> lock(pad_mutex_);
    return passing_ >= 0;
  }
  // The keys on BF's own page (flash_keys.cpp): they reach it as the UI's own buttons, not through the pad, so the
  // way back is followed from them here (as Pad does for the controller's).
  void PassingKey(uint16_t xinput) {
    std::lock_guard<std::mutex> lock(pad_mutex_);
    if (!open_) Passing(xinput);
  }

  // Player 1's pad, from the game's own pad reads: edges become our input.
  // The controller's whole state, without what the keyboard and mouse gave it (triggers 0 to 255, sticks lx ly rx ry,
  // up positive): the controller page takes the next button or stick from it (CapturePad).
  struct RawPad {
    uint16_t buttons = 0;
    uint8_t lt = 0, rt = 0;
    int16_t axis[4] = {};
  };
  void PadRaw(const RawPad& p) {
    std::lock_guard<std::mutex> lock(pad_mutex_);
    raw_pad_ = p, raw_pad_at_ = std::chrono::steady_clock::now();
  }

  void Pad(uint16_t buttons, int16_t lx, int16_t ly, bool from_game = false) {
    std::lock_guard<std::mutex> lock(pad_mutex_);
    if (from_game) game_pad_at_ = std::chrono::steady_clock::now();
    uint16_t dirs = buttons;
    if (ly > 16000) dirs |= 0x0001;
    if (ly < -16000) dirs |= 0x0002;
    if (lx < -16000) dirs |= 0x0004;
    if (lx > 16000) dirs |= 0x0008;
    const uint16_t pressed = dirs & ~last_pad_;
    last_pad_ = dirs;
    if (!open_) {
      Passing(pressed);
      return;
    }
    pad_.up |= (pressed & 0x0001) != 0;
    pad_.down |= (pressed & 0x0002) != 0;
    pad_.left |= (pressed & 0x0004) != 0;
    pad_.right |= (pressed & 0x0008) != 0;
    pad_.accept |= (pressed & 0x1000) != 0;     // A
    pad_.start |= (pressed & 0x0010) != 0;      // Start (also A on BF's own pages, OnDraw)
    pad_.view |= (pressed & 0x0020) != 0;       // Back (View)
    pad_.back |= (pressed & 0x2000) != 0;       // B
    pad_.x |= (pressed & 0x4000) != 0;          // X
    pad_.y |= (pressed & 0x8000) != 0;          // Y
    pad_.prev_tab |= (pressed & 0x0100) != 0;   // LB
    pad_.next_tab |= (pressed & 0x0200) != 0;   // RB
    if (pressed) pad_pressed_ = true, classify_press_ = from_game ? 1 : 2;
  }

 protected:
#if defined(BF_DEV_TOOLS)
  // BF_MENU_PAGE=<page> (screenshots and tests; the new UI's pages, docs/UI-REVAMP.md): that page at once, with
  // BF_MENU_TAB=<n> its tab (Settings' tab, the setup's settings step). private_match: Custom Match, its MATCH TIME row.
  void DevMenuPage() {
    const char* v = std::getenv("BF_MENU_PAGE");
    if (!v || !*v) return;
    const std::string p = v;
    const char* t = std::getenv("BF_MENU_TAB");
    const int tab = t && *t ? std::atoi(t) : 0;
    row_ = 0, scroll_ = 0;
    if (p == "settings") page_ = Page::kSettings, tab_ = std::clamp(tab, 0, int(kTabCount) - 1), sub_ = kSubNone;
    // graphics_image: Graphics' Upscaling & image page itself (18 Dec 2026: which upscaling rows it shows).
    else if (p == "graphics_image") page_ = Page::kSettings, tab_ = kTabGraphics, sub_ = kSubGfxImage;
    else if (p == "private_match") OpenCustomMatch(), pm_row_ = kPmTimeLimit;  // ours
    else if (p == "offline") OpenOffline();  // ours
    else if (p == "extras") OpenExtras(kRowWatch + std::clamp(tab, 0, 3));  // ours
    else if (p == "stats") page_ = Page::kStats, career_set_ = tab == 1;
    else if (p == "medals") page_ = Page::kMedals, md_tab_ = std::clamp(tab, 0, 3), career_set_ = tab == 3;
    else if (p == "old_stats") OpenOldStats(tab == 1);
    else if (p == "achievements") page_ = Page::kAchievements, ach_scroll_ = 0, ach_from_pause_ = false;
    else if (p == "leaderboards") page_ = Page::kLeaderboards, lb_from_pause_ = false, lb_asked_at_ = -100;
    else if (p == "unlockables") page_ = Page::kUnlockables;
    else if (p == "help") page_ = Page::kHelp, help_row_ = 0;
    else if (p == "split") OpenSplitScreen();
    else if (p == "controls") page_ = Page::kControls;
    else if (p == "credits") page_ = Page::kCredits;
    else if (p == "projects") page_ = Page::kProjects, project_ = 0;
    else if (p == "report") page_ = Page::kReport;
    else if (p == "modes") OpenModes(true);
    else if (p == "servers") OpenBrowser();
    else if (p == "update") page_ = Page::kUpdate;
    else if (p == "files") page_ = Page::kSetup;
    else if (p == "name") page_ = Page::kName;
    else if (p == "news") OpenNews("BF_MENU_PAGE");
    else if (p == "quit") quit_popup_ = true, popup_row_ = 0;
    REXLOG_INFO("BF menu: BF_MENU_PAGE={} tab {}", p, tab);
  }
#endif

  void OnDraw(ImGuiIO& io) override {
    kit::MatchTextToDisplay(io);  // before any of our text this frame (the menus, the chat boxes, the overlays)
    PaceLauncher();
    // Ours: Home and the main menu may be drawn more slowly while nobody is there (bf_menu_rest_fps, frame_rate.cpp), once
    // the game's own menu is up behind them and as long as it loads nothing. Without a server to sign in to the scene
    // stays "starting". A film that plays counts as somebody.
    const std::string_view scene_now = diagnostics::SceneName();
    const bool may_rest = scene_now == "menus" || (scene_now == "starting" && SecondsSinceGameMenuSignal() < 1e8);
    bf::reborn::resting_menu::page(may_rest && open_ && (page_ == Page::kHome || page_ == Page::kMain)
                                       ? int(page_)
                                       : bf::reborn::resting_menu::kNone,
                                   bf::reborn::menu_scene::shown() > 0 ? bf::reborn::resting_menu::Clock::duration(bf::reborn::menu_scene::kRest)
                                                                       : bf::reborn::resting_menu::kAfter);
    if (news::VideoPlaying()) bf::reborn::resting_menu::playing();
    FollowScreenRefresh();
    // The keyboard's Esc in a match with our menu closed opens the pause, as the controller's Start does (auto_join.cpp
    // takes it at the next pad read; only with the soldier in the world, as Start).
    if (!open_ && !FitOn() && ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !comms::TypingOrJustClosed())
      g_escape_press.store(true, std::memory_order_relaxed);  // not the chat box's Esc (comms_ui.cpp)
    // F12: a screenshot for a report (game_menu_report.inc); not on the shader page, which nothing is drawn over.
    if (!ShowingShaders()) ReportShotTick(ImGui::GetForegroundDrawList(), io);
    UpdateWalk(io);
#if defined(BF_DEV_TOOLS)
    // BF_DEV_CVAR_AT=<seconds>:<cvar>=<value>[;...] (rendering plan stage 3 A2's test): a setting changed that many
    // seconds after the menu came up, as a player's change in play (the MSAA setting's stored pipelines, D406). Several
    // changes separated by ';' (D534's test).
    {
      struct At {
        double seconds = 0;
        std::string name, value;
        bool done = false;
      };
      static std::vector<At> ats = [] {
        std::vector<At> out;
        const char* v = std::getenv("BF_DEV_CVAR_AT");
        std::string all = v ? v : "";
        size_t start = 0;
        while (start < all.size()) {
          size_t end = all.find(';', start);
          if (end == std::string::npos) end = all.size();
          const std::string s = all.substr(start, end - start);
          const size_t colon = s.find(':'), eq = s.find('=');
          if (colon != std::string::npos && eq != std::string::npos && eq > colon) {
            At a;
            a.seconds = std::atof(s.substr(0, colon).c_str());
            a.name = s.substr(colon + 1, eq - colon - 1);
            a.value = s.substr(eq + 1);
            out.push_back(a);
          }
          start = end + 1;
        }
        return out;
      }();
      for (At& at : ats) {
        if (!at.done && at.seconds > 0 && ImGui::GetTime() >= at.seconds) {
          at.done = true;
          SetCvar(at.name, at.value);
          REXLOG_INFO("BF dev: {} = {} at {:.0f} s (BF_DEV_CVAR_AT)", at.name, at.value, ImGui::GetTime());
        }
      }
    }
#endif
    if (hd_import_->turn_on.exchange(false)) SetCvar("native_x_renderer_hd_textures", "true");
    // D150: the GPU's speed, timed once (the log keeps it) after the stored pipelines are made and 3 s of steady
    // frames (none over 50 ms). Timed while they compiled (a first start, or the first after an update), an RTX 4070
    // Ti took 13.3 ms instead of 5.8 (run smoke122); 2 s after them, with the game still loading, 8.7 (smoke122b): the
    // GPU idles between uneven frames and its clock falls. Not before the game runs: the launcher shows before the
    // renderer exists (the request was dropped, so the first start's auto detect, in the launcher, has no time yet and
    // keeps the fast tier).
    // Timed only while an auto detect waits for it (a short heavy load: a second or so on a GTX 1060), and in test
    // builds for the log.
#if defined(BF_DEV_TOOLS)
    const bool want_time = true;
#else
    const bool want_time = settings_.Get("auto_detect_gpu", "") == "pending";
#endif
    // A prepared start (no shader page): when the renderer has made its stored pipelines behind the menus.
    if (shaders_behind_ && shader_progress_) {
      ShaderProgress sp;
      shader_progress_(&sp.queued, &sp.done, &sp.loading, &sp.finished);
      if (sp.finished) {
        shaders_behind_ = false;
        REXLOG_INFO("BF shaders: {} stored pipelines made behind the menus, {:.1f} s after the menu came up", sp.done,
                    MenuTime() - shaders_behind_from_);
      }
    }
    if (!gpu_benchmark_started_ && want_time && !REXCVAR_GET(server)) {
      if (page_ == Page::kShaders || shaders_behind_ || pre_game_ || io.DeltaTime > 0.05f)
        gpu_benchmark_at_ = MenuTime() + 3.0;
      else if (MenuTime() >= gpu_benchmark_at_) gpu_benchmark_started_ = true, native_x_renderer::GpuBenchmarkStart();
    }
    if (!REXCVAR_GET(server)) AutoDetectWhenTimed(), NoteNisSupport(), NoteTemporalSupport();
    if (!REXCVAR_GET(server)) TakeUpscalerBack(), UpscalerItself();  // ours
#if defined(BF_DEV_TOOLS)
    // BF_DEV_HD_IMPORT=<pack> (tests): Settings > Graphics > Import HD texture pack, as if chosen, once.
    {
      static bool done = false;
      if (!done && std::getenv("BF_DEV_HD_IMPORT") && ImGui::GetFrameCount() > 30) done = true, ImportHdPack();
    }
    // BF_DEV_HD_FLIP=<seconds> (tests): HD textures off and on by turns (not saved), for screenshots of the same view.
    if (const char* v = std::getenv("BF_DEV_HD_FLIP"); v && *v) {
      static double next = 0;
      static bool on = true;
      const double now = MenuTime();
      if (next == 0) next = now + std::atof(v);
      if (now >= next) {
        on = !on, next = now + std::atof(v);
        rex::cvar::SetFlagByName("native_x_renderer_hd_textures", on ? "true" : "false");
        REXLOG_INFO("BF dev HD flip: HD textures {}", on ? "on" : "off");
      }
    }
    // BF_DEV_AUTODETECT=1 (tests): the auto detect once the GPU's time is known; =pre: at the launcher's first frame,
    // before the game runs, as the first start's setup makes it (Start on its settings pages).
    {
      static bool done = false;
      double ms = 0;
      const char* v = std::getenv("BF_DEV_AUTODETECT");
      if (!done && v && std::string(v) == "pre" && pre_game_) done = true, AutoDetect();
      if (!done && v && std::string(v) != "pre" && native_x_renderer::GpuBenchmarkResult(&ms)) done = true, AutoDetect();
    }
#endif
    if (!open_) PauseTest();
    if (!open_) MenuSteps();  // tests: their bfb and bfa steps act while BF's own screen has the pad
    ApplyLodDistance();
    if (!open_ || page_ != Page::kPause) g_smg_tune_hold.store(false, std::memory_order_relaxed);  // the sliders are the pause page's
    // The SMG's sight tuning (fov.cpp, bf_smg_sight_tune): its values on the screen while aiming, and saved.
    if (const std::string tune = SmgSightTuneText(); !tune.empty()) {
      const kit::Fonts& tf = kit::GetFonts();
      ImDrawList* fd = ImGui::GetForegroundDrawList();
      const ImVec2 ds = ImGui::GetIO().DisplaySize;
      const float size = std::max(14.0f, ds.y / 60.0f);
      const ImVec2 box = tf.ui_bold->CalcTextSizeA(size, FLT_MAX, 0.0f, tune.c_str());
      const ImVec2 at((ds.x - box.x) * 0.5f, ds.y * 0.14f);
      fd->AddRectFilled(ImVec2(at.x - 12, at.y - 8), ImVec2(at.x + box.x + 12, at.y + box.y + 8), IM_COL32(10, 12, 8, 190));
      kit::AddText(fd, tf.ui_bold, size, at, IM_COL32(241, 234, 211, 255), tune.c_str());
    }
    {
      std::string name, value;
      if (SmgSightTakeSave(name, value)) settings_.values["cvar." + name] = value, smg_tune_dirty_at_ = MenuTime();
      if (smg_tune_dirty_at_ > 0 && MenuTime() - smg_tune_dirty_at_ > 1.0) smg_tune_dirty_at_ = -1, settings_.Save();
    }
    if (!open_) ReopenPause();
    // A new match: BF's pause list starts on its first row again.
    if (const int stage = MenuDriverStage(); stage != last_stage_) {
      if (stage == 5) bf_cursor_ = 0;
      // A join that never reached the level is no match for Reborn's own achievements (the tutorial is none either).
      if (stage == 2 && last_stage_ > 2) ach_join_ = AchJoin::kNone;
      last_stage_ = stage;
    }
    MakingTick(), LevelsTick();  // ours: the maps that this PC makes for itself (made_maps.inc)
    QueueTick();  // a place in a full server's queue: its answers, its turn
    if (page_ == Page::kJoining && !queue_popup_) {
      const int stage = MenuDriverStage();
      const bool level = pending_.empty() || JoinLevelReady();  // ours: the map is made first, and without it there is no join
      if (!pending_.empty() && level && stage == 2 && !StoredSetHoldsJoin() && SignedInForJoin()) {  // the game is at its menu now, signed in
        if ((join_signed_in_ && MenuTime() - reserved_at_ < 60) || ReserveSignedIn()) StartAutoJoin(pending_);
        pending_.clear();
      }
      // Help's tutorial picked before the game ran. It is played offline and needs no sign in. Waiting for the game's
      // menu (stage 2, signed in online) hung for good where the backend cannot be reached: the sign in fails every
      // 16 s, the autosave notice comes back and stage 2 never does. So 10 s at the sign in (stage 1) are enough: a
      // sign in that works reaches stage 2 long before that.
      static double at_sign_in = -1;
      if (!tutorial_pending_ || stage != 1) at_sign_in = -1;
      else if (at_sign_in < 0) at_sign_in = MenuTime();
      if (tutorial_pending_ && (stage == 2 || (at_sign_in >= 0 && MenuTime() - at_sign_in > 10)) &&
          !StoredSetHoldsJoin()) {
        tutorial_pending_ = false;
        REXLOG_INFO("BF help: the tutorial (the game's startTutorial) after the game's start");
        bf1943::StartTutorial();
      }
      // The level is loading: BF's own loading screen, then its Loading complete and spawn screens are the player's
      // (TekRantGaming, 7 Nov 2026: ours covered them and took the class pick away). Tests spawn by themselves (LevelReady).
      // Ours gives way once that loading screen is up: for a second or two after the load begins the game's own menu
      // is still on screen with its "Joining game" box (TekRantGaming, 10 Nov: the old menu showed; run launchaudio1), so our
      // page stays over it until the load's first progress, 10 s at most.
      if (stage == 5) {
        if (joining_load_at_ < 0) joining_load_at_ = MenuTime(), makes_at_load_ = makes_total_;  // (ours: the second)
        if (JoinGivesWay())  // ours
          open_ = false, page_ = Page::kMain, joining_load_at_ = -1;
      } else {
        joining_load_at_ = -1;
      }
      if (stage == 6) failed_ = true;  // kFailed
      JoinAgainTick();  // ours
    }
    // Until BF's online menu is up our menu stays closed: the game's own films, title and sign in show as they are,
    // and the player presses Start (TekRantGaming, 7 Nov 2026: no bare menu over them). Its first start's setup and shader
    // screens come first.
    // Ours: Home stands over all that when the game was started behind the shader page (the first start after an update).
    // Back from any page of it led to the main page, so to here, and the player stood before the game's old menu until the
    // sign in was through. Without servers that is never: no settings, no custom match, no benchmark until the next start.
    const bool behind_home = launcher_first_ && !signed_in_once_;
    if (open_ && page_ == Page::kMain && MenuDriverStage() < 2) {
      if (behind_home) page_ = Page::kHome;
      else open_ = false;
    }
    // A click is Start there too (the keyboard's Return already is: the SDK's keybind_start), and the autosave
    // notice's OK after it.
    if (!open_ && MenuDriverStage() <= 1 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) PressStartForPlayer();
    if (send_game_settings_.exchange(false)) SendGameSettings();
    // The menu music from the player's game files (game_music.cpp) while our menus show outside a match: before the
    // game runs, behind our Getting ready page while it starts and signs in, in our main menu and its pages, and while
    // a join connects; the game's own sound is silent meanwhile (audio_settings.cpp), so its start's logo sound and
    // title music and its hidden menu's music never play over ours (TekRantGaming, 10 Nov). From a level's load on (stage 5:
    // the match, its pause) the game's sound is back and ours stops. BF_DEV_MENU_MUSIC=1 (tests): music on as well.
    {
      static const bool dev_music = [] {
        const char* v = std::getenv("BF_DEV_MENU_MUSIC");
        return v && *v == '1';
      }();
      const bool in_match = MenuDriverStage() == 5 && page_ != Page::kJoining && !FitOn();  // the joining page is ours to its end
      const bool our_menus = page_ != Page::kIntro && !in_match && (pre_game_ || open_ || FitOn());  // ours: nothing is heard of the battle
      bf1943::SetGameAudioMuted(our_menus && !pre_game_);
      // Our menus play the original menus' sounds (MenuSounds): BF's own copies, from the presses we send its hidden
      // menus, are kept quiet meanwhile. BF's own screens that have the real pad (passing_) play their own.
      bf1943::SetMenuOwnsUiSound(open_);
      // Quiet while the news' video plays with its sound (game_menu_news.inc); back once it ends or pauses, or the
      // window closes (TekRantGaming, 16 Nov 2026).
      const bool want = our_menus && !bf1943::EditorApp() && (Cvar("bf_menu_music") != "false" || dev_music) &&
                        !(news_open_ && !news_muted_ && news::VideoPlaying()) && !(tutorial_open_ && news::VideoPlaying()) &&
                        !ExtrasSounds();  // ours: the films and the music under EXTRAS
      // The briefing's voice-over stops when its page is left by any other way than its own buttons; the first
      // start's narrator follows the screen on show (game_menu_voiceover.inc). Under either voice the music is
      // faded out to silence and brought back smoothly after (MusicDuck).
      VoiceFrame();
      const bool voice = voiceover::Active();
      SetMusicGain(MenuMusicGain() * MusicDuck(voice));  // before any music starts (the startup cards' too: IntroPage)
      // The game's own again (TekRantGaming, 27 Dec 2026). (true: ZALIAS's Holiday Mayhem of the event, game_music.cpp.)
      float track_gain = 1.0f;
      const fs::path music = MenuMusicFile(UserDir(), UserDir() / "cache" / "extracted" / "music" / "menu.wav",
                                           false, track_gain);
      PlayMenuMusic(music, want && !music.empty(), track_gain);
    }
    NotePresence();  // Discord Rich Presence, the menu open or not
    CareerNotice();
    NoteRebornAchievements();  // Reborn's own achievements, once a joined match's level has the soldier
    if (InMatch() && LevelLoaded()) CountedAchievementsTick(true);  // ours: in the match too, not only back in the menu
    TickServerLook();  // the joined match's look, as its host says (D254), or an event's that its listing did not say
    MissingMapTick();  // a custom map this game could not have: out of the match, and why
    // Every frame, the menu open or not (Yes closes the pause: the check never ran, run v41team1).
    if (team_suicide_at_ > 0 && MenuTime() >= team_suicide_at_) {  // after Change Team (ChangeTeamNow)
      team_suicide_at_ = -1;
      // Only when the team did change and the player is still in the match (the review of pull request 16: a refused
      // switch, or leaving within the two seconds, still killed the soldier).
      if (InMatch() && comms::Team() == team_wanted_) {
        REXLOG_INFO("BF pause: the game's suicide after the change of team, to spawn at the new base");
        SuicideNow();
      } else {
        REXLOG_INFO("BF pause: no change of team to team {} (now {}): no suicide", team_wanted_, comms::Team());
      }
    }
    // Moderation (docs/MODERATION.md): the server took this player off it (comms kKicked: a kick, a ban). Out of the
    // match at once; its words in the notice pop-up once the menus are back.
    if (std::string title, message; comms::TakeRemoved(&title, &message)) {
      removed_notice_ = {"banned", title, message}, removed_pending_ = true;
      REXLOG_INFO("BF moderation: removed from the server ({}): leaving the match", title);
      if (InMatch() && page_ != Page::kLeaving) open_ = true, Leave();
    }
    if (removed_pending_ && open_ && !InMatch() && !notice_popup_ &&
        (page_ == Page::kMain || page_ == Page::kHome || page_ == Page::kServers)) {
      removed_pending_ = false;
      ShowNotice(removed_notice_, "the match");
    }
#if defined(BF_DEV_TOOLS)
    DevSwitchTick();  // (in a match too: the menu is closed there)
#endif
    BenchmarkTick();  // the benchmark's timeline (in its match too: the menu is closed there)
    FirstTick();        // ours: the work behind the first start's sheets
    FitTick();          // ours: the settings tried out in the battle
    MenuSceneTick();    // ours: the main menu's live picture
    SplitScreenTick();  // ours: the second player's game follows the first (in a match too)
    NextMapTick(io);    // ours: the server's next map, while the game loads it (join_page.inc)
    if (!open_) {
      was_open_ = false;
      return;
    }
    if (!was_open_) {
      // Input left over from before the menu opened is not this page's. A test's step that fell while the menu was
      // closed (MenuSteps runs then too, for its bfa and bfb steps) stayed in pad_ and closed the pause in the frame it
      // opened, as RESUME (runs zipjoin1, pauserepl1 and 2, 12 and 13 Nov 2026: the zip's pause check failed on it).
      // A controller's own presses are already dropped while the menu is closed (Pad), so only tests met this.
      std::lock_guard<std::mutex> lock(pad_mutex_);
      pad_ = {}, test_key_ = {}, pad_pressed_ = false;
      was_open_ = true;
    }
    // BF_AUTO_JOIN=1 (test runs): Play online as soon as the server list has a server.
    static const bool auto_join = [] {
      const char* v = std::getenv("BF_AUTO_JOIN");
      return v && *v == '1';
    }();
#if defined(BF_DEV_TOOLS)
    if (auto_join && !auto_joined_ && page_ == Page::kMain && DevAutoPrivate()) auto_joined_ = true;
#endif
    if (auto_join && !auto_joined_ && page_ == Page::kMain && !list_.servers().empty() && !REXCVAR_GET(bf_dev_no_auto_join))
      auto_joined_ = true, QuickJoin();
    PrivateMatchTick();  // our Create Private Match: its server's state, the join, its end
    TickRejoinTick();    // the join asked for before a restart at the server's tick rate
    CountedAchievementsTick();  // an achievement whose counted progress is complete (issue 37)
    OwnBackendLeaveTick();  // a LAN match is over: back on the main servers
    OwnSwitchJoinTick();    // a join on another backend, once the game signed in there
    OwnBackendIdleTick();   // on another backend with no match to play there: back on the main servers
    HostLanAtStartTick();   // a LAN match asked for before a restart
    // Ours: started again from the split screen's page: back to it, where the players are asked for, as the page has them.
    if (page_ != Page::kIntro && bf::reborn::split_screen::to_ask_in_menu()) {
      bf::reborn::split_screen::ask_as_before(SplitPlayer());
      if (page_ == Page::kHome) OpenSplitScreen();
    }
#if defined(BF_DEV_TOOLS)
    DevWeatherTabTick();    // BF_DEV_PM_WEATHER: Custom Match's Weather tab for a test
    PlaceAtStartTick();     // ours: Rush's placing tool opens its island (offline_page.inc)
#endif
    // The server list is wanted (server_list.h Want) by a match being played and the friends page here; the browser
    // and Quick Play ask for it themselves.
    if (!joined_gid_.empty() || page_ == Page::kFriends) list_.Want();
    // Quick Play before the list was ever asked for: the join once its first answer is in (QuickPlay).
    if (quick_waiting_ > 0) {
      if (list_.answers() > quick_asked_at_) {
        quick_waiting_ = 0;
        if (const ServerNotice n = list_.notice(); n.active() && own_backend_.empty()) {
          menu_error_.clear();
          ShowNotice(n, "Quick Play");
        } else if (!QuickJoin()) {
          menu_error_ = list_.reachable() ? QuickNoRoom() : TR("The servers do not answer. Check your internet connection.");
          menu_error_at_ = MenuTime();
        }
      } else if (MenuTime() > quick_waiting_) {
        quick_waiting_ = 0;
        if (const ServerNotice n = list_.notice(); n.active()) {  // the backend is down: the last notice known
          menu_error_.clear();
          ShowNotice(n, "Quick Play");
        } else {
          menu_error_ = TR("The servers do not answer. Check your internet connection."), menu_error_at_ = MenuTime();
        }
      }
    }

    PauseTest();
    MenuSteps();
    // Before the game runs (the first start's pages) nothing reads the pad for us: read it here. On the launcher's
    // pages the game behind may not read it either (its intro films: the name page took no controller, TekRantGaming, 8 Nov),
    // so with no read from the game for 0.3 s the launcher reads it itself.
    bool game_reads;
    {
      std::lock_guard<std::mutex> lock(pad_mutex_);
      game_reads = std::chrono::steady_clock::now() - game_pad_at_ < std::chrono::milliseconds(300);
    }
    const bool host_reads = pre_game_ || (LauncherPage(page_) && !game_reads);
    if (host_reads != host_reads_ && LauncherPage(page_)) {
      host_reads_ = host_reads;
      REXLOG_INFO("BF launcher: the controller read by {}", host_reads ? "the launcher (the game is not reading it)" : "the game");
    }
#if defined(BF_DEV_TOOLS)
    // BF_DEV_SCRIPTED=1 (tools\run_game.ps1's test runs): only the scripted steps drive the launcher. The PC's own
    // controller and mouse are not read: a test window at the back took the person's mouse over it and their
    // controller (11 Nov 2026: Home's cursor moved to Report an issue, so a scripted A opened its links).
    static const bool scripted = [] {
      const char* v = std::getenv("BF_DEV_SCRIPTED");
      return v && *v == '1' && !std::getenv("BF_DEV_HAND");  // ours: a hand that the test plays (played_hand.cpp)
    }();
    if (scripted) {
      // The mouse is the scripted steps' only (move/, click/, mdown/, mup/: MenuSteps), where they put it, moved on
      // two frames so the hover follows it. (13 Nov 2026: this guard blanked the steps' own mouse too, so a scripted
      // click landed nowhere.)
      const bool both = script_mouse_.x > -FLT_MAX && script_mouse_was_.x > -FLT_MAX;
      io.MousePos = script_mouse_;
      io.MouseDelta = both ? ImVec2(script_mouse_.x - script_mouse_was_.x, script_mouse_.y - script_mouse_was_.y) : ImVec2(0, 0);
      script_mouse_was_ = script_mouse_;
      script_mouse_ = script_mouse_to_;
    }
#else
    constexpr bool scripted = false;
#endif
    if (host_reads && (!scripted || std::getenv("BF_SPLIT_PADS"))) HostPad();  // ours: but controllers that a test makes up
    Input pad, key;
    bool pad_pressed = false;
    {
      std::lock_guard<std::mutex> lock(pad_mutex_);
      pad = pad_, key = test_key_;
      pad_ = {}, test_key_ = {};
      pad_pressed = pad_pressed_;
      pad_pressed_ = false;
      PadRepeat(pad);
    }
    // The keyboard: arrows, Enter and Esc everywhere; the launcher's letters (F, R, P, Tab, Q and E) where nothing is
    // typed. Not in a scripted test (BF_DEV_SCRIPTED above).
    const bool typing = page_ == Page::kName || !capture_.empty() ||
                        (page_ == Page::kServers && (browser_typing_ || browser_tab_ == kTabDirect)) ||  // its search, an address
                        (page_ == Page::kSettings && settings_typing_) ||  // the settings' search
                        (page_ == Page::kPrivateMatch && PmTyping()) ||  // the match's name, its port, its password
                        ReportTyping() ||  // Report an issue's fields
                        page_ == Page::kOldStats ||  // the name on the old console
                        FirstTypes() ||  // ours: the first start's name or code
                        pw_popup_;  // a match's password
    if (!scripted) {
      key.up |= ImGui::IsKeyPressed(ImGuiKey_UpArrow);
      key.down |= ImGui::IsKeyPressed(ImGuiKey_DownArrow);
      key.left |= ImGui::IsKeyPressed(ImGuiKey_LeftArrow);
      key.right |= ImGui::IsKeyPressed(ImGuiKey_RightArrow);
      key.accept |= ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter);
      key.page_up |= ImGui::IsKeyPressed(ImGuiKey_PageUp);
      key.page_down |= ImGui::IsKeyPressed(ImGuiKey_PageDown);
      // Not while the Esc that cleared a binding's slot is still held (its key repeat backed out of the page: the
      // review of pull request 16).
      if (!ImGui::IsKeyDown(ImGuiKey_Escape)) esc_swallow_ = false;
      key.back |= ImGui::IsKeyPressed(ImGuiKey_Escape) && !esc_swallow_;
      if (!typing) {
        key.prev_tab |= ImGui::IsKeyPressed(ImGuiKey_Q);
        key.next_tab |= ImGui::IsKeyPressed(ImGuiKey_E);
        if (LauncherPage(page_) || page_ == Page::kMain || page_ == Page::kServers || page_ == Page::kSettings ||
            page_ == Page::kPrivateMatch || page_ == Page::kOffline || page_ == Page::kExtras || CareerPage(page_)) {  // the new look's pages too (Custom Match's own page: 21 Nov 2026)
          key.x |= ImGui::IsKeyPressed(ImGuiKey_F, false);
          key.y |= ImGui::IsKeyPressed(ImGuiKey_R, false);
          key.start |= ImGui::IsKeyPressed(ImGuiKey_P, false);
          key.view |= ImGui::IsKeyPressed(ImGuiKey_Tab, false);
        }
      }
    }
    // The kind of controller that pressed (the automatic prompts), on this thread: XInput reads of empty slots are slow.
    if (const int c = classify_press_.exchange(0)) ClassifyPadPress(c == 2);
    TrackDevice(io, pad_pressed, key);
    Input in = MergeInput(pad, key);
    if (bf::reborn::split_screen::hidden() || FitOn()) in = {};  // ours: nobody sees this menu (the first player's has the window)
    // The pause button closes our pause from any of its pages and cards, as it opened it (TekRantGaming, 10 Nov 2026: a second
    // Start showed the game's own pause). Never A there: on the Exit Game question it was YES. auto_join.cpp keeps the
    // press from the game until it is let go.
    if (in.start && InPause() && !SettingsTakeStart()) {
      PlayMenuSound(kSoundBack, "Start closed the pause");
      ClosePause("Start");
      return;
    }
    // BF's own pages: Start is A, as before. Not on Custom Match's page (21 Nov 2026), where Start hosts the match, nor
    // the server browser's (18 Dec 2026), where Start goes to the filters (Direct connect reads Start itself).
    if (!LauncherPage(page_) && page_ != Page::kPrivateMatch && page_ != Page::kServers && !CareerPage(page_) &&
        !SettingsStartAlone())  // ours
      in.accept |= in.start;

    const float s = io.DisplaySize.y / 1080.0f;
    io_scale_ = s;
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    // NoInputs: the window never takes ImGui's mouse capture. The runtime turns the controller off while ImGui wants
    // the mouse (rex_app.cpp, SetActiveCallback), and this window covers the screen, so with the pointer over the
    // game the pad was ignored (TekRantGaming, 5 Nov). Our rows read the mouse themselves (IsMouseHoveringRect, clicks).
    ImGui::Begin("##bf_menu", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoInputs);
    ImDrawList* d = ImGui::GetWindowDrawList();
    const int season_from = d->VtxBuffer.Size;  // the season's colours from here (kit::ChristmasColours)
#if defined(BF_DEV_TOOLS)
    if (LauncherPage(page_)) DevTextInputCheck();
#endif
    // A pop-up over whatever page is up (the version gate's UPDATE NEEDED, AskToUpdate; What's new after an update,
    // WhatsNewTick): that page is drawn without the buttons, the mouse's button, its movement and its wheel, which
    // are the pop-up's (ImGui's IsMouseClicked asks MouseDown first).
    // Never over the shader page (TekRantGaming, 16 Nov 2026: "make sure nothing overlays over the shaders it should be
    // the only screen visable until its finished"): a pop-up raised meanwhile waits for the page after it, and the
    // news' video (a window of its own) is hidden.
    const bool shader_page = page_ == Page::kShaders;
    if (shader_page && news_open_) news::VideoHide();
    if (tutorial_open_ && page_ != Page::kSetup) CloseTutorial("the game files page left");
    StatsWarnTick();  // the playtest's note, raised as the stats are opened (game_menu_career.inc)
    const bool over_popup =
        FitOn() ? false :  // ours
        !shader_page && first_on_ ? tutorial_open_ :  // ours: nothing but its own video over the first start
        !shader_page && (update_popup_ || whats_new_open_ || own_popup_ || tick_popup_ || pw_popup_ || exp_popup_ ||
                         ping_popup_ || new_version_popup_ || notice_popup_ || news_open_ || queue_popup_ || tutorial_open_ ||
                         server_outdated_popup_ || stats_warn_popup_);
    ExtrasTick(over_popup);  // ours: before anything of it is drawn, and when its page was left
    const Input popup_in = in;
    const bool popup_down = io.MouseDown[0];
    const ImVec2 popup_delta = io.MouseDelta;
    const float popup_wheel = io.MouseWheel;
    const SoundLook sound_before = LookForSound(popup_in);  // the original menus' sounds (MenuSounds)
    if (over_popup) in = {}, io.MouseDown[0] = false, io.MouseDelta = ImVec2(0, 0), io.MouseWheel = 0;
    if (bf1943::EditorApp() && page_ == Page::kHome) page_ = Page::kEditorHome;  // the editor app has no Home
    auto draw_page = [&](Input in) {
      switch (page_) {
        case Page::kIntro: IntroPage(d, io, in); break;
        case Page::kStats: StatsPage(d, io, in); break;
        case Page::kMedals: MedalsPage(d, io, in); break;
        case Page::kOldStats: OldStatsPage(d, io, in); break;
        case Page::kAchievements: AchievementsPage(d, io, in); break;
        case Page::kUnlockables: UnlockablesPage(d, io, in); break;
        case Page::kLeaderboards: LeaderboardsPage(d, io, in); break;
        case Page::kFriends: FriendsPage(d, io, in); break;
        case Page::kScoreboard: ScoreboardPage(d, io, in); break;
        case Page::kPrivateMatch: CustomMatchPage(d, io, in); break;  // ours (custom_match_page.inc), or Reborn's
        case Page::kOffline: OfflinePage(d, io, in); break;            // ours
        case Page::kExtras: ExtrasPage(d, io, in); break;              // ours
        case Page::kHelp: HelpPage(d, io, in); break;
        case Page::kSplitScreen: SplitScreenPage(d, io, in); break;
        case Page::kControls: ControlsPage(d, io, in); break;
        case Page::kCredits: CreditsPage(d, io, in); break;
        case Page::kSetup: FirstPage(d, io, in); break;  // ours: the first start, all of it (setup_page.inc)
        case Page::kName: AccountPage(d, io, in); break;
        case Page::kShaders: ShadersPage(d, io, in); break;
        case Page::kHome: MenuPage(d, io, in); break;
        case Page::kProjects: ProjectsPage(d, io, in); break;
        case Page::kReport: ReportPage(d, io, in); break;
        case Page::kStarting: StartingPage(d, io, in); break;
        case Page::kUpdate: UpdatePage(d, io, in); break;
        case Page::kMain: MenuPage(d, io, in); break;
        case Page::kServers: BrowserPage(d, io, in); break;
        case Page::kSettings: SettingsPages(d, io, in); break;  // ours: the graphics as one list (graphics_page.inc)
        case Page::kJoining: JoiningPage(d, s, io, in); break;
        case Page::kPause: PauseA1Page(d, io, in); break;
        case Page::kLeaving: LeavingPage(d, s, io); break;
        case Page::kEditorHome: EditorHomePage(d, io, in); break;
        case Page::kBenchmark: BenchmarkPage(d, io, in); break;
        case Page::kBenchmarkResults: BenchmarkResultsPage(d, io, in); break;
      }
    };
    GfxKeepTick();  // ours: a screen that nobody kept goes back
    AfterLoading(d, io, in, draw_page);  // ours: the loading screen before any page of the menu (loading_page.inc)
    // The shader page done in this frame (it draws nothing then, AfterShaders): the page after it is drawn in the
    // same frame, so no frame shows the game's own picture between the two (its LOADING screen, run shC_t3).
    if (shader_page && page_ != Page::kShaders && LauncherPage(page_)) draw_page(Input{});
    const bool chip_click = !over_popup && VoiceOverChipClick(io);  // the VOICE-OVER chip's click, before the page
    if (over_popup) {
    if (chip_click) io.MouseDown[0] = true;
    if (!over_popup) VoiceOverChip(d, io);
      io.MouseDown[0] = popup_down, io.MouseDelta = popup_delta, io.MouseWheel = popup_wheel;
      if (update_popup_) UpdatePopup(d, io, popup_in);
      else if (notice_popup_) NoticePopup(d, io, popup_in);
      else if (server_outdated_popup_) ServerOutdatedPopup(d, io, popup_in);
      else if (queue_popup_) QueuePopup(d, io, popup_in);
      else if (new_version_popup_) NewVersionPopup(d, io, popup_in);
      else if (own_popup_) OwnBackendPopup(d, io, popup_in);
      else if (exp_popup_) ExperimentalPopup(d, io, popup_in);
      else if (ping_popup_) FarServerPopup(d, io, popup_in);
      else if (tick_popup_) TickPopup(d, io, popup_in);
      else if (pw_popup_) PasswordPopup(d, io, popup_in);
      else if (stats_warn_popup_) StatsWarnPopup(d, io, popup_in);
      else if (whats_new_open_) WhatsNewPopup(d, io, popup_in);
      else if (news_open_) NewsPopup(d, io, popup_in);
      else if (tutorial_open_) TutorialPopup(d, io, popup_in);
      // The news' video is a window of its own over ours: hidden while another pop-up is in front of the news.
      if (news_open_ && (update_popup_ || notice_popup_ || new_version_popup_ || own_popup_ || exp_popup_ || ping_popup_ ||
                         tick_popup_ || pw_popup_ || whats_new_open_))
        news::VideoHide();
      if (tutorial_open_ && (update_popup_ || notice_popup_ || new_version_popup_ || own_popup_ || exp_popup_ || ping_popup_ ||
                             tick_popup_ || pw_popup_ || whats_new_open_ || news_open_ || queue_popup_))
        news::VideoHide();  // the tutorial's video too
    }
    MenuSounds(sound_before, popup_in, popup_down, popup_delta);
    // The stamp on BF's own menus too: its main menu (and our pages over it) and the pause; never over a match.
    // Not Custom Match (29 Nov 2026, the 0.4.8.5 sweep): its page stamps its own foot (MenuFoot), and this second stamp
    // sat over the profile card at the top right, its name and the players online.
    if (kit::WatermarkOn() && open_ &&
        (page_ == Page::kFriends ||
         page_ == Page::kScoreboard ||
         page_ == Page::kControls || page_ == Page::kCredits)) {  // the new look's pages stamp their own foot
      const Stage st = StageOf(io);
      kit::Stamp(d, ImVec2(io.DisplaySize.x - st(36) - st(130), st(34) + st(32)), st.u, 5, 1.0f, true);
    }
    kit::ChristmasColours(d, season_from);  // the Christmas update's colours, or the new UI's (launcher_kit.h kNewUi)
    BfFontDebug(d);
    ImGui::End();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
  }

 private:
  // ---- the original menus' sounds (TekRantGaming, 16 Nov 2026: "the original menus sounds for moving and button
  // pressing ... used in our menus now and pause menus"; game_music.cpp PlayMenuSound has the game's table).
  //
  // Judged once a frame for every page and pop-up, from what the player pressed and what it changed: the page, the
  // selection (every page's row, tab, card and on screen key), a pop-up, a setting. A press that changes nothing
  // plays nothing, as the original's SND_NAV_NOGO at a list's end. Up and down (and LB and RB, the tabs) are the
  // scroll; left and right, and a slider dragged, the tick (the original's option values); A, a click that did
  // something, and a page opened by a press are forward; B or Esc that went somewhere is back. The mouse moving
  // over a new row is the scroll. Pages with nothing to press (the cards, shaders, starting, joining, leaving) are
  // silent, and nothing plays for what changes by itself.
  static constexpr int kSoundScroll = 0, kSoundTick = 1, kSoundForward = 2, kSoundBack = 3;
  struct SoundLook {
    Page page = Page::kMain;
    bool open = false;
    uint64_t selection = 0, popups = 0, values = 0;
    bool with_values = false;  // values hashed (only on a frame with a press, a click or a drag)
  };
  static void HashIn(uint64_t& h, uint64_t v) { h = (h ^ v) * 0x100000001B3ull; }
  static void HashIn(uint64_t& h, const std::string& s) {
    for (unsigned char c : s) HashIn(h, c);
    HashIn(h, 0xFFu);
  }
  SoundLook SoundLookNow(bool with_values) const {
    SoundLook l;
    l.page = page_, l.open = open_, l.with_values = with_values;
    uint64_t h = 0xCBF29CE484222325ull;
    for (int v : {row_, tab_, pm_row_, pm_map_, direct_key_, popup_row_, pause_row_, home_row_, news_focus_,
                  news_first_card_, setup_tab_, prompts_row_, help_row_, ctl_tab_, browse_row_, browser_tab_,
                  preset_cursor_, voice_choice_, fr_row_, slot_cursor_, files_card_, allset_row_, name_key_,
                  pm_edit_key_, project_, capture_slot_, ctl_device_, pause_page_})  // ctl_device_: Settings > Controls' card
      HashIn(h, uint64_t(int64_t(v)));
    HashIn(h, uint64_t(PanelPlace()));  // ours: the main menu's panel (main_menu_page.inc)
    if (page_ == Page::kExtras) HashIn(h, uint64_t(ExtrasPlace()));  // ours
    HashIn(h, uint64_t(FirstPlace()));  // ours: the first start's sheet and its row
    HashIn(h, uint64_t(MatchPlace()));  // ours: where one is on Custom Match and on Offline with Bots
    HashIn(h, uint64_t(int64_t(gfx_open_.empty() ? -1 : gfx_pick_)));  // ours: a row's open choices (graphics_page.inc)
    HashIn(h, pause_focus_panel_);
    l.selection = h;
    h = 0xCBF29CE484222325ull;
    for (bool b : {update_popup_, whats_new_open_, whats_new_all_, own_popup_, tick_popup_, pw_popup_, exp_popup_, ping_popup_,
                   new_version_popup_, notice_popup_, news_open_, tutorial_open_, queue_popup_, quit_popup_, skip_popup_, files_help_, browsing_,
                   browser_typing_, browser_has_players_, browser_not_full_, quick_waiting_ > 0,
                   direct_keys_, direct_letters_, name_keys_, panel_in_, !gfx_open_.empty(), gfx_hidden_, gfx_defaults_ask_})  // panel_in_: ours, its sheet
      HashIn(h, b);
    for (int v : {pause_confirm_, handing_over_, passing_, browser_size_, browser_event_}) HashIn(h, uint64_t(int64_t(v)));
    HashIn(h, capture_), HashIn(h, browser_region_), HashIn(h, browser_mode_);
    // What the on screen keys typed (a key pressed is a press that did something).
    for (const std::string* t : {&direct_text_, &name_text_, &pm_edit_text_, &pw_text_, &browser_search_}) HashIn(h, *t);
    l.popups = h;
    if (with_values) {
      h = 0xCBF29CE484222325ull;
      for (const auto& [k, v] : settings_.values) HashIn(h, k), HashIn(h, v);
      for (const auto& [k, v] : gfx_pending_) HashIn(h, k), HashIn(h, v);
      l.values = h;
    }
    return l;
  }
  SoundLook LookForSound(const Input& in) const {
    const ImGuiIO& io = ImGui::GetIO();
    const bool pressed = in.accept || in.back || in.left || in.right || in.x || in.y || in.view || in.start;
    return SoundLookNow(pressed || ImGui::IsMouseClicked(ImGuiMouseButton_Left) || io.MouseDown[0]);
  }
  // The menu's volume rows: Menu sounds on, its volume, and the master volume (all game audio).
  // The menu music and the startup cards' music: master x music, as MenuSoundGain is master x menu sounds.
  float MenuMusicGain() const {
    auto value = [this](const char* name, const char* fallback) {
      std::string v = settings_.Get(std::string("cvar.") + name, "");
      if (v.empty()) v = rex::cvar::GetFlagByName(name);
      return v.empty() ? std::string(fallback) : v;
    };
    const float master = float(std::atof(value("bf_master_volume", "100").c_str()));
    const float music = float(std::atof(value("bf_music_volume", "100").c_str()));
    return std::clamp(master / 100.0f, 0.0f, 1.0f) * std::clamp(music / 100.0f, 0.0f, 1.0f);
  }
  float MenuSoundGain() const {
    auto value = [this](const char* name, const char* fallback) {
      std::string v = settings_.Get(std::string("cvar.") + name, "");
      if (v.empty()) v = rex::cvar::GetFlagByName(name);
      return v.empty() ? std::string(fallback) : v;
    };
    if (!Truthy(value("bf_menu_sounds", "true"))) return 0.0f;
    const float master = float(std::atof(value("bf_master_volume", "100").c_str()));
    const float menu = float(std::atof(value("bf_menu_sounds_volume", "100").c_str()));
    return std::clamp(master / 100.0f, 0.0f, 1.0f) * std::clamp(menu / 100.0f, 0.0f, 1.0f);
  }
  void PlayMenuSound(int which, const char* why) {
    bf1943::PlayMenuSound(UserDir() / "cache" / "extracted" / "sounds", which, MenuSoundGain(), why);
  }
  double slider_tick_at_ = -1;
  void MenuSounds(const SoundLook& before, const Input& in, bool mouse_down, ImVec2 mouse_delta) {
    if (!before.open && !open_) return;
    for (Page p : {before.page, page_})
      if (p == Page::kIntro || p == Page::kShaders || p == Page::kStarting || p == Page::kJoining ||
          p == Page::kLeaving)
        return;
    const bool click = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    const bool moved = mouse_delta.x != 0 || mouse_delta.y != 0;
    const bool drag = mouse_down && !click && moved;
    const bool vertical = in.up || in.down || in.prev_tab || in.next_tab;
    const bool sideways = in.left || in.right;
    const bool press = in.accept || in.x || in.y || in.view || in.start;
    if (!vertical && !sideways && !press && !in.back && !click && !drag && !moved) return;
    const SoundLook after = SoundLookNow(before.with_values);
    const bool page = after.page != before.page || after.open != before.open;
    const bool popup = after.popups != before.popups;
    const bool selection = after.selection != before.selection;
    const bool value = before.with_values && after.values != before.values;
    const bool any = page || popup || selection || value;
    if (in.back) {
      if (any) PlayMenuSound(kSoundBack, "back");
    } else if (press) {
      if (any) PlayMenuSound(kSoundForward, "press");
    } else if (click) {
      if (page || popup) PlayMenuSound(kSoundForward, "click");
      else if (value) PlayMenuSound(kSoundTick, "click on a value");
      else if (selection) PlayMenuSound(kSoundForward, "click");
    } else if (page) {
      PlayMenuSound(kSoundForward, "page");
    } else if (sideways) {
      if (value || selection || popup) PlayMenuSound(kSoundTick, "left or right");
    } else if (vertical) {
      if (selection || value || popup) PlayMenuSound(kSoundScroll, "up or down");
    } else if (drag) {
      // A slider dragged: a tick for its value's changes, at most every 80 ms (the pad's held steps' pace).
      if (value && MenuTime() - slider_tick_at_ > 0.08) slider_tick_at_ = MenuTime(), PlayMenuSound(kSoundTick, "slider");
    } else if (moved && selection) {
      PlayMenuSound(kSoundScroll, "mouse over");
    }
  }

  // ---- drawing helpers

  // The stencil (our headings) is the game's own headline lettering once its font is there (the new look,
  // bf_font.cpp): capitals about 0.72 of the stencil's size, on the same line.
  static bool StencilAsGame(ImFont* f) { return f && f == kit::GetFonts().stencil && kit::GameFontReady(kit::GameFont::kHeadline); }
  static void Text(ImDrawList* d, ImFont* f, float size, ImVec2 at, ImU32 col, const std::string& t) {
    if (StencilAsGame(f)) {
      kit::GameText(d, kit::GameFont::kHeadline, size * 0.72f, ImVec2(at.x, at.y + size * 0.14f), col, t);
      return;
    }
    kit::AddText(d, f, size, at, col, t.c_str());
  }
  static float Width(ImFont* f, float size, const std::string& t) {
    if (StencilAsGame(f)) return kit::GameTextWidth(kit::GameFont::kHeadline, size * 0.72f, t);
    return f->CalcTextSizeA(size, FLT_MAX, 0, t.c_str()).x;
  }
  // Spaced capitals, like King Kong's section titles.
  static float Spaced(ImDrawList* d, ImFont* f, float size, ImVec2 at, ImU32 col, const std::string& t, float gap) {
    float x = at.x;
    for (size_t i = 0; i < t.size();) {
      size_t n = 1;  // one UTF-8 character
      while (i + n < t.size() && (static_cast<unsigned char>(t[i + n]) & 0xC0) == 0x80) ++n;
      const std::string ch = t.substr(i, n);
      kit::PixelText(d, f, size, ImVec2(x, at.y), col, ch.c_str());  // even spacing with display scaling
      x += Width(f, size, ch) + gap;
      i += n;
    }
    return x;
  }

  void Shade(ImDrawList* d, ImGuiIO& io, float left, float right) {
    const ImVec2 sz = io.DisplaySize;
    d->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(sz.x * 0.75f, sz.y), IM_COL32(8, 10, 14, int(255 * left)),
                               IM_COL32(8, 10, 14, int(255 * right)), IM_COL32(8, 10, 14, int(255 * right)),
                               IM_COL32(8, 10, 14, int(255 * left)));
    d->AddRectFilled(ImVec2(sz.x * 0.75f, 0), sz, IM_COL32(8, 10, 14, int(255 * right)));
  }

  // Outside a match our pages have their own opaque background (BF's menu and title are never shown): dark, with a
  // soft warm light from the top right.
  void Backdrop(ImDrawList* d, ImGuiIO& io) {
    const ImVec2 sz = io.DisplaySize;
    d->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(8, 10, 14, 255));
    d->AddRectFilledMultiColor(ImVec2(sz.x * 0.35f, 0), sz, IM_COL32(8, 10, 14, 0), IM_COL32(58, 46, 30, 150),
                               IM_COL32(16, 18, 22, 60), IM_COL32(8, 10, 14, 0));
  }
  bool InMatch() const { return MenuDriverStage() == 5 && !(page_ == Page::kJoining); }

  // Whether what is played in this match reaches the player's record (0.4.8.13, TekRantGaming, 22 Dec 2026: "some sort of
  // on-screen warning about that"): said once, a few seconds into the world, only when it does not or not yet.
  bool career_nowhere_ = false;     // the joined server's own word (ServerInfo::counts_nowhere)
  int career_told_ = 0;             // what this match was told: 0 nothing, 2 later, 3 not recorded
  double career_world_since_ = -1;
  void CareerNotice() {
    if (REXCVAR_GET(server)) return;
#if defined(BF_DEV_TOOLS)
    if (place_match_) return;  // ours: Rush's placing tool, where nobody asks for a record
#endif
    if (!(InMatch() && LevelLoaded() && comms::InWorld())) {
      career_world_since_ = -1;
      return;
    }
    const double now = MenuTime();
    if (career_world_since_ < 0) career_world_since_ = now;
    if (open_) return;  // ours: it waits until the menu is closed; it lay over player 2's page for its 12 s
    if (now - career_world_since_ < 5 || !benchmark::SceneSection().empty()) return;
    const int state = own_backend_.empty() ? (career_nowhere_ ? 3 : 1) : CareerCounts();
    if (state <= career_told_ || state < 2) return;
    const char* text = state == 3 ? (own_backend_.empty() ? TR("Your stats are not recorded on this server: it is not on the official Reborn network.")
                                                          : TR("Your stats are not recorded in this match: its host does not send them to the Reborn network."))
                       : pm_hosting_ ? TR("No connection to the Reborn servers. Your stats are saved on this PC and added when you are online again.")
                                     : TR("No connection to the Reborn servers. The host's PC keeps your stats and sends them when it is online again.");
    if (!comms::ShowNotice(text, 12)) return;
    career_told_ = state;
    REXLOG_INFO("BF careers: the player is told that this match's stats are {}", state == 3 ? "not recorded" : "sent later");
  }

  // Reborn's own achievements (reborn_achievements.h), for "loading into" a match: what the join was (Join), then
  // the unlock once its level has loaded and the soldier is in it (on foot or seated) for a second and a half, not
  // at the join's pick nor on the deploy screen. A community server is one not run by Reborn (not official), not this
  // PC's own custom match and not a LAN match (the browser's Community tab: a friend's listed custom match is one).
  enum class AchJoin { kNone, kOfficial, kCommunity, kOwnMatch, kLan };
  AchJoin ach_join_ = AchJoin::kNone;
  double ach_in_world_since_ = -1;
  void NoteRebornAchievements() {
    if (REXCVAR_GET(server) || bf::reborn::menu_scene::mine()) return;  // ours: nobody plays in the menu's scene
    // The vehicle ones (Steel Behemoth and the rest): whatever the match, from the seat the soldier sits in.
    if (reborn_achievements::VehicleTick(InMatch() && LevelLoaded())) SendAwards("an achievement");
    if (ach_join_ == AchJoin::kNone) return;
    const double now = MenuTime();
    if (!(InMatch() && LevelLoaded() && comms::InWorld())) {
      ach_in_world_since_ = -1;
      return;
    }
    if (ach_in_world_since_ < 0) ach_in_world_since_ = now;
    if (now - ach_in_world_since_ < 1.5) return;
    static constexpr const char* kKinds[] = {"", "a Reborn server", "a community server", "this PC's own custom match", "a LAN match"};
    const char* kind = kKinds[int(ach_join_)];
    REXLOG_INFO("BF achievements: in the level of {} ({})", kind, joining_);
    bool any = reborn_achievements::Unlock(reborn_achievements::kReborn, kind);
    if (ach_join_ == AchJoin::kCommunity) any |= reborn_achievements::Unlock(reborn_achievements::kForever, kind);
    if (ach_join_ == AchJoin::kOwnMatch) any |= reborn_achievements::Unlock(reborn_achievements::kInevitable, kind);
    ach_join_ = AchJoin::kNone, ach_in_world_since_ = -1;
    if (any) SendAwards("an achievement");  // the account's awards, which the backend counts
  }

  // Discord Rich Presence (discord_presence.cpp): what the player is doing, from the menus' own state, a few times a
  // second (the presence thread sends only changes, spaced out). Never an address or another player's name.
  std::string presence_server_;    // the joined server's name as shown (Join; empty: an address in it)
  bool presence_private_ = false;  // a player hosted match: "Private match"
  int presence_max_ = 0;           // the joined server's player limit
  double presence_at_ = -1;
  // The level's map, so a server's map rotation shows too. Ours: by the level that the game has loaded (of a custom map the
  // one that it was made from). The names of its capture points said it before, and the airfield of Iwo Jima is named
  // CQ_MP_BASE_WAKE_AIRFIELD: Iwo Jima was called Wake Island.
  static std::string MapOfLevel() {
    // Ours: a mode's own level with a picture of its own says its title itself.
    const std::string folder = bf1943::LastLevelFolder();
    if (const auto* r = bf::reborn::rush::map_of(folder)) return std::string(r->title);
    if (bf::reborn::arran::way_of(folder)) return bf::reborn::arran::kTitle;  // (else the map that was joined was named on it)
    const bf1943::lvl::BaseLevel* level =
        bf1943::lvl::FindBaseLevel(bf1943::MapPictureFolder(bf1943::LoadedLevelFolder()));
    return level ? level->title : "";
  }
  void NotePresence() {
    if (REXCVAR_GET(server) || MenuTime() - presence_at_ < 0.25) return;
    presence_at_ = MenuTime();
    using W = discord::Presence::Where;
    discord::Presence p;
    const int stage = MenuDriverStage();
    const bool loading = page_ == Page::kJoining || (stage == 5 && !LevelLoaded());
    if (pre_game_ && page_ != Page::kJoining) {
      p.where = page_ == Page::kServers ? W::kBrowser : W::kLauncher;
    } else if (stage == 5 || page_ == Page::kJoining) {
      p.where = tutorial_ ? W::kTutorial : loading ? W::kJoining : W::kMatch;
      if (!tutorial_) {
        const std::string level = loading ? std::string() : MapOfLevel();
        p.map = !level.empty() ? level : joining_map_;
        p.rush = loading ? join_rush_ || (pm_hosting_ && pm_mode_ == kPmRush) : bf::reborn::rush::map_of(bf1943::LastLevelFolder()) != nullptr;  // ours
        p.large = loading ? join_large_ || (pm_hosting_ && pm_mode_ == kPmLarge) : bf::reborn::arran::is_large(bf1943::LastLevelFolder());
        p.server = presence_server_, p.private_match = presence_private_;
        if (p.where == W::kMatch) p.team = comms::Team(), p.players = MatchPlayerCount(), p.max_players = presence_max_;
      }
    } else if (page_ == Page::kIntro || stage < 2) {
      p.where = W::kStarting;
    } else {
      p.where = open_ && page_ == Page::kServers ? W::kBrowser : W::kMenu;
    }
    if (benchmark::Running()) {  // the benchmark's match is no match to join (Discord shows the run)
      discord::Presence bench;
      bench.where = W::kBenchmark;
      discord::Note(bench);
    } else {
      discord::Note(p);
    }
    // The log's scene (diagnostics.h): the same answer, with the match split into its screens. The deploy screen as
    // the deploy pointer has it (auto_join.cpp): a level in, the soldier in no seat and not on foot.
    using S = diagnostics::Scene;
    S scene = S::kMenus;
    switch (p.where) {
      case W::kNone:
      case W::kStarting: scene = S::kStarting; break;
      case W::kJoining: scene = S::kLoading; break;
      case W::kTutorial: scene = S::kTutorial; break;
      case W::kMatch: {
        SeatInfo seat;
        // Any of our pages open in a match (the pause, Settings from it, the scoreboard) is the pause: open_ alone
        // (27 Nov 2026: Settings from the pause read as playing; and page_ stays kPause after the pause closes, which
        // held the log at "paused" for the 11 minutes of play after it).
        scene = open_ ? S::kPaused
                : diagnostics::RoundOver() ? S::kRoundEnd
                : !LocalOnFoot() && !(LocalSeat(seat) && seat.vehicle) ? S::kDeploy
                                                                      : S::kPlaying;
        break;
      }
      default: scene = S::kMenus; break;
    }
    // While loading, the map is the server list's entry, which can be out of date (27 Nov 2026: Iwo Jima listed,
    // Wake Island loaded): said as the list's.
    std::string map = scene == S::kMenus || scene == S::kStarting ? std::string() : p.map;
    if (scene == S::kLoading && !map.empty()) map = "the server list said " + map;
    diagnostics::NoteScene(scene, map);
    if (scene != S::kStarting) LogRunSettings();  // once: the display and graphics settings this run plays with
  }
  void Background(ImDrawList* d, ImGuiIO& io, float left, float right) {
    if (InMatch()) Shade(d, io, left, right);
    else Backdrop(d, io);
  }

  // A hint's button in the Button prompts style (Settings > Controls): Xbox letters, PlayStation names, or keys.
  std::string Prompt(const std::string& k) const {
    std::string style = rex::cvar::GetFlagByName("bf_button_prompts");
    if (KeyboardLast()) style = "keyboard";  // the keyboard's keys whenever it was used last (launcher_kit.cpp StyleFor)
    static const std::pair<const char*, const char*> kPlayStation[] = {
        {"A", "Cross"}, {"B", "Circle"}, {"X", "Square"}, {"Y", "Triangle"}, {"LB", "L1"}, {"RB", "R1"}};
    static const std::pair<const char*, const char*> kKeyboard[] = {
        {"A", "Enter"}, {"B", "Esc"}, {"Y", "Y"}, {"LB", "Q"}, {"RB", "E"}};
    std::string out, word;
    auto flush = [&] {
      if (word.empty()) return;
      std::string t = word;
      if (style == "ps5" || style == "ps3" || style == "ps2") {
        for (const auto& [from, to] : kPlayStation) if (word == from) t = to;
      } else if (style == "keyboard") {
        for (const auto& [from, to] : kKeyboard) if (word == from) t = to;
      }
      out += t;
      word.clear();
    };
    for (char c : k) {
      if (c == ' ') flush(), out += c;
      else word += c;
    }
    flush();
    return out;
  }

  void Hints(ImDrawList* d, float s, ImGuiIO& io, const std::vector<std::pair<std::string, std::string>>& keys_in) {
    std::vector<std::pair<std::string, std::string>> keys;
    for (const auto& [k, t] : keys_in) keys.push_back({Prompt(k), t});
    float total = 0;
    for (const auto& [k, t] : keys) total += std::max(34.0f, Width(g_fonts.bold, 17 * s, k) / s + 18) * s + 12 * s +
                                              Width(g_fonts.body, 22 * s, t) + 40 * s;
    float x = io.DisplaySize.x - 80 * s - total + 40 * s, y = io.DisplaySize.y - 70 * s;
    for (const auto& [k, t] : keys) {
      const float w = std::max(34.0f * s, Width(g_fonts.bold, 17 * s, k) + 18 * s);
      d->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + 34 * s), IM_COL32(70, 72, 76, 255), 4 * s);
      Text(d, g_fonts.bold, 17 * s, ImVec2(x + (w - Width(g_fonts.bold, 17 * s, k)) / 2, y + 7 * s), kText, k);
      Text(d, g_fonts.body, 22 * s, ImVec2(x + w + 12 * s, y + 3 * s), kText, t);
      x += w + 12 * s + Width(g_fonts.body, 22 * s, t) + 40 * s;
    }
  }

  void Header(ImDrawList* d, float s, ImGuiIO& io, const std::vector<std::string>& crumbs) {
    float x = 100 * s;
    for (size_t i = 0; i < crumbs.size(); ++i) {
      const bool last = i + 1 == crumbs.size();
      const float end = Spaced(d, g_fonts.header, 34 * s, ImVec2(x, 52 * s), last ? kText : kDim, crumbs[i], 5 * s);
      if (last) d->AddLine(ImVec2(x, 104 * s), ImVec2(end - 5 * s, 104 * s), kGold, 3 * s);
      else Text(d, g_fonts.header, 34 * s, ImVec2(end + 18 * s, 52 * s), kDim, "/"), x = end + 60 * s;
    }
    d->AddLine(ImVec2(100 * s, 112 * s), ImVec2(io.DisplaySize.x - 100 * s, 112 * s), kLine);
  }

  // A menu row; true when it was clicked. The selected row is the cream bar.
  bool Row(ImDrawList* d, float s, float x, float y, float w, const std::string& name, const std::string& sub,
           bool selected, ImU32 color = kText) {
    const float h = selected && !sub.empty() ? 86 * s : 64 * s;
    const ImVec2 a(x, y), b(x + w, y + h);
    const bool hover = ImGui::IsMouseHoveringRect(a, b);
    if (selected) {
      d->AddRectFilled(a, b, kCream);
      Text(d, g_fonts.bold, 34 * s, ImVec2(x + 36 * s, y + 12 * s), kDark, name);
      if (!sub.empty()) Text(d, g_fonts.body, 19 * s, ImVec2(x + 36 * s, y + 54 * s), IM_COL32(80, 76, 68, 255), sub);
    } else {
      Text(d, g_fonts.item, 32 * s, ImVec2(x + 36 * s, y + 14 * s), hover ? kCream : color, name);
    }
    return hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  }

  // ---- BF's own look

  // A text's top for its capitals to sit in the middle of a band of height h (Oswald: ascent 1.193 em, capitals
  // 0.81 em high).
  static float CapTop(float top, float h, float size) { return top + (h - 0.81f * size) * 0.5f - 0.383f * size; }

  // One of BF's list bars: grey (main menu) or white (pause), olive green when selected.
  // BF's own lettering (bf_font.cpp), once the game is installed; Oswald before that.
  bool BfLetters() {
    if (bf_letters_ < 0) {
      const fs::path dir = game_dir_ ? game_dir_() : fs::path();
      if (dir.empty() || !install::Installed(dir)) return false;
      bf_letters_ = BfFontReady(dir, settings_.path.parent_path()) ? 1 : 0;
    }
    return bf_letters_ == 1;
  }

  // One of BF's list rows: its paper (grey white on the main menu, lighter in the pause), the near black line under
  // it, its capitals in BF's lettering 42 pixels high at 1800 lines (BF's size), 22 in from its left; olive green
  // with grey letters when selected.
  bool BfBar(ImDrawList* d, ImVec2 a, ImVec2 b, const std::string& t, bool sel, bool white, bool ours_disabled = false) {
    const bool hover = ImGui::IsMouseHoveringRect(a, b);
    const float px = io_scale_ * 1080.0f / 1800.0f;  // one pixel at 1800 lines
    d->AddRectFilled(a, b, sel ? kBfGreen : white ? kBfPauseBar : kBfMainBar);
    BfPaper(d, a, b, sel ? 0.1f : 0.16f);
    d->AddRectFilled(ImVec2(a.x, b.y - 2 * px), ImVec2(b.x, b.y), kBfLine);
    const float h = b.y - a.y;
    const ImU32 ink = sel ? kBfGreenInk : ours_disabled ? kBfFaint : kBfInk;
    if (BfLetters() && !lang::NeedsWideFont(t)) {
      const float cap = 42 * px;
      BfText(d, ImVec2(a.x + 22 * px, a.y + (h - cap) * 0.5f), cap, ink, t);
    } else {
      const float size = std::min(h * 0.62f, 34.0f * io_scale_);
      Text(d, g_fonts.bf, size, ImVec2(a.x + 15 * io_scale_, CapTop(a.y, h, size)), ink, t);
    }
    return hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  }

  // A list's frame: BF's near black edge round its rows.
  void BfListFrame(ImDrawList* d, ImVec2 a, ImVec2 b) {
    const float px = io_scale_ * 1080.0f / 1800.0f;
    d->AddRect(ImVec2(a.x - px, a.y - px), ImVec2(b.x + px, b.y + px), kBfLine, 0, 0, 2 * px);
  }

  // A button as BF draws it: a coloured disc with its letter (A green, B red, X blue, Y yellow); other keys (LB, a
  // key name) as a small grey plate. Returns its width.
  // The launcher's picture for one of BF's buttons when the prompts are not the Xbox 360's (0 when they are, or
  // for a combined hint such as "LB RB").
  float BfPicture(ImDrawList* d, ImVec2 centre_left, float h, const std::string& key_in, bool draw) {
    const kit::Style ks = PromptStyle();
    if (ks == kit::Style::kXbox360) return 0;
    static const std::pair<const char*, kit::Button> kMap[] = {
        {"A", kit::Button::kA},   {"B", kit::Button::kB},   {"X", kit::Button::kX},
        {"Y", kit::Button::kY},   {"LB", kit::Button::kLB}, {"RB", kit::Button::kRB},
        {"START", kit::Button::kStart}};
    for (const auto& [name, b] : kMap)
      if (key_in == name) return kit::Glyph(d, ks, b, KeyFor(b), centre_left, h * 1.15f, draw);
    return 0;
  }
  float BfButton(ImDrawList* d, ImVec2 centre_left, float h, const std::string& key_in) {
    if (const float w = BfPicture(d, centre_left, h, key_in, true)) return w;
    const std::string k = Prompt(key_in);
    const float r = h * 0.5f;
    if (k.size() == 1 && std::string("ABXY").find(k) != std::string::npos) {
      const ImU32 col = k == "A" ? IM_COL32(96, 162, 60, 255) : k == "B" ? IM_COL32(196, 46, 38, 255)
                        : k == "X" ? IM_COL32(44, 104, 204, 255) : IM_COL32(222, 182, 34, 255);
      const ImVec2 c(centre_left.x + r, centre_left.y);
      d->AddCircleFilled(c, r, col);
      d->AddCircle(c, r, IM_COL32(226, 226, 222, 255), 0, std::max(1.0f, r * 0.12f));
      const float size = h * 0.9f;
      Text(d, g_fonts.bf, size, ImVec2(c.x - Width(g_fonts.bf, size, k) * 0.5f, CapTop(c.y - r, h, size)),
           IM_COL32(240, 240, 236, 255), k);
      return h;
    }
    const float size = h * 0.62f, w = Width(g_fonts.bf, size, k) + h * 0.5f;
    d->AddRectFilled(ImVec2(centre_left.x, centre_left.y - r), ImVec2(centre_left.x + w, centre_left.y + r),
                     IM_COL32(96, 98, 102, 255), r * 0.3f);
    Text(d, g_fonts.bf, size, ImVec2(centre_left.x + h * 0.25f, CapTop(centre_left.y - r, h, size)),
         IM_COL32(240, 240, 236, 255), k);
    return w;
  }

  // BF's button hint: a black tag, a little tilted, with the button and what it does (its "A SELECT").
  float BfTag(ImDrawList* d, ImVec2 at, const std::string& key, const std::string& label, float min_w = 0) {
    const float sy = io_scale_, h = 52 * sy, size = 29 * sy, bh = 31 * sy;
    const std::string upper = Upper(label);
    // Measured first, drawn after the tag.
    const std::string k = Prompt(key);
    float kw = BfPicture(d, ImVec2(0, 0), bh, key, false);
    if (kw == 0)
      kw = k.size() == 1 && std::string("ABXY").find(k) != std::string::npos ? bh : Width(g_fonts.bf, bh * 0.62f, k) + bh * 0.5f;
    const float w = std::max(min_w, 12 * sy + kw + 9 * sy + Width(g_fonts.bf, size, upper) + 16 * sy), rise = w * 0.045f;
    d->AddQuadFilled(ImVec2(at.x, at.y + rise), ImVec2(at.x + w, at.y), ImVec2(at.x + w, at.y + h),
                     ImVec2(at.x, at.y + h + rise * 0.6f), kBfBlack);
    const float mid = at.y + h * 0.5f + rise * 0.5f;
    BfButton(d, ImVec2(at.x + 12 * sy, mid), bh, key);
    Text(d, g_fonts.bf, size, ImVec2(at.x + 12 * sy + kw + 9 * sy, CapTop(mid - h * 0.5f, h, size)),
         IM_COL32(238, 238, 234, 255), upper);
    return w;
  }

  // The hints, stacked at the bottom left where BF puts its own.
  // The last one sits exactly over BF's own A SELECT tag (x 7.2% to 15.8%, y 84% to 89% of the screen), so BF's
  // never shows through; the others stack above it.
  void BfTags(ImDrawList* d, ImGuiIO& io, const std::vector<std::pair<std::string, std::string>>& keys) {
    const float step = 56 * io_scale_, min_w = io.DisplaySize.x * 0.168f;
    float y = io.DisplaySize.y * 0.836f - (float(keys.size()) - 1) * step;
    for (const auto& [k, t] : keys) BfTag(d, ImVec2(io.DisplaySize.x * 0.068f, y), k, t, min_w), y += step;
  }

  // BF's dialog (its Connection error box): a black title bar over paper.
  static void BfDialog(ImDrawList* d, ImVec2 a, ImVec2 b, float bar) {
    d->AddRectFilled(ImVec2(a.x + 5, a.y + 7), ImVec2(b.x + 5, b.y + 7), IM_COL32(0, 0, 0, 70));
    d->AddRectFilled(a, ImVec2(b.x, a.y + bar), kBfBlack);
    d->AddRectFilled(ImVec2(a.x, a.y + bar), b, kBfPaper);
    d->AddRect(a, b, IM_COL32(30, 30, 30, 255), 0, 0, 1.5f);
  }

  // Capitals in any of our languages (é -> É, ß -> SS; Japanese as it is): lang.h.
  static std::string Upper(const std::string& t) { return lang::Upper(t); }

  // Before BF's menu scene is up (its films and title): a plain backdrop in its colours, with the name.
  void BfBootBackdrop(ImDrawList* d, ImGuiIO& io) {
    const ImVec2 sz = io.DisplaySize;
    d->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(44, 54, 64, 255));
    const float sy = io_scale_, size = 150 * sy;
    const std::string name = "BATTLEFIELD";
    const float w = Width(g_fonts.bf, size, name), x = (sz.x - w) * 0.5f, y = sz.y * 0.16f;
    for (int dx = -2; dx <= 2; ++dx)
      for (int dy = -2; dy <= 2; ++dy) Text(d, g_fonts.bf, size, ImVec2(x + dx * sy, y + dy * sy), kBfBlack, name);
    Text(d, g_fonts.bf, size, ImVec2(x, y), IM_COL32(160, 162, 164, 255), name);
    const std::string year = "1943";
    Text(d, g_fonts.bf, 64 * sy, ImVec2((sz.x - Width(g_fonts.bf, 64 * sy, year)) * 0.5f, y + 196 * sy), kBfBlack, year);
  }

  // ---- pages

  // The first start (King Kong's setup idea): the player's game is installed once into the game folder, then the
  // game starts. A package (CON or LIVE) is unpacked with its checksums checked; a folder with an unpacked game is
  // used where it is (remembered as game_dir).
 public:
  void BeginSetup(fs::path game_dir, std::function<void(fs::path)> done) {
    setup_dir_ = std::move(game_dir);
    setup_done_ = std::move(done);
    row_ = 0, open_ = true, pre_game_ = true;
    FirstBegin(true);  // ours
  }
  // The launcher before the game (TekRantGaming, 8 Nov evening: "When the launcher is opened the game is not to be loaded in
  // the background"): bf1943_app.h holds the runtime's start (OnFinalizePaths) and hands the start here; the setup or
  // Home show with nothing of the game running (the menu music plays, the controller is read here), and Play starts
  // the game: the shader page while its pipelines build, then the game's own startup cards, title and menus.
  void BeginLauncher(std::function<void()> start) {
    start_game_ = std::move(start);
    pre_game_ = true, launcher_first_ = true, open_ = true;
    REXLOG_INFO("BF launcher: before the game (it starts at Play)");
    // Run the game, the startup videos, our main menu (TekRantGaming, 10 Nov 2026): the game's own startup cards and logo
    // music, extracted from the player's files (shader_prep.cpp ExtractGameArt), played by us before anything else;
    // the setting Startup cards off (bf_startup_cards = false) skips them.
    const char* restarted = std::getenv("BF_RESTARTED");  // started again by itself: no startup cards twice
    // Just installed by the setup: no startup cards either, the shader page comes right after the game files
    // (TekRantGaming, 16 Nov 2026; AfterIntro).
    if (!just_installed_ && fs::exists(UserDir() / "cache" / "extracted" / "startup" / "card5.png") &&
        settings_.Get("bf_startup_cards", "true") != "false" && !(restarted && *restarted == '1') &&
        !bf::reborn::split_screen::second() && !bf::reborn::split_screen::asks_in_menu() &&  // ours: these players wait for nothing
        !bf1943::EditorApp()) {
      page_ = Page::kIntro, intro_at_ = -1;
      return;
    }
    AfterIntro();
  }
  // The intro's end (or none): the shaders when this version's are not prepared, then the setup or Home
  // (AfterShaders). TekRantGaming, 16 Nov 2026: "the initial setup screen when you give the game files right after it
  // you should be in the full screen shader comp screen ... the actual onboaring section when you go through settings
  // should no longer include the shader part ... if the game is updated it removes it shader chashe and builds a fresh
  // batch of shaders with the same screen then you get dropped back into our main menu". So the shader page comes
  // first on the first start (right after the game files, before the soldier name), after an update (its cache
  // deleted when the game starts behind the page, update.cpp), and at any start whose shaders were never finished.
  void AfterIntro() {
    // The map editor app: no setup pages (no name, settings, prompts or voice): the shaders if needed, then its home.
    if (bf1943::EditorApp()) {
      if (PrepareShadersAtStart("at the editor's start")) return;  // AfterShaders then shows its home
      page_ = Page::kEditorHome;
      REXLOG_INFO("BF map editor app: its home");
      return;
    }
    const bool setup_done = settings_.Get("launcher_setup", "") == "done" && settings_.Get("player_name_chosen", "") == "1";
    // Ours: the first start (setup_page.inc): the game starts behind its sheets, whichever of them is up.
    if (!first_on_ && !setup_done && !SkipLauncher() && !bf::reborn::split_screen::second() && settings_.Get("player_name_refused", "") != "1") FirstBegin(false);
    if (first_on_) return FirstStart();
    const std::string prepared_for = settings_.Get("shaders_prepared_for", "");
    if (PrepareShadersAtStart(just_installed_                                   ? "right after the game files, before the onboarding"
                              : !prepared_for.empty() && prepared_for != BfVersion() ? "the first start after an update, before the main menu"
                              : setup_done                                      ? "at the start, before the main menu"
                                                                                : "before the onboarding (never finished before)"))
      return;
    AfterShaders();
  }
  // The startup cards (TekRantGaming, 10 Nov 2026): the game's rating notice, then the logo cards with the logo music, each
  // logo arriving on a bar's first beat (the music is in 4/4 at about 125 beats a minute, a bar every 1.9 s): EA,
  // DICE, Frostbite, Dolby, our TRG Studios card (shader_prep.cpp MakeTrgCard: TekRantGaming's logo on the player's own card
  // paper), and the game's title on the music's big hit, the climax's first beat. The music is the game's own with its
  // third bar played twice (MakeIntroMusic), so the title still lands on that hit after the extra card; a cache
  // without those two files plays the game's five cards on its music as it is. The square cards (the notice and the
  // title) are drawn 16:9 as the console showed them (TekRantGaming's cards: the game's squares stretched). Each card fades in
  // to its beat and out just before the next; A, B, Start, Esc or a click skips them.
  double intro_at_ = -1;
  bool intro_music_ = false;
  bool intro_trg_ = false;  // the cards with ours: chosen as the music starts (a first start after an update makes
                            // the two files while the notice shows)
  void IntroPage(ImDrawList* d, ImGuiIO& io, const Input& in) {
    const ImVec2 sz = io.DisplaySize;
    const double now = MenuTime();
    const fs::path dir = UserDir() / "cache" / "extracted" / "startup";
    struct Card {
      const char* file;
      double beat;  // seconds into the music: fully shown
      bool stretch;
    };
    // The drums' hits (the bars' first beats) in the music with the extra bar, and in the game's own.
    static constexpr Card kWithTrg[] = {{"card1", 0.52, false}, {"card2", 2.44, false}, {"card3", 4.42, false},
                                        {"card4", 6.25, false}, {"trg", 8.10, false},   {"card5", 9.91, true}};
    static constexpr Card kGame[] = {{"card1", 0.52, false}, {"card2", 2.44, false}, {"card3", 4.42, false},
                                     {"card4", 6.27, false}, {"card5", 8.08, true}};
    // The notice first, without music; then the music, its first sound a quarter second before EA's hit.
    constexpr double kNotice = 3.0, kIn = 0.25, kOut = 0.30, kNoticeFade = 0.4;
    if (intro_at_ < 0) {
      intro_at_ = now, intro_music_ = false;
      REXLOG_INFO("BF intro: the startup cards");
    }
    const double t = now - intro_at_;
    if (t >= kNotice && !intro_music_) {
      std::error_code ec;
      intro_music_ = true;
      intro_trg_ = fs::exists(dir / "intro.wav", ec) && fs::exists(dir / "trg.png", ec);
      PlaySoundOnce(dir / (intro_trg_ ? "intro.wav" : "logos.wav"));
      REXLOG_INFO("BF intro: the music, {}", intro_trg_ ? "with the TRG Studios card" : "the game's own five cards");
    }
    const bool trg = intro_trg_;
    const Card* cards = trg ? kWithTrg : kGame;
    const int count = trg ? int(std::size(kWithTrg)) : int(std::size(kGame));
    const double music_end = trg ? 14.15 : 12.33;  // the music's last sound (its tail has faded by then)
    d->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(0, 0, 0, 255));
    const bool skip = in.accept || in.back || in.start || ImGui::IsMouseClicked(ImGuiMouseButton_Left);
    if (t > kNotice + music_end + 0.1 || (skip && t > 0.3)) {
      REXLOG_INFO("BF intro: {} after {:.1f} s", skip ? "skipped" : "done", t);
      StopSounds();
      intro_at_ = -1;
      AfterIntro();
      return;
    }
    const char* file = nullptr;
    bool stretch = false;
    double shown = 0;
    if (t < kNotice) {
      file = "esrb", stretch = true;
      shown = std::min({1.0, t / kNoticeFade, (kNotice - t) / kNoticeFade});
      // The logo cards read while the notice shows, one a frame from 1 s on (nothing drawn: no area), so none is
      // decoded on its own beat.
      static constexpr const char* kWarm[] = {"card1", "card2", "card3", "card4", "trg", "card5"};
      if (t > 1.0) {
        const ImVec2 none(-8, -8);
        kit::DrawImageFile(d, dir / (std::string(kWarm[ImGui::GetFrameCount() % 6]) + ".png"), none, none);
      }
    } else {
      const double m = t - kNotice;
      for (int i = 0; i < count; ++i) {
        const double from = cards[i].beat - kIn, to = i + 1 < count ? cards[i + 1].beat - kIn : music_end;
        if (m < from || m >= to) continue;
        const double out = i + 1 < count ? kOut : 0.9;  // the title fades out with the music
        file = cards[i].file, stretch = cards[i].stretch;
        shown = std::min({1.0, (m - from) / kIn, (to - m) / out});
        break;
      }
    }
    if (!file) return;
    // Each card filling the window's height at 16:9, centred: the 2:1 cards cropped at their sides, the squares
    // stretched.
    const float h = sz.y, w = h * 16.0f / 9.0f;
    const ImVec2 a((sz.x - w) * 0.5f, 0), b((sz.x + w) * 0.5f, h);
    kit::DrawImageFile(d, dir / (std::string(file) + ".png"), a, b, stretch);
    if (shown < 1) d->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(0, 0, 0, int(255 * std::clamp(1 - shown, 0.0, 1.0))));
  }

  // The player's name from Settings > Gameplay or Home's Edit (the setup's own account page is page 3).
  void BeginName(std::function<void()> done) {
    (void)done;
    BeginAccount(false);
  }

 private:
  void FinishSetup(const fs::path& game_dir) {
    REXLOG_INFO("BF setup: the game is in {}", game_dir.string());
    page_ = Page::kShaders, row_ = 0;  // until the launcher takes over (done: BeginLauncher, then the shader page)
    pre_game_ = false;
    just_installed_ = true;  // the shader page next, without the startup cards (BeginLauncher, AfterIntro)
    if (auto done = std::move(setup_done_)) done(game_dir);
  }

  bool pre_game_ = false;  // the first start's pages, before the game runs: our own pad reads (HostPad)
  bool just_installed_ = false;  // the setup just installed the game: its shader page comes next (AfterIntro)
  bool launcher_first_ = false;  // the launcher showed before the game (BeginLauncher); BF signs in only after Play
  bool played_ = false;          // Play started the game: after its shaders the launcher closes
  std::function<void()> start_game_;
  uint16_t host_last_ = 0;
  bool host_reads_ = false;
  std::atomic<int> classify_press_{0};  // a press to classify: 1 from the game's read, 2 from XInput (HostPad)
  std::chrono::steady_clock::time_point game_pad_at_{};  // the game's last pad read (pad_mutex_)
  RawPad raw_pad_;                                         // the controller's whole state (pad_mutex_, PadRaw)
  std::chrono::steady_clock::time_point raw_pad_at_{};
  double pad_capture_at_ = 0;                              // when the controller page's slot began to wait
  bool pad_armed_ = false;                                 // the controller let go since: its next press counts

  // The controller, read here while nothing else does (the first start's pages). XInput's buttons are the console's,
  // so Pad() takes them as the game's reads.
  void HostPad() {
    // Ours: in a split screen this game's own controllers alone, as SDL has them (split_screen.h).
    // So are they where XInput knows of none (below): a PlayStation controller found no way through these pages.
    const auto by_sdl = [this] {
      bf::reborn::split_screen::Controller now;
      if (!bf::reborn::split_screen::read_controllers(now)) return;
      RawPad raw;
      raw.buttons = now.buttons, raw.lt = now.left_trigger, raw.rt = now.right_trigger;
      for (int a = 0; a < 4; ++a) raw.axis[a] = now.sticks[a];
      host_last_ = now.buttons;
      PadRaw(raw);
      Pad(now.buttons, now.sticks[0], now.sticks[1]);
    };
    static const bool made_up = std::getenv("BF_SPLIT_PADS") != nullptr;  // a test's controllers are SDL's
    if (made_up || bf::reborn::split_screen::first() || bf::reborn::split_screen::second()) return by_sdl();
#if defined(_WIN32)
    using GetStateFn = DWORD(WINAPI*)(DWORD, void*);
    static const GetStateFn get_state = [] {
      HMODULE m = LoadLibraryA("xinput1_4.dll");
      if (!m) m = LoadLibraryA("xinput9_1_0.dll");
      return m ? reinterpret_cast<GetStateFn>(GetProcAddress(m, "XInputGetState")) : nullptr;
    }();
    if (!get_state) return;
    struct {
      DWORD packet;
      WORD buttons;
      BYTE lt, rt;
      SHORT lx, ly, rx, ry;
    } state{};
    // The first controller connected (the player's may not be the first slot).
    // With none, the slots are tried again once a second (a read of an empty slot is slow).
    static DWORD slot = 0;
    static double none_at = -10;
    if (slot == 4 && MenuTime() - none_at < 1.0) return by_sdl();
    if (slot == 4 || get_state(slot, &state) != 0) {
      DWORD i = 0;
      while (i < 4 && get_state(i, &state) != 0) ++i;
      slot = i;
      if (i == 4) {
        none_at = MenuTime();
        return;
      }
    }
#if defined(BF_DEV_TOOLS)
    // BF_DEV_HOST_PAD=<s>:<button>,... (tests): presses on the controller this reads, from the process start (a, b,
    // x, y, start, back, up, down, left, right; 0.12 s each).
    static const std::vector<std::pair<double, uint16_t>> script = [] {
      std::vector<std::pair<double, uint16_t>> out;
      const char* v = std::getenv("BF_DEV_HOST_PAD");
      static const std::pair<const char*, uint16_t> kNames[] = {
          {"start", 0x0010}, {"back", 0x0020}, {"up", 0x0001}, {"down", 0x0002}, {"left", 0x0004},
          {"right", 0x0008}, {"a", 0x1000},    {"b", 0x2000},  {"x", 0x4000},    {"y", 0x8000}};
      for (const char* c = v ? v : ""; *c;) {
        const double at = std::atof(c);
        while (*c && *c != ':') ++c;
        if (*c) ++c;
        uint16_t b = 0;
        for (const auto& [name, bit] : kNames)
          if (!std::strncmp(c, name, std::strlen(name))) {
            b = bit;
            break;
          }
        out.push_back({at, b});
        while (*c && *c != ',') ++c;
        if (*c) ++c;
      }
      return out;
    }();
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - g_dev_began).count();
    for (const auto& [at, b] : script)
      if (t >= at && t < at + 0.12) state.buttons |= b;
#endif
    host_last_ = state.buttons;
    Pad(state.buttons, state.lx, state.ly);
#else
    // Linux: SDL's gamepads (the runtime's own input backend, input_backend "sdl"; XInput is Windows only, so before
    // this the launcher read no controller there: TekRantGaming, 11 Nov 2026, the ROG Ally's built in controller did nothing on
    // the menus). Every gamepad connected, merged as the runtime merges the one player's (bf1943_app.h): a handheld
    // shows several (the Ally's built in one through InputPlumber, Steam's virtual ones), and any of them may be the
    // one in the player's hands. Buttons by position as XInput's (the bottom face button is A on every layout), the
    // left stick pushed furthest, up positive. The runtime's driver opens the same pads; SDL counts the opens.
    static const bool sdl_ok = [] {
      const bool ok = SDL_InitSubSystem(SDL_INIT_GAMEPAD);
      if (!ok) REXLOG_WARN("BF launcher: SDL's gamepads could not start: {}", SDL_GetError());
      return ok;
    }();
    if (!sdl_ok) return;
    static std::map<SDL_JoystickID, SDL_Gamepad*> pads;
    static double scanned_at = -10;
    SDL_UpdateGamepads();
    if (MenuTime() - scanned_at >= 1.0) {  // the pads connected, looked over once a second
      scanned_at = MenuTime();
      int count = 0;
      SDL_JoystickID* ids = SDL_GetGamepads(&count);
      std::map<SDL_JoystickID, SDL_Gamepad*> now;
      for (int i = 0; i < count; ++i) {
        if (auto it = pads.find(ids[i]); it != pads.end()) now[ids[i]] = it->second, pads.erase(it);
        else if (SDL_Gamepad* g = SDL_OpenGamepad(ids[i])) {
          const char* name = SDL_GetGamepadName(g);
          REXLOG_INFO("BF launcher: reads the controller \"{}\" (SDL)", name ? name : "?");
          now[ids[i]] = g;
        }
      }
      SDL_free(ids);
      for (auto& [id, g] : pads) {  // gone
        REXLOG_INFO("BF launcher: a controller was disconnected");
        SDL_CloseGamepad(g);
      }
      pads = std::move(now);
    }
    if (pads.empty()) return;
    static constexpr std::pair<SDL_GamepadButton, uint16_t> kButtons[] = {
        {SDL_GAMEPAD_BUTTON_DPAD_UP, 0x0001},        {SDL_GAMEPAD_BUTTON_DPAD_DOWN, 0x0002},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, 0x0004},      {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, 0x0008},
        {SDL_GAMEPAD_BUTTON_START, 0x0010},          {SDL_GAMEPAD_BUTTON_BACK, 0x0020},
        {SDL_GAMEPAD_BUTTON_LEFT_STICK, 0x0040},     {SDL_GAMEPAD_BUTTON_RIGHT_STICK, 0x0080},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, 0x0100},  {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, 0x0200},
        {SDL_GAMEPAD_BUTTON_SOUTH, 0x1000},          {SDL_GAMEPAD_BUTTON_EAST, 0x2000},
        {SDL_GAMEPAD_BUTTON_WEST, 0x4000},           {SDL_GAMEPAD_BUTTON_NORTH, 0x8000}};
    uint16_t buttons = 0;
    int16_t lx = 0, ly = 0;
    RawPad raw;
    for (const auto& [id, pad] : pads) {
      for (const auto& [button, bit] : kButtons)
        if (SDL_GetGamepadButton(pad, button)) buttons |= bit;
      const int16_t x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX);
      const int16_t y = int16_t(std::clamp(-int(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY)), -32768, 32767));
      if (std::abs(x) > std::abs(lx)) lx = x;
      if (std::abs(y) > std::abs(ly)) ly = y;
      // The rest for the controller page (CapturePad): the triggers and the right stick too.
      const int16_t axes[4] = {x, y, SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX),
                               int16_t(std::clamp(-int(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY)), -32768, 32767))};
      for (int a = 0; a < 4; ++a)
        if (std::abs(axes[a]) > std::abs(raw.axis[a])) raw.axis[a] = axes[a];
      raw.lt = std::max<uint8_t>(raw.lt, uint8_t(std::clamp(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) / 128, 0, 255)));
      raw.rt = std::max<uint8_t>(raw.rt, uint8_t(std::clamp(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) / 128, 0, 255)));
    }
    host_last_ = buttons;
    raw.buttons = buttons;
    PadRaw(raw);
    Pad(buttons, lx, ly);
#endif
  }
  fs::path setup_dir_;
  std::function<void(fs::path)> setup_done_;
  std::shared_ptr<install::Progress> setup_progress_;  // shared with the install's thread (detached: quitting mid way)
  // An HD texture pack being imported (its copy's thread, detached): percent copied, -1 idle; the last result.
  struct HdImport {
    std::atomic<int> percent{-1};
    std::atomic<bool> turn_on{false};  // imported: HD textures on (by the menu's own thread)
    std::mutex mutex;
    std::string result;
  };
  std::shared_ptr<HdImport> hd_import_ = std::make_shared<HdImport>();
  std::string setup_error_;

  // What a row does. BF's own rows are pressed for the player (its selection moved there, then A); what happens next
  // is BF's, measured in runs origpause3 to pause1g and menu2a: a screen of its own (back with B, and A going one
  // screen deeper), the scoreboard (its B goes back to the match), a question (B back, A ends the pause), nothing on
  // PC (Help & Options and Achievements in the pause: Xbox screens), or leaving the match. Join match with friends
  // opens BF's Squad match and Create private match its Private match: their B asks "This will cancel your squad
  // (private) match" and only A (OK) goes back (runs menu3b, menu4c).
  enum class Does { kOurs, kScreen, kScreenThenGame, kScreenThenOk, kQuestion, kNothing, kLeave, kHelp };
  struct ListItem {
    const char* name;
    int bf_row;  // BF's own row (from its first), -1: ours
    Does does;
  };
  // The main menu (TekRantGaming's pick, 6 Nov 2026: BF's own list, ours added inside it, a little tighter so it keeps BF's
  // height): BF's eight rows in its order, with Server browser under Quick match and PC settings under Help &
  // options. Quick match is ours (the busiest server with room, as BF's would).
  static constexpr ListItem kMainItems[] = {
      {N_("QUICK MATCH"), 0, Does::kOurs},          {N_("SERVER BROWSER"), -1, Does::kOurs},
      {N_("JOIN MATCH WITH FRIENDS"), 1, Does::kScreenThenOk},
      {N_("CUSTOM MATCH"), -1, Does::kOurs},
      {N_("STATS & AWARDS"), 3, Does::kScreen},
      {N_("PC SETTINGS"), -1, Does::kOurs},         {N_("ACHIEVEMENTS"), 5, Does::kNothing},
      {N_("LEADERBOARDS"), 6, Does::kScreen},       {N_("HELP"), -1, Does::kOurs},
      {N_("RETURN TO GAME LIBRARY"), 7, Does::kScreen}};
  // A main menu row by its name (the pages that go back to it).
  static int MainRowOf(const char* name) {
    for (int i = 0; i < int(std::size(kMainItems)); ++i)
      if (std::string(kMainItems[i].name) == name) return i;
    return 0;
  }
  // The pause (TekRantGaming's pick: BF's own list as it is, PC settings added under its last row).
  static constexpr ListItem kPauseItems[] = {
      {N_("MY SQUAD"), 0, Does::kScreen},       {N_("SCOREBOARD"), 1, Does::kScreenThenGame},
      {N_("HELP & OPTIONS"), 2, Does::kHelp},    {N_("LEADERBOARDS"), 3, Does::kScreen},
      {N_("ACHIEVEMENTS"), 4, Does::kNothing},  {N_("EXIT GAME"), 5, Does::kLeave},
      {N_("SUICIDE"), 6, Does::kQuestion},      {N_("PC SETTINGS"), -1, Does::kOurs}};
  static constexpr int kPauseSettings = 7;

  // BF's row `it.bf_row`: its selection moved there from where it is (BF keeps it), then A. Returns the presses.
  std::vector<std::pair<double, uint16_t>> BfRowPresses(int& cursor, int row) {
    std::vector<std::pair<double, uint16_t>> presses;
    // 0.5 s apart: at 0.3 BF's pause list dropped one of five Downs and Exit Game landed on Achievements (run exit6).
    for (int r = cursor; r != row; r += row > r ? 1 : -1)
      presses.push_back({presses.empty() ? 0.15 : 0.5, row > r ? kPadDown : kPadUp});
    presses.push_back({presses.empty() ? 0.15 : 0.5, kPadA});
    cursor = row;
    return presses;
  }

  // Our main menu (TekRantGaming, 10 Nov 2026: ours in place of the game's, docs/MENUS-PLAN.md): the game's own menu is never
  // shown; the maps from the air (their pictures from the player's files, one after another) under the same column as
  // the pause. Quick Match, the server browser and Settings are ours (the join by the game's own startQuickMatch);
  // the game's other options still open the game's own screens for now (their presses, until our pages for them are
  // built: the plan's section 3).
  double main_map_at_ = -1;
  int main_map_ = 0;

  // fixed (0 to 3, the order of kMaps): that map only (the map being joined, or the one a private match plays), faded
  // in when it changes; -1: the four in turn.
  void MainBackdrop(ImDrawList* d, ImVec2 sz, int fixed = -1) {
    static constexpr const char* kMaps[] = {"wake", "guadalcanal", "iwo", "coral"};
    const double now = MenuTime();
    if (main_map_at_ < 0) main_map_at_ = now;
    if (fixed >= 0 && fixed < 4 && fixed != main_map_) main_map_ = fixed, main_map_at_ = now;
    else if (fixed < 0 && now - main_map_at_ > 16) main_map_ = (main_map_ + 1) % 4, main_map_at_ = now;
    const float t = float(now - main_map_at_);
    // A slow drift over the picture, a little larger than the window (with one map held, back and forth).
    const float td = fixed < 0 ? t : (std::fmod(t, 32.0f) < 16.0f ? std::fmod(t, 32.0f) : 32.0f - std::fmod(t, 32.0f));
    const float z = 1.08f + 0.004f * td, ox = -sz.x * (z - 1) * (0.2f + 0.02f * td), oy = -sz.y * (z - 1) * 0.5f;
    d->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(12, 14, 11, 255));
    kit::DrawImageFile(d, UserDir() / "cache" / "extracted" / "maps" / (std::string(kMaps[main_map_]) + ".png"),
                       ImVec2(ox, oy), ImVec2(ox + sz.x * z, oy + sz.y * z));
    d->AddRectFilledMultiColor(ImVec2(0, 0), sz, IM_COL32(6, 7, 5, 200), IM_COL32(6, 7, 5, 70),
                               IM_COL32(6, 7, 5, 110), IM_COL32(6, 7, 5, 230));
    const float fade = t < 0.8f ? 1.0f - t / 0.8f : 0.0f;  // each new map comes in from black
    if (fade > 0) d->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(6, 7, 5, int(255 * fade)));
  }

  // The flying notice (TekRantGaming, 11 Nov 2026): Home and the main menu told players to avoid flying a plane on
  // mouse and keyboard until a later update fixed it. That update is 0.4.0 (pull request 11's mouse flying, in on
  // his word, 13 Nov 2026), so the notice says what is new. A box `w` wide whose top right corner is `tr`; `u` is
  // the menus' unit (one pixel of a 1080 high window).
  static void FlyingNotice(ImDrawList* d, ImVec2 tr, float w, float u) {
    const kit::Fonts& f = kit::GetFonts();
    const std::string label = TR("PLAYTEST NOTICE");
    const std::string heading = TR("NEW: PLANES FLY WITH THE MOUSE");
    const std::string body = TR("The mouse moves the stick: left and right roll, back and forward pitch. A and D are "
                             "the rudder. Tell us how it feels.");
    const float pad = 24 * u, x = tr.x - w + 6 * u + pad, tw = w - 6 * u - 2 * pad;
    // The heading on one line: smaller when the box is narrow.
    const float k = std::min(1.0f, tw / std::max(1.0f, kit::SpacedWidth(f.ui_bold, 27 * u, heading, 2 * u)));
    const float hs = 27 * u * k, bs = 20 * u;
    const float h = pad + 15 * u + 14 * u + hs * 1.2f + 10 * u + kit::WrappedHeight(f.typed, bs, body, tw) + pad;
    const ImVec2 a(tr.x - w, tr.y), b(tr.x, tr.y + h);
    kit::Rail(d, a, b, u, IM_COL32(15, 17, 13, 226));  // the new UI: dark film glass
    d->AddRectFilled(a, ImVec2(a.x + 6 * u, b.y), kit::kStamp);
    float y = a.y + pad;
    kit::Spaced(d, f.typed, 15 * u, ImVec2(x, y), kit::kStamp, label, 3 * u);
    y += 15 * u + 14 * u;
    kit::Spaced(d, f.ui_bold, hs, ImVec2(x, y), kit::kCream, heading, 2 * u * k);
    y += hs * 1.2f + 10 * u;
    kit::Wrapped(d, f.typed, bs, ImVec2(x, y), kit::kKhakiText, body, tw);
  }

  void MainPage(ImDrawList* d, float s, ImGuiIO& io, const Input& in_raw) {
    (void)s;
    const ImVec2 sz = io.DisplaySize;
    const kit::Fonts& f = kit::GetFonts();
    const float u = sz.y / 1080.0f;
    const bool at_menu = MenuDriverStage() == 2;
    Input in = in_raw;
    if (handing_over_ >= 0) {  // the game's presses for one of its rows still running
      in = {};
      if (BfPressesDone()) {
        std::lock_guard<std::mutex> lock(pad_mutex_);
        passing_ = handing_over_, passing_main_ = true, passing_depth_ = 0, passing_asked_ = false;
        handing_over_ = -1;
        open_ = false;
        return;
      }
    }
    MainBackdrop(d, sz);
    const int count = int(std::size(kMainItems));
    if (in.up) row_ = (row_ + count - 1) % count;
    if (in.down) row_ = (row_ + 1) % count;
    if (in.back && handing_over_ < 0 && !SkipLauncher()) {  // Home, the launcher (docs/LAUNCHER-PLAN.md, 2.3)
      page_ = Page::kHome;
      return;
    }
    const float cx0 = sz.x * 0.05f, cx1 = cx0 + 600 * u;
    d->AddRectFilled(ImVec2(0, 0), ImVec2(cx1, sz.y), IM_COL32(15, 17, 13, 226));
    d->AddRectFilled(ImVec2(cx1, 0), ImVec2(cx1 + 2 * u, sz.y), IM_COL32(201, 183, 122, 110));
    kit::Brand(d, ImVec2(cx0, 58 * u), u * 0.9f);
    const float hy = 150 * u;
    kit::Spaced(d, f.typed, 20 * u, ImVec2(cx0, hy), kit::kKhakiDim, TR("PACIFIC THEATRE, 1943"), 4 * u);
    Text(d, f.stencil, 88 * u, ImVec2(cx0 - 4 * u, hy + 24 * u), kit::kCream, TR("MULTIPLAYER"));
    d->AddRectFilled(ImVec2(cx0, hy + 126 * u), ImVec2(cx0 + 64 * u, hy + 132 * u), kit::kStamp);
    const float ry = hy + 168 * u, rh = 62 * u;
    int clicked = -1;
    for (int i = 0; i < count; ++i) {
      const ListItem& it = kMainItems[i];
      const ImVec2 a(cx0 - 28 * u, ry + rh * i), b(cx1, ry + rh * (i + 1));
      const bool sel = i == row_;
      const bool waits = it.bf_row >= 0 && it.does != Does::kOurs && !at_menu;  // the game's, once it is signed in
      const bool hover = ImGui::IsMouseHoveringRect(a, b);
      if (hover && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) row_ = i;
      if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked = i;
      if (sel) {
        d->AddRectFilled(a, b, IM_COL32(201, 183, 122, 26));
        d->AddRectFilled(a, ImVec2(a.x + 8 * u, b.y), kit::kStamp);
      }
      d->AddRectFilled(ImVec2(cx0, b.y - 1 * u), ImVec2(cx1 - 40 * u, b.y), IM_COL32(201, 183, 122, 30));
      if (!kit::kNewUi)  // the new UI numbers only a sequence
        kit::Spaced(d, f.typed, 15 * u, ImVec2(cx0, a.y + 23 * u), sel ? kit::kStamp : kit::kKhakiDim,
                  fmt::format("{:02d}", i + 1), 2 * u);
      const std::string name = std::string(it.name) == "PC SETTINGS" ? TR("SETTINGS")
                               : std::string(it.name) == "RETURN TO GAME LIBRARY" ? TR("QUIT GAME") : TR(it.name);
      kit::Spaced(d, f.ui_bold, 33 * u, ImVec2(cx0 + 52 * u, a.y + 13 * u),
                  waits ? kit::kKhakiDim : sel ? kit::kCream : kit::kKhakiText, name, 3 * u);
    }
    // The selected row's card, at the right, and the backend's numbers.
    static const std::map<std::string, const char*> kAbout = {
        {"QUICK MATCH", N_("Straight into the busiest server with room.")},
        {"SERVER BROWSER", N_("Every Reborn and community server: maps, players and ping.")},
        {"JOIN MATCH WITH FRIENDS", N_("The game's own friends list and invitations.")},
        {"CUSTOM MATCH", N_("Host a match on this PC for you and your friends: pick the map, then play. Friends "
                                 "join it by Direct connect.")},
        {"STATS & AWARDS", N_("Your service record: rank, awards and best rounds.")},
        {"HELP & OPTIONS", N_("The game's controls, its own settings and how to play.")},
        {"PC SETTINGS", N_("Display, graphics, audio, controls (the game's own options with them) and gameplay.")},
        {"ACHIEVEMENTS", N_("The game's achievements, and Reborn's own.")},
        {"LEADERBOARDS", N_("Where you stand among every player.")},
        {"HELP", N_("The game's tutorial on Wake Island, its controls on foot, in vehicles and in planes, and the credits.")},
        {"RETURN TO GAME LIBRARY", N_("Close Battlefield 1943.")}};
    {
      const ListItem& it = kMainItems[row_];
      const float w = 620 * u;
      const ImVec2 ca(sz.x * 0.95f - w, sz.y * 0.62f), cb(sz.x * 0.95f, sz.y * 0.62f + 170 * u);
      kit::Rail(d, ca, cb, s, IM_COL32(15, 17, 13, 210));  // the new UI: dark film glass
      d->AddRectFilled(ca, ImVec2(ca.x + 6 * u, cb.y), kit::kStamp);
      const std::string name = std::string(it.name) == "PC SETTINGS" ? TR("SETTINGS")
                               : std::string(it.name) == "RETURN TO GAME LIBRARY" ? TR("QUIT GAME") : TR(it.name);
      kit::Spaced(d, f.ui_bold, 30 * u, ImVec2(ca.x + 30 * u, ca.y + 22 * u), kit::kCream, name, 3 * u);
      const auto about = kAbout.find(it.name);
      kit::Wrapped(d, f.typed, 20 * u, ImVec2(ca.x + 30 * u, ca.y + 74 * u), kit::kKhakiText,
                   about == kAbout.end() ? "" : TR(about->second), w - 60 * u);
    }
    FlyingNotice(d, ImVec2(sz.x * 0.95f, 200 * u), 620 * u, u);  // under the stamp, above the card
    const auto servers = list_.servers();
    int players = 0;
    for (const auto& sv : servers) players += sv.players;
    const ServerNotice notice = list_.notice();
    const std::string online = !list_.asked()       ? TR("CONNECTING")
                               : notice.active()    ? TRF("SERVERS CLOSED \xC2\xB7 {}", Upper(notice.title))
                               : !list_.reachable() ? TR("SERVERS NOT REACHABLE")
                               : fmt::format("{} {}  /  {} {}", servers.size(), servers.size() == 1 ? TR("SERVER") : TR("SERVERS"),
                                             players, players == 1 ? TR("PLAYER") : TR("PLAYERS"));
    const float ow = kit::SpacedWidth(f.typed, 18 * u, online, 3 * u);
    d->AddCircleFilled(ImVec2(sz.x * 0.95f - ow - 22 * u, sz.y - 64 * u), 6 * u,
                       list_.reachable() ? kit::kGreenBright : kit::kStamp);
    kit::Spaced(d, f.typed, 18 * u, ImVec2(sz.x * 0.95f - ow, sz.y - 74 * u), kit::kKhakiText, online, 3 * u);
    // The prompts.
    const float py = sz.y - 64 * u;
    float x = cx0;
    x += kit::Glyph(d, PromptStyle(), kit::Button::kA, "Enter", ImVec2(x, py), 34 * u) + 10 * u;
    x += kit::Spaced(d, f.ui_bold, 24 * u, ImVec2(x, py - 14 * u), kit::kKhakiText, TR("SELECT"), 3 * u) + 34 * u;
    if (!SkipLauncher()) {
      x += kit::Glyph(d, PromptStyle(), kit::Button::kB, "Esc", ImVec2(x, py), 34 * u) + 10 * u;
      kit::Spaced(d, f.ui_bold, 24 * u, ImVec2(x, py - 14 * u), kit::kKhakiText, TR("HOME"), 3 * u);
    }
    if (in.accept) clicked = row_;
    if (clicked < 0) return;
    row_ = clicked;
    const ListItem& it = kMainItems[clicked];
    const std::string name = it.name;
    REXLOG_INFO("BF main menu: {}", name);
    if (name == "QUICK MATCH") return OpenModes(true);
    if (name == "SERVER BROWSER") return OpenModes(false);  // straight to the list (OpenModes)
    if (name == "PC SETTINGS") {
      page_ = Page::kSettings, row_ = 0, from_pause_ = false, from_home_ = false;
      return;
    }
    if (name == "STATS & AWARDS") {  // ours (StatsPage), in place of the game's screen
      page_ = Page::kStats;
      return;
    }
    if (name == "HELP") {  // ours (HelpPage): the rest of the game's Help & Options
      page_ = Page::kHelp, help_row_ = 0;
      return;
    }
    if (name == "CUSTOM MATCH") {  // ours (PrivateMatchPage): our own server on this PC, then joined
      OpenCustomMatch();  // ours: its page as one list
      return;
    }
    if (name == "JOIN MATCH WITH FRIENDS") {  // ours (FriendsPage): the players online and their servers
      page_ = Page::kFriends, fr_row_ = 0, fr_asked_at_ = -100;
      return;
    }
    if (name == "LEADERBOARDS") {  // ours (LeaderboardsPage): every player's totals from our backend
      page_ = Page::kLeaderboards, lb_from_pause_ = false, lb_asked_at_ = -100;
      return;
    }
    if (name == "ACHIEVEMENTS") {  // ours (AchievementsPage): the game's list and this player's unlocks
      page_ = Page::kAchievements, ach_scroll_ = 0, ach_from_pause_ = false;
      return;
    }
    if (name == "RETURN TO GAME LIBRARY") {  // quits as the window's close button does
      if (quit_) quit_();
      return;
    }
    if (!at_menu) return;  // the game's own rows once it is signed in
    PressBfTimed(BfRowPresses(main_cursor_, it.bf_row));
    if (it.does != Does::kNothing) handing_over_ = clicked;
  }

  void ImportHdPack() {
    if (hd_import_->percent.load() >= 0) return;
    fs::path from;
#if defined(BF_DEV_TOOLS)
    if (const char* v = std::getenv("BF_DEV_HD_IMPORT"); v && *v) from = v;  // tests: no picker
#endif
    if (from.empty()) from = Pick(BrowseForHdPack);
    if (from.empty()) return;
    const fs::path to = HdPackPath(UserDir());
    std::shared_ptr<HdImport> state = hd_import_;
    {
      std::lock_guard lock(state->mutex);
      state->result.clear();
    }
    state->percent.store(0);
    std::thread([this, state, from, to] {
      std::string result = "Imported";
      std::error_code ec;
      std::ifstream in(from, std::ios::binary);
      char magic[4] = {};
      if (!in || !in.read(magic, 4) || std::memcmp(magic, "BFHD", 4) != 0) {
        result = N_("Not an HD texture pack");
      } else {
        fs::create_directories(to.parent_path(), ec);
        const fs::path tmp = to.string() + ".part";
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        const uint64_t total = std::max<uint64_t>(1, fs::file_size(from, ec));
        in.seekg(0);
        std::vector<char> buffer(8 << 20);
        uint64_t done = 0;
        while (in && out) {
          in.read(buffer.data(), std::streamsize(buffer.size()));
          const std::streamsize n = in.gcount();
          if (n <= 0) break;
          out.write(buffer.data(), n);
          done += uint64_t(n);
          state->percent.store(int(std::min<uint64_t>(99, done * 100 / total)));
        }
        out.close();
        if (done != total || !out) {
          result = N_("Could not copy it");
          fs::remove(tmp, ec);
        } else {
          bf::reborn::to_the_disk(tmp);  // ours: a power cut leaves no pack full of zeros, which nobody would look at again
          fs::rename(tmp, to, ec);
          if (ec) result = N_("Could not copy it");
          else bf::reborn::name_to_the_disk(to);
        }
      }
      if (result == "Imported") {
        REXLOG_INFO("BF settings: HD texture pack imported from {} ({} MB)", from.string(),
                    fs::file_size(to, ec) >> 20);
        state->turn_on.store(true);
      } else {
        REXLOG_WARN("BF settings: HD texture pack from {}: {}", from.string(), result);
      }
      {
        std::lock_guard lock(state->mutex);
        state->result = result == "Imported" ? N_("Imported: on at the next start") : result;
      }
      state->percent.store(-1);
    }).detach();
  }

  // The busiest server with room; false when there is none. (Until v0.4.0 the busiest that played the player's
  // movement. TekRantGaming, 13 Nov 2026: "we are dropping support for modern and going full in on classic being the
  // default": every server plays the game's own movement and aiming now, and there is nothing to choose.)
  double quick_waiting_ = 0;      // Quick Play waits for the list's first answer until this time (ImGui's)
  uint64_t quick_asked_at_ = 0;   // the list's answers when it began to wait
  int quick_event_ = 0;           // the kind of server Quick Play joins (the server type page: kEventAll, kEventNight...)
  bool QuickJoin() {
    const auto servers = list_.servers();
    const ServerInfo* best = nullptr;
    for (const auto& sv : servers)
      if (EventPasses(quick_event_, sv) && QuickBetter(sv, best)) best = &sv;
    if (!best) return false;
    REXLOG_INFO("BF menu: Quick Play joins {} ({} of {} players, {} servers listed)", best->name, best->players, best->max_players,
                servers.size());  // ours
    ServerInfo sv = *best;
    // Its ping, when the list has none (the browser pings only while it is open): the far server warning needs it.
    // At most a second, usually one round trip.
    if (sv.ping_ms < 0) sv.ping_ms = ServerList::PingOne(sv.address);
    Join(sv);
    return true;
  }
  // Quick Play's choice: never an experimental tick rate (75, 100: TekRantGaming, 0.4.1: "quick play will never put
  // you into one of these experimental" servers); 30 and 60 both, a server at this game's own rate first (60 since 14
  // Nov 2026, "all servers are going to be 60 Hertz": no restart to join it), then the busiest with room.
  static bool QuickBetter(const ServerInfo& sv, const ServerInfo* best) {
#if defined(BF_DEV_TOOLS)
    // BF_DEV_JOIN_FULL=1 (the join queue's tests): a full server is picked too, so the test's client waits in its queue.
    static const bool join_full = [] {
      const char* v = std::getenv("BF_DEV_JOIN_FULL");
      return v && *v == '1';
    }();
#else
    constexpr bool join_full = false;
#endif
    if ((sv.Tick() != 30 && sv.Tick() != 60) || (sv.players >= sv.max_players && !join_full)) return false;
    if (sv.needs_update) return false;  // a community server not updated to this game's version yet (server_list.h)
    if (!best) return true;
    // ours: the most players first (the rate decided before them); with as many, the one at this run's rate, then the nearer.
    if (sv.players != best->players) return sv.players > best->players;
    const bool own = sv.Tick() == TickRate(), best_own = best->Tick() == TickRate();
    if (own != best_own) return own;
    return sv.ping_ms >= 0 && (best->ping_ms < 0 || sv.ping_ms < best->ping_ms);
  }

  // An experimental server (0.4.1: any tick rate but 30; since 14 Nov 2026, every server at 60, only 75 and 100:
  // TekRantGaming, "we no longer need the warning that we previously had"): before it is joined from the server browser
  // (its list, Favourites, Direct connect) the player is warned in TekRantGaming's words (13 Nov 2026), and can only
  // connect anyway after 5 s. Not for Quick Play (it never picks one), the host's own Custom Match (chosen with its
  // warning on that page) or the join that follows a restart at the server's rate (the player was warned before it).
  // 0.4.6.3 (TekRantGaming, 14 Nov 2026): the official US Central servers play test a new server build; before one is
  // joined (any way: the browser, Home, Quick Play, Favourites, Direct connect) the player is warned in his words, with
  // Connect locked for 5 s and Cancel, in the same pop-up.
  // 0.4.7.1 (TekRantGaming, 16 Nov 2026, his pick of three wordings): a promoted community server (server_list.h
  // promoted: someone else's machine listed with ours) is introduced before it is joined, any way: whose it is, that it
  // is in good standing, and where to report problems, with the server's own description (often its owner's Discord).
  // No lock; "Don't show this again" (X, F) remembers the server (settings promoted_seen, by address).
  bool exp_promo_ = false;
  bool promo_dont_show_ = false;
  std::string promo_accepted_address_;  // the promoted server the player connected to this run
  bool PromoSeen(const std::string& address) const {
    const std::string seen = " " + settings_.Get("promoted_seen", "") + " ";
    return !address.empty() && seen.find(" " + address + " ") != std::string::npos;
  }
  bool exp_popup_ = false;
  bool exp_us_ = false;               // the pop-up is the US Central play test's warning, not the tick rate's
  ServerInfo exp_popup_server_;
  double exp_popup_at_ = 0;           // ImGui's time when it opened
  std::string exp_accepted_address_;  // the server the player chose to connect to anyway
  std::string us_accepted_address_;   // the US Central server the player chose to connect to after its warning
  static bool UsPlaytest(const ServerInfo& sv) { return sv.Reborn() && sv.region == "us-central"; }
  bool ExperimentalWarned(const ServerInfo& sv) {
    // 0.4.2: 60 Hz is no longer experimental (the default); the warning is for 75 and 100.
    const bool us = UsPlaytest(sv) && us_accepted_address_ != sv.address;
    const bool promo = sv.promoted && promo_accepted_address_ != sv.address && !PromoSeen(sv.address);
    const bool tick = sv.Tick() > 60 && exp_accepted_address_ != sv.address;
    if (!us && !promo && !tick) return true;
#if defined(BF_DEV_TOOLS)
    // Test joins: nobody to read it (BF_DEV_JOIN_WARNINGS=1: shown anyway, for the pop-up's own tests).
    if (std::getenv("BF_AUTO_JOIN") && !std::getenv("BF_DEV_JOIN_WARNINGS")) return true;
#endif
    exp_popup_ = true, exp_us_ = us, exp_promo_ = !us && promo, exp_popup_server_ = sv, exp_popup_at_ = MenuTime();
    popup_row_ = exp_promo_ ? 1 : 0, promo_dont_show_ = false;  // a promoted server's box starts on Connect
    if (us) REXLOG_INFO("BF join: {} is a US Central play test server: warned before joining", sv.name);
    else if (exp_promo_) REXLOG_INFO("BF join: {} is a promoted community server: introduced before joining", sv.name);
    else REXLOG_INFO("BF join: {} runs at an experimental {} Hz: warned before joining", sv.name, sv.Tick());
    return false;
  }
  // A far server (TekRantGaming, 20 Nov 2026: "if you're joining a server that has over 90 milliseconds of latency, you
  // get a pop-up warning advising you of this and recommending to play on a server closer to a region that you're
  // located in for a better performance, as you may experience rubber banding or overall poorer network
  // performance"). The ping is the server browser's (server_list.h; Direct connect pings what it finds). Not for joins
  // nobody chose on a list: this PC's own Custom Match or a LAN match, a friend's server from the Friends page (the
  // point is to play with them), the join again after a restart, and test runs' auto join.
  bool ping_popup_ = false;
  ServerInfo ping_popup_server_;
  std::string ping_accepted_address_;  // the far server the player chose to join anyway (not asked again this run)
  bool FarServerWarned(const ServerInfo& sv) {
    if (sv.ping_ms <= ping::kFarMs || ping_accepted_address_ == sv.address) return true;
    if (sv.player_hosted || pm_hosting_ || !own_backend_.empty()) return true;
#if defined(BF_DEV_TOOLS)
    // Test joins: nobody to read it (BF_DEV_JOIN_WARNINGS=1: shown anyway, for the pop-up's own tests).
    if (std::getenv("BF_AUTO_JOIN") && !std::getenv("BF_DEV_JOIN_WARNINGS")) return true;
#endif
    ping_popup_ = true, ping_popup_server_ = sv, popup_row_ = 0;  // starts on Back to the list
    REXLOG_INFO("BF join: {} is far away ({} ms, over {} ms): warned before joining", sv.name, sv.ping_ms, ping::kFarMs);
    return false;
  }
  void FarServerPopup(ImDrawList* d, ImGuiIO& io, Input in) {
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    const ServerInfo& sv = ping_popup_server_;
    d->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(10, 12, 8, 190));
    const ImVec2 a = st.P(330, 180), b = st.P(950, 450);
    const std::string region = sv.region.empty() ? std::string() : " \xC2\xB7 " + Upper(sv.region);
    const char* paragraphs[] = {
        TR("This server is far away from you. You may experience rubber-banding or overall poorer network performance."),
        TR("For a better game, we recommend playing on a server in a region closer to where you are located.")};
    {
      kit::Turn turn(d, ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f), -0.3f);
      kit::Paper(d, a, b, st.u);
      kit::Tape(d, ImVec2((a.x + b.x) * 0.5f, a.y), st(110), st(26), -3);
      kit::Heading(d, st(36), ImVec2(a.x + st(30), a.y + st(26)), kit::kInk, TR("HIGH PING"), st(1.5f), st(560));
      // The server, and its ping as the browser shows it (bars and ms).
      const float y0 = a.y + st(72);
      const float tw = kit::Spaced(d, f.typed, st(11), ImVec2(a.x + st(32), y0), kit::kStamp, Upper(sv.name) + region, st(1.5f));
      const float bx = a.x + st(32) + tw + st(14);
      const float bw = ping::DrawBars(d, bx, y0 + st(12), st(13), sv.ping_ms, IM_COL32(34, 36, 27, 45));
      kit::Spaced(d, f.typed, st(11), ImVec2(bx + bw + st(8), y0), ping::Colour(sv.ping_ms), fmt::format("{} MS", sv.ping_ms),
                  st(1.5f));
      float y = a.y + st(100);
      for (const char* para : paragraphs) {
        kit::Wrapped(d, f.ui, st(17), ImVec2(a.x + st(30), y), kit::kInkSoft, para, st(560));
        y += kit::WrappedHeight(f.ui, st(17), para, st(560)) + st(12);
      }
    }
    if (in.left || in.right || in.up || in.down) popup_row_ = 1 - popup_row_;
    int clicked = -1;
    float x = a.x + st(30);
    for (int i = 0; i < 2; ++i) {
      const char* label = i == 0 ? TR("Back to the list") : TR("Join anyway");
      const ImVec2 c0(x, b.y - st(70)), c1(x + st(250), b.y - st(26));
      const bool hover = ImGui::IsMouseHoveringRect(c0, c1);
      if (hover && io.MouseDelta.x + io.MouseDelta.y != 0) popup_row_ = i;
      const bool sel = popup_row_ == i;
      if (sel) d->AddRectFilled(ImVec2(c0.x, c0.y + st(4)), ImVec2(c1.x, c1.y + st(4)), kit::kGreenShadow);
      d->AddRectFilled(c0, c1, sel ? kit::kGreen : kit::kPaperCard);
      if (!sel) d->AddRect(c0, c1, kit::kBorder, 0, 0, st(2));
      const float lw = kit::TextWidth(f.ui_bold, st(20), label);
      kit::AddText(d, f.ui_bold, st(20), ImVec2((c0.x + c1.x - lw) * 0.5f, c0.y + st(8)),
                 sel ? IM_COL32(255, 255, 255, 255) : kit::kInk, label);
      if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked = i;
      x += st(270);
    }
    if (in.accept) clicked = popup_row_;
    if (in.back) clicked = 0;
    if (clicked < 0) return;
    ping_popup_ = false;
    if (clicked == 0) {
      REXLOG_INFO("BF join: the far server {} not joined (back to the list)", sv.name);
      // Back to the list to pick a closer one: the browser itself when the join came from elsewhere (Quick Play).
      if (page_ != Page::kServers && !InMatch()) OpenBrowser();
      return;
    }
    REXLOG_INFO("BF join: {} joined anyway ({} ms, far away)", sv.name, sv.ping_ms);
    ping_accepted_address_ = sv.address;
    const ServerInfo join = sv;
    Join(join);
  }
  void ExperimentalPopup(ImDrawList* d, ImGuiIO& io, Input in) {
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    d->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(10, 12, 8, 190));
    const ImVec2 a = st.P(300, 150), b = st.P(980, 500);
    const std::string first = TRF("You are connecting to an experimental server currently testing a {}Hz server tick rate.",
                                          exp_popup_server_.Tick());
    std::vector<const char*> paragraphs;
    const std::string promo_from = exp_popup_server_.description.empty() ? std::string()
                                   : TRF("From the server: {}", exp_popup_server_.description);
    if (exp_promo_) {
      paragraphs = {TR("This server is run by a member of our community. It's in good standing, so we've listed it "
                    "with ours on the Reborn tab as a Trusted Community Server."),
                    TR("If you run into any problems, let the server's owner know, or tell us on Discord.")};
      if (!promo_from.empty()) paragraphs.push_back(promo_from.c_str());
    } else if (exp_us_) {
      paragraphs = {TR("US Central servers are currently playtesting a new server build. You may experience issues on "
                    "this version."),
                    TR("It is recommended you stick to the EU servers if you're looking to have a stable experience. "
                    "However, we are actively collecting data from this US playtest."),
                    TR("Once this test is concluded, you will see parity between the US servers and EU servers. "
                    "Apologies for the inconvenience.")};
    } else {
      paragraphs = {
          first.c_str(),
          TR("This server is known to have potential game breaking issues. Increasing the server tick rate introduces "
          "changes to the physics engine, which is currently being decoupled from its original timing. This may cause "
          "unexpected behaviour, physics inconsistencies, broken mechanics or other gameplay issues."),
          TR("This server is available for testing and feedback purposes only. It is not representative of the stable "
          "gameplay experience and is not recommended for normal gameplay.")};
    }
    {
      kit::Turn turn(d, ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f), -0.3f);
      kit::Paper(d, a, b, st.u);
      kit::Tape(d, ImVec2((a.x + b.x) * 0.5f, a.y), st(110), st(26), -3);
      kit::Heading(d, st(36), ImVec2(a.x + st(30), a.y + st(26)), kit::kInk,
                   exp_promo_ ? TR("TRUSTED COMMUNITY SERVER") : exp_us_ ? TR("US CENTRAL PLAYTEST") : TR("EXPERIMENTAL SERVER"),
                   st(1.5f), st(620));
      kit::Spaced(d, f.typed, st(11), ImVec2(a.x + st(32), a.y + st(72)), kit::kStamp,
                  fmt::format("{} \xC2\xB7 {} HZ", exp_popup_server_.name, exp_popup_server_.Tick()), st(1.5f));
      float y = a.y + st(98);
      for (const char* para : paragraphs) {
        kit::Wrapped(d, f.ui, st(16), ImVec2(a.x + st(30), y), kit::kInkSoft, para, st(620));
        y += kit::WrappedHeight(f.ui, st(16), para, st(620)) + st(12);
      }
    }
    // A promoted server's "Don't show this again", above the buttons: X (F on a keyboard) or a click.
    if (exp_promo_) {
      const ImVec2 box0(a.x + st(30), b.y - st(108)), box1(box0.x + st(22), box0.y + st(22));
      const char* label = TR("Don't show this again for this server");
      const ImVec2 hit1(box1.x + st(12) + kit::TextWidth(f.ui, st(16), label), box1.y);
      d->AddRectFilled(box0, box1, kit::kPaperCard);
      d->AddRect(box0, box1, kit::kInk, 0, 0, st(2));
      if (promo_dont_show_) d->AddRectFilled(ImVec2(box0.x + st(5), box0.y + st(5)), ImVec2(box1.x - st(5), box1.y - st(5)), kit::kGreen);
      kit::AddText(d, f.ui, st(16), ImVec2(box1.x + st(12), box0.y + st(1)), kit::kInkSoft, label);
      const float gx = hit1.x + st(14);
      kit::Glyph(d, PromptStyle(), kit::Button::kX, KeyFor(kit::Button::kX), ImVec2(gx + st(11), (box0.y + box1.y) * 0.5f), st(22));
      if (in.x || (ImGui::IsMouseHoveringRect(box0, hit1) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)))
        promo_dont_show_ = !promo_dont_show_;
    }
    // Close, and Connect anyway: locked for its first 5 s (it counts down), then like any button. A promoted server's
    // Connect is never locked.
    const double left = exp_promo_ ? 0.0 : 5.0 - (MenuTime() - exp_popup_at_);
    const bool locked = left > 0;
    if (locked) popup_row_ = 0;
    else if (in.left || in.right || in.up || in.down) popup_row_ = 1 - popup_row_;
    int clicked = -1;
    float x = a.x + st(30);
    for (int i = 0; i < 2; ++i) {
      const char* go = exp_us_ || exp_promo_ ? TR("Connect") : TR("Connect anyway");
      const std::string label = i == 0 ? std::string(exp_us_ || exp_promo_ ? TR("Cancel") : TR("Close"))
                                       : locked ? fmt::format("{} ({})", go, int(std::ceil(left)))
                                                : std::string(go);
      const ImVec2 c0(x, b.y - st(70)), c1(x + st(250), b.y - st(26));
      const bool off = i == 1 && locked;
      const bool hover = ImGui::IsMouseHoveringRect(c0, c1);
      if (hover && !off && io.MouseDelta.x + io.MouseDelta.y != 0) popup_row_ = i;
      const bool sel = popup_row_ == i && !off;
      if (sel) d->AddRectFilled(ImVec2(c0.x, c0.y + st(4)), ImVec2(c1.x, c1.y + st(4)), kit::kGreenShadow);
      d->AddRectFilled(c0, c1, sel ? kit::kGreen : off ? kit::kPaperDim : kit::kPaperCard);
      if (!sel) d->AddRect(c0, c1, kit::kBorder, 0, 0, st(2));
      const float tw = kit::TextWidth(f.ui_bold, st(20), label);
      kit::AddText(d, f.ui_bold, st(20), ImVec2((c0.x + c1.x - tw) * 0.5f, c0.y + st(8)),
                 sel ? IM_COL32(255, 255, 255, 255) : off ? kit::kInkFaint : kit::kInk, label.c_str());
      if (hover && !off && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked = i;
      x += st(270);
    }
    if (in.accept) clicked = popup_row_;
    if (in.back) clicked = 0;
    if (clicked < 0) return;
    exp_popup_ = false;
    if (clicked == 0) {
      if (exp_promo_) REXLOG_INFO("BF join: the promoted community server {} not joined (cancelled)", exp_popup_server_.name);
      else if (exp_us_) REXLOG_INFO("BF join: the US Central play test server {} not joined (cancelled)", exp_popup_server_.name);
      else REXLOG_INFO("BF join: the experimental server {} not joined (closed)", exp_popup_server_.name);
      return;
    }
    if (exp_promo_) {
      promo_accepted_address_ = exp_popup_server_.address;
      if (promo_dont_show_ && !PromoSeen(exp_popup_server_.address)) {
        const std::string seen = settings_.Get("promoted_seen", "");
        settings_.values["promoted_seen"] = seen.empty() ? exp_popup_server_.address : seen + " " + exp_popup_server_.address;
        settings_.Save();
      }
      REXLOG_INFO("BF join: {} joined after the promoted community server's box{}", exp_popup_server_.name,
                  promo_dont_show_ ? " (not shown again for it)" : "");
      return Join(exp_popup_server_);  // the tick rate's warning still comes after, if it has one
    }
    if (exp_us_) {
      REXLOG_INFO("BF join: {} joined after the US Central play test warning", exp_popup_server_.name);
      us_accepted_address_ = exp_popup_server_.address;
    } else {
      REXLOG_INFO("BF join: {} joined anyway ({} Hz, experimental)", exp_popup_server_.name, exp_popup_server_.Tick());
      exp_accepted_address_ = exp_popup_server_.address;
    }
    Join(exp_popup_server_);
  }

  // A server of the other tick rate while the game already runs (its rate is fixed at its start): asked, then the
  // game starts again at that rate and joins (TickRejoinTick below finds it on Home).
  bool tick_popup_ = false;
  ServerInfo tick_popup_server_;
  std::string tick_join_address_;  // after such a restart: the server to join, by its address
  double tick_join_until_ = 0;
  // A match with a password (13 Nov 2026): the password is asked for (PasswordPopup) and shown to the match's host
  // (server_list.h KnockMatch) before the join; pw_passed_ is the match whose host has let this game in.
  bool pw_popup_ = false;
  ServerInfo pw_server_;
  std::string pw_text_, pw_error_, pw_passed_;
  void PasswordPopup(ImDrawList* d, ImGuiIO& io, Input in) {
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    d->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(10, 12, 8, 170));
    const ImVec2 a = st.P(390, 240), b = st.P(890, 460);
    kit::Paper(d, a, b, st.u);
    kit::Spaced(d, f.typed, st(8), ImVec2(a.x + st(28), a.y + st(24)), kit::kInkSection, TR("THIS MATCH HAS A PASSWORD"), st(2));
    kit::GameText(d, kit::GameFont::kHeadline, st(24), ImVec2(a.x + st(28), a.y + st(40)), kit::kInk, pw_server_.name);
    // the field: the keyboard types straight in
    {
      ImGuiContext& gctx = *ImGui::GetCurrentContext();
      gctx.PlatformImeData.WantTextInput = true;
      gctx.PlatformImeData.ViewportId = ImGui::GetMainViewport()->ID;
    }
    for (int i = 0; i < io.InputQueueCharacters.Size; ++i) {
      const ImWchar c = io.InputQueueCharacters[i];
      if (c > 32 && c < 127 && c != '"' && c != '\\' && pw_text_.size() < 24) pw_text_ += char(c), pw_error_.clear();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && !pw_text_.empty()) pw_text_.pop_back();
    const ImVec2 f0(a.x + st(28), a.y + st(86)), f1(b.x - st(28), a.y + st(122));
    d->AddRectFilled(f0, f1, IM_COL32(34, 36, 27, 22));
    d->AddRect(f0, f1, kit::kInk, 0, 0, 1.0f);
    const std::string shown = std::string(pw_text_.size(), '*') + (std::fmod(MenuTime(), 1.0) < 0.5 ? "_" : "");
    kit::AddText(d, f.ui_bold, st(14), ImVec2(f0.x + st(10), f0.y + (f1.y - f0.y - st(14) * 1.45f) * 0.5f), kit::kInk, shown.c_str());
    kit::Wrapped(d, f.ui, st(11), ImVec2(a.x + st(28), a.y + st(134)), pw_error_.empty() ? kit::kInkFaint : kit::kRed,
                 pw_error_.empty() ? std::string(TR("Ask the match's host for it. Enter joins, Esc goes back.")) : pw_error_,
                 b.x - a.x - st(56));
    const bool enter = ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter) || in.start;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape) || in.back) {
      pw_popup_ = false, pw_text_.clear(), pw_error_.clear();
      return;
    }
    if (!enter || pw_text_.empty()) return;
    const int answer = KnockMatch(pw_server_.address, settings_.Get("player_name", ""), pw_text_);
    REXLOG_INFO("BF join: the password for {} was {}", pw_server_.name,
                answer == 1 ? "right" : answer == 0 ? "wrong" : "not answered");
    if (answer == 1) {
      pw_popup_ = false, pw_text_.clear(), pw_error_.clear();
      pw_passed_ = pw_server_.gid + "@" + pw_server_.address;
      const ServerInfo sv = pw_server_;
      Join(sv);
    } else {
      pw_error_ = answer == 0 ? TR("That is not the password.")
                              : TR("The match's host does not answer. Try again in a moment.");
      pw_text_.clear();
    }
  }
  void Join(const ServerInfo& sv) {
    // Maintenance mode (server_list.h ServerNotice): the backend refuses every join; said at once, no round trip. On a
    // LAN match's own backend the main one's notice says nothing.
    if (const ServerNotice n = list_.notice(); n.active() && own_backend_.empty()) return ShowNotice(n, sv.name);
    // A community server that has not updated to this game's version yet (server_list.h needs_update): its pop-up,
    // before any other question. The reservation below refuses it as well (a list from before it said so).
    bool precheck = true;
#if defined(BF_DEV_TOOLS)
    // BF_DEV_NO_GATE_PRECHECK=1 (tests): neither gate asks the list's answer, so the reservation's refusal is what shows.
    if (const char* v = std::getenv("BF_DEV_NO_GATE_PRECHECK"); v && *v == '1') precheck = false;
#endif
    if (precheck && sv.needs_update && own_backend_.empty()) return ShowServerOutdated(sv.name, sv.version, "the list");
    if (sv.locked && pw_passed_ != sv.gid + "@" + sv.address) {
      pw_popup_ = true, pw_server_ = sv, pw_text_.clear(), pw_error_.clear();
      return;
    }
    if (!ExperimentalWarned(sv)) return;
    if (!FarServerWarned(sv)) return;
    pw_passed_.clear();
    if (!own_backend_.empty()) own_match_joined_ = true;
    if (sv.Tick() != TickRate() && !SetTickRate(sv.Tick())) {
      tick_popup_ = true, tick_popup_server_ = sv, popup_row_ = 1;
      REXLOG_INFO("BF join: {} runs at {} Hz and this run at {}: the game must start again to join it (asked)", sv.name,
                  sv.Tick(), TickRate());
      return;
    }
    // The version gate (server_list.h): a game older than the version players need is not let in, and says so with
    // the update pop-up. Asked of the list's last answer first (no round trip), then of the reservation itself.
    std::string needs = list_.required_version();
    if (!precheck) needs.clear();
    if (!needs.empty() && update::IsNewerVersion(needs, BfVersion())) return AskToUpdate(needs, sv.name, sv.gid);
    ServerNotice refusal;
    QueuePlace place;
    switch (list_.Reserve(sv.gid, &needs, &refusal, &place)) {
      case ServerList::Reserved::kYes: break;
      case ServerList::Reserved::kQueued: return EnterQueue(sv, place);  // full: a place in its queue (QueuePopup)
      case ServerList::Reserved::kOutdated: return AskToUpdate(needs, sv.name, sv.gid);
      case ServerList::Reserved::kRefused: return ShowNotice(refusal, sv.name);
      case ServerList::Reserved::kServerOutdated: return ShowServerOutdated(sv.name, refusal.kind, "the reservation");
      case ServerList::Reserved::kNo:
        REXLOG_WARN("BF join: {} could not be reserved (no answer from the server list, or the server is gone)", sv.name);
        menu_error_ = TR("Could not join that server: the server list did not answer. Try again in a moment.");
        menu_error_at_ = MenuTime();
        BrowserNote(TR("COULD NOT JOIN: THE SERVER LIST DID NOT ANSWER"));
        return;
    }
    JoinReserved(sv);
  }
  // Ours: in a split screen (split_screen.h) the second game goes where the first one plays, and leaves with it. Each is
  // a player of its own to the server.
  uint32_t split_place_ = 0;   // the first game's place that this one has followed
  double split_since_ = 0;     // the first game: since when it plays nowhere
  bool split_there_ = false;   // the first game told of a place that it is at
  void SplitScreenTick() {
    namespace split = bf::reborn::split_screen;
    if (split::first()) {
      const int stage = MenuDriverStage();  // past 5 it has failed, or is on the way back to the menus
      const bool there = (stage > 2 && stage < 6) || (page_ == Page::kJoining && !failed_) || queue_popup_;
      if (there) split_since_ = MenuTime();
      if (split_there_ && !there && MenuTime() - split_since_ > 2) split_there_ = false, split::tell_place("");
      split::tell_team(InMatch() && settings_.Get("split_teams", "together") != "server" ? comms::Team() : 0);
      SplitView((stage > 2 && stage < 6) || (page_ == Page::kJoining && !failed_), InMatch());
      SplitHint();
      return;
    }
    if (!split::second() || bf::reborn::menu_scene::mine()) return;
    SplitDevice();
    SplitHidden();
    const bool joining = page_ == Page::kJoining && !failed_;
    split::tell_state(InMatch() ? split::Second::kPlays : joining ? split::Second::kJoins : split::Second::kMenu);
    uint32_t number = 0;
    const std::string place = split::place(&number);
    SplitTeam(number);
    if (number == split_place_) {
      // This player left the match alone, or was not let in: Start goes back to the first one.
      if (!place.empty() && !InMatch() && !joining && open_ && MayFollow() && SplitRejoin()) split_place_ = split_teamed_ = 0;
      return;
    }
    if (InMatch()) {  // the first game left, or plays elsewhere now
      if (page_ != Page::kLeaving) {
        REXLOG_INFO("BF split screen: the first player left the match");
        if (place.empty()) split_place_ = number;
        open_ = true;
        Leave();
      }
      return;
    }
    if (joining || !MayFollow()) return;
    split_place_ = number;
    if (place.empty()) return;
    ServerInfo sv;
    std::string backend, key, value;
    int fesl_port = 0;
    for (size_t at = 0; at < place.size();) {
      const size_t end = std::min(place.find('\n', at), place.size());
      const std::string line = place.substr(at, end - at);
      at = end + 1;
      const size_t is = line.find('=');
      if (is == std::string::npos) continue;
      key = line.substr(0, is), value = line.substr(is + 1);
      const bool yes = value == "1";
      if (key == "gid") sv.gid = value;
      else if (key == "name") sv.name = value;
      else if (key == "address") sv.address = value;
      else if (key == "map") sv.map = value;
      else if (key == "backend") backend = value;
      else if (key == "port") fesl_port = std::atoi(value.c_str());
      else if (key == "max") sv.max_players = std::atoi(value.c_str());
      else if (key == "tick") sv.tick_hz = std::atoi(value.c_str());
      else if (key == "official") sv.official = yes;
      else if (key == "promoted") sv.promoted = yes;
      else if (key == "night") sv.night = yes;
      else if (key == "daybreak") sv.daybreak = yes;
      else if (key == "reborn_ops") sv.reborn_ops = yes;
      else if (key == "custom_world") sv.custom_world = yes;
      else if (key == "ctf") sv.ctf = yes;
      else if (key == "rush") sv.rush = yes;  // ours
      else if (key == "air") sv.air = yes;  // ours
      else if (key == "christmas") sv.christmas = yes;
      else if (key == "player_hosted") sv.player_hosted = yes;
      else if (key == "counts_classic") sv.counts_classic = yes;
      else if (key == "counts_nowhere") sv.counts_nowhere = yes;
      else if (key == "locked") sv.locked = yes;
    }
    // The first player has read the questions before a join, and typed the password.
    us_accepted_address_ = promo_accepted_address_ = exp_accepted_address_ = ping_accepted_address_ = sv.address;
    pw_passed_ = sv.gid + "@" + sv.address;
    REXLOG_INFO("BF split screen: joining {}, where the first player is", sv.name);
    if (backend != own_backend_) {
      if (backend.empty()) {
        own_leave_ = true, split_place_ = number - 1;  // back on the main servers first
        return;
      }
      // Each match of the first player's has a backend of its own, at the same address as the one before. Without internet the
      // main servers stand for that address too, so the change is none to the game, and nobody would sign it in. The join waits
      // for the sign in, behind the loading page (SignedInForJoin).
      UseOwnBackend(backend, fesl_port);
      if (!pre_game_) {
        bf1943::SwitchOnlineBackend(backend);
        if (!bf1943::OnlineConnected()) bf1943::SignInOnlineAgain("the first player's next match");
      }
      Join(sv);
      return;
    }
    Join(sv);
  }
  // The second game follows from its menus, but not while its player is at something that a join would throw away.
  bool MayFollow() const {
    return page_ != Page::kLeaving && page_ != Page::kShaders && page_ != Page::kName && !own_leave_ && !tick_popup_;
  }
  void TellSplitPlace(const ServerInfo& sv) {
    if (!bf::reborn::split_screen::first()) return;
    split_there_ = true, split_since_ = MenuTime();
    const char* port = std::getenv("BF_ONLINE_PORT_45410004");
    std::string out;
    const auto add = [&out](const char* key, const std::string& value) { out += std::string(key) + "=" + value + "\n"; };
    add("gid", sv.gid), add("name", sv.name), add("address", sv.address), add("map", sv.map), add("backend", own_backend_);
    add("port", own_backend_.empty() || !port ? "0" : port);
    add("max", std::to_string(sv.max_players)), add("tick", std::to_string(sv.tick_hz));
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, bool>>{
             {"official", sv.official}, {"promoted", sv.promoted}, {"night", sv.night}, {"daybreak", sv.daybreak},
             {"reborn_ops", sv.reborn_ops}, {"custom_world", sv.custom_world}, {"ctf", sv.ctf}, {"rush", sv.rush}, {"air", sv.air}, {"christmas", sv.christmas},
             {"player_hosted", sv.player_hosted}, {"counts_classic", sv.counts_classic},
             {"counts_nowhere", sv.counts_nowhere}, {"locked", sv.locked}})
      add(key, value ? "1" : "0");
    bf::reborn::split_screen::tell_place(out);
  }
  // The join once the backend keeps the server for this game: at once, or at its turn in the server's queue.
  void JoinReserved(const ServerInfo& sv) {
    TellSplitPlace(sv);  // ours
    reserved_at_ = MenuTime();
    joining_ = sv.name;
    joining_map_ = sv.map, join_hour_ = HourOf(sv), join_ctf_ = sv.ctf, join_rush_ = sv.rush, join_large_ = sv.large;
    native_x_renderer::SetNextMap(sv.map);  // what it is drawn with is made first
    report::NoteLastMatch(UserDir(), sv.name, sv.Reborn(), sv.rush ? sv.map + ", Rush" : sv.large && sv.map != sv.ModeName() ? sv.map + ", Large Conquest" : sv.map,  // ours: the mode
                           sv.players, sv.max_players, sv.ping_ms);  // a report's Last match
    // The log's banner (run_logs.h): the server by its name and kind, never its address.
    run_logs::NoteJoin(sv.name, sv.rush ? sv.map + ", Rush" : sv.map,  // ours: the mode
                       fmt::format("{}, {}, {} Hz, {} of {} players", sv.RebornOperations() ? "Reborn Operations" : "Classic",
                                   pm_hosting_ ? "this PC's custom match" : !own_backend_.empty() ? "a LAN match"
                                   : sv.Reborn() ? "an official server" : sv.promoted ? "a trusted community server"
                                   : sv.player_hosted ? "a player's custom match" : "a community server",
                                   sv.Tick(), sv.players, sv.max_players));
    presence_server_ = discord::ShownServerName(sv.name);  // Discord Rich Presence (NotePresence)
    presence_private_ = sv.player_hosted || pm_hosting_, presence_max_ = sv.max_players;
    // Reborn's own achievements (NoteRebornAchievements): this PC's custom match is joined through here as well.
    ach_join_ = pm_hosting_ ? AchJoin::kOwnMatch : !own_backend_.empty() ? AchJoin::kLan
              : sv.official ? AchJoin::kOfficial : AchJoin::kCommunity;
    ach_in_world_since_ = -1;
    career_nowhere_ = sv.counts_nowhere && !pm_hosting_ && own_backend_.empty(), career_told_ = 0, career_world_since_ = -1;  // CareerNotice
    joined_gid_ = sv.gid;  // the pause's Scoreboard and the match score sent to the backend
    comms::NoteJoined(sv.address);  // voice and text chat go to this server's host (comms.cpp)
    world::NoteJoined(sv.address);  // and the match's clock and weather come from it (world_sync.cpp)
    // Community Night's music and look, and custom maps from its host, only on a Reborn (official) server (world_sync.h).
    world::SetJoinedReborn(sv.Reborn() && !sv.player_hosted && !pm_hosting_ && own_backend_.empty());
    // A server running the Christmas event as the main backend lists it, a community one too (0.4.8.11): its event.
    world::SetJoinedEvent(sv.christmas && !sv.player_hosted && !pm_hosting_ && own_backend_.empty());
    // Ours: a match of this PC or of a PC beside it plays the event too when its host says so (christmas_host.h).
    world::SetJoinedNear(pm_hosting_ || bf::reborn::christmas_host::near_by(own_backend_) ||
                         bf::reborn::christmas_host::near_by(sv.address));
    // The server's look (TekRantGaming, 20 Nov 2026): a regular server plays as the released game, with the server's
    // look settings off; a Night Ops server turns them on (none is one in a build without Night Ops, night_ops.h), and
    // since 26 Nov 2026 a Daybreak server too (its sunrise, lamps, lens flare, rain and wet hands are the same look). A
    // match a player's game hosts (Custom Match, LAN) has them on: its host's world (time, weather) decides what shows.
    // D254 (the user, 28 Nov 2026: "if Weather is off, then the default game sky should be used for day and night
    // (graded for proper night-time). Weather system and volumetric clouds only used if Weather is enabled"): the match
    // this game hosts is decided here (its Weather and time switch, or an event); any other once its host says
    // (TickServerLook: the world answer's flags 32 and 64), and until then, and with a host from before, as above.
    const bool player_match = sv.player_hosted || pm_hosting_ || !own_backend_.empty();
    look_join_at_ = world::Now();  // TickServerLook: answers from this server's host only
    // Classic (TekRantGaming, 1 Dec 2026: Classic has no night or dawn, no volumetric clouds, no ground fog and no
    // storms): a server listed as Classic keeps the original game's look and world whatever its host says (a host
    // whose world is customised is listed as Reborn Operations: plasma.py world_is_custom).
    look_classic_ = !player_match && !sv.RebornOperations();
    world::SetClassicWorld(look_classic_);
    if (const std::string bench = benchmark::SceneSection(); pm_hosting_ && !bench.empty()) {
      // The benchmark's match: each section as its servers play (Classic the original game's look).
      BenchApplySection(bench);
    } else if (pm_hosting_) {
      const bool weather = PmWeatherTab() || pm_event_ != 0 || bf::reborn::menu_scene::mine();  // ours: the menu's scene
      ApplyLook(true, weather, weather ? "this PC's Custom Match or LAN, Weather on"
                                       : "this PC's Custom Match or LAN, Weather off");
    } else {
      // (Reborn Operations, 1 Dec 2026: the look is the same for its night and dawn rounds; the round's time comes
      // from the host's world, so nothing changes in the game between its rounds.)
      ApplyServerLook(player_match || sv.RebornOperations(), player_match ? "a Custom Match or LAN"
                                                             : sv.custom_world ? "a Reborn Operations (the host's own world)"
                                                             : sv.reborn_ops ? (sv.night ? "a Reborn Operations (Night Ops round now)"
                                                                                         : "a Reborn Operations (Daybreak round now)")
                                                             : sv.night      ? "a Night Ops"
                                                             : sv.daybreak   ? "a Daybreak" : "a regular");
    }
    joined_from_start_ = MenuDriverStage() < 2;  // its joining page shows the game's start first
    tutorial_ = false;
    NotePlayedLevel(sv.map.empty() ? "Wake Island" : sv.map);
    failed_ = false;
    page_ = Page::kJoining;
    main_cursor_ = 0;  // the join reloads BF's menu (StartAutoJoin)
    // The shader page of a first start waits for what the menu is drawn with alone, so what this map is drawn with may
    // still be in the making here too.
    join_again_ = 0, join_wait_at_ = -1;  // ours
    PrepareJoin(sv);  // ours: a map that this PC makes is made now
    join_signed_in_ = MenuDriverStage() == 2 && !StoredSetHoldsJoin() && SignedInForJoin();  // ours: and asked for its place so
    if (join_signed_in_ && JoinLevelReady()) StartAutoJoin(sv.name);
    else pending_ = sv.name;  // still starting: OnDraw joins once BF's online menu is up
    // Picked on Home before the game runs (TekRantGaming, 10 Nov 2026, as King Kong's chapter select): the game starts now,
    // its films, title and sign in hidden behind this Joining page, and the join follows the sign in.
    if (pre_game_ && start_game_) {
      REXLOG_INFO("BF launcher: a server picked on Home: the game starts, the join follows its sign in");
      StartGameFromLauncher();
    }
  }
  // A join picked before the game had signed in (from Home, or while it started) asks the backend again once it has.
  // The first "reserve" could name nobody: the backend knows a player's id and account by the game's sign in, so a ban
  // or kick that held only those passed it, and the join was then refused at Theater's EGAM, which says nothing (the
  // game stayed on "Joining game"; run banfix_red, 22 Nov 2026). Asked now it answers as for any refusal, and the join
  // ends with its pop-up. It also renews the reservation a long start would lose (five minutes; the version gate gives
  // a server only to a game that has one). False: the join is off. No answer leaves the first reservation standing.
  // Ours: a join waits until the game is signed in. After a match of one's own it signs in to the main servers again, which takes
  // some seconds, and a join in that time was asked of nobody. A notice of the game's that stays open means a lost connection.
  bool join_signed_in_ = false;  // its place on the server was asked for by a game that was signed in
  int join_again_ = 0;         // how often this join has signed in anew
  double join_wait_at_ = -1;   // since when it waits for a sign in, or for a notice to go
  bool SignedInForJoin() {
    if (bf1943::OnlineBackendReady() && bf1943::OnlineConnected() && !bf1943::GameDialogsOpen()) {
      if (join_wait_at_ >= 0) REXLOG_INFO("BF join: signed in after {:.1f} s: it goes on", MenuTime() - join_wait_at_);
      join_wait_at_ = -1;
      return true;
    }
    if (join_wait_at_ < 0) join_wait_at_ = MenuTime();
    return false;
  }
  void JoinAgainTick() {
    if (failed_) {
      pending_.clear(), join_wait_at_ = -1;
      return;
    }
    const auto anew = [this](const char* why) {
      ++join_again_, join_wait_at_ = MenuTime();
      bf1943::SignInOnlineAgain(why);
    };
    if (bf1943::JoinStandsStill() && join_again_ < 2) {
      bf1943::DropFailedJoin();
      pending_ = joining_;
      anew("the join stands still");
    } else if (!pending_.empty() && MenuDriverStage() == 2 && join_wait_at_ >= 0) {
      const double waits = MenuTime() - join_wait_at_;
      // A split screen's further game has just signed in, and the notice about the match before goes by itself (auto_join.cpp).
      const double patience = bf::reborn::split_screen::second() && bf1943::OnlineConnected() ? 12 : 3;
      if (waits > patience && join_again_ == 0 && bf1943::OnlineBackendReady()) anew(bf1943::OnlineConnected() ? "a notice of the game's is open before the join" : "the last sign in has ended");
      else if (waits > 60) {
        REXLOG_WARN("BF join: no sign in for {:.0f} s: given up", waits);
        failed_ = true, pending_.clear(), join_wait_at_ = -1;
      }
    }
  }
  bool ReserveSignedIn() {
    if (joined_gid_.empty()) return true;
    std::string needs;
    ServerNotice refusal;
    const ServerList::Reserved answer = list_.Reserve(joined_gid_, &needs, &refusal);
    const bool refused = answer == ServerList::Reserved::kRefused || answer == ServerList::Reserved::kOutdated ||
                         answer == ServerList::Reserved::kServerOutdated;
    REXLOG_INFO("BF join: asked again signed in, {:.0f} s after the reservation: {}", MenuTime() - reserved_at_,
                refused ? "refused" : answer == ServerList::Reserved::kYes ? "kept" : "no answer, going on");
    if (!refused) {
      if (answer == ServerList::Reserved::kYes) reserved_at_ = MenuTime();
      return true;
    }
    const std::string server = joining_, gid = joined_gid_;
    joined_gid_.clear();
    comms::NoteJoined("");
    world::NoteJoined("");
    look_join_at_ = -1;
    ach_join_ = AchJoin::kNone;
    page_ = Page::kMain, row_ = 1;  // the game runs now: our main menu, the pop-up over it
    if (answer == ServerList::Reserved::kOutdated) AskToUpdate(needs, server, gid);
    else if (answer == ServerList::Reserved::kServerOutdated) ShowServerOutdated(server, refusal.kind, "the signed in reservation");
    else ShowNotice(refusal, server);
    return false;
  }
  // ---- The join queue (TekRantGaming, 18 Nov 2026: "a server que system with a popup showing you your position in the
  // que that updates there should also be a close button on this to"; server_list.h QueuePlace, server/plasma.py
  // QUEUE). A full server whose backend has the queue gives this game a place in it: our Joining page comes up with
  // IN QUEUE over it, the server's name and the place, which the backend's answers (every 2 s, QueueWatch) move up.
  // At its turn the join goes on by itself (JoinReserved); Close (B, Esc, a click, or A on it) gives the place up and
  // goes back to the page the join was picked on. A backend from before the queue answers "full" (the notice, as ever).
  bool queue_popup_ = false;
  ServerInfo queue_server_;
  QueuePlace queue_place_;
  Page queue_from_page_ = Page::kMain;
  double queue_since_ = 0;
  QueueWatch queue_watch_;
  void EnterQueue(const ServerInfo& sv, const QueuePlace& place) {
    queue_from_page_ = page_ == Page::kJoining ? (pre_game_ ? Page::kHome : Page::kMain) : page_;
    queue_server_ = sv, queue_place_ = place;
    queue_popup_ = true, queue_since_ = MenuTime(), popup_row_ = 0;
    joining_ = sv.name, joining_map_ = sv.map, join_hour_ = HourOf(sv), join_ctf_ = sv.ctf, join_rush_ = sv.rush, join_large_ = sv.large;
    native_x_renderer::SetNextMap(sv.map);
    PrepareLevel(LevelOf(sv), true);  // ours: while the player waits
    joined_from_start_ = MenuDriverStage() < 2;
    failed_ = false, tutorial_ = false;
    page_ = Page::kJoining;
    queue_watch_.Start(place);
    REXLOG_INFO("BF join: {} is full: in its queue, {} of {}", sv.name, place.position, place.total);
  }
  void LeaveQueue(const char* how) {
    if (!queue_popup_) return;
    queue_popup_ = false;
    queue_watch_.Stop(true);
    page_ = queue_from_page_;
    REXLOG_INFO("BF join: left the queue of {} ({}) after {:.0f} s, at {} of {}", queue_server_.name, how,
                MenuTime() - queue_since_, queue_place_.position, queue_place_.total);
  }
  // Every frame while in a queue: the place from the watch's last answer, the turn, or the end of the wait.
  void QueueTick() {
    if (!queue_popup_) return;
    const QueueWatch::Snapshot snap = queue_watch_.Get();
    if (snap.state == QueueWatch::State::kWaiting) {
      if (snap.place.position != queue_place_.position || snap.place.total != queue_place_.total)
        REXLOG_INFO("BF join: the queue of {}: now {} of {}", queue_server_.name, snap.place.position, snap.place.total);
      queue_place_ = snap.place;
      return;
    }
    queue_popup_ = false;
    queue_watch_.Stop(false);
    if (snap.state == QueueWatch::State::kTurn) {
      ServerInfo sv = queue_server_;
      sv.gid = snap.place.gid;  // the same server, registered again while the player waited
      REXLOG_INFO("BF join: {}: our turn in its queue after {:.0f} s; joining", sv.name, MenuTime() - queue_since_);
      return JoinReserved(sv);
    }
    page_ = queue_from_page_;
    if (snap.state == QueueWatch::State::kRefused) {
      REXLOG_INFO("BF join: the queue of {} ended: {}", queue_server_.name, snap.refusal.text);
      return ShowNotice(snap.refusal, queue_server_.name);
    }
    REXLOG_WARN("BF join: the queue of {}: the server list stopped answering", queue_server_.name);
    ShowNotice({"gone", TR("COULD NOT JOIN"),
               TR("The server list stopped answering while you waited for a place. Try again in a moment.")},
               queue_server_.name);
  }
  void QueuePopup(ImDrawList* d, ImGuiIO& io, Input in) {
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    d->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(10, 12, 8, 190));
    const int pos = std::max(1, queue_place_.position), total = std::max(pos, queue_place_.total);
    const double waited = MenuTime() - queue_since_;
    const float w = st(520);
    const float h = st(26) + st(22) + st(52) + st(30) + st(56) + st(34) + st(44) + st(70) + st(20);
    const float top = st.P(0, 360).y - h * 0.5f;
    const ImVec2 a(st.P(380, 0).x, top), b(st.P(900, 0).x, top + h);
    {
      kit::Turn turn(d, ImVec2((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f), -0.3f);
      kit::Paper(d, a, b, st.u);
      kit::Tape(d, ImVec2((a.x + b.x) * 0.5f, a.y), st(110), st(26), -3);
      float y = a.y + st(26);
      kit::Spaced(d, f.typed, st(11), ImVec2(a.x + st(32), y), kit::kStamp, TR("THE SERVER LIST \xC2\xB7 SERVER FULL"), st(1.5f));
      y += st(22);
      kit::Heading(d, st(40), ImVec2(a.x + st(30), y), kit::kInk, TR("IN QUEUE"), st(1.5f), w);
      y += st(52);
      std::string name = queue_server_.name;  // one line: cut with an ellipsis when too long
      while (name.size() > 4 && kit::TextWidth(f.ui_bold, st(20), name + "...") > w) name.pop_back();
      if (name != queue_server_.name) name += "...";
      kit::AddText(d, f.ui_bold, st(20), ImVec2(a.x + st(30), y), kit::kInkSoft, name.c_str());
      y += st(30);
      const std::string place = TRF("Position {} of {}", pos, total);
      kit::AddText(d, f.ui_bold, st(36), ImVec2(a.x + st(30), y), kit::kInk, place.c_str());
      // The breathing dot: the place is watched (it moves by itself).
      const float pulse = 0.5f + 0.5f * float(std::sin(MenuTime() * 3.0));
      const float px = a.x + st(30) + kit::TextWidth(f.ui_bold, st(36), place) + st(18);
      d->AddCircleFilled(ImVec2(px, y + st(22)), st(6), IM_COL32(93, 138, 50, int(110 + 145 * pulse)));
      y += st(56);
      // The queue as a row: the players before this one, this one (green), those after; a bar for a long one.
      const float row_w = w - st(10);
      if (total <= 16) {
        const float cell = std::min(st(28), (row_w - st(6) * (total - 1)) / total);
        for (int i = 0; i < total; ++i) {
          const ImVec2 c0(a.x + st(30) + i * (cell + st(6)), y), c1(c0.x + cell, y + st(18));
          if (i + 1 == pos) d->AddRectFilled(c0, c1, kit::kGreen);
          else if (i + 1 < pos) d->AddRectFilled(c0, c1, kit::kInkFaint);
          else d->AddRect(c0, c1, kit::kBorder, 0, 0, st(2));
        }
      } else {
        const ImVec2 b0(a.x + st(30), y), b1(b0.x + row_w, y + st(18));
        d->AddRectFilled(b0, b1, IM_COL32(34, 36, 27, 38));
        d->AddRectFilled(b0, ImVec2(b0.x + row_w * float(pos - 1) / float(total), b1.y), kit::kInkFaint);
        const float mx = b0.x + row_w * (float(pos) - 0.5f) / float(total);
        d->AddRectFilled(ImVec2(mx - st(4), b0.y - st(3)), ImVec2(mx + st(4), b1.y + st(3)), kit::kGreen);
        d->AddRect(b0, b1, kit::kInk, 0, 0, st(2));
      }
      y += st(34);
      const int secs = int(waited);
      kit::Wrapped(d, f.ui, st(16), ImVec2(a.x + st(30), y), kit::kInkFaint,
                   TRF("You join by yourself when a place opens. Waiting {}:{:02d}.", secs / 60, secs % 60), w);
    }
    // Close, the only button (always the one picked): B or Esc, a click, or A on it.
    const ImVec2 c0(a.x + st(30), b.y - st(70)), c1(a.x + st(230), b.y - st(26));
    const bool hover = ImGui::IsMouseHoveringRect(c0, c1);
    d->AddRectFilled(ImVec2(c0.x, c0.y + st(4)), ImVec2(c1.x, c1.y + st(4)), kit::kGreenShadow);
    d->AddRectFilled(c0, c1, kit::kGreen);
    const float gw = kit::Glyph(nullptr, PromptStyle(), kit::Button::kB, KeyFor(kit::Button::kB), ImVec2(0, 0), st(20), false);
    const float tw = kit::TextWidth(f.ui_bold, st(20), TR("Close"));
    const float x0 = (c0.x + c1.x - gw - st(8) - tw) * 0.5f;
    kit::Glyph(d, PromptStyle(), kit::Button::kB, KeyFor(kit::Button::kB), ImVec2(x0, (c0.y + c1.y) * 0.5f), st(20));
    kit::AddText(d, f.ui_bold, st(20), ImVec2(x0 + gw + st(8), c0.y + st(8)), IM_COL32(255, 255, 255, 255), TR("Close"));
    if (in.back) return LeaveQueue(device_.load() == Device::kPad ? "B" : "Esc");
    if (hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return LeaveQueue("a click on Close");
    if (in.accept && waited > 0.6) return LeaveQueue("A on Close");  // not the A of the join itself
  }

  // Rendering plan stage 0 step 5 (TekRantGaming's decision 3, 5 Dec 2026): the join goes to the server only once the
  // renderer has made its stored pipelines (behind this Joining page, from the driver's cache: about 1.5 s on a
  // 4070 Ti), so the level's first minute draws every object; at most 30 s (a cold driver cache on a slow PC), then
  // the join goes on and the rest are made in play. Never a shader page here (ruled 13 Nov).
  bool StoredSetHoldsJoin() {
    if (!shader_progress_) return false;
    uint32_t queued = 0, done = 0, loading = 0, finished = 0;
    shader_progress_(&queued, &done, &loading, &finished);
    if (finished || stored_hold_over_) {
      if (stored_hold_at_ >= 0) {
        REXLOG_INFO("BF shaders: the join held {:.1f} s for the stored pipelines ({} of {} made{})",
                    MenuTime() - stored_hold_at_, done, queued, finished ? "" : "; the time limit");
        stored_hold_at_ = -1;
      }
      return false;
    }
    if (stored_hold_at_ < 0) stored_hold_at_ = MenuTime();
    if (MenuTime() - stored_hold_at_ > 30.0) stored_hold_over_ = true;
    return !stored_hold_over_;
  }

  // The game started from Home's Joining page (a server picked, or Help's tutorial): its films, title and sign in
  // hidden behind that page. King Kong's rule: shaders not prepared for this version (just updated, or never) get the
  // shader page first, then the Joining page again (AfterShaders); prepared ones are made behind it.
  void StartGameFromLauncher() {
    pre_game_ = false, played_ = true, started_from_launcher_ = true;
    NoteStartValues();  // the renderer takes its settings now
    // Never the shader page at a join (TekRantGaming, 13 Nov 2026: "when I joined a server it prepared shaders this is
    // only ever to run at first start up or after an update to the game"). The shaders are prepared at the start
    // (PrepareShadersAtStart), so here the renderer makes its stored pipelines behind the Joining page, from the
    // driver's cache. Not prepared after all (a cache deleted while the launcher was open): they are made behind the
    // page all the same, and the next start prepares them on its shader page.
    if (!ShadersPreparedForPlay())
      REXLOG_WARN("BF shaders: not prepared for v{} at a join: made behind the Joining page, prepared at the next start", BfVersion());
    shaders_prepared_hint_ = true;
    auto start = std::move(start_game_);
    start();
  }
  // The shaders prepared at the start, and only there (TekRantGaming, 13 Nov 2026, as above: "remember the same way
  // kong handles its shaders with them pre compiled we can use them whenever we don't need to recompile any other
  // time"). The renderer makes its pipelines only once the game runs, so when they are not prepared for this version
  // (a first start: right after the game files, before the onboarding; the first start after an update, its cache
  // deleted, or a start whose shader page was left before its end: before the main menu or the onboarding; AfterIntro)
  // the game starts now, behind the shader page, which waits for every stored pipeline and then writes the marker
  // (shaders_prepared_for). The game goes on starting behind our pages, silent (SetGameAudioMuted), and is at its menu
  // when the player picks a server. Every other start shows no shader page: the game starts at the first join, its
  // pipelines made from the driver's cache behind the Joining page. False when there is nothing to prepare (or the
  // game runs already).
  bool PrepareShadersAtStart(const char* why) {
    if (!pre_game_ || !start_game_ || ShadersPreparedForPlay()) return false;
    const std::string prepared_for = settings_.Get("shaders_prepared_for", "");
    shaders_update_ = !prepared_for.empty() && prepared_for != BfVersion();  // the page's UPDATED TO VERSION
    REXLOG_INFO("BF shaders: not prepared for v{} (prepared for \"{}\"): prepared now, {}; the game starts behind the "
                "shader page{}",
                BfVersion(), prepared_for, why, shaders_update_ ? " (an update: its shader cache is deleted first)" : "");
    pre_game_ = false, started_from_launcher_ = true;
    NoteStartValues();  // the renderer takes its settings now
    shaders_prepared_hint_ = false;
    shaders_wait_from_ = MenuTime();
    page_ = Page::kShaders, shaders_shown_ = false;
    auto start = std::move(start_game_);
    start();
    return true;
  }

  // The server browser, version 3 of TekRantGaming's 8 Nov mockups (SERVERS-PLAN.md section 5): over the game's own menu
  // scene, PLAY ONLINE, three tabs (Official, Community, Direct connect), one table (name, map, movement, players,
  // ping) whose selected row opens with the map's picture, the description, the next map and Join. No address shown.
  static constexpr ImU32 kTableInk = IM_COL32(30, 32, 27, 255), kTableFaint = IM_COL32(106, 106, 94, 255);
  static constexpr ImU32 kTablePaper = IM_COL32(233, 230, 220, 255), kTableGreen = IM_COL32(111, 143, 58, 255);
  static constexpr ImU32 kTableLine = IM_COL32(201, 196, 178, 255), kCreamText = IM_COL32(233, 230, 220, 255);
  int browser_tab_ = 0;  // 0 official, 1 community, 2 direct connect
  bool sort_by_ping_ = false;

  // The prompts in a row along the bottom (mockup 3), BF's discs or the chosen style's pictures.
  void BrowserHints(ImDrawList* d, float s, float x, float y, const std::vector<std::pair<std::string, std::string>>& keys) {
    const float bh = 34 * s, size = 25 * s;
    for (const auto& [k, t] : keys) {
      const float kw = BfButton(d, ImVec2(x, y), bh, k);
      Text(d, g_fonts.bf, size, ImVec2(x + kw + 10 * s, CapTop(y - bh * 0.5f, bh, size)), kCreamText, Upper(t));
      x += kw + 10 * s + Width(g_fonts.bf, size, Upper(t)) + 34 * s;
    }
  }

  // A map's picture: the one extracted from the player's files (SERVERS-PLAN.md section 2) once that is built; until
  // then a hatched plate with the map's name.
  void MapPicture(ImDrawList* d, float s, ImVec2 a, ImVec2 b, const std::string& map) {
    // The map's loading screen picture, made from the player's game files at the start (shader_prep.cpp
    // ExtractGameArt) into the user's cache.
    std::string key = map.empty() ? "Wake Island" : map;
    for (char& c : key) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (key.find("gilbert") != std::string::npos && kit::DrawImageFile(d, ExecutableDir() / "data" / "loading" / "maps" / "sea-rush-day.jpg", a, b))  // ours
      return d->AddRect(a, b, IM_COL32(30, 32, 27, 255), 0, 0, 2 * s);
    if (key == "isle of arran" && kit::DrawImageFile(d, ExecutableDir() / "data" / "loading" / "maps" / "arran-day.jpg", a, b))  // ours
      return d->AddRect(a, b, IM_COL32(30, 32, 27, 255), 0, 0, 2 * s);
    if (key == "large conquest" && kit::DrawImageFile(d, ExecutableDir() / "data" / "loading" / "maps" / "large-day.jpg", a, b))  // ours: no picture of the game's
      return d->AddRect(a, b, IM_COL32(30, 32, 27, 255), 0, 0, 2 * s);
    const char* file = key.find("iwo") != std::string::npos ? "iwo" : key.find("guadal") != std::string::npos ? "guadalcanal"
                       : key.find("coral") != std::string::npos ? "coral" : "wake";
    if (kit::DrawImageFile(d, UserDir() / "cache" / "extracted" / "maps" / (std::string(file) + ".png"), a, b)) {
      d->AddRect(a, b, IM_COL32(30, 32, 27, 255), 0, 0, 2 * s);
      return;
    }
    d->AddRectFilled(a, b, IM_COL32(157, 167, 160, 255));
    d->PushClipRect(a, b, true);
    for (float x = a.x - (b.y - a.y); x < b.x; x += 20 * s)
      d->AddLine(ImVec2(x, b.y), ImVec2(x + (b.y - a.y), a.y), IM_COL32(179, 188, 180, 255), 10 * s);
    d->PopClipRect();
    const std::string t = Upper(map.empty() ? "Wake Island" : map);
    const float size = 26 * s, tw = Width(g_fonts.bf, size, t);
    const ImVec2 c((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
    d->AddRectFilled(ImVec2(c.x - tw * 0.5f - 12 * s, c.y - 22 * s), ImVec2(c.x + tw * 0.5f + 12 * s, c.y + 22 * s),
                     IM_COL32(30, 32, 27, 200));
    Text(d, g_fonts.bf, size, ImVec2(c.x - tw * 0.5f, CapTop(c.y - 22 * s, 44 * s, size)), kCreamText, t);
  }

  // ---- Direct connect: an address typed (keyboard, or the on screen keys with a controller), found through the main
  // backend (registered servers, listed or not), then the normal join.
  std::string direct_text_, direct_error_;
  bool direct_keys_ = false, direct_letters_ = false;
  int direct_key_ = 0;
  std::shared_ptr<std::atomic<int>> direct_job_;  // 0 looking, 1 found, 2 not found
  std::shared_ptr<ServerInfo> direct_found_;
  void DirectConnect() {
    std::string text = direct_text_;
    int port = 18300;
    if (const size_t colon = text.rfind(':'); colon != std::string::npos) {
      port = std::atoi(text.c_str() + colon + 1);
      text = text.substr(0, colon);
    }
    if (text.empty() || port <= 0 || port > 65535) {
      direct_error_ = TR("Type an address, like 203.0.113.24:18300, or a name.");
      return;
    }
    direct_error_.clear();
    auto job = std::make_shared<std::atomic<int>>(0);
    auto found = std::make_shared<ServerInfo>();
    direct_job_ = job, direct_found_ = found;
    REXLOG_INFO("BF browser: Direct connect to {}:{}", text, port);
    direct_host_ = text;
    const bool port_typed = direct_text_.find(':') != std::string::npos;
    std::thread([this, job, found, text, port, port_typed] {
      if (list_.Find(text, port, *found)) return job->store(1);
      // Not known to the backend this game is on: the address may be a server on its own backend (the server
      // package's LAN only mode, TekRantGaming, 13 Nov 2026: "lan only so that they don't need to connect to the
      // backend ... get external users to connect via direct ip"). That backend is asked: for the server on the
      // port typed (listed there or not); with no port typed, for the busiest it lists with room, else the one on
      // the usual port.
      const std::string own_registry = text + ":18250";
      if (port_typed) return job->store(list_.Find(text, port, *found, own_registry) ? 3 : 2);
      std::vector<ServerInfo> own;
      if (ServerList::ListAt(text, own) && !own.empty()) {
        const ServerInfo* pick = nullptr;
        for (const ServerInfo& sv : own) {
          if (sv.players < sv.max_players && (!pick || sv.players > pick->players)) pick = &sv;
        }
        if (!pick) pick = &own.front();
        *found = *pick;
        return job->store(3);
      }
      job->store(list_.Find(text, port, *found, own_registry) ? 3 : 2);
    }).detach();
  }
  // A server on its own backend (Direct connect found it there): this game goes over to that backend for the join.
  // Before the game runs that is two settings (the game signs in there when it starts); once it runs it is signed in
  // to the main backend, so the program starts again on the other one (asked first) and joins from its Home.
  std::string direct_host_;          // the address typed, without its port
  std::string own_backend_;          // this run is on a server's own backend (its address), not the main one
  std::string own_join_port_;        // after the restart: the server to join there, by its port
  double own_join_until_ = 0;
  bool own_popup_ = false;
  ServerInfo own_popup_server_;
  bool own_match_joined_ = false;  // a match was joined on a server's own backend in this run
  bool own_leave_ = false;         // that match is over: back to the main servers (OwnBackendLeaveTick)
  static void SetEnv(const char* name, const char* value) {
#if defined(_WIN32)
    _putenv_s(name, value);
#else
    if (*value) setenv(name, value, 1);
    else unsetenv(name);
#endif
  }
  // Back on the main servers without a restart (1 Dec 2026; 0.4.2 started the game again): the main backend's address
  // again, and the game signs in there again (online_services.cpp SwitchOnlineBackend).
  std::string main_host_, main_registry_;  // the main backend's, kept by the first UseOwnBackend
  void OwnBackendLeaveTick() {
    if (!own_leave_) return;
    own_leave_ = false;
    REXLOG_INFO("BF browser: the match on the backend at {} is over: back on the main servers", own_backend_);
    bf1943::StopPrivateMatch();
    for (const char* name : {"BF_OWN_BACKEND", "BF_OWN_BACKEND_JOIN", "BF_ONLINE_HOST", "BF_JOIN_TICK", "BF_JOIN_ADDRESS"})
      SetEnv(name, "");
    if (main_host_.empty()) return;  // never on another backend in this run
    rex::cvar::SetFlagByName("bf_online_host", main_host_);
    rex::cvar::SetFlagByName("bf_backend_registry", main_registry_);
    own_backend_.clear(), own_match_joined_ = false;
    StopCareerVoucher();
    list_.BackendChanged();
    bf1943::SwitchOnlineBackend(main_host_);
  }
  // A LAN match asked for while the game already ran (the first start after an update makes its shaders with the
  // game running): the game started again (HostPrivateMatch), and the match is hosted from Home, before the game.
#if defined(BF_DEV_TOOLS)
  // BF_DEV_PM_WEATHER=1 (tests, 13 Dec 2026): Custom Match opens on its Weather tab from Home, nothing hosted (the
  // weather's category and preset rows shown for a picture; BF_MENU_STEPS moves over them).
  void DevWeatherTabTick() {
    const char* v = std::getenv("BF_DEV_PM_WEATHER");
    if (!v || *v != '1' || page_ != Page::kHome) return;
    SetEnv("BF_DEV_PM_WEATHER", "");
    page_ = Page::kPrivateMatch, pm_error_.clear();
    LoadPrivateMatchChoices();
    pm_weather_on_ = true, pm_tab_ = 1, pm_col_ = 0, pm_row_ = kPmCategory;
    REXLOG_INFO("BF private match: the Weather tab opened for a test (preset {})",
                PmPresetId());
  }
#endif
  void HostLanAtStartTick() {
    const char* v = std::getenv("BF_HOST_LAN_AT_START");
    if (!v || *v != '1' || page_ != Page::kHome) return;
    SetEnv("BF_HOST_LAN_AT_START", "");
    REXLOG_INFO("BF private match: the LAN match asked for before the restart is hosted now (the game {})",
                pre_game_ ? "has not started" : "runs already");
    page_ = Page::kPrivateMatch, pm_error_.clear();
    LoadPrivateMatchChoices();
    pm_row_ = kPmHost;
    if (pre_game_) HostPrivateMatch();
    else pm_error_ = TR("The LAN match could not be started. Close the game, start it again and host it first.");
  }
  // fesl_port: that backend's sign in port when not the game's own 18241 (the map editor app's own backend on a PC where
  // another backend holds 18241: lan_backend.cpp FreeLocalBackendPort); its registry is 9 above it.
  void UseOwnBackend(const std::string& host, int fesl_port = 0) {
    if (main_host_.empty()) {
      main_host_ = rex::cvar::GetFlagByName("bf_online_host");
      main_registry_ = rex::cvar::GetFlagByName("bf_backend_registry");
    }
    own_backend_ = host;
    rex::cvar::SetFlagByName("bf_online_host", host);
    rex::cvar::SetFlagByName("bf_backend_registry", host + ":" + std::to_string(fesl_port > 0 ? fesl_port + 9 : 18250));
    SendCareerVoucher(host + ":" + std::to_string(fesl_port > 0 ? fesl_port + 9 : 18250));
    if (fesl_port > 0) {
      // online_services.cpp OnlinePort: the sign in service (45410004) at that port.
#if defined(_WIN32)
      _putenv_s("BF_ONLINE_PORT_45410004", std::to_string(fesl_port).c_str());
      _putenv_s("BF_BACKEND_PORTS", std::to_string(fesl_port).c_str());  // socket_fixes.cpp: the game's own connects
#else
      setenv("BF_ONLINE_PORT_45410004", std::to_string(fesl_port).c_str(), 1);
      setenv("BF_BACKEND_PORTS", std::to_string(fesl_port).c_str(), 1);
#endif
    }
#if defined(_WIN32)
    _putenv_s("BF_ONLINE_HOST", host.c_str());  // online_services.cpp reads it when the game first asks
#else
    setenv("BF_ONLINE_HOST", host.c_str(), 1);
#endif
    list_.BackendChanged();
    REXLOG_INFO("BF browser: this run is on the backend at {} (a server's own, not the main one)", host);
  }
  void JoinOnOwnBackend(const std::string& host, const ServerInfo& sv) {
    if (pre_game_) {
      UseOwnBackend(host);
      // Its reservation is asked of that backend (the list's own thread may not have turned yet).
      Join(sv);
      return;
    }
    // The game runs, signed in to another backend: it signs in to this one (no restart since 1 Dec 2026), and the
    // join follows once it has (OwnSwitchJoinTick).
    UseOwnBackend(host);
    bf1943::SwitchOnlineBackend(host);
    switch_join_ = sv, switch_join_until_ = MenuTime() + 30;
    REXLOG_INFO("BF browser: {} is on its own backend at {}: signing in there, then joining", sv.name, host);
  }
  ServerInfo switch_join_;  // a join waiting for the game to sign in to another backend
  double switch_join_until_ = 0;
  void OwnSwitchJoinTick() {
    if (switch_join_.address.empty()) return;
    // Signed in there, and the lost connection notice taken away (auto_join.cpp) before the join.
    if (!bf1943::OnlineBackendReady() || bf1943::GameDialogsOpen()) {
      if (MenuTime() < switch_join_until_) return;
      switch_join_ = {};
      menu_error_ = TR("The game could not sign in to that server's backend. Try again in a moment.");
      menu_error_at_ = MenuTime();
      return;
    }
    const ServerInfo sv = switch_join_;
    switch_join_ = {};
    REXLOG_INFO("BF browser: signed in on the backend at {}: joining {}", own_backend_, sv.name);
    Join(sv);
  }
  // On another backend with nothing to do there: the switch's sign in timed out, the join failed or was refused, or a
  // question before it was cancelled. Show() only goes back after a match played there, so this run would stay on
  // that backend (Quick Play and the browser on its servers) until a restart. After 5 s idle at our menu: back on
  // the main servers, as after a match.
  double own_idle_since_ = -1;
  void OwnBackendIdleTick() {
    const bool busy = !switch_join_.address.empty() || !own_join_port_.empty() || !tick_join_address_.empty() ||
                      pm_hosting_ || pm_joining_ || InMatch() ||
                      (page_ == Page::kJoining && !failed_) || own_popup_ || tick_popup_ || pw_popup_ || exp_popup_ ||
                      ping_popup_ || notice_popup_ || queue_popup_;
    if (own_backend_.empty() || main_host_.empty() || own_leave_ || busy) {
      own_idle_since_ = -1;
      return;
    }
    if (own_idle_since_ < 0) own_idle_since_ = MenuTime();
    if (MenuTime() - own_idle_since_ < 5) return;
    own_idle_since_ = -1;
    REXLOG_INFO("BF browser: no match on the backend at {}: back on the main servers", own_backend_);
    own_leave_ = true;  // OwnBackendLeaveTick, next draw
  }
  void TickPopup(ImDrawList* d, ImGuiIO& io, Input in) {
    const Stage st = StageOf(io);
    bool yes = false;
    if (!Question(d, io, st, TR("RESTART TO JOIN"),
                  TRF("This server runs the game at {} Hz and your game is running at {} Hz. The game starts again "
                              "at the server's rate and joins it.",
                              tick_popup_server_.Tick(), TickRate()),
                  TR("Cancel"), TR("Restart and join"), in, yes))
      return;
    tick_popup_ = false;
    if (!yes) return;
    const std::string tick = std::to_string(tick_popup_server_.Tick());
#if defined(_WIN32)
    _putenv_s("BF_JOIN_TICK", tick.c_str()), _putenv_s("BF_JOIN_ADDRESS", tick_popup_server_.address.c_str());
    if (!own_backend_.empty()) _putenv_s("BF_OWN_BACKEND", own_backend_.c_str()), _putenv_s("BF_ONLINE_HOST", own_backend_.c_str());
#else
    setenv("BF_JOIN_TICK", tick.c_str(), 1), setenv("BF_JOIN_ADDRESS", tick_popup_server_.address.c_str(), 1);
    if (!own_backend_.empty()) setenv("BF_OWN_BACKEND", own_backend_.c_str(), 1), setenv("BF_ONLINE_HOST", own_backend_.c_str(), 1);
#endif
    REXLOG_INFO("BF join: starting again at {} Hz to join {}", tick, tick_popup_server_.name);
    settings_.Save();
    if (update::RestartSelf() && quit_) quit_();
  }
  // Each frame on Home after such a restart: the join, once the list has the server.
  // An event server (Night Ops, Daybreak) also says so in its world answer (world_sync.cpp: flags 4 and 16, 26 Nov
  // 2026). A listing that did not (a backend whose plasma.py does not pass "daybreak" on yet, or Direct connect to a
  // server it never listed) left the look off at the join: turned on here once this server's host has answered.
  // D254 (28 Nov 2026): a host that says whether its weather system is on (flag 64) decides the look for as long as
  // the match is joined: on, all of it (as an event's); off, the game's own sky, graded for the hour when the match has
  // day and night (Day and night, Lamp glow and Lens flare follow its switch; Volumetric clouds, Rain on the lens and
  // Wet weapon and hands stay off). An admin's change of day and night follows within a world answer.
  bool look_on_ = false;
  bool look_day_night_ = false, look_weather_ = false;  // as last applied (ApplyLook)
  double look_join_at_ = -1;  // world::Now() at the join; -1: none to watch
  bool look_classic_ = false;  // the joined server was listed as Classic: its look stays the original game's
  void TickServerLook() {
    if (look_join_at_ < 0) return;
    const world::Status s = world::Current();
    if (!s.answered || s.answered_at <= look_join_at_) return;
    // Classic (1 Dec 2026): listed as Classic, or its host says so (flag 128): the original game's look, whatever
    // else the host says (world_sync.cpp keeps its world the original game's too).
    if (look_classic_ || s.classic) {
      if (look_day_night_ || look_weather_) ApplyLook(false, false, "a Classic (the original game's look, locked)");
      return;
    }
    if (s.weather_told) {
      const bool weather = s.weather_system, day_night = weather || s.now.day_night;
      if (weather != look_weather_ || day_night != look_day_night_)
        ApplyLook(day_night, weather, weather     ? "Weather on (as its host says)"
                                      : day_night ? "Weather off, day and night on (as its host says)"
                                                  : "Weather off, day and night off (as its host says)");
      return;
    }
    // A host from before D254: an event server (Night Ops, Daybreak) also says so in its world answer (flags 4 and
    // 16, 26 Nov 2026). A listing that did not left the look off at the join: turned on once the host has answered.
    if (!kNightOps || look_on_ || !InMatch() || !s.night_ops) return;
    look_join_at_ = -1;
    ApplyServerLook(true, s.daybreak ? "a Daybreak (as its host says)" : "a Night Ops (as its host says)");
  }
  void TickRejoinTick() {
    if (tick_join_address_.empty() || !pre_game_) return;
    if (tick_join_until_ == 0) tick_join_until_ = MenuTime() + 25;
    for (const ServerInfo& sv : list_.servers()) {
      if (sv.address != tick_join_address_) continue;
      REXLOG_INFO("BF join: joining {} as asked before the restart ({} Hz)", sv.name, sv.Tick());
      tick_join_address_.clear();
      exp_accepted_address_ = sv.address;  // warned before the restart
      ping_accepted_address_ = sv.address;  // and of its distance, if it is far
      Join(sv);
      return;
    }
    if (MenuTime() > tick_join_until_) {
      tick_join_address_.clear();
      menu_error_ = TR("That server is not on the list any more. Open the server browser to see what is.");
      menu_error_at_ = MenuTime();
    }
  }
  void OwnBackendPopup(ImDrawList* d, ImGuiIO& io, Input in) {
    const Stage st = StageOf(io);
    bool yes = false;
    if (!Question(d, io, st, TR("RESTART TO JOIN"),
                  TR("This server is not on the main server list: it runs on its own backend, as LAN servers do. The "
                  "game starts again to join it. The start after that is back on the main servers."),
                  TR("Cancel"), TR("Restart and join"), in, yes))
      return;
    own_popup_ = false;
    if (!yes) return;
    const std::string& a = own_popup_server_.address;
    const std::string port = a.find(':') == std::string::npos ? std::string() : a.substr(a.rfind(':') + 1);
#if defined(_WIN32)
    _putenv_s("BF_OWN_BACKEND", direct_host_.c_str()), _putenv_s("BF_OWN_BACKEND_JOIN", port.c_str());
    _putenv_s("BF_ONLINE_HOST", direct_host_.c_str());
    _putenv_s("BF_JOIN_TICK", std::to_string(own_popup_server_.Tick()).c_str());  // at that server's rate
#else
    setenv("BF_OWN_BACKEND", direct_host_.c_str(), 1), setenv("BF_OWN_BACKEND_JOIN", port.c_str(), 1);
    setenv("BF_ONLINE_HOST", direct_host_.c_str(), 1);
    setenv("BF_JOIN_TICK", std::to_string(own_popup_server_.Tick()).c_str(), 1);
#endif
    REXLOG_INFO("BF browser: starting again on the backend at {} to join the server on port {}", direct_host_, port);
    settings_.Save();
    if (update::RestartSelf() && quit_) quit_();
  }
  // Each frame on Home after such a restart: the join, once that backend's list has the server.
  void OwnBackendTick() {
    if (own_join_port_.empty() || !pre_game_) return;
    if (own_join_until_ == 0) own_join_until_ = MenuTime() + 25;
    const std::string tail = ":" + own_join_port_;
    for (const ServerInfo& sv : list_.servers()) {
      if (sv.address.size() > tail.size() && sv.address.compare(sv.address.size() - tail.size(), tail.size(), tail) == 0) {
        REXLOG_INFO("BF browser: on the backend at {}: joining {} as asked before the restart", own_backend_, sv.name);
        own_join_port_.clear();
        Join(sv);
        return;
      }
    }
    if (MenuTime() > own_join_until_) {
      own_join_port_.clear();
      menu_error_ = TR("That server is not on its backend's list any more. Open the server browser to see what is.");
      menu_error_at_ = MenuTime();
    }
  }
  void DirectConnectPage(ImDrawList* d, float s, ImGuiIO& io, const Input& in, float x0, float x1, float top) {
    // The keyboard types straight in (as on the launcher's name page, the window is asked for text input).
    {
      ImGuiContext& g = *ImGui::GetCurrentContext();
      g.PlatformImeData.WantTextInput = true;
      g.PlatformImeData.ViewportId = ImGui::GetMainViewport()->ID;
    }
    auto allowed = [](unsigned c) { return std::isalnum(int(c)) || c == '.' || c == ':' || c == '-'; };
    for (int i = 0; i < io.InputQueueCharacters.Size; ++i) {
      const ImWchar c = io.InputQueueCharacters[i];
      if (c < 128 && allowed(c) && direct_text_.size() < 64) direct_text_ += char(c), direct_keys_ = false;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace) && !direct_text_.empty()) direct_text_.pop_back();
    if (paste::Pressed())  // paste_keys.h: io.KeyCtrl alone never saw Ctrl
      for (char c : paste::Text())
        if (direct_text_.size() < 64 && allowed(static_cast<unsigned char>(c))) direct_text_ += c;
    // The finished lookup.
    if (direct_job_ && direct_job_->load() != 0) {
      if (direct_job_->load() == 1) {
        const ServerInfo sv = *direct_found_;
        std::string recent = sv.name + "|" + direct_text_;
        for (const std::string& r : RecentServers())
          if (r.substr(r.find('|') + 1) != direct_text_) recent += ";" + r;
        settings_.values["recent_servers"] = recent.substr(0, 400);
        settings_.Save();
        direct_job_.reset();
        Join(sv);
        return;
      }
      direct_error_ = TR("No server answers at that address through the main backend. Check the address and its port.");
      direct_job_.reset();
    }
    const float w = x1 - x0, pw = w * 0.52f;
    const ImVec2 a(x0, top), b(x0 + pw, top + 520 * s);
    d->AddRectFilled(a, b, kTablePaper);
    float y = top + 26 * s;
    const float px = x0 + 30 * s;
    Text(d, g_fonts.bf_med, 21 * s, ImVec2(px, y), kTableFaint, TR("JOIN A SERVER BY ITS ADDRESS"));
    y += 34 * s;
    Text(d, g_fonts.bf, 48 * s, ImVec2(px, y), kTableInk, TR("DIRECT CONNECT"));
    y += 66 * s;
    d->AddText(g_fonts.bf_med, 24 * s, ImVec2(px, y), IM_COL32(60, 59, 50, 255),
               TR("For a server that is not listed, such as a friend's private one. Ask its host for the address."), nullptr,
               pw - 60 * s);
    y += 74 * s;
    const ImVec2 f0(px, y), f1(x0 + pw - 30 * s, y + 64 * s);
    d->AddRectFilled(f0, f1, IM_COL32(244, 239, 223, 255));
    d->AddRect(f0, f1, kTableGreen, 0, 0, 4 * s);
    const std::string shown = direct_text_.empty() && !direct_keys_ ? "" : direct_text_;
    Text(d, g_fonts.bf_med, 34 * s, ImVec2(f0.x + 16 * s, CapTop(f0.y, 64 * s, 34 * s)), kTableInk, shown);
    if (std::fmod(MenuTime(), 1.0) < 0.6) {
      const float cx = f0.x + 18 * s + Width(g_fonts.bf_med, 34 * s, shown);
      d->AddRectFilled(ImVec2(cx, f0.y + 14 * s), ImVec2(cx + 3 * s, f1.y - 14 * s), kTableInk);
    }
    y += 76 * s;
    Text(d, g_fonts.bf_med, 20 * s, ImVec2(px, y), direct_error_.empty() ? kTableFaint : kBfRed,
         direct_job_ ? TR("LOOKING FOR THE SERVER...") : direct_error_.empty() ? TR("AN ADDRESS AND PORT, OR A NAME. THE PORT IS 18300 IF YOU LEAVE IT OUT.")
                                                                          : Upper(direct_error_));
    y += 44 * s;
    // Recent servers: a click (or Y with a controller) fills the address.
    const auto recent = RecentServers();
    if (!recent.empty()) {
      Text(d, g_fonts.bf_med, 20 * s, ImVec2(px, y), kTableFaint, TR("RECENT"));
      y += 30 * s;
      for (size_t i = 0; i < recent.size() && i < 3; ++i) {
        const std::string& r = recent[i];
        const ImVec2 r0(px, y), r1(x0 + pw - 30 * s, y + 38 * s);
        Text(d, g_fonts.bf_med, 25 * s, ImVec2(px, CapTop(y, 38 * s, 25 * s)), kTableInk, Upper(r.substr(0, r.find('|'))));
        if (ImGui::IsMouseHoveringRect(r0, r1) && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
          direct_text_ = r.substr(r.find('|') + 1);
        y += 40 * s;
      }
      if (in.y) direct_text_ = recent[0].substr(recent[0].find('|') + 1);
    }
    // The on screen keys: numbers, the dot and the colon; ABC for the letters of a name.
    static const char* kDigits[] = {"1", "2", "3", "DEL", "4", "5", "6", ".", "7", "8", "9", ":", "ABC", "0", "-", N_("CONNECT")};
    static const char* kLetters[] = {"Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "A", "S", "D", "F", "G", "H",
                                     "J", "K", "L", ".", "Z", "X", "C", "V", "B", "N", "M", "123", "DEL", N_("CONNECT")};
    const int cols = direct_letters_ ? 10 : 4, count = direct_letters_ ? 30 : 16;
    const char* const* keys = direct_letters_ ? kLetters : kDigits;
    const float kx = x0 + pw + 40 * s, kw = x1 - kx, gap = 10 * s;
    const float cw = (kw - gap * float(cols - 1)) / float(cols), ch = direct_letters_ ? 70 * s : 86 * s;
    Text(d, g_fonts.bf_med, 21 * s, ImVec2(kx, top - 2 * s), IM_COL32(201, 196, 178, 255), TR("ON SCREEN KEYS (A OPENS THEM ON A CONTROLLER)"));
    direct_key_ = std::clamp(direct_key_, 0, count - 1);
    int pressed = -1;
    for (int k = 0; k < count; ++k) {
      const ImVec2 k0(kx + float(k % cols) * (cw + gap), top + 34 * s + float(k / cols) * (ch + gap));
      const ImVec2 k1(k0.x + cw, k0.y + ch);
      const bool sel = direct_keys_ && k == direct_key_;
      d->AddRectFilled(k0, k1, sel ? kTableGreen : IM_COL32(233, 230, 220, 255));
      const float size = std::string(keys[k]).size() > 1 ? 22 * s : 30 * s;
      Text(d, g_fonts.bf, size, ImVec2((k0.x + k1.x - Width(g_fonts.bf, size, TR(keys[k]))) * 0.5f, CapTop(k0.y, ch, size)),
           sel ? IM_COL32(255, 255, 255, 255) : kTableInk, TR(keys[k]));
      if (ImGui::IsMouseHoveringRect(k0, k1) && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) pressed = k, direct_key_ = k;
    }
    if (direct_keys_) {
      if (in.left) direct_key_ = (direct_key_ / cols) * cols + (direct_key_ % cols + cols - 1) % cols;
      if (in.right) direct_key_ = (direct_key_ / cols) * cols + (direct_key_ % cols + 1) % cols;
      if (in.up) direct_key_ = (direct_key_ + count - cols) % count;
      if (in.down) direct_key_ = (direct_key_ + cols) % count;
      if (in.accept) pressed = direct_key_;
      if (in.x && !direct_text_.empty()) direct_text_.pop_back();
    } else if (in.accept && !ImGui::IsKeyPressed(ImGuiKey_Enter) && !ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) {
      direct_keys_ = true;
    }
    if (pressed >= 0) {
      const std::string k = keys[pressed];
      if (k == "DEL") {
        if (!direct_text_.empty()) direct_text_.pop_back();
      } else if (k == "ABC" || k == "123") {
        direct_letters_ = !direct_letters_, direct_key_ = 0;
      } else if (k == "CONNECT") {
        if (!direct_job_) DirectConnect();
      } else if (direct_text_.size() < 64) {
        direct_text_ += direct_letters_ ? char(std::tolower(static_cast<unsigned char>(k[0]))) : k[0];
      }
    }
    if ((in.start || ImGui::IsKeyPressed(ImGuiKey_Enter) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter)) && !direct_job_)
      DirectConnect();
    BrowserHints(d, s, x0, io.DisplaySize.y - 62 * s,
                 direct_keys_ ? std::vector<std::pair<std::string, std::string>>{{"A", TR("Type")}, {"X", TR("Delete")}, {"START", TR("Connect")}, {"B", TR("Done typing")}}
                              : std::vector<std::pair<std::string, std::string>>{{"A", TR("Type")}, {"START", TR("Connect")}, {"LB", TR("Tabs")}, {"B", TR("Back")}});
    if (in.back) {
      if (direct_keys_) direct_keys_ = false;
      else page_ = Page::kMain, row_ = 1;
    }
  }
  std::vector<std::string> RecentServers() {
    std::vector<std::string> out;
    const std::string all = settings_.Get("recent_servers", "");
    for (size_t at = 0; at < all.size();) {
      const size_t end = std::min(all.find(';', at), all.size());
      if (const std::string r = all.substr(at, end - at); r.find('|') != std::string::npos) out.push_back(r);
      at = end + 1;
    }
    return out;
  }

  // Without a saved choice the frame rate follows bf_unlock_fps and bf_max_fps (so a command line sets it for tests).
  static std::string DefaultFrameRate() {
    if (!REXCVAR_GET(bf_unlock_fps)) return "30";
    const double max_fps = REXCVAR_GET(bf_max_fps);
    return max_fps <= 0 ? "unlimited" : std::to_string(int(max_fps));
  }

  // The frame rates offered (TekRantGaming, 9 Nov 2026): the game updates its world 30 times a second, so rates that divide
  // into 30 keep motion even. Every rate and Unlimited, whatever the screen's refresh rate or a limit set outside the
  // game (TekRantGaming, 15 Nov 2026: "unlimited frame rate truly is unlimited frame rate"; from 9 Nov they were held
  // to the screen's rate and to NVIDIA's Max Frame Rate or one measured, frame_cap.cpp, now gone).
  double ScreenRefresh() {
    rex::ui::Window* window = window_ ? window_() : nullptr;
    const DisplayMode current = CurrentDisplayMode(window ? 0 : std::atoi(settings_.Get("monitor", "0").c_str()), window);
    return current.refresh > 0 ? current.refresh : 0;
  }
  std::vector<std::string> OfferedRates() {
    std::vector<std::string> rates;
    for (int r = 30; r <= 240; r += 30) rates.push_back(std::to_string(r));
    rates.push_back("unlimited");
    return rates;
  }
  // The saved choice as it applies now: the highest offered rate at or below it (110 or 144 saved: 90 or 120).
  std::string EffectiveFrameRate() {
    const std::string saved = settings_.Get("frame_rate", DefaultFrameRate());
    const std::vector<std::string> rates = OfferedRates();
    if (std::find(rates.begin(), rates.end(), saved) != rates.end()) return saved;
    const int want = saved == "unlimited" ? 100000 : std::atoi(saved.c_str());
    std::string best = "30";
    for (const std::string& r : rates)
      if (r != "unlimited" && std::atoi(r.c_str()) <= want) best = r;
    return best;
  }
  void FollowScreenRefresh() {
    const auto now = std::chrono::steady_clock::now();
    if (now < next_refresh_check_) return;
    next_refresh_check_ = now + std::chrono::seconds(1);
    if (std::fabs(ScreenRefresh() - applied_hz_) >= 0.01) ApplyFrameRate();
  }
  void ApplyFrameRate() {
    if (bench_limit_taken_) return SetFrameRate(0);  // the benchmark measures without the limit (BenchmarkTick)
    const std::string fps = EffectiveFrameRate();
    double rate = fps == "unlimited" ? 0.0 : std::atof(fps.c_str());
    const double hz = ScreenRefresh();
    const bool vsync = settings_.Get("vsync", "off") == "on";
    if (vsync && hz > 0 && (rate <= 0 || rate > hz)) rate = hz;
    SetFrameRate(rate);
    applied_hz_ = hz;
    diagnostics::NoteDisplay(hz, rate, vsync);  // the frame time aimed at, for the late presents
    const std::string applied = rate > 0 ? fmt::format("{:.2f}", rate) : "unlimited";
    if (applied != applied_rate_) {
      REXLOG_INFO("BF frame rate: {} (chosen {}; screen {:.2f} Hz{})", applied,
                  settings_.Get("frame_rate", DefaultFrameRate()), hz, vsync ? ", VSync" : "");
      applied_rate_ = applied;
    }
  }

  // ---- settings: King Kong's pages (kk/src/launcher.cpp, settings_layout.h): Display, Graphics, Audio, Controls,
  // Gameplay, in King Kong's order, rows and wording. Every value is saved in bf1943-settings.txt: our own keys,
  // and runtime settings as "cvar.<name>" (set again at every start, ApplyStartupDisplaySettings). Rows that need
  // more of the game found first are shown, greyed, with a note.
  // Diagnostics last (TekRantGaming, 26 Nov 2026: options for better logs for issue reports; diagnostics.h).
  // The settings cleanup (TekRantGaming, 16 Dec 2026: "a professional, well-designed cleanup of all the settings to be in
  // the correct locations and in an order that makes sense, within submenus if required"; docs/SETTINGS-LAYOUT.md):
  // Enhancements is gone, its rows where they belong (Graphics' pages, Gameplay), and Accessibility holds what players
  // switch off for comfort.
  enum Tab { kTabDisplay, kTabGraphics, kTabAudio, kTabControls, kTabGameplay, kTabAccessibility, kTabDiagnostics, kTabCount };
  static constexpr const char* kTabNames[kTabCount] = {N_("DISPLAY"), N_("GRAPHICS"), N_("AUDIO"), N_("CONTROLS"), N_("GAMEPLAY"),
                                                       N_("ACCESSIBILITY"), N_("DIAGNOSTICS")};
  // Graphics' own pages (sub_ kSubGfxImage...), opened from its front page, which has the preset and a row for each.
  static constexpr int kGfxPages = 4;
  static constexpr const char* kGfxPageNames[kGfxPages] = {N_("Upscaling & image"), N_("Lighting & shadows"),
                                                           N_("Effects & detail"), N_("Advanced")};
  static constexpr const char* kNotYet = N_("This cannot be changed yet.");

  struct SettingRow {
    std::string section, name, help;
    std::vector<std::string> options;
    int index = 0;
    std::function<void(int)> choose;  // null: a row that only informs (or a slider)
    std::string value;                // shown for a row without options
    bool slider = false;
    float lo = 0, hi = 1, step = 1, val = 0;
    std::function<void(float)> set;
    std::function<std::string(float)> format;
    std::function<void()> activate;  // a row that opens a page or does something
    bool disabled = false;
    std::string note;  // why it is greyed
    // A binding's row (13 Nov 2026): its four slots (two keys, two mouse buttons; empty: none), the slot the
    // controller or the arrow keys are on, the one waiting for a press (-1: none), and a click on one. `nudge`: left
    // and right on any row that wants them (-1, 1).
    std::vector<std::string> slots;
    // The controller's page (18 Nov 2026, the user: "mimic the look and layout of the Mouse and Keyboard remap submenu
    // for the Controller remap submenu so that the controller UI icons/glyphs are used in the box input fields"): its
    // slot is a controller part ("a", "lt", "up", ... or a stick axis "rx", "-ly"), drawn as the controller's glyph.
    bool pad_glyphs = false;
    // Plane flight's rows (game_menu_controls.inc FlightRows): the boxes that clash with another action (bit per box,
    // drawn red), and the first box's column name in place of CONTROLLER.
    unsigned slot_clash = 0;
    std::string slot_header;
    int slot_cursor = 0, slot_capture = -1;
    std::function<void(int)> slot_click;
    std::function<void(int)> nudge;
    int gfx_page = 0;       // a Graphics row's page (1 to kGfxPages, kGfxPageNames); 0: not a Graphics page's row
    std::string start_key;  // a setting taken only at the start ("cvar.<name>" or a settings key): NEXT START if changed
    int preview = 0;  // a picture over the row (game_menu_settings.inc): 1 the crosshairs at the HUD's scale, 2 the minimap's sizes
  };

  // Settings the renderer or the window take only at the start (their rows say "Applies at the next start"). Their
  // values as this run started: a changed one shows NEXT START on its row, and the setup restarts the game at its end
  // (TekRantGaming, 8 Nov: the setup's DLAA and Ultra shadows only arrived at the second start, which then ran much slower
  // than the first match).
  // 17 Nov 2026: the temporal upscaler and its mode (bf_temporal, bf_temporal_mode) apply at once (NativeXRenderer D804).
  // 16 Dec 2026 (the settings cleanup): Transparent edges, Sharpness, the spatial upscaler's filter and Shadow quality
  // apply at once too (D951 to D953). What changes the render scale still waits: the upscale ratio (the spatial
  // upscaler switched on or off, its mode, the render resolution) and Fill screen, as the translated shaders carry it
  // (D37); the game's own text in its language, read at its start; frame generation, made at the renderer's start.
  // Ours, 28 Dec 2026: the render scale applies at once, and so do all the upscalers. Theirs are here for a graphics
  // card that refuses a device made for all of them (UpscalerBack::next_start): only then they wait.
  static constexpr const char* kStartCvars[] = {"native_x_renderer_frame_generation", "bf_temporal", "bf_temporal_mode",
                                                "user_language", "native_x_renderer_fill_screen"};
  // 27 Nov 2026: the Black box row and Logging verbosity too (without them a change there said nothing and the game ran
  // on at the old verbosity: a Verbose match logged at Normal).
  // The Diagnostics rows apply in the game (diagnostics::ApplyNow, 27 Nov 2026); only the log's size waits for a start.
  static constexpr const char* kStartKeys[] = {/* ours: "monitor" goes at once (graphics_page.inc) */ "window_width", "window_height", "diag_log_size"};
  std::map<std::string, std::string> started_with_;
  // A start key's value as it takes effect: Diagnostics' keys are on (and Automatic) when missing (diagnostics.h).
  std::string StartKeyValue(const std::string& key) {
    const std::string def = key == diagnostics::kLogSizeKey     ? "auto"
                            : key == diagnostics::kVerbosityKey ? "normal"
                            : key.rfind("diag_", 0) == 0        ? "1"
                                                                : "";
    return settings_.Get(key, def);
  }
  std::string StartValue(const std::string& key) {
    return key.rfind("cvar.", 0) == 0 ? Cvar(key.substr(5)) : StartKeyValue(key);
  }
  void NoteStartValues() {
    for (const char* c : kStartCvars) started_with_[std::string("cvar.") + c] = Cvar(c);
    for (const char* k : kStartKeys) started_with_[k] = StartKeyValue(k);
  }
  bool StartChanged(const std::string& key) {
    // Before the game runs the renderer's settings are not taken yet: they apply at Play.
    if (pre_game_ && key.rfind("cvar.", 0) == 0) return false;
    if (key.rfind("cvar.bf_temporal", 0) == 0 && !bf::reborn::upscaler_back().next_start.load()) return false;  // ours
    const auto it = started_with_.find(key);
    if (it == started_with_.end()) return false;
    const std::string now = StartValue(key);
    if (now == it->second) return false;
    // "2" and "2.000000" are the same setting.
    char* e1 = nullptr;
    char* e2 = nullptr;
    const double a = std::strtod(now.c_str(), &e1), b = std::strtod(it->second.c_str(), &e2);
    if (!now.empty() && !it->second.empty() && !*e1 && !*e2) return a != b;
    return true;
  }
  bool RestartPending() {
    for (const auto& [key, value] : started_with_)
      if (StartChanged(key)) return true;
    return false;
  }
  bool Pending(const SettingRow& r) { return !r.start_key.empty() && StartChanged(r.start_key); }
  // Starts the game again for the settings taken at the start (the setup's end, Settings from Home).
  void RestartForSettings(const char* why) {
    std::string changed;
    for (const auto& [key, value] : started_with_)
      if (StartChanged(key)) changed += (changed.empty() ? "" : ", ") + key;
    REXLOG_INFO("BF launcher: restarting for the settings taken at the start ({}; {})", changed, why);
    // Ours: out of a match with a backend of its own: the next start is on the main servers (as OwnBackendLeaveTick).
    if (!own_backend_.empty() && !main_host_.empty())
      for (const char* name : {"BF_OWN_BACKEND", "BF_OWN_BACKEND_JOIN", "BF_ONLINE_HOST", "BF_JOIN_TICK", "BF_JOIN_ADDRESS"}) SetEnv(name, "");
    settings_.Save();
    if (update::RestartSelf() && quit_) quit_();
  }

  // A runtime setting as the menu sees it: the saved value, else the runtime's own.
  // 13 Nov 2026 ("create buttons in the Graphics submenu on the bottom for Apply settings, and Restore defaults, that
  // way changes in Graphics are only made if applied"): while the Settings page shows Graphics (defer_graphics_), a
  // row's change is kept aside (gfx_pending_) and the rows read it back, so the page shows what Apply would set;
  // Apply makes the changes, leaving the page without it drops them. gfx_cvars_: every setting the Graphics rows
  // read, for Restore defaults.
  bool defer_graphics_ = false;
  std::map<std::string, std::string> gfx_pending_;
  std::set<std::string> gfx_cvars_;
  // The Settings page draws Keybinds and Remap gamepad as buttons over the Controls rows (the same day): the two
  // rows that opened them are left out of the list there.
  bool controls_buttons_ = false;
  std::string Cvar(const std::string& name) {
    // (The upscale ratio is the renderer's, worked out from the Upscaling rows (ApplyUpscaler) and read for their NEXT
    // START mark only: never one of the page's own settings, so Restore defaults never saves one.)
    if (defer_graphics_ && name != "native_x_renderer_upscale_ratio") {
      gfx_cvars_.insert(name);
      if (auto it = gfx_pending_.find(name); it != gfx_pending_.end()) return it->second;
    }
    const std::string saved = settings_.Get("cvar." + name, "");
    return saved.empty() ? rex::cvar::GetFlagByName(name) : saved;
  }
  void ApplyGraphicsPending() {
    const std::map<std::string, std::string> changes = std::move(gfx_pending_);
    gfx_pending_.clear();
    const bool was = defer_graphics_;
    defer_graphics_ = false;
    for (const auto& [name, value] : changes) {
      REXLOG_INFO("BF settings: GRAPHICS applied {} = {}", name, value);
      SetCvar(name, value);
    }
    defer_graphics_ = was;
  }
  // Every Graphics setting back to the game's own default, kept aside like any change: Apply makes it so.
  void RestoreGraphicsDefaults() {
    for (const std::string& name : gfx_cvars_) {
      const auto def = rex::cvar::bridge::DefaultOf(name);  // SDK names too (anisotropic_override; v0.11)
      if (!def) continue;
      const std::string saved = settings_.Get("cvar." + name, "");
      const std::string now = saved.empty() ? rex::cvar::GetFlagByName(name) : saved;
      if (now != *def) gfx_pending_[name] = *def;
      else gfx_pending_.erase(name);
    }
    REXLOG_INFO("BF settings: GRAPHICS defaults shown ({} settings differ), waiting for Apply", gfx_pending_.size());
  }
  void SetCvar(const std::string& name, const std::string& value) {
    if (defer_graphics_) {
      const std::string saved = settings_.Get("cvar." + name, "");
      if (value == (saved.empty() ? rex::cvar::GetFlagByName(name) : saved)) gfx_pending_.erase(name);
      else gfx_pending_[name] = value;
      return;
    }
    settings_.values["cvar." + name] = value;
    settings_.Save();
    rex::cvar::SetFlagByName(name, value);
    // The game's language is ours too (lang.h): our menus switch at once, the game's own text at its next start.
    if (name == "user_language") lang::SetCurrent(lang::FromGameValue(std::atoi(value.c_str())));
    diagnostics::NoteSettingChanged(name, value);
    // Intel XeSS's own modes above Quality: another upscaler shows and takes Quality instead.
    if (name == "bf_temporal" && value != "xess") {
      const std::string mode = Cvar("bf_temporal_mode");
      if (mode == "ultra_quality_plus" || mode == "ultra_quality") {
        settings_.values["cvar.bf_temporal_mode"] = "quality";
        settings_.Save();
        rex::cvar::SetFlagByName("bf_temporal_mode", "quality");
      }
    }
    // The Upscaler's rows and the Sharpness it stands in for: the renderer's settings follow. It takes the filter and
    // the sharpness between two frames (D952); a changed render scale (the upscale ratio) waits for the next start.
    if (name == "native_x_renderer_sharpness") g_plain_sharpness = value;
    if (name == "native_x_renderer_scaling" || name == "bf_upscaler_mode" || name == "native_x_renderer_sharpness" ||
        name == "bf_render_scale" || name == "bf_temporal" || name == "bf_temporal_mode" || name == "bf_post_aa")
      ApplyUpscaler(false, settings_.Get("nis_support", ""));
  }
  static bool Truthy(const std::string& v) { return v == "true" || v == "1" || v == "on"; }

  // The server's look (TekRantGaming, 20 Nov 2026: "these settings should turn on when joining a night ops server. But
  // if the user's joining one of our normal regular servers ... these settings need to be turned off"; "some of these
  // settings are going to be determined by the server they join and shouldn't be offered to the player"): Day and
  // night, the Volumetric clouds sky, Rain on the lens, Wet weapon and hands, Lamp glow and Lens flare. None is in
  // Settings; each join sets them (saved, so the menus keep the last match's), and each applies at once. Lightning
  // and Storm shake are the player's own (Graphics > Weather). Night Ops' hour and storm are the server's (gmhost.py).
  void ApplyServerLook(bool on, const char* what) { ApplyLook(on, on, what); }
  // D254: `day_night` for Day and night, Lamp glow and Lens flare; `weather` for Volumetric clouds, Rain on the lens
  // and Wet weapon and hands (the weather system). Day and night off with the weather on is not a look: it is on then.
  void ApplyLook(bool day_night, bool weather, const char* what) {
    day_night = day_night || weather;
    look_on_ = day_night;
    look_day_night_ = day_night, look_weather_ = weather;
#if defined(BF_DEV_TOOLS)
    // BF_DEV_KEEP_LOOK=1 (tests): the look settings stay as the command line and the profile gave them, so an A/B run
    // can turn one off (--native_x_renderer_sky=false was set back on by the hosted match's join, 24 Nov 2026).
    if (const char* keep = std::getenv("BF_DEV_KEEP_LOOK"); keep && *keep == '1') {
      REXLOG_INFO("BF night ops: {} server: the server's look left as it is (BF_DEV_KEEP_LOOK)", what);
      return;
    }
#endif
    static constexpr const char* kNightOpsCvars[] = {
        "native_x_renderer_day_night", "native_x_renderer_sky",        "native_x_renderer_rain_lens",
        "native_x_renderer_wetness",   "native_x_renderer_lamp_bloom", "native_x_renderer_lens_flare"};
    int changed = 0;
    for (const char* name : kNightOpsCvars) {
      if (!rex::cvar::GetFlagInfo(name)) continue;
      const std::string_view n(name);
      const bool night = n.ends_with("_sky") || n.ends_with("_rain_lens") || n.ends_with("_wetness") ? weather : day_night;
      const std::string value = night ? "true" : "false";
      if (Truthy(rex::cvar::GetFlagByName(name)) != night) ++changed;
      gfx_pending_.erase(name);  // not left waiting for Graphics' Apply
      settings_.values[std::string("cvar.") + name] = value;
      rex::cvar::SetFlagByName(name, value);
    }
    settings_.Save();
    std::string now;
    for (const char* name : kNightOpsCvars) now += fmt::format(" {}={}", name + 18, rex::cvar::GetFlagByName(name));
    REXLOG_INFO("BF night ops: {} server: the server's look settings {} ({} changed):{}", what,
                weather ? "on" : day_night ? "on but the weather system's (the game's own sky)" : "off", changed, now);
  }

  // Ours: the upscaler chosen last did not start here, or failed while it ran. The renderer goes on with the one of
  // before, and the two rows say so.
  void TakeUpscalerBack() {
    bf::reborn::UpscalerBack& back = bf::reborn::upscaler_back();
    std::string upscaler, mode;
    {
      std::lock_guard lock(back.mutex);
      if (!back.waits) return;
      back.waits = false;
      upscaler = back.upscaler, mode = back.mode;
    }
    REXLOG_WARN("BF upscaler: {} at {} does not run here: {} again", Cvar("bf_temporal"), Cvar("bf_temporal_mode"),
                upscaler);
    settings_.values["cvar.bf_temporal"] = upscaler;
    if (const std::string s = settings_.Get("upscaler_itself", ""); s == "1" || s == "2") settings_.values["upscaler_itself"] = "no";
    if (!mode.empty()) settings_.values["cvar.bf_temporal_mode"] = mode;
    settings_.Save();
    rex::cvar::SetFlagByName("bf_temporal", upscaler);
    if (!mode.empty()) rex::cvar::SetFlagByName("bf_temporal_mode", mode);
    ApplyUpscaler(true, settings_.Get("nis_support", ""));
  }

  // The Upscaler row's choices: Off always, the others only where this GPU runs them (the renderer's answer,
  // NoteTemporalSupport); before the first answer, Off alone. The one chosen stays listed until it is changed. NVIDIA
  // DLSS only with a picture from 4K on (upscaler_files.h).
  static bool DlssPays() {
    const ImGuiIO& io = ImGui::GetIO();
    return bf::reborn::dlss_pays(int(std::lround(io.DisplaySize.x * io.DisplayFramebufferScale.x)),
                                 int(std::lround(io.DisplaySize.y * io.DisplayFramebufferScale.y)));
  }
  std::vector<std::pair<std::string, std::string>> TemporalChoices() {
    std::string supported = settings_.Get("temporal_support", "");
    const std::string chosen = Cvar("bf_temporal");
    // Ours: AMD FSR 3.1 runs on nearly every card, so it is offered before AMD's library was asked too (nothing asked yet, or by
    // an older version). Where it does not run after all the game says so and goes back.
    const std::string files = bf::reborn::upscaler_files();
    if (supported != ",?,?," && (supported.empty() || supported == ",?," || settings_.Get("temporal_support_files", "") != files))
      supported = bf::reborn::upscalers_with_files(",fsr,", files);
    std::vector<std::pair<std::string, std::string>> out = {{TR("Off"), "off"}};
    for (const auto& [title, value] : std::vector<std::pair<std::string, std::string>>{
             {"NVIDIA DLSS", "dlss"}, {"AMD FSR 4", "fsr4"}, {"AMD FSR 3.1", "fsr"}, {"Intel XeSS", "xess"}})
      if ((supported.find("," + value + ",") != std::string::npos && (value != "dlss" || DlssPays())) || value == chosen)
        out.push_back({title, value});
    return out;
  }
  SettingRow Choice(const std::string& section, const std::string& name, const std::string& help,
                    const std::string& cvar, const std::vector<std::pair<std::string, std::string>>& options) {
    SettingRow r{section, name, help};
    const std::string cur = Cvar(cvar);
    std::vector<std::string> values;
    for (size_t i = 0; i < options.size(); ++i) {
      r.options.push_back(options[i].first);
      values.push_back(options[i].second);
      if (options[i].second == cur) r.index = int(i);
    }
    r.choose = [this, cvar, values](int i) { SetCvar(cvar, values[size_t(i)]); };
    for (const char* c : kStartCvars)
      if (cvar == c) r.start_key = "cvar." + cvar;
    return r;
  }
  // A sound device's row (audio_devices.h): System default first (it follows the system's default device), then the
  // devices there now by name. A chosen device that is unplugged stays chosen, shown as not connected: its sound plays
  // on the system default meanwhile and goes back to it when it returns. Listed again at most once a second.
  SettingRow DeviceChoice(const std::string& section, const std::string& name, const std::string& help,
                          audio_devices::Role role) {
    const bool recording = role == audio_devices::Role::kChatIn;
    const double now = MenuTime();
    if (now - devices_listed_at_[recording] > 1.0 || now < devices_listed_at_[recording])
      device_names_[recording] = audio_devices::Names(recording), devices_listed_at_[recording] = now;
    SettingRow r{section, name, help};
    const std::string cvar = audio_devices::CvarOf(role);
    const std::string cur = Cvar(cvar);
    std::vector<std::string> values{""};
    r.options.push_back(TR("System default"));
    for (const std::string& n : device_names_[recording]) r.options.push_back(n), values.push_back(n);
    if (!cur.empty() && std::find(values.begin(), values.end(), cur) == values.end())
      r.options.push_back(TRF("{} (not connected)", cur)), values.push_back(cur);
    for (size_t i = 0; i < values.size(); ++i)
      if (values[i] == cur) r.index = int(i);
    r.choose = [this, cvar, values](int i) { SetCvar(cvar, values[size_t(i)]); };
    r.help += " " + TRF("Now: {}.", r.options[size_t(r.index)]);  // whole, where the row may have to cut a long name short
    return r;
  }
  std::vector<std::string> device_names_[2];  // playback, recording
  double devices_listed_at_[2] = {-10, -10};
  SettingRow Toggle(const std::string& section, const std::string& name, const std::string& help,
                    const std::string& cvar, const std::string& off = TR("Off"), const std::string& on = TR("On")) {
    SettingRow r = Choice(section, name, help, cvar, {{off, "false"}, {on, "true"}});
    r.index = Truthy(Cvar(cvar)) ? 1 : 0;
    return r;
  }
  SettingRow Slider(const std::string& section, const std::string& name, const std::string& help,
                    const std::string& cvar, float lo, float hi, float step, std::function<std::string(float)> format,
                    float fallback = 0) {
    SettingRow r{section, name, help};
    r.slider = true, r.lo = lo, r.hi = hi, r.step = step;
    const std::string cur = Cvar(cvar);  // empty for a setting not in this version yet: its default
    float v = cur.empty() ? fallback : float(std::atof(cur.c_str()));
    // Below the range: the setting's "the game's own" (bf_fov 0 is the game's 85.6, shown as 60 before).
    if (v < lo && fallback >= lo) v = fallback;
    r.val = std::clamp(v, lo, hi);
    r.format = std::move(format);
    r.set = [this, cvar](float v) {
      char b[32];
      std::snprintf(b, sizeof(b), "%g", v);
      SetCvar(cvar, b);
    };
    return r;
  }
  static SettingRow NotYet(SettingRow r) {
    r.disabled = true, r.note = TR(kNotYet);
    return r;
  }
  static std::string Percent(float v) { return std::to_string(int(std::lround(v))) + "%"; }

  // ---- the game's own options: every row of its Controls and Sound / Image pages (common_screens.apt), sent as its
  // pages send them, FSCommand setSetting "<category>,<key>,<value>" and then applySettings "<category>"
  // (control_to_settings), so a change takes effect at once, in a match too (TekRantGaming, 10 Nov: inverted flight and the
  // rest of the original pause menu's pages were missing). The values are its widgets' own: a toggle "0" or "1"
  // (its flight toggle the other way round: inverted is "0"), a list its index, a slider a fraction. Saved here as
  // "game.<category>.<key>" and sent again after each start's sign in (SendGameSettings): the game starts every run
  // from its defaults (settings/gamesettings.dbx in startup-00.fbrb), which are each row's fallback.
  std::string GameValue(const std::string& category, const std::string& key, const std::string& fallback) const {
    return settings_.Get("game." + category + "." + key, fallback);
  }
  // The game's own Vertical look (Game controls, GstInput Scheme2FlipY, sent to the game), for the pad hook's thread
  // (look.cpp: the game negates the right stick's y in land vehicles and boats with it, so the stick value the
  // vehicle mouse gives must be negated too, or a tank's gun goes the wrong way for a player who set it:
  // TekRantGaming, 12 Nov 2026, 0.3.0 players with the mouse). Kept in an atomic: the settings map is the UI thread's.
  // 0.4.1's invert settings from 0.4.0's, once (the review of pull request 16, as of 12 before it: the pull request
  // stopped reading the mouse's "Mouse vertical in vehicles" and cleared the controller's Camera vertical without
  // carrying either over, so inverted players would have been turned round by the update):
  //   - the mouse in vehicles (bf_mouse_invert_y_vehicle) gets what 0.4.0 gave: its Inverted or Normal, or with "Same
  //     as on foot" (the default) the on foot invert;
  //   - the controller's Camera vertical (bf_invert_rs_y, the stick's y turned round before the game) is folded into
  //     the game's own Vertical look settings for each seat (FlipY turned round), and cleared.
  // The mouse's new Invert flight is not carried over, on purpose: mouse flying is a flight stick now (the notes say so).
  void MigrateInvert041() {
    if (settings_.Get("settings_041_invert", "") == "1") return;
    auto saved = [this](const char* name, const std::string& fallback) {
      const std::string v = settings_.Get(std::string("cvar.") + name, "");
      return v.empty() ? fallback : v;
    };
    auto put = [this](const char* name, bool on) {
      settings_.values[std::string("cvar.") + name] = on ? "true" : "false";
      rex::cvar::SetFlagByName(name, on ? "true" : "false");
    };
    // (0.3.0's own bf_mouse_invert_y_vehicle is not read: 0.4.0 went by this setting, and a "Normal" player who still
    // had it on would have been turned round: the review of pull request 16.)
    const std::string vertical = saved("bf_mouse_vehicle_vertical", "same");
    const bool foot = Truthy(saved("bf_mouse_invert_y", "false"));
    const bool vehicles = vertical == "inverted" ? true : vertical == "normal" ? false : foot;
    put("bf_mouse_invert_y_vehicle", vehicles);
    const bool fold = Truthy(saved("bf_invert_rs_y", "false"));
    if (fold) {
      for (const char* k : {"Scheme1FlipY", "Scheme2FlipY", "Scheme4FlipY"}) {
        const std::string key = std::string("game.GstInput.") + k;
        settings_.values[key] = settings_.Get(key, "0") == "1" ? "0" : "1";
      }
      const std::string fly = "game.GstInput.Scheme3FlipY";
      settings_.values[fly] = settings_.Get(fly, "1") == "1" ? "0" : "1";
      put("bf_invert_rs_y", false);
    }
    settings_.values["settings_041_invert"] = "1";
    settings_.Save();
    REXLOG_INFO("BF settings: 0.4.1's invert settings from 0.4.0's: the mouse in vehicles {}{}",
                vehicles ? "inverted" : "normal", fold ? "; the controller's Camera vertical folded into the game's own" : "");
  }
  // 0.4.8's own invert for Free-Look in planes (bf_mouse_invert_y_air_look, plane_mouse.cpp; TekRantGaming, 23 Nov
  // 2026: Invert Air "should never be tied to Invert Vehicle"). Before it, plane Free-Look went by Invert vehicle: a
  // player who had that Inverted gets the new setting Inverted too, once, so nobody's Free-Look turns round with the
  // update. From then on the two are separate settings.
  void MigrateAirLook048() {
    if (settings_.Get("settings_048_air_look", "") == "1") return;
    const std::string vehicle = settings_.Get("cvar.bf_mouse_invert_y_vehicle", "");
    if (Truthy(vehicle) && settings_.Get("cvar.bf_mouse_invert_y_air_look", "").empty()) {
      settings_.values["cvar.bf_mouse_invert_y_air_look"] = "true";
      rex::cvar::SetFlagByName("bf_mouse_invert_y_air_look", "true");
    }
    settings_.values["settings_048_air_look"] = "1";
    settings_.Save();
    REXLOG_INFO("BF settings: Free-Look in planes has its own invert now ({}, from Invert vehicle once)",
                Truthy(vehicle) ? "inverted" : "normal");
  }
  void RefreshGameFlipY() {
    game_flip_y_.store(GameValue("GstInput", "Scheme2FlipY", "0") == "1", std::memory_order_relaxed);
    // Ours, on foot: for the Reborn controller input (input_settings.cpp LookStickNow).
    foot_flip_y_.store(GameValue("GstInput", "Scheme1FlipY", "0") == "1", std::memory_order_relaxed);
    const std::string layout = GameValue("GstInput", "Scheme1InputType", "0");
    foot_southpaw_.store(layout == "1" || layout == "3", std::memory_order_relaxed);
  }
  void SetGameValue(const std::string& category, const std::vector<std::string>& keys, const std::string& value) {
    for (const auto& k : keys) settings_.values["game." + category + "." + k] = value;
    settings_.Save();
    RefreshGameFlipY();
    if (!signed_in_once_) return;  // sent after the sign in (Show)
    for (const auto& k : keys) GameCommand("setSetting", category + "," + k + "," + value);
    GameCommand("applySettings", category);
  }
  // At the first sign in of a run: every saved one to the game, a category at a time as its pages do.
  void SendGameSettings() {
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> by_category;
    for (const auto& [key, value] : settings_.values) {
      if (key.rfind("game.", 0) != 0) continue;
      const size_t dot = key.find('.', 5);
      if (dot == std::string::npos || value.empty()) continue;
      by_category[key.substr(5, dot - 5)].push_back({key.substr(dot + 1), value});
    }
    for (const auto& [category, values] : by_category) {
      for (const auto& [key, value] : values) GameCommand("setSetting", category + "," + key + "," + value);
      GameCommand("applySettings", category);
      REXLOG_INFO("BF launcher: sent the game's {} options ({} saved)", category, values.size());
    }
  }
  SettingRow GameChoice(const std::string& section, const std::string& name, const std::string& help,
                        const std::string& category, const std::vector<std::string>& keys, const std::string& fallback,
                        const std::vector<std::pair<std::string, std::string>>& options) {
    SettingRow r{section, name, help};
    const std::string cur = GameValue(category, keys.front(), fallback);
    std::vector<std::string> values;
    for (size_t i = 0; i < options.size(); ++i) {
      r.options.push_back(options[i].first);
      values.push_back(options[i].second);
      if (options[i].second == cur) r.index = int(i);
    }
    r.choose = [this, category, keys, values](int i) { SetGameValue(category, keys, values[size_t(i)]); };
    return r;
  }
  // A slider of the game's (0 to 1), shown in percent.
  SettingRow GameSlider(const std::string& section, const std::string& name, const std::string& help,
                        const std::string& category, const std::string& key, float fallback) {
    SettingRow r{section, name, help};
    r.slider = true, r.lo = 0, r.hi = 100, r.step = 5;
    const std::string cur = GameValue(category, key, "");
    r.val = std::clamp(cur.empty() ? fallback * 100 : float(std::atof(cur.c_str())) * 100, 0.0f, 100.0f);
    r.format = Percent;
    r.set = [this, category, key](float v) {
      char b[32];
      std::snprintf(b, sizeof(b), "%g", std::clamp(v, 0.0f, 100.0f) / 100.0f);
      SetGameValue(category, {key}, b);
    };
    return r;
  }

  // ---- the settings' search (17 Dec 2026, TekRantGaming: "A search bar may also be useful"): every tab's rows whose
  // name, section or help has the words typed, under their tab's name. Controls' device pages are searched through
  // the rows that change a value (their sub pages open only from the tab).
  std::string settings_search_;
  bool settings_typing_ = false;  // a keyboard types into the search field
  bool searching_now_ = false;
  bool SettingsSearching() const { return page_ == Page::kSettings && !settings_search_.empty(); }
  static std::string AsciiLower(std::string t) {
    for (char& c : t) c = char(std::tolower(static_cast<unsigned char>(c)));
    return t;
  }
  std::vector<SettingRow> SearchRows() {
    std::vector<std::string> words;
    {
      std::string w;
      for (char c : AsciiLower(settings_search_) + " ") {
        if (c == ' ') {
          if (!w.empty()) words.push_back(w), w.clear();
        } else {
          w += c;
        }
      }
    }
    std::vector<SettingRow> out;
    const Sub sub_was = sub_;
    sub_ = kSubNone;  // each tab's own rows, as its front page builds them
    for (int t = 0; t < kTabCount; ++t) {
      if (GfxListOn() && t == kTabDisplay) continue;  // ours: its rows are with the graphics
      std::vector<SettingRow> rows = t == kTabControls ? ControlsRows() : RowsOf(t);
      if (t == kTabGraphics) {  // the preset, then every row of Graphics' four pages (not the rows that open them)
        rows.erase(std::remove_if(rows.begin(), rows.end(), [](const SettingRow& r) { return bool(r.activate); }), rows.end());
        for (SettingRow& r : GfxListOn() ? GfxSearchRows() : GraphicsPageRows()) rows.push_back(std::move(r));
      }
      for (const SettingRow& r : rows) {
        if (t == kTabControls && (r.activate || !r.slots.empty())) continue;
        std::string hay = AsciiLower(r.name + " " + TR(r.name.c_str()) + " " + r.section + " " + TR(r.section.c_str()) + " " +
                                     r.help + " " + TR(kTabNames[t]));
        // The short names players type for what the rows spell out.
        static const std::pair<const char*, const char*> kShort[] = {
            {"field of view", " fov"}, {"antialias", " aa"}, {"ambient occlusion", " ao"}, {"global illumination", " gi"},
            {"depth of field", " dof"}, {"frame rate", " fps"}, {"vsync", " v-sync vertical sync"}, {"heads up", " hud"}};
        for (const auto& [long_name, short_name] : kShort)
          if (hay.find(long_name) != std::string::npos) hay += short_name;
        bool all = true;
        for (const std::string& w : words) all = all && hay.find(w) != std::string::npos;
        if (!all) continue;
        out.push_back(r);
        out.back().section = Sentence(TR(kTabNames[t])) + " \xC2\xB7 " + TR(r.section.c_str());
      }
    }
    sub_ = sub_was;
    return out;
  }

  std::vector<SettingRow> RowsOf(int tab) {
    if (own_rows_) return OwnRows();  // ours: the second player's page (menu/second_player_page.inc)
    if (page_ == Page::kSettings && sub_ == kSubNone && SettingsSearching() && !searching_now_) {
      searching_now_ = true;  // (SearchRows asks each tab's own rows through here)
      std::vector<SettingRow> found = SearchRows();
      searching_now_ = false;
      return found;
    }
    switch (tab) {
      case kTabDisplay: return DisplayRows();
      case kTabGraphics: return GraphicsRows();
      case kTabAudio: return AudioRows();
      case kTabControls:
        // Settings > Controls and the first start's Controls step: one device's page (game_menu_controls.inc).
        if (sub_ == kSubNone && (page_ == Page::kSettings || page_ == Page::kSetupSettings) && ctl_device_ >= 0)
          return DeviceControlsRows(ctl_device_);
        return sub_ == kSubRemap ? RemapRows() : sub_ == kSubKeys ? KeyRows() : ControlsRows();
      case kTabAccessibility: return AccessibilityRows();
      case kTabDiagnostics: return DiagnosticsRows();
      default: return GameplayRows();
    }
  }

  std::vector<SettingRow> DisplayRows() {
    std::vector<SettingRow> rows;
    rex::ui::Window* window = window_ ? window_() : nullptr;
    const int monitor = std::atoi(settings_.Get("monitor", "0").c_str());
    if (modes_monitor_ != monitor || !modes_listed_ || displays_.size() != rex::ui::GetDisplays().size()) {  // ours: one came or went
      modes_ = ListDisplayModes(monitor, window);
      displays_ = ListDisplays();
      modes_monitor_ = monitor, modes_listed_ = true;
    }
    const bool fullscreen = settings_.Get("fullscreen", "off") == "on";
    const std::string mode_value = settings_.Get("fullscreen_mode", "desktop");
    const bool exclusive = fullscreen && ParseDisplayMode(mode_value).has_value();
    const DisplayMode desktop = DesktopDisplayMode(monitor, window);
    auto size = [](int w, int h) { return std::to_string(w) + " \xC3\x97 " + std::to_string(h); };

    SettingRow mode{N_("Screen"), N_("Window mode"), TR("How the game fills your screen: in a window, borderless or fullscreen."),
                    {TR("Windowed"), TR("Borderless"), TR("Fullscreen")}, !fullscreen ? 0 : exclusive ? 2 : 1};
    mode.choose = [this, monitor, desktop](int i) {
      settings_.values["fullscreen"] = i ? "on" : "off";
      if (i == 1) settings_.values["fullscreen_mode"] = "desktop";
      if (i == 2 && !ParseDisplayMode(settings_.Get("fullscreen_mode", "desktop"))) {
        const float rate = HighestRefreshAt(modes_, desktop.width, desktop.height);
        settings_.values["fullscreen_mode"] = DisplayMode{desktop.width, desktop.height, rate}.Value();
      }
      settings_.Save();
      if (window_) ApplyFullscreenMode(window_(), monitor, settings_.Get("fullscreen_mode", "desktop"));
      if (fullscreen_) fullscreen_(i != 0);
    };
    rows.push_back(mode);

    SettingRow mon{N_("Screen"), N_("Monitor"), TR("Which screen the game opens on."), {TR("Default")}, 0};
    for (size_t i = 0; i < displays_.size(); ++i)
      mon.options.push_back((displays_[i].primary ? TRF("Display {} (main)", i + 1) : TRF("Display {}", i + 1)) +
                            "  \xC2\xB7  " + size(displays_[i].width, displays_[i].height));
    mon.index = std::clamp(monitor, 0, int(mon.options.size()) - 1);
    mon.choose = [this, exclusive](int i) {  // ours: at once
      settings_.values["monitor"] = std::to_string(i);
      if (exclusive) {  // the new screen's own size
        const DisplayMode there = DesktopDisplayMode(i, nullptr);
        settings_.values["fullscreen_mode"] = DisplayMode{there.width, there.height, HighestRefreshAt(ListDisplayModes(i, nullptr), there.width, there.height)}.Value();
      }
      settings_.Save();
      if (!window_ || !window_()) return;
      if (exclusive) ApplyFullscreenMode(window_(), i, settings_.Get("fullscreen_mode", "desktop"));
      rex::ui::ShowOn(window_(), i, Cvar("monitors_across") == "true");
    };
    rows.push_back(mon);

    if (!fullscreen) {
      static const std::pair<int, int> kSizes[] = {{0, 0},       {1280, 720},  {1600, 900},
                                                   {1920, 1080}, {2560, 1440}, {3200, 1800}};
      SettingRow win{N_("Screen"), N_("Window size"), TR("The size of the game's window. Applies at the next start."), {}, 0};
      win.start_key = "window_width";
      std::vector<std::pair<int, int>> sizes;
      const int w = std::atoi(settings_.Get("window_width", "0").c_str());
      const int h = std::atoi(settings_.Get("window_height", "0").c_str());
      for (auto [sw, sh] : kSizes) {
        if (desktop.width && (sw >= desktop.width || sh >= desktop.height)) continue;  // must fit with its frame
        if (sw == w && sh == h) win.index = int(sizes.size());
        win.options.push_back(sw ? size(sw, sh) : TR("Default"));
        sizes.emplace_back(sw, sh);
      }
      win.choose = [this, sizes](int i) {
        settings_.values["window_width"] = std::to_string(sizes[size_t(i)].first);
        settings_.values["window_height"] = std::to_string(sizes[size_t(i)].second);
        settings_.Save();
      };
      rows.push_back(win);
    } else if (exclusive) {
      const auto cur = ParseDisplayMode(mode_value);
      SettingRow res{N_("Screen"), N_("Resolution"), TR("The size your screen switches to while the game runs."), {}, -1};
      std::vector<std::pair<int, int>> sizes;
      for (const DisplayMode& m : modes_) {
        if (!sizes.empty() && sizes.back() == std::pair<int, int>{m.width, m.height}) continue;
        if (cur && m.width == cur->width && m.height == cur->height) res.index = int(sizes.size());
        sizes.emplace_back(m.width, m.height);
        res.options.push_back(size(m.width, m.height));
      }
      if (res.index < 0 && cur) {  // a size this display doesn't have
        res.index = int(sizes.size());
        sizes.emplace_back(cur->width, cur->height);
        res.options.push_back(TRF("{} (not on this display)", size(cur->width, cur->height)));
      }
      res.index = std::max(res.index, 0);
      res.choose = [this, sizes, monitor](int i) {
        const auto [w, h] = sizes[size_t(i)];
        settings_.values["fullscreen_mode"] = DisplayMode{w, h, HighestRefreshAt(modes_, w, h)}.Value();
        settings_.Save();
        if (window_) ApplyFullscreenMode(window_(), monitor, settings_.Get("fullscreen_mode", "desktop"));
      };
      rows.push_back(res);
    } else {
      SettingRow res{N_("Screen"), N_("Resolution"), TR("Borderless shows the game at your desktop's size."), {}, 0};
      res.value = size(desktop.width, desktop.height);
      rows.push_back(res);
    }

    {
      const auto cur = ParseDisplayMode(mode_value);
      const DisplayMode shown = exclusive && cur ? DisplayMode{cur->width, cur->height,
                                                               HighestRefreshAt(modes_, cur->width, cur->height)}
                                                 : desktop;
      SettingRow rate{N_("Screen"), N_("Refresh rate"), "", {}, 0};
      rate.value = shown.refresh > 0 ? shown.RateLabel() : "";
      if (exclusive) {
        rate.help = TR("Fullscreen switches your screen to its highest refresh rate.");
      } else {
        const float highest = HighestRefreshAt(modes_, desktop.width, desktop.height);
        rate.help = DesktopBelowHighest(desktop, highest)
                        ? TRF("Windows is set to {}, but your monitor supports {}. Until you change that in Windows, you see "
                              "at most {} FPS.", desktop.RateLabel(),
                              DisplayMode{0, 0, highest}.RateLabel(), int(std::lround(desktop.refresh)))
                        : TR("The game uses the refresh rate that is set in Windows.");
      }
      rows.push_back(rate);
    }

    // Ultrawide (0.4.0): NativeXRenderer fills a screen of any shape with a wider view (Hor+, fov.cpp), the HUD kept at
    // 16:9 in the middle; or the 16:9 picture with bars. "Stretch" did nothing under NativeXRenderer (it always
    // letterboxed). Read at the start (the render scale is fixed then).
    SettingRow aspect{N_("Screen"), N_("Aspect ratio"),
                      TR("Fill screen: on an ultrawide or other non 16:9 screen you see more to the sides, nothing is "
                      "stretched and the HUD stays 16:9 in the middle. Letterbox: the 16:9 picture with bars."),
                      {TR("Fill screen"), TR("Letterbox 16:9")}, Cvar("native_x_renderer_fill_screen") == "false" ? 1 : 0};
    aspect.start_key = "cvar.native_x_renderer_fill_screen";
    aspect.choose = [this](int i) {
      const char* v = i ? "false" : "true";
      settings_.values["cvar.native_x_renderer_fill_screen"] = v;
      settings_.Save();
      rex::cvar::SetFlagByName("native_x_renderer_fill_screen", v);
    };
    rows.push_back(aspect);

    // Picture: brightness and gamma of the game's picture, in the GPU plugin's gamma ramp (King Kong's curve), at
    // once; our menus and the overlays stay as they are.
    rows.push_back(Slider(N_("Picture"), N_("Brightness"),
                          TR("Raises or lowers the darkest parts of the game's picture. Higher shows more in dark "
                          "places, lower gives deeper blacks. White stays the same. The menus do not change. 0 is the "
                          "game's own picture."),
                          "bf_brightness", -50, 50, 1, [](float v) {
                            const int n = int(std::lround(v));
                            return n > 0 ? "+" + std::to_string(n) : std::to_string(n);
                          }));
    rows.push_back(Slider(N_("Picture"), N_("Gamma"),
                          TR("Brightens or darkens the middle tones of the game's picture while black and white stay "
                          "the same. Above 1.00 is brighter, below is darker. 1.00 is the game's own picture."),
                          "bf_gamma", 0.5f, 1.5f, 0.05f, [](float v) {
                            char b[16];
                            std::snprintf(b, sizeof(b), "%.2f", std::round(v * 20.0f) / 20.0f);
                            return std::string(b);
                          }));
    rows.push_back(GameSlider(N_("Picture"), N_("Game brightness"),
                              TR("The game's own brightness from its Image settings, 50% as it starts. Brightness and "
                              "Gamma above change the picture on top of it."),
                              "GstRender", "Brightness", 0.5f));

    SettingRow vsync{N_("Frame rate"), "VSync", TR("Makes each frame wait for your screen's next refresh."),
                     {TR("Off"), TR("On")}, settings_.Get("vsync", "off") == "on" ? 1 : 0};
    vsync.choose = [this](int i) {
      settings_.values["vsync"] = i ? "on" : "off";
      native_x_renderer::SetVsync(i);
      ApplyFrameRate();
      settings_.Save();
    };
    rows.push_back(vsync);

    const std::vector<std::string> rates = OfferedRates();
    std::vector<std::string> rate_names;
    for (const std::string& r : rates)
      rate_names.push_back(r == "30" ? "30 (Xbox 360)" : r == "unlimited" ? TR("Unlimited") : r);
    const std::string fps = EffectiveFrameRate();
    std::string help =
        TR("The most frames the game draws a second. The game updates its world 30 times a second, so these rates keep "
        "motion even. The Xbox 360 ran it at 30. Applies at once.");
    SettingRow frame{N_("Frame rate"), N_("Frame rate"), help, rate_names,
                     int(std::find(rates.begin(), rates.end(), fps) - rates.begin())};
    if (frame.index >= int(rates.size())) frame.index = std::min(1, int(rates.size()) - 1);
    frame.choose = [this, rates](int i) {
      settings_.values["frame_rate"] = rates[size_t(i)];
      settings_.Save();
      ApplyFrameRate();
    };
    rows.push_back(frame);
    rows.push_back(Toggle(N_("Frame rate"), N_("Future frame rendering"),
                          TR("Renders a frame ahead for a higher frame rate, but adds input lag. Off gives the lowest "
                          "input lag. Applies at once."),
                          "bf_two_frames_in_flight"));

    return rows;
  }

  // The preset the Graphics page's settings are now (GraphicsPresets), or -1: Custom.
  int CurrentGraphicsPreset() {
    const auto& presets = GraphicsPresets();
    for (size_t i = 0; i < presets.size(); ++i) {
      bool all = true;
      for (const auto& [name, value] : presets[i].settings) all = all && PresetValueMatches(name, Cvar(name), value);
      if (all) return int(i);
    }
    return -1;
  }
  // A preset's value for this PC: kBestTemporal is the best temporal upscaler this GPU runs (BestTemporal); before
  // the renderer has answered which run, AMD FSR 3.1, noted (temporal_auto) for the answer to change (NoteTemporalSupport).
  std::string PresetValue(const std::string& name, const std::string& value) {
    if (value != kBestTemporal) return value;
    // Ours: in the first start Off, as its preset is timed there; the main menu chooses then.
    const bool pays = settings_.Get("launcher_setup", "") == "done" && UpscalerPays();
    if (pays) {
      SetCvar("bf_temporal_mode", "performance");
      if (settings_.Get("upscaler_itself", "").empty()) settings_.values["upscaler_itself"] = "1";
    }
    REXLOG_INFO("BF settings: {} for the preset: {}", name, pays ? "fsr" : "off");
    return pays ? "fsr" : "off";
  }
  // Ours. AMD FSR 3.1 at Performance in the place of AMD FSR 1 at Quality: on a card of its own with the memory for it,
  // where AMD's library runs, and with a picture from 4K up (upscaler_files.h). Not where the player, or the recommended
  // settings on a slower card, took a deeper step of AMD FSR 1: that one is faster still.
  bool UpscalerPays() {
    const recommended::Hardware& hw = ThisPcHardware();
    const ImGuiIO& io = ImGui::GetIO();
    return settings_.Get("temporal_support", "").find(",fsr,") != std::string::npos &&
           settings_.Get("upscaler_itself", "") != "no" && hw.kind == recommended::GpuKind::kDiscrete &&
           Cvar("bf_upscaler_mode") == "quality" &&
           bf::reborn::fsr_pays(int(std::lround(io.DisplaySize.x * io.DisplayFramebufferScale.x)),
                                int(std::lround(io.DisplaySize.y * io.DisplayFramebufferScale.y)), hw.vram_bytes);
  }
  // Ours. In the menus before a match, once: a player on High or Ultra whose screen and card it pays on gets it. Which upscalers run
  // is known after the first match, and the game's renderer is made later, so nothing changes while it runs. `upscaler_itself`
  // in the settings: missing, not looked at; "1" and "2", chosen, and that many starts without a sign that it ran; "ok",
  // it ran; "hand", the player had chosen one before; "no", it did not run here (never again by itself).
  void UpscalerItself() {
    static double since = -1;
    const std::string state = settings_.Get("upscaler_itself", "");
    if ((state == "1" || state == "2") && bf::reborn::upscaler_back().ran.load()) {
      settings_.values["upscaler_itself"] = "ok";
      settings_.Save();
      return;
    }
    if (!state.empty()) return;
    const bool menus = page_ == Page::kHome || page_ == Page::kMain || page_ == Page::kOffline ||
                       page_ == Page::kServers || page_ == Page::kPrivateMatch || page_ == Page::kFriends;
    static const bool test = [] {
      const std::string start = rex::cvar::GetFlagByName("window_start");
      const char* const asked = std::getenv("BF_DEV_UPSCALER_ITSELF");
      return (start == "background" || start == "hidden") && !(asked && *asked == '1');
    }();
    const auto save = [&](const char* to) { settings_.values["upscaler_itself"] = to, settings_.Save(); };
    if (test || !open_ || !menus || first_on_ || defer_graphics_ || MenuDriverStage() >= 2 ||
        settings_.Get("launcher_setup", "") != "done" || settings_.Get("auto_detect_gpu", "") == "pending" ||
        settings_.Get("temporal_support", "").empty()) {
      since = -1;
      return;
    }
    if (Cvar("bf_temporal") != "off") return save("hand");
    const int preset = CurrentGraphicsPreset();
    if (preset < 0 || GraphicsPresets()[size_t(preset)].settings.front().second != std::string(kBestTemporal) || !UpscalerPays()) {
      since = -1;
      return;
    }
    if (since < 0) since = MenuTime();
    if (MenuTime() - since < 1.0) return;
    save("1");
    SetCvar("bf_temporal_mode", "performance");
    SetCvar("bf_temporal", "fsr");
    REXLOG_INFO("BF upscaler: AMD FSR 3.1 at Performance by itself: the {} preset, a picture from 4K up on {}",
                GraphicsPresets()[size_t(preset)].name, ThisPcHardware().gpu_name);
  }
  void ApplyGraphicsPreset(size_t i, const char* why) {
    const auto& presets = GraphicsPresets();
    if (i >= presets.size()) return;
    for (const auto& [name, value] : presets[i].settings) {
      // NVIDIA NIS where this GPU runs it stays for a preset's AMD FSR 1: both are the upscaler.
      if (std::string(name) == "native_x_renderer_scaling" && std::string(value) == "fsr" &&
          Cvar(name) == "nis" && settings_.Get("nis_support", "") == "1")
        continue;
      // The upscaler's mode the screen was given (Balanced or Performance) stays: it is the screen's (D1506).
      if ((std::string(name) == "bf_temporal_mode" || std::string(name) == "bf_upscaler_mode") &&
          PresetValueMatches(name, Cvar(name), value))
        continue;
      SetCvar(name, PresetValue(name, value));
    }
    settings_.values["graphics_preset"] = presets[i].name;  // the one X goes back to once a row made it Custom
    settings_.Save();
    REXLOG_INFO("BF settings: graphics preset {}{}", presets[i].name, why);
  }

  // Every row of Graphics' four pages (kGfxPageNames), each with its page (gfx_page, from its section at the end).
  // Built whole on every page, the front one too: its rows' summaries read them, and Restore defaults knows every
  // setting they read (Cvar's gfx_cvars_).
  std::vector<SettingRow> GraphicsPageRows() {
    std::vector<SettingRow> rows;
    // No Graphics API row: Vulkan, our renderer, is the only one (DECISIONS.md, 5 Nov 2026 evening). The rows set
    // NativeXRenderer's own settings: the presenter's swap_post_effect and present_effect, which these rows set before,
    // are not used when NativeXRenderer draws (they changed nothing).
    // Antialiasing (TekRantGaming, 9 Nov 2026, after testing them all: "FXAA works the best, so we're only going to
    // offer that, and it should be on by default"): Off or FXAA until 0.4.1, where pull request 16 (ThatZaliaSGuy,
    // merged at TekRantGaming's word "review and merge", 13 Nov) offers SMAA and Intel CMAA 2 again beside it, and the temporal
    // upscalers in a section of their own. Frame generation stays out (it needs DLSS or FSR 3.1 of SDK 1.1.4).
    // 13 Nov 2026 (this fork): SMAA is offered again beside FXAA, at the reference implementation's four presets
    // (NativeXRenderer has had SMAA 1x since D41; the row offered only FXAA since 9 Nov).
    const std::string temporal_now = Cvar("bf_temporal");  // (through Cvar: a change waiting for Apply shows)
    const bool temporal = temporal_now == "fsr4" || temporal_now == "fsr" || temporal_now == "dlss" ||
                          temporal_now == "xess" || temporal_now == "taa";
    SettingRow aa_row = Choice(N_("Image"), N_("Antialiasing"),
                          TR("Smooths jagged edges. FXAA is the lightest and softens the whole picture a little. SMAA "
                          "finds the edges and smooths only those, so textures and text stay sharp: Low and Medium "
                          "are faster, High and Ultra search further along each edge. CMAA 2 (Intel's) smooths "
                          "edges and long slanted lines while leaving everything else untouched, the sharpest of the "
                          "three; Ultra catches fainter edges."),
                          "bf_post_aa",
                          {{TR("Off"), "off"}, {"FXAA", "fxaa"}, {TR("SMAA Low"), "smaa_low"}, {TR("SMAA Medium"), "smaa_medium"},
                           {TR("SMAA High"), "smaa_high"}, {TR("SMAA Ultra"), "smaa_ultra"}, {"CMAA 2", "cmaa"},
                           {TR("CMAA 2 Ultra"), "cmaa_ultra"}});
    if (temporal) aa_row.disabled = true, aa_row.note = TR("The upscaler below antialiases the picture itself.");
    rows.push_back(aa_row);
    // 13 Nov 2026, "Let's build MSAA 2x and 4x": the renderer's own multisampling of the game's view (NativeXRenderer
    // targets.h), for what is thinner than a pixel at a distance (the radio mast, power lines), which the antialiasing
    // above cannot put back. Works together with it.
    // 14 Nov 2026, stage 1 of the day and night work (NativeXRenderer sky.h): a sky of the renderer's own. Since 20 Nov
    // 2026 (TekRantGaming: "some of these settings are going to be determined by the server they join and shouldn't be
    // offered to the player as a customizable option at all") Day and night, the Sky, Rain on the lens and Wet weapon
    // and hands are not here: the server joined decides them (ApplyServerLook). Lightning and Storm shake stay the
    // player's (flashes and a shaking view: some players need them off).
    // (The clock and the weather are not here: "take them out of the graphics settings. Players use what the server
    // sets", 15 Nov 2026. A match's host sets them: Custom match's Weather and time, the admin's F9, a server's page.)
    // 30 Nov 2026 (ally-0486): the clouds' checkerboard (NativeXRenderer), which only the settings file reached. On a
    // ROG Ally the clouds' march was a quarter of the GPU frame (4.0 of 15.4 ms); on, it took 2.3-2.7 ms (+8.6 % FPS,
    // runs c_cbab_day, c_cb_1/2), stills alike.
    rows.push_back(Toggle(N_("Weather"), N_("Fast clouds"),
                          TR("Works out half of the clouds' pixels each frame and fills in the rest from their "
                          "neighbours and the last frames, and takes half the steps through a storm's rain shafts: the "
                          "sky looks the same standing still and a little softer while turning fast, for a noticeably "
                          "higher frame rate on handhelds and integrated graphics. Applies at once."),
                          "native_x_renderer_cloud_checkerboard"));
    SettingRow msaa = Choice(N_("Image"), "MSAA",
                          TR("Draws the edges of everything in the world with 2 or 4 samples in each pixel, so thin "
                          "distant things (masts, power lines, railings) stay whole instead of breaking into dots, "
                          "and edges are smoother. Works together with Antialiasing above. Costs frame rate and "
                          "video memory, 4x more than 2x; the first minutes after a change can stutter while the "
                          "game's shaders are prepared again. Applies at once."),
                          "native_x_renderer_msaa", {{TR("Off"), "1"}, {"2x", "2"}, {"4x", "4"}});
#if defined(__APPLE__)
    // 27 Nov 2026 (NativeXRenderer D260): no MSAA on a Mac, the renderer draws without it whatever is set.
    msaa.options = {TR("Off")};
    msaa.index = 0;
    msaa.disabled = true;
    msaa.note = TR("Not on a Mac: Apple's shader compiler cannot build the game's shaders with MSAA.");
#endif
    if (temporal) msaa.disabled = true, msaa.note = TR("The upscaler below antialiases the picture itself.");  // ours
    rows.push_back(msaa);
    // The Upscaling section (13 Nov 2026): the temporal upscalers, their mode and their own sharpness. They work on
    // the 3D view before the game's post-processing, with the picture's motion, so they also steady shimmer that the
    // antialiasing above cannot. Not offered since 0.4.4 (kTemporalUpscalers): FSR 1 and NIS below stay.
    if (kTemporalUpscalers) {
    rows.push_back(Choice(N_("Upscaling"), N_("Upscaler"),
                          TR("Scales a smaller picture up to your screen with what the last frames showed: sharper "
                          "and steadier than the spatial upscaler below, for more work of the graphics card. Only "
                          "what its maker says runs on your graphics card is listed. Takes the place of Antialiasing, "
                          "MSAA and the spatial upscaler. Applies at once."),
                          "bf_temporal", TemporalChoices()));
    if (settings_.Get("temporal_support", "").find(",dlss,") != std::string::npos && !DlssPays())
      rows.back().help += std::string(" ") + TR("NVIDIA DLSS needs 4K or higher. Below that it does not raise your FPS.");
    {
      // Each vendor's own modes (17 Nov 2026, D807): Intel XeSS has two above Quality, with Intel's names and ratios.
      std::vector<std::pair<std::string, std::string>> modes = {{TR("Native AA"), "native"}};
      if (Cvar("bf_temporal") == "xess")
        modes.insert(modes.end(), {{TR("Ultra Quality Plus"), "ultra_quality_plus"}, {TR("Ultra Quality"), "ultra_quality"}});
      modes.insert(modes.end(), {{TR("Quality"), "quality"}, {TR("Balanced"), "balanced"},
                                 {TR("Performance"), "performance"}, {TR("Ultra Performance"), "ultra_performance"}});
      SettingRow mode = Choice(N_("Upscaling"), N_("Upscaler mode"),
                               TR("Native AA draws the game at your display's resolution and only antialiases. The "
                               "others draw fewer pixels and upscale: faster, a little softer. Applies at once."),
                               "bf_temporal_mode", modes);
      SettingRow sharp = Choice(N_("Upscaling"), N_("Upscaler sharpness"),
                                TR("The upscaler's own sharpening of its result (AMD FSR). Applies at once."),
                                "native_x_renderer_upscaler_sharpness",
                                {{TR("Off"), "0.000000"}, {TR("Low"), "0.250000"}, {TR("Medium"), "0.500000"}, {TR("High"), "0.800000"}});
      if (!temporal) {
        mode.disabled = sharp.disabled = true;
        mode.note = sharp.note = TR("Choose an upscaler first.");
      } else if (Cvar("bf_temporal") == "taa") {
        mode.disabled = sharp.disabled = true;
        mode.note = TR("TAA works at your display's resolution.");
        sharp.note = TR("TAA uses the Sharpness row below.");
      } else if (Cvar("bf_temporal") == "dlss" || Cvar("bf_temporal") == "xess") {
        sharp.disabled = true, sharp.note = TR("Only AMD FSR has a sharpening of its own here.");
      }
      rows.push_back(mode);
      rows.push_back(sharp);
    }
    }  // kTemporalUpscalers
    // Upscaling: King Kong's Upscaler and Upscaler mode rows and their words (TekRantGaming, 11 Nov 2026, v0.2.1: AMD FSR 1 and
    // NVIDIA NIS, "copy exactly that"). NativeXRenderer scales the drawn picture up to the screen with them (D115, on
    // Vulkan, so NIS can run on Linux too: King Kong's NIS is in its Direct3D 12 presenter, Windows only). Off draws the
    // display's resolution, with the Sharpness row; with an upscaler the Upscaler mode says how much of it is drawn and
    // the upscaler sharpens as AMD and NVIDIA made it (ApplyUpscaler).
    // NVIDIA NIS only where this GPU runs it (TekRantGaming, 11 Nov 2026: "ensure that NVIDIA NIS isn't shown to unsupported
    // devices"): the renderer's answer at the last start (D158, nis_support, NoteNisSupport), so not before the first;
    // a NIS chosen before on a GPU that does not run it shows and runs as FSR 1 (ApplyUpscaler). King Kong's sentences
    // for both lists. No Render resolution row (TekRantGaming, 11 Nov 2026): Off draws the display's resolution.
    std::string scaling = Cvar("native_x_renderer_scaling");
    // Ours: on NVIDIA's cards alone, whatever an older version noted (TekRantGaming, 30 December 2026).
    const std::string& card = ThisPcHardware().gpu_name;
    const bool nis_offered = settings_.Get("nis_support", "") == "1" && (card.empty() || card.find("NVIDIA") != std::string::npos || card.find("GeForce") != std::string::npos);
    if (scaling == "nis" && !nis_offered) scaling = "fsr";
    const bool upscaler = scaling == "fsr" || scaling == "nis" || scaling == "metalfx";
    {
      std::vector<std::pair<std::string, std::string>> choices = {{TR("Off"), "bilinear"}, {"AMD FSR 1", "fsr"}};
      if (nis_offered) choices.push_back({"NVIDIA NIS", "nis"});
#if defined(__APPLE__)
      // Apple MetalFX (NativeXRenderer's metalfx.h): Apple's own scaler, on every Mac this game runs on.
      choices.push_back({"Apple MetalFX", "metalfx"});
      const std::string which = TR("AMD FSR 1 and Apple MetalFX work on this Mac; MetalFX is Apple's own, made for its GPUs.");
#else
      const std::string which = nis_offered ? TR("AMD FSR 1 and NVIDIA Image Scaling (NIS) work on any graphics card.")
                                            : TR("AMD FSR 1 works on any graphics card.");
#endif
      SettingRow r = Choice(N_("Upscaling"), N_("Spatial upscaler"),
                            std::string(TR("Scales the picture up to your screen and sharpens it, for a clearer image "
                                        "when the game draws fewer pixels than your screen has.")) + " " +
                                which + " " +
                                TR("Off draws the game at your display's resolution. Applies at once."),
                            "native_x_renderer_scaling", choices);
      r.start_key = "cvar.native_x_renderer_upscale_ratio";  // NEXT START only when the pixels drawn change
      if (Cvar("native_x_renderer_scaling") == "nis" && !nis_offered) r.index = 1;  // runs as FSR 1 here
      // The player's own pick: no automatic NVIDIA NIS after it (upscaler_auto, NoteNisSupport).
      r.choose = [this, pick = r.choose](int i) {
        settings_.values.erase("upscaler_auto");
        pick(i);
      };
      if (temporal) r.disabled = true, r.note = TR("The upscaler above does this.");
      rows.push_back(r);
    }
    if (upscaler) {
      // King Kong's facts under the row: what the game draws for this screen, and the modes that draw the same here.
      const ImGuiIO& io = ImGui::GetIO();
      const int out_w = int(std::lround(io.DisplaySize.x * io.DisplayFramebufferScale.x));
      const int out_h = int(std::lround(io.DisplaySize.y * io.DisplayFramebufferScale.y));
      const std::string mode = Cvar("bf_upscaler_mode");
      std::string help = TR("How many pixels the game draws before the upscaler scales them to your screen. Applies at "
                         "once.");
      std::vector<std::pair<std::string, std::string>> options;
      for (const auto& m : kUpscalerModes) options.push_back({TR(m.label), m.value});
      for (const auto& m : kUpscalerModes) {
        if (mode != m.value) continue;
        const auto drawn = DrawnSizeFor(out_w, out_h, m.ratio);
        auto size = [](std::pair<int, int> s) { return std::to_string(s.first) + "x" + std::to_string(s.second); };
        help += " " + (settings_.Get("fullscreen", "") == "on"
                           ? TRF("Draws {} for your {} screen.", size(drawn), size({out_w, out_h}))
                           : TRF("Draws {} for your {} window.", size(drawn), size({out_w, out_h})));
        std::string same;
        for (const auto& o : kUpscalerModes)
          if (o.value != m.value && DrawnSizeFor(out_w, out_h, o.ratio) == drawn)
            same = same.empty() ? std::string(TR(o.label)) : TRF("{} and {}", same, TR(o.label));
        if (!same.empty()) help += " " + TRF("Same as {} here.", same);
      }
      rows.push_back(Choice(N_("Upscaling"), N_("Spatial upscaler mode"), help, "bf_upscaler_mode", options));
      rows.back().start_key = "cvar.native_x_renderer_upscale_ratio";
    }
    rows.push_back(Choice(N_("Shadows"), N_("Shadow quality"),
                          TR("The shadow maps' detail. Original draws them at the render resolution. Applies at once."),
                          "native_x_renderer_shadow_scale",
                          {{TR("Original"), "0.000000"}, {TR("High (2x)"), "2.000000"}, {TR("Ultra (4x)"), "4.000000"}}));
    // Sharpness: CAS when presenting (native_x_renderer_sharpness, 0 to 1), at the next start; with FSR 1 or NIS their
    // own sharpening instead (King Kong offers no sharpness for them).
    {
      SettingRow sharp = Choice(N_("Image"), N_("Sharpness"), TR("Makes fine detail crisper. Applies at once."),
                                "native_x_renderer_sharpness",
                                {{TR("Off"), "0.000000"}, {TR("Low"), "0.250000"}, {TR("Medium"), "0.500000"}, {TR("High"), "0.800000"}});
      if (upscaler || (temporal && Cvar("bf_temporal") != "taa"))
        sharp.disabled = true, sharp.note = TR("The upscaler sharpens the picture itself.");
      rows.push_back(sharp);
    }
    // 13 Nov 2026 (the rendering quirks: "shimmering smoke effects ... texture shimmer"): what the game draws with
    // alpha to coverage (leaves, fences, some effects) is dithered at the console's 1x, in a 2x2 pattern that
    // sparkles as the camera moves at a PC's resolution. Smooth blends it by its alpha instead (NativeXRenderer D69).
    rows.push_back(Choice(N_("Image"), N_("Transparent edges"),
                          TR("How leaves, fences and other see-through edges are drawn. Original dithers them in a "
                          "fine dot pattern, as on the console: solid from afar, but it can sparkle as you move. "
                          "Smooth blends them instead: no sparkle, a little softer, and thin leaves can look more "
                          "see-through. Applies at once; the game can stutter for a moment while it prepares the new "
                          "look."),
                          "native_x_renderer_alpha_to_coverage", {{TR("Original"), "auto"}, {TR("Smooth"), "blend"}}));
    // 0.4.2 ("can we interpolate animations to the client's frame rate"): tick_blend.cpp's bone blending, which is
    // not finished (the first person weapon and hands still step), offered as an experiment.
    rows.push_back(Toggle(N_("Detail"), N_("Animation smoothing"),
                          TR("Experimental. Soldiers, turrets and other animated parts are blended between the game's "
                          "ticks, so their animations move on every frame you draw instead of in the game's steps. "
                          "Your own weapon and hands in first person are not smoothed yet and can still step. "
                          "Animated things are drawn one tick behind. Off is the game's own animation."),
                          "bf_smooth_bones"));
    rows.push_back(Choice(N_("Image"), N_("Texture filtering"), TR("Keeps the ground and distant textures sharp at steep angles."),
                          "anisotropic_override",
                          {{TR("Game"), "-1"}, {TR("Off"), "0"}, {"2\xC3\x97", "2"}, {"4\xC3\x97", "3"}, {"8\xC3\x97", "4"},
                           {"16\xC3\x97", "5"}}));
    // From Enhancements and Gameplay > Camera (the settings cleanup, 16 Dec 2026): every row that costs frame time is
    // on Graphics' pages and waits for Apply.
    // Soft sun shadows (NativeXRenderer D197; the user, 18 Nov 2026: "Is there a way we can also drastically improve
    // shadow and lighting quality?").
    rows.push_back(Choice(N_("Shadows"), N_("Soft shadows"),
                          TR("Sun shadows with soft edges that widen with the distance to what casts them, as real "
                          "sunlight does: sharp at a post's foot, blurred under a tree's top. Off keeps the game's "
                          "hard edges. Applies at once."),
                          "native_x_renderer_soft_shadows", {{TR("Off"), "off"}, {TR("Soft"), "soft"}, {TR("Softer"), "softer"}}));
    // The sun's rays (NativeXRenderer D279; the user, 30 Nov 2026: "what existing features can we drastically improve so
    // this game doesn't look like it's still being held back by those Xbox 360 limitations?", then sun rays first).
    rows.push_back(Choice(N_("Lighting"), N_("Sun rays"),
                          TR("Shafts of sunlight round whatever stands before the sun: palms, buildings, clouds, your "
                          "weapon. Strongest with the sun low and in view; none under an overcast. At night the moon "
                          "throws fainter ones. Off is the original game's look. Applies at once."),
                          "native_x_renderer_sun_rays", {{TR("Off"), "0"}, {TR("On"), "1"}}));
    // Reflections (the user, 19 Nov 2026: "an option for planar reflections. This is be in the enhancements tab as
    // \"Reflections\" with Off / SSR / Planar"): moved here from Graphics > Sky's Sea reflections. D252: the world drawn
    // again mirrored in the water (native_x_renderer_reflection_mode). D253 (the user, 28 Nov 2026: "New planar
    // reflections replace regular SSR as well. And in-game options, \"Reflections\" will just be a simple
    // \"Original\" for off, and \"Enhanced\" for on"): two choices; a setting saved as SSR shows as Enhanced.
    {
      SettingRow reflections = Choice(N_("Lighting"), N_("Reflections"),
                          TR("How the sea reflects. Enhanced: what is around it from what is on the screen, the shore, "
                          "ships and the sky as it is now, day or night. Original: the game's own water with the sky "
                          "of the hour. Needs the volumetric sky. Applies at once."),
                          // 0.4.8.4: Enhanced is SSR (1) again; planar (2, saved by 0.4.8.3) is drawn as SSR too
                          // (renderer.cpp: planar's black textures in 0.4.8.3).
                          "native_x_renderer_reflection_mode", {{TR("Original"), "0"}, {TR("Enhanced"), "1"}});
      const std::string saved = Cvar("native_x_renderer_reflection_mode");
      const int mode = saved.empty() || saved == "-1" ? (Truthy(Cvar("native_x_renderer_reflections")) ? 2 : 0)
                                                      : std::atoi(saved.c_str());
      reflections.index = mode >= 1 ? 1 : 0;
      rows.push_back(reflections);
    }
    // Ambient occlusion: King Kong's three rows (GTAO, NativeXRenderer D132), all applied at once.
    rows.push_back(Choice(N_("Ambient occlusion"), N_("Ambient occlusion"),
                          TR("Soft shadows where objects meet the ground and each other, under vehicles and in "
                          "corners. Applies at once."),
                          "native_ao_mode", {{TR("Off"), "0"}, {TR("On"), "1"}}));
    rows.push_back(Choice(N_("Ambient occlusion"), N_("AO strength"), TR("How dark the ambient occlusion is. Applies at once."),
                          "native_ao_strength", {{TR("Light"), "1"}, {TR("Medium"), "2"}, {TR("Strong"), "3"}}));
    rows.push_back(Choice(N_("Ambient occlusion"), N_("AO quality"),
                          TR("How many samples the ambient occlusion takes. Higher is smoother and costs more. Applies "
                          "at once."),
                          "native_ao_samples", {{TR("Low"), "1"}, {TR("Medium"), "2"}, {TR("High"), "3"}}));
    // 30 Nov 2026 (ally-0486): GTAO's working resolution, which only the settings file reached. Auto works at full
    // resolution below a render scale of 1.5 (NativeXRenderer D150): on a ROG Ally (1280x720 into 1080p) GTAO took 2.5
    // ms of a 15.4 ms GPU frame at full resolution.
    rows.push_back(Choice(N_("Ambient occlusion"), N_("AO resolution"),
                          TR("The resolution the ambient occlusion works at. Half costs about half as much and looks "
                          "nearly the same; worth it on handhelds and integrated graphics. Auto: full on smaller "
                          "pictures, half from 1080p up. Applies at once."),
                          "native_ao_quality", {{TR("Auto"), "auto"}, {TR("Half"), "half"}, {TR("Full"), "full"}}));
    // Global illumination: King Kong's SSGI (NativeXRenderer D133), one bounce of light from the lit scene, live.
    rows.push_back(Choice(N_("Global illumination"), N_("Global illumination"),
                          TR("Sunlight bouncing off the ground and walls onto what is next to them. Applies at once."),
                          "native_gi_mode", {{TR("Off"), "0"}, {TR("On"), "1"}}));
    rows.push_back(Choice(N_("Global illumination"), N_("GI quality"), TR("How many directions the bounce light is gathered from. Applies at once."),
                          "native_gi_quality", {{TR("Low"), "1"}, {TR("Medium"), "2"}, {TR("High"), "3"}}));
    // Far is the most this page offers (TekRantGaming, 13 Nov 2026: "the GI option should never expose full on the
    // settings only the f8 menu the max setting I weant them to be able to ask for in menu is far"). Full stays in the
    // F8 panel (f8_panel.cpp): one saved there shows here as what is in use, and changing the row leaves it for Near,
    // Medium or Far.
    {
      const bool full = std::atof(Cvar("native_gi_distance").c_str()) >= 4.0;
      std::vector<std::pair<std::string, std::string>> distances = {{TR("Near"), "1"}, {TR("Medium"), "2"}, {TR("Far"), "3"}};
      if (full) distances.push_back({TR("Full (F8 panel)"), "4"});
      SettingRow r = Choice(N_("Global illumination"), N_("GI distance"), TR("How far away the bounce light is drawn. Applies at once."),
                            "native_gi_distance", distances);
      if (full) {
        r.index = 3;
        r.note = TR("Full was chosen in the F8 panel. This page offers Near, Medium and Far.");
        r.choose = [this](int i) { SetCvar("native_gi_distance", i <= 0 ? "1" : i == 1 ? "2" : "3"); };
      }
      rows.push_back(r);
    }
    // The level of detail's distance (frame_rate.cpp: every model's own switch distances times this; D202). Moved here
    // from Graphics > Image (the user, 19 Nov 2026: "Can we also increase the render distance of LOD too, so that
    // essentially the full model is rendered farther out?"). Only 8x draws the far forests' trees as models instead of
    // flat pictures. (ours: what follows the setting, and what it costs, is in docs/r2d/view-distance.md)
    rows.push_back(Slider(N_("Detail"), N_("Detail distance"),
                          TR("How far away buildings, vehicles, soldiers, trees, bushes and rocks keep their full "
                          "models before they switch to simpler ones, how far small things are drawn at all, how "
                          "far the ground keeps its fine shape and how far grass grows. 1x is the original game's. "
                          "Grass reaches twice as far from 2x on and no farther: an enemy who lies in it far away "
                          "is harder to see then. With shadow quality on Ultra the sun's shadows reach twice as far "
                          "too. 8x also draws distant forests as full trees instead of flat pictures. The higher, the "
                          "more work for the processor and the graphics card. Applies within a second."),
                          "bf_lod_distance", 1.0f, 8.0f, 1.0f,
                          [](float v) {
                            return v < 1.5f ? std::string(TR("1\xC3\x97 (original)")) : fmt::format("{:.0f}\xC3\x97", v);
                          },
                          1.0f));
    // After 0.4.5: the renderer's own depth of field while aiming (NativeXRenderer dof.h); the game's zoom blur is gone.
    rows.push_back(Toggle(N_("Depth of field"), N_("ADS depth of field"),
                          TR("While you aim down the sights, the back of the gun near your eye goes softly out of "
                          "focus, less toward its front; the sights and what you aim at stay sharp. Off: everything "
                          "stays sharp. Applies at once."),
                          "native_x_renderer_ads_dof"));
    rows.push_back(Choice(N_("Depth of field"), N_("ADS depth of field strength"),
                          TR("How soft the gun goes while you aim: Low a little, Strong more. The sights stay sharp. "
                          "Applies at once."),
                          "native_x_renderer_ads_dof_strength", {{TR("Low"), "low"}, {TR("Default"), "default"}, {TR("Strong"), "strong"}}));
    rows.push_back(Choice(N_("Depth of field"), N_("Depth of field quality"),
                          TR("How smooth the out of focus blur is: higher takes more samples for each pixel and costs "
                          "more. Applies at once."),
                          "native_x_renderer_dof_quality", {{TR("Low"), "low"}, {TR("Medium"), "medium"}, {TR("High"), "high"}}));
    // HD textures (TekRantGaming, 9 Nov 2026: an HD texture pack, imported in the launcher, toggled here; NativeXRenderer D149).
    // Benched since v0.4.7.4 (TekRantGaming, 18 Nov 2026: "Remove the HD textures options in the game settings ... we're
    // benching it for a while"): the two rows are not shown and no pack is given to the renderer (bf1943_app.h).
    constexpr bool kHdTexturesShown = false;  // the code stays for when they come back
    if (kHdTexturesShown) {
      const fs::path pack = HdPackPath(UserDir());
      std::error_code ec;
      const bool have = fs::exists(pack, ec);
      SettingRow hd = Toggle(N_("Textures"), N_("HD textures"),
                             TR("The game's textures at twice their size, from an HD texture pack you have imported. "
                             "Uses more graphics memory. Applies at the next start."),
                             "native_x_renderer_hd_textures");
      hd.start_key = "cvar.native_x_renderer_hd_textures";
      if (!have) hd.disabled = true, hd.note = TR("Import an HD texture pack first");
      rows.push_back(hd);
      SettingRow import{N_("Textures"), N_("Import HD texture pack"),
                        TR("Choose an HD texture pack file (.bfhd) to copy into the game. It replaces one imported "
                        "before.")};
      const int percent = hd_import_->percent.load();
      std::string result;
      {
        std::lock_guard lock(hd_import_->mutex);
        result = TR(hd_import_->result);
      }
      import.value = percent >= 0 ? TRF("Copying {}%", percent)
                     : !result.empty() ? result
                     : have ? TRF("{} MB imported", fs::file_size(pack, ec) >> 20) : TR("None");
      import.activate = [this] { ImportHdPack(); };
      rows.push_back(import);
    }
    // Rebuild shaders (TekRantGaming, 18 Nov 2026: players fixed black bars and black textures by deleting the shader
    // cache by hand): the whole cache deleted at the next start and the shader page builds it again (update.cpp).
    {
      const fs::path cache = REXCVAR_GET(cache_root).empty() ? UserDir() / "cache" : fs::path(REXCVAR_GET(cache_root));
      const bool waiting = update::ShaderRebuildRequested(cache);
      SettingRow rebuild{N_("Shaders"), N_("Rebuild shaders"),
                         TR("Deletes the game's saved shaders and builds them all again the next time the game starts, "
                         "behind the shader screen. Use it if you see black textures, black bars or other drawing "
                         "faults. Applies at the next start. Your graphics driver's own cache is not cleared by this; the "
                         "game builds them again by itself when the driver changes.")};
      rebuild.value = waiting ? TR("At the next start") : TR("Rebuild");
      rebuild.activate = [this, cache] {
        if (update::RequestShaderRebuild(cache)) {
          settings_.values["shaders_prepared_for"] = "";  // the shader page shows at the next start
          settings_.Save();
        }
      };
      rows.push_back(rebuild);
    }
    // Each section's rows together, the sections in the order they first come (29 Nov 2026, the 0.4.8.5 sweep: rows
    // added by feature, Weather's and Upscaling's among Image's, made the page show IMAGE three times).
    std::vector<std::string> order;
    for (const SettingRow& r : rows)
      if (std::find(order.begin(), order.end(), r.section) == order.end()) order.push_back(r.section);
    const auto rank = [&order](const SettingRow& r) { return std::find(order.begin(), order.end(), r.section) - order.begin(); };
    std::stable_sort(rows.begin(), rows.end(), [&rank](const SettingRow& a, const SettingRow& b) { return rank(a) < rank(b); });
    // Each section's page (kGfxPageNames).
    for (SettingRow& r : rows) {
      const std::string& sec = r.section;
      r.gfx_page = sec == "Upscaling" || sec == "Image"                                                  ? 1
                   : sec == "Shadows" || sec == "Lighting" || sec == "Ambient occlusion" || sec == "Global illumination" ? 2
                   : sec == "Detail" || sec == "Depth of field" || sec == "Weather"                           ? 3
                                                                                                              : 4;
    }
    return rows;
  }

  // Graphics (the settings cleanup, 16 Dec 2026): the front page has the preset and a row for each of the four pages,
  // each with a summary of what it is set to; a page shows its own rows (sub_). Every change on them waits for Apply.
  std::vector<SettingRow> GraphicsRows() {
    std::vector<SettingRow> all = GraphicsPageRows();
    std::vector<SettingRow> rows;
    if (GfxSub(sub_)) {
      for (SettingRow& r : all)
        if (r.gfx_page == sub_ - kSubGfxImage + 1) rows.push_back(std::move(r));
      // Upscaling & image: the upscaler first (it decides what the Image rows can do), then the image; Frame generation
      // last of the upscaling rows, as it builds on the upscaler chosen above it.
      if (sub_ == kSubGfxImage) {
        std::stable_partition(rows.begin(), rows.end(), [](const SettingRow& r) { return r.section == "Upscaling"; });
        std::stable_partition(rows.begin(), rows.end(),
                              [](const SettingRow& r) { return r.section == "Upscaling" && r.name != "Frame generation"; });
      }
      return rows;
    }
    // The preset first: it sets the pages' rows (GraphicsPresets); Custom once one of them is changed.
    {
      const auto& presets = GraphicsPresets();
      SettingRow r{N_("Quality"), N_("Graphics preset"),
                   TR("Sets every setting on Graphics' pages at once. Potato is for integrated graphics and the "
                   "oldest cards, Medium for a GTX 1060 or RX 580 at 1080p, Ultra for the fastest cards. Custom means "
                   "a setting was changed since.")};
      for (const auto& p : presets) r.options.push_back(p.name);
      r.index = CurrentGraphicsPreset();
      if (r.index < 0) {
        r.options.push_back(N_("Custom"));
        r.index = int(presets.size());
      }
      r.choose = [this](int i) { ApplyGraphicsPreset(size_t(i), ""); };
      rows.push_back(r);
      rows.push_back(FitRow());  // ours (preset_test.inc)
    }
    // What a row shows now: its option, or its slider's value ("" without the row).
    auto shown = [&all](const char* name) -> std::string {
      for (const SettingRow& r : all) {
        if (r.name != name) continue;
        if (r.slider) return r.format ? r.format(r.val) : std::to_string(r.val);
        if (!r.options.empty()) return TR(r.options[size_t(std::clamp(r.index, 0, int(r.options.size()) - 1))]);
      }
      return "";
    };
    const std::string off = TR("Off"), dot = " \xC2\xB7 ";
    std::string summary[kGfxPages];
    {
      const std::string temporal = shown("Upscaler"), spatial = shown("Spatial upscaler"), msaa = shown("MSAA");
      const std::string aa = TRF("Antialiasing {}", shown("Antialiasing"));
      summary[0] = !temporal.empty() && temporal != off ? temporal + dot + shown("Upscaler mode")
                   : spatial != off                     ? spatial + dot + aa
                                                        : aa;
      if (!msaa.empty() && msaa != off) summary[0] += dot + "MSAA " + msaa;
    }
    summary[1] = TRF("Shadows {}", shown("Shadow quality")) + dot + TRF("AO {}", shown("Ambient occlusion")) + dot +
                 TRF("GI {}", shown("Global illumination"));
    summary[2] = TRF("Detail {}", shown("Detail distance")) + dot + TRF("Depth of field {}", shown("ADS depth of field"));
    static const char* kAbout[kGfxPages] = {
        N_("The upscaler, antialiasing, MSAA, sharpness, see-through edges and texture filtering."),
        N_("Shadows, soft shadows, sun rays, reflections, ambient occlusion and global illumination."),
        N_("How far models keep their detail, the depth of field while aiming, fast clouds and animation smoothing."),
        N_("Rebuild the game's saved shaders.")};
    for (int p = 0; p < kGfxPages; ++p) {
      SettingRow r{N_("Settings"), kGfxPageNames[p], TR(kAbout[p])};
      r.value = summary[p];
      r.activate = [this, p] { sub_ = Sub(kSubGfxImage + p), row_ = 0, scroll_ = 0; };
      rows.push_back(r);
    }
    return rows;
  }

  std::vector<SettingRow> AudioRows() {
    std::vector<SettingRow> rows;
    // Which device each sound uses (TekRantGaming, 23 Nov 2026: "so users can set what device they have to be output or
    // input devices for both game sound and the game chat"), audio_devices.h.
    rows.push_back(DeviceChoice(N_("Devices"), N_("Game sound output"),
                                TR("Where the game's sound plays: the battle, the music, the menus' sounds and the "
                                "achievement chime. System default follows your system's default device. Applies at "
                                "once."),
                                audio_devices::Role::kGame));
    rows.push_back(DeviceChoice(N_("Devices"), N_("Chat output"),
                                TR("Where other players' voices play, for example a headset while the game plays on "
                                "speakers. System default follows your system's default device. Applies at once."),
                                audio_devices::Role::kChatOut));
    rows.push_back(DeviceChoice(N_("Devices"), N_("Chat input"),
                                TR("The microphone the voice chat records you from. System default follows your "
                                "system's default microphone. Applies at once."),
                                audio_devices::Role::kChatIn));
    rows.push_back(Slider(N_("Game audio"), N_("Master volume"), TR("How loud all game audio is. Applies during play."),
                          "bf_master_volume", 0, 100, 1, Percent));
    rows.push_back(Slider(N_("Game audio"), N_("Music volume"), TR("How loud the game's music is, in menus, loading and matches. Applies at once."), "bf_music_volume", 0,
                                 100, 1, Percent, 100));
    rows.push_back(Slider(N_("Game audio"), N_("Effects volume"), TR("How loud the game's sound effects are: gunfire, explosions, vehicles and the rest. Applies at once."),
                                 "bf_effects_volume", 0, 100, 1, Percent, 100));
    rows.push_back(Slider(N_("Game audio"), N_("Voices volume"), TR("How loud the soldiers' voices and radio calls are. Applies at once."),
                                 "bf_voices_volume", 0, 100, 1, Percent, 100));
    // The weather's sounds (weather_audio.cpp; D512: the measured sound set, at Master x this volume, not Effects).
    rows.push_back(Slider(N_("Game audio"), N_("Weather volume"),
                          TR("How loud the rain, the wind and the thunder are in a match. Applies at once."),
                          "bf_weather_volume", 0, 100, 1, Percent, 100));
    rows.push_back(Toggle(N_("Menu"), N_("Menu music"),
                          TR("The game's main menu music in the launcher, made from your game files. Applies at once."),
                          "bf_menu_music"));
    rows.push_back(NotYet(Slider(N_("Menu"), N_("Menu music volume"), TR("How loud the menu's music is."), "bf_menu_music_volume", 0,
                                 100, 5, Percent, 100)));
    rows.push_back(Toggle(N_("Menu"), N_("Menu sounds"),
                          TR("The original menus' own sounds as you move and press in our menus and the pause, made "
                          "from your game files. Applies at once."),
                          "bf_menu_sounds"));
    rows.push_back(Slider(N_("Menu"), N_("Menu sound volume"), TR("How loud the menu sounds are (with the master volume). Applies at once."),
                          "bf_menu_sounds_volume", 0, 100, 5, Percent, 100));
    // The first start's narrator and the "Two ways to play" narration (game_menu_voiceover.inc; TekRantGaming's recorded
    // lines, 1 Dec 2026). Off (or a volume of 0): nothing plays and the music is not lowered. The on/off row is the
    // user's (12 Dec 2026), the same switch as the VOICE-OVER chip on the pages that speak.
    rows.push_back(Toggle(N_("Menu"), N_("Voice-over"),
                          TR("The narrator on the first start's pages. Off: none of it plays. Applies at once."),
                          "bf_voiceover"));
    rows.push_back(Slider(N_("Menu"), N_("Voice-over volume"),
                          TR("How loud the narrator is on the first start's pages (with the master volume). 0 turns it off. Applies at once."),
                          "bf_voiceover_volume", 0, 100, 5, Percent, 100));
    // The achievement popup and its chime (achievement_toast.h).
    rows.push_back(Toggle(N_("Achievements"), N_("Achievement popups"),
                          TR("A note at the top right when you unlock an achievement, with a short chime unless "
                          "Achievement sound is off."),
                          "bf_achievement_popups"));
    // (The user, 23 Nov 2026: "Add an option to toggle the Achievement sound".)
    rows.push_back(Toggle(N_("Achievements"), N_("Achievement sound"),
                          TR("The chime that plays with an achievement's popup. Off: the popup alone, silent. "
                          "Your own sounds\\achievement.wav in the game's user folder plays in place of the chime. "
                          "Applies at once."),
                          "bf_achievement_sound"));
    rows.push_back(Slider(N_("Achievements"), N_("Achievement sound volume"), TR("How loud the achievement chime is. 0 is silent."),
                          "bf_achievement_volume", 0, 100, 5, Percent, 80));
    // The rest of the game's own Sound page (its master, music and dialogue volumes are the rows above).
    rows.push_back(GameChoice(N_("Game sound"), N_("Sound system"),
                              TR("What you listen on, as the game's own setting: it mixes its sound for that."),
                              "GstAudio", {"SoundSystemSize"}, "1",
                              {{TR("TV"), "0"}, {TR("Hi-fi"), "1"}, {TR("Home cinema"), "2"}}));
    rows.push_back(GameChoice(N_("Game sound"), N_("Voiceover language"),
                              TR("The soldiers' voices: Localized in your game's language, Original as they were "
                              "recorded."),
                              "GstAudio", {"VOLanguage"}, "0", {{TR("Localized"), "0"}, {TR("Original"), "1"}}));
    // Voice chat in matches (comms.cpp): players near you hear you, both teams.
    rows.push_back(Choice(N_("Voice chat"), N_("Voice chat"),
                          TR("Talk to the players near you through your microphone: both teams hear a voice close by, "
                          "fading with distance. Push to talk sends while its key is held (Keyboard bindings), Open "
                          "mic whenever you speak."),
                          "bf_voice_mode", {{TR("Push to talk"), "push"}, {TR("Open mic"), "open"}, {TR("Off"), "off"}}));
    // To 500% (TekRantGaming, 13 Nov 2026: voices were too quiet at 200%). Every voice is also brought to the same
    // speaking level now (comms.cpp VoiceLevel), so 100% is already well above what a quiet microphone gave.
    rows.push_back(Slider(N_("Voice chat"), N_("Voice volume"),
                          TR("How loud other players' voices are. Every voice plays at the same level, whatever its "
                          "microphone; raise this to hear them over the battle."),
                          "bf_voice_volume", 0, 500, 10, Percent, 100));
    rows.push_back(Slider(N_("Voice chat"), N_("Microphone sensitivity"),
                          TR("Open mic: higher picks up quieter speech, and more of the room around you."),
                          "bf_voice_mic_sensitivity", 0, 100, 5, Percent, 50));
    SettingRow reset{N_("Reset"), N_("Reset page"), TR("Put these settings back to their defaults.")};
    reset.activate = [this] {
      SetCvar("bf_master_volume", "100");
      SetGameValue("GstAudio", {"SoundSystemSize"}, "1");
      SetGameValue("GstAudio", {"VOLanguage"}, "0");
      SetCvar("bf_voice_mode", "push");
      SetCvar("bf_voice_volume", "100");
      SetCvar("bf_voice_mic_sensitivity", "50");
      for (auto role : {audio_devices::Role::kGame, audio_devices::Role::kChatOut, audio_devices::Role::kChatIn})
        SetCvar(audio_devices::CvarOf(role), "");
    };
    rows.push_back(reset);
    return rows;
  }

  std::vector<SettingRow> ControlsRows() {
    std::vector<SettingRow> rows;
    rows.push_back(Toggle(N_("Input"), N_("Keyboard & mouse"),
                          TR("Controllers always work. With this on, a keyboard and mouse work too, at the same time: "
                          "the mouse turns the camera and stays in the game window while you play (our menu frees it). "
                          "The keys are under Keyboard bindings."),
                          "mnk_mode", TR("Off"), TR("On")));
    rows.push_back(Choice(N_("Input"), N_("Button prompts"),
                          TR("Which buttons our menus show in their hints. Automatic follows what you used last: the "
                          "Xbox 360's buttons for a controller, the keys for the keyboard and mouse."),
                          "bf_button_prompts",
                          {{TR("Automatic"), "auto"}, {"Xbox 360", "xbox360"}, {"Xbox Series", "xbox_series"},
                           {"PlayStation 3", "ps3"}, {"PlayStation 5", "ps5"}, {"Steam Deck", "steam_deck"},
                           {TR("Keyboard and mouse"), "keyboard"}}));
    rows.push_back(Toggle(N_("Input"), N_("Camera turning"),
                          TR("Every frame turns the camera on each frame you see, with the stick and the mouse, so "
                          "turning is as smooth as your frame rate. Original turns it 30 times a second, as on the "
                          "Xbox 360."),
                          "bf_look", TR("Original"), TR("Every frame")));
    const bool mnk = Truthy(Cvar("mnk_mode"));
    const std::string mnk_note = mnk ? TR("Turn on Mouse camera first") : TR("Turn on Keyboard & mouse first");
    {
      SettingRow r = Slider(N_("Keyboard & mouse"), N_("Mouse sensitivity"),
                            TR("How far the camera turns as you move the mouse. It turns the same however fast you "
                            "move it, as in other first person games."), "bf_mouse_sensitivity", 0.1f, 5.0f, 0.05f,
                            [](float v) {
                              char b[32];
                              std::snprintf(b, sizeof(b), "%.2f\xC3\x97", v);
                              return std::string(b);
                            });
      if (!mnk) r.disabled = true, r.note = mnk_note;
      rows.push_back(r);
      SettingRow zoom = Slider(N_("Keyboard & mouse"), N_("Aiming sensitivity"),
                               TR("How fast the mouse turns while you aim down sights or through a scope. At 100% a "
                               "mouse movement moves the view the same distance on screen as without zoom, for every "
                               "sight and scope."),
                               "bf_mouse_zoom_sensitivity", 25, 200, 5, Percent);
      if (!mnk) zoom.disabled = true, zoom.note = mnk_note;
      rows.push_back(zoom);
      SettingRow vert = Slider(N_("Keyboard & mouse"), N_("Vertical sensitivity"),
                               TR("How fast the mouse turns up and down against left and right, on foot, in vehicles "
                               "and in planes. 100% is the same speed both ways."),
                               "bf_mouse_vertical_scale", 50, 200, 5, Percent);
      if (!mnk) vert.disabled = true, vert.note = mnk_note;
      rows.push_back(vert);
      SettingRow native = Toggle(N_("Keyboard & mouse"), N_("Native keys"),
                                 TR("On: in a match your keys and mouse buttons go straight to the game's own actions "
                                 "(each action has its own keys, under Bindings), and the controller stays the "
                                 "controller's alone. Off: the keys press a pretend controller's buttons, as before."),
                                 "bf_mnk_native", TR("Off"), TR("On"));
      if (!mnk) native.disabled = true, native.note = mnk_note;
      rows.push_back(native);
      SettingRow veh = Slider(N_("Keyboard & mouse"), N_("Vehicle sensitivity"),
                              TR("How fast the mouse turns vehicles and their guns (planes have Plane mouse "
                              "sensitivity). The mouse's own: the controller's camera sensitivity does not change it."),
                              "bf_mouse_vehicle_sensitivity", 0.1f, 5.0f, 0.05f, [](float v) {
                                char b[32];
                                std::snprintf(b, sizeof(b), "%.2f×", v);
                                return std::string(b);
                              });
      if (!mnk) veh.disabled = true, veh.note = mnk_note;
      rows.push_back(veh);
#if defined(__APPLE__)
      SettingRow raw = Toggle(N_("Keyboard & mouse"), N_("Raw mouse input"),
                              TR("On: the camera follows the mouse's own movement, without macOS's pointer acceleration, "
                              "so a hand movement always turns it the same distance. Off: macOS's pointer speed and "
                              "acceleration apply."),
                              "bf_mouse_raw");
      if (!mnk) raw.disabled = true, raw.note = mnk_note;
      rows.push_back(raw);
#endif
      SettingRow aim = Toggle(N_("Keyboard & mouse"), N_("Aim"),
                              TR("Hold: keep the right mouse button held to aim. Toggle: click once to aim and again "
                              "to stop. The controller has its own choice."),
                              "bf_mouse_toggle_aim", TR("Hold"), TR("Toggle"));
      if (!mnk) aim.disabled = true, aim.note = mnk_note;
      rows.push_back(aim);
// (No Aim assist row here since 13 Nov 2026: the mouse never has it.)
      SettingRow cam = Toggle(N_("Keyboard & mouse"), N_("Mouse camera"),
                              TR("Turn the camera with the mouse. Off, it turns with the keys bound to the right stick."),
                              "mnk_mouse");
      if (!mnk) cam.disabled = true, cam.note = mnk_note;
      rows.push_back(cam);
      SettingRow inv = Toggle(N_("Keyboard & mouse"), N_("Invert camera"),
                              TR("Inverts the mouse's up and down on foot."), "bf_mouse_invert_y", TR("Normal"), TR("Inverted"));
      if (!mnk || !Truthy(Cvar("mnk_mouse"))) inv.disabled = true, inv.note = mnk_note;
      rows.push_back(inv);
      // Issue #3: vehicles' own, so the soldier and a tank can each be normal or inverted.
      SettingRow vinv = Toggle(N_("Keyboard & mouse"), N_("Invert vehicle"),
                               TR("Inverts the mouse's up and down for a tank's gun, mounted machine guns, AA guns and "
                               "looking around in a vehicle. Normal: up aims up, as on foot. Not planes: they have "
                               "their own (Invert flight, Invert Free-Look in planes)."),
                               "bf_mouse_invert_y_vehicle", TR("Normal"), TR("Inverted"));
      if (!mnk || !Truthy(Cvar("mnk_mouse"))) vinv.disabled = true, vinv.note = mnk_note;
      rows.push_back(vinv);
      SettingRow finv = Toggle(N_("Keyboard & mouse"), N_("Invert flight"),
                               TR("Inverts the mouse's up and down in planes. Normal: pulling the mouse back climbs, "
                               "as a flight stick. Inverted: pushing it forward climbs."),
                               "bf_mouse_invert_y_flight", TR("Normal"), TR("Inverted"));
      if (!mnk || !Truthy(Cvar("mnk_mouse"))) finv.disabled = true, finv.note = mnk_note;
      rows.push_back(finv);
      // 18 Nov 2026 (the user: "For planes, we want to be able to rebind the mouse's axes too, so players who prefer to
      // control the planes Pitch, Roll and Yaw with either mouse or keyboard inputs can freely remap those"):
      // plane_mouse.cpp. The keys for what the mouse leaves are in Bindings, the Air vehicles tab.
      const std::vector<std::pair<std::string, std::string>> flies = {
          {TR("Roll"), "roll"}, {TR("Pitch"), "pitch"}, {TR("Yaw (rudder)"), "yaw"}, {TR("Nothing"), "none"}};
      SettingRow fx = Choice(N_("Keyboard & mouse"), N_("Mouse left and right in planes"),
                             TR("What moving the mouse left and right flies in a plane. Roll as it starts. What the "
                             "mouse does not fly stays on the keys (Bindings, Air vehicles), and an axis both fly "
                             "takes the stronger."),
                             "bf_plane_mouse_x", flies);
      SettingRow fy = Choice(N_("Keyboard & mouse"), N_("Mouse forward and back in planes"),
                             TR("What moving the mouse forward and back flies in a plane. Pitch as it starts (Invert "
                             "flight says which way). What the mouse does not fly stays on the keys (Bindings, Air "
                             "vehicles)."),
                             "bf_plane_mouse_y", flies);
      SettingRow fxi = Toggle(N_("Keyboard & mouse"), N_("Invert flight left and right"),
                              TR("Inverts the mouse's left and right in planes, for whatever it flies."),
                              "bf_mouse_invert_x_flight", TR("Normal"), TR("Inverted"));
      // 23 Nov 2026 (Plane flight): the planes' own mouse sensitivity (plane_mouse.cpp), a setting with no row before.
      SettingRow fs = Slider(N_("Keyboard & mouse"), N_("Plane mouse sensitivity"),
                             TR("How far a plane's controls go as you move the mouse: at 1, about 50 counts is the "
                             "stick all the way. The mouse's stick springs back to the centre when the mouse stops."),
                             "bf_plane_mouse_sensitivity", 0.1f, 5.0f, 0.05f, [](float v) {
                               char b[32];
                               std::snprintf(b, sizeof(b), "%.2f\xC3\x97", v);
                               return std::string(b);
                             }, 1.0f);
      // Free-Look's own up and down in a plane (plane_mouse.cpp), never Invert vehicle's (TekRantGaming, 23 Nov 2026).
      SettingRow fli = Toggle(N_("Keyboard & mouse"), N_("Invert Free-Look in planes"),
                              TR("Inverts the mouse's up and down while Free-Look is held in a plane (the mouse turns "
                              "the view). Normal: up looks up. Planes only: Invert vehicle never changes it."),
                              "bf_mouse_invert_y_air_look", TR("Normal"), TR("Inverted"));
      for (SettingRow* r : {&fx, &fy, &fxi, &fli, &fs}) {
        if (!mnk || !Truthy(Cvar("mnk_mouse"))) r->disabled = true, r->note = mnk_note;
        rows.push_back(*r);
      }
      // The flight rows (game_menu_controls.inc FlightRows) are in the bindings' Air vehicles tab since 24 Nov 2026.
    }
    // Ours: the Reborn controller input (look.cpp, input_settings.cpp).
    const bool reborn = Truthy(Cvar("bf_controller_reborn"));
    rows.push_back(Toggle(N_("Controller"), N_("Controller input"),
                          TR("Reborn reads the right stick for every frame, with dead zones, a response and speeds "
                          "made for today's controllers. Classic is the stick as on the Xbox 360. On foot, and the "
                          "stick's dead zone in vehicles too."),
                          "bf_controller_reborn", TR("Classic"), TR("Reborn")));
    rows.push_back(Slider(N_("Controller"), N_("Camera sensitivity"),
                          TR("How fast the right stick turns the camera and moves your aim."), "bf_camera_sensitivity", 25,
                          300, 5, Percent));
    {
      SettingRow r = Slider(N_("Controller"), N_("Vertical sensitivity"),
                          TR("How fast the right stick turns up and down against left and right. 100% is a little "
                          "calmer than left and right, as most games have it."),
                          "bf_camera_vertical_scale", 50, 200, 5, Percent);
      if (!reborn) r.disabled = true, r.note = TR("Only works when Controller input is set to Reborn.");
      rows.push_back(r);
    }
    rows.push_back(Slider(N_("Controller"), N_("Vehicle camera sensitivity"),
                          TR("How fast the right stick turns the camera and the guns in a vehicle's or a boat's seats, "
                          "apart from the sensitivity on foot. Planes keep the game's own. Applies at once."),
                          "bf_vehicle_camera_sensitivity", 25, 300, 5, Percent, 100));
    {
      SettingRow r = Choice(N_("Controller"), N_("Stick response"),
                          TR("How the turn grows as you push the right stick. Linear: half a push is half the speed. "
                          "Standard: calm near the centre and fast at the edge. Precise: calmer still for fine "
                          "aiming."),
                          "bf_stick_curve", {{TR("Linear"), "0"}, {TR("Standard"), "1"}, {TR("Precise"), "2"}});
      if (!reborn) r.disabled = true, r.note = TR("Only works when Controller input is set to Reborn.");
      rows.push_back(r);
    }
    {
      SettingRow r = Slider(N_("Controller"), N_("Turn boost"),
                          TR("How much faster you turn round while the right stick is held all the way to the side. "
                          "It rests while you aim. 0% is off."),
                          "bf_turn_boost", 0, 100, 5, Percent);
      if (!reborn) r.disabled = true, r.note = TR("Only works when Controller input is set to Reborn.");
      rows.push_back(r);
    }
    {
      SettingRow r = Toggle(N_("Controller"), N_("Camera response"),
                          TR("Modern turns the camera the same way in every direction, so circles and diagonals feel "
                          "even. Original passes the stick to the game as the Xbox 360 did."),
                          "bf_camera_modern", TR("Original"), TR("Modern"));
      if (reborn) r.disabled = true, r.note = TR("Only works when Controller input is set to Classic.");
      rows.push_back(r);
    }
    // The Classic one comes on top of the game's own 15%, the Reborn one is the whole of it. The left stick keeps the first.
    rows.push_back(Slider(N_("Controller"), N_("Stick deadzone"),
                          TR("Ignores small stick movements. Raise it if the camera or cursor drifts."),
                          reborn ? "bf_stick_inner" : "bf_deadzone", 0, 40, 1, Percent));
    {
      SettingRow r = Slider(N_("Controller"), N_("Outer deadzone"),
                          TR("How far from its edge the right stick already counts as pushed all the way. Raise it if "
                          "a full push does not reach full speed."),
                          "bf_stick_outer", 0, 30, 1, Percent);
      if (!reborn) r.disabled = true, r.note = TR("Only works when Controller input is set to Reborn.");
      rows.push_back(r);
    }
    rows.push_back(Toggle(N_("Controller"), N_("Camera horizontal"),
                          TR("Which way the camera turns when you push the right stick left or right."), "bf_invert_rs_x",
                          TR("Normal"), TR("Inverted")));
    // One invert for each of on foot, vehicles and planes (13 Nov: several "Invert look" rows in different sections).
    // They are the game's own FlipY settings; the older stick-level Camera vertical is folded into them once, at the
    // start (MigrateInvert041), so it is off here.
    rows.push_back(GameChoice(N_("Controller"), N_("Invert camera"),
                              TR("Inverts the right stick's up and down on foot, and in gunner and passenger seats."),
                              "GstInput", {"Scheme1FlipY"}, "0", {{TR("Normal"), "0"}, {TR("Inverted"), "1"}}));
    rows.push_back(GameChoice(N_("Controller"), N_("Invert vehicle"),
                              TR("Inverts the right stick's up and down when you drive a tank, a jeep or a boat."),
                              "GstInput", {"Scheme2FlipY", "Scheme4FlipY"}, "0",
                              {{TR("Normal"), "0"}, {TR("Inverted"), "1"}}));
    rows.push_back(GameChoice(N_("Controller"), N_("Invert flight"),
                              TR("Which way a plane pitches. Normal: pushing the stick up climbs. Inverted: pushing it "
                              "up dives, as in a real plane."),
                              "GstInput", {"Scheme3FlipY"}, "1", {{TR("Normal"), "1"}, {TR("Inverted"), "0"}}));
    {
      SettingRow ls{N_("Controller"), N_("Left stick"), TR("Invert the left stick's axes."), {TR("Normal"), TR("Invert X"), TR("Invert Y"), TR("Both")}};
      const bool x = Truthy(Cvar("bf_invert_ls_x")), y = Truthy(Cvar("bf_invert_ls_y"));
      ls.index = x && y ? 3 : x ? 1 : y ? 2 : 0;
      ls.choose = [this](int i) {
        SetCvar("bf_invert_ls_x", i == 1 || i == 3 ? "true" : "false");
        SetCvar("bf_invert_ls_y", i == 2 || i == 3 ? "true" : "false");
      };
      rows.push_back(ls);
    }
    rows.push_back(Slider(N_("Controller"), N_("Aiming sensitivity"),
                          TR("How fast the right stick turns while you aim down sights, apart from the camera's own "
                          "speed."),
                          "bf_camera_zoom_sensitivity", 25, 500, 5, Percent));
    rows.push_back(Slider(N_("Controller"), N_("Scope sensitivity"),
                          TR("The same through a scope."),
                          "bf_camera_scope_sensitivity", 25, 500, 5, Percent));
    rows.push_back(Toggle(N_("Controller"), N_("Aim"),
                          TR("Hold: keep the left trigger held to aim, as on the console. Toggle: press it once to aim "
                          "and again to stop. Opening the menu stops aiming."),
                          "bf_toggle_aim", TR("Hold"), TR("Toggle")));
    // Aim assist (GitHub issue 4): the game's own, one setting for each device (look.cpp, sub_822B0F40).
    rows.push_back(Toggle(N_("Controller"), N_("Aim assist"),
                          TR("The game's own help with aiming at enemies while you aim with a controller. Off, the aim "
                          "moves only as you move it."),
                          "bf_aim_assist"));
    rows.push_back(Slider(N_("Controller"), N_("Aim assist strength"),
                          TR("How strongly the aim assist pulls your aim. 100% is the console's."), "bf_aim_assist_strength",
                          0, 100, 5, Percent));
    rows.push_back(Choice(N_("Controller"), N_("Gyro aiming"),
                          TR("Turning the controller itself turns your view, on foot. For controllers with a motion "
                          "sensor, like a DualSense, a Switch Pro Controller or a handheld PC. An Xbox controller "
                          "has none."),
                          "bf_gyro", {{TR("Off"), "0"}, {TR("While aiming"), "1"}, {TR("Always on"), "2"}}));
    {
      SettingRow r = Slider(N_("Controller"), N_("Gyro sensitivity"),
                          TR("How far your view turns for a turn of the controller. At 100% it turns by the same "
                          "angle."),
                          "bf_gyro_sensitivity", 50, 600, 10, Percent);
      if (Cvar("bf_gyro") == "0" || !reborn) r.disabled = true;
      if (!reborn) r.note = TR("Only works when Controller input is set to Reborn.");
      rows.push_back(r);
    }
    rows.push_back(Toggle(N_("Controller"), N_("Vibration"), TR("Controller rumble."), "bf_vibration"));
    {
      SettingRow strength = Slider(N_("Controller"), N_("Vibration strength"),
                                   TR("How strong the rumble is. Above 100% it is stronger than on the Xbox 360, up to "
                                   "the controller's full strength."),
                                   "bf_vibration_strength", 10, 200, 5, Percent);
      if (!Truthy(Cvar("bf_vibration"))) strength.disabled = true, strength.note = TR("Turn on Vibration first");
      rows.push_back(strength);
    }
    {  // ours (the decomp's pads_sdl.cpp)
      SettingRow r = Toggle(N_("Controller"), N_("Vibration in the trigger"),
                          TR("A shot is felt in the right trigger too. For controllers with motors in their triggers, as "
                          "an Xbox One or Xbox Series controller has them."),
                          "bf_trigger_rumble");
      if (!Truthy(Cvar("bf_vibration"))) r.disabled = true;
      rows.push_back(r);
    }
    rows.push_back(Toggle(N_("Controller"), N_("DualSense effects"),
                          TR("The triggers of a PlayStation 5 controller resist like a gun's, and its light turns red with "
                          "a strong rumble. Not tried on a real one yet."),
                          "bf_dualsense"));
    // The game's own Controls page, row for row, with its names and choices.
    rows.push_back(GameChoice(N_("Game controls"), N_("Soldier controls"),
                              TR("The game's own button layouts for playing on foot, from its Controls page."),
                              "GstInput", {"Scheme1InputType"}, "0",
                              {{TR("Normal"), "0"}, {TR("Southpaw"), "1"}, {TR("Lefty"), "2"}, {TR("Lefty southpaw"), "3"}}));
    rows.push_back(GameChoice(N_("Game controls"), N_("Land and boat controls"),
                              TR("The game's own button layouts for driving tanks, jeeps and boats."), "GstInput",
                              {"Scheme2InputType"}, "0",
                              {{TR("Normal"), "0"}, {TR("Stickdrive"), "1"}, {TR("Southpaw"), "2"}, {TR("Southpaw stickdrive"), "3"}}));
    rows.push_back(GameChoice(N_("Game controls"), N_("Plane controls"), TR("The game's own button layouts for flying planes."),
                              "GstInput", {"Scheme3InputType"}, "0",
                              {{TR("Normal"), "0"}, {TR("Southpaw"), "1"}, {TR("Lefty"), "2"}, {TR("Lefty southpaw"), "3"}}));
    rows.push_back(GameSlider(N_("Game controls"), N_("Game sensitivity"),
                              TR("The game's own controller sensitivity, 50% as it starts. Camera sensitivity above "
                              "works on top of it."),
                              "GstInput", "Scheme1Sensitivity", 0.5f));
    rows.push_back(GameChoice(N_("Game controls"), N_("Game vibration"),
                              TR("The game's own vibration strength. Vibration and Vibration strength above work on "
                              "top of it."),
                              "GstInput", {"Vibration"}, "2",
                              {{TR("Off"), "0"}, {TR("Weak"), "1"}, {TR("Fairly strong"), "2"}, {TR("Strong"), "3"}}));
    SettingRow remap{N_("Mapping"), N_("Button remapping"), TR("Choose what each controller button does in the game.")};
    remap.value = ">";
    remap.activate = [this] { sub_ = kSubRemap, row_ = 0; };
    if (!controls_buttons_) rows.push_back(remap);
    SettingRow keys{N_("Mapping"), N_("Keyboard bindings"),
                    TR("The keys and mouse buttons for each of the game's actions, when Keyboard & mouse is on.")};
    keys.value = ">";
    keys.activate = [this] { sub_ = kSubKeys, row_ = 0; };
    if (!controls_buttons_) rows.push_back(keys);
    return rows;
  }

  // Controls > Button remapping: what each controller button presses in the game.
  std::vector<SettingRow> RemapRows() {
    static const std::pair<const char*, const char*> kButtonsShown[] = {
        {"a", "A"},           {"b", "B"},           {"x", "X"},           {"y", "Y"},
        {"lb", N_("Left bumper")}, {"rb", N_("Right bumper")}, {"lt", N_("Left trigger")}, {"rt", N_("Right trigger")},
        {"ls", N_("Left stick press")}, {"rs", N_("Right stick press")}, {"back", "Back"}, {"start", "Start"},
        {"up", N_("D-pad up")},   {"down", N_("D-pad down")}, {"left", N_("D-pad left")}, {"right", N_("D-pad right")}};
    std::vector<std::pair<std::string, std::string>> targets;
    for (const auto& [id, label] : kButtonsShown) targets.push_back({TR(label), id});
    targets.push_back({TR("Nothing"), "none"});
    std::vector<SettingRow> rows;
    rows.push_back(BindSetRow(N_("Button remapping"), true));  // 18 Nov 2026: each vehicle kind's own (vehicle_binds.h)
    const int set = BindSet();
    for (const auto& [id, label] : kButtonsShown)
      rows.push_back(Choice(N_("Button remapping"), label, TRF("What {} does in the game.", TR(label)),
                            bf1943::RemapCvar(set, id), targets));
    SettingRow reset{N_("Reset"), N_("Reset remapping"), TR("Every button of this tab back to its own action.")};
    reset.activate = [this, set] {
      for (const auto& [id, label] : kButtonsShown) SetCvar(bf1943::RemapCvar(set, id), id);
    };
    rows.push_back(reset);
    PadStickRows(rows, N_("Sticks"));
    return rows;
  }

  // Controls > Keyboard bindings: the SDK's keybind_* settings, each the controller button BF reads, named by what BF
  // does with it (BF's own Help & Options > Controls for the soldier, vehicles and planes, runs help3 and helpveh1; in a
  // vehicle the walk keys are the throttle and the brake and the zoom key the second weapon, input_settings.cpp).
  // Select a row, then press the key or mouse button for it.
  std::vector<SettingRow> KeyRows() {
    static const auto& kBinds = kBindActions;  // the actions and buttons: game_menu_controls.inc (16 Nov 2026)
    // 13 Nov 2026 ("Mouse and Keyboard keybinds should be available for remapping any key (except mouse look) with a
    // primary and second key for both a keyboard column and a mouse column. Click on a bind and holding Escape
    // should clear that bind slot"): a binding is the SDK's list of keys, any of which presses it; here its first two
    // keyboard keys and its first two mouse buttons, each a slot of its own. The wheel's notches are mouse buttons
    // for the bindings that are a button (look.cpp WheelNotch); the first visit puts the wheel where it was, on Toggle
    // Weapon.
    if (NativeKeys()) {  // native keyboard and mouse: the action map's rows (game_menu_controls.inc)
      std::vector<SettingRow> rows;
      NativeBindRows(rows, N_("Bindings"), true);
      return rows;
    }
    EnsureWheelBindable();
    // 0.4.2 ("combine the Keybinds and Remap Gamepad tabs into a single tab called Remap, and add a single column
    // for controller inputs to the left of the Keyboard columns"): the first slot is the controller's button for the
    // action, from the bf_remap_* settings (which say what each button presses) read the other way round. A click or
    // A on it takes the next button; the button it takes swaps actions with the one it had, so every action keeps
    // one button. The sticks' own actions have none to change.
    static const auto& kPadOf = kPadOfBind;
    static const auto& kPadNames = kPadButtonNames;
    auto pad_action = [](const std::string& cvar) -> std::string {
      for (const auto& [bind, id] : kPadOf)
        if (cvar == bind) return id;
      return "";
    };
    auto pad_button = [this](const std::string& action) -> int { return PadButtonOf(action); };  // or -1
    auto pad_next = [this, pad_button](const std::string& action) {
      const int n = int(std::size(kPadNames)), had = pad_button(action);
      SwapPadButton(action, (had + 1) % n);
    };
    std::vector<SettingRow> rows;
    // 18 Nov 2026: whose keys and buttons (the infantry's or a vehicle kind's, game_menu_controls.inc BindSetRow).
    rows.push_back(BindSetRow(N_("Bindings")));
    const int set = std::clamp(bind_set_, 0, int(bf1943::kBindSetCount) - 1);
    int index = 1;
    bool flight_shown = false;
    for (const auto& [infantry, label] : kBinds) {
      if (!bf1943::BindInSet(set, infantry)) continue;
      // The Air vehicles tab: the flight rows in place of its pitch, yaw and roll (their first box the mouse's
      // movement in place of the controller's stick; game_menu_controls.inc FlightInBindings).
      if (FlightInBindings(set, infantry, rows, N_("Bindings"), flight_shown)) {
        index = int(rows.size());
        continue;
      }
      const std::string cvar = bf1943::BindCvar(set, infantry);
      SettingRow r{N_("Bindings"), bf1943::BindLabel(set, infantry, label),
                   TR("The controller's button, two keys and two mouse buttons for each action: any of them does it. "
                   "Controller: click the slot (or A on it) for the next button; the two actions swap buttons. "
                   "Keyboard and mouse: click a slot (or A on it), then press the key or the mouse button; the mouse "
                   "columns also take the side buttons and, for the button actions, a wheel notch. Esc keeps what "
                   "it has; hold Esc to clear the slot.")};
      const std::string name = cvar;
      const bool chosen = index++ == row_;
      const std::array<std::string, 4> slots = BindSlots(Cvar(cvar));
      const std::string action = pad_action(infantry);
      const bool stick = name.find("stick_") != std::string::npos && action.empty();
      const int button = action.empty() ? -1 : pad_button(action);
      r.slots.push_back(stick ? (name.find("lstick") != std::string::npos ? TR("L stick") : TR("R stick"))
                              : button >= 0 ? kPadNames[button].second : "");
      r.slots.insert(r.slots.end(), slots.begin(), slots.end());
      r.slot_cursor = chosen ? std::clamp(slot_cursor_, 0, 4) : -1;
      r.slot_capture = capture_ == cvar ? capture_slot_ + 1 : -1;
      r.slot_click = [this, name, action, pad_next](int slot) {
        slot_cursor_ = std::clamp(slot, 0, 4);
        if (slot == 0) {
          if (!action.empty()) pad_next(action);
          return;
        }
        capture_ = name, capture_slot_ = slot_cursor_ - 1;
      };
      r.activate = [this, name, action, pad_next] {
        if (slot_cursor_ <= 0) {
          if (!action.empty()) pad_next(action);
          return;
        }
        capture_ = name, capture_slot_ = std::clamp(slot_cursor_, 1, 4) - 1;
      };
      r.nudge = [this](int by) { slot_cursor_ = std::clamp(slot_cursor_ + by, 0, 4); };
      // The older panel (the pause menu's) shows the slots as text, the chosen one in brackets.
      for (int s = 0; s < 5; ++s) {
        std::string shown = r.slot_capture == s ? TR("PRESS") : r.slots[size_t(s)].empty() ? "-" : r.slots[size_t(s)];
        if (chosen && r.slot_cursor == s) shown = "[" + shown + "]";
        r.value += (s == 0 ? "" : s == 1 || s == 3 ? "   |   " : "  ") + shown;
      }
      rows.push_back(r);
    }
    SettingRow reset{N_("Reset"), ResetBindsName(),
                     TR("Every key, mouse button and controller button of this tab back to its default (the other "
                     "tabs keep theirs).")};
    reset.activate = [this, set] {
      for (const auto& [infantry, label] : kBinds) {
        if (!bf1943::BindInSet(set, infantry)) continue;
        const std::string cvar = bf1943::BindCvar(set, infantry);
        if (const auto def = rex::cvar::bridge::DefaultOf(cvar)) SetCvar(cvar, *def);  // SDK names too (v0.11)
      }
      ResetPadButtons(set);
    };
    rows.push_back(reset);
    if (set == bf1943::kBindAir) FlightResetRow(rows, N_("Reset"));
    return rows;
  }

  // Settings > Diagnostics (diagnostics.h): what the log holds for issue reports. Each area is on by default and
  // applies at the next start (the log's anonymizer and size are set before it opens).
  std::vector<SettingRow> DiagnosticsRows() {
    std::vector<SettingRow> rows;
    auto key_choice = [this](const std::string& section, const std::string& name, const std::string& help,
                             const std::string& key, const std::string& def,
                             const std::vector<std::pair<std::string, std::string>>& options) {
      SettingRow r{section, name, help};
      const std::string cur = settings_.Get(key, def);
      std::vector<std::string> values;
      for (size_t i = 0; i < options.size(); ++i) {
        r.options.push_back(options[i].first);
        values.push_back(options[i].second);
        if (options[i].second == cur) r.index = int(i);
      }
      const bool live = key != diagnostics::kLogSizeKey;
      r.choose = [this, key, values, live](int i) {
        settings_.values[key] = values[size_t(i)];
        settings_.Save();
        if (live) diagnostics::ApplyNow();  // at once, no restart
      };
      if (!live) r.start_key = key;
      return r;
    };
    using diagnostics::Area;
    const std::string kCost =  // (not static: in the language now)
        std::string(" ") + TR("Makes the log larger and costs a little speed; off for the best frame rate. Applies at once.");
    // Each area on or off; how much the ones on say: Logging verbosity below (27 Nov 2026: "a setting that lets users
    // select their logging verbosity, make normal the lowest option").
    const std::vector<std::pair<std::string, std::string>> on_off = {{TR("Off"), "0"}, {TR("On"), "1"}};
    rows.push_back(key_choice(N_("Logs for reports"), N_("Audio logging"),
                              TR("Sound problems in the log: the output running dry (crackles, gaps), voices cut short "
                              "or starved of data, the game's mixer late. A line every 5 seconds when one happened, "
                              "and one a minute either way.") + kCost,
                              diagnostics::Key(Area::kAudio), "1", on_off));
    rows.push_back(key_choice(N_("Logs for reports"), N_("Rendering logging"),
                              TR("Frame rate and stutter in the log: frame times every 5 seconds, each frame over 50 "
                              "ms and what it waited for, and your graphics settings at the start.") + kCost,
                              diagnostics::Key(Area::kRender), "1", on_off));
    rows.push_back(key_choice(N_("Logs for reports"), N_("Network logging"),
                              TR("Connection problems in the log: in a match, the packets from the server every 10 "
                              "seconds, the gaps between them (lag, rubber banding) and your ping; online requests "
                              "that fail or are slow (the server list, joining, updates).") + kCost,
                              diagnostics::Key(Area::kNetwork), "1", on_off));
    rows.push_back(key_choice(N_("Logs for reports"), N_("Input logging"),
                              TR("Your controls' settings and bindings in the log at the start, beside the controllers "
                              "connected and removed.") + kCost,
                              diagnostics::Key(Area::kInput), "1", on_off));
    rows.push_back(key_choice(N_("Logs for reports"), N_("System logging"),
                              TR("Your PC and the game's health in the log: the system at the start; every minute the "
                              "memory in use (the game's and the PC's), the CPU, the game's file reads, power and the "
                              "CPU's clock; as they happen, a change to battery, the CPU slowed by heat or power "
                              "saving, memory running out, the window losing focus.") + kCost,
                              diagnostics::Key(Area::kSystem), "1", on_off));
    rows.push_back(key_choice(N_("Logs for reports"), N_("Black box"),
                              TR("The last 30 seconds of every frame kept in memory and written to the log when "
                              "something goes wrong: a frame over 100 ms while playing, a hang, a crash, or your mark "
                              "key (F10). Applies at once."),
                              diagnostics::Key(Area::kBlackBox), "1", on_off));
    rows.push_back(key_choice(N_("Logs for reports"), N_("Logging verbosity"),
                              TR("How much the logging that is on writes. Normal: each problem as it happens, "
                              "summaries of every scene and minute, the black box's slow frames and their causes. "
                              "Detailed: more of each kind of line, and every part of a slow frame's time (the "
                              "renderer's work by kind, our own work, the game's code by function, the audio threads). "
                              "Verbose: everything, the 2 seconds around a black box trigger frame by frame (a much "
                              "larger log, and a little more speed). Applies at once."),
                              diagnostics::kVerbosityKey, "normal",
                              {{TR("Normal"), "normal"}, {TR("Detailed"), "detailed"}, {TR("Verbose"), "verbose"}}));
    rows.push_back(key_choice(N_("Log file"), N_("Log file size"),
                              TR("How large a run's log may grow before an older part is set aside. Automatic: 25 MB "
                              "while any logging above is on, else 5 MB. Applies at the next start."),
                              diagnostics::kLogSizeKey, "auto",
                              {{TR("Automatic"), "auto"}, {TR("Small (5 MB)"), "small"}, {TR("Large (200 MB)"), "large"}}));
    SettingRow privacy{N_("Log file"), N_("Privacy"),
                       TR("Your log is anonymized as it is written: your soldier name, other players' names, your PC "
                       "and user names, addresses, keys and codes are replaced, and chat text is left out. Report an "
                       "issue sends it only when you choose to.")};
    privacy.value = diagnostics::Anonymized() ? TR("Anonymized") : "Not anonymized (BF_DEV_LOG_RAW, a dev build)";
    rows.push_back(privacy);
    // The logs folder (run_logs.h, 2 Dec 2026): each run's log by its start time, the last runs kept.
    SettingRow folder{N_("Log file"), N_("Open the log folder"),
                      run_logs::On() ? TRF("Opens the logs folder: your last {} runs' logs, each named by the date and time "
                                           "it started, this run's selected. Attach the ones with the problem to a report "
                                           "yourself.",
                                           std::clamp(int(REXCVAR_GET(bf_log_runs)), 1, 100))
                                     : std::string(TR("Shows bf1943.log in its folder, to attach it to a report yourself.")) };
    folder.activate = [this] {
      std::filesystem::path log = run_logs::On() ? run_logs::ThisRun() : std::filesystem::path(rex::cvar::GetFlagByName("log_file"));
      if (log.empty()) log = settings_.path.parent_path() / "bf1943.log";
      REXLOG_INFO("BF settings: the log's folder opened");
      if (const char* v = std::getenv("BF_DEV_NO_OPEN"); v && *v == '1') return;  // tests: logged only
#if defined(_WIN32)
      ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + log.wstring() + L"\"").c_str(), nullptr,
                    SW_SHOWNORMAL);
#else
      OpenUrl(log.parent_path().string());
#endif
    };
    rows.push_back(folder);
    // Sharing, from Gameplay (the settings cleanup, 16 Dec 2026): what leaves this PC, beside what the log holds.
    rows.push_back(Toggle(N_("Sharing"), N_("Share graphics data"),
                          TR("Uploads graphics pipeline state, shader hashes, a random install ID, the game version, "
                          "the renderer API and levels played. Requires a configured upload endpoint."),
                          "bf_share_pipelines"));
    rows.push_back(GameChoice(N_("Sharing"), N_("Telemetry"),
                              TR("The game's own play reports, from its Sound / Image page. They went to EA's servers, "
                              "which are gone, so this changes nothing you can see."),
                              "GstGameplay", {"Telemetry"}, "1", {{TR("Off"), "0"}, {TR("On"), "1"}}));
    SettingRow reset{N_("Reset"), N_("Reset page"), TR("Every logging area back on, the log's size Automatic.")};
    reset.activate = [this] {
      for (int a = 0; a < int(Area::kCount); ++a) settings_.values[diagnostics::Key(Area(a))] = "1";
      settings_.values[diagnostics::kLogSizeKey] = "auto";
      settings_.Save();
    };
    rows.push_back(reset);
    return rows;
  }

  // Gameplay (the settings cleanup, 16 Dec 2026, docs/SETTINGS-LAYOUT.md): who you are, how wide you see, the HUD.
  std::vector<SettingRow> GameplayRows() {
    std::vector<SettingRow> rows;
    SettingRow name{N_("Player"), N_("Name"), name_saved_.empty() ? TR("The name other players see in the game.")
                                                          : TR("Saved: other players see it from your next start.")};
    name.value = settings_.Get("player_name", "");
    name.activate = [this] { BeginName(nullptr); };
    rows.push_back(name);
    // The game's language (GitHub issue 2: "the game supports other localizations and not only English"): the
    // console's language setting as the runtime gives it (user_language, read by the game through
    // ExGetXConfigSetting's XCONFIG_USER_LANGUAGE at its start), the six the game has text for (build_overlay-00.fbrb
    // language_<name>_normal.bin). Run lang1: French, "APPUYER SUR B POUR ENTRER" on the HUD.
    // Since 1 Dec 2026 our menus follow it too (lang.h; TekRantGaming: "an option to change the language later in
    // Settings"): they switch at once, the game's own text at its next start. Each language by its own name.
    {
      std::vector<std::pair<std::string, std::string>> options;
      for (int i = 0; i < lang::kCount; ++i)
        options.emplace_back(lang::OwnName(lang::Lang(i)), std::to_string(lang::GameValue(lang::Lang(i))));
      SettingRow language = Choice(N_("Player"), N_("Language"),
                                   TR("The language of these menus and of the game's own text (its menus, HUD and "
                                   "loading screens). These menus change at once; the game's own text at the next "
                                   "start."),
                                   "user_language", options);
      auto choose = language.choose;
      language.choose = [this, choose](int i) {
        choose(i);
        settings_.values["language_chosen"] = "1";
        settings_.Save();
      };
      rows.push_back(language);
    }
    // Discord Rich Presence (discord_presence.cpp; TekRantGaming, 15 Nov 2026), on by default.
    rows.push_back(Toggle(N_("Player"), N_("Discord status"),
                          TR("Your Discord profile shows what you are doing: the menus, or the map, your team, the "
                          "server's name and how many play, with the time in the match. Never an address or another "
                          "player's name. Needs the Discord app running on this PC. Applies at once."),
                          "bf_discord_status"));
    rows.push_back(Toggle(N_("Player"), N_("Text chat"),
                          TR("Messages top left in a match: T to everyone, Y to your team, U to your squad (Keyboard "
                          "bindings). Off hides them and the chat box."),
                          "bf_text_chat"));
    // Field of view (the settings cleanup, 16 Dec 2026): the camera's and, from Enhancements, the gun's and vehicles'.
    // Field of view (fov.cpp): horizontal at 16:9; the game's own is 86. Aiming down sights still narrows it.
    rows.push_back(Slider(N_("Field of view"), N_("Field of view"),
                          TR("How wide the camera sees, across the screen at 16:9. The game's own is 86\xC2\xB0. "
                          "Aiming down sights still zooms in. Applies at once."),
                          "bf_fov", 86, 120, 1,
                          [](float v) { return std::to_string(int(std::lround(v))) + "\xC2\xB0"; }, 86));
    // The first person weapon's and the vehicles' own (the user, 18 Nov 2026): off, the gun and the vehicles' views
    // follow the Field of view (above); on, Weapon FOV, ADS FOV and Vehicle FOV set them (fov.cpp). All the
    // field of view sliders go from 86 to 120 (the user: "change the range from 86-120 for all"). Vehicle FOV was
    // Gameplay > Camera's own slider (TekRantGaming, 12 Nov 2026), independent of the custom switch.
    {
      const bool custom = Truthy(Cvar("bf_weapon_fov_custom"));
      SettingRow on = Toggle(N_("Field of view"), N_("Custom FOV"),
                             TR("Off: the gun and hands, and the vehicles' views, follow your Field of view "
                             "above. On: Weapon FOV, ADS FOV and Vehicle FOV below set them. Applies at once."),
                             "bf_weapon_fov_custom");
      // Switched on: a slider still where it starts (86, or the vehicles' 0, the game's own) starts at the Field of view.
      on.choose = [this](int i) {
        if (i == 1) {
          const double fov = std::atof(Cvar("bf_fov").c_str());
          char b[32];
          std::snprintf(b, sizeof(b), "%g", std::clamp(std::round(fov > 0.0 ? fov : 86.0), 86.0, 120.0));
          for (const char* c : {"bf_weapon_fov", "bf_ads_fov", "bf_fov_vehicle", "bf_fov_vehicle_fp"}) {
            const double v = std::atof(Cvar(c).c_str());
            if (v <= 0.0 || v == 86.0) SetCvar(c, b);
          }
        }
        SetCvar("bf_weapon_fov_custom", i == 1 ? "true" : "false");
      };
      rows.push_back(on);
      const auto degrees = [](float v) { return std::to_string(int(std::lround(v))) + "\xC2\xB0"; };
      SettingRow hip = Slider(N_("Field of view"), N_("Weapon FOV"),
                              TR("How the gun and hands are drawn from the hip: as seen by a camera this wide. "
                              "86\xC2\xB0 is the game's own look; wider draws them smaller and further from the eye. "
                              "Your Field of view is not changed. Applies at once."),
                              "bf_weapon_fov", 86, 120, 1, degrees, 86);
      SettingRow ads = Slider(N_("Field of view"), N_("ADS FOV"),
                              TR("How the gun is drawn while you aim down its sights, on the same scale as Weapon FOV. "
                              "86\xC2\xB0 is the game's own look. Scopes are not changed. Applies at once."),
                              "bf_ads_fov", 86, 120, 1, degrees, 86);
      // (The user, 24 Nov 2026: "We should separate 1st-person and 3rd-person Vehicle FOV into two sliders".) Not set yet,
      // the first person one starts where the one slider was (0 follows it, but would show the game's own 86).
      if (std::atof(Cvar("bf_fov_vehicle_fp").c_str()) <= 0.0 && std::atof(Cvar("bf_fov_vehicle").c_str()) > 0.0)
        SetCvar("bf_fov_vehicle_fp", Cvar("bf_fov_vehicle"));
      SettingRow veh_fp = Slider(N_("Field of view"), N_("Vehicle FOV (1st person)"),
                                 TR("The camera's width in a vehicle's first person views: a plane's cockpit, a gun or "
                                 "turret seat, a tank's periscope. In a gun seat hold the left trigger or the right "
                                 "mouse button to zoom in. 86\xC2\xB0 is the game's own. Applies at once."),
                                 "bf_fov_vehicle_fp", 86, 120, 1, degrees, 86);
      SettingRow veh = Slider(N_("Field of view"), N_("Vehicle FOV (3rd person)"),
                              TR("The camera's width in a vehicle's outside views: behind the tank, jeep, boat or "
                              "plane. 86\xC2\xB0 is the game's own. Applies at once."),
                              "bf_fov_vehicle", 86, 120, 1, degrees, 86);
      if (!custom)
        hip.disabled = ads.disabled = veh.disabled = veh_fp.disabled = true,
        hip.note = ads.note = veh.note = veh_fp.note = TR("Turn on Custom FOV to change this.");
      rows.push_back(hip);
      rows.push_back(ads);
      rows.push_back(veh_fp);
      rows.push_back(veh);
    }
    // With Fill screen on a wider screen: the HUD at the screen's edges (the minimap left, the ammo right) or all of it
    // in 16:9 in the middle. At once.
    SettingRow hud{N_("HUD"), N_("HUD layout"),
                   TR("With Fill screen on an ultrawide screen: Edges puts the minimap and ammo at the screen's sides; "
                   "Centered keeps the whole HUD in 16:9 in the middle."),
                   {TR("Edges"), TR("Centered")}, Cvar("native_x_renderer_hud_layout") == "centered" ? 1 : 0};
    hud.choose = [this](int i) {
      const char* v = i ? "centered" : "edges";
      settings_.values["cvar.native_x_renderer_hud_layout"] = v;
      settings_.Save();
      rex::cvar::SetFlagByName("native_x_renderer_hud_layout", v);
    };
    rows.push_back(hud);
    rows.push_back(Choice(N_("HUD"), N_("Minimap size"), TR("The minimap's size, apart from the HUD scale (Accessibility). Applies at once."),
                          "native_x_renderer_minimap_scale",
                          {{TR("Small"), "75.000000"}, {TR("Medium"), "100.000000"}, {TR("Large"), "125.000000"}}));
    rows.back().preview = 2;  // the minimap at its three sizes over the row
    // HUD detail, "HUD scale" until the settings cleanup (16 Dec 2026: two rows had that name; the other is the size)
    // (the user, 19 Nov 2026; sharp_text.cpp, NativeXRenderer D200): the game's text and HUD pictures, made
    // for 720p, drawn from sharper copies the game builds from its own files at the start of each level. Nothing is
    // downloaded or shipped; an HD pack's picture of the HUD comes first where it has one.
    rows.push_back(Choice(N_("HUD"), N_("HUD detail"),
                          TR("The game's text, crosshairs, minimap compass and HUD icons. Original: as the game draws "
                          "them, made for 720p. High-Res: sharp copies your game builds from its own files, at your "
                          "screen's resolution. Applies at once."),
                          "bf_hud_scale", {{TR("Original (Xbox 360)"), "original"}, {TR("High-Res"), "high"}}));
    // 0.4.2 ("a toggle-able option above HUD scale for SMG ADS being either Zoom In or Iron Sight"): fov.cpp.
    rows.push_back(Toggle(N_("HUD"), N_("SMG aiming"),
                          TR("What aiming does with a submachine gun. Zoom In is the game's own: the gun is pulled in "
                          "and you aim with the crosshair. Iron Sight brings the gun's own sights to your eye, as "
                          "the rifles and pistols do. Only your view changes: where the "
                          "shots go is the same. Applies at once."),
                          "bf_smg_sights", TR("Zoom In"), TR("Iron Sight")));
    rows.push_back(Toggle(N_("HUD"), N_("Iron Sight crosshair"),
                          TR("With SMG aiming at Iron Sight: whether the crosshair shows while you aim down the "
                          "sights. Hidden is how the rifles and pistols aim. Applies at once."),
                          "bf_smg_sights_no_crosshair", TR("Shown"), TR("Hidden")));
#if defined(BF_INTERNAL_TOOLS)  // an internal build's only
    rows.push_back(Toggle(N_("HUD"), N_("Sight alignment"),
                          TR("For lining the SMG's sights up yourself. On, with SMG aiming at Iron Sight: aim with an "
                          "SMG in a match and nudge the gun with the keyboard. Arrow keys move it left, right, up "
                          "and down; Page Up and Page Down forward and back; number pad 4 and 6 turn it, 8 and 2 "
                          "tilt it, 7 and 9 roll it, 0 resets. Shift makes steps larger, Ctrl smaller. The values "
                          "show on screen and are saved for that gun. Switch it off when you are done."),
                          "bf_smg_sight_tune"));
#endif
    rows.push_back(Toggle(N_("HUD"), N_("Lettered flags"),
                          TR("A letter inside every capture point's flag: in the row under the ticket bars, on the "
                          "markers in the world, on the minimap, the deploy screen's map and the pause menu's map. The "
                          "same point has the same letter in every match. Off: the game's own plain flags."),
                          "bf_flag_letters"));
    rows.push_back(Choice(N_("HUD"), N_("Performance metrics"),
                          TR("Readings in the top left corner while you play. F2 switches between them."),
                          "bf_performance_metrics", {{TR("Off"), "off"}, {TR("FPS only"), "fps"}, {TR("Full"), "full"}}));
    // TekRantGaming, 13 Nov 2026: "add a modern sniper scope implementation ... off by default ... marked as
    // (experimental)", picture in picture (NativeXRenderer D168, fov.cpp); not in 0.4.1 (scope_pip.h).
    if (kScopePip)
      rows.push_back(Toggle(N_("Experimental"), N_("Sniper scope (experimental)"),
                            TR("Picture in picture: through a sniper scope only its lens zooms in, and you still see "
                            "the world around it, darkened. The world around the lens is the one you saw as the scope "
                            "came up, turned with your aim. Off: the game's own scope, which fills the screen."),
                            "bf_scope_pip"));
    return rows;
  }

  // Accessibility (the settings cleanup, 16 Dec 2026): what players switch off or change for comfort, from Gameplay >
  // Camera and HUD and Graphics > Weather. Everything applies at once.
  std::vector<SettingRow> AccessibilityRows() {
    std::vector<SettingRow> rows;
    // 0.4.2: the renderer's own motion blur (NativeXRenderer motion_blur.h) in place of the game's camera blur.
    rows.push_back(Choice(N_("Motion"), N_("Motion blur"),
                          TR("Blurs the picture along the camera's movement. Low, Medium and High are its quality "
                          "(how many samples each pixel takes): higher is smoother and costs more. Applies at once."),
                          "native_x_renderer_motion_blur", {{TR("Off"), "off"}, {TR("Low"), "low"}, {TR("Medium"), "medium"}, {TR("High"), "high"}}));
    rows.push_back(Slider(N_("Motion"), N_("Motion blur strength"),
                          TR("How long the blur's streaks are. It is the same at every frame rate. Applies at once."),
                          "native_x_renderer_motion_blur_strength", 0, 100, 5, Percent, 50));
    rows.push_back(Toggle(N_("Motion"), N_("Object motion blur"),
                          TR("With Motion blur on: soldiers, vehicles and other moving things blur by their own "
                          "movement too, not only the camera's. Applies at once."),
                          "native_x_renderer_motion_blur_objects"));
    rows.push_back(Toggle(N_("Motion"), N_("Hit and explosion blur"),
                          TR("The game's screen blur from nearby explosions, bullets and low health. Applies at once."),
                          "bf_motion_blur"));
    rows.push_back(Toggle(N_("Motion"), N_("Camera shake"), TR("The camera shaking from explosions and gunfire. Applies at once."),
                                 "bf_camera_shake"));
    rows.push_back(Slider(N_("Motion"), N_("Camera shake strength"),
                                 TR("How hard the camera shakes. 100% is the Xbox 360's; lower it if the shaking "
                                 "bothers you."),
                                 "bf_camera_shake_strength", 10, 200, 5, Percent, 100));
    // Head bob (pull request 144 by HollywoodExplorer, 2 Dec 2026: a player's friend got motion sick; "Low, Medium, and
    // Original (default), for Head Bob"): game_options.cpp scales the first person camera bone's sway. Under Camera shake
    // in Accessibility (TekRantGaming, 17 Dec 2026: "I want it to be under the accessibility settings that we have").
    rows.push_back(Choice(N_("Motion"), N_("Head bob"),
                          TR("How much the view sways and bounces as you walk and run on foot. Lower it if the motion "
                          "makes you feel sick. Original is the game's own. Applies at once."),
                          "bf_head_bob", {{TR("Original"), "original"}, {TR("Medium"), "medium"}, {TR("Low"), "low"}}));
    // Reduce flashing lights (TekRantGaming, 17 Dec 2026: "a reduced lighting mode ... the storm lighting, the muzzle
    // flashes, grenade explosions"; GitHub issue 135): NativeXRenderer's D1201, a limit on how fast the picture may
    // brighten (WCAG 2.3.1: no more than three flashes a second) and each bright source toned down at its own source.
    rows.push_back(Choice(N_("Flashing lights"), N_("Reduce flashing lights"),
                          TR("Tones down sudden bright light: muzzle flashes, explosions and the light they throw, "
                          "flares, lightning, and the screen brightening quickly. Reduced softens them. Minimal keeps "
                          "the picture's brightness steady and takes lightning bolts away. Applies at once."),
                          "native_x_renderer_reduce_flashes",
                          {{TR("Off"), "off"}, {TR("Reduced"), "reduced"}, {TR("Minimal"), "minimal"}}));
    // Lightning and Storm shake, from Graphics > Weather (the settings cleanup, 16 Dec 2026): flashes and a shaking view,
    // which some players need off (20 Nov 2026: they stay the player's while the server decides the weather). Lightning
    // beside Reduce flashing lights since 17 Dec 2026.
    rows.push_back(Toggle(N_("Flashing lights"), N_("Lightning"),
                          TR("A storm's lightning: flashes in the clouds, on the fog and on the ground. Off, the storm "
                          "keeps its rain, mist and wind without them. Applies at once."),
                          "native_x_renderer_lightning"));
    rows.push_back(Toggle(N_("Weather"), N_("Storm shake"),
                          TR("In a strong storm's wind the view shakes lightly and its edges blur, while you are on "
                          "foot and outside (not in a vehicle or under a roof). Off, the view stays still. Applies at "
                          "once."),
                          "native_x_renderer_storm_sway"));
    // Colour vision (TekRantGaming, 17 Dec 2026: "colorblind settings"): colour_vision.h. The palettes are checked by
    // tools/colour_vision_check.py, not by eye; the filter is NativeXRenderer's D1211.
    rows.push_back(Choice(N_("Colour vision"), N_("Colour vision"),
                          TR("Draws the HUD's team, enemy and squad colours in a palette that stays easy to tell apart "
                          "with this kind of colour blindness: names, map and minimap icons, flags and markers. The "
                          "picture over the row shows the colours. Applies at once."),
                          "bf_colour_vision",
                          {{TR("Off"), "off"}, {TR("Protanopia (red)"), "protanopia"},
                           {TR("Deuteranopia (green)"), "deuteranopia"}, {TR("Tritanopia (blue)"), "tritanopia"}}));
    rows.back().preview = 3;  // the palette's colours over the row
    const bool vision = Cvar("bf_colour_vision") != "off" && !Cvar("bf_colour_vision").empty();
    rows.push_back(Slider(N_("Colour vision"), N_("Colour filter strength"),
                          TR("Shifts the colours of the whole picture so the ones this colour vision mixes up are "
                          "easier to tell apart. 0% is off. Applies at once."),
                          "bf_colour_filter_strength", 0, 100, 5, Percent, 0));
    if (!vision) rows.back().disabled = true, rows.back().note = TR("Turn on Colour vision first");
    // Mono audio (TekRantGaming, 17 Dec 2026: "we need one more setting and thats monno audio"), decision D1241: the
    // runtime's mix (apu.mono, mix.cpp FoldMono) and our own streams (audio_devices.cpp) fold left and right into one.
    rows.push_back(Toggle(N_("Hearing"), N_("Mono audio"),
                          TR("Plays the same sound in both ears: left and right are mixed into one, so you hear every "
                          "sound whichever side it comes from. For hearing with one ear or playing with one earbud. "
                          "Applies at once."),
                          "audio_mono"));
    // Sound visualiser (TekRantGaming, 17 Dec 2026: "an audio visualizer"): sound_visualiser.cpp.
    rows.push_back(Toggle(N_("Sound visualiser"), N_("Sound visualiser"),
                          TR("Shows the sounds around you as marks on a ring round the crosshair, in the direction "
                          "they come from: gunfire, explosions, footsteps and vehicles. A nearer sound's mark is "
                          "larger and stronger. An enemy's is drawn in the enemy's colour, others in white. Applies "
                          "at once."),
                          "bf_sound_vis"));
    const bool sounds = Truthy(Cvar("bf_sound_vis"));
    auto sound_kind = [&](const char* name, const std::string& help, const char* cvar) {
      rows.push_back(Toggle(N_("Sound visualiser"), name, help, cvar));
      if (!sounds) rows.back().disabled = true, rows.back().note = TR("Turn on Sound visualiser first");
    };
    sound_kind(N_("Gunfire"), TR("Marks for gunshots."), "bf_sound_vis_gunfire");
    sound_kind(N_("Explosions"), TR("Marks for grenades, shells, bombs and other explosions."), "bf_sound_vis_explosions");
    sound_kind(N_("Footsteps"), TR("Marks for soldiers' footsteps nearby."), "bf_sound_vis_footsteps");
    sound_kind(N_("Vehicles and aircraft"), TR("Marks for moving vehicles, boats and planes."), "bf_sound_vis_vehicles");
    sound_kind(N_("Alarms"), TR("Red marks for the alarm of an armed M-COM Station. They beat with its horn."), "bf_sound_vis_alarms");
    sound_kind(N_("Team mates' sounds"),
               TR("Marks for your own team's sounds too. Off, only the enemy's and unknown sounds are shown."),
               "bf_sound_vis_team");
    // 13 Nov 2026: the HUD's size (the soldier's and the vehicles' HUD and the crosshair; NativeXRenderer scales each
    // part about the screen's corner, edge or centre it hangs on). The minimap's own size is in Gameplay > HUD.
    rows.push_back(Slider(N_("Readability"), N_("HUD scale"),
                          TR("The size of the HUD and the crosshair on foot and in vehicles. 100% is the game's own; "
                          "the three crosshairs over the slider show the size you pick. The minimap has its own size "
                          "(Gameplay > HUD). Applies at once."),
                          "native_x_renderer_hud_scale", 50, 100, 5, Percent));
    rows.back().preview = 1;  // the crosshairs over the row, at its size
    // 29 Nov 2026 (GitHub issue 102, a player found the green too loud and offered #7DB1A2 and #606E3A; TekRantGaming:
    // an optional setting): squad_colors.cpp.
    rows.push_back(Choice(N_("Readability"), N_("Squad colour"),
                          TR("The colour of your squad and your own icon on the HUD, the minimap and the maps, and of "
                          "the squad list and squad chat. Radar green is the default. Original is the Xbox 360 "
                          "game's own light blue. Shallow water is a soft green blue and Palm green a darker moss "
                          "green. Applies at once."),
                          "bf_hud_squad_colour",
                          {{TR("Radar green"), "green"}, {TR("Original"), "original"}, {TR("Shallow water"), "water"},
                           {TR("Palm green"), "palm"}}));
    rows.back().help += std::string(" ") + TR("With Colour vision on, the squad takes its palette's colour.");
    return rows;
  }

  // A key or mouse button for the Keyboard bindings, in the SDK's names (keybind_* values, sdk ui/keybinds.cpp), from
  // ImGui's presses. Esc cancels (SettingsPanel); F2 is the metrics key.
  // 13 Nov 2026: `mouse` true gives only a mouse button (the side buttons too; a wheel notch where `wheel`), false
  // only a key: the bindings' slots are of one kind each.
  static std::string CapturedKey(bool mouse, bool wheel) {
    if (mouse) {
      if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) return "LMB";
      if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) return "RMB";
      if (ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) return "MMB";
      // The side buttons by the names issue 14 gave them (the prompts' pictures, glyphs/keyboard/MB4.png and MB5.png).
      if (ImGui::IsMouseClicked(3)) return "MB4";
      if (ImGui::IsMouseClicked(4)) return "MB5";
      if (wheel && ImGui::GetIO().MouseWheel > 0) return "WheelUp";
      if (wheel && ImGui::GetIO().MouseWheel < 0) return "WheelDown";
      return {};
    }
    for (int k = ImGuiKey_A; k <= ImGuiKey_Z; ++k)
      if (ImGui::IsKeyPressed(ImGuiKey(k))) return std::string(1, char('A' + (k - ImGuiKey_A)));
    for (int k = ImGuiKey_0; k <= ImGuiKey_9; ++k)
      if (ImGui::IsKeyPressed(ImGuiKey(k))) return std::string(1, char('0' + (k - ImGuiKey_0)));
    for (int k = ImGuiKey_Keypad0; k <= ImGuiKey_Keypad9; ++k)
      if (ImGui::IsKeyPressed(ImGuiKey(k))) return "Numpad" + std::string(1, char('0' + (k - ImGuiKey_Keypad0)));
    static const std::pair<ImGuiKey, const char*> kNamed[] = {
        {ImGuiKey_Space, "Space"},        {ImGuiKey_Enter, "Return"},       {ImGuiKey_Backspace, "Backspace"},
        {ImGuiKey_Tab, "Tab"},            {ImGuiKey_UpArrow, "Up"},         {ImGuiKey_DownArrow, "Down"},
        {ImGuiKey_LeftArrow, "Left"},     {ImGuiKey_RightArrow, "Right"},   {ImGuiKey_Semicolon, "Semicolon"},
        {ImGuiKey_Apostrophe, "Quote"},   {ImGuiKey_LeftShift, "Shift"},    {ImGuiKey_RightShift, "Shift"},
        {ImGuiKey_LeftCtrl, "Control"},   {ImGuiKey_RightCtrl, "Control"},  {ImGuiKey_LeftAlt, "Alt"},
        {ImGuiKey_RightAlt, "Alt"},       {ImGuiKey_CapsLock, "CapsLock"},  {ImGuiKey_GraveAccent, "Backtick"},
        {ImGuiKey_Minus, "Minus"},        {ImGuiKey_Equal, "Plus"},         {ImGuiKey_Comma, "Comma"},
        {ImGuiKey_Period, "Period"},      {ImGuiKey_Slash, "Slash"},        {ImGuiKey_Backslash, "Backslash"},
        {ImGuiKey_LeftBracket, "LBracket"}, {ImGuiKey_RightBracket, "RBracket"}, {ImGuiKey_Delete, "Delete"},
        {ImGuiKey_Insert, "Insert"},      {ImGuiKey_Home, "Home"},          {ImGuiKey_End, "End"},
        {ImGuiKey_PageUp, "PageUp"},      {ImGuiKey_PageDown, "PageDown"},  {ImGuiKey_KeypadEnter, "NumpadEnter"},
        {ImGuiKey_KeypadAdd, "NumpadPlus"}, {ImGuiKey_KeypadSubtract, "NumpadMinus"},
        {ImGuiKey_KeypadMultiply, "NumpadStar"}, {ImGuiKey_KeypadDivide, "NumpadSlash"},
        {ImGuiKey_F1, "F1"},  {ImGuiKey_F3, "F3"},  {ImGuiKey_F4, "F4"},  {ImGuiKey_F5, "F5"},  {ImGuiKey_F6, "F6"},
        {ImGuiKey_F7, "F7"},  {ImGuiKey_F8, "F8"},  {ImGuiKey_F9, "F9"},  {ImGuiKey_F10, "F10"}, {ImGuiKey_F11, "F11"},
        {ImGuiKey_F12, "F12"}};
    for (const auto& [k, name] : kNamed)
      if (ImGui::IsKeyPressed(k)) return name;
    return {};
  }

  // A binding's keys as its four slots: its first two keyboard keys, then its first two mouse buttons.
  static bool MouseKeyName(const std::string& k) {
    return k == "LMB" || k == "RMB" || k == "MMB" || k == "MB4" || k == "MB5" || k == "Mouse4" || k == "Mouse5" ||
           k == "WheelUp" || k == "WheelDown";
  }
  static std::array<std::string, 4> BindSlots(const std::string& value) {
    std::array<std::string, 4> slots;
    int keys = 0, buttons = 0;
    for (size_t at = 0; at <= value.size();) {
      size_t comma = value.find(',', at);
      if (comma == std::string::npos) comma = value.size();
      std::string k = value.substr(at, comma - at);
      at = comma + 1;
      while (!k.empty() && k.front() == ' ') k.erase(k.begin());
      while (!k.empty() && k.back() == ' ') k.pop_back();
      if (k.empty()) continue;
      if (MouseKeyName(k)) {
        if (buttons < 2) slots[size_t(2 + buttons++)] = k;
      } else if (keys < 2) {
        slots[size_t(keys++)] = k;
      }
    }
    return slots;
  }
  // A slot's key set (empty: cleared); the same key in the binding's other slot of its kind goes.
  void StoreBindSlot(const std::string& cvar, int slot, const std::string& key) {
    std::array<std::string, 4> slots = BindSlots(Cvar(cvar));
    slot = std::clamp(slot, 0, 3);
    const int other = slot ^ 1;
    if (!key.empty() && slots[size_t(other)] == key) slots[size_t(other)].clear();
    slots[size_t(slot)] = key;
    std::string joined;
    for (const std::string& s : slots)
      if (!s.empty()) joined += (joined.empty() ? "" : ",") + s;
    REXLOG_INFO("BF bindings: {} slot {} -> {} (now \"{}\")", cvar, slot + 1, key.empty() ? "cleared" : key, joined);
    SetCvar(cvar, joined);
  }
  // The binding waiting for a press (capture_, capture_slot_): the next key or mouse button of its slot's kind goes
  // in. Esc let go at once keeps what the slot has; Esc held for 0.6 s clears it. True while it waits (the page gets
  // no input meanwhile).
  bool CaptureBind() {
    if (capture_.empty()) return false;
    if (capture_.rfind("pad:", 0) == 0 || capture_.rfind("axis:", 0) == 0) return CapturePad();
    if (capture_.rfind("flight:", 0) == 0) return CaptureFlightAxis();  // a Plane flight row's mouse movement
    const bool mouse = capture_slot_ >= 2;
    // A wheel notch only for the bindings that are a button (the wheel cannot hold a trigger or a direction).
    const bool wheel = capture_.find("trigger") == std::string::npos && capture_.find("stick_up") == std::string::npos &&
                       capture_.find("stick_down") == std::string::npos && capture_.find("stick_left") == std::string::npos &&
                       capture_.find("stick_right") == std::string::npos && capture_.find("chat") == std::string::npos &&
                       capture_.find("talk") == std::string::npos;
    if (ImGui::IsKeyDown(ImGuiKey_Escape)) {
      if (esc_held_since_ < 0) esc_held_since_ = MenuTime();
      if (MenuTime() - esc_held_since_ >= 0.6) {
        StoreBindSlot(capture_, capture_slot_, "");
        capture_.clear();
        esc_held_since_ = -1;
        esc_swallow_ = true;  // the rest of this hold is not a Back
      }
    } else if (esc_held_since_ >= 0) {  // let go before that: the slot keeps what it has
      esc_held_since_ = -1;
      capture_.clear();
    } else if (const std::string key = CapturedKey(mouse, wheel); !key.empty()) {
      StoreBindSlot(capture_, capture_slot_, key);
      capture_.clear();
    }
    return true;
  }

  // The controller page's slot waiting (capture_ "pad:<action>" or "axis:<setting>", game_menu_controls.inc): once the
  // controller is let go, its next button (or trigger) goes to the action, the action that had it taking this one's
  // button; or the next stick pushed most of the way goes to the stick axis, pushed left or down meaning inverted. Esc
  // let go at once keeps what it has, Esc held clears it (no button, no axis), as the keys' slots; 8 s with nothing
  // keeps it too. True while it waits (the page gets no input meanwhile).
  bool CapturePad() {
    const bool axis = capture_.rfind("axis:", 0) == 0;
    const std::string what = capture_.substr(axis ? 5 : 4);
    auto clear_slot = [&] {
      if (axis) {
        SetCvar(what, "none");
      } else if (const int b = PadButtonOf(what); b >= 0) {
        SetCvar(bf1943::RemapCvar(BindSet(), kPadButtonNames[b].first), "none");
      }
      REXLOG_INFO("BF settings: {} cleared (the controller)", what);
    };
    if (ImGui::IsKeyDown(ImGuiKey_Escape)) {
      if (esc_held_since_ < 0) esc_held_since_ = MenuTime();
      if (MenuTime() - esc_held_since_ >= 0.6) {
        clear_slot();
        capture_.clear();
        esc_held_since_ = -1;
        esc_swallow_ = true;
      }
      return true;
    }
    if (esc_held_since_ >= 0) {
      esc_held_since_ = -1;
      capture_.clear();
      return true;
    }
    if (MenuTime() - pad_capture_at_ > 8.0) {
      REXLOG_INFO("BF settings: {} kept (no press from the controller)", what);
      capture_.clear();
      return true;
    }
    RawPad p;
    {
      std::lock_guard<std::mutex> lock(pad_mutex_);
      if (std::chrono::steady_clock::now() - raw_pad_at_ < std::chrono::milliseconds(500)) p = raw_pad_;
    }
    int strongest = 0;
    for (int a = 0; a < 4; ++a)
      if (std::abs(p.axis[a]) > std::abs(p.axis[strongest])) strongest = a;
    const int push = std::abs(int(p.axis[strongest]));
    const bool any = p.buttons || p.lt > 30 || p.rt > 30 || push > 10000;
    if (!pad_armed_) {
      pad_armed_ = !any;
      return true;
    }
    if (axis) {
      if (push > 23000) {
        const std::string v = std::string(p.axis[strongest] < 0 ? "-" : "") + bf1943::kStickAxes[strongest];
        SetCvar(what, v);
        REXLOG_INFO("BF settings: {} now gets the controller's {}", what, v);
        capture_.clear();
      }
      return true;
    }
    static constexpr uint16_t kBits[] = {0x1000, 0x2000, 0x4000, 0x8000, 0x0100, 0x0200, 0, 0,
                                         0x0040, 0x0080, 0x0020, 0x0010, 0x0001, 0x0002, 0x0004, 0x0008};
    int pressed = p.lt > 128 ? 6 : p.rt > 128 ? 7 : -1;  // kPadButtonNames' order
    for (int b = 0; b < 16 && pressed < 0; ++b)
      if (kBits[b] && (p.buttons & kBits[b])) pressed = b;
    if (pressed >= 0) {
      if (pressed != PadButtonOf(what)) SwapPadButton(what, pressed);
      capture_.clear();
    }
    return true;
  }

  // The settings from the main menu: BF's dialog over its scene.
  void SettingsPage(ImDrawList* d, float s, ImGuiIO& io, const Input& in) {
    const ImVec2 sz = io.DisplaySize;
    if (from_pause_) {  // the pause shows the panel in its own place
      page_ = Page::kPause, pause_focus_panel_ = true;
      return;
    }
    // The new look (docs/MENUS-PLAN.md section 6): the maps from the air, darkened, never the game's own menu.
    MainBackdrop(d, sz);
    d->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(12, 14, 11, 186));
    {
      const kit::Fonts& kf = kit::GetFonts();
      kit::Spaced(d, kf.typed, 16 * s, ImVec2(sz.x * 0.14f, sz.y * 0.035f), kit::kKhakiDim, TR("PACIFIC THEATRE, 1943"), 4 * s);
      Text(d, kf.stencil, 54 * s, ImVec2(sz.x * 0.14f - 3 * s, sz.y * 0.052f), kit::kCream, TR("SETTINGS"));
    }
    if (SettingsPanel(d, ImVec2(sz.x * 0.14f, sz.y * 0.13f), ImVec2(sz.x * 0.86f, sz.y * 0.80f), in, true))
      page_ = Page::kMain, row_ = MainRowOf("PC SETTINGS");
    BfTags(d, io, {{"LB RB", TR("Section")}, {"B", TR("Back")}});
    if (RestartPending()) {  // the rows marked NEXT START (SERVERS-PLAN.md section 3)
      const std::string t = TR("SETTINGS MARKED NEXT START TAKE EFFECT WHEN THE GAME STARTS AGAIN");
      Text(d, g_fonts.bf_med, 22 * s, ImVec2(sz.x * 0.86f - Width(g_fonts.bf_med, 22 * s, t), sz.y * 0.815f),
           IM_COL32(236, 235, 230, 255), t);
    }
  }

  // The settings in BF's dialog: the tabs in the black title bar (LB and RB), the rows on the paper, the selected one
  // green, and the selected row's help at the foot. With focused false it is drawn without a selection (the pause's
  // preview while its list has the focus). True when B leaves it.
  bool SettingsPanel(ImDrawList* d, ImVec2 a, ImVec2 b, const Input& in_raw, bool focused) {
    const float s = io_scale_;
    Input in = focused ? in_raw : Input{};
    const float bar = 52 * s;
    BfDialog(d, a, b, bar);
    // Keyboard bindings: the next key goes to the row being bound.
    if (focused && CaptureBind()) in = {};
    if (sub_ == kSubNone) {
      if (in.prev_tab) tab_ = (tab_ + kTabCount - 1) % kTabCount, row_ = 0, scroll_ = 0;
      if (in.next_tab) tab_ = (tab_ + 1) % kTabCount, row_ = 0, scroll_ = 0;
      // The tabs, spread over the bar; a click switches.
      float tab_size = std::min(28 * s, (b.x - a.x) / 26.0f);
      float total = 0;
      for (int t = 0; t < kTabCount; ++t) total += Width(g_fonts.bf, tab_size, TR(kTabNames[t]));
      // Smaller type when the tabs would not fit with their least gap (seven since Diagnostics, 26 Nov 2026).
      const float room = (b.x - a.x) - 40 * s - 18 * s * float(kTabCount);
      if (room > 0 && total > room) tab_size *= room / total, total = room;
      const float gap = std::max(18 * s, ((b.x - a.x) - 40 * s - total) / float(kTabCount));
      float tx = a.x + 20 * s + gap * 0.5f;
      for (int t = 0; t < kTabCount; ++t) {
        const bool cur = t == tab_;
        const float tw = Width(g_fonts.bf, tab_size, TR(kTabNames[t]));
        Text(d, g_fonts.bf, tab_size, ImVec2(tx, CapTop(a.y, bar, tab_size)),
             cur ? IM_COL32(242, 242, 238, 255) : IM_COL32(118, 118, 116, 255), TR(kTabNames[t]));
        if (cur) d->AddRectFilled(ImVec2(tx, a.y + bar - 7 * s), ImVec2(tx + tw, a.y + bar - 3 * s), kBfGreen);
        if (ImGui::IsMouseHoveringRect(ImVec2(tx, a.y), ImVec2(tx + tw, a.y + bar)) &&
            ImGui::IsMouseClicked(ImGuiMouseButton_Left))
          tab_ = t, row_ = 0, scroll_ = 0, sub_ = kSubNone;
        tx += tw + gap;
      }
    } else {
      const std::string t = GfxSub(sub_)         ? TRF("GRAPHICS  /  {}", Upper(TR(kGfxPageNames[sub_ - kSubGfxImage])))
                            : sub_ == kSubRemap ? std::string(TR("CONTROLS  /  BUTTON REMAPPING"))
                                                : std::string(TR("CONTROLS  /  KEYBOARD BINDINGS"));
      Text(d, g_fonts.bf, 28 * s, ImVec2((a.x + b.x - Width(g_fonts.bf, 28 * s, t)) * 0.5f, CapTop(a.y, bar, 28 * s)),
           IM_COL32(242, 242, 238, 255), t);
    }
    const std::vector<SettingRow> rows = RowsOf(tab_);
    const int count = int(rows.size());
    if (in.up) row_ = (row_ + count - 1) % count;
    if (in.down) row_ = (row_ + 1) % count;
    row_ = std::clamp(row_, 0, count - 1);
    // The help at the foot of the paper; the rows scroll above it so the selected one stays in view.
    const float pad = 18 * s, help_h = std::min(150 * s, (b.y - a.y) * 0.26f);
    const float top = a.y + bar + 10 * s, bottom = b.y - help_h, rh = 38 * s, sh = 30 * s;
    std::vector<float> ys(static_cast<size_t>(count));
    {
      float y = 0;
      std::string section;
      for (int i = 0; i < count; ++i) {
        if (rows[i].section != section) section = rows[i].section, y += sh;
        ys[size_t(i)] = y;
        y += rh;
      }
    }
    if (ys[size_t(row_)] - scroll_ < sh) scroll_ = std::max(0.0f, ys[size_t(row_)] - sh);
    if (ys[size_t(row_)] + rh - scroll_ > bottom - top) scroll_ = ys[size_t(row_)] + rh - (bottom - top);
    d->PushClipRect(ImVec2(a.x, top), ImVec2(b.x, bottom), true);
    std::string section;
    const float x0 = a.x + pad, x1 = b.x - pad, name_size = 24 * s;
    for (int i = 0; i < count; ++i) {
      const SettingRow& it = rows[i];
      const float y = top + ys[size_t(i)] - scroll_;
      if (it.section != section) {
        section = it.section;
        const std::string head = Upper(TR(section));
        Text(d, g_fonts.bf, 19 * s, ImVec2(x0, CapTop(y - sh, sh, 19 * s)), kBfFaint, head);
        const float hx = x0 + Width(g_fonts.bf, 19 * s, head) + 10 * s;
        d->AddLine(ImVec2(hx, y - sh * 0.5f), ImVec2(x1, y - sh * 0.5f), IM_COL32(176, 174, 168, 255), 1.0f);
      }
      if (y + rh < top || y > bottom) continue;
      const ImVec2 r0(x0, y), r1(x1, y + rh);
      const ImGuiIO& io = ImGui::GetIO();
      const bool hovered = focused && ImGui::IsMouseHoveringRect(
          ImVec2(x0, std::max(y, top)), ImVec2(x1, std::min(y + rh, bottom)));
      const bool clicked = hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
      if (hovered && (clicked || io.MouseDelta.y)) row_ = i;
      const bool sel = focused && i == row_;
      if (sel) d->AddRectFilled(r0, r1, kBfGreen);
      const ImU32 ink = it.disabled ? (sel ? IM_COL32(170, 176, 150, 255) : kBfFaint) : sel ? kBfGreenInk : kBfInk;
      Text(d, g_fonts.bf_med, name_size, ImVec2(x0 + 12 * s, CapTop(y, rh, name_size)), ink, Upper(TR(it.name)));
      std::string shown = it.slider ? (it.format ? it.format(it.val) : std::to_string(it.val))
                          : it.options.empty() ? it.value
                                               : TR(it.options[size_t(std::clamp(it.index, 0, int(it.options.size()) - 1))]);
      shown = Upper(shown);
      const float vs = 23 * s, w = Width(g_fonts.bf_med, vs, shown);
      const bool changeable = !it.disabled && (it.choose || it.slider);
      const float vx = x1 - 34 * s - w;
      Text(d, g_fonts.bf_med, vs, ImVec2(vx, CapTop(y, rh, vs)), sel ? kBfGreenInk : changeable ? kBfInk : kBfFaint, shown);
      if (Pending(it)) {  // changed, taken at the next start
        const float ts = 16 * s, tw = Width(g_fonts.bf_med, ts, TR("NEXT START"));
        Text(d, g_fonts.bf_med, ts, ImVec2(vx - (sel ? 44 : 22) * s - tw, CapTop(y, rh, ts)),
             sel ? kBfGreenInk : IM_COL32(176, 52, 40, 255), TR("NEXT START"));
      }
      const float t0 = x0 + (x1 - x0) * 0.52f, t1 = vx - 26 * s;
      if (it.slider) {  // the slider's track left of its value
        const float ty = y + rh * 0.5f;
        if (t1 > t0) {
          const float f = (it.val - it.lo) / std::max(1e-6f, it.hi - it.lo), fx = t0 + (t1 - t0) * f;
          d->AddRectFilled(ImVec2(t0, ty - 1.5f * s), ImVec2(t1, ty + 1.5f * s),
                           sel ? IM_COL32(150, 170, 120, 255) : IM_COL32(190, 188, 182, 255));
          d->AddRectFilled(ImVec2(t0, ty - 1.5f * s), ImVec2(fx, ty + 1.5f * s), sel ? kBfGreenInk : it.disabled ? kBfFaint : kBfInk);
          d->AddRectFilled(ImVec2(fx - 3 * s, ty - 9 * s), ImVec2(fx + 3 * s, ty + 9 * s), sel ? kBfGreenInk : kBfInk);
        }
      }
      if (sel && changeable) {
        Text(d, g_fonts.bf_med, vs, ImVec2(vx - 20 * s, CapTop(y, rh, vs)), kBfGreenInk, "<");
        Text(d, g_fonts.bf_med, vs, ImVec2(x1 - 22 * s, CapTop(y, rh, vs)), kBfGreenInk, ">");
      }
      if (!sel || it.disabled) continue;
      // Each change logged, for the player's log and the tests.
      if (it.nudge && (in.left || in.right)) it.nudge(in.left ? -1 : 1);
      if (it.activate && (in.accept || clicked)) {
        REXLOG_INFO("BF settings: {} / {} opened", kTabNames[tab_], it.name);
        it.activate();
      } else if (it.slider) {
        const float mouse_x = io.MousePos.x;
        const bool track_click = clicked && t1 > t0 && mouse_x >= t0 && mouse_x <= t1;
        const bool left = in.left || (clicked && mouse_x >= vx - 24 * s && mouse_x < vx);
        const bool right = in.right || (clicked && mouse_x >= x1 - 26 * s);
        if (!track_click && !left && !right) continue;
        const float target = track_click
            ? std::lerp(it.lo, it.hi, (mouse_x - t0) / (t1 - t0))
            : it.val + (left ? -it.step : it.step);
        const float v = std::clamp(
            track_click ? it.lo + std::round((target - it.lo) / it.step) * it.step : target, it.lo, it.hi);
        REXLOG_INFO("BF settings: {} / {} -> {}", kTabNames[tab_], it.name, it.format ? it.format(v) : fmt::format("{}", v));
        it.set(v);
      } else if (it.choose && !it.options.empty() && (in.left || in.right || in.accept || clicked)) {
        const int n = int(it.options.size()), next = (std::clamp(it.index, 0, n - 1) + (in.left ? n - 1 : 1)) % n;
        REXLOG_INFO("BF settings: {} / {} -> {}", kTabNames[tab_], it.name, it.options[size_t(next)]);
        it.choose(next);
      }
    }
    d->PopClipRect();
    // The selected row's help.
    d->AddLine(ImVec2(x0, bottom + 2 * s), ImVec2(x1, bottom + 2 * s), IM_COL32(60, 60, 58, 255), 1.5f * s);
    const SettingRow& it = rows[size_t(row_)];
    if (focused) {
      Text(d, g_fonts.bf, 24 * s, ImVec2(x0, bottom + 10 * s), it.disabled ? kBfFaint : kBfInk, Upper(TR(it.name)));
      d->AddText(g_fonts.body, 19 * s, ImVec2(x0, bottom + 46 * s), IM_COL32(40, 40, 38, 255), it.help.c_str(), nullptr,
                 x1 - x0);
      if (!it.note.empty()) {
        const float hh = g_fonts.body->CalcTextSizeA(19 * s, FLT_MAX, x1 - x0, it.help.c_str()).y;
        d->AddText(g_fonts.body, 17 * s, ImVec2(x0, bottom + 50 * s + hh), kBfRed, it.note.c_str(), nullptr, x1 - x0);
      }
    } else {
      Text(d, g_fonts.bf_med, 21 * s, ImVec2(x0, bottom + 14 * s), kBfFaint, TR("PRESS A TO CHANGE THE SETTINGS"));
    }
    if (!focused || !in.back) return false;
    return !SubPageBack();  // a page under Controls or Graphics: back to its row
  }

  // In a match: our menu in place of BF's "Frontline Report". The match keeps running; the soldier stands still
  // while it is open (the game gets an empty pad).
  // Dev test (BF_PAUSE_TEST=<spawn s>,<pause s>): in a match, A three times at <spawn s> (Loading complete, spawn),
  // then at <pause s> our pause menu and Leave match.
  // BF_MENU_STEPS (tests): our menu's input at set times, "<s from start>:<what>" separated by commas: up, down,
  // left, right, a, b, lb, rb, and bfb, bfa, bfup, bfdown, bfleft, bfright, bflb, bfrb (the player's press on BF's own
  // screen); in dev builds set/<setting>/<value> (below). The dev pad's presses go to
  // the game, not to our menu.
  void MenuSteps() {
    static const std::vector<std::pair<double, std::string>> steps = [] {
      std::vector<std::pair<double, std::string>> out;
      const char* v = std::getenv("BF_MENU_STEPS");
      const std::string list = v ? v : "";
      for (size_t at = 0; at < list.size();) {
        const size_t end = std::min(list.find(',', at), list.size());
        const std::string item = list.substr(at, end - at);
        if (const size_t colon = item.find(':'); colon != std::string::npos)
          out.push_back({std::atof(item.substr(0, colon).c_str()), item.substr(colon + 1)});
        at = end + 1;
      }
      return out;
    }();
    static size_t next = 0;
    if (release_click_) ImGui::GetIO().AddMouseButtonEvent(0, false), release_click_ = false;
    while (next < steps.size() && MenuTime() > steps[next].first) {
      const std::string& w = steps[next++].second;
#if defined(BF_DEV_TOOLS)
      // BF_MENU_STEPS_PAGE=<page of the log>: a press of the mouse on any other page ends the steps (a test clicked on Audio).
      static const char* const only = std::getenv("BF_MENU_STEPS_PAGE");
      if (only && *only && (w.rfind("click/", 0) == 0 || w.rfind("rclick/", 0) == 0 || w.rfind("mdown/", 0) == 0) &&
          (!open_ || logged_page_ != only)) {
        REXLOG_WARN("BF menu steps: {} not done, the page is \"{}\" and not \"{}\": no more steps", w, open_ ? logged_page_ : "none", only);
        next = steps.size();
        return;
      }
#endif
      REXLOG_INFO("BF menu steps: {}", w);
      std::lock_guard<std::mutex> lock(pad_mutex_);
      // A controller's press for the prompts (the keyboard's, typing and the mouse's steps are theirs).
      if (w.find('/') == std::string::npos && w.rfind("bf", 0) != 0) pad_pressed_ = true;
      if (w == "up") pad_.up = true;
      else if (w == "down") pad_.down = true;
      else if (w == "left") pad_.left = true;
      else if (w == "right") pad_.right = true;
      else if (w == "a") pad_.accept = true;
      else if (w == "b") pad_.back = true;
      else if (w == "lb") pad_.prev_tab = true;
      else if (w == "rb") pad_.next_tab = true;
      else if (w == "x") pad_.x = true;
      else if (w == "y") pad_.y = true;
      else if (w == "start") pad_.start = true;
      else if (w == "view") pad_.view = true;
      else if (w == "lt") pad_.page_up = true;
      else if (w == "rt") pad_.page_down = true;
      // key/<name>: the keyboard's press (enter, esc, up, down, left, right, tab, f, r, p, q, e); type/<text>: typed;
      // move/<x>/<y> and click/<x>/<y>: the mouse at the 1280 x 720 stage's point; mdown/<x>/<y> presses the left
      // button there and keeps it down, mup/<x>/<y> lets it go there (a drag, with move steps between).
      else if (w.rfind("key/", 0) == 0) {
        const std::string k = w.substr(4);
        Input& t = test_key_;
        if (k == "enter") t.accept = true;
        else if (k == "esc") t.back = true;
        else if (k == "up") t.up = true;
        else if (k == "down") t.down = true;
        else if (k == "left") t.left = true;
        else if (k == "right") t.right = true;
        else if (k == "tab") t.view = true;
        else if (k == "f") t.x = true;
        else if (k == "r") t.y = true;
        else if (k == "p") t.start = true;
        else if (k == "q") t.prev_tab = true;
        else if (k == "e") t.next_tab = true;
        else if (k == "pageup") t.page_up = true;  // ours, and the wheel
        else if (k == "pagedown") t.page_down = true;
      } else if (w.rfind("wheel/", 0) == 0) {
        ImGui::GetIO().AddMouseWheelEvent(0, float(std::atof(w.c_str() + 6)));
      } else if (w.rfind("press/", 0) == 0 || w.rfind("hold/", 0) == 0 || w.rfind("release/", 0) == 0) {
        // press/<key>, hold/<key>, release/<key>: f6, f7, f8 and the arrows as ImGui sees them (the graphics panel)
        const std::string k = w.substr(w.find('/') + 1);
        // A single letter (the chat's T, Y, U and push to talk's B), enter, esc, tab, backspace: the chat box tests.
        const ImGuiKey key = k == "f8" ? ImGuiKey_F8 : k == "f7" ? ImGuiKey_F7 : k == "f6" ? ImGuiKey_F6 : k == "f12" ? ImGuiKey_F12
                             : k == "f2" ? ImGuiKey_F2 : k == "f3" ? ImGuiKey_F3 : k == "f4" ? ImGuiKey_F4
                             : k == "right" ? ImGuiKey_RightArrow : k == "left" ? ImGuiKey_LeftArrow
                             : k == "down" ? ImGuiKey_DownArrow : k == "up" ? ImGuiKey_UpArrow
                             : k == "enter" ? ImGuiKey_Enter : k == "esc" ? ImGuiKey_Escape : k == "tab" ? ImGuiKey_Tab
                             : k == "backspace" ? ImGuiKey_Backspace
                             : k.size() == 1 && k[0] >= 'a' && k[0] <= 'z' ? ImGuiKey(ImGuiKey_A + (k[0] - 'a'))
                                                                           : ImGuiKey_None;
        if (key != ImGuiKey_None) {
          if (w[0] != 'r') ImGui::GetIO().AddKeyEvent(key, true);
          if (w[0] != 'h') ImGui::GetIO().AddKeyEvent(key, false);
        }
      } else if (w.rfind("type/", 0) == 0) {
        ImGui::GetIO().AddInputCharactersUTF8(w.substr(5).c_str());
      } else if (w.rfind("clip/", 0) == 0) {  // clip/<text>: the clipboard's text for the next paste (paste_keys.h),
        paste::TestText() = w.substr(5);     // never the PC's own clipboard
      } else if (w.rfind("paste/", 0) == 0) {  // paste/<text>: that, then Ctrl+V as the SDK sends it (LeftCtrl, V)
        paste::TestText() = w.substr(6);
        ImGuiIO& io = ImGui::GetIO();
        io.AddKeyEvent(ImGuiKey_LeftCtrl, true);
        io.AddKeyEvent(ImGuiKey_V, true), io.AddKeyEvent(ImGuiKey_V, false);
        io.AddKeyEvent(ImGuiKey_LeftCtrl, false);
      } else if (w.rfind("move/", 0) == 0 || w.rfind("click/", 0) == 0 || w.rfind("mdown/", 0) == 0 || w.rfind("mup/", 0) == 0 ||
                 w.rfind("rclick/", 0) == 0) {  // rclick/<x>/<y>: the right button's click there
        const bool click = w[0] == 'c', down = w.rfind("mdown/", 0) == 0, up = w.rfind("mup/", 0) == 0;
        const bool rclick = w[0] == 'r';
        const size_t a = w.find('/'), b = w.find('/', a + 1);
        const float x = float(std::atof(w.substr(a + 1, b - a - 1).c_str())), y = float(std::atof(w.substr(b + 1).c_str()));
        const Stage st = StageOf(ImGui::GetIO());
        const ImVec2 at = st.P(x, y);
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(at.x - 2, at.y);  // two moves: the hover follows the mouse (it moved on two frames)
        io.AddMousePosEvent(at.x, at.y);
        script_mouse_ = ImVec2(at.x - 2, at.y), script_mouse_to_ = at;  // a scripted test run's mouse (OnDraw)
        if (click) io.AddMouseButtonEvent(0, true), release_click_ = true;
        if (rclick) io.AddMouseButtonEvent(1, true), io.AddMouseButtonEvent(1, false);
        if (down) io.AddMouseButtonEvent(0, true);
        if (up) io.AddMouseButtonEvent(0, false);
      }
#if defined(BF_DEV_TOOLS)
      // set/<setting>/<value>: a runtime setting changed as our menus change it, not saved (a key or the prompts'
      // style changed in a match: hud_glyphs.cpp draws the prompts again).
      else if (w.rfind("set/", 0) == 0 && w.find('/', 4) != std::string::npos) {
        const size_t slash = w.find('/', 4);
        rex::cvar::SetFlagByName(w.substr(4, slash - 4), w.substr(slash + 1));
      }
      // Ours, hostlan: Custom Match with what was chosen last, on LAN (a second match after one that was left).
      else if (w == "hostlan") {
        page_ = Page::kPrivateMatch, pm_error_.clear();
        LoadPrivateMatchChoices();
        HostPrivateMatch();
      }
      // cmd/<name>/<args>: one of the game's own menu commands (selectTeam, leaveSquad...), as its menu sends them.
      else if (w.rfind("cmd/", 0) == 0) {
        const size_t slash = w.find('/', 4);
        GameCommand(w.substr(4, slash == std::string::npos ? std::string::npos : slash - 4),
                    slash == std::string::npos ? "" : w.substr(slash + 1));
      }
      // page/browser, page/quick: the server type page as Home's Server Browser or Quick Play opens it (the browser's
      // tests, 1 Dec 2026: no walk through Home's rows).
      else if (w == "page/browser" || w == "page/quick") {
        open_ = true;
        OpenModes(w == "page/quick");
      }
      // page/voice: the first start's step 7 (voice chat), whose A goes on to "Two ways to play"; page/setupbriefing
      // that step 8 itself; forget/briefing: as a player who never heard it (game_menu_briefing.inc's tests).
      // page/report: Report an issue as Home's row opens it (the logs folder's tests, 2 Dec 2026).
      else if (w == "page/report") {
        open_ = true, page_ = Page::kReport;
      }
      else if (w == "page/voice") {
        open_ = true, FirstBegin(false), FirstPrepared(), FirstGo(First::kVoice);  // ours
      }
#endif
      else if (w == "bfb") PressBf({kPadB}), Passing(kPadB);  // the player's B on BF's own screen
      else if (w == "bfa") PressBf({kPadA}), Passing(kPadA);
      else if (w == "bfdown") PressBf({kPadDown}), Passing(kPadDown);  // BF's own lists (its Help & Options)
      else if (w == "bfup") PressBf({kPadUp}), Passing(kPadUp);
      else if (w == "bfright") PressBf({0x0008}), Passing(0x0008);
      else if (w == "bfleft") PressBf({0x0004}), Passing(0x0004);
      else if (w == "bfrb") PressBf({0x0200}), Passing(0x0200);
      else if (w == "bflb") PressBf({0x0100}), Passing(0x0100);
      else if (w == "bfy") PressBf({0x8000}), Passing(0x8000);  // in play: the next weapon (the wetness's tests)
      // (The left stick right or left on BF's spawn screen: its kit choice, as BF_SPAWN_PRESSES' lsr and lsl.)
      else if (w == "bflsr") PressBf({0x0400}), Passing(0x0400);
      else if (w == "bflsl") PressBf({0x0800}), Passing(0x0800);
#if defined(BF_DEV_TOOLS)
      else if (w == "changeteam") ChangeTeamNow();  // the other team's hands and weapons (the wetness's tests)
#endif
    }
  }

  void PauseTest() {
#if defined(BF_DEV_TOOLS)
    SideButtonTick();
#endif
    static const std::pair<double, double> at = [] {
      const char* v = std::getenv("BF_PAUSE_TEST");
      if (!v || !*v) return std::pair<double, double>{-1, -1};
      return std::pair<double, double>{std::atof(v), std::atof(std::strchr(v, ',') ? std::strchr(v, ',') + 1 : v)};
    }();
    if (at.first < 0) return;
    static double in_match = -1;
    static int step = 0;
    const double now = MenuTime();
    if (MenuDriverStage() != 5 || (in_match < 0 && !LevelLoaded())) return;  // from Loading complete
    if (in_match < 0) in_match = now;
    // BF_PAUSE_BARE=1: the leave walk with our menu closed, so screenshots show BF's own menu.
    static const bool bare = [] {
      const char* v = std::getenv("BF_PAUSE_BARE");
      return v && *v == '1';
    }();
    // BF_PAUSE_STEPS (with BF_PAUSE_TEST): what happens after the pause opens, "<s after it>:<what>" separated by
    // commas: row<n> (the list's row), panel (PC settings gets the focus), down, tab, back, select (A), leave,
    // bfb and bfa (the player's B or A on BF's own screen: pressed to BF, and seen as the real pad's).
    // Without it: Exit game 2 s after the pause opens, as before.
    static const std::vector<std::pair<double, std::string>> steps = [] {
      std::vector<std::pair<double, std::string>> out;
      const char* v = std::getenv("BF_PAUSE_STEPS");
      std::string list = v ? v : "2:leave,3:yes";
      for (size_t at = 0; at < list.size();) {
        const size_t end = std::min(list.find(',', at), list.size());
        const std::string item = list.substr(at, end - at);
        if (const size_t colon = item.find(':'); colon != std::string::npos)
          out.push_back({std::atof(item.substr(0, colon).c_str()), item.substr(colon + 1)});
        at = end + 1;
      }
      return out;
    }();
    static size_t next = 0;
    if (bare && step == 1 && now - in_match > at.second) LeaveMatch(), step = 3;
    if (step == 0 && now - in_match > at.first) RunPauseAction(3), step = 1;
    else if (step == 1 && now - in_match > at.second) ShowPause(), step = 2;  // ours only: the game's never opens
    else if (step == 2 && next < steps.size() && now - in_match > at.second + steps[next].first) {
      const std::string& what = steps[next++].second;
      REXLOG_INFO("BF pause test: {}", what);
      std::lock_guard<std::mutex> lock(pad_mutex_);
      if (what.rfind("row", 0) == 0) pause_row_ = std::atoi(what.c_str() + 3);
      else if (what == "panel") pause_focus_panel_ = true, row_ = 0, scroll_ = 0;
      // tabto<n>: the settings panel on that tab; prow=<name>: on that row of it.
      else if (what.rfind("tabto", 0) == 0) tab_ = std::clamp(std::atoi(what.c_str() + 5), 0, int(kTabCount) - 1), row_ = 0, scroll_ = 0;
      else if (what.rfind("prow=", 0) == 0) {
        const std::vector<SettingRow> rows = RowsOf(tab_);
        for (size_t i = 0; i < rows.size(); ++i)
          if (rows[i].name == what.substr(5)) row_ = int(i);
      }
      else if (what == "down") pad_.down = true;
      else if (what == "tab") pad_.next_tab = true;
      else if (what == "back") pad_.back = true;
      else if (what == "select") pad_.accept = true;
      else if (what == "right") pad_.right = true;
      else if (what == "left") pad_.left = true;
      else if (what == "leave") pause_row_ = kPauseExit, pad_.accept = true;  // its question next: "yes"
      else if (what == "yes") pad_.accept = true;
      else if (what == "y") pad_.y = true;  // Y: our private match card copies its address
      else if (what == "x") pad_.x = true;  // X: the map's zoom
      else if (what == "suicide") pause_row_ = kPauseSuicide, pad_.accept = true;
      else if (what == "report") pause_row_ = kPauseReport, pad_.accept = true;  // Report an issue's form
      else if (what == "start") pad_.start = true;  // the pause button: closes the pause from any of its pages
      else if (what == "bfb") PressBf({kPadB}), Passing(kPadB);  // the player's B on BF's own screen
      else if (what == "bfa") PressBf({kPadA}), Passing(kPadA);
      else if (what == "bfdown") PressBf({kPadDown}), Passing(kPadDown);
      else if (what == "bfup") PressBf({kPadUp}), Passing(kPadUp);
      else if (what == "bfright") PressBf({0x0008}), Passing(0x0008);
      else if (what == "bfy") PressBf({0x8000}), Passing(0x8000);
      else if (what == "bfstart") open_ = false, PressBf({kPadStart});  // ours closed, the game's own pause (traces)
      else if (what == "show") ShowPause();  // ours again, over whatever BF shows (the menu sounds' test: BF's quiet)
#if defined(BF_DEV_TOOLS)
      // sdlmb4, sdlmb5: a mouse side button pressed and let go (issue 14).
      else if (what == "sdlmb4" || what == "sdlmb5") PushSideButton(what == "sdlmb4" ? SDL_BUTTON_X1 : SDL_BUTTON_X2, true);
#endif
    }
  }

#if defined(BF_DEV_TOOLS)
  // Tests: a mouse side button through the window's own SDL event queue, as a real one arrives (SDL, the window, the
  // menu layer and the keyboard and mouse driver), never through the PC's own input (issue 14, 13 Nov 2026). Let go
  // 0.15 s later (SideButtonTick).
  uint8_t side_button_up_ = 0;
  double side_button_up_at_ = 0;
  void PushSideButton(uint8_t button, bool down) {
    auto* w = window_ ? window_() : nullptr;
    SDL_Window* sdl = w ? w->sdl_window() : nullptr;  // SDK v0.11+: the compat window's own (compat/rex/ui/window.h)
    if (!sdl) {
      REXLOG_WARN("BF test: no window for mouse button {}", int(button));
      return;
    }
    SDL_Event e{};
    e.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    e.button.windowID = SDL_GetWindowID(sdl);
    e.button.button = button;
    e.button.down = down;
    e.button.clicks = 1;
    const bool ok = SDL_PushEvent(&e);
    REXLOG_INFO("BF test: mouse button {} {} through the window's queue{}", int(button), down ? "down" : "up",
                ok ? "" : " (refused)");
    if (down) side_button_up_ = button, side_button_up_at_ = MenuTime() + 0.15;
  }
  void SideButtonTick() {
    if (side_button_up_ && MenuTime() >= side_button_up_at_) {
      const uint8_t b = side_button_up_;
      side_button_up_ = 0;
      PushSideButton(b, false);
    }
  }
#endif

  // Our pause, in place of the game's (TekRantGaming, 10 Nov 2026: a 100% replacement whose rows do what they say, by the
  // game's own commands; docs/MENUS-PLAN.md). The game's own pause is never opened: Start reaches ours only
  // (auto_join.cpp), the match goes on behind it darkened (multiplayer), and the game reads an empty pad meanwhile.
  // Exit Game and Suicide ask first, as the game's did, then send doExitLevel and suicide.
  // 13 Nov 2026 ("I don't see a way to change teams in-game"): Change Team, by the game's own selectTeam (the
  // console's game had no such row; a developer's test here has used the command since the comms work). The switch
  // leaves the soldier where it stands, so the game's suicide follows two seconds later and the player spawns at the
  // new team's base.
  // 2 Dec 2026: Report an issue, the main menu's form, from the match too (back to the pause after it).
  static constexpr const char* kPauseRows[] = {N_("RESUME"),       N_("MY SQUAD"),        N_("CHANGE TEAM"),
                                               N_("SCOREBOARD"),   N_("SETTINGS"),        N_("CONTROLS"),
                                               N_("LEADERBOARDS"), N_("ACHIEVEMENTS"),    N_("REPORT AN ISSUE"),
                                               N_("EXIT GAME"),    N_("REDEPLOY")};
  static constexpr int kPauseResume = 0, kPauseSquad = 1, kPauseTeam = 2, kPauseScoreboard = 3, kPauseSettingsRow = 4,
                       kPauseControls = 5, kPauseLeaderboards = 6, kPauseAchievements = 7, kPauseReport = 8,
                       kPauseExit = 9, kPauseSuicide = 10;
  double smg_tune_dirty_at_ = -1;  // the SMG's sight tuning changed a value: saved a second after the last change
  double team_suicide_at_ = -1;  // after a change of team: the suicide that sends the soldier to its new base
  void ChangeTeamNow() {
    const int mine = comms::Team();
    if (mine != 1 && mine != 2) {
      REXLOG_WARN("BF pause: Change Team, but the player's team is not known yet");
      menu_error_ = TR("Your team is not known yet. Try again once you have spawned."), menu_error_at_ = MenuTime();
      return;
    }
    const int other = 3 - mine;
    REXLOG_INFO("BF pause: Change Team, from team {} to {} (the game's own selectTeam)", mine, other);
    GameCommand("selectTeam", std::to_string(other));
    team_suicide_at_ = MenuTime() + 2.0, team_wanted_ = other;
  }
  int team_wanted_ = 0;  // the team Change Team asked for
  bool ach_from_pause_ = false;  // the achievements opened from the pause: B goes back there
  int pause_confirm_ = -1;  // the row whose question is up (Exit Game, Suicide), else -1

  // Our pause, or a page opened from it (its Scoreboard, Controls, Leaderboards and Achievements).
  bool InPause() const {
    return page_ == Page::kPause || page_ == Page::kScoreboard || (page_ == Page::kControls && ctl_from_pause_) ||
           (page_ == Page::kLeaderboards && lb_from_pause_) || (page_ == Page::kAchievements && ach_from_pause_) ||
           (page_ == Page::kSettings && from_pause_) || (page_ == Page::kServers && servers_from_pause_) ||
           (page_ == Page::kReport && rp_from_pause_);
  }
  // Back to the match from wherever in the pause (its next opening starts on its first row).
  void ClosePause(const char* by) {
    REXLOG_INFO("BF pause: closed by {}", by);
    if (page_ == Page::kReport && rp_from_pause_) ReportPutAway();  // Start on the form: its draft kept for later
    rp_from_pause_ = false;
    open_ = false, page_ = Page::kPause, pause_confirm_ = -1, pause_focus_panel_ = false;
    ctl_from_pause_ = lb_from_pause_ = ach_from_pause_ = from_pause_ = servers_from_pause_ = false;
  }

  void PauseAct(int row) {
    if (row == kPauseResume) {
      ClosePause("RESUME");
    } else if (row == kPauseSettingsRow) {  // the settings page (the new look), back here from it
      page_ = Page::kSettings, from_pause_ = true, from_home_ = false, tab_ = 0, row_ = 0, scroll_ = 0, sub_ = kSubNone;
    } else if (row == kPauseSquad) {
      pause_confirm_ = row;  // its card: find an open squad, or leave this one
    } else if (row == kPauseScoreboard) {
      page_ = Page::kScoreboard, sb_asked_at_ = -100;
    } else if (row == kPauseControls) {  // the game's in game Help & Options > Controls
      page_ = Page::kControls, ctl_tab_ = 0, ctl_from_pause_ = true;
    } else if (row == kPauseLeaderboards) {
      page_ = Page::kLeaderboards, lb_from_pause_ = true, lb_asked_at_ = -100;
    } else if (row == kPauseAchievements) {
      page_ = Page::kAchievements, ach_scroll_ = 0, ach_from_pause_ = true;
    } else if (row == kPauseReport) {  // the form, as from the main menu; back here after it (RpBackHome)
      REXLOG_INFO("BF pause: Report an issue (the form, in the match)");
      page_ = Page::kReport, rp_from_pause_ = true;
    } else if (row == kPauseExit || row == kPauseSuicide || row == kPauseTeam) {
      pause_confirm_ = row;
    }
  }

  void PausePage(ImDrawList* d, float s, ImGuiIO& io, const Input& in) {
    (void)s;
    const ImVec2 sz = io.DisplaySize;
    const kit::Fonts& f = kit::GetFonts();
    const float u = sz.y / 1080.0f;
    const int count = int(std::size(kPauseRows));
    // The match behind, darker toward the column.
    d->AddRectFilledMultiColor(ImVec2(0, 0), sz, IM_COL32(6, 7, 5, 222), IM_COL32(6, 7, 5, 120),
                               IM_COL32(6, 7, 5, 120), IM_COL32(6, 7, 5, 222));
    const float cx0 = sz.x * 0.05f, cx1 = cx0 + 560 * u;
    d->AddRectFilled(ImVec2(0, 0), ImVec2(cx1, sz.y), IM_COL32(15, 17, 13, 238));
    d->AddRectFilled(ImVec2(cx1, 0), ImVec2(cx1 + 2 * u, sz.y), IM_COL32(201, 183, 122, 110));
    // The heading: the brand, a typed caption, a stencilled PAUSED and a red rule.
    kit::Brand(d, ImVec2(cx0, 58 * u), u * 0.9f);
    const float hy = 170 * u;
    kit::Spaced(d, f.typed, 20 * u, ImVec2(cx0, hy), kit::kKhakiDim, TR("IN THE FIELD"), 4 * u);
    Text(d, f.stencil, 96 * u, ImVec2(cx0 - 4 * u, hy + 26 * u), kit::kCream, TR("PAUSED"));
    d->AddRectFilled(ImVec2(cx0, hy + 138 * u), ImVec2(cx0 + 64 * u, hy + 144 * u), kit::kStamp);
    // The settings panel takes input only when it already had the focus as this frame began: the A that opens it
    // from the SETTINGS row is not also its first row's press (TekRantGaming, 10 Nov: it switched the game to a window).
    const bool panel_focused_before = pause_focus_panel_;
    // The rows (nine since CONTROLS: a little tighter, clear of the prompts).
    const float ry = hy + 186 * u, rh = 66 * u;
    const bool rows_have_input = pause_confirm_ < 0 && !pause_focus_panel_;
    if (rows_have_input) {
      if (in.up) pause_row_ = (pause_row_ + count - 1) % count;
      if (in.down) pause_row_ = (pause_row_ + 1) % count;
    }
    int clicked = -1;
    for (int i = 0; i < count; ++i) {
      const ImVec2 a(cx0 - 28 * u, ry + rh * i), b(cx1, ry + rh * (i + 1));
      const bool sel = i == pause_row_;
      const bool hover = ImGui::IsMouseHoveringRect(a, b);
      if (rows_have_input && hover && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) pause_row_ = i;
      if (rows_have_input && hover && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) clicked = i;
      if (sel) {
        d->AddRectFilled(a, b, IM_COL32(201, 183, 122, 26));
        d->AddRectFilled(a, ImVec2(a.x + 8 * u, b.y), kit::kStamp);
      }
      d->AddRectFilled(ImVec2(cx0, b.y - 1 * u), ImVec2(cx1 - 40 * u, b.y), IM_COL32(201, 183, 122, 34));
      if (!kit::kNewUi)  // the new UI numbers only a sequence
        kit::Spaced(d, f.typed, 16 * u, ImVec2(cx0, a.y + 24 * u), sel ? kit::kStamp : kit::kKhakiDim,
                  fmt::format("{:02d}", i + 1), 2 * u);
      kit::Spaced(d, f.ui_bold, 38 * u, ImVec2(cx0 + 52 * u, a.y + 12 * u), sel ? kit::kCream : kit::kKhakiText,
                  TR(kPauseRows[i]), 3 * u);
    }
    if (rows_have_input && in.accept) clicked = pause_row_;
    if (rows_have_input && in.back) {  // Start closed it already (OnDraw)
      ClosePause("B or Esc");
      return;
    }
    if (clicked >= 0) pause_row_ = clicked, PauseAct(clicked);
    // The right side: the settings while their row is chosen, or a row's question.
    const ImVec2 pa(cx1 + sz.x * 0.05f, sz.y * 0.14f), pb(sz.x * 0.95f, sz.y * 0.86f);
    if ((pause_row_ == kPauseSettingsRow || pause_focus_panel_) && pause_confirm_ < 0) {
      if (SettingsPanel(d, pa, pb, panel_focused_before ? in : Input{}, pause_focus_panel_)) {
        pause_focus_panel_ = false;
      } else if (!pause_focus_panel_ && ImGui::IsMouseHoveringRect(pa, pb) &&
                 ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        pause_focus_panel_ = true;
      }
    }
    if (pm_hosting_ && pm_joining_ && pause_confirm_ < 0 && pause_row_ != kPauseSettingsRow && !pause_focus_panel_)
      PrivateMatchPauseCard(d, io, in);  // our private match: its players, its reach, the address for friends
    if (pause_confirm_ == kPauseSquad) {  // My Squad: the game's own squad commands (traced, run squadtrace1)
      const float w = 760 * u, h = 280 * u;
      const ImVec2 ca((pa.x + pb.x - w) * 0.5f, sz.y * 0.5f - h * 0.5f), cb(ca.x + w, ca.y + h);
      kit::Paper(d, ca, cb, u, false);
      kit::Spaced(d, f.typed, 18 * u, ImVec2(ca.x + 40 * u, ca.y + 34 * u), kit::kInkFaint, TR("MY SQUAD"), 4 * u);
      Text(d, f.stencil, 50 * u, ImVec2(ca.x + 38 * u, ca.y + 64 * u), kit::kInk, TR("SQUAD UP"));
      kit::Wrapped(d, f.typed, 20 * u, ImVec2(ca.x + 40 * u, ca.y + 132 * u), kit::kInkSoft,
                   TR("Join an open squad to spawn on your squad mates, or leave the one you are in."), w - 80 * u);
      const ImVec2 ya(ca.x + 40 * u, cb.y - 80 * u), yb(ca.x + 380 * u, cb.y - 28 * u);
      const ImVec2 na(ca.x + 400 * u, cb.y - 80 * u), nb(ca.x + 720 * u, cb.y - 28 * u);
      d->AddRectFilled(ya, yb, kit::kInk);
      d->AddRectFilled(na, nb, kit::kPaperDim);
      const float gy = kit::Glyph(d, PromptStyle(), kit::Button::kA, "Enter", ImVec2(ya.x + 14 * u, (ya.y + yb.y) * 0.5f), 28 * u);
      kit::Spaced(d, f.ui_bold, 22 * u, ImVec2(ya.x + 24 * u + gy, ya.y + 13 * u), kit::kStripText, TR("FIND AN OPEN SQUAD"), 2 * u);
      const float gn = kit::Glyph(d, PromptStyle(), kit::Button::kX, "F", ImVec2(na.x + 14 * u, (na.y + nb.y) * 0.5f), 28 * u);
      kit::Spaced(d, f.ui_bold, 22 * u, ImVec2(na.x + 24 * u + gn, na.y + 13 * u), kit::kInk, TR("LEAVE SQUAD"), 2 * u);
      const bool find = (in.accept && clicked < 0) ||
                        (ImGui::IsMouseHoveringRect(ya, yb) && ImGui::IsMouseClicked(ImGuiMouseButton_Left));
      const bool leave = in.x || (ImGui::IsMouseHoveringRect(na, nb) && ImGui::IsMouseClicked(ImGuiMouseButton_Left));
      if (find || leave) {
        REXLOG_INFO("BF pause: {} (the game's own command)", find ? "find an open squad" : "leave the squad");
        GameCommand(find ? "triggerLookingForSquad" : "leaveSquad", "");
        pause_confirm_ = -1;
        open_ = false;
        return;
      }
      if (in.back) pause_confirm_ = -1;
    } else if (pause_confirm_ == kPauseTeam) {
      pause_confirm_ = -1;
      ChangeTeamNow();
      open_ = false;
      return;
    } else if (pause_confirm_ >= 0) {
      const bool exit = pause_confirm_ == kPauseExit;
      const float w = 760 * u, h = 300 * u;
      const ImVec2 ca((pa.x + pb.x - w) * 0.5f, sz.y * 0.5f - h * 0.5f), cb(ca.x + w, ca.y + h);
      kit::Paper(d, ca, cb, u, false);
      kit::Spaced(d, f.typed, 18 * u, ImVec2(ca.x + 40 * u, ca.y + 34 * u), kit::kInkFaint,
                  exit ? TR("EXIT GAME") : TR("REDEPLOY"), 4 * u);
      Text(d, f.stencil, 54 * u, ImVec2(ca.x + 38 * u, ca.y + 64 * u), kit::kInk,
           exit ? TR("LEAVE THIS MATCH?") : TR("REDEPLOY NOW?"));
      kit::Wrapped(d, f.typed, 20 * u, ImVec2(ca.x + 40 * u, ca.y + 140 * u), kit::kInkSoft,
                   exit ? (pm_hosting_ ? TR("You go back to the main menu, and your custom match ends for everyone in it.")
                                       : TR("You go back to the main menu. Your score in this round stays with the server."))
                        : TR("Your soldier leaves the field and you pick a new spawn point. It counts as a death."),
                   w - 80 * u);
      const ImVec2 ya(ca.x + 40 * u, cb.y - 84 * u), yb(ca.x + 300 * u, cb.y - 30 * u);
      const ImVec2 na(ca.x + 330 * u, cb.y - 84 * u), nb(ca.x + 590 * u, cb.y - 30 * u);
      d->AddRectFilled(ya, yb, kit::kInk);
      d->AddRectFilled(na, nb, kit::kPaperDim);
      const float gy = kit::Glyph(d, PromptStyle(), kit::Button::kA, "Enter",
                                  ImVec2(ya.x + 14 * u, (ya.y + yb.y) * 0.5f), 30 * u);
      kit::Spaced(d, f.ui_bold, 26 * u, ImVec2(ya.x + 26 * u + gy, ya.y + 12 * u), kit::kStripText, TR("YES"), 3 * u);
      const float gn = kit::Glyph(d, PromptStyle(), kit::Button::kB, "Esc",
                                  ImVec2(na.x + 14 * u, (na.y + nb.y) * 0.5f), 30 * u);
      kit::Spaced(d, f.ui_bold, 26 * u, ImVec2(na.x + 26 * u + gn, na.y + 12 * u), kit::kInk, TR("NO"), 3 * u);
      const bool yes = in.accept || (ImGui::IsMouseHoveringRect(ya, yb) && ImGui::IsMouseClicked(ImGuiMouseButton_Left));
      const bool no = in.back || (ImGui::IsMouseHoveringRect(na, nb) && ImGui::IsMouseClicked(ImGuiMouseButton_Left));
      if (yes && clicked < 0) {
        REXLOG_INFO("BF pause: {} chosen (the game's own command)", exit ? "Exit Game" : "Suicide");
        pause_confirm_ = -1;
        if (exit) {
          Leave();
          return;
        }
        SuicideNow();
        open_ = false;
        return;
      }
      if (no) pause_confirm_ = -1;
    }
    // The prompts (the playtest stamp is the menu's own, top right).
    const float py = sz.y - 64 * u;
    float x = cx0;
    x += kit::Glyph(d, PromptStyle(), kit::Button::kA, "Enter", ImVec2(x, py), 34 * u) + 10 * u;
    x += kit::Spaced(d, f.ui_bold, 24 * u, ImVec2(x, py - 14 * u), kit::kKhakiText, TR("SELECT"), 3 * u) + 34 * u;
    x += kit::Glyph(d, PromptStyle(), kit::Button::kB, "Esc", ImVec2(x, py), 34 * u) + 10 * u;
    kit::Spaced(d, f.ui_bold, 24 * u, ImVec2(x, py - 14 * u), kit::kKhakiText,
                pause_confirm_ >= 0 || pause_focus_panel_ ? TR("BACK") : TR("RESUME"), 3 * u);
  }

  void RunPauseRow(int clicked) {
    const ListItem& it = kPauseItems[clicked];
    // BF's selection moves from where it is (BF keeps it between pauses, run origpause3) to the row.
    std::vector<std::pair<double, uint16_t>> presses = BfRowPresses(bf_cursor_, it.bf_row);
    if (it.does == Does::kNothing) {  // BF does nothing with it on PC, as on the original
      PressBfTimed(presses);
      return;
    }
    if (it.does == Does::kLeave) {  // the game's own Exit Game command (doExitLevel), not its rows pressed
      LeaveMatch();
      page_ = Page::kLeaving;
      leaving_at_ = MenuTime();
      return;
    }
    if (it.does == Does::kQuestion) {  // Suicide: the game's own command; the pause closes as the game's does
      SuicideNow();
      open_ = false;
      return;
    }
    // BF's own screen takes over with the real pad once the presses are done (ours stays over BF's list until
    // then, so its selection moving never shows); ours comes back when the player backs out to BF's list.
    PressBfTimed(presses);
    handing_over_ = clicked;
  }

  // While BF's own screen (from the main menu or the pause) has the real pad: B back to BF's list brings our list
  // back over it. Each A on a screen of BF's goes one screen deeper, each B one back. The scoreboard's B and the
  // Suicide question's A end the pause (BF goes back to the match), as does Start in the pause. Under pad_mutex_.
  void Passing(uint16_t pressed) {
    if (passing_ < 0) return;
    const Does does = (passing_main_ ? kMainItems : kPauseItems)[passing_].does;
    if ((pressed & kPadStart) && !passing_main_) {
      passing_ = -1;
    } else if (does == Does::kHelp) {
      // BF's Help & Options in the pause (runs pausehelp3 to pausehelp9; TekRantGaming, 9 Nov: going in and out was janky): its
      // list (Controls, Settings, How to Play) and the screens under it, where B goes back a screen, or in How to Play
      // a page (and Y leaves it). Where a B leads cannot be counted, so after each B or Y our list comes back only if
      // BF's pause list is then on screen (ReopenPause looks).
      if (pressed & (kPadB | 0x8000)) {
        reopen_at_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(450);
        reopen_check_ = true, reopen_tries_ = 0;
      }
    } else if (pressed & kPadB) {
      if (passing_depth_ > 0) --passing_depth_;
      else if (does == Does::kScreenThenGame) passing_ = -1;
      else if (does == Does::kScreenThenOk) passing_asked_ = true;  // BF's question; its OK goes back
      else reopen_at_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(350);
    } else if (pressed & kPadA) {
      if (does == Does::kQuestion) passing_ = -1;
      else if (does == Does::kScreenThenOk && passing_asked_) {
        reopen_at_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(600);
      } else if (does == Does::kScreen || does == Does::kScreenThenOk) ++passing_depth_;
    }
  }
  void ReopenPause() {
    std::lock_guard<std::mutex> lock(pad_mutex_);
    if (passing_ < 0 || reopen_at_ == std::chrono::steady_clock::time_point{} ||
        std::chrono::steady_clock::now() < reopen_at_)
      return;
    // In a match, only while BF's own pause is still up (its menu signal): a B that resumed the game instead leaves
    // ours closed (it sat over the match, TekRantGaming, 9 Nov).
    if (!passing_main_ && SecondsSinceGameMenuSignal() > 2.5) {
      REXLOG_INFO("BF pause: BF's own pause is closed: ours stays closed");
      passing_ = -1, reopen_at_ = {};
      return;
    }
    // Where it is not known that BF's pause list is back (Help & Options), a look at the screen: not yet, wait for the
    // player's next B.
    if (reopen_check_) {
      if (!BfListShotShowing(1, kPauseItems[passing_].bf_row)) {
        // BF's list fades in: looked at again three times, 0.4 s apart.
        if (++reopen_tries_ < 4) reopen_at_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(400);
        else reopen_check_ = false, reopen_at_ = {};
        return;
      }
      reopen_check_ = false;
    }
    if (passing_main_) page_ = Page::kMain, row_ = passing_;
    else page_ = Page::kPause, pause_row_ = passing_, pause_focus_panel_ = false, pause_opened_at_ = MenuTime();
    passing_ = -1, reopen_at_ = {};
    pad_ = {};
    open_ = true;
  }

  // A custom map the joined server plays that this game could not have or build (custom_maps.cpp: no copy here and the
  // server's host did not give it, or the map is refused here). A stand in level loads in its place, since a load
  // without the level's archive crashes the game (run me152); the game leaves as soon as it is loaded (LeaveWhenLoaded:
  // no Loading complete, no spawn), our Leaving page over it, and back at the menu a notice names the map and says why.
  // At a join and at a map change in a match alike.
  ServerNotice map_notice_;
  bool map_leaving_ = false;
  void MissingMapTick() {
    const maps::MissingMapNote m = maps::TakeMissingMap();
    if (!m.folder.empty()) {  // ours: a level that this PC makes, and could not (made_maps.inc)
      const std::string title = LevelTitle(m.folder), why = LevelWords(LevelTrouble(m.folder));
      map_notice_.kind = "level", map_notice_.title = TR("Map not available");
      map_notice_.text = bf::reborn::rush::map_of(m.folder) ? TRF("This match plays Rush on {}. {} Your game left the match.", title, why)
                                                            : TRF("This match plays {}. {} Your game left the match.", title, why);
      map_leaving_ = true;
      REXLOG_INFO("BF join: {} cannot be played here: leaving once its stand in is loaded", m.folder);
      LeaveWhenLoaded();
    } else if (!m.id.empty()) {
      // The map's name as the server list has it (the joined server's map now, else the one joined for); one of the
      // game's own maps there is the list's last answer from before a map change: then the map's id.
      std::string title;
      if (!joined_gid_.empty())
        for (const ServerInfo& sv : list_.servers())
          if (sv.gid == joined_gid_) title = sv.map;
      if (title.empty()) title = joining_map_;
      if (title.empty() || MapIndexOf(title) >= 0) title = m.id;
      map_notice_.kind = "map";
      map_notice_.title = TR("Map not available");
      map_notice_.text = TRF("This match plays the custom map {}. {} Your game left the match.", title, m.reason);
      map_leaving_ = true;
      REXLOG_INFO("BF join: the custom map {} ({}) cannot be played here: leaving once its stand in is loaded", title, m.id);
      LeaveWhenLoaded();
    }
    if (map_notice_.text.empty()) return;
    const int stage = MenuDriverStage();
    // Our Leaving page at once, over the stand in's loading screen: the server often ends the connection during that
    // load (run cm4: reason 4, 1 s into it), and the game's own Kicked notice that follows is covered (the driver's A
    // dismisses it) rather than shown to the player.
    if (map_leaving_ && (stage == 4 || stage == 5 || stage == 7)) {
      map_leaving_ = false;
      open_ = true, page_ = Page::kLeaving, leaving_at_ = MenuTime(), lost_ = false;
    }
    // Back at the game's menu (Show put our main menu up): the notice over it. The server may end the connection
    // during the stand in's load (run cm2: reason 4, before the level was loaded): back at the menu all the same.
    if (stage == 2 && open_ && page_ == Page::kMain) {
      const ServerNotice n = map_notice_;
      map_notice_ = {}, map_leaving_ = false;
      ShowNotice(n, joining_);
    }
  }

  void Leave() {
    page_ = Page::kLeaving;
    leaving_at_ = MenuTime();
    LeaveMatch();
  }

  // BF's "Connecting" box: paper with a black heading and its turning arrow, on a plain backdrop (BF's own screens
  // change underneath while the driver walks them).
  void BfNotice(ImDrawList* d, ImGuiIO& io, const std::string& title, const std::string& line, bool spinner) {
    const ImVec2 sz = io.DisplaySize;
    const float s = io_scale_;
    d->AddRectFilled(ImVec2(0, 0), sz, IM_COL32(44, 54, 64, 255));
    const ImVec2 a(sz.x * 0.306f, sz.y * 0.36f), b(sz.x * 0.697f, sz.y * 0.62f);
    d->AddRectFilled(ImVec2(a.x + 5, a.y + 7), ImVec2(b.x + 5, b.y + 7), IM_COL32(0, 0, 0, 70));
    d->AddRectFilled(a, b, kBfPaper);
    Text(d, g_fonts.bf, 34 * s, ImVec2(a.x + 18 * s, a.y + 6 * s), kBfInk, Upper(title));
    Text(d, g_fonts.bf_med, 26 * s, ImVec2(a.x + 18 * s, a.y + 64 * s), IM_COL32(50, 50, 48, 255), Upper(line));
    if (spinner) {  // BF's turning arrow, bottom right
      const ImVec2 c(b.x - 52 * s, b.y - 52 * s);
      const float r = 26 * s, t = float(MenuTime()) * 4.0f;
      d->PathArcTo(c, r, t, t + 5.0f, 32);
      d->PathStroke(IM_COL32(70, 70, 68, 255), 0, 6 * s);
      const ImVec2 tip(c.x + std::cos(t + 5.0f) * r, c.y + std::sin(t + 5.0f) * r);
      d->AddCircleFilled(tip, 7 * s, IM_COL32(70, 70, 68, 255));
    }
  }

  bool joined_from_start_ = false;  // the join began before the game had signed in (a server picked on Home)
  double joining_load_at_ = -1;     // when the joined level's load began (our page waits for its loading screen)
  double stored_hold_at_ = -1;      // when a join began to wait for the stored pipelines (StoredSetHoldsJoin)
  bool stored_hold_over_ = false;   // that wait reached its limit once: never again this run

  // The map a join or a match is on, by its title, as MainBackdrop's index (-1: not one of the four).
  static int MapIndexOf(const std::string& title) {
    for (int i = 0; i < kPmMaps; ++i)  // ours: Custom Match's list, Rush's sea map with it
      if (title == kPmMapTitles[size_t(i)]) return i;
    return -1;
  }

  // Ours: a map's name in the player's language. A custom map keeps the one that its maker gave it.
  static std::string MapShown(const std::string& title) { return MapIndexOf(title) >= 0 ? std::string(lang::T(title)) : title; }

  // Joining and leaving a match as the main menu is drawn (13 Nov 2026: "this screen also needs to follow the same
  // theming"): the menu's backdrop and chrome, the dark rail at the left with the caption, the heading in the game's
  // own lettering and the steps as its rows (the one under way on paper with the red tab and a turning marker), and
  // at the right the map's picture over a paper band. Opaque, so the game's own screens changing underneath never
  // show. Sizes are the Stage's (720 lines).
  void TransitPage(ImDrawList* d, ImGuiIO& io, int map, const std::string& caption, const std::string& heading,
                   const std::string& sub, const std::vector<std::string>& steps, int at, const std::string& error) {
    const Stage st = StageOf(io);
    const kit::Fonts& f = kit::GetFonts();
    MenuBackdrop(d, io.DisplaySize, st);
    bool online_ok = false;
    const std::string status = OnlineStatus(online_ok);
    MenuChrome(d, io, st, status, online_ok);
    MenuFoot(d, st);
    // ---- the rail: the caption, the heading, the steps
    const ImVec2 ra = st.P(48, 93), rb = st.P(400, 620);
    kit::Rail(d, ra, rb, st.u, IM_COL32(13, 15, 11, 204));  // the new UI: dark film glass
    if (!kit::kNewUi) d->AddRect(ra, rb, IM_COL32(241, 234, 211, 30), 0, 0, 1.0f);
    kit::ChristmasTop(d, ra, rb, st.u, true);  // the season's snow and lights (nothing out of season)
    kit::Spaced(d, f.typed, st(8), ImVec2(ra.x + st(24), ra.y + st(18)), kit::kKhakiDim, Upper(caption), st(2));
    // The heading at its size, smaller when it would not fit the rail (a long server name as the heading).
    float hs = st(26);
    const float room = rb.x - ra.x - st(48);
    while (hs > st(13) && kit::GameTextWidth(kit::GameFont::kHeadline, hs, Upper(heading)) > room) hs -= st(1);
    kit::GameText(d, kit::GameFont::kHeadline, hs, ImVec2(ra.x + st(24), ra.y + st(32) + (st(26) - hs) * 0.5f), kit::kCream,
                  Upper(heading));
    d->AddRectFilled(ImVec2(ra.x, ra.y + st(76)), ImVec2(rb.x, ra.y + st(77)), IM_COL32(241, 234, 211, 30));
    const float h = st(41);
    for (size_t i = 0; i < steps.size(); ++i) {
      const ImVec2 r0(ra.x, ra.y + st(77) + h * float(i)), r1(rb.x, r0.y + h);
      const bool done = int(i) < at, now = int(i) == at && error.empty();
      if (now) {
        kit::PaperArt(d, r0, r1);
        d->AddRectFilled(r0, ImVec2(r0.x + st(5), r1.y), kit::kStamp);
      }
      d->AddRectFilled(ImVec2(r0.x, r1.y - 1), ImVec2(r1.x, r1.y), IM_COL32(241, 234, 211, 20));
      const ImVec2 c(r0.x + st(30), r0.y + h * 0.5f);
      if (done) d->AddCircleFilled(c, st(5), kit::kGreenBright);
      else d->AddCircle(c, st(5), now ? kit::kInk : kit::kKhakiDim, 0, st(1.5f));
      if (now) {  // a turning arc over the step under way
        const float a0 = float(MenuTime()) * 5.0f;
        d->PathArcTo(c, st(9), a0, a0 + 2.2f, 16);
        d->PathStroke(kit::kStamp, 0, st(2));
      }
      float cap = st(16);
      const std::string label = Upper(steps[i]);
      while (cap > st(10) && kit::GameTextWidth(kit::GameFont::kHeadlineMedium, cap, label) > rb.x - r0.x - st(70)) cap -= st(1);
      kit::GameText(d, kit::GameFont::kHeadlineMedium, cap, ImVec2(r0.x + st(52), r0.y + (h - cap) * 0.5f),
                    now ? kit::kInk : done ? kit::kKhaki : kit::kKhakiDim, label);
    }
    // ---- the picture card at the right: the map from the air, the paper band under it
    static constexpr auto& kMapTitles = kPmMapTitles;
    const ImVec2 ha = st.P(427, 93), hb = st.P(1232, 380);
    const ImVec2 band(ha.x, hb.y - st(110));
    d->PushClipRect(ha, hb, true);
    MapPicture(d, st.u * 1.5f, ha, ImVec2(hb.x, band.y), map >= 0 && map < kPmMaps ? kMapTitles[size_t(map)] : "Wake Island");
    d->PopClipRect();
    kit::PaperArt(d, band, hb);
    kit::Spaced(d, f.typed, st(9), ImVec2(band.x + st(20), band.y + st(14)), kit::kInkSection, Upper(caption), st(2));
    float bs = st(26);
    while (bs > st(13) && kit::GameTextWidth(kit::GameFont::kHeadline, bs, Upper(heading)) > hb.x - band.x - st(40)) bs -= st(1);
    kit::GameText(d, kit::GameFont::kHeadline, bs, ImVec2(band.x + st(20), band.y + st(29)), kit::kInk, Upper(heading));
    kit::Wrapped(d, f.ui, st(11.5f), ImVec2(band.x + st(20), band.y + st(66)), error.empty() ? kit::kInkFaint : kit::kRed,
                 error.empty() ? sub : error, hb.x - band.x - st(40));
    if (!error.empty()) {  // the callers act on B; the strip shows it (a click on it is not taken here)
      Input none;
      std::vector<Cue> cues = {{kit::Button::kB, TR("BACK")}};
      Prompts(d, st, st.P(48, 662), cues, none, 15);
    }
  }

  void LeavingPage(ImDrawList* d, float s, ImGuiIO& io) {
    (void)s;
    // Still in the match after 30 s (the walk takes about 17): BF's Exit Game did not go through; back to the match.
    // A map that could not be had: the page opens as its stand in starts loading, so the load's time on top.
    const double give_up = map_notice_.text.empty() ? 30 : 90;
    if (MenuDriverStage() == 5 && MenuTime() - leaving_at_ > give_up) open_ = false, page_ = Page::kMain;
    if (FitOn()) return;  // ours: its own pictures are over this
    const int map = MapIndexOf(joining_map_);
    // Ours: one loading screen from the end of the match to the main menu (loading_page.inc).
    if (!bf::reborn::split_screen::second()) {
      Input in;
      load_told_ = lost_ ? TR("The connection to the server was lost") : !map_notice_.text.empty() ? TR("The map could not be loaded") : "";
      LoadingPage(d, io, 1, in, !load_told_.empty() ? load_told_ : tutorial_ ? TR("Leaving the tutorial") : MenuDriverStage() == 5 ? TR("Leaving the match") : TR("Preparing the main menu"));
      return;
    }
    if (lost_) {
      TransitPage(d, io, map, TR("The connection to the server was lost"), TR("Disconnected"), joining_,
                  {TR("Back to the main menu")}, 0, "");
      return;
    }
    if (!map_notice_.text.empty()) {  // MissingMapTick: the map could not be had
      TransitPage(d, io, map, TR("The map could not be loaded"), TR("Leaving the match"), joining_,
                  {TR("Leaving the server"), TR("Back to the main menu")}, MenuDriverStage() == 5 ? 0 : 1, "");
      return;
    }
    if (tutorial_) {  // the game's tutorial: its training ground, no server
      TransitPage(d, io, map, TR("Exit game"), TR("Leaving the tutorial"), "", {TR("Leaving the training ground"), TR("Back to the main menu")},
                  MenuDriverStage() == 5 ? 0 : 1, "");
      return;
    }
    const bool two = bf::reborn::split_screen::second();  // ours: this player has no main menu
    TransitPage(d, io, map, TR("Exit game"), TR("Leaving the match"), joining_, {TR("Leaving the server"), two ? TR("Back to player 1") : TR("Back to the main menu")},
                MenuDriverStage() == 5 ? 0 : 1, "");
  }

  void JoiningPage(ImDrawList* d, float s, ImGuiIO& io, const Input& in) {
    (void)s;
    const int stage = MenuDriverStage();
    // The steps of a join: the game's hidden start and sign in first when it was not running yet (a server picked on
    // Home), then connecting, the server's own join, and the map's load.
    std::vector<std::string> steps;
    if (JoinScreenOn()) return JoiningScreen(d, io, in);
    if (queue_popup_) {  // in a full server's queue (QueuePopup over this page): the wait is the first step
      TransitPage(d, io, MapIndexOf(joining_map_), TR("Waiting for a place"), joining_map_.empty() ? "Battlefield 1943" : joining_map_,
                  joining_, {TR("Waiting for a place"), TR("Connecting"), TR("Joining the server"),
                             joining_map_.empty() ? TR("Loading the map") : TRF("Loading {}", joining_map_)}, 0, "");
      return;
    }
    const bool starting = joined_from_start_;
    if (starting) steps.push_back(TR("Starting the game"));
    steps.push_back(TR("Connecting"));
    steps.push_back(TR("Joining the server"));
    steps.push_back(joining_map_.empty() ? TR("Loading the map") : TRF("Loading {}", joining_map_));
    const int base = starting ? 1 : 0;
    const int at = stage < 2 ? 0 : stage == 5 ? base + 2 : stage == 4 ? base + 1 : base;
    if (tutorial_) {  // the game's tutorial: no server, its training level only
      TransitPage(d, io, 0, failed_ ? TR("The tutorial did not start") : TR("Training"), "Wake Island", TR("The game's tutorial"),
                  {TR("Loading the training ground")}, 0, failed_ ? TR("The training level did not load.") : "");
      if (failed_ && in.back) page_ = Page::kHelp, help_row_ = 0, tutorial_ = false, bf1943::DropFailedJoin();
      return;
    }
    TransitPage(d, io, MapIndexOf(joining_map_), failed_ ? TR("The join did not go through") : TR("Joining"),
                joining_map_.empty() ? "Battlefield 1943" : joining_map_, joining_, steps, at,
                !failed_ ? std::string() : !join_error_.empty() ? join_error_ : std::string(TR("Could not join the server. It may be full, or it stopped.")));
    if (failed_ && in.back) page_ = Page::kMain, row_ = 1, bf1943::DropFailedJoin();
  }

#include "game_menu_launcher.inc"
#include "game_menu_keys.inc"  // the on screen keyboard (the searches)
#include "game_menu_language.inc"  // the first start's language page (flag cards on the paper)
#include "game_menu_clan.inc"
#include "game_menu_account.inc"  // the soldier name page (P2: one page and a briefing)
#include "game_menu_home.inc"
#include <bf/reborn/menu/split_screen_page.inc>  // ours: two players on this PC
#include <bf/reborn/menu/menu_scene_page.inc>    // ours: the main menu's live picture
#include <bf/reborn/menu/loading_page.inc>       // ours: the pictures before it
#include <bf/reborn/menu/join_page.inc>          // ours: the screen of a join
#include <bf/reborn/menu/made_maps.inc>          // ours: the maps that this PC makes for itself
#include <bf/reborn/menu/preset_test.inc>        // ours: the settings tried out in the battle
#include <bf/reborn/menu/setup_page.inc>         // ours: the first start
#include "game_menu_news.inc"
#include "game_menu_tutorial.inc"  // the first start's video tutorial (the news' video player)
#include "game_menu_report.inc"  // Report an issue, the form that files on GitHub
#include "game_menu_browser.inc"
#include "game_menu_browser_new.inc"  // the unified server browser (the new UI)
#include "game_menu_benchmark.inc"  // the Benchmark's page and its results (docs/BENCHMARK.md)
  // ours: no page between Quick Play and its server any more (TekRantGaming, 29 Dec 2026: "just make it so that Quick
  // Play loads you into the most populated server by players at the time").
  void OpenModes(bool quick) { quick ? QuickPlay() : OpenBrowser(); }
  bool ChristmasCardShown() {  // a listed server runs the Christmas event
    for (const ServerInfo& sv : list_.servers())
      if (sv.christmas) return true;
    return false;
  }
#include "game_menu_career.inc"  // the Classic and Reborn careers: Stats, Medals, old stats
#include "game_menu_progress.inc"  // Leaderboards, Achievements
#include "game_menu_controls.inc"  // Settings > Controls by device: the choice, each device's rows and drawings
#include "game_menu_settings.inc"
#include <bf/reborn/menu/graphics_page.inc>       // ours: Display and Graphics as one list
#include <bf/reborn/menu/custom_match_page.inc>   // ours: Custom Match as one list
#include <bf/reborn/menu/offline_page.inc>        // ours: Offline with Bots
#include <bf/reborn/menu/extras_page.inc>         // ours: EXTRAS, the bonus disc
#include <bf/reborn/menu/extras_gallery.inc>
#include <bf/reborn/menu/extras_music.inc>
#include "game_menu_setup.inc"
#include "game_menu_voiceover.inc"  // the first start's narrator: a line per screen, the music under it
#include "game_menu_map.inc"
#include "game_menu_pause.inc"

  // Which device the prompts show (King Kong's rules): a controller's press, or a key, a click, the wheel or the
  // mouse moving on two frames in a row.
  void TrackDevice(ImGuiIO& io, bool pad_pressed, const Input& key) {
    const bool key_used = key.up || key.down || key.left || key.right || key.accept || key.back || key.prev_tab ||
                          key.next_tab || key.x || key.y || key.start || key.view || io.InputQueueCharacters.Size > 0;
    const bool moving = io.MouseDelta.x != 0 || io.MouseDelta.y != 0;
    mouse_frames_ = moving ? mouse_frames_ + 1 : 0;
    const bool clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right) ||
                         io.MouseWheel != 0;
    const bool mouse_used = mouse_frames_ >= 2 || clicked;  // the hover follows the mouse from here
    // The device takes a real move (TekRantGaming, 17 Dec 2026: the switch notice and the controller's rumble follow
    // it, so a nudge of the desk must not take the controller's place): 16 units of the menus' stage (1280 x 720) in a
    // quarter of a second, or a click or the wheel.
    const double now = MenuTime();
    if (now - mouse_window_ > 0.25) mouse_window_ = now, mouse_travel_ = 0;
    if (moving) mouse_travel_ += std::fabs(io.MouseDelta.x) + std::fabs(io.MouseDelta.y);
    const bool mouse_device =
        clicked || (mouse_frames_ >= 2 && mouse_travel_ >= 16.0f * std::max(1.0f, io.DisplaySize.y / 720.0f));
    // Any input: the launcher's pages leave their idle frame rate (LauncherIdle, frame_rate.cpp's bf_menu_idle_fps).
    if (key_used || pad_pressed || io.MouseDelta.x != 0 || io.MouseDelta.y != 0 || io.MouseWheel != 0 ||
        ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
      last_input_ms_.store(SteadyMs(), std::memory_order_relaxed);
      bf::reborn::resting_menu::touched();  // ours: a test's own input, too
    }
    if (mouse_used) mouse_last_ = true;
    if (key_used || pad_pressed) mouse_last_ = false;
    const Device was = device_.load(std::memory_order_relaxed);
    Device to = was;
    if (key_used || mouse_device) to = Device::kKeyboard;
    if (pad_pressed) to = Device::kPad;
    if (key_used || mouse_device || pad_pressed) input_device::Note(to == Device::kKeyboard);
    if (pad_pressed) bf::reborn::pointer::controller_used();  // ours: the mouse's arrow goes
    if (to == was) return;
    device_.store(to, std::memory_order_relaxed);
    REXLOG_INFO("BF launcher: prompts now the {}'s", to == Device::kPad ? "controller" : "keyboard and mouse");
  }
  // One press per action across the controller and the keyboard: Steam's desktop layout types keys for a controller,
  // so the same action from the other device within 0.25 s is the same press (King Kong's rule).
  // 17 Dec 2026 (TekRantGaming: "the controller functionality in the server browser is maintained extremely well, as
  // the game's primarily played with a controller"): a direction held on the controller repeats, as a held arrow key
  // does (after 0.38 s, then 13 a second), so a long list is walked without a press per row; LT and RT, pressed
  // past half, are a page up and down. Called with pad_mutex_ held.
  void PadRepeat(Input& pad) {
    const double now = MenuTime();
    bool Input::*dirs[4] = {&Input::up, &Input::down, &Input::left, &Input::right};
    for (int k = 0; k < 4; ++k) {
      if (!open_ || !(last_pad_ & (1u << k))) {
        hold_since_[k] = 0;
        continue;
      }
      if (hold_since_[k] == 0) {
        hold_since_[k] = now, hold_next_[k] = now + 0.38;
        continue;
      }
      if (now >= hold_next_[k]) pad.*dirs[k] = true, hold_next_[k] = now + 0.075;
    }
    const bool fresh = std::chrono::steady_clock::now() - raw_pad_at_ < std::chrono::milliseconds(500);
    const bool lt = fresh && raw_pad_.lt > 128, rt = fresh && raw_pad_.rt > 128;
    if (lt && !trigger_held_[0]) pad.page_up = true, pad_pressed_ = true;
    if (rt && !trigger_held_[1]) pad.page_down = true, pad_pressed_ = true;
    trigger_held_[0] = lt, trigger_held_[1] = rt;
  }

  Input MergeInput(const Input& pad, const Input& key) {
    const double now = MenuTime();
    Input out;
    int i = 0;
    for (bool Input::*m : {&Input::up, &Input::down, &Input::left, &Input::right, &Input::accept, &Input::back,
                           &Input::prev_tab, &Input::next_tab, &Input::x, &Input::y, &Input::start, &Input::view,
                           &Input::page_up, &Input::page_down}) {
      bool p = pad.*m, k = key.*m;
      if (p) pad_at_[i] = now;
      if (k && now - pad_at_[i] < 0.25) k = false;
      if (p && !k && key_at_[i] > 0 && now - key_at_[i] < 0.25) p = false;
      if (k) key_at_[i] = now;
      out.*m = p || k;
      if (m == &Input::accept) accept_from_key_ = k && !p;  // the name page: Enter saves, the pad's A edits
      ++i;
    }
    return out;
  }
  bool LauncherPage(Page p) const {
    switch (p) {
      case Page::kIntro: case Page::kLanguage: case Page::kSetup: case Page::kName: case Page::kShaders: case Page::kSetupSettings: case Page::kPrompts:
      case Page::kVoice: case Page::kAllSet: case Page::kHome: case Page::kProjects: case Page::kReport:
      case Page::kStarting: case Page::kUpdate: case Page::kEditorHome: return true;
      case Page::kSettings: return from_home_;
      default: return false;
    }
  }
  // Stats, Medals, old stats and Leaderboards: every button has its own use there (Start is not A).
  static bool CareerPage(Page p) { return p == Page::kStats || p == Page::kMedals || p == Page::kOldStats || p == Page::kLeaderboards; }
  // Every frame: whether BF may sign in behind the launcher (a name chosen, and the backend's answer to it in).
  void UpdateWalk(ImGuiIO& io) {
    if (name_ready_at_ > 0) {
      const bool late = MenuTime() - name_ready_at_ > 3.0;
      if (PollNameCheck(late) || late) name_ready_at_ = 0;
    }
    // Protect your name: the name check's answer (signed in for the protected name, with the account's progress to take
    // back; or the name is another player's), and a claim or recovery done on the name page.
    if (const AccountNews news = TakeAccountNews(); news.any) {
      acct_online_ = news.protected_name ? 1 : news.team_name ? 3 : news.other_owner ? 2 : 0;
      // A team owner (server/plasma.py TEAM_OWNERS) signed in under another of their names: the account follows it.
      const std::string chosen = settings_.Get("player_name", ""), acct = settings_.Get("account_name", "");
      const auto same = [](const std::string& x, const std::string& y) {
        return x.size() == y.size() && std::equal(x.begin(), x.end(), y.begin(), [](char p, char q) {
                 return std::tolower(static_cast<unsigned char>(p)) == std::tolower(static_cast<unsigned char>(q));
               });
      };
      if (news.protected_name && same(news.name, chosen) && !same(acct, chosen) &&
          !settings_.Get("account_code", "").empty()) {
        settings_.values["account_name"] = chosen;
        settings_.Save();
        SetAccount(settings_.Get("account_code", ""), chosen);
        REXLOG_INFO("BF account: the protected name is now {} (one of the account's team names)", chosen);
      }
      if (!news.progress.empty()) TakeBackProgress(news.progress, "the name check");
    }
    ApplyAccountResult();
    // The map editor app asks no name (its match is this PC's own): the game signs in under the one it was given.
    const bool named = settings_.Get("player_name_chosen", "") == "1" || bf1943::EditorApp();
    // With the launcher before the game, the game started from it (Play, or a server picked on Home) boots hidden
    // behind our pages and signs in by itself (TekRantGaming, 10 Nov 2026: our startup videos in place of the game's own
    // startup, a join straight into the server; it replaces the 7 Nov rule of the player pressing Start on its title).
    // The map editor app signs in only to its own private match's backend (BF_BACKEND_PORTS, set when the match is
    // started): its game started early to prepare shaders walked into signing in to 127.0.0.1's usual backend ports,
    // which on a PC that runs a real backend (a server host) is that backend.
    const char* own_ports = std::getenv("BF_BACKEND_PORTS");
    const bool editor_backend = !bf1943::EditorApp() || (own_ports && *own_ports);
    LauncherWalks().store((!launcher_first_ || started_from_launcher_) && !SkipLauncher() && named && name_ready_at_ == 0 &&
                              editor_backend,
                          std::memory_order_relaxed);
    if (!awards_sent_at_start_ && named && NameProtected() && REX_KERNEL_STATE() && !REX_KERNEL_STATE()->achievements().ListAchievements().empty()) {
      awards_sent_at_start_ = true;
      SendAwards("the start");
    }
    // The totals this PC counted by itself until 0.4.8.13 (stat.<label>, match_seconds): the careers are the servers' now,
    // and everything started again with it (docs/STATS.md). Taken out of the settings file once, a copy kept beside it.
    if (settings_.Get("career_begun", "") != "1") {
      std::string kept;
      const size_t gone = std::erase_if(settings_.values, [&](const auto& kv) {
        const bool old = kv.first.rfind("stat.", 0) == 0 || kv.first == "match_seconds" || kv.first == "rank" || kv.first == "test_progression";
        if (old) kept += kv.first + " = " + kv.second + "\n";
        return old;
      });
      if (gone) std::ofstream(UserDir() / "stats-before-0.4.8.13.txt", std::ios::binary) << kept;
      settings_.values["career_begun"] = "1";
      settings_.Save();
      REXLOG_INFO("BF career: {} old totals of this PC taken out", gone);
    }
    // The HUD's score events (auto_join.cpp TakeScoreEvents), for this match's score.
    if (MenuTime() - stats_taken_at_ > 10) {
      stats_taken_at_ = MenuTime();
      for (const auto& [label, v] : TakeScoreEvents()) match_score_ += v.second;
    }
    // The match score for the pause's Scoreboard: reset as each match begins, sent every 10 s while in it.
    {
      static int last_stage = -1;
      const int stage = MenuDriverStage();
      if (stage == 5 && last_stage != 5) match_score_ = 0, match_began_ = MenuTime();
      last_stage = stage;
      static uint64_t level = 0;  // "Medals this round" (the pause) starts again with each map
      if (const uint64_t now = LevelLoadCount(); now != level) level = now, round_medals::Clear();
      if (stage == 5 && !joined_gid_.empty() && MenuTime() - match_score_sent_at_ > 10) {
        match_score_sent_at_ = MenuTime();
        std::string name;
        for (char c : settings_.Get("player_name", ""))
          if (std::isalnum(static_cast<unsigned char>(c)) || c == ' ' || c == '_') name += c;
        if (!name.empty()) {
          const std::string req = fmt::format("{{\"op\": \"match_score\", \"gid\": \"{}\", \"name\": \"{}\", \"score\": {:.0f}}}",
                                              joined_gid_, name, match_score_);
          std::thread([req] {
            std::string reply;
            RegistryRequest(req, reply);
          }).detach();
        }
      }
    }
    // Clan tags (clan_tags.h): the tags of this server's players every 10 s, and this player's own sent again.
    if (MenuDriverStage() == 5 && !joined_gid_.empty()) clan::MatchTick(joined_gid_, PlayerName(), OnlinePlayerId());
  }

  // ---- the launcher's state (game_menu_launcher.inc)
  enum class Device { kPad, kKeyboard };
  std::atomic<Device> device_{Device::kPad};  // the UI thread (TrackDevice) and the game's pad reads (NoteMatchDevice)
  std::atomic<bool> foot_flip_y_{false}, foot_southpaw_{false};  // ours: the game's own Invert camera and layout on foot
  std::atomic<bool> game_flip_y_{false};      // GameFlipY: the game's own Vertical look, for the pad hook's thread
  int mouse_frames_ = 0;
  double mouse_window_ = 0;  // TrackDevice: the quarter second the mouse's travel counts in
  float mouse_travel_ = 0;
  // The mouse moved or clicked after the last key or controller press (TrackDevice): a pointer left resting over a
  // list is not the player's choice (the server browser's scrolling names).
  bool mouse_last_ = false;
  std::atomic<int64_t> last_input_ms_{SteadyMs()};  // the last key, mouse or controller input (IdleFor)
  bool launcher_idling_ = false;                    // PaceLauncher
  std::chrono::steady_clock::time_point launcher_next_{};
  double pad_at_[14] = {}, key_at_[14] = {};
  double hold_since_[4] = {}, hold_next_[4] = {};  // the controller's held directions (PadRepeat)
  bool trigger_held_[2] = {};
  bool pad_pressed_ = false;  // pad_mutex_
  bool release_click_ = false;  // a test's click: the button goes up a frame later
  // A scripted test run's mouse (BF_DEV_SCRIPTED): this frame's place, the next frame's, the last frame's.
  ImVec2 script_mouse_{-FLT_MAX, -FLT_MAX}, script_mouse_to_{-FLT_MAX, -FLT_MAX}, script_mouse_was_{-FLT_MAX, -FLT_MAX};
  Input test_key_;            // pad_mutex_: the tests' key presses (BF_MENU_STEPS key/...)
  std::string logged_page_;
  bool setup_active_ = false, from_home_ = false, skip_popup_ = false, quit_popup_ = false, files_help_ = false;
  bool steam_added_ = false, signed_in_once_ = false, name_setup_ = false, name_keys_ = false;
  bool name_required_ = false;  // the saved name was refused (profanity): the name page has no Back until a new one
  std::atomic<bool> send_game_settings_{false};  // Show: the game's own options to send (SendGameSettings)
  int setup_tab_ = 0, prompts_row_ = 0, popup_row_ = 0, home_row_ = 0, project_ = 0, files_card_ = 0, allset_row_ = 0;
  double settle_until_ = 0, next_page_at_ = 0, starting_at_ = 0, shader_started_ = -1, name_ready_at_ = 0;
  bool setup_skip_ask_ = false;  // the setup's name saved: the rest of the setup, or straight to the menu (SetupSkipPage)
  uint32_t shader_started_done_ = 0;
  double update_checked_at_ = 0;  // the start's check is CreateGameMenu's
  double menu_shown_at_ = -100;   // the main menu's last frame: a gap is an arrival (UpdateOnMenu)
  int update_retries_ = 0;        // checks made again by themselves after one without an answer (this run)
  double update_tried_at_ = -1e9; // the last of them
  // The version gate's pop-up (AskToUpdate): the version the server needs, the server that refused, and where Update
  // now goes back to when nothing could be installed.
  bool update_popup_ = false;
  bool update_own_match_ = false;  // the match refused is the one our own Host online runs: Host offline offered
  std::string update_needs_, update_server_;
  // What's new after an update (changelog.h): waiting for the main menu and this version's shaders; open; listing
  // every version; the version run before (empty: not known); how far the notes are scrolled.
  bool whats_new_pending_ = false, whats_new_open_ = false, whats_new_all_ = false;
  std::string whats_new_from_;
  float whats_new_scroll_ = 0;
  // 0.4.6.3: a newer release found (TekRantGaming, 14 Nov 2026): the pop-up that says so (NewVersionPopup), the
  // version it was shown for (once a run), and the version the player cancelled (no automatic install of it this run).
  bool new_version_popup_ = false;
  std::string new_version_shown_, new_version_declined_;
  bool update_asked_ = false;     // Update now was chosen: the update page shows the check and the download too
  bool relaunched_ = false;
  static constexpr int kNameMax = 15;
  std::string name_text_, name_error_, name_saved_;
  int name_key_ = 10;
  bool typed_logged_ = false;
  bool accept_from_key_ = false;
  double applied_hz_ = 0;
  std::chrono::steady_clock::time_point next_refresh_check_{};
  std::string applied_rate_;        // the frame rate it last applied  // this frame's accept was the keyboard's Enter (MergeInput)
  bool name_caps_ = true;
  Page name_from_ = Page::kHome;
  // Protect your name (the name page; game_menu_launcher.inc): a claim or a recovery on a worker, its outcome applied
  // here; the code field (the name field holds a recovery code while code_mode_).
  struct AccountResult {
    bool ready = false, recover = false, answered = false, ok = false;
    std::string why, name, code, progress;
  };
  std::mutex acct_mutex_;
  AccountResult acct_result_;
  std::atomic<bool> acct_busy_{false};
  std::string acct_message_;
  bool acct_message_bad_ = false, acct_show_code_ = false, code_mode_ = false;
  int acct_online_ = 0;  // from this start's name check: 1 signed in for the protected name, 2 another player's name,
                         // 3 a name kept for the team

  Settings settings_;
  std::function<void(bool)> fullscreen_;
  std::function<void()> quit_;
  ServerList list_;
  std::atomic<bool> open_{false};
  Page page_ = Page::kMain;
  int row_ = 0;
  bool failed_ = false, auto_joined_ = false, from_pause_ = false, lost_ = false;
  double leaving_at_ = 0;
  std::string joining_, joining_map_;
  std::string pending_;  // a join picked while the game was still starting
  bool servers_from_home_ = false;  // the server browser opened from Home (before the game): B goes back there
  std::string joined_gid_;          // the server joined last (Join)
  double reserved_at_ = -1000;      // when the backend last kept a server for this game (Join)
  double match_score_ = 0;          // this match's score so far (the HUD's score events since it began)
  double match_score_sent_at_ = 0;
  double stats_taken_at_ = 0;       // the score events last taken (UpdateWalk)
  bool started_from_launcher_ = false;  // the game started from our launcher (Play, a server on Home): it signs in hidden
  ShaderProgressFn shader_progress_ = nullptr;
  enum Sub { kSubNone, kSubRemap, kSubKeys, kSubGfxImage, kSubGfxLighting, kSubGfxEffects, kSubGfxAdvanced };
  static bool GfxSub(int sub) { return sub >= kSubGfxImage && sub < kSubGfxImage + kGfxPages; }
  int tab_ = 0;          // the settings' tab (kTabDisplay...)
  Sub sub_ = kSubNone;   // a page under Controls
  float scroll_ = 0;     // the settings' rows scrolled up by
  std::string capture_;  // the keybind_* setting waiting for a key
  int capture_slot_ = 0;  // its slot (0, 1 keys; 2, 3 mouse buttons)
  double esc_held_since_ = -1;  // Esc down while a slot waits (ImGui's time; -1: it is up)
  bool esc_swallow_ = false;    // the Esc that cleared a slot is still held
  int slot_cursor_ = 0;   // the slot left and right are on, in the bindings' chosen row
  std::function<rex::ui::Window*()> window_;
  std::vector<DisplayMode> modes_;  // the monitor's fullscreen modes, listed once per monitor
  std::vector<MonitorInfo> displays_;
  int modes_monitor_ = -1;
  bool modes_listed_ = false;
  int pause_row_ = 0;             // the pause list's row (kPauseItems)
  int pause_page_ = 0;            // the pause's right side: 0 the map (first), 1 the field report; LB and RB (Q, E)
  int bf_cursor_ = 0;             // BF's own pause list's selected row, under ours
  int pause_pending_row_ = -1, pause_probe_frames_ = 0;  // a row of BF's chosen: BF's selection read first
  bool gpu_benchmark_started_ = false;  // D150: the GPU's speed timed, from gpu_benchmark_at_ (2 s after the shaders)
  double gpu_benchmark_at_ = 0;
  int main_cursor_ = 0;           // BF's own main menu list's selected row, under ours
  bool passing_main_ = false;     // passing_ is a kMainItems row (else kPauseItems)
  bool passing_asked_ = false;    // BF asked its question on the way back (kScreenThenOk)
  int bf_letters_ = -1;           // BF's lettering: -1 not tried yet, 0 not found, 1 loaded
  int shot_tries_ = 0;            // copies of BF's list tried (bf_list_shot.cpp)
  int pause_shot_tries_ = 0;      // the same for BF's pause list
  double pause_shot_wait_ = -1;
  double shot_wait_ = -1;         // when our list was hidden for the copy
  std::function<fs::path()> game_dir_;
  int last_stage_ = -1;
  int passing_ = -1;              // the kPauseItems row whose BF screen has the real pad, or -1
  int passing_depth_ = 0;         // My squad's screens opened below it
  bool reopen_check_ = false;     // ReopenPause looks for BF's pause list first (Does::kHelp)
  int reopen_tries_ = 0;          // its looks so far
  double pause_opened_at_ = 0;    // when our pause list last opened over BF's
  int handing_over_ = -1;         // the row whose BF presses are running (our list stays up until they are done)
  std::chrono::steady_clock::time_point reopen_at_{};
  bool pause_focus_panel_ = false;  // the pause's PC settings panel has the focus
  float io_scale_ = 1;    // the display's height / 1080, for this frame
  float shader_bar_ = 0;  // the bar as drawn: eases towards the count, never back
  bool shaders_shown_ = false;
  bool shaders_behind_ = false;      // a prepared start: the stored pipelines still being made behind the menus
  double shaders_behind_from_ = 0;
  bool shaders_prepared_hint_ = false;  // decided at Play (ShadersPreparedForPlay), before the game has loaded
  bool join_after_shaders_ = false;     // a server picked on Home: its join once the shader page is done
  bool shaders_update_ = false;         // the shader page is an update's (PrepareShadersAtStart: another version's marker)
  double shaders_decide_from_ = -1;     // stage 4: waiting for the renderer's storage (a new driver?), at most 15 s
  double shaders_wait_from_ = -1;       // the game was started for the shader page: until its renderer is up (or 60 s)

  // King Kong's rule decided at Play: the start's own check (CheckShadersAfterUpdate) runs once the game has loaded,
  // a moment after Play, from the same marker and storage; deciding here too means a version prepared before never
  // shows the shader page, not even for that moment.
  bool ShadersPreparedForPlay() const {
    std::error_code ec;
    // The runtime's own cache folder (as CheckShadersAfterUpdate and the renderer use it), not always the user
    // folder's: a start given only --user_data_root keeps its cache beside the program, and this check then never
    // found the pipelines (the map editor app started itself again 89 times, run app602, 29 Nov 2026).
    const fs::path set = rex::cvar::GetFlagByName("cache_root");
    const fs::path cache = set.empty() ? UserDir() / "cache" : set;
    return settings_.Get("shaders_prepared_for", "") == BfVersion() &&
           fs::is_regular_file(cache / "renderer" / "5841097E.pipelines", ec);
  }
  std::mutex pad_mutex_;
  Input pad_;
  uint16_t last_pad_ = 0;
  bool was_open_ = false;  // OnDraw: the menu was open at the last frame (input left from before it opened is dropped)
};

GameMenu* g_menu = nullptr;

}  // namespace

void LoadMenuFonts(ImFontAtlas* atlas) {
#if defined(_WIN32)
  const fs::path dir = "C:\\Windows\\Fonts";
  auto add = [&](const char* file, float size) -> ImFont* {
    std::error_code ec;
    const fs::path p = dir / file;
    if (!fs::exists(p, ec)) return nullptr;
    ImFont* f = atlas->AddFontFromFileTTF(p.string().c_str(), size);
    kit::MergeJapanese(atlas, ExecutableDir(), f, size, std::strstr(file, "seguisb") || std::strstr(file, "bahn"));
    return f;
  };
  g_fonts.title = add("bahnschrift.ttf", 92);
  g_fonts.header = add("bahnschrift.ttf", 40);
  g_fonts.item = add("segoeui.ttf", 32);
  g_fonts.body = add("segoeui.ttf", 22);
  g_fonts.bold = add("seguisb.ttf", 32);
#elif defined(__APPLE__)
  // Every Mac has Arial among the system's supplemental fonts: the plain lettering, as Liberation Sans is on Linux.
  const fs::path dir = "/System/Library/Fonts/Supplemental";
  std::error_code ec;
  if (fs::exists(dir / "Arial.ttf", ec) && fs::exists(dir / "Arial Bold.ttf", ec)) {
    g_fonts.item = atlas->AddFontFromFileTTF((dir / "Arial.ttf").c_str(), 32);
    g_fonts.body = atlas->AddFontFromFileTTF((dir / "Arial.ttf").c_str(), 22);
    g_fonts.bold = atlas->AddFontFromFileTTF((dir / "Arial Bold.ttf").c_str(), 32);
  }
  if (!g_fonts.item) REXLOG_INFO("BF menu fonts: no Arial in {}: Oswald instead", dir.string());
#else
  // Linux has none of Windows' fonts, and every distribution keeps its own in its own folders: the plain lettering
  // (the server message and chat boxes, the performance overlay) is the first of these families found under
  // /usr/share/fonts, by file name. The Flatpak's runtime has Liberation Sans, so the Flatpak looks the same on
  // every system; an AppImage reads the system's. Until 13 Nov 2026 nothing was found here (Windows' file names
  // were looked for) and those boxes were drawn in ImGui's own 13 pixel font, scaled up.
  struct Family {
    const char* regular;
    const char* bold;
  };
  static const Family kFamilies[] = {{"LiberationSans-Regular.ttf", "LiberationSans-Bold.ttf"},
                                     {"NotoSans-Regular.ttf", "NotoSans-Bold.ttf"},
                                     {"OpenSans-Regular.ttf", "OpenSans-Bold.ttf"},
                                     {"DejaVuSans.ttf", "DejaVuSans-Bold.ttf"}};
  std::map<std::string, fs::path> found;
  std::error_code ec;
  for (fs::recursive_directory_iterator it("/usr/share/fonts", fs::directory_options::skip_permission_denied, ec), end;
       !ec && it != end; it.increment(ec)) {
    const std::string name = it->path().filename().string();
    for (const Family& f : kFamilies)
      if (name == f.regular || name == f.bold) found.emplace(name, it->path());
  }
  for (const Family& f : kFamilies) {
    const auto regular = found.find(f.regular);
    if (regular == found.end()) continue;
    const auto bold = found.find(f.bold);
    const std::string r = regular->second.string();
    const std::string b = bold != found.end() ? bold->second.string() : r;
    g_fonts.item = atlas->AddFontFromFileTTF(r.c_str(), 32);
    kit::MergeJapanese(atlas, ExecutableDir(), g_fonts.item, 32, false);
    g_fonts.body = atlas->AddFontFromFileTTF(r.c_str(), 22);
    kit::MergeJapanese(atlas, ExecutableDir(), g_fonts.body, 22, false);
    g_fonts.bold = atlas->AddFontFromFileTTF(b.c_str(), 32);
    kit::MergeJapanese(atlas, ExecutableDir(), g_fonts.bold, 32, true);
    REXLOG_INFO("BF menu fonts: plain lettering from {} and {}", r, b);
    break;
  }
  if (!g_fonts.item) REXLOG_INFO("BF menu fonts: no plain font under /usr/share/fonts: Oswald instead");
#endif
  // Oswald (SIL Open Font License 1.1), shipped beside the exe: the condensed capitals of BF's menus.
  auto add_ours = [&](const char* file, float size) -> ImFont* {
    std::error_code ec;
    const fs::path p = ExecutableDir() / "fonts" / file;
    if (!fs::exists(p, ec)) return nullptr;
    ImFont* f = atlas->AddFontFromFileTTF(p.string().c_str(), size);
    kit::MergeJapanese(atlas, ExecutableDir(), f, size, std::strstr(file, "Bold") != nullptr);
    return f;
  };
  g_fonts.bf = add_ours("Oswald-Bold.ttf", 44);
  g_fonts.bf_med = add_ours("Oswald-Medium.ttf", 30);
  REXLOG_INFO("BF menu fonts: Oswald from {} ({})", (ExecutableDir() / "fonts").string(),
              g_fonts.bf ? "loaded" : "missing, Bahnschrift instead");
  // A missing plain font is Oswald, never ImGui's own 13 pixel one while a real font is at hand (and the other way
  // round, as before).
  ImFont* const oswald = g_fonts.bf;
  ImFont* const oswald_med = g_fonts.bf_med;
  if (!g_fonts.bf) g_fonts.bf = g_fonts.header;
  if (!g_fonts.bf_med) g_fonts.bf_med = g_fonts.body;
  if (!g_fonts.title) g_fonts.title = oswald;
  if (!g_fonts.header) g_fonts.header = oswald;
  if (!g_fonts.bold) g_fonts.bold = oswald_med ? oswald_med : oswald;
  if (!g_fonts.item) g_fonts.item = oswald_med ? oswald_med : oswald;
  if (!g_fonts.body) g_fonts.body = oswald_med ? oswald_med : oswald;
  // The launcher's stencil and typed lettering, and its Oswald (launcher_kit.cpp).
  kit::LoadFonts(atlas, ExecutableDir(), g_fonts.bf_med, g_fonts.bf);
  ImFont* fallback = atlas->Fonts.empty() ? nullptr : atlas->Fonts[0];
  for (ImFont** f : {&g_fonts.title, &g_fonts.header, &g_fonts.item, &g_fonts.body, &g_fonts.bold, &g_fonts.bf,
                     &g_fonts.bf_med})
    if (!*f) *f = fallback;
}

void CreateGameMenu(rex::ui::ImGuiDrawer* drawer, const fs::path& user_dir, std::function<void(bool)> fullscreen,
                    std::function<void()> quit, std::function<rex::ui::Window*()> window,
                    std::function<fs::path()> game_dir) {
  // A dedicated server shows no menu: since our menu opens on the first frame, a server's window looked like the game's
  // (TekRantGaming, 5 Nov).
  if (!REXCVAR_GET(server)) comms::SetUserDir(user_dir);  // the voice mutes (muted-players.txt), with or without our menu
  if (!REXCVAR_GET(bf_launcher) || REXCVAR_GET(server) || g_menu) return;
  const fs::path game = game_dir ? game_dir() : fs::path();
  g_menu = new GameMenu(drawer, user_dir / "bf1943-settings.txt", std::move(fullscreen), std::move(quit),
                        std::move(window), std::move(game_dir));
  // Updates (update.h; always on, TekRantGaming, 8 Nov 2026): the player's folders are never written, the .old files the
  // last update left are removed, then on a worker this version's first start check and the check for a newer one.
  update::SetProtectedFolders({user_dir, game});
  update::CleanUpAfterUpdate();
  // The editor app's match is this PC's alone: everything it and its server open listens on loopback only (no
  // firewall question, nobody else reaches it). Its server inherits the setting (private_match.cpp LoopbackOnly).
  if (bf1943::EditorApp() && !std::getenv("BF_LOOPBACK_ONLY")) {
#if defined(_WIN32)
    _putenv_s("BF_LOOPBACK_ONLY", "1");
#else
    setenv("BF_LOOPBACK_ONLY", "1", 1);
#endif
    REXLOG_INFO("BF map editor app: loopback only");
  }
  // Nor does it ask the main backend anything (on a server PC that is the live one): no list, no names, until its own
  // match's backend is up (UseOwnBackend points the registry there).
  if (bf1943::EditorApp()) {
    rex::cvar::SetFlagByName("bf_backend_registry", "off");
    REXLOG_INFO("BF map editor app: no main backend (the registry is off until its own match's)");
  }
  // The editor app is no release: the updater would put the game's own over it.
  if (!bf1943::EditorApp()) update::StartInBackground(user_dir / "update-check.txt");
}

// The renderer chosen in Settings > Graphics > Graphics API: Vulkan (our rexgpu-bfnative) unless the player chose
// the SDK's Direct3D 12 one (TekRantGaming, 5 Nov: Vulkan is the renderer we work with). A command line or bf1943.toml
// gpu_plugin outranks it (OnPreSetup only asks when neither set one).
std::string StartupGpuPlugin(const fs::path&) {
  // Vulkan only (DECISIONS.md, 5 Nov 2026 evening): a saved Direct3D 12 choice from an older version is ignored. A
  // dedicated server gets the plugin's null backend (bf1943_app.h), which draws nothing.
  return "bfnative";
}

// The Display settings that take effect when the window is made (before OnCreateDialogs): the window mode, the
// monitor, the window size, the aspect ratio and VSync, from the settings file, as runtime settings. A setting the
// file doesn't have keeps the runtime's own value (so a test's --fullscreen=false stays).
// A new install's settings (TekRantGaming, 10 Nov 2026: on by default for every new install, the player changes them in the
// first start's setup or Settings): written once into a settings file whose setup never started, before anything
// applies them. The window is Borderless (fullscreen at the desktop's own resolution; TekRantGaming, the same day: 0.1.30's
// exclusive Fullscreen left the game minimised behind the setup's file picker). Not in test runs (a
// window kept in the background or hidden, as tools\run_game.ps1 starts it) unless BF_DEV_NEW_INSTALL=1, and their
// window is never made fullscreen.
// 0.4.8's graphics defaults (TekRantGaming, 26 Nov 2026), the same on every preset, and Soft shadows and SSR as the
// High and Ultra presets have them (`high`) or the others. The settings file's keys.
std::vector<std::pair<std::string, std::string>> GraphicsDefaults048(bool high) {
  return {{"cvar.bf_upscaler_mode", "quality"},
          {"cvar.native_x_renderer_alpha_to_coverage", "blend"},  // Transparent edges: Smooth (install_defaults 9)
          {"cvar.bf_smooth_bones", "false"},                       // Animation smoothing: off (install_defaults 9)
          {"cvar.bf_hud_scale", "high"},                           // HUD scale: High-Res
          {"cvar.native_x_renderer_storm_sway", "false"},          // Storm shake: off
          {"cvar.native_x_renderer_soft_shadows", high ? "soft" : "off"},
          {"cvar.native_x_renderer_reflections", high ? "true" : "false"}};
}
void NewInstallDefaults(Settings& settings) {
  // 0.4.0 (TekRantGaming, 13 Nov 2026): the GI distance Full is the F8 panel's only; Far is the most the Settings
  // page and the Ultra preset offer. Both offered Full before, so a saved Full becomes Far once (gi_full_capped);
  // one saved from the F8 panel after that stays. A run without a settings file writes none here.
  if (settings.Get("gi_full_capped", "").empty() && !settings.values.empty()) {
    const auto it = settings.values.find("cvar.native_gi_distance");
    const bool full = it != settings.values.end() && std::atof(it->second.c_str()) >= 4.0;
    if (full) it->second = "3";
    settings.values["gi_full_capped"] = "1";
    settings.Save();
    if (full) REXLOG_INFO("BF settings: the GI distance Full is Far now (Full is in the F8 panel only since v0.4.0)");
  }
  // 0.1.30's new install Fullscreen (exclusive, "install_defaults = 1") becomes Borderless once.
  if (settings.Get("install_defaults", "") == "1" && settings.Get("fullscreen", "") == "on" &&
      ParseDisplayMode(settings.Get("fullscreen_mode", ""))) {
    settings.values["fullscreen_mode"] = "desktop", settings.values["install_defaults"] = "2";
    settings.Save();
    REXLOG_INFO("BF settings: 0.1.30's new install Fullscreen is Borderless now");
  }
  // 0.1.30 to 0.1.33 turned the performance metrics on for new installs (FPS only, then the full overlay;
  // "install_defaults" 1 to 3): they are off once, as for new installs now (TekRantGaming, 11 Nov 2026: "the performance
  // metrics is now defaulted to off"). F2 or Settings turns them on again.
  if (const std::string d = settings.Get("install_defaults", ""); d == "1" || d == "2" || d == "3") {
    const std::string was = settings.Get("cvar.bf_performance_metrics", "");
    const bool moved = was == "fps" || was == "full";
    if (moved) settings.values["cvar.bf_performance_metrics"] = "off";
    settings.values["install_defaults"] = "4";
    settings.Save();
    if (moved) REXLOG_INFO("BF settings: the performance metrics ({}) are off now, the default since v0.2.0", was);
  }
  // 0.2.1 (TekRantGaming, 11 Nov 2026): no Render resolution any more, the game draws the display's. A render resolution of
  // 720p chosen before (the auto detect's slow tier set it) with the upscaler Off becomes AMD FSR 1 at Performance,
  // which draws 720p for a 1080p display, so that player's frame rate stays (King Kong's rule: an update does not
  // change a player's picture); any other render resolution just goes.
  if (settings.Get("install_defaults", "") == "4") {
    const std::string scale = settings.Get("cvar.native_x_renderer_resolution_scale", "");
    const std::string scaling = settings.Get("cvar.native_x_renderer_scaling", "bilinear");
    const double s = scale.empty() ? 0.0 : std::atof(scale.c_str());
    const bool to_fsr = scaling == "bilinear" && s > 0.0 && s <= 1.0;
    if (to_fsr) {
      settings.values["cvar.native_x_renderer_scaling"] = "fsr";
      settings.values["cvar.bf_upscaler_mode"] = "performance";
    }
    settings.values.erase("cvar.native_x_renderer_resolution_scale");
    settings.values["install_defaults"] = "5";
    settings.Save();
    REXLOG_INFO("BF settings: no render resolution since v0.2.1 (it was {}){}", scale.empty() ? "Auto" : scale,
                to_fsr ? ": 720p with the upscaler Off is AMD FSR 1 at Performance now" : "");
  }
  // 0.4.8 (TekRantGaming, 20 Nov 2026: "I need the following enhancements to be turned off by default for all players
  // ... soft shadows and reflections"; FSR 1 and NVIDIA NIS "set to quality, by default, for all players ... the
  // default should be FSR1. And if we detect that they have a compatible GPU, we then make it NVIDIA NIS"): once, for
  // every settings file from before, Soft shadows and Reflections go back to their default (Off) and the spatial
  // upscaler is AMD FSR 1 at Quality (NVIDIA NIS kept where it was chosen), with upscaler_auto 1 so the first answer
  // of this GPU (NoteNisSupport) makes it NVIDIA NIS on an NVIDIA card that runs it. The player's own choices after
  // this stay.
  if (settings.Get("install_defaults", "") == "5") {
    const std::string was = settings.Get("cvar.native_x_renderer_scaling", "bilinear") + " at " +
                             settings.Get("cvar.bf_upscaler_mode", "quality");
    settings.values.erase("cvar.native_x_renderer_soft_shadows");
    settings.values.erase("cvar.native_x_renderer_reflections");
    if (settings.Get("cvar.native_x_renderer_scaling", "") != "nis")
      settings.values["cvar.native_x_renderer_scaling"] = kPresetUpscaler;
    settings.values["cvar.bf_upscaler_mode"] = "quality";
    settings.values["upscaler_auto"] = "1";
    settings.values["install_defaults"] = "6";
    settings.Save();
    REXLOG_INFO("BF settings: v0.4.8's defaults: Soft shadows and Reflections Off, the spatial upscaler at Quality "
                "(it was {}; NVIDIA NIS where this GPU is an NVIDIA card that runs it)", was);
  }
  // 0.4.8's graphics defaults (TekRantGaming, 26 Nov 2026: "graphic settings on by default on all presets"): once, for
  // every settings file from before, the spatial upscaler is AMD FSR 1 at Quality (NVIDIA NIS kept where it was chosen,
  // and made from this GPU's first answer on an NVIDIA card that runs it: upscaler_auto, NoteNisSupport), Transparent
  // edges Smooth, Animation smoothing on, HUD scale High-Res and Storm shake off; Soft shadows and SSR reflections on
  // for a player on the High or Ultra preset (the last one chosen; with none chosen, shadows at High or more), off
  // for the others. The player's own choices after this stay.
  if (settings.Get("install_defaults", "") == "6") {
    const std::string preset = settings.Get("graphics_preset", "");
    const bool high = preset == "High" || preset == "Ultra" ||
                      (preset.empty() && std::atof(settings.Get("cvar.native_x_renderer_shadow_scale", "0").c_str()) >= 2.0);
    for (const auto& [key, value] : GraphicsDefaults048(high)) settings.values[key] = value;
    if (settings.Get("cvar.native_x_renderer_scaling", "") != "nis")
      settings.values["cvar.native_x_renderer_scaling"] = kPresetUpscaler;
    settings.values["upscaler_auto"] = "1";
    settings.values["install_defaults"] = "7";
    settings.Save();
    REXLOG_INFO("BF settings: v0.4.8's graphics defaults: the spatial upscaler at Quality, Transparent edges Smooth, "
                "Animation smoothing off, HUD scale High-Res, Storm shake off, Soft shadows and SSR {} (preset {})",
                high ? "on" : "off", preset.empty() ? "none chosen" : preset);
  }
  // Transparent edges back to Original for everyone (TekRantGaming, 27 Nov 2026: "the leves of the pam trees dont show
  // up unless i break the tree or get far away" ... "it was transparent edges turn this off by default on all presets
  // and by default for everyone"). Smooth (NativeXRenderer D69's blend) left the palms' fronds out up close; 0.4.8's
  // defaults (install_defaults 7) had set it for every player. Once, for every settings file, it is Original (auto)
  // again; the player can still choose Smooth in Settings, Graphics, and that choice then stays.
  if (settings.Get("install_defaults", "") == "7") {
    const std::string was = settings.Get("cvar.native_x_renderer_alpha_to_coverage", "auto");
    settings.values["cvar.native_x_renderer_alpha_to_coverage"] = "auto";
    settings.values["install_defaults"] = "8";
    settings.Save();
    REXLOG_INFO("BF settings: Transparent edges Original for everyone (it was {})", was == "blend" ? "Smooth" : "Original");
  }
  // Hotfix 0.4.8.1 (TekRantGaming, 27 Nov 2026: "by default, regardless of preset ... Transparent edges set to smooth.
  // And animation smoothing off"): Transparent edges Smooth (blend) and Animation smoothing off for everyone. With
  // 0.4.8's Original the palms still lost leaves in his game; Animation smoothing (tick_blend.cpp bf_smooth_bones,
  // the experimental one, off until 0.4.8's defaults turned it on) places every skeleton's bones itself, and the palms'
  // fronds sway on a skeleton of 64 bones. Once, for every settings file; the player can still change both in
  // Settings, Graphics, and a preset leaves them alone.
  if (settings.Get("install_defaults", "") == "8") {
    const std::string was_edges = settings.Get("cvar.native_x_renderer_alpha_to_coverage", "auto");
    const std::string was_bones = settings.Get("cvar.bf_smooth_bones", "false");
    settings.values["cvar.native_x_renderer_alpha_to_coverage"] = "blend";
    settings.values["cvar.bf_smooth_bones"] = "false";
    settings.values["install_defaults"] = "9";
    settings.Save();
    REXLOG_INFO("BF settings: hotfix 0.4.8.1's defaults for everyone: Transparent edges Smooth (it was {}), Animation "
                "smoothing off (it was {})", was_edges == "blend" ? "Smooth" : "Original", was_bones == "true" ? "on" : "off");
  }
  // opt-win (14 Dec 2026): Fast clouds joined the Potato and Low presets (GraphicsPresets). Once, for every settings
  // file: a player whose settings are a stock Potato or Low from before (the last preset chosen, and every other
  // setting of it still as it set them) has Fast clouds on, so the Graphics page still names that preset. Anyone else
  // keeps theirs. A run without a settings file writes none here.
  if (settings.Get("fast_clouds_potato", "").empty() && !settings.values.empty()) {
    const std::string chosen = settings.Get("graphics_preset", "");
    bool stock = chosen == "Potato" || chosen == "Low";
    for (const GraphicsPreset& p : GraphicsPresets()) {
      if (chosen != p.name) continue;
      for (const auto& [name, value] : p.settings)
        if (std::string(name) != "native_x_renderer_cloud_checkerboard")
          stock = stock && PresetValueMatches(name, settings.Get(std::string("cvar.") + name, ""), value);
    }
    if (stock) settings.values["cvar.native_x_renderer_cloud_checkerboard"] = "true";
    settings.values["fast_clouds_potato"] = "1";
    settings.Save();
    if (stock) REXLOG_INFO("BF settings: Fast clouds on, as the {} preset has it now", chosen);
  }
  // The settings cleanup (16 Dec 2026; TekRantGaming's answer: "players still on an unchanged stock preset are moved to
  // the new presets once"): a player whose settings are one of 0.4.8's presets as it set them (GraphicsPresets0481,
  // the last one chosen) has its new one (GraphicsPresets), with this GPU's best temporal upscaler from Medium up
  // (BestTemporal; AMD FSR 3.1 until the GPU's upscalers are known, then theirs: temporal_auto). Anyone who changed a
  // row keeps every setting. Before the renderer starts, so nothing waits for the next start. A run without a settings
  // file writes none here.
  if (settings.Get("presets_v2", "").empty() && !settings.values.empty() && !REXCVAR_GET(server)) {
    const std::string chosen = settings.Get("graphics_preset", "");
    bool stock = false;
    for (const GraphicsPreset& p : GraphicsPresets0481()) {
      if (chosen != p.name) continue;
      stock = true;
      for (const auto& [name, value] : p.settings)
        stock = stock && PresetValueMatches(name, settings.Get(std::string("cvar.") + name, ""), value);
    }
    if (stock) {
      for (const GraphicsPreset& p : GraphicsPresets()) {
        if (chosen != p.name) continue;
        for (const auto& [name, value] : p.settings) {
          std::string v = value;
          if (v == kBestTemporal) {
            bool guessed = false;
            v = BestTemporal(settings.Get("temporal_support", ""), settings.Get("temporal_support_gpu", ""), &guessed);
            if (guessed) settings.values["temporal_auto"] = "1";
          }
          // NVIDIA NIS where it was the player's FSR 1 stays (both are the preset's spatial upscaler).
          if (std::string(name) == "native_x_renderer_scaling" && v == "fsr" &&
              settings.Get("cvar.native_x_renderer_scaling", "") == "nis")
            continue;
          settings.values[std::string("cvar.") + name] = v;
        }
      }
    }
    settings.values["presets_v2"] = "1";
    settings.Save();
    REXLOG_INFO("BF settings: the new graphics presets (settings cleanup): {}", stock ? "the " + chosen + " preset moved to its new settings"
                                                                                    : std::string("kept (no stock preset)"));
  }
  if (REXCVAR_GET(server) || !settings.Get("launcher_setup", "").empty() || !settings.Get("install_defaults", "").empty())
    return;
  const std::string start = rex::cvar::GetFlagByName("window_start");
  const bool test_window = start == "background" || start == "hidden";
  bool asked = false;
#if defined(BF_DEV_TOOLS)
  if (const char* v = std::getenv("BF_DEV_NEW_INSTALL"); v && *v == '1') asked = true;
#endif
  if (test_window && !asked) return;
  static const std::pair<const char*, const char*> kDefaults[] = {
      // Display
      {"frame_rate", "60"}, {"vsync", "on"}, {"cvar.bf_fov", "86"}, {"cvar.bf_motion_blur", "false"},
      // Graphics: FXAA, shadows High (2x), sharpness High, 16x texture filtering, ambient occlusion Strong at High
      // quality, global illumination High to Medium distance
      {"cvar.native_x_renderer_antialiasing", "fxaa"}, {"cvar.native_x_renderer_shadow_scale", "2.000000"},
      {"cvar.native_x_renderer_sharpness", "0.800000"}, {"cvar.anisotropic_override", "5"},
      {"cvar.native_ao_mode", "1"}, {"cvar.native_ao_strength", "3"}, {"cvar.native_ao_samples", "3"},
      {"cvar.native_gi_mode", "1"}, {"cvar.native_gi_quality", "3"}, {"cvar.native_gi_distance", "2"},
      // Upscaler AMD FSR 1 at Quality, King Kong's default (TekRantGaming, 11 Nov 2026, v0.2.1); NVIDIA NIS from the first
      // answer of an NVIDIA GPU that runs it (upscaler_auto, NoteNisSupport; 20 Nov 2026).
      {"cvar.native_x_renderer_scaling", kPresetUpscaler}, {"cvar.bf_upscaler_mode", "quality"},  // macOS: MetalFX
      // Controls: camera response Modern. Gameplay: performance metrics off (the setting's own default).
      {"cvar.bf_camera_modern", "true"}, {"cvar.bf_performance_metrics", "off"}};
  for (const auto& [key, value] : kDefaults) settings.values[key] = value;
  // 0.4.8's graphics defaults (above); Soft shadows and SSR on, as these defaults are the High preset's kind. The first
  // start's auto detect then applies its preset (TierSettings), which sets both for a slower PC.
  for (const auto& [key, value] : GraphicsDefaults048(true)) settings.values[key] = value;
  // Since the settings cleanup (16 Dec 2026): a new install starts as the High preset (its best temporal upscaler once
  // the GPU's are known: temporal_auto); the first start's auto detect lowers it on a slower PC (TierSettings).
  for (const GraphicsPreset& p : GraphicsPresets()) {
    if (std::string(p.name) != "High") continue;
    for (const auto& [name, value] : p.settings)
      settings.values[std::string("cvar.") + name] = value == std::string(kBestTemporal) ? "off" : value;  // ours: Off
  }
  settings.values["presets_v2"] = "1";
  settings.values["fullscreen_mode"] = "desktop";  // Borderless (a test window stays a window)
  if (!test_window) settings.values["fullscreen"] = "on";
  settings.values["install_defaults"] = "9";  // 0.4.8.1's: nothing to move (above)
  settings.values["upscaler_auto"] = "1";     // NVIDIA NIS on a GPU that runs it (NoteNisSupport)
  settings.values["gi_full_capped"] = "1";    // a new install never had the menus' Full (above)
  std::error_code ec;
  fs::create_directories(settings.path.parent_path(), ec);
  settings.Save();
  REXLOG_INFO("BF settings: a new install: its default settings written{}", test_window ? " (a test window: not fullscreen)" : "");
}

// Which "cvar.<name>" lines of the settings file are taken at the start: the settings the menus save. Addresses,
// folders, files, programs, drivers and the server's own settings come only from the command line or the program's
// defaults, never from the settings file (each one found there is logged and left as it is).
static bool SettingsFileMayChange(const std::string& name) {
  static constexpr const char* kExact[] = {"gpu_plugin", "server", "cl", "modules", "install_game", "install_progress",
                                           "backend", "bf_backend_registry", "bf_discord_app_id", "bf_world_admins"};
  for (const char* e : kExact)
    if (name == e) return false;
  static constexpr const char* kScopes[] = {"app.", "log.", "title.", "kernel.", "bf_gm_", "bf_dev_"};
  for (const char* p : kScopes)
    if (name.rfind(p, 0) == 0) return false;
  static constexpr const char* kWords[] = {"url", "host", "feed", "endpoint", "root", "file", "path", "plugin",
                                           "driver", "dump", "admin", "password"};
  for (const char* w : kWords)
    if (name.find(w) != std::string::npos) return false;
  return true;
}

// The player's own GPU choice (vulkan_device: the command line, else the settings file), -1 when the game chooses.
static int PlayerVulkanDevice(const Settings& settings) {
  int chosen = std::atoi(rex::cvar::GetFlagByName("vulkan_device").c_str());
  if (chosen < 0 || rex::cvar::GetFlagByName("vulkan_device").empty())
    chosen = std::atoi(settings.Get("cvar.vulkan_device", "-1").c_str());
  return chosen;
}

// The recommended settings for this PC (TekRantGaming, 17 Dec 2026: "I want the game to automaticly launch with the
// recommended settings slected on first start up from a new install and this one time if players update to this
// version ... if a user changes it it will be saved and let them use thos settings anyways we don't need a warning or
// a popup"). Once per revision of the table (recommended_rev against its "revision" line, never the version string, so
// test builds and later hotfixes do not move anyone again): the preset the table gives this PC (hardware_info.h), every
// setting the preset owns as it sets them (GraphicsPresets), and graphics_preset named, so the Graphics page shows it
// chosen. A new install (NewInstallDefaults has just written its defaults) and an update alike, before the window and
// the renderer exist, so the first frame and the shader page's pipelines are the recommended preset's. Nothing else
// changes: display mode, resolution, monitor, frame rate and VSync, the settings no preset owns (Transparent edges,
// Animation smoothing, sharpness, AO strength, HD textures above Low, field of view, motion blur), accessibility,
// controls, audio, language, name and account. No message: the Graphics page marks the preset "Recommended for your
// hardware". A run without a settings file (a test window's) writes none here.
// The picture this start shows, in pixels, for the recommendation (recommended_settings.h): in fullscreen (the settings'
// own, or a new install's, which NewInstallDefaults makes fullscreen) the monitor's desktop or the exclusive mode's
// size; a window its size times the desktop's scaling, never above the desktop. Asked only on the start that applies
// the recommendation (SDL's video is started and stopped for it: the window does not exist yet).
static void StartPicture(const Settings& settings, int* w, int* h, bool* fill) {
  const std::string start = rex::cvar::GetFlagByName("window_start");
  const bool test_window = start == "background" || start == "hidden";
  const auto fs = settings.values.find("fullscreen");
  const bool full = fs != settings.values.end() ? fs->second == "on"
                    : test_window                ? rex::cvar::GetFlagByName("fullscreen") == "true"
                                                 : true;
  const int monitor = std::atoi(settings.Get("monitor", rex::cvar::GetFlagByName("monitor")).c_str());
  int dw = 0, dh = 0;
  float scale = 1.0f;
  rex::ui::DesktopPixelsAnyTime(monitor, &dw, &dh, &scale);
  *w = dw, *h = dh;
  if (full) {
    int mw = 0, mh = 0;
    const std::string mode = settings.Get("fullscreen_mode", "desktop");
    if (mode != "desktop" && std::sscanf(mode.c_str(), "%dx%d", &mw, &mh) == 2 && mw > 0 && mh > 0) *w = mw, *h = mh;
  } else {
    int ww = std::atoi(settings.Get("window_width", rex::cvar::GetFlagByName("window_width")).c_str());
    int wh = std::atoi(settings.Get("window_height", rex::cvar::GetFlagByName("window_height")).c_str());
    if (ww <= 0 || wh <= 0) ww = 1280, wh = 720;  // the SDK's own window (ui_system.cpp) when none is set
    {
      *w = int(std::lround(ww * double(scale))), *h = int(std::lround(wh * double(scale)));
      if (dw > 0 && dh > 0) *w = std::min(*w, dw), *h = std::min(*h, dh);
    }
  }
  const std::string f = settings.Get("cvar.native_x_renderer_fill_screen", "");
  *fill = f.empty() ? REXCVAR_GET(native_x_renderer_fill_screen) : f == "true";
  REXLOG_INFO("BF recommended: this start shows {} x {} ({}; the desktop {} x {} at {:.0f}% scaling{})", *w, *h,
              full ? "fullscreen" : "a window", dw, dh, scale * 100.0f, *fill ? ", Fill screen" : "");
}

static void ApplyRecommendedOnce(Settings& settings) {
  if (REXCVAR_GET(server)) return;
  const recommended::Recommendation& rec = ThisPcRecommendation(PlayerVulkanDevice(settings));  // (logs it, every start)
  const recommended::Table& table = RecommendedTable();
  if (settings.values.empty() || table.revision <= 0) return;
  const int done = std::atoi(settings.Get("recommended_rev", "0").c_str());
  if (done >= table.revision) return;
  const GraphicsPreset* preset = nullptr;
  for (const GraphicsPreset& p : GraphicsPresets())
    if (std::string(p.name) == recommended::kPresetNames[rec.preset]) preset = &p;
  if (!preset) return;
  const std::string from = settings.Get("last_version", "");
  const std::string was_preset = settings.Get("graphics_preset", "");
  std::string changed;
  for (const auto& [name, value] : preset->settings) {
    std::string v = value;
    if (v == kBestTemporal) {
      bool guessed = false;
      v = BestTemporal(settings.Get("temporal_support", ""), settings.Get("temporal_support_gpu", ""), &guessed);
      if (guessed) settings.values["temporal_auto"] = "1";  // the GPU's own once it has answered (NoteTemporalSupport)
      else settings.values.erase("temporal_auto");
    }
    // NVIDIA NIS where it was the player's FSR 1 stays (both are the preset's spatial upscaler, PresetValueMatches).
    if (std::string(name) == "native_x_renderer_scaling" && v == "fsr" &&
        settings.Get("cvar.native_x_renderer_scaling", "") == "nis")
      continue;
    // The upscaler's mode for this screen (Quality, or deeper on a bigger screen: Recommend).
    if (std::string(name) == "bf_temporal_mode" || std::string(name) == "bf_upscaler_mode") v = rec.mode;
    const std::string key = std::string("cvar.") + name;
    const std::string was = settings.Get(key, "");
    if (!PresetValueMatches(name, was, v)) changed += fmt::format("{}{} {} -> {}", changed.empty() ? "" : ", ", name,
                                                                   was.empty() ? "(default)" : was, v);
    settings.values[key] = v;
  }
  settings.values["graphics_preset"] = preset->name;
  settings.values["recommended_rev"] = std::to_string(table.revision);
  settings.Save();
  REXLOG_INFO("BF recommended: {}: the {} preset for this PC at {} x {}, the upscaler at {}, once (revision {}; the "
              "preset was {}); changed: {}",
              from.empty() ? std::string("a new install") : "an update from " + from, preset->name, rec.out_w,
              rec.out_h, rec.mode, table.revision, was_preset.empty() ? std::string("none chosen") : was_preset,
              changed.empty() ? std::string("nothing") : changed);
}

// With the temporal upscalers not offered (kTemporalUpscalers false; 18 Dec 2026, 0.4.8.12): a settings file that still
// chose one (the 0.4.8.12 test builds offered them, and their presets took one from Medium up) moves to AMD FSR 1 at
// the same drawn size, so the picture costs what it did and its preset still reads as one: the temporal upscaler Off;
// with the spatial upscaler at Bilinear (the display's resolution, as a temporal upscaler had it) AMD FSR 1 at the
// temporal mode's nearest (Quality, Balanced, Performance; Native AA and TAA stay at the display's resolution); frame
// generation off (it needs a temporal upscaler). Once per file: nothing is left to move after. A run without a settings
// file writes none here.
static void DropTemporalUpscalers(Settings& settings) {
  if (kTemporalUpscalers || REXCVAR_GET(server) || settings.values.empty()) return;
  const std::string t = settings.Get("cvar.bf_temporal", "");
  const bool temporal = t == "fsr4" || t == "fsr" || t == "dlss" || t == "xess" || t == "taa";
  const bool fg = settings.Get("cvar.native_x_renderer_frame_generation", "") == "true";
  if (!temporal && !fg) return;
  std::string moved;
  if (temporal) {
    const std::string mode = settings.Get("cvar.bf_temporal_mode", "native");
    const std::string fsr1 = mode == "quality" || mode == "ultra_quality" || mode == "ultra_quality_plus" ? "quality"
                             : mode == "balanced"                                                    ? "balanced"
                             : mode == "performance" || mode == "ultra_performance"                  ? "performance"
                                                                                                     : "";
    settings.values["cvar.bf_temporal"] = "off";
    const std::string scaling = settings.Get("cvar.native_x_renderer_scaling", "bilinear");
    if (t != "taa" && !fsr1.empty() && (scaling == "bilinear" || scaling.empty())) {
      settings.values["cvar.native_x_renderer_scaling"] = kPresetUpscaler;
      settings.values["cvar.bf_upscaler_mode"] = fsr1;
      moved = fmt::format("{} {} -> AMD FSR 1 at {}", t, mode, fsr1);
    } else {
      moved = fmt::format("{} {} -> off (the display's resolution)", t, mode);
    }
  }
  if (fg) {
    settings.values["cvar.native_x_renderer_frame_generation"] = "false";
    moved += moved.empty() ? "frame generation off" : ", frame generation off";
  }
  settings.Save();
  REXLOG_INFO("BF upscaler: the temporal upscalers are not offered in this version: {}", moved);
}

void ApplyStartupDisplaySettings(const fs::path& user_dir) {
  Settings settings;
  settings.path = user_dir / "bf1943-settings.txt";
  settings.Load();
  DropTemporalUpscalers(settings);
  // This PC's hardware first (the player's own GPU choice counts), so every preset below takes the table's upscaler;
  // on the start that applies the recommendation, with the screen this start shows (StartPicture).
  if (!REXCVAR_GET(server)) {
    if (std::atoi(settings.Get("recommended_rev", "0").c_str()) < RecommendedTable().revision) {
      int w = 0, h = 0;
      bool fill = true;
      StartPicture(settings, &w, &h, &fill);
      SetStartPicture(w, h, fill);
    }
    ThisPcRecommendation(PlayerVulkanDevice(settings));
  }
  NewInstallDefaults(settings);
  ApplyRecommendedOnce(settings);
#if defined(BF_DEV_TOOLS)
  // BF_BENCH_PRESET=<Potato|Low|Medium|High|Ultra> (benchmarks, tools/bench): that graphics preset, as choosing it on
  // the Graphics page does (GraphicsPresets), saved in this user folder's settings before they are applied below.
  if (const char* want = std::getenv("BF_BENCH_PRESET"); want && *want && !REXCVAR_GET(server)) {
    auto same = [](std::string a, std::string b) {
      for (auto* s : {&a, &b})
        for (char& c : *s) c = char(std::tolower(static_cast<unsigned char>(c)));
      return a == b;
    };
    bool found = false;
    for (const GraphicsPreset& p : GraphicsPresets()) {
      if (!same(p.name, want)) continue;
      for (const auto& [name, value] : p.settings)
        settings.values[std::string("cvar.") + name] =
            value == std::string(kBestTemporal)
                ? BestTemporal(settings.Get("temporal_support", ""), settings.Get("temporal_support_gpu", ""))
                : value;
      settings.values["graphics_preset"] = p.name;
      settings.Save();
      REXLOG_INFO("BF settings: graphics preset {} (BF_BENCH_PRESET)", p.name);
      found = true;
    }
    if (!found) REXLOG_WARN("BF settings: no graphics preset {} (BF_BENCH_PRESET)", want);
  }
#endif
  auto set = [&](const char* key, const char* cvar) {
    if (auto it = settings.values.find(key); it != settings.values.end()) rex::cvar::SetFlagByName(cvar, it->second);
  };
  // NXR D431: the renderer's grass prototype is gone (the game's own undergrowth is drawn, D430): its settings saved by
  // an older version (native_grass, native_grass_radius) are dropped from the file.
  {
    bool dropped = false;
    for (auto it = settings.values.begin(); it != settings.values.end();) {
      if (it->first.rfind("cvar.native_grass", 0) == 0) {
        it = settings.values.erase(it);
        dropped = true;
      } else {
        ++it;
      }
    }
    if (dropped) settings.Save();
  }
  // Every runtime setting the menu saved ("cvar.<name>"), except the renderer, which OnPreSetup chooses itself
  // (StartupGpuPlugin), and what SettingsFileMayChange leaves to the command line.
  for (const auto& [key, value] : settings.values) {
    if (key.rfind("cvar.", 0) != 0) continue;
    const std::string name = key.substr(5);
    if (name == "gpu_plugin") continue;
    if (!SettingsFileMayChange(name)) {
      REXLOG_WARN("BF settings: {} in the settings file not taken (set only from the command line)", key);
      continue;
    }
    rex::cvar::SetFlagByName(name, value);
  }
  if (!REXCVAR_GET(server)) {  // (opt-win, 14 Dec 2026: what the Graphics page's preset row shows, for players' logs)
    const char* now = "Custom";
    for (const GraphicsPreset& p : GraphicsPresets()) {
      bool all = true;
      for (const auto& [name, value] : p.settings)
        all = all && PresetValueMatches(name, rex::cvar::GetFlagByName(name), value);
      if (all) {
        now = p.name;
        break;
      }
    }
    REXLOG_INFO("BF settings: graphics preset at the start: {} (last chosen {})", now,
                settings.Get("graphics_preset", "none"));
  }
  if (!REXCVAR_GET(server))
    REXLOG_INFO("BF lang: the game's language at its start: user_language {} (saved {})",
                rex::cvar::GetFlagByName("user_language"), settings.Get("cvar.user_language", "none"));
  // 18 Nov 2026: each vehicle kind's keys (vehicle_binds.cpp) start as the infantry's are now, once.
  if (!REXCVAR_GET(server) && bf1943::SeedVehicleBinds(settings.values)) settings.Save();
  // 6 Dec 2026: native keyboard and mouse (mnk_actions.cpp): each action's keys start as the keys pressed it, once.
  if (!REXCVAR_GET(server) && bf1943::mnk::SeedKeys(settings.values)) settings.Save();
  // Antialiasing is Off or FXAA (TekRantGaming, 9 Nov 2026): FXAA by default and in place of a mode no longer offered
  // (SMAA, DLAA, DLSS, FSR 3.1); no frame generation (it needed those).
  if (!REXCVAR_GET(server)) {
    const std::string aa = rex::cvar::GetFlagByName("native_x_renderer_antialiasing");
    // 13 Nov 2026: the finished picture's antialiasing is bf_post_aa (the renderer's setting when that was never
    // chosen); ApplyUpscaler below writes the renderer's setting from it or from the temporal upscaler.
    if (rex::cvar::GetFlagByName("bf_post_aa").empty())
      rex::cvar::SetFlagByName("bf_post_aa", aa == "off" || aa == "fxaa" || aa.rfind("smaa", 0) == 0 ||
                                                     aa.rfind("cmaa", 0) == 0
                                                 ? aa
                                                 : "fxaa");
    // (16 Dec 2026: frame generation is an option again, the Frame generation row; it stays as saved.)
  }
  // The Upscaler (ApplyUpscaler): the sharpness as the settings and the command line give it is the one for Off.
  if (!REXCVAR_GET(server)) {
    g_plain_sharpness = rex::cvar::GetFlagByName("native_x_renderer_sharpness");
    // Ours: the upscaler that chose itself and in two starts never came to run (they ended before): Off, for good.
    if (const std::string s = settings.Get("upscaler_itself", ""); s == "1" || s == "2") {
      settings.values["upscaler_itself"] = s == "1" ? "2" : "no";
      if (s == "2") {
        REXLOG_WARN("BF upscaler: the one that chose itself did not run in two starts: off");
        settings.values["cvar.bf_temporal"] = "off";
        rex::cvar::SetFlagByName("bf_temporal", "off");
      }
      settings.Save();
    }
    // A temporal upscaler the last start found this GPU does not run: one it does (TemporalFallback). Ours: or one whose
    // library is not beside the program any more.
    const std::string t = rex::cvar::GetFlagByName("bf_temporal");
    // (An answer from before our rule changed or with other libraries says nothing: it is asked again.)
    const std::string runs = settings.Get("temporal_support_files", "") != bf::reborn::upscaler_files()
        ? std::string()
        : bf::reborn::upscalers_with_files(settings.Get("temporal_support", ""), bf::reborn::upscaler_files());
    if (const std::string to = TemporalFallback(t, runs); to != t) {
      REXLOG_INFO("BF upscaler: {} does not run here (its last start found, or its library is missing): {} instead", t,
                  to);
      settings.values["cvar.bf_temporal"] = to;  // ours: so the row does not ask for a restart
      settings.Save();
      rex::cvar::SetFlagByName("bf_temporal", to);
    }
    ApplyUpscaler(true, settings.Get("nis_support", ""));
  }
  if (auto it = settings.values.find("fullscreen"); it != settings.values.end())
    rex::cvar::SetFlagByName("fullscreen", it->second == "on" ? "true" : "false");
  set("monitor", "monitor");
  set("window_width", "window_width");
  set("window_height", "window_height");
  if (auto it = settings.values.find("letterbox"); it != settings.values.end())
    rex::cvar::SetFlagByName("present_letterbox", it->second == "on" ? "true" : "false");
  // VSync, as King Kong's row: off lets frames show at once (tearing allowed, Vulkan's immediate or mailbox
  // present), on waits for the screen's refresh. Our renderer takes it from native_x_renderer_present_mode, before
  // its swap chain is made (TekRantGaming, 15 Nov 2026: "on equals vsync on, off equals vsync off"; until then On
  // set only the SDK's own presenters' options and NativeXRenderer went on with MAILBOX): on is FIFO, off IMMEDIATE
  // (else MAILBOX, else FIFO). Not MAILBOX for off: NVIDIA's queues frames at the screen's rate (D107), and in
  // borderless fullscreen it held TekRantGaming's RTX 4070 Ti to 120 FPS on a 120 Hz screen with Unlimited and V-Sync off
  // (0.4.7-indev3: 8.34 ms a frame, 7 ms of it waiting for the GPU, 1 ms of work).
  // The renderer asks AMD's and Intel's libraries whether this GPU runs FSR and XeSS only when no earlier start's answer
  // is kept for this GPU (15 Nov 2026: loading them at every start cost about 110 MB, and a vendor library's start on
  // a driver it was never tried with is a crash risk). NoteTemporalSupport keeps the answer with the GPU's name and
  // drops it when the GPU changes, so the next start asks again.
  // Ours: a library that ends the program while it is asked would do so at every start. So the settings say before that
  // it is asked (",?,"), and after two such starts without an answer nothing is asked again on this GPU.
  // An answer that other libraries gave does not count (upscaler_files.h).
  const std::string libraries = bf::reborn::upscaler_files();
  const std::string answer =
      settings.Get("temporal_support_files", "") == libraries ? settings.Get("temporal_support", "") : std::string();
  const bool temporal_known = kTemporalUpscalers && !answer.empty() && answer != ",?," &&
                              !settings.Get("temporal_support_gpu", "").empty();
  if (kTemporalUpscalers && !temporal_known && !REXCVAR_GET(server) && !settings.values.empty() &&
      !ThisPcHardware().gpu_name.empty()) {
    settings.values["temporal_support"] = answer.empty() ? ",?," : ",?,?,";
    settings.values["temporal_support_gpu"] = ThisPcHardware().gpu_name;
    settings.values["temporal_support_files"] = libraries;
    settings.Save();
  }
  rex::cvar::SetFlagByName("native_x_renderer_check_temporal", kTemporalUpscalers && !temporal_known ? "true" : "false");
  // Ours: the device is made for each upscaler that runs here, so that any of them can be chosen while playing.
  rex::cvar::SetFlagByName("bf_upscaler_device",
                           !kTemporalUpscalers ? "none" : temporal_known ? bf::reborn::upscalers_with_files(answer, libraries) : "all");
  // Intel XeSS can be chosen live (NativeXRenderer D804) only on a Vulkan device made with its extensions: made so
  // wherever XeSS may be offered (this GPU's kept answer lists it, or none is kept yet).
  const std::string kept_support = settings.Get("temporal_support", "");
  rex::cvar::SetFlagByName("native_x_renderer_xess_device",
                           kTemporalUpscalers && (kept_support.empty() || kept_support.find(",xess,") != std::string::npos)
                               ? "true" : "false");
  // No saved choice is Off, as the row shows it.
  {
    const auto it = settings.values.find("vsync");
    const bool on = it != settings.values.end() && it->second == "on";
    const char* tear = on ? "false" : "true";
    rex::cvar::SetFlagByName("d3d12_allow_variable_refresh_rate_and_tearing", tear);
    rex::cvar::SetFlagByName("vulkan_allow_present_mode_immediate", tear);
    rex::cvar::SetFlagByName("vulkan_allow_present_mode_mailbox", tear);
    rex::cvar::SetFlagByName("native_x_renderer_present_mode", on ? "vsync" : "immediate");
  }
}

// The player's name and id (live_layers.cpp): each game its own, so no two players log in as the runtime's "User"
// (the backend renames the second, and a renamed player's game crashes joining). Made at the first start and saved:
// player_name (letters, digits and spaces, at most 15) and player_id (the XUID's low word). bf_player_name wins.
void SetPlayerIdentity(const std::string& name, uint32_t id);  // live_layers.cpp
void StartNameCheck(const std::string& name, uint32_t player_id);  // below
void SetCareerCode(const std::string& code);                       // below
void ApplyPlayerIdentity(const fs::path& user_dir) {
  if (REXCVAR_GET(server)) return;  // a dedicated server keeps the runtime's profile
  Settings settings;
  settings.path = user_dir / "bf1943-settings.txt";
  settings.Load();
  auto clean = [](std::string name) {
    return player_name::Clean(name, true);  // letters, digits, spaces, underscores, and a trademark sign at the end
  };
  std::random_device random;
  bool changed = false;
  std::string name = clean(settings.Get("player_name", ""));
  // A saved name with profanity (our filter, text_filter.h; TekRantGaming, 11 Nov 2026: "we can't allow them to have
  // the name at all. They'll have to select a new name"): never used. A made up one stands in, the name counts as not
  // chosen, so BF does not sign in before the launcher's name page has a new one (player_name_refused: that page shows
  // on its own, with why).
  if (!name.empty() && !text_filter::NameAllowed(name)) {
    REXLOG_INFO("BF name: the saved name is not allowed (profanity): the player chooses a new one");
    name.clear();
    settings.values["player_name_chosen"] = "";
    settings.values["player_name_refused"] = "1";
  }
  if (name.empty()) {
    name = "Soldier" + std::to_string(1000 + random() % 9000);
    settings.values["player_name"] = name;
    changed = true;
  }
  uint32_t id = 0;
  try {
    id = static_cast<uint32_t>(std::stoul(settings.Get("player_id", "0"), nullptr, 16));
  } catch (...) {
  }
  if (!id) {
    while (!id) id = random();
    char text[9];
    std::snprintf(text, sizeof(text), "%08X", id);
    settings.values["player_id"] = text;
    changed = true;
  }
  // This installation's own career key (0.4.8.13, docs/STATS.md): what a player without a protected name earns waits under
  // it, and becomes theirs when they protect a name (ProtectName makes it the recovery code then). Never shown before that.
  // Ours: a guest in a split screen has none, so nothing of theirs is kept anywhere (split-screen.md).
  if (!bf::reborn::split_screen::guest() && account::NormalizeCode(settings.Get("career_code", "")).empty()) {
    if (const std::string code = account::NewCode(); !code.empty()) settings.values["career_code"] = code, changed = true;
  }
  if (changed) settings.Save();
  if (const std::string forced = clean(REXCVAR_GET(bf_player_name)); !forced.empty()) {
    if (text_filter::NameAllowed(forced)) name = forced;
    else REXLOG_INFO("BF name: bf_player_name is not allowed (profanity): not used");
  }
  SetPlayerIdentity(name, id);
  SetAccount(settings.Get("account_code", ""), settings.Get("account_name", ""));
  SetCareerCode(settings.Get("career_code", ""));
  clan::SetSavedTag(settings.Get("clan_tag", ""));  // sent once the name check has the name (clan_tags.h)
  StartNameCheck(name, id);
}

// Two players with the same name (TekRantGaming, 7 Nov 2026: "give them a number at the end"): before the game logs in, the
// backend's registry gives this player's name, or it with the smallest free number (TekRantGaming2), and holds it for this
// player's id (server/plasma.py free_name). Asked on a thread from the start; the answer is waited for (3 s at most)
// just before the game starts (bf1943_app.h OnPreLaunchModule), so the game only ever sees the one name. The
// backend's own rename at login is the last resort: a game that sees another name than the backend's crashes
// joining (live_layers.cpp). The saved name stays the player's; the number is for this session.
namespace {
struct NameCheck {
  std::mutex mutex;
  std::condition_variable done_cv;
  bool done = false;
  std::string answer;
  uint32_t id = 0;
};
std::shared_ptr<NameCheck> g_name_check;
}  // namespace
uint32_t OnlinePlayerId();          // live_layers.cpp
const std::string& PlayerName();   // live_layers.cpp

// ---- Protect your name (account_key.h; the backend's accounts, server/plasma.py). The player's recovery code and the
// name it protects (settings account_code, account_name), for the name check and the stats, which run off the menu.
namespace {
std::mutex g_account_mutex;
std::string g_account_code, g_account_name, g_career_code;
AccountNews g_account_news;
bool SameName(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
  return true;
}
}  // namespace
void SetAccount(const std::string& code, const std::string& name) {
  std::lock_guard lock(g_account_mutex);
  g_account_code = code, g_account_name = name;
}
// The code, when it protects this name (any case), or the account has a name: else empty. A name check under another
// name is signed too: a team owner (server/plasma.py TEAM_OWNERS) plays under any of their names with one code, and for
// anyone else the backend answers it as a plain one.
std::string AccountCodeFor(const std::string& name) {
  std::lock_guard lock(g_account_mutex);
  return !g_account_code.empty() && (!g_account_name.empty() || SameName(g_account_name, name)) ? g_account_code
                                                                                                 : std::string();
}
void SetCareerCode(const std::string& code) {
  std::lock_guard lock(g_account_mutex);
  g_career_code = account::NormalizeCode(code);
}
// The code whose key this player's career is kept under: the protected name's, else the installation's own.
std::string CareerCodeFor(const std::string& name) {
  const std::string code = AccountCodeFor(name);
  std::lock_guard lock(g_account_mutex);
  return code.empty() ? g_career_code : code;
}
AccountNews TakeAccountNews() {
  std::lock_guard lock(g_account_mutex);
  AccountNews news = g_account_news;
  g_account_news = {};
  return news;
}
// One signed request: a challenge first, then the op with the account's key, the text signed ("op|nonce|fields") and
// its signature. False when the backend gave no challenge (a LAN backend, or one from before accounts) or no answer.
bool SignedRegistryRequest(const std::string& code, const std::string& op, const std::string& fields, std::string& reply,
                           const std::string& to) {
  std::string first;
  if (!RegistryRequest("{\"op\": \"challenge\"}", first, to)) return false;
  const std::string nonce = JsonField(first, "nonce");
  if (nonce.size() != 32) {
    reply = first;  // its "why": "lan" (a LAN backend keeps no accounts), "too_many"
    return false;
  }
  const account::Key key = account::KeyFromCode(code);
  const std::string text = op + "|" + nonce + (fields.empty() ? "" : "|" + fields);
  const std::string request = "{\"op\": \"" + op + "\", \"key\": \"" + account::PublicHex(key) + "\", \"signed\": \"" +
                              text + "\", \"sig\": \"" + account::Sign(key, text) + "\"}";
  return RegistryRequest(request, reply, to);
}

void StartNameCheck(const std::string& name, uint32_t player_id) {
  if (REXCVAR_GET(server) || REXCVAR_GET(bf_online_host).empty() || name.empty()) return;
  auto check = std::make_shared<NameCheck>();
  check->id = player_id;
  g_name_check = check;
  char id[9];
  std::snprintf(id, sizeof(id), "%08X", OnlinePlayerId());
  const std::string request = "{\"op\": \"name\", \"name\": \"" + name + "\", \"id\": \"" + id + "\"}";
  // A protected name signs in for it (the backend holds it for this player then, and gives the account's progress).
  // Any other name is signed with this installation's own key, so its career is known at a join (server/career_desk.py).
  const std::string code = CareerCodeFor(name), signed_fields = name + "|" + id;
  std::thread([check, request, code, signed_fields] {
#if defined(_WIN32)
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    std::string reply, answer;
    bool asked = false;
    if (!code.empty()) {
      asked = SignedRegistryRequest(code, "name", signed_fields, reply) && !JsonField(reply, "name").empty();
      if (!asked) REXLOG_WARN("BF account: the backend took no signed name check (an older backend?): asked plainly");
    }
    if (!asked) reply.clear(), asked = RegistryRequest(request, reply);
    if (asked) {
      answer = JsonField(reply, "name");
      AccountNews news;
      news.any = true;
      news.protected_name = JsonField(reply, "protected") == "true";
      news.other_owner = JsonField(reply, "protected_by_other") == "true";
      news.team_name = JsonField(reply, "team_name") == "true";
      news.name = answer;
      if (news.team_name) REXLOG_INFO("BF account: the name asked for is kept for the Reborn team");
      news.progress = JsonField(reply, "progress_text");
      if (news.protected_name) REXLOG_INFO("BF account: signed in for the protected name {}", answer);
      if (news.other_owner) REXLOG_INFO("BF account: the name asked for is another player's protected name");
      std::lock_guard lock(g_account_mutex);
      g_account_news = news;
    }
    {
      std::lock_guard lock(check->mutex);
      check->answer = answer;
      check->done = true;
      check->done_cv.notify_all();
    }
    if (!answer.empty()) clan::SendOwnTag(answer, OnlinePlayerId());  // the clan tag, for the name the backend gave
  }).detach();
}
// A LAN match (its own backend, `registry`): a note this player's key signed for its server, so what they earn there counts too
// (careers.cpp, server/career_desk.py voucher). Good for a few days, for one name, and only to add to this player's career.
// It is asked again until the match's backend says that what is played there reaches the Reborn servers (CareerCounts).
std::atomic<int> g_career_counts{0};       // the LAN match: 0 not known, 1 yes, 2 later (kept on the host's disk), 3 not recorded
std::atomic<uint32_t> g_voucher_turn{0};  // the newest thread below; an older one ends
int CareerCounts() { return g_career_counts.load(); }
void StopCareerVoucher() { ++g_voucher_turn, g_career_counts = 0; }  // back on the main servers
static int64_t UnixNow() { return careers::UnixNow(); }
// day: since 1970, by the backend's clock when it said (this PC's may be wrong, and a note of another month is refused).
std::string CareerVoucher(const std::string& name, const std::string& code, int64_t day) {
  const account::Key key = account::KeyFromCode(code);
  std::random_device rd;
  const std::string text = fmt::format("play|{}-{:08x}{:08x}|{}|{:08X}", day, uint32_t(rd()), uint32_t(rd()), name, OnlinePlayerId());
  return "{\"op\": \"career_voucher\", \"key\": \"" + account::PublicHex(key) + "\", \"signed\": \"" + text + "\", \"sig\": \"" +
         account::Sign(key, text) + "\"}";
}
void SendCareerVoucher(const std::string& registry) {
  if (REXCVAR_GET(server)) return;
  const uint32_t turn = ++g_voucher_turn;
  g_career_counts = 0;
  std::thread([registry, turn] {
#if defined(_WIN32)
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    const std::string name = PlayerName(), code = CareerCodeFor(name);
    if (code.empty()) return;
    int64_t day = UnixNow() / 86400;
    std::string voucher = CareerVoucher(name, code, day);
    std::string said;
    for (int refused = 0; g_voucher_turn == turn;) {
      std::string reply, counts;
      if (RegistryRequest(voucher, reply, registry)) {
        if (JsonField(reply, "ok") == "true") counts = JsonField(reply, "counts");
        g_career_counts = counts == "yes" ? 1 : counts == "later" ? 2 : 3;
        if (counts != said) REXLOG_INFO("BF careers: the LAN match has this player's note; its results reach the Reborn servers: {}", counts);
        said = counts;
        if (const int64_t now = std::atoll(JsonField(reply, "now").c_str()); now > 0 && now / 86400 != day) {
          REXLOG_INFO("BF careers: the note is signed again: the backend's day is {} days from this one's", now / 86400 - day);
          day = now / 86400, voucher = CareerVoucher(name, code, day);
          continue;
        }
      } else if (reply.empty() && ++refused == 10) {
        g_career_counts = 3;  // a backend that knows no careers (one that starts answers by then)
      }
      for (int i = 0; i < (said.empty() ? 6 : 30) && g_voucher_turn == turn; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(500));
    }
  }).detach();
}
// While the game runs, on the main backend `registry` (private_match.cpp, once): this player stays signed in for their career (a
// join finds it by that: the backend not reached at the start, or a game open for days, must not leave a match uncounted), and
// what a match hosted here could not send goes as soon as the backend answers.
void StartCareerKeeper(const std::string& registry) {
  if (REXCVAR_GET(server)) return;
  std::thread([registry] {
#if defined(_WIN32)
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    using Clock = std::chrono::steady_clock;
    auto sign_at = Clock::now() + std::chrono::seconds(10), send_at = Clock::now();  // (the name check signs in at the start)
    std::string signed_as;
    for (;; std::this_thread::sleep_for(std::chrono::seconds(2))) {
      const auto now = Clock::now();
      const std::string name = PlayerName(), code = CareerCodeFor(name);
      if (name.empty() || code.empty()) continue;
      if (now >= send_at) {
        const fs::path dir = PrivateMatchUserDir();
        bool good = true;
        if (!dir.empty() && !PrivateMatchRuns()) good = careers::TakeLeftovers(dir);
        if (!dir.empty() && good && careers::Leftovers(dir))
          good = careers::SendLeftovers(dir, registry, [&](const std::string& key, int64_t today) {
            return key == account::PublicHex(account::KeyFromCode(code)) ? CareerVoucher(name, code, (today ? today : UnixNow()) / 86400)
                                                                         : std::string();
          });
        send_at = Clock::now() + std::chrono::seconds(good ? 5 : 45);
      }
      if (now >= sign_at || (!signed_as.empty() && signed_as != name + code)) {
        std::string reply;
        const bool ok = SignedRegistryRequest(code, "name", fmt::format("{}|{:08X}", name, OnlinePlayerId()), reply, registry) &&
                        !JsonField(reply, "name").empty();
        if (ok && signed_as.empty()) REXLOG_INFO("BF careers: signed in for this player's career");
        if (ok) signed_as = name + code, send_at = Clock::now();  // (the servers answer: what waits goes now)
        sign_at = Clock::now() + (ok ? std::chrono::seconds(1800) : std::chrono::seconds(20));
      }
    }
  }).detach();
}
uint32_t PlayerId();  // live_layers.cpp
void NameChosen(const std::string& name) {
  SetPlayerIdentity(name, PlayerId());
  StartNameCheck(name, PlayerId());
}
// The answer, if it is in (true then, or with abandon: the check is dropped, the name stays as chosen).
bool PollNameCheck(bool abandon) {
  const auto check = g_name_check;
  if (!check) return true;
  std::unique_lock lock(check->mutex);
  if (!check->done && !abandon) return false;
  const std::string answer = check->done ? check->answer : std::string();
  const bool done = check->done;
  lock.unlock();
  g_name_check.reset();
  if (!done) REXLOG_INFO("BF name: the backend did not answer in 3 s; playing as {}", PlayerName());
  else if (!answer.empty() && answer != PlayerName()) {
    REXLOG_INFO("BF name: {} is taken online; playing as {} this time", PlayerName(), answer);
    SetPlayerIdentity(answer, check->id);
  } else if (!answer.empty()) {
    REXLOG_INFO("BF name: {} is free online", answer);
  }
  return true;
}
void FinishNameCheck() {
  const auto check = g_name_check;
  if (!check) return;
  std::unique_lock lock(check->mutex);
  check->done_cv.wait_for(lock, std::chrono::seconds(3), [&] { return check->done; });
  const std::string answer = check->done ? check->answer : std::string();
  lock.unlock();
  g_name_check.reset();
  if (!check->done) {
    REXLOG_INFO("BF name: the backend did not answer in 3 s; playing as {}", PlayerName());
  } else if (answer.empty()) {
    REXLOG_INFO("BF name: no answer from the backend; playing as {}", PlayerName());
  } else if (answer != PlayerName()) {
    REXLOG_INFO("BF name: {} is taken online; playing as {} this time", PlayerName(), answer);
    SetPlayerIdentity(answer, check->id);
  } else {
    REXLOG_INFO("BF name: {} is free online", answer);
  }
}

bool GraphicsPanelOpen();               // f8_panel.cpp
void GraphicsPanelPad(uint16_t buttons);  // f8_panel.cpp
// Our menus, the graphics panel (F8) or the match admin's panel (F9) have the controller and the mouse.
bool MapEditorActive();  // map_editor.cpp: the editor's flying camera has the mouse and keys
// map_editor.cpp's start window: the editor's own match (game_menu_launcher.inc HostEditorMatch).
bool HostMapEditorMatch(const std::string& map_key, const std::string& title, const fs::path& maps_dir,
                        const fs::path& control, std::string* why) {
  if (!g_menu) {
    if (why) *why = "The menu is not ready yet.";
    return false;
  }
  return g_menu->HostEditorMatch(map_key, title, maps_dir, control, why);
}
bool GameMenuOpen() {
  return (g_menu && g_menu->open()) || GraphicsPanelOpen() || world::AdminPanelOpen() || MapEditorActive();
}
bool LauncherShowing() { return g_menu && g_menu->ShowingLauncher(); }
bool ShaderScreenShowing() { return g_menu && g_menu->ShowingShaders(); }
bool LoadingPageCovers() { return g_menu && g_menu->LoadingCovers(); }  // ours, for frame_rate.cpp
bool LevelIsMade() { return g_level_is_made.load(std::memory_order_relaxed); }  // ours, for it too
bool DrawPresetTest(ImGuiIO& io) { return g_menu && g_menu->DrawFit(io); }  // ours, for benchmark_overlay.cpp
void QuitEditorApp() {  // map_editor.cpp: the editor app's Quit
  if (g_menu) g_menu->QuitNow();
}
bool LauncherKeyboardLast() { return g_menu && g_menu->KeyboardLast(); }
// look.cpp (the vehicle mouse's stick): the game's own Vertical look is Inverted (GstInput Scheme2FlipY).
bool GameVerticalLookInverted() { return g_menu && g_menu->GameFlipY(); }
// input_settings.cpp: the game's own Invert camera and its layouts that look around with the left stick, on foot.
bool GameLookInverted() { return g_menu && g_menu->FootFlipY(); }
bool GameLookOnLeft() { return g_menu && g_menu->FootSouthpaw(); }
// auto_join.cpp (the game's pad reads) and look.cpp (the mouse): the device used in the match, for the HUD's prompts.
void NoteMatchDevice(bool keyboard) {
  if (g_menu && !g_menu->open()) g_menu->NoteMatchDevice(keyboard);
}
std::string MenuSetting(const std::string& key, const std::string& def) { return g_menu ? g_menu->Setting(key, def) : def; }
void SetMenuSetting(const std::string& key, const std::string& value) {
  if (g_menu) g_menu->SetSetting(key, value);
}
fs::path MenuUserDir() { return g_menu ? g_menu->UserDir() : fs::path(); }
// King Kong's rule exactly (its shader_prepared.h; TekRantGaming, 11 Nov 2026: shaders compile when the game files
// are first given, then never again until the game updates, when they are all compiled again; "Copy Kong exactly").
// At each start (bf1943_app.h, before the shaders are prepared and before the renderer opens its storage):
// - shaders prepared for another version: an update; the old shader and pipeline cache is deleted and the shader page
//   builds a fresh set, "UPDATED TO VERSION", then the main menu (update.cpp; TekRantGaming, 16 Nov 2026, v0.4.7);
// - prepared for this version (shaders_prepared_for, written once the page has compiled them all) and the renderer's
//   storage still there: no shader page; the renderer makes its stored pipelines behind the menus, from the driver's
//   cache (pipelines first met in play are kept in the storage and made the same way at the next start);
// - otherwise (a first start, a setup closed half way, a cache someone deleted): the shader page.
namespace {
std::atomic<bool> g_shaders_after_update{false};  // set at the start (the runtime's thread), read by the menu
std::atomic<bool> g_shaders_prepared{false};
}
void CheckShadersAfterUpdate(const fs::path& user_dir, const fs::path& cache) {
  Settings settings;
  settings.path = user_dir / "bf1943-settings.txt";
  settings.Load();
  const std::string prepared_for = settings.Get("shaders_prepared_for", "");
  g_shaders_after_update = update::PrepareShadersAfterUpdate(cache, prepared_for);
  std::error_code ec;
  const bool storage = fs::is_regular_file(cache / "renderer" / "5841097E.pipelines", ec);
  g_shaders_prepared = !g_shaders_after_update && prepared_for == BfVersion() && storage;
  if (g_shaders_prepared)
    REXLOG_INFO("BF shaders: prepared for v{} already: no shader page, the stored pipelines are made behind the menus",
                BfVersion());
  else if (!g_shaders_after_update)
    REXLOG_INFO("BF shaders: not prepared for v{} yet ({}): the shader page compiles them", BfVersion(),
                prepared_for.empty() ? "never prepared: a first start, or a setup closed before they were done"
                                     : "the renderer's storage is gone");
}
bool ShadersAfterUpdate() { return g_shaders_after_update; }
bool ShadersPreparedAtStart() { return g_shaders_prepared; }
// For auto_join.cpp: BF signs in by itself behind the launcher (Start through its films and title) once allowed.
bool LauncherLetsGameSignIn() { return g_menu && LauncherWalks().load(std::memory_order_relaxed); }
// The first start's setup (bf1943_app.h, OnFinalizePaths): shown until the game is installed.
void BeginGameSetup(const fs::path& game_dir, std::function<void(fs::path)> done) {
  if (g_menu) g_menu->BeginSetup(game_dir, std::move(done));
}
// Whether the first start asks for the player's name (bf1943_app.h OnFinalizePaths): they never chose one, our menu
// is on, and no name is forced (bf_player_name; test runs).
bool NameNeeded(const fs::path& user_dir) {
  // Since 8 Nov 2026 the name is the launcher's page 3, shown while the game boots (game_menu_launcher.inc): BF signs
  // in only once it is chosen (LauncherWalks).
  return false;
  if (!g_menu || REXCVAR_GET(server) || !REXCVAR_GET(bf_launcher) || !REXCVAR_GET(bf_player_name).empty()) return false;
#if defined(BF_DEV_TOOLS)
  const char* dev_name = std::getenv("BF_DEV_NAME");
  if (const char* v = std::getenv("BF_AUTO_JOIN"); v && *v == '1' && !(dev_name && *dev_name)) return false;
#endif
  Settings settings;
  settings.path = user_dir / "bf1943-settings.txt";
  settings.Load();
  return settings.Get("player_name_chosen", "") != "1";
}
void BeginNameSetup(std::function<void()> done) {
  if (g_menu) g_menu->BeginName(std::move(done));
}
// Whether a player's start shows the launcher before the game (bf1943_app.h): our menu on, not a server, and not a
// test that joins by itself (BF_AUTO_JOIN=1 without BF_LAUNCHER_TEST=1).
bool GameMenuEnabled();
bool LauncherFirst() {
  const char* a = std::getenv("BF_AUTO_JOIN");
  const char* t = std::getenv("BF_LAUNCHER_TEST");
  return g_menu && GameMenuEnabled() && !(a && *a == '1' && !(t && *t == '1'));
}
void BeginLauncher(std::function<void()> start) {
  if (g_menu) g_menu->BeginLauncher(std::move(start));
}
// The game folder the player chose at setup (an unpacked game used where it is), or empty.
fs::path SavedGameDir(const fs::path& user_dir) {
  Settings settings;
  settings.path = user_dir / "bf1943-settings.txt";
  settings.Load();
  return settings.Get("game_dir", "");
}
bool GameMenuEnabled() { return REXCVAR_GET(bf_launcher) && !REXCVAR_GET(server); }
// For perf_overlay.cpp: 0 bold, 1 semibold.
ImFont* MenuFont(int which) { return which == 0 ? g_fonts.bold : g_fonts.item; }
uint16_t PulsedButtons();  // input_settings.cpp
// From the pad hook (auto_join.cpp) at each read: the controller's whole state, for the controller page's slots
// (CapturePad), without what the keyboard and mouse or our own presses gave it.
void GameMenuPadRaw(const uint8_t* gamepad) {
  if (!g_menu) return;
  GameMenu::RawPad p;
  p.buttons = uint16_t(uint16_t(gamepad[0] << 8 | gamepad[1]) & ~rex::input::mnk::LastKeyButtons() & ~PulsedButtons());
  p.lt = rex::input::mnk::LastKeyTrigger(false) ? 0 : gamepad[2];
  p.rt = rex::input::mnk::LastKeyTrigger(true) ? 0 : gamepad[3];
  const int keys[4] = {rex::input::mnk::LastKeyLeftStick(false), rex::input::mnk::LastKeyLeftStick(true),
                       rex::input::mnk::LastKeyRightStick(false), rex::input::mnk::LastKeyRightStick(true)};
  for (int a = 0; a < 4; ++a)
    p.axis[a] = int16_t(std::clamp(int(int16_t(gamepad[4 + 2 * a] << 8 | gamepad[5 + 2 * a])) - keys[a], -32767, 32767));
  g_menu->PadRaw(p);
}
void GameMenuPad(uint16_t buttons, int16_t lx, int16_t ly) {
  GraphicsPanelPad(buttons);  // open (F8 only), the controller is its own
  if (GraphicsPanelOpen()) return;
  if (g_menu) g_menu->Pad(buttons, lx, ly, true);  // closed: it only watches for the way back from BF's pause screens
}
bool GameMenuPassing() { return g_menu && g_menu->passing(); }
void GameMenuPassingKey(uint16_t xinput) {
  if (g_menu) g_menu->PassingKey(xinput);
}
void NoteGameMenuSignal() {
  const int64_t now = std::chrono::steady_clock::now().time_since_epoch().count();
  const int64_t last = g_game_menu_signal_at.exchange(now, std::memory_order_relaxed);
  native_x_renderer::NoteGameMenu();  // ultrawide: the 2D layer is a menu, kept together in the middle
  // Once each time one comes up (its calls come about once a second): in a match it should never be.
  if (!last || std::chrono::steady_clock::duration(now - last) > std::chrono::seconds(3))
    REXLOG_INFO("BF menu: the game's own menu screen is up (its couch call){}", InMatch() ? ", in a match" : "");
}
bool TakeEscapePress() { return g_escape_press.exchange(false, std::memory_order_relaxed); }
// Tests (the match script's "esc"): the keyboard's Esc as our menu sees it with the menu closed.
void PressEscapeForTest() { g_escape_press.store(true, std::memory_order_relaxed); }
void ShowGameMenu() {
  if (g_menu) g_menu->Show();
}
void ShowPauseMenu() {
  if (g_menu) g_menu->ShowPause();
}
void ShowLostNotice() {
  if (g_menu) g_menu->ShowLost();
}

}  // namespace bf1943
