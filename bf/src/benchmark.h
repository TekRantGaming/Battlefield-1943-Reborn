// The built-in benchmark (docs/BENCHMARK.md): a scripted, repeatable run over the game's maps at the player's own
// settings, measured frame by frame, with a live overlay, a results page and a saved report to compare builds with.
//
// Who does what:
//   benchmark.cpp          the run: its timeline of scenes and shots, the camera, the measuring, the report
//   benchmark_report.cpp   the figures and the report's files (offline tests: bf/tests/benchmark_tests.cpp)
//   benchmark_overlay.cpp  the live overlay over the game
//   game_menu_benchmark.inc  the menu's Benchmark page, the results page, the match the run plays in
//   server_rotation.cpp    the benchmark's match server loads each scene's level when asked (bf_benchmark_dir)
// The game's hooks call in: the swap (frame_stats.cpp) for each frame, the pad read (auto_join.cpp) for the camera.
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <rex/ppc/context.h>

#include "benchmark_report.h"

namespace bf1943::benchmark {

// What the player chose (the Benchmark page), or the command line's --bf_benchmark.
struct Options {
  std::vector<std::string> sections;  // "classic", "reborn", "settings", "features"; empty: the full run
  bool features = false;              // Feature cost after the full run (about 3 minutes more)
  int passes = 1;                     // 1 or 3 (1 to 5 from the command line)
  bool keep_limit = false;            // the player's frame limit and VSync kept (off: both off for the run)
  std::filesystem::path out;          // the report's folder; empty: <user>/benchmarks/<yyyymmdd-hhmmss>
  bool quit = false;                  // the command line's: the game quits once the report is written
  // The settings ladder's steps (the menu's graphics presets, Potato to Ultra): each preset's name and the settings of
  // it that apply at once (cvar, value). Fewer than five: the ladder plays the ones given.
  std::vector<std::pair<std::string, std::vector<std::pair<std::string, std::string>>>> ladder;
};

// The picture as the run starts, for the report (the menu reads its settings).
struct Picture {
  int output_w = 0, output_h = 0, render_w = 0, render_h = 0;
  std::string upscaler, preset, api;
  double refresh_hz = 0, cap_fps = 0;
  bool vsync = false;
  std::map<std::string, std::string> settings;
};

// The match the run plays in, for the menu to host (game_menu_benchmark.inc): the first scene's map and the server's
// own settings. The menu hosts it as a LAN match only this PC answers, joins it, and leaves it when the run ends.
struct MatchRequest {
  std::string map;  // a rotation key: wake, guadalcanal, iwo, coral
  int event = 0;    // the first scene's event (0 Classic)
  int bots = 63, size = 64;
  std::string dir;  // the folder the server and this game share (bf_benchmark_dir)
  std::vector<std::pair<std::string, std::string>> extra;  // the server's other settings
  // The weather system and the day's clock on (a run with Reborn Operations scenes or the ladder): those scenes' worlds
  // are set through the match's admin channel; Classic scenes draw the original world on this PC (SetClassicWorld).
  bool weather_system = false;
};


// The run's phases, as the overlay and the menu see them.
enum class Phase {
  kIdle,       // no run
  kJoining,    // the match is being hosted and joined
  kLoading,    // a scene's level is loading (not measured)
  kSettling,   // the scene's first view held for 5 s: shaders, streaming (not measured)
  kMeasuring,  // a scene's shots, measured
  kWriting,    // the report being written
  kFinished,   // the report is written: the menu leaves the match and shows the results
};

// ---- The menu's calls (the UI thread)
// Starts a run: the timeline made from the options; `match` says what to host. False with the reason (translated).
bool Begin(const Options& options, const std::filesystem::path& user_dir, const Picture& picture, MatchRequest* match,
           std::string* why);
// Every menu draw, open or not: the timeline goes on (levels asked, scenes started and ended), the report written at
// the end.
void Tick();
// The player cancelled (B, Esc, Back), or the match was lost: the run ends; what was measured is written as an
// incomplete report. `why` goes into the report's notes (English).
void Cancel(const std::string& why);
// A run whose match could not even be hosted: dropped, no report, the settings back.
void Abort();
// ours: the scene of the preset test (menu/preset_test.inc), one view of the battle for as long as it is wanted. The seconds
// since it is measured (-1: not yet, or no longer), its frames' times in ms between two of those seconds, and its end.
double FitTime();
std::vector<float> FitFrames(double from, double to);
void FitEnd();
Phase PhaseNow();
bool Running();  // from Begin until the report is written and taken (any phase but kIdle)
// The run is over (finished or cancelled, its report written): the folder, and the report to show. Once.
bool TakeFinished(std::filesystem::path* folder, std::shared_ptr<const Report>* report);
// The scenes a run with these options plays (the page's list), and its length with loading, in seconds.
struct SceneInfo {
  std::string section, id, title;  // English titles (translated where drawn)
  double seconds = 0;              // measured
};
std::vector<SceneInfo> TimelineFor(const Options& options);
double EstimateSeconds(const Options& options);
// The sections that have scenes in this build ("classic", "reborn", "settings", "features"), in the page's order.
std::vector<std::string> Sections();
// The frame time graph's columns for a saved report (frames.csv, pass 1: the peak frame time in each column).
std::vector<float> LoadGraph(const std::filesystem::path& folder, size_t columns);
// The options of the last run started (the results page's Run again).
Options LastOptions();
// The newest earlier reports in <user>/benchmarks, newest first (the page's Last results and Compare with).
std::vector<std::filesystem::path> SavedReports(const std::filesystem::path& user_dir, size_t max = 20);
std::shared_ptr<const Report> LoadReport(const std::filesystem::path& folder, std::string* why = nullptr);
// ours: the results wait in the run's folder until the results page has been up (a file unseen.txt beside them), and what
// is measured is written after every scene. So a run whose page never came up, because the game crashed or was closed on
// the way there, still has its results: the menu shows the newest of them at the next start. Once: a page that itself
// ended the game must not do it at every start.
bool TakeUnseen(const std::filesystem::path& user_dir, std::filesystem::path* folder, std::shared_ptr<const Report>* report);
void NoteSeen(const std::filesystem::path& folder);  // the page has been up
void NoteClosed();  // the game closes as it should: results of a run in its middle wait for nobody

// ---- The game's hooks
void Frame();  // frame_stats.cpp: each presented frame (the game's swap), on the game's thread
// auto_join.cpp's pad read, on the game's thread: the camera's matrix written; the pad taken from the game while the
// run is in a match (B, Back or Start cancels). `hidden`: our menu or the menu driver has the pad.
void Pad(PPCContext& ctx, uint8_t* base, uint8_t* pad, bool hidden);
bool WantsSpawn();
// The section of the scene being played or loaded ("classic", "reborn", "settings", "features"; empty: no run): the look the
// game gives its match (Classic's original look, Reborn Operations' own).
std::string SceneSection();  // auto_join.cpp: the soldier spawned on each scene's level (as the map editor's)

// ---- The overlay (benchmark_overlay.cpp)
struct LiveView {
  Phase phase = Phase::kIdle;
  std::string section, scene, shot;  // English titles (translated where drawn)
  std::string state;                 // Feature cost's "On" or "Off" for the shot's feature (English; empty: none)
  int scene_index = 0, scene_count = 0, pass = 1, passes = 1;
  double progress = 0;  // 0 to 1 over the whole run (loading counted by its estimate)
  double fps_now = 0, fps_average = 0, low1 = 0;  // this scene's so far
  bool busy = false;   // other programs are using the PC now
  double remaining_s = 0;
  std::vector<float> graph;  // the last frames' times, oldest first
};
LiveView Live();

}  // namespace bf1943::benchmark

struct ImGuiIO;
namespace bf1943 {
// The live overlay (benchmark_overlay.cpp), drawn by the UI hider (free_cam.cpp) once it has hidden our other overlays.
void DrawBenchmarkOverlay(ImGuiIO& io);
}  // namespace bf1943
