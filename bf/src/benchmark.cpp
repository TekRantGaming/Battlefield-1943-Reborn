// The built-in benchmark's run (benchmark.h, docs/BENCHMARK.md).
//
// A run is a timeline of scenes, each a level of its own (a map at a time of day, with its weather and its action),
// each made of shots: a camera move over a few seconds, measured on its own. The timeline is the same every run: the
// camera's place is a function of the wall clock since the scene's measuring began, worked out from the level's
// capture points (the same in every run of a map), so every run sees the same views for the same time.
//
// A scene: its level is asked of the match server (level.txt in the match's folder; server_rotation.cpp loads it as a
// change of map, the bots kept), the game loads it (not measured), the soldier spawns (the menu driver presses it in,
// as the map editor's), the scene's first view is held 5 s (shaders and streaming: not measured), then its shots play,
// each frame's time kept with its scene and shot. A pass is the whole timeline once; with three, the report gives each
// figure's median and how far the passes spread.
//
// Threads: Frame (the swap) and Pad (the pad read) on the game's thread; Tick on the UI thread (the menu's draw); the
// readings' sampler on its own, four times a second. One mutex for all of it: the frame's share is a lock and a push.

#include "benchmark.h"
#include "world_sync.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <deque>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <mutex>
#include <thread>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

#include <native_x_renderer/native_x_renderer.h>

#include "benchmark_script.h"
#include "camera_path.h"
#include <bf/reborn/menu_scene.h>  // ours
#include "capture_points.h"
#include "comms.h"
#include "diagnostics.h"
#include "free_cam.h"
#include "input_device.h"
#include "lang.h"
#include "private_match.h"
#include "report.h"
#include "system_reader.h"

REX_EXTERN(sub_82254B28);  // the client's camera mode switch (free_cam.cpp)
REX_EXTERN(sub_822A7BB0);  // an entity's transform (4 x 4 floats, forward at +32, the position at +48; bots.cpp Position)

namespace bf1943 {
bool InMatch();                // auto_join.cpp: the menu driver's in game stage
bool LevelLoaded();            // auto_join.cpp: the level is in (BF's Loading complete, or later)
uint64_t LevelLoadCount();     // auto_join.cpp: levels loaded so far in this run
bool FrameRateNow(double* fps, double* frame_time_ms);  // frame_stats.cpp
const char* BfVersion();       // pipeline_upload.cpp
extern std::atomic<int64_t> g_local_in_world_since;  // auto_join.cpp: the soldier is in the world (0: not)
}  // namespace bf1943

namespace bf1943::benchmark {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using camera_path::V3;
namespace bs = bf1943::bench_script;

constexpr double kSettleSeconds = 4.0;   // a level's first view held before it is measured (shaders, streaming)
constexpr double kContinueSettle = 1.0;  // a scene that goes on in the level the last one played: its first view held
constexpr double kLoadEstimate = 20.0;   // a level's load, for the time left (not measured)
constexpr double kJoinTimeout = 240.0;   // the match hosted and joined (a first start makes shaders too)
constexpr double kLoadTimeout = 180.0;   // a scene's level in
constexpr double kSpawnWait = 45.0;      // the soldier in the world, else the scene goes on without
constexpr size_t kGraphFrames = 240;

// ------------------------------------------------------------------------------------------------- the timeline

// How a shot's camera moves (all from the level's capture points, sorted by their letters, so every run of a map has
// the same views).
enum class Cam {
  kOrbit,  // a circle around the capture points' middle, high, looking down onto it; a = seconds a lap
  kFlyby,  // a low loop through the capture points, 25 m above each, at a steady speed; a = metres a second
  kClose,  // near the ground at a capture point (b: which, a share of the sorted list), a slow arc around it
  kProps,  // the level's thickest cluster of explosive props (the server's props.txt), set off one by one, every a s
  kBuilding,  // the building nearest that cluster with health (props.txt), brought down a s into the shot
  kStill,     // the settings ladder: round the battle's flag, b seconds into a minute's lap, one slow glide over the
              // whole scene (its place from the scene's time, not the shot's, so a new preset never moves it back)
  kBattle,    // In the battle: near the ground at the bots' battle (bots.cpp's stage: the flag every bot fights for),
              // 20 m from it, a slow 50 degree arc round it, looking at its middle
  kOverBattle,  // Over the battle: a circle round the battle's flag, 70 m out and 35 m up; a = seconds a lap
  kDestruction,  // Destruction: the level's thickest row of buildings brought down one after another (every a s from
                 // 1 s in) and the explosive props round them set off between, the camera gliding along the row
  kAssault,  // the scripted assault (benchmark_script.h, bots.cpp AssaultBot): b 0 chasing its Sherman down the road,
             // 1 over a US soldier's shoulder beside it, 2 over a Japanese defender's shoulder on the bunker's edge
  kTour,     // Feature cost: one slow lap of the island's middle over the whole scene (benchmark_script.h kTour), its
             // place from the scene's time, not the shot's, so a new shot never moves it back
};

// A Reborn Operations shot's world (the match's, set through its admin channel: world_sync.h Request): the hour, the
// clouds, the weather (0 fair to 1 a storm: rain, lightning), the distance and ground fog, the wind. Set a second before
// its shot starts and drawn at once (native_x_renderer SnapWorld), never eased in, so every pass draws the same sky.
struct WorldDef {
  float hour, cloud_cover, weather, fog, ground_fog, wind;
};
constexpr WorldDef kDawnFog{6.2f, 0.30f, 0.00f, 0.15f, 0.85f, 0.15f};
constexpr WorldDef kNoonOvercast{12.5f, 0.85f, 0.35f, 0.10f, 0.00f, 0.60f};
constexpr WorldDef kDuskRain{18.6f, 0.90f, 0.65f, 0.25f, 0.30f, 0.50f};
constexpr WorldDef kNightStorm{22.5f, 1.00f, 1.00f, 0.35f, 0.40f, 0.85f};
constexpr double kWorldLead = 1.0;  // seconds before its shot a world is asked for
// Fog rolling in: late afternoon, the distance and ground fog thickening in four steps.
constexpr WorldDef kFog1{17.0f, 0.60f, 0.20f, 0.15f, 0.20f, 0.30f};
constexpr WorldDef kFog2{17.0f, 0.65f, 0.25f, 0.35f, 0.50f, 0.30f};
constexpr WorldDef kFog3{17.0f, 0.70f, 0.30f, 0.60f, 0.80f, 0.30f};
constexpr WorldDef kFog4{17.0f, 0.75f, 0.35f, 0.90f, 1.00f, 0.30f};
const WorldDef* const kFogRamp[] = {&kFog1, &kFog2, &kFog3, &kFog4};
// The settings ladder's world: dusk with rain and fog, no lightning (a flash would fall in one preset's measure).
constexpr WorldDef kLadderWorld{18.2f, 0.80f, 0.45f, 0.30f, 0.35f, 0.40f};

struct ShotDef {
  const char* id;
  const char* title;  // English (the translation table's key: drawn with TR)
  double seconds;
  Cam cam;
  float a = 0, b = 0;
  const WorldDef* world = nullptr;  // Reborn Operations: the shot's world; null: the scene's as it is
  // Or worlds in turn: `world_steps` of them, each for an equal part of the shot, snapped in as its part begins.
  const WorldDef* const* worlds = nullptr;
  int world_steps = 0;
  bool settle = false;  // the settings ladder's: a preset's settings taking hold, played but not in the figures
  const char* state = nullptr;  // Feature cost's: "On" or "Off", the feature's state, shown after the title
};

struct SceneDef {
  const char* section;  // classic, reborn, settings, features
  const char* id;       // stable across builds: classic.wake
  const char* title;
  const char* map;      // the rotation key the server loads
  int version;          // its script's version: a change makes earlier reports "changed, not comparable"
  std::vector<ShotDef> shots;
  double Seconds() const {
    double s = 0;
    for (const ShotDef& shot : shots) s += shot.seconds;
    return s;
  }
};

const char* SectionTitle(const std::string& id) {
  return id == "classic"    ? N_("Classic")
         : id == "reborn"   ? N_("Reborn Operations")
         : id == "settings" ? N_("Settings, Potato to Ultra")
         : id == "features" ? N_("Feature cost")
                            : "?";
}

// --------------------------------------------------------------------------------------------- feature cost

// Feature cost (docs/BENCHMARK.md): on the Guadalcanal night storm, the camera on one slow lap of the island's middle
// (Cam::kTour), each enhancement turned off, then back on, then off again, in turn: six shots, off (settling), off (2 s
// measured), on (settling), on (4 s measured), off (settling), off (2 s measured), so the scene's slow drift (the view
// gliding on over the ground, the storm's lightning and clouds) falls equally on both sides: "off" is its two 2 s
// together, either side of "on" (a steady change cancels out). "On" is the
// player's own value, or `on` when theirs is off. The world's three are the shot's world with that part taken away.
struct FeatureDef {
  const char* id;
  const char* title;  // the settings page's name (translated with TR)
  const char* cvar;   // a setting that applies at once; null: a world feature
  const char* off;
  const char* on;
  double settle;
  const WorldDef* world_off = nullptr;
};
constexpr WorldDef kStormNoGroundFog{22.5f, 1.00f, 1.00f, 0.35f, 0.00f, 0.85f};
constexpr WorldDef kStormNoFog{22.5f, 1.00f, 1.00f, 0.00f, 0.40f, 0.85f};
constexpr WorldDef kStormNoClouds{22.5f, 0.00f, 1.00f, 0.35f, 0.40f, 0.85f};
constexpr int kFeatureShots = 6;
constexpr int kLadderSteps = 5;  // Potato, Low, Medium, High, Ultra
const std::vector<FeatureDef>& Features() {
  static const std::vector<FeatureDef> f = {
      {"ao", N_("Ambient occlusion"), "native_ao_mode", "0", "1", 1},
      {"gi", N_("Global illumination"), "native_gi_mode", "0", "1", 1},
      {"shadow_quality", N_("Shadow quality"), "native_x_renderer_shadow_scale", "0.000000", "2.000000", 1.5},
      {"soft_shadows", N_("Soft shadows"), "native_x_renderer_soft_shadows", "off", "soft", 1},
      {"reflections", N_("Reflections"), "native_x_renderer_reflection_mode", "0", "1", 1},
      {"sun_rays", N_("Sun rays"), "native_x_renderer_sun_rays", "0", "1", 1},
      {"fast_clouds", N_("Fast clouds"), "native_x_renderer_cloud_checkerboard", "false", "true", 1},
      {"msaa", "MSAA", "native_x_renderer_msaa", "1", "2", 3},
      {"motion_blur", N_("Motion blur"), "bf_motion_blur", "false", "true", 1},
      {"lens_flare", N_("Lens flare"), "native_x_renderer_lens_flare", "false", "true", 1},
      {"lamp_glow", N_("Lamp glow"), "native_x_renderer_lamp_bloom", "false", "true", 1},
      {"rain_lens", N_("Rain on the lens"), "native_x_renderer_rain_lens", "false", "true", 1},
      {"wet_ground", N_("Wet ground"), "native_x_renderer_wetness", "false", "true", 1},
      {"ground_fog", N_("Ground fog"), nullptr, nullptr, nullptr, 2, &kStormNoGroundFog},
      {"fog", N_("Distance fog"), nullptr, nullptr, nullptr, 2, &kStormNoFog},
      {"clouds", N_("Clouds"), nullptr, nullptr, nullptr, 2, &kStormNoClouds},
  };
  return f;
}
// Listed in the report as not measured: they apply at the next start.
const std::vector<std::pair<const char*, const char*>>& RestartFeatures() {
  static const std::vector<std::pair<const char*, const char*>> f = {
      {"antialiasing", N_("Antialiasing")}, {"upscaler", N_("Upscaler")}, {"sharpness", N_("Sharpness")},
      {"render_scale", N_("Render scale")}, {"frame_generation", N_("Frame generation")},
      {"spatial_upscaler", N_("Spatial upscaler")}};
  return f;
}

SceneDef FeatureScene() {
  // (Version 2: the slow lap. Version 1 held one view over the battle and began each shot's short pan again: the
  // camera swung and jumped back 96 times; TekRantGaming, 18 Dec 2026.)
  SceneDef def{"features", "features.guadalcanal_storm", N_("Guadalcanal"), "guadalcanal", 2, {}};
  static const char* const kParts[kFeatureShots] = {"off_settle", "off", "on_settle", "on", "off2_settle", "off2"};
  static const double kMeasured[kFeatureShots] = {0, 2, 0, 4, 0, 2};
  static std::deque<std::string> ids;  // the shots' ids, kept for the scenes' life
  for (const FeatureDef& f : Features())
    for (int part = 0; part < kFeatureShots; ++part) {
      ids.push_back(std::string(f.id) + "." + kParts[part]);
      ShotDef shot{ids.back().c_str(), f.title, part % 2 ? kMeasured[part] : f.settle, Cam::kTour, 0, 20};
      shot.state = part == 2 || part == 3 ? N_("On") : N_("Off");
      shot.world = (part < 2 || part > 3) && f.world_off ? f.world_off : &kNightStorm;
      def.shots.push_back(shot);
    }
  return def;
}

// The settings ladder (docs/BENCHMARK.md): one slow glide round the battle in kLadderWorld, the graphics presets' settings
// that apply at once put in from Potato to Ultra (the menu gives them: Options::ladder), each held 1 s to take hold and
// then measured 3.5 s. The run's own figures leave it out (they are the player's settings'); it has its own rows.
SceneDef LadderScene() {
  SceneDef def{"settings", "settings.guadalcanal", N_("Settings, Potato to Ultra"), "guadalcanal", 1, {}};
  static const char* const kIds[] = {"potato", "low", "medium", "high", "ultra"};
  static const char* const kTitles[] = {N_("Potato"), N_("Low"), N_("Medium"), N_("High"), N_("Ultra")};
  static std::deque<std::string> ids;
  for (int k = 0; k < kLadderSteps; ++k) {
    ids.push_back(std::string(kIds[k]) + "_settle");
    ShotDef settle{ids.back().c_str(), kTitles[k], 1.0, Cam::kStill, 0, 20, &kLadderWorld};
    settle.settle = true;
    def.shots.push_back(settle);
    def.shots.push_back({kIds[k], kTitles[k], 3.5, Cam::kStill, 0, 20, &kLadderWorld});
  }
  return def;
}

// ours: the preset test's (benchmark.h FitTime): the settings ladder's view and weather, but it does not turn, so that every step
// is measured in the same picture.
SceneDef FitScene() {
  return {"fit", "fit.guadalcanal", "Settings for this PC", "guadalcanal", 1, {{"fit", "", 900.0, Cam::kStill, 0, 20, &kLadderWorld}}};
}
std::atomic<bool> g_fit_over{false};

// One map, Guadalcanal (the game's busiest: jungle, a village, tanks and jeeps), loaded once a pass: the settings
// ladder, then Classic as its servers play it and Reborn Operations in the same level (docs/BENCHMARK.md, the run of
// 17 Dec 2026: TekRantGaming, "The full benchmark should take no longer than 2 to 3 minutes").
const std::vector<SceneDef>& Scenes() {
  static const std::vector<SceneDef> scenes = [] {
    // The settings ladder first: the bots' battle forms while it plays (the bots spawn 350 to 400 m from the middle
    // flags), so it is in full swing for Classic's close-up.
    std::vector<SceneDef> v = {LadderScene(), FitScene()};
    v.insert(v.end(), {
      // Classic: the original world. A new view every 7 to 12 s (TekRantGaming, 18 Dec 2026: "Move around the map. Go
      // to different perspectives"): over the island at speed, the destruction, in the battle, the scripted assault on
      // the Allied bunker in three views (TekRantGaming, 18 Dec 2026: "We need coordinated, scripted battles": a tank on
      // a road, soldiers on paths they can walk; its tank down the road to its park meanwhile, bots.cpp), high over it
      // all (its tank back to its park meanwhile, for Reborn's: run v4d had 4 s to spare without it).
      {"classic", "classic.guadalcanal", N_("Guadalcanal"), "guadalcanal", 6,
       {{"flyover", N_("Flyover at speed"), 7, Cam::kFlyby, 70},
        {"destruction", N_("Destruction"), 12, Cam::kDestruction, 0.9f},
        {"battle", N_("In the battle"), 7, Cam::kBattle},
        {"assault_tank", N_("The tank on the road"), 8, Cam::kAssault, 0, 0},
        {"assault_squad", N_("With the squad"), 9, Cam::kAssault, 0, 1},
        {"assault_bunker", N_("Holding the bunker"), 9, Cam::kAssault, 0, 2},
        {"high", N_("High over the island"), 7, Cam::kOrbit, 50}}},
      // Reborn Operations: the same level, a new world with each view (snapped in): a flyby at dawn, the fog rolling in
      // over another, a step every 3 s, over the battle at night, then the assault again in its three views at noon,
      // at dusk and at night (its tank back at its park and facing down the road by then).
      {"reborn", "reborn.guadalcanal", N_("Guadalcanal"), "guadalcanal", 4,
       {{"dawn", N_("Dawn, ground fog"), 7, Cam::kFlyby, 45, 0.35f, &kDawnFog},
        {"fog", N_("Fog rolling in"), 12, Cam::kFlyby, 30, 0.7f, nullptr, kFogRamp, 4},
        {"night_over", N_("Night, over the battle"), 7, Cam::kOverBattle, 30, 0, &kNightStorm},
        {"noon", N_("Noon, overcast"), 8, Cam::kAssault, 0, 0, &kNoonOvercast},
        {"dusk", N_("Dusk, rain"), 9, Cam::kAssault, 0, 1, &kDuskRain},
        {"night_battle", N_("Night battle, storm"), 9, Cam::kAssault, 0, 2, &kNightStorm}}},
    });
    v.push_back(FeatureScene());
    return v;
  }();
  return scenes;
}

// ---------------------------------------------------------------------------------------------- the run's state

constexpr int kMetrics = 10;
enum Metric { kCpuGame, kCpuServer, kCpuOther, kGpuLoad, kGpuOther, kVram, kRam, kClock, kTemp, kBurst };
constexpr double kSampleSeconds = 0.25;  // the sampler's reading period (SamplerLoop)
struct Accum {
  double sum[kMetrics] = {};
  int count[kMetrics] = {};
  void Add(Metric m, double v) {
    if (v >= 0 && std::isfinite(v)) sum[m] += v, ++count[m];
  }
  void Add(const Accum& o) {
    for (int i = 0; i < kMetrics; ++i) sum[i] += o.sum[i], count[i] += o.count[i];
  }
  double Mean(Metric m) const { return count[m] ? sum[m] / count[m] : -1; }
};

// The renderer's totals at a moment: the GPU passes' time and the pipelines made, for the difference over a shot.
struct Mark {
  uint64_t pipelines = 0;
  std::vector<native_x_renderer::GpuSectionTotal> gpu;
};
Mark MarkNow() {
  Mark m;
  m.pipelines = native_x_renderer::GetDiagnosticsTotals().pipelines;
  native_x_renderer::GpuSectionTotal t[64];
  const uint32_t n = native_x_renderer::GpuSectionTotals(t, 64);
  m.gpu.assign(t, t + n);
  return m;
}

// What a shot measured besides its frames: the readings' sums, and the renderer's totals between its two marks.
struct ShotMeasure {
  Accum acc;
  std::map<std::string, std::pair<double, uint64_t>> gpu;  // pass name: ms, frames timed
  uint64_t pipelines = 0;
  void Add(const ShotMeasure& o) {
    acc.Add(o.acc);
    for (const auto& [k, v] : o.gpu) gpu[k].first += v.first, gpu[k].second += v.second;
    pipelines += o.pipelines;
  }
};
void Difference(const Mark& a, const Mark& b, ShotMeasure* out) {
  out->pipelines = b.pipelines >= a.pipelines ? b.pipelines - a.pipelines : 0;
  for (const auto& end : b.gpu) {
    double ms = end.ms;
    uint64_t frames = end.frames;
    for (const auto& start : a.gpu)
      if (std::string(start.name) == end.name) ms -= start.ms, frames -= std::min(frames, start.frames);
    if (frames > 0 && ms > 0) out->gpu[end.name] = {ms, frames};
  }
}

struct SceneRun {
  size_t first_row = 0, end_row = 0;
  std::vector<Mark> marks;  // at each shot's start, and the scene's end
  std::vector<ShotMeasure> shots;
  bool measured = false;
};

struct State {
  std::mutex mutex;
  Options opt, last_opt;
  Picture pic;
  fs::path user, match_dir, out;
  std::string started_text;
  std::time_t started_wall = 0;
  Clock::time_point run_start, phase_at, measure_at;
  std::vector<const SceneDef*> timeline;  // one pass's scenes
  int pass = 0, scene = 0, shot = -1;
  // Feature cost: the settings as the run began (cvar: value), the shot whose switch was made last.
  std::map<std::string, std::string> feature_before;
  int feature_shot = -1;
  // The settings ladder: the cvars its presets set, as the run began (put back after it), the shot switched last.
  std::map<std::string, std::string> ladder_before;
  int ladder_shot = -1;
  const WorldDef* world_sent = nullptr;  // the last world asked of the match (WorldTick)
  std::vector<std::vector<SceneRun>> runs;  // [pass][scene]
  std::vector<FrameRow> frames;
  std::vector<Pass> passes_done;
  std::vector<std::string> notes;
  uint64_t loads_at_ask = 0;
  bool asked = false, had_match = false;
  Clock::time_point out_of_match_since{};
  // The camera's geometry for this scene (Pad, the game's thread).
  bool geo_ready = false;
  V3 middle;
  float radius = 0, top = 0, handed = 1;
  std::vector<V3> flags;  // the capture points by letter (the bases after them)
  camera_path::Spline loop;
  // The props shot: the server's list of the level's explosive props (props.txt in the match's folder, written after
  // its scan; gone at a level change), the cluster the camera watches, and the props asked for so far in this shot.
  bool props_ready = false;
  V3 props_center;
  std::vector<int> props_group;  // indices into props.txt, nearest the cluster's middle first
  int props_asked = 0;
  Clock::time_point props_read_at{};
  int props_shot_key = -1;
  int building = -1;  // its index in props.txt; -1: none on this level
  V3 building_at;
  int building_shot_key = -1;
  // Destruction: the row of buildings brought down (props.txt lines, in the order they fall), the props set off between
  // them, the row's middle and direction, and how many of each were asked for in this shot.
  std::vector<int> ruin;
  std::vector<int> ruin_props;
  V3 ruin_center, ruin_from, ruin_to;
  int ruin_asked = 0, ruin_props_asked = 0, ruin_shot_key = -1;
  // The close-up: the server's staged firefight (stage.txt: its middle and axis), once laid.
  bool stage_ready = false;
  V3 stage_at, stage_camera;
  float stage_axis[2] = {1, 0};
  Clock::time_point stage_read_at{}, stage_ready_at{};
  // Where the fighting is (bots.cpp BattleHotSpot: hot.txt, once a second), and the battle cameras' own place and aim,
  // eased towards it (a cut when it moves more than 60 m).
  bool hot_ready = false;
  V3 hot_at, hot_camera, hot_look_s, hot_place_s;
  // Feature cost's lap (benchmark_script.h kTour): the camera's way and the ground under it, and the scene's time and
  // length for it (Pad, before Pose).
  camera_path::Spline tour, tour_ground;
  double scene_t = 0, scene_len = 0;
  Clock::time_point hot_read_at{}, hot_eased_at{};
  // The assault cameras: every player's place and speed as the game has them, each frame (Track); the scripted
  // assault's actors as the server has them (actors.txt, ten times a second) and the one filmed, matched to the
  // nearest tracked player, its place eased.
  struct Seen {
    V3 at, fwd;
    float speed = 0;  // eased, metres a second
    int team = 0;
    bool seated = false;  // in a vehicle (the player's vehicle at +0x130 set: native_input.cpp's seat)
    Clock::time_point when{};
  };
  std::map<uint32_t, Seen> seen;  // player object -> its last
  Clock::time_point tracked_at{};
  int assault_cue = 0, assault_cued = -1;  // the last cue asked for, and for which shot (pass, scene, shot)
  Clock::time_point actors_read_at{}, actors_new_at{};
  float actors_t = -1;
  bool actor_have[11] = {};
  V3 actor_at[11];  // 0 the tank, 1..5 the US squad, 6..10 the Japanese
  uint32_t follow = 0;  // the tracked player filmed
  bool follow_ok = false;
  V3 follow_at, follow_aim;
  float follow_s = 0;  // the tank's place along the road, eased
  Clock::time_point follow_eased_at{};
  uint32_t soldier = 0;
  uint16_t last_buttons = 0;
  // The frames.
  Clock::time_point last_frame{};
  std::vector<float> recent;  // the last kGraphFrames frame times (a ring)
  size_t recent_next = 0;
  // The live figures, worked out twice a second (Live).
  Clock::time_point live_at{};
  double live_avg = 0, live_low = 0;
  bool busy_now = false;
  // The end.
  std::shared_ptr<Report> finished;
  fs::path finished_folder;
  bool finished_ready = false;
  // The settings the run changed, to put back.
  std::string hud_before, sections_before, sections_every_before, metrics_before;
} g;

std::atomic<int> g_phase{int(Phase::kIdle)};
std::atomic<bool> g_cancel_asked{false};
std::atomic<bool> g_sampler_stop{false};
std::thread g_sampler;

Phase PhaseOf() { return Phase(g_phase.load(std::memory_order_acquire)); }
void SetPhase(Phase p) {
  g_phase.store(int(p), std::memory_order_release);
  g.phase_at = Clock::now();
}
double Since(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

// ---------------------------------------------------------------------------------------------------- the camera

uint32_t SoldierNow(const uint8_t* base) {
  using camera_path::Load32;
  const uint32_t manager = Load32(base, 0x82AF3AE4);  // as map_players.cpp
  const uint32_t local = manager ? Load32(base, manager + 0xB8) : 0;
  const uint32_t soldier = local ? Load32(base, local + 0x138) : 0;
  return soldier && Load32(base, soldier) == 0x82007518 ? soldier : 0;
}

// The scene's points: the level's capture points.
std::vector<CapturePoint> ScenePoints(const SceneDef&) { return CapturePoints(); }

// The level's points, as the scene's shots fly through them (under the lock).
bool BuildGeometry(const SceneDef& def) {
  std::vector<CapturePoint> cps = ScenePoints(def);
  if (cps.empty()) return false;
  // Lettered points first, by letter; then the bases by their place in the level's list: the same order every run.
  std::sort(cps.begin(), cps.end(), [](const CapturePoint& a, const CapturePoint& b) {
    const int la = a.letter < 0 ? 1000 + a.order : a.letter, lb = b.letter < 0 ? 1000 + b.order : b.letter;
    return la < lb;
  });
  g.flags.clear();
  V3 sum;
  for (const CapturePoint& c : cps) g.flags.push_back({c.x, c.y, c.z}), sum = sum + V3{c.x, c.y, c.z};
  g.middle = sum * (1.f / float(g.flags.size()));
  g.radius = 0, g.top = g.middle.y;
  for (const V3& p : g.flags) {
    g.radius = std::max(g.radius, std::hypot(p.x - g.middle.x, p.z - g.middle.z));
    g.top = std::max(g.top, p.y);
  }
  std::vector<V3> loop = g.flags;
  std::sort(loop.begin(), loop.end(), [](V3 a, V3 b) {
    return std::atan2(a.z - g.middle.z, a.x - g.middle.x) < std::atan2(b.z - g.middle.z, b.x - g.middle.x);
  });
  for (V3& p : loop) p.y += 25;
  g.loop.Build(loop);
  // Feature cost's lap: Guadalcanal's (the only level it plays).
  std::vector<V3> way, under;
  if (std::string(def.map) == "guadalcanal")
    for (const bs::TourPoint& p : bs::kTour) way.push_back({p.x, p.y, p.z}), under.push_back({p.x, p.ground, p.z});
  g.tour.Build(way), g.tour_ground.Build(under);
  // The matrices' handedness from the player's view (free_cam.cpp's way).
  float pos[3], right[3], back[3];
  if (comms::Camera(pos, right, back)) {
    const V3 b{back[0], back[1], back[2]}, r{right[0], right[1], right[2]};
    g.handed = camera_path::Dot(camera_path::Cross(V3{0, 1, 0}, b), r) >= 0 ? 1.f : -1.f;
  }
  REXLOG_INFO("BF benchmark: {} capture points, middle {:.0f} {:.0f} {:.0f}, radius {:.0f} m, the low loop {:.0f} m",
              g.flags.size(), g.middle.x, g.middle.y, g.middle.z, g.radius, g.loop.Length());
  return true;
}

// The server's props list, once there: the thickest cluster (the prop with the most others within 30 m; the first in
// the file on a tie), its middle, and its props by distance from it (at most 8). False until the list is written.
bool ReadProps() {
  if (g.props_ready) return true;
  if (Since(g.props_read_at) < 1.0) return false;
  g.props_read_at = Clock::now();
  std::ifstream in(g.match_dir / "props.txt");
  if (!in) return false;
  // "x y z name health_components kind" (bench_explode.cpp): the explosive props (p) and the buildings (b).
  std::vector<V3> at;
  std::vector<int> props;  // the lines that are explosive props
  std::vector<std::pair<int, int>> buildings;  // a building's line, its health components
  std::string line;
  while (std::getline(in, line)) {
    V3 p;
    char name[256] = {};
    int healths = 0;
    char kind = 'p';
    const int n = std::sscanf(line.c_str(), "%f %f %f %255s %d %c", &p.x, &p.y, &p.z, name, &healths, &kind);
    if (n < 3) continue;
    if (kind == 'b') buildings.push_back({int(at.size()), healths});
    else props.push_back(int(at.size()));
    at.push_back(p);
  }
  if (props.empty()) return false;
  auto near = [&](int i) {
    std::vector<int> out;
    for (int j : props)
      if (std::hypot(at[size_t(j)].x - at[size_t(i)].x, at[size_t(j)].z - at[size_t(i)].z) <= 30.f) out.push_back(j);
    return out;
  };
  int best = props.front();
  size_t best_n = 0;
  for (int i : props)
    if (const size_t n = near(i).size(); n > best_n) best = i, best_n = n;
  std::vector<int> group = near(best);
  V3 sum;
  for (int j : group) sum = sum + at[size_t(j)];
  g.props_center = sum * (1.f / float(group.size()));
  std::sort(group.begin(), group.end(), [&](int a, int b) {
    const float da = std::hypot(at[size_t(a)].x - g.props_center.x, at[size_t(a)].z - g.props_center.z);
    const float db = std::hypot(at[size_t(b)].x - g.props_center.x, at[size_t(b)].z - g.props_center.z);
    return da != db ? da < db : a < b;
  });
  if (group.size() > 8) group.resize(8);
  g.props_group = group, g.props_ready = true;
  REXLOG_INFO("BF benchmark: {} explosive props on the level; the cluster at {:.0f} {:.0f} {:.0f} has {} of them",
              props.size(), g.props_center.x, g.props_center.y, g.props_center.z, group.size());
  // The building: the nearest to the cluster (within 150 m) that has health; the first in the file on a tie.
  g.building = -1;
  float best_d = 150.f;
  for (const auto& [i, healths] : buildings) {
    if (healths <= 0) continue;
    const float d = std::hypot(at[size_t(i)].x - g.props_center.x, at[size_t(i)].z - g.props_center.z);
    if (d < best_d) best_d = d, g.building = i;
  }
  if (g.building >= 0) {
    g.building_at = at[size_t(g.building)];
    REXLOG_INFO("BF benchmark: {} buildings listed; the one brought down is line {} at {:.0f} {:.0f} {:.0f}, {:.0f} m from "
                "the cluster", buildings.size(), g.building + 1, g.building_at.x, g.building_at.y, g.building_at.z, best_d);
  } else {
    REXLOG_INFO("BF benchmark: {} buildings listed, none with health near the cluster: its shot films the props",
                buildings.size());
  }
  // Destruction's row: the building with health that has the most others with health within 90 m (the first in the
  // file on a tie), and up to 12 of them nearest it, falling from one end of the row to the other (along the line
  // through the two farthest apart). The explosive props within 40 m of any of them go off between the falls (24 at
  // most). No building with health: the props' cluster alone, its 8.
  g.ruin.clear(), g.ruin_props.clear();
  {
    std::vector<int> standing;
    for (const auto& [i, healths] : buildings)
      if (healths > 0) standing.push_back(i);
    auto d2 = [&](int a, int b) { return std::hypot(at[size_t(a)].x - at[size_t(b)].x, at[size_t(a)].z - at[size_t(b)].z); };
    int hub = -1;
    size_t hub_n = 0;
    for (int i : standing) {
      size_t n = 0;
      for (int j : standing) n += d2(i, j) <= 90.f;
      if (n > hub_n) hub = i, hub_n = n;
    }
    if (hub >= 0) {
      std::vector<int> row = standing;
      std::sort(row.begin(), row.end(), [&](int a, int b) { return d2(a, hub) != d2(b, hub) ? d2(a, hub) < d2(b, hub) : a < b; });
      if (row.size() > 12) row.resize(12);
      int ea = row.front(), eb = row.front();
      float span = -1;
      for (int a : row)
        for (int b : row)
          if (d2(a, b) > span) span = d2(a, b), ea = a, eb = b;
      const V3 from = at[size_t(ea)], to = at[size_t(eb)];
      const V3 dir = to - from;
      std::sort(row.begin(), row.end(), [&](int a, int b) {
        const float pa = camera_path::Dot(at[size_t(a)] - from, dir), pb = camera_path::Dot(at[size_t(b)] - from, dir);
        return pa != pb ? pa < pb : a < b;
      });
      g.ruin = row;
      V3 sum;
      for (int i : row) sum = sum + at[size_t(i)];
      g.ruin_center = sum * (1.f / float(row.size()));
      g.ruin_from = from, g.ruin_to = to;
      for (int j : props) {
        float best = 1e9f;
        for (int i : row) best = std::min(best, std::hypot(at[size_t(j)].x - at[size_t(i)].x, at[size_t(j)].z - at[size_t(i)].z));
        if (best <= 40.f) g.ruin_props.push_back(j);
      }
      if (g.ruin_props.size() > 24) g.ruin_props.resize(24);
      REXLOG_INFO("BF benchmark: destruction: a row of {} buildings ({:.0f} m long, its middle {:.0f} {:.0f} {:.0f}) and {} "
                  "explosive props round them", row.size(), span, g.ruin_center.x, g.ruin_center.y, g.ruin_center.z,
                  g.ruin_props.size());
    } else {
      g.ruin_props = g.props_group;
      g.ruin_center = g.props_center, g.ruin_from = g.props_center, g.ruin_to = g.props_center + V3{40, 0, 0};
      REXLOG_INFO("BF benchmark: destruction: no building with health on the level: the props' cluster ({})",
                  g.ruin_props.size());
    }
  }
  return true;
}

// The staged firefight's place (bots.cpp StagedBot), once the server has laid it.
bool ReadStage() {
  if (g.stage_ready) return true;
  if (Since(g.stage_read_at) < 1.0) return false;
  g.stage_read_at = Clock::now();
  std::ifstream in(g.match_dir / "stage.txt");
  std::string line;
  if (!in || !std::getline(in, line)) return false;
  V3 p;
  float ax = 0, az = 0;
  V3 cam;
  if (std::sscanf(line.c_str(), "%f %f %f %f %f %f %f %f", &p.x, &p.y, &p.z, &ax, &az, &cam.x, &cam.y, &cam.z) != 8)
    return false;
  g.stage_at = p, g.stage_axis[0] = ax, g.stage_axis[1] = az, g.stage_camera = cam, g.stage_ready = true;
  g.stage_ready_at = Clock::now();
  REXLOG_INFO("BF benchmark: the firefight is staged at {:.0f} {:.0f} {:.0f}", p.x, p.y, p.z);
  return true;
}

// Where the fighting is, read twice a second (under the lock); the eased view moved on (`dt` seconds since the last).
void ReadHot() {
  if (Since(g.hot_read_at) >= 0.5) {
    g.hot_read_at = Clock::now();
    std::ifstream in(g.match_dir / "hot.txt");
    std::string line;
    V3 p, cam;
    int score = 0;
    if (in && std::getline(in, line) &&
        std::sscanf(line.c_str(), "%f %f %f %f %f %f %d", &p.x, &p.y, &p.z, &cam.x, &cam.y, &cam.z, &score) == 7) {
      const bool cut = !g.hot_ready || camera_path::Length(p - g.hot_at) > 60.f;
      g.hot_at = p, g.hot_camera = cam;
      if (cut) g.hot_look_s = p, g.hot_place_s = cam;
      g.hot_ready = true;
    }
  }
  const double dt = g.hot_eased_at == Clock::time_point{} ? 0.0 : std::min(0.1, Since(g.hot_eased_at));
  g.hot_eased_at = Clock::now();
  if (!g.hot_ready) return;
  const float k = float(1.0 - std::exp(-dt / 1.5));  // about 1.5 s to close most of the way
  g.hot_look_s = g.hot_look_s + (g.hot_at - g.hot_look_s) * k;
  g.hot_place_s = g.hot_place_s + (g.hot_camera - g.hot_place_s) * k;
}

// The props shot's cues: from 2 s in, a prop of the cluster every `every` seconds, asked of the server (trigger.txt,
// read by bench_explode.cpp ten times a second).
void PropCues(const ShotDef& shot, double t) {
  if (!ReadProps()) return;
  const int key = g.pass * 1000 + g.scene;
  if (key != g.props_shot_key) g.props_shot_key = key, g.props_asked = 0;
  const double every = shot.a > 0 ? shot.a : 2.5;
  const int due = t < 2.0 ? 0 : int((t - 2.0) / every) + 1;
  while (g.props_asked < std::min<int>(due, int(g.props_group.size()))) {
    const int i = g.props_group[size_t(g.props_asked++)];
    std::ofstream(g.match_dir / "trigger.txt", std::ios::app) << i << '\n';
    REXLOG_INFO("BF benchmark: prop {} of the cluster set off ({:.1f} s into the shot)", g.props_asked, t);
  }
}

// The building's shot: it is brought down once, `a` seconds in.
void BuildingCue(const ShotDef& shot, double t) {
  if (!ReadProps() || g.building < 0) return;
  const int key = g.pass * 1000 + g.scene;
  if (key == g.building_shot_key || t < (shot.a > 0 ? shot.a : 3.0)) return;
  g.building_shot_key = key;
  std::ofstream(g.match_dir / "trigger.txt", std::ios::app) << g.building << '\n';
  REXLOG_INFO("BF benchmark: the building brought down ({:.1f} s into the shot)", t);
}

// Destruction's cues: a building of the row every `a` seconds from 1 s in, and the row's props between them (two
// for each building, 0.3 s and 0.6 s after it, while there are props), all asked of the server (trigger.txt).
void DestructionCues(const ShotDef& shot, double t) {
  if (!ReadProps()) return;
  const int key = g.pass * 1000 + g.scene;
  if (key != g.ruin_shot_key) g.ruin_shot_key = key, g.ruin_asked = 0, g.ruin_props_asked = 0;
  const double every = shot.a > 0 ? shot.a : 1.0;
  const int due = t < 1.0 ? 0 : int((t - 1.0) / every) + 1;
  std::string out;  // the file is opened only when something is due: this runs in every frame of the scene
  while (g.ruin_asked < std::min<int>(due, int(g.ruin.size()))) {
    out += std::to_string(g.ruin[size_t(g.ruin_asked++)]) + '\n';
    REXLOG_INFO("BF benchmark: destruction: building {} of {} brought down ({:.1f} s into the shot)", g.ruin_asked,
                g.ruin.size(), t);
  }
  // The props: two after each fall; with no buildings, one every `every` seconds.
  const double since = t - 1.0;
  int props_due = 0;
  if (since > 0) {
    const int falls = int(since / every);
    const double into = since - falls * every;
    props_due = g.ruin.empty() ? falls + 1 : 2 * falls + (into >= 0.3 * every) + (into >= 0.6 * every);
  }
  while (g.ruin_props_asked < std::min<int>(props_due, int(g.ruin_props.size())))
    out += std::to_string(g.ruin_props[size_t(g.ruin_props_asked++)]) + '\n';
  if (!out.empty()) std::ofstream(g.match_dir / "trigger.txt", std::ios::app) << out;
}

// Every player of the match but the local one (map_players.cpp's reading: the player manager's list, a player's team at
// +0x30, its soldier at +0x138 (the soldier's transform: forward +0x3C0, place +0x3D0), or in a vehicle that vehicle at
// +0x130 and +0x138 (native_input.cpp's seat: player +304), whose place and heading are the game's own (sub_822A7BB0, as
// bots.cpp Position)), each frame, with its speed eased over about a third of a second.
void Track(PPCContext& ctx, uint8_t* base) {
  using camera_path::Load32;
  using camera_path::LoadF;
  const auto now = Clock::now();
  const float dt = g.tracked_at == Clock::time_point{} ? 0.f : std::chrono::duration<float>(now - g.tracked_at).count();
  g.tracked_at = now;
  const uint32_t manager = Load32(base, 0x82AF3AE4);
  if (!manager) return;
  const uint32_t local = Load32(base, manager + 0xB8);
  const uint32_t begin = Load32(base, manager + 0x98), end = Load32(base, manager + 0x9C);
  if (!begin || end < begin || (end - begin) / 4 > 128) return;
  auto plausible = [](uint32_t a) { return a >= 0x00100000u && a < 0xFFF00000u && !(a & 3); };
  std::map<uint32_t, std::pair<V3, V3>> vehicles;  // this frame's: vehicle -> place, forward
  for (uint32_t e = begin; e < end; e += 4) {
    const uint32_t p = Load32(base, e);
    if (!plausible(p) || p == local || Load32(base, p) != 0x8200C960u) continue;
    const int team = int(Load32(base, p + 0x30));
    const uint32_t soldier = Load32(base, p + 0x138), vehicle = Load32(base, p + 0x130);
    const bool seated = plausible(vehicle);
    // Seated, +0x138 is the vehicle too (its vtable 0x82006DC8; run v3diag, 18 Dec 2026).
    if ((team != 1 && team != 2) || (!seated && (!plausible(soldier) || Load32(base, soldier) != 0x82007518u))) {
      g.seen.erase(p);  // dead, or not spawned
      continue;
    }
    V3 at, fwd;
    if (!seated) {
      at = {LoadF(base, soldier + 0x3D0), LoadF(base, soldier + 0x3D4), LoadF(base, soldier + 0x3D8)};
      fwd = {LoadF(base, soldier + 0x3C0), 0, LoadF(base, soldier + 0x3C8)};
    } else {
      auto it = vehicles.find(vehicle);
      if (it == vehicles.end()) {
        PPCContext call = ctx;
        call.r3.u64 = vehicle;
        sub_822A7BB0(call, base);
        const uint32_t m = call.r3.u32;
        if (!plausible(m)) continue;
        it = vehicles.emplace(vehicle, std::pair<V3, V3>{{LoadF(base, m + 48), LoadF(base, m + 52), LoadF(base, m + 56)},
                                                           {LoadF(base, m + 32), 0, LoadF(base, m + 40)}})
                 .first;
      }
      at = it->second.first, fwd = it->second.second;
    }
    if (!std::isfinite(at.x) || !std::isfinite(at.y) || !std::isfinite(at.z) || std::fabs(at.x) > 4096 ||
        std::fabs(at.z) > 4096)
      continue;
    const float fl = std::hypot(fwd.x, fwd.z);
    fwd = std::isfinite(fl) && fl > 0.2f ? fwd * (1.f / fl) : V3{0, 0, 0};
    auto it = g.seen.find(p);
    if (it == g.seen.end()) {
      g.seen[p] = {at, fwd, 0.f, team, seated, now};
      continue;
    }
    State::Seen& s = it->second;
    if (dt > 0.001f && dt < 0.5f) {
      const float moved = camera_path::Length(at - s.at) / dt;
      if (moved < 400.f) s.speed += (moved - s.speed) * float(1.0 - std::exp(-dt / 0.35));
    }
    s.at = at, s.fwd = fwd, s.team = team, s.seated = seated, s.when = now;
  }
  for (auto it = g.seen.begin(); it != g.seen.end();)
    it = now - it->second.when > std::chrono::seconds(1) ? g.seen.erase(it) : std::next(it);
}

// The scripted assault (benchmark_script.h; bots.cpp AssaultBot plays it on the server). Its cue: cue.txt in the
// match's folder ("assault <n>", n new each time), written 2 s before a scene's first assault shot (the tank's), so
// its actors are on their marks and moving as the shot starts; the last assault's actors.txt is taken away with it.
void AssaultCue(const SceneDef& def, double t) {
  double start = 0;
  for (size_t i = 0; i < def.shots.size(); start += def.shots[i].seconds, ++i) {
    if (def.shots[i].cam != Cam::kAssault || def.shots[i].b != 0) continue;
    const int key = g.pass * 10000 + g.scene * 100 + int(i);
    if (t < start - 2.0 || t >= start || g.assault_cued == key) continue;
    g.assault_cued = key;
    std::error_code ec;
    fs::remove(g.match_dir / "actors.txt", ec);
    g.actors_t = -1, g.actors_new_at = {};
    std::fill(std::begin(g.actor_have), std::end(g.actor_have), false);
    if (std::ofstream out(g.match_dir / "cue.txt", std::ios::trunc); out) out << "assault " << ++g.assault_cue << "\n";
    REXLOG_INFO("BF benchmark: the assault asked for (cue {}), {:.1f} s before {}", g.assault_cue, start - t,
                def.shots[i].title);
  }
}

// Where the assault's actors are, read ten times a second; stale (the assault over, or not begun) a second after its
// clock last moved.
void ReadActors() {
  if (Since(g.actors_read_at) < 0.1) return;
  g.actors_read_at = Clock::now();
  std::ifstream in(g.match_dir / "actors.txt");
  std::string line;
  if (!in || !std::getline(in, line)) return;
  float t = -1;
  if (std::sscanf(line.c_str(), "t %f", &t) != 1 || t == g.actors_t) return;
  g.actors_t = t, g.actors_new_at = Clock::now();
  bool have[11] = {};
  V3 at[11];
  while (std::getline(in, line)) {
    char kind[8] = {};
    int k = 0;
    V3 p;
    if (std::sscanf(line.c_str(), "tank %f %f %f", &p.x, &p.y, &p.z) == 3) have[0] = true, at[0] = p;
    else if (std::sscanf(line.c_str(), "%7s %d %f %f %f", kind, &k, &p.x, &p.y, &p.z) == 5 && k >= 0 && k < 5) {
      const int i = std::string(kind) == "us" ? 1 + k : std::string(kind) == "jp" ? 6 + k : -1;
      if (i >= 0) have[i] = true, at[i] = p;
    }
  }
  std::copy(std::begin(have), std::end(have), g.actor_have);
  std::copy(std::begin(at), std::end(at), g.actor_at);
}
bool ActorsLive() { return g.actors_new_at != Clock::time_point{} && Since(g.actors_new_at) < 1.0; }

// The actor an assault shot films (b 0 the tank, 1 the squad's first rifleman, 2 the first defender), matched each
// frame to the tracked player nearest the server's place for it (within 8 m: the file is a tenth of a second behind);
// its place eased over 0.08 s (the server's place, eased over 0.25 s, until one is matched). What it aims at: the
// tank for the defender.
void AssaultFollow(const ShotDef& shot) {
  ReadActors();
  const auto now = Clock::now();
  const double dt = g.follow_eased_at == Clock::time_point{} ? 0.0 : std::min(0.1, Since(g.follow_eased_at));
  g.follow_eased_at = now;
  const int who = shot.b == 0 ? 0 : shot.b == 1 ? 1 : 6;
  if (!ActorsLive() || !g.actor_have[who]) {
    g.follow = 0, g.follow_ok = false;
    return;
  }
  const V3 server = g.actor_at[who];
  const bool tank = who == 0;
  auto close_to = [&](uint32_t p) {
    const auto it = g.seen.find(p);
    return it != g.seen.end() && it->second.seated == tank && camera_path::Length(it->second.at - server) < 8.f;
  };
  if (!g.follow || !close_to(g.follow)) {
    uint32_t best = 0;
    float best_d = 8.f;
    for (const auto& [p, s] : g.seen)
      if (s.seated == tank && camera_path::Length(s.at - server) < best_d) best_d = camera_path::Length(s.at - server), best = p;
    if (best != g.follow && best)
      REXLOG_INFO("BF benchmark: the assault camera films {} ({:.1f} m from the server's place for it)",
                  tank ? "the Sherman" : who == 1 ? "the squad's rifleman" : "the defender", best_d);
    g.follow = best;
  }
  const V3 at = g.follow ? g.seen[g.follow].at : server;
  const float tau = g.follow ? 0.08f : 0.25f;
  if (!g.follow_ok) {
    g.follow_at = at, g.follow_ok = true;
    g.follow_s = bs::RoadProject(&at.x);
    g.follow_aim = g.actor_have[0] ? g.actor_at[0] : at;
    return;
  }
  const float k = float(1.0 - std::exp(-dt / tau));
  g.follow_at = g.follow_at + (at - g.follow_at) * k;
  const float s = bs::RoadProject(&g.follow_at.x);
  g.follow_s += (s - g.follow_s) * float(1.0 - std::exp(-dt / 0.3));
  const V3 aim = g.actor_have[0] ? g.actor_at[0] : g.follow_at;
  g.follow_aim = g.follow_aim + (aim - g.follow_aim) * float(1.0 - std::exp(-dt / 0.5));
}

void Pose(const ShotDef& shot, double t, V3* place, V3* look) {
  using namespace camera_path;
  switch (shot.cam) {
    case Cam::kAssault: {
      if (!g.follow_ok) {  // the assault not playing (its cue missed, or no actors): the battle's view
        ShotDef battle = shot;
        battle.cam = Cam::kBattle;
        return Pose(battle, t, place, look);
      }
      if (shot.b == 0) {  // the tank: from the road 11 m behind it, 1 m right, 4.2 m up, looking down the road past it
        float p[3], q[3];
        bs::RoadAt(g.follow_s - 11.f, 1.f, p);
        bs::RoadAt(g.follow_s + 12.f, 0.f, q);
        *place = V3{p[0], std::max(p[1], g.follow_at.y - 1.f) + 4.2f, p[2]};
        *look = V3{q[0], q[1] + 1.6f, q[2]};
        return;
      }
      V3 d;
      if (shot.b == 1) {  // the rifleman: the road's way where he is
        float p[3], dir[2];
        bs::RoadAt(bs::RoadProject(&g.follow_at.x), 0.f, p, dir);
        d = V3{dir[0], 0, dir[1]};
      } else {  // the defender: towards the tank
        const V3 to = g.follow_aim - g.follow_at;
        const float l = std::hypot(to.x, to.z);
        d = l > 1.f ? V3{to.x / l, 0, to.z / l} : V3{-1, 0, 0};
      }
      const V3 right{d.z, 0, -d.x};
      if (shot.b == 2) {  // the defender: high and close behind him, down at the tank over the bunker's parapet (run v4c)
        *place = g.follow_at - d * 2.6f + right * 1.1f + V3{0, 3.3f, 0};
        *look = g.follow_aim + V3{0, 1.5f, 0};
        return;
      }
      *place = g.follow_at - d * 3.4f + right * 0.95f + V3{0, 2.0f, 0};
      *look = g.follow_at + d * 25.f + V3{0, 1.0f, 0};
      return;
    }
    case Cam::kTour: {
      if (g.tour.Length() <= 0) {  // not Guadalcanal: the still view's
        ShotDef still = shot;
        still.cam = Cam::kStill;
        return Pose(still, t, place, look);
      }
      // One lap over the scene, at a steady speed (972 m in about 190 s: 5 m a second), looking ahead and down at the
      // ground: the farther above it, the farther ahead (about 24 degrees down), never under 70 m.
      const float len = g.tour.Length(), k = g.tour_ground.Length() / len;
      const float s = float(std::clamp(g.scene_t / std::max(1.0, g.scene_len), 0.0, 1.0)) * len;
      *place = g.tour.At(s);
      const float over = place->y - g.tour_ground.At(s * k).y;
      const float ahead = std::max(70.f, over * 2.2f);
      *look = g.tour_ground.At((s + ahead) * k) + V3{0, 2.f, 0};
      return;
    }
    case Cam::kStill: {  // round the stage (not the moving fight), b s into a minute's lap, then 2 degrees a second of
                         // the scene's time (the ladder's 22.5 s: 45 degrees), never restarted by a shot (TekRantGaming,
                         // 18 Dec 2026, of the ladder replaying its glide for each preset: "as if it's the same camera
                         // pan repeating like 5 or 4 times ... people are going to think it's broken"). Round the
                         // capture points' middle until the server lays the firefight (about 1 s into the ladder), then
                         // eased over 3 s to round the firefight, not cut to it.
      V3 c = g.middle;
      if (g.stage_ready) c = camera_path::Lerp(g.middle, g.stage_at, camera_path::Ease(float(Since(g.stage_ready_at) / 3.0)));
      const float turned = std::string(shot.id) == "fit" ? 0.f : float(g.scene_t);  // ours
      const float angle = float(std::fmod(shot.b / 60.0, 1.0)) * 2 * kPi + turned * (kPi / 90);
      *place = c + V3{std::cos(angle) * 70.f, 35.f, std::sin(angle) * 70.f};
      *look = c + V3{0, 2.f, 0};
      return;
    }
    case Cam::kBattle: {
      if (g.hot_ready) {  // where the fighting is: from the server's clear spot, eased, a slow 6 m sway along it
        const V3 off = g.hot_place_s - g.hot_look_s;
        const V3 across = V3{-off.z, 0, off.x} * (1.f / std::max(1.f, std::hypot(off.x, off.z)));
        const float sway = (Ease(float(t / std::max(1.0, shot.seconds))) - 0.5f) * 6.f;
        *place = g.hot_place_s + across * sway;
        *look = g.hot_look_s + V3{0, 1.5f, 0};
        return;
      }
      if (!g.stage_ready) {  // no battle laid yet: the close-up's view of the middle point
        ShotDef close = shot;
        close.cam = Cam::kClose, close.b = 0.5f;
        return Pose(close, t, place, look);
      }
      // From the server's clear spot (bots.cpp StageCamera: 20 m off, a clear view of the flag), round the flag.
      const V3 c = g.stage_at;
      const V3 off = g.stage_camera - c;
      const float r = std::max(12.f, std::hypot(off.x, off.z));
      const float from = std::atan2(off.z, off.x);
      const float arc = from + (Ease(float(t / std::max(1.0, shot.seconds))) - 0.5f) * (kPi * 5 / 18);
      *place = c + V3{std::cos(arc) * r, off.y, std::sin(arc) * r};
      *look = c + V3{0, 1.5f, 0};
      return;
    }
    case Cam::kOverBattle: {
      const V3 c = g.hot_ready ? g.hot_look_s : g.stage_ready ? g.stage_at : g.middle;
      const double lap = shot.a > 0 ? shot.a : 60.0;
      const float angle = float(std::fmod(t / lap, 1.0)) * 2 * kPi;
      *place = c + V3{std::cos(angle) * 70.f, 35.f, std::sin(angle) * 70.f};
      *look = c + V3{0, 2.f, 0};
      return;
    }
    case Cam::kDestruction: {
      if (!g.props_ready) {  // no list yet: the close-up's view of the middle point
        ShotDef close = shot;
        close.cam = Cam::kClose, close.b = 0.5f;
        return Pose(close, t, place, look);
      }
      // Beside the row, 55 m off it on the map's middle's side and 22 m up, gliding along it with the falls.
      V3 dir = g.ruin_to - g.ruin_from;
      dir.y = 0;
      const float len = std::max(1.f, std::hypot(dir.x, dir.z));
      dir = dir * (1.f / len);
      V3 side{-dir.z, 0, dir.x};
      if (Dot(side, g.middle - g.ruin_center) < 0) side = side * -1.f;
      const float along = (Ease(float(t / std::max(1.0, shot.seconds))) - 0.5f) * std::min(len, 80.f);
      const V3 focus = g.ruin_center + dir * along;
      *place = focus + side * 55.f + V3{0, 22.f, 0};
      *look = focus + V3{0, 4.f, 0};
      return;
    }
    case Cam::kBuilding: {
      if (!g.props_ready || g.building < 0) {  // no building: the props' view
        ShotDef props = shot;
        props.cam = Cam::kProps;
        return Pose(props, t, place, look);
      }
      // 45 m out on the cluster's side of it, 16 m up, a slow 30 degree arc.
      const V3 c = g.building_at;
      const float from = std::atan2(g.props_center.z - c.z, g.props_center.x - c.x);
      const float arc = from + (Ease(float(t / std::max(1.0, shot.seconds))) - 0.5f) * (kPi / 6);
      *place = c + V3{std::cos(arc) * 45.f, 16.f, std::sin(arc) * 45.f};
      *look = c + V3{0, 5.f, 0};
      return;
    }
    case Cam::kProps: {
      if (!g.props_ready) {  // no list yet: the close-up's view of the middle point
        ShotDef close = shot;
        close.cam = Cam::kClose, close.b = 0.5f;
        return Pose(close, t, place, look);
      }
      // From the map's middle's side, 26 m out and 15 m up (over roofs and trees), a slow 40 degree arc.
      const V3 c = g.props_center;
      const float from = std::atan2(g.middle.z - c.z, g.middle.x - c.x);
      const float arc = from + (Ease(float(t / std::max(1.0, shot.seconds))) - 0.5f) * (kPi * 2 / 9);
      *place = c + V3{std::cos(arc) * 26.f, 15.f, std::sin(arc) * 26.f};
      *look = c + V3{0, 1.f, 0};
      return;
    }
    case Cam::kOrbit: {
      const double lap = shot.a > 0 ? shot.a : 60.0;
      const float angle = float(std::fmod(t / lap, 1.0)) * 2 * kPi;
      const float r = g.radius + 60;
      *place = g.middle + V3{std::cos(angle) * r, 0, std::sin(angle) * r};
      place->y = g.top + 60;
      *look = g.middle;
      return;
    }
    case Cam::kFlyby: {
      if (g.loop.Length() <= 0) break;
      // b: where on the loop it starts (a share of it), so each flyby takes another part of the island.
      const float s = float(t * (shot.a > 0 ? shot.a : 30.0)) + shot.b * g.loop.Length();
      *place = g.loop.At(s);
      *look = g.loop.At(s + 60.f);
      look->y -= 10;
      return;
    }
    case Cam::kClose: {
      if (g.stage_ready) {  // the firefight from the server's clear spot (bots.cpp StageCamera), a slow 4 m dolly along it
        const float along = (Ease(float(t / std::max(1.0, shot.seconds))) - 0.5f) * 4.f;
        *place = g.stage_camera + V3{g.stage_axis[0] * along, 0, g.stage_axis[1] * along};
        *look = g.stage_at + V3{0, 1.5f, 0};
        return;
      }
      if (g.flags.empty()) break;
      const size_t i = std::min(g.flags.size() - 1, size_t(float(g.flags.size()) * std::clamp(shot.b, 0.f, 0.999f)));
      const V3 flag = g.flags[i];
      // From the middle's side of the point, 28 m out and 5 m up, arcing 60 degrees around it over the shot.
      const float from = std::atan2(g.middle.z - flag.z, g.middle.x - flag.x);
      const float arc = from + (Ease(float(t / std::max(1.0, shot.seconds))) - 0.5f) * (kPi / 3);
      *place = flag + V3{std::cos(arc) * 28.f, 14.f, std::sin(arc) * 28.f};
      *look = flag + V3{0, 2.f, 0};
      return;
    }
  }
  *place = g.middle + V3{0, 80, 0};
  *look = g.middle;
}

// The shot playing `t` seconds into the scene's measuring, and the time into it; -1 past the end.
int ShotAt(const SceneDef& scene, double t, double* into) {
  for (size_t i = 0; i < scene.shots.size(); ++i) {
    if (t < scene.shots[i].seconds) {
      if (into) *into = t;
      return int(i);
    }
    t -= scene.shots[i].seconds;
  }
  return -1;
}

// --------------------------------------------------------------------------------------------- the readings

void SamplerLoop() {
  SystemReader reader;
  double server_before = PrivateMatchServerCpuSeconds();
  auto at = Clock::now();
  const double cpus = std::max(1u, std::thread::hardware_concurrency());
  while (!g_sampler_stop.load()) {
    for (int i = 0; i < 5 && !g_sampler_stop.load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const SystemReading r = reader.Read();
    const auto now = Clock::now();
    const double seconds = std::chrono::duration<double>(now - at).count();
    at = now;
    const double server_now = PrivateMatchServerCpuSeconds();
    double cpu_server = -1;
    if (server_now >= 0 && server_before >= 0 && seconds > 0)
      cpu_server = std::clamp((server_now - server_before) / (seconds * cpus) * 100.0, 0.0, 100.0);
    server_before = server_now;
    double cpu_other = -1;
    if (r.cpu_load >= 0 && r.cpu_game >= 0) cpu_other = std::max(0.0, r.cpu_load - r.cpu_game - std::max(0.0, cpu_server));
    const double gpu_other = r.gpu_load >= 0 && r.gpu_game >= 0 ? std::max(0.0, r.gpu_load - r.gpu_game) : -1;
    std::lock_guard lock(g.mutex);
    g.busy_now = cpu_other > kBusyOtherCpu || gpu_other > kBusyOtherGpu;
    if (PhaseOf() != Phase::kMeasuring || g.shot < 0 || g.pass >= int(g.runs.size())) continue;
    SceneRun& run = g.runs[g.pass][g.scene];
    if (g.shot >= int(run.shots.size())) continue;
    Accum& a = run.shots[g.shot].acc;
    a.Add(kCpuGame, r.cpu_game), a.Add(kCpuServer, cpu_server), a.Add(kCpuOther, cpu_other);
    a.Add(kGpuLoad, r.gpu_load), a.Add(kGpuOther, gpu_other), a.Add(kVram, r.vram_game), a.Add(kRam, r.ram_game);
    a.Add(kClock, r.gpu_clock), a.Add(kTemp, r.gpu_temperature);
    a.Add(kBurst, cpu_other > kBurstOtherCpu || gpu_other > kBurstOtherGpu ? 1.0 : 0.0);
  }
}

// --------------------------------------------------------------------------------------------- the report

Counters CountersOf(const ShotMeasure& m) {
  Counters c;
  c.cpu_game = m.acc.Mean(kCpuGame), c.cpu_server = m.acc.Mean(kCpuServer), c.cpu_other = m.acc.Mean(kCpuOther);
  c.gpu_load = m.acc.Mean(kGpuLoad), c.gpu_other = m.acc.Mean(kGpuOther), c.vram_mib = m.acc.Mean(kVram);
  c.ram_mib = m.acc.Mean(kRam), c.gpu_clock_mhz = m.acc.Mean(kClock), c.gpu_temp_c = m.acc.Mean(kTemp);
  c.burst_s = m.acc.sum[kBurst] * kSampleSeconds;
  c.pipelines = m.pipelines;
  for (const auto& [name, v] : m.gpu) {
    const double ms = v.second ? v.first / double(v.second) : 0;
    if (name == "the whole frame") c.gpu_frame_ms = ms;
    else if (name[0] != '(') c.gpu_passes.emplace_back(name, ms);  // the parts in brackets are inside others
  }
  std::sort(c.gpu_passes.begin(), c.gpu_passes.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
  return c;
}

Scope MakeScope(const std::string& id, const std::string& title, int version, std::vector<float> ms,
                const ShotMeasure& m) {
  Scope s;
  s.id = id, s.title = title, s.version = version;
  s.frames = Summarize(std::span<const float>(ms));
  s.counters = CountersOf(m);
  s.limit = LimitId(LimitOf(s.frames, s.counters, g.pic.cap_fps));
  return s;
}

// One pass's scopes from its frames and measures (under the lock). Scenes not measured (a cancelled run's) are left out.
Pass BuildPass(int pass) {
  Pass p;
  p.number = pass + 1;
  std::vector<float> all;
  ShotMeasure all_m;
  std::map<std::string, size_t> section_at;
  std::vector<std::pair<std::vector<float>, ShotMeasure>> section_data;
  for (size_t si = 0; si < g.timeline.size() && pass < int(g.runs.size()); ++si) {
    const SceneRun& run = g.runs[pass][si];
    if (!run.measured) continue;
    const SceneDef& def = *g.timeline[si];
    if (std::string(def.section) == "features") continue;  // its own table (FeatureCosts), not the run's figures
    std::vector<std::vector<float>> shot_ms(def.shots.size());
    std::vector<float> scene_ms;
    // (The ladder's settling shots are played, not counted: a preset's settings taking hold.)
    for (size_t i = run.first_row; i < run.end_row && i < g.frames.size(); ++i) {
      const FrameRow& f = g.frames[i];
      if (f.shot < shot_ms.size() && def.shots[f.shot].settle) continue;
      if (f.shot < shot_ms.size()) shot_ms[f.shot].push_back(f.ms);
      scene_ms.push_back(f.ms);
    }
    ShotMeasure scene_m;
    Scope scene;
    std::vector<Scope> shots;
    for (size_t k = 0; k < def.shots.size() && k < run.shots.size(); ++k) {
      if (def.shots[k].settle) continue;
      scene_m.Add(run.shots[k]);
      shots.push_back(MakeScope(std::string(def.id) + "." + def.shots[k].id, def.shots[k].title, def.version,
                                shot_ms[k], run.shots[k]));
    }
    scene = MakeScope(def.id, def.title, def.version, scene_ms, scene_m);
    scene.children = std::move(shots);
    auto [it, added] = section_at.emplace(def.section, p.sections.size());
    if (added) {
      Scope sec;
      sec.id = def.section, sec.title = SectionTitle(def.section);
      p.sections.push_back(sec);
      section_data.emplace_back();
    }
    p.sections[it->second].children.push_back(std::move(scene));
    auto& [sec_ms, sec_m] = section_data[it->second];
    sec_ms.insert(sec_ms.end(), scene_ms.begin(), scene_ms.end());
    sec_m.Add(scene_m);
    if (std::string(def.section) == "settings") continue;  // the ladder's presets are not the player's settings
    all.insert(all.end(), scene_ms.begin(), scene_ms.end());
    all_m.Add(scene_m);
  }
  for (size_t i = 0; i < p.sections.size(); ++i) {
    std::vector<Scope> children = std::move(p.sections[i].children);
    p.sections[i] = MakeScope(p.sections[i].id, p.sections[i].title, 1, section_data[i].first, section_data[i].second);
    p.sections[i].children = std::move(children);
  }
  p.total = MakeScope("total", "Whole run", 1, all, all_m);
  return p;
}

std::string TimeText(std::time_t t, const char* format) {
  char b[64] = {};
  std::tm tm{};
#if defined(_WIN32)
  localtime_s(&tm, &t);
#else
  localtime_r(&t, &tm);
#endif
  std::strftime(b, sizeof(b), format, &tm);
  return b;
}

bool WriteFile(const fs::path& path, const std::string& text) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out << text;
  return bool(out);
}
// ours: beside the old one first, then in its place: a game that ends in the middle leaves the old one whole.
void WriteWhole(const fs::path& path, const std::string& text) {
  fs::path coming = path;
  coming += ".coming";
  std::error_code ec;
  if (WriteFile(coming, text)) fs::rename(coming, path, ec);
  else ec = std::make_error_code(std::errc::io_error);
  if (ec) fs::remove(coming, ec);
}
constexpr const char* kUnseen = "unseen.txt";  // ours: in a report's folder until its page has been up (benchmark.h)

// The report from what was measured (under the lock), and its files.
std::vector<FeatureCost> FeatureCosts();
void FeaturesBack();

std::shared_ptr<Report> MakeReport(bool complete) {  // ours: apart from the files, for KeepSoFar
  auto r = std::make_shared<Report>();
  r->started = g.started_text;
  r->folder = g.out.filename().string();
  r->duration_s = Since(g.run_start);
  r->complete = complete;
  r->version = BfVersion();
  r->commit = diagnostics::BuildCommit(&r->dirty);
#if defined(BF_DEV_TOOLS)
  r->build_kind = "dev";
#else
  r->build_kind = "release";
#endif
  const report::PcFacts pc = report::Pc(g.user);
  r->cpu = pc.cpu, r->gpu = pc.gpu, r->driver = pc.driver, r->os = pc.os;
  r->api = g.pic.api.empty() ? pc.api : g.pic.api;
  r->ram_gib = pc.ram_gb, r->cores = pc.cores, r->threads = pc.threads;
  r->output_w = g.pic.output_w, r->output_h = g.pic.output_h, r->render_w = g.pic.render_w, r->render_h = g.pic.render_h;
  r->upscaler = g.pic.upscaler, r->preset = g.pic.preset, r->refresh_hz = g.pic.refresh_hz;
  r->cap_fps = g.pic.cap_fps, r->vsync = g.pic.vsync, r->settings = g.pic.settings;
  for (const SceneDef* s : g.timeline)
    if (std::find(r->sections.begin(), r->sections.end(), s->section) == r->sections.end()) r->sections.push_back(s->section);
  r->passes = g.opt.passes, r->keep_limit = g.opt.keep_limit;
  r->pass_results = g.passes_done;
  // A cancelled run: the pass it was in, as far as it went.
  if (!complete && g.pass < int(g.runs.size())) {
    Pass partial = BuildPass(g.pass);
    // (The ladder's presets are not in the total: alone they are worth keeping too.)
    if (partial.total.frames.count || (r->pass_results.empty() && !partial.sections.empty()))
      r->pass_results.push_back(std::move(partial));
  }
  Summarize(*r);
  r->features = FeatureCosts();
  r->notes = g.notes;
  uint64_t pipelines = 0;
  for (const Pass& p : r->pass_results) pipelines += p.total.counters.pipelines;
  if (pipelines > 0)
    r->notes.push_back(fmt::format("{} pipelines (shaders) were built while it was measured: the first run after a "
                                   "driver or game update is slower in places. Run it again for the steady figures.",
                                   pipelines));
  for (const Summary& s : r->summaries)
    if (s.busy && s.id == "total") r->notes.push_back("Other programs used the processor or graphics card during the run: "
                                                       "its figures are lower than this PC can do.");
  return r;
}

void WriteFiles(const Report& r) {
  std::error_code ec;
  fs::create_directories(g.out, ec);
  WriteFile(g.out / kUnseen, "These results have not been on the screen yet. The game shows them at its next start.\n");
  WriteWhole(g.out / "results.json", ToJson(r));
  WriteWhole(g.out / "results.txt", ToText(r));
  // frames.csv and the graph: the scene and shot ids of the timeline.
  std::vector<std::string> scene_ids, scene_titles;
  std::vector<std::vector<std::string>> shot_ids;
  for (const SceneDef* s : g.timeline) {
    scene_ids.push_back(s->id), scene_titles.push_back(s->title);
    shot_ids.emplace_back();
    for (const ShotDef& shot : s->shots) shot_ids.back().push_back(shot.id);
  }
  WriteFile(g.out / "frames.csv", FramesCsv(g.frames, scene_ids, shot_ids));
  WriteFile(g.out / "frame-times.svg", FrameTimesSvg(g.frames, scene_titles));
}

// ours: after each scene that is not the last (under the lock, nothing is measured now): a game that does not get to the
// run's end leaves this.
void KeepSoFar() {
  const auto at = Clock::now();
  auto r = MakeReport(false);
  if (r->pass_results.empty()) return;
  r->notes.push_back("The game ended before this run was over: these are the parts that it had measured.");
  WriteFiles(*r);
  REXLOG_INFO("BF benchmark: what is measured so far is kept ({:.0f} ms)", Since(at) * 1000);
}

void WriteReport(bool complete) {
  auto r = MakeReport(complete);
  WriteFiles(*r);
  REXLOG_INFO("BF benchmark: the report is in {} ({}; {:.1f} FPS average over the run)", g.out.string(),
              complete ? "complete" : "cancelled", r->Find("total") ? r->Find("total")->median.average_fps : 0.0);
  g.finished = r;
  g.finished_folder = g.out;
  g.finished_ready = true;
}

// The settings the run changes for itself, and back.
void TakeOverSettings() {
  g.hud_before = rex::cvar::GetFlagByName("native_x_renderer_hide_hud");
  g.sections_before = rex::cvar::GetFlagByName("native_x_renderer_gpu_sections");
  g.sections_every_before = rex::cvar::GetFlagByName("native_x_renderer_gpu_sections_every");
  g.metrics_before = rex::cvar::GetFlagByName("bf_performance_metrics");
  // The GPU's time per pass, one frame in four (a few duration queries: the averages are the same).
  rex::cvar::SetFlagByName("native_x_renderer_gpu_sections", "true");
  // BF_BENCH_SECTIONS_EVERY=<n> (tests, perf-ally 17 Dec 2026): another period, 0 for no GPU sections at all.
  const char* every = std::getenv("BF_BENCH_SECTIONS_EVERY");
  if (every && *every == '0') rex::cvar::SetFlagByName("native_x_renderer_gpu_sections", "false");
  rex::cvar::SetFlagByName("native_x_renderer_gpu_sections_every", every && *every && *every != '0' ? every : "4");
  rex::cvar::SetFlagByName("bf_performance_metrics", "off");  // the benchmark's own overlay instead
}
void GiveBackSettings() {
  if (!g.hud_before.empty()) rex::cvar::SetFlagByName("native_x_renderer_hide_hud", g.hud_before);
  if (!g.sections_before.empty()) rex::cvar::SetFlagByName("native_x_renderer_gpu_sections", g.sections_before);
  if (!g.sections_every_before.empty())
    rex::cvar::SetFlagByName("native_x_renderer_gpu_sections_every", g.sections_every_before);
  if (!g.metrics_before.empty()) rex::cvar::SetFlagByName("bf_performance_metrics", g.metrics_before);
  g.hud_before.clear(), g.sections_before.clear(), g.sections_every_before.clear(), g.metrics_before.clear();
}

void StopSampler() {
  g_sampler_stop = true;
  if (g_sampler.joinable()) g_sampler.join();
}

// The run is over (under the lock): the report written, the settings back. The menu leaves the match.
void LadderBack();

void Finish(bool complete) {
  if (PhaseOf() == Phase::kWriting || PhaseOf() == Phase::kFinished || PhaseOf() == Phase::kIdle) return;
  SetPhase(Phase::kWriting);
  g.shot = -1;
  g_sampler_stop = true;  // (joined outside the lock, below the caller)
  GiveBackSettings();
  FeaturesBack();
  LadderBack();
  WriteReport(complete);
  SetPhase(Phase::kFinished);
}

// The world each moment wants (under the lock): while settling, the first shot's; while measuring, the shot's, or the
// next's from kWorldLead before it starts. Asked of the match once each, and drawn at once.
// Every feature setting back to the player's own (the ones the run changed).
void FeaturesBack() {
  for (const FeatureDef& f : Features()) {
    if (!f.cvar) continue;
    auto it = g.feature_before.find(f.cvar);
    if (it != g.feature_before.end() && rex::cvar::GetFlagByName(f.cvar) != it->second)
      rex::cvar::SetFlagByName(f.cvar, it->second);
  }
  g.feature_shot = -1;
}

// "On" for a feature: the player's own value, or the table's when theirs is off.
std::string FeatureOn(const FeatureDef& f) {
  auto it = g.feature_before.find(f.cvar);
  const std::string mine = it == g.feature_before.end() ? "" : it->second;
  return mine.empty() || mine == f.off ? f.on : mine;
}

// While the Feature cost scene measures: at each feature's first shot every setting back and this one off, at its
// third this one on.
void FeatureTick(Phase phase) {
  const bool in = phase == Phase::kMeasuring && g.scene < int(g.timeline.size()) &&
                  std::string(g.timeline[g.scene]->section) == "features";
  if (!in) {
    if (g.feature_shot >= 0) FeaturesBack();
    return;
  }
  if (g.shot < 0 || g.shot == g.feature_shot) return;
  g.feature_shot = g.shot;
  const int k = g.shot / kFeatureShots, part = g.shot % kFeatureShots;
  if (k >= int(Features().size())) return;
  const FeatureDef& f = Features()[k];
  if (part == 0) {
    for (const FeatureDef& o : Features()) {
      if (!o.cvar) continue;
      auto it = g.feature_before.find(o.cvar);
      if (it != g.feature_before.end() && rex::cvar::GetFlagByName(o.cvar) != it->second)
        rex::cvar::SetFlagByName(o.cvar, it->second);
    }
    if (f.cvar && g.feature_before.count(f.cvar)) rex::cvar::SetFlagByName(f.cvar, f.off);
  } else if (part == 2 && f.cvar && g.feature_before.count(f.cvar)) {
    rex::cvar::SetFlagByName(f.cvar, FeatureOn(f));
  } else if (part == 4 && f.cvar && g.feature_before.count(f.cvar)) {
    rex::cvar::SetFlagByName(f.cvar, f.off);
  }
  if (part % 2 == 0) REXLOG_INFO("BF benchmark: feature cost: {} {}", f.id, part == 2 ? "on" : "off");
}

// The Feature cost table from the last pass's Feature cost scene (under the lock).
std::vector<FeatureCost> FeatureCosts() {
  std::vector<FeatureCost> out;
  int si = -1;
  for (size_t i = 0; i < g.timeline.size(); ++i)
    if (std::string(g.timeline[i]->section) == "features") si = int(i);
  if (si < 0) return out;
  const SceneRun* run = nullptr;
  for (int p = int(g.runs.size()) - 1; p >= 0 && !run; --p)
    if (g.runs[p][si].measured) run = &g.runs[p][si];
  if (!run) return out;
  std::vector<double> ms_sum(g.timeline[si]->shots.size(), 0.0);
  std::vector<int> frames(ms_sum.size(), 0);
  for (size_t i = run->first_row; i < run->end_row && i < g.frames.size(); ++i)
    if (g.frames[i].shot < ms_sum.size()) ms_sum[g.frames[i].shot] += g.frames[i].ms, ++frames[g.frames[i].shot];
  auto fps = [&](size_t a, size_t b) {
    const double ms = ms_sum[a] + ms_sum[b];
    return ms > 0 ? (frames[a] + frames[b]) * 1000.0 / ms : 0.0;
  };
  auto gpu = [&](size_t a, size_t b) {  // the shots' GPU passes together
    if (b >= run->shots.size()) return -1.0;
    ShotMeasure m = run->shots[a];
    if (a != b) m.Add(run->shots[b]);
    return CountersOf(m).gpu_frame_ms;
  };
  for (size_t k = 0; k < Features().size(); ++k) {
    const FeatureDef& f = Features()[k];
    FeatureCost c;
    c.id = f.id, c.title = f.title;
    if (f.cvar && !g.feature_before.count(f.cvar)) {
      c.why = "not offered on this PC";
    } else if (kFeatureShots * k + 5 < ms_sum.size()) {
      const size_t off_a = kFeatureShots * k + 1, on = off_a + 2, off_b = off_a + 4;
      c.measured = frames[off_a] > 0 && frames[on] > 0 && frames[off_b] > 0;
      c.off_fps = fps(off_a, off_b), c.on_fps = fps(on, on);
      c.off_gpu_ms = gpu(off_a, off_b), c.on_gpu_ms = gpu(on, on);
      if (f.cvar && FeatureOn(f) != g.feature_before[f.cvar]) c.why = "off in your settings: measured on";
    }
    out.push_back(c);
  }
  for (const auto& [id, title] : RestartFeatures()) {
    FeatureCost c;
    c.id = id, c.title = title, c.why = "applies at the next start";
    out.push_back(c);
  }
  return out;
}

void WorldTick(Phase phase) {
  if (phase != Phase::kSettling && phase != Phase::kMeasuring) return;
  const SceneDef& def = *g.timeline[g.scene];
  auto first_world = [](const ShotDef& shot) { return shot.world_steps > 0 ? shot.worlds[0] : shot.world; };
  const WorldDef* want = first_world(def.shots.front());
  if (phase == Phase::kMeasuring) {
    // A shot's world asked for kWorldLead before it starts (Feature cost's and the ladder's change with their own
    // settling shot: none ahead). Inside a shot of steps, each step's as its part begins: the change is measured.
    const std::string section = def.section;
    const double now = Since(g.measure_at);
    const double t = now + (section == "features" || section == "settings" ? 0.0 : kWorldLead);
    double start = 0;
    for (const ShotDef& shot : def.shots) {
      if (t < start + shot.seconds) {
        if (shot.world_steps > 0 && now >= start) {
          const int k = std::clamp(int((now - start) / (shot.seconds / shot.world_steps)), 0, shot.world_steps - 1);
          want = shot.worlds[k];
        } else {
          want = first_world(shot);
        }
        break;
      }
      start += shot.seconds;
      want = shot.world_steps > 0 ? shot.worlds[shot.world_steps - 1] : shot.world;  // past the end: its last
    }
  }
  if (!want || want == g.world_sent) return;
  g.world_sent = want;
  world::Settings w;
  w.day_night = true, w.hour = want->hour, w.day_minutes = 0;
  w.cloud_cover = want->cloud_cover, w.cloud_rate = 0.33f, w.weather = want->weather;
  w.fog = want->fog, w.ground_fog = want->ground_fog, w.wind = want->wind;
  w.dynamic_storm = false;
  world::Request(w);
  native_x_renderer::SnapWorld(3.0);
  REXLOG_INFO("BF benchmark: the world set to {:.1f} h, clouds {:.2f}, weather {:.2f}, fog {:.2f}, ground fog {:.2f}",
              want->hour, want->cloud_cover, want->weather, want->fog, want->ground_fog);
}

// Every ladder setting back to the player's own (the ones the run changed).
void LadderBack() {
  for (const auto& [cvar, before] : g.ladder_before)
    if (rex::cvar::GetFlagByName(cvar.c_str()) != before) rex::cvar::SetFlagByName(cvar.c_str(), before);
  g.ladder_shot = -1;
}

// While the settings ladder measures: at each preset's settling shot, its settings put in (those that apply at once:
// the menu's list, Options::ladder).
void LadderTick(Phase phase) {
  const bool in = phase == Phase::kMeasuring && g.scene < int(g.timeline.size()) &&
                  std::string(g.timeline[g.scene]->section) == "settings";
  if (!in) {
    if (g.ladder_shot >= 0) LadderBack();
    return;
  }
  if (g.shot < 0 || g.shot == g.ladder_shot) return;
  g.ladder_shot = g.shot;
  const int k = g.shot / 2;
  if (g.shot % 2 != 0 || k >= int(g.opt.ladder.size())) return;
  for (const auto& [cvar, value] : g.opt.ladder[size_t(k)].second)
    if (g.ladder_before.count(cvar) && rex::cvar::GetFlagByName(cvar.c_str()) != value)
      rex::cvar::SetFlagByName(cvar.c_str(), value);
  REXLOG_INFO("BF benchmark: settings ladder: {}", g.opt.ladder[size_t(k)].first);
}

void AskLevel(const SceneDef& scene) {
  std::error_code ec;
  fs::create_directories(g.match_dir, ec);
  const fs::path tmp = g.match_dir / "level.tmp";
  WriteFile(tmp, std::string(scene.map) + "\n");
  fs::rename(tmp, g.match_dir / "level.txt", ec);
  g.loads_at_ask = LevelLoadCount();
  g.asked = true;
  REXLOG_INFO("BF benchmark: pass {} scene {} of {}: {} ({}) asked of the server", g.pass + 1, g.scene + 1,
              g.timeline.size(), scene.title, scene.map);
}

// The scene just measured is done (under the lock): the next, a new pass, or the end.
// A scene in the run: its section asked for (none asked: every one), Feature cost only when its option is on or it was
// asked for by name.
bool InRun(const Options& o, const SceneDef& s) {
  const bool asked = std::find(o.sections.begin(), o.sections.end(), s.section) != o.sections.end();
  if (std::string(s.section) == "features") return asked || (o.sections.empty() && o.features);
  if (std::string(s.section) == "fit") return asked;  // ours
  return o.sections.empty() || asked;
}

void NextScene() {
  ++g.scene;
  // Feature cost plays once, in the last pass (it is last in the timeline).
  if (g.scene < int(g.timeline.size()) && std::string(g.timeline[g.scene]->section) == "features" &&
      g.pass + 1 < g.opt.passes)
    g.scene = int(g.timeline.size());
  if (g.scene >= int(g.timeline.size())) {
    g.passes_done.push_back(BuildPass(g.pass));
    if (g.passes_done.back().total.frames.count)
      REXLOG_INFO("BF benchmark: pass {} done: {:.1f} FPS average", g.pass + 1,
                  g.passes_done.back().total.frames.average_fps);
    ++g.pass, g.scene = 0;
    if (g.pass >= g.opt.passes) return Finish(true);
  }
  KeepSoFar();  // ours
  // A scene on the level the last one played goes on in it (no load): the world and the camera change, the battle
  // and the ruins stay. The first scene of each pass loads its level again, so every pass starts the same.
  if (g.scene > 0 && std::string(g.timeline[g.scene]->map) == g.timeline[g.scene - 1]->map) {
    SetPhase(Phase::kSettling);
    REXLOG_INFO("BF benchmark: {} goes on in the level: its first view held {:.0f} s", g.timeline[g.scene]->title,
                kContinueSettle);
    return;
  }
  AskLevel(*g.timeline[g.scene]);
  SetPhase(Phase::kLoading);
}

}  // namespace

// --------------------------------------------------------------------------------------------------- the menu's

bool Begin(const Options& options, const fs::path& user_dir, const Picture& picture, MatchRequest* match,
           std::string* why) {
  if (PhaseOf() != Phase::kIdle) {
    if (why) *why = "A benchmark is already running.";
    return false;
  }
  input_device::StopRumble();  // a rumble already running stops; none is sent while it runs (input_settings.cpp)
  StopSampler();  // a run before it (its thread ended with it)
  std::lock_guard lock(g.mutex);
  g.opt = options, g.last_opt = options;
  g.opt.passes = std::clamp(options.passes, 1, 5);
  g.pic = picture;
  g.user = user_dir;
  g.timeline.clear();
  for (const SceneDef& s : Scenes())
    if (InRun(options, s)) g.timeline.push_back(&s);
  if (g.timeline.size() == 1 && std::string(g.timeline.front()->section) == "features") g.opt.passes = 1;
  g.ladder_before.clear(), g.ladder_shot = -1;
  for (const auto& [name, settings] : g.opt.ladder)
    for (const auto& [cvar, value] : settings) {
      const std::string v = rex::cvar::GetFlagByName(cvar.c_str());
      if (!v.empty()) g.ladder_before.emplace(cvar, v);
    }
  g.feature_before.clear(), g.feature_shot = -1;
  for (const FeatureDef& f : Features())
    if (f.cvar) {
      const std::string v = rex::cvar::GetFlagByName(f.cvar);
      if (!v.empty()) g.feature_before[f.cvar] = v;
    }
  if (g.timeline.empty()) {
    if (why) *why = "Nothing to run: choose a section.";
    return false;
  }
  g.started_wall = std::time(nullptr);
  g.started_text = TimeText(g.started_wall, "%Y-%m-%d %H:%M:%S");
  g.out = options.out.empty() ? user_dir / "benchmarks" / TimeText(g.started_wall, "%Y%m%d-%H%M%S") : options.out;
  g.match_dir = user_dir / "private_match" / "benchmark";
  std::error_code ec;
  fs::remove_all(g.match_dir, ec);
  fs::create_directories(g.match_dir, ec);
  g.runs.assign(size_t(g.opt.passes), std::vector<SceneRun>(g.timeline.size()));
  for (auto& pass : g.runs)
    for (size_t i = 0; i < pass.size(); ++i) pass[i].shots.resize(g.timeline[i]->shots.size());
  g.frames.clear();
  g.frames.reserve(1 << 20);
  g.passes_done.clear(), g.notes.clear();
  g.pass = 0, g.scene = 0, g.shot = -1, g.world_sent = nullptr;
  g.asked = false, g.had_match = false, g.out_of_match_since = {};
  g.geo_ready = false, g.soldier = 0;
  g.recent.assign(kGraphFrames, 0.f), g.recent_next = 0;
  g.finished.reset(), g.finished_ready = false;
  g.run_start = Clock::now();
  g_cancel_asked = false;
  g_fit_over = false;  // ours
  TakeOverSettings();
  // ours: measured as the game is played, without the clocks of the card's passes.
  if (std::string(g.timeline.front()->section) == "fit") rex::cvar::SetFlagByName("native_x_renderer_gpu_sections", "false");
  match->map = g.timeline.front()->map;
  match->event = 0;
  // A full server (TekRantGaming, 17 Dec 2026: "close-ups of actual battles happening between bots ... grenades being
  // thrown, rockets going off, tanks, jeeps"): 63 bots, every one fighting for one flag (bots.cpp, the battle).
  match->bots = 63, match->size = 64;
  match->dir = g.match_dir.string();
  match->extra.clear();
  match->extra.push_back({"--bf_bots_seed", "1943"});  // the bots' choices the same each run (bots.cpp)
  match->extra.push_back({"--bf_bots_aggression", "0.8"});  // pressing on, close in: a battle, not a stand-off
  match->weather_system = false;
  for (const SceneDef* sc : g.timeline) match->weather_system = match->weather_system || std::string(sc->section) != "classic";
  SetPhase(Phase::kJoining);
  g_sampler_stop = false;
  g_sampler = std::thread(SamplerLoop);
  REXLOG_INFO("BF benchmark: started: {} scenes a pass, {} pass{}, frame limit {}, the report to {}", g.timeline.size(),
              g.opt.passes, g.opt.passes == 1 ? "" : "es", g.pic.cap_fps > 0 ? fmt::format("{:.0f}", g.pic.cap_fps) : "none",
              g.out.string());
  return true;
}

void Tick() {
  const Phase phase = PhaseOf();
  if (phase == Phase::kIdle || phase == Phase::kFinished) {
    if (phase == Phase::kFinished && g_sampler.joinable() && g_sampler_stop.load()) g_sampler.join();
    return;
  }
  // ours: the picture stands and the game runs on behind it, for 30 s when the card is gone for good. No scene ends then, or its
  // pictures that nobody saw would be a result. What KeepSoFar wrote after the last whole scene is the report of such a run.
  if (native_x_renderer::CardStands()) return;
  if (g_cancel_asked.exchange(false)) return Cancel("cancelled by the player");
  std::lock_guard lock(g.mutex);
  // Out of the match for 15 s once in it (the server or the connection gone): the run ends with what it has.
  if (phase != Phase::kJoining) {
    if (InMatch()) g.out_of_match_since = {};
    else if (g.out_of_match_since == Clock::time_point{}) g.out_of_match_since = Clock::now();
    else if (Since(g.out_of_match_since) > 15) {
      g.notes.push_back("The match ended during the run (the connection to its server was lost).");
      return Finish(false);
    }
  }
  WorldTick(phase);
  FeatureTick(phase);
  LadderTick(phase);
  switch (phase) {
    case Phase::kJoining:
      if (InMatch() && LevelLoaded()) {
        g.had_match = true, g.asked = false;
        SetPhase(Phase::kLoading);
      } else if (Since(g.phase_at) > kJoinTimeout) {
        g.notes.push_back("The benchmark's match did not start in time.");
        Finish(false);
      }
      break;
    case Phase::kLoading: {
      const bool level_in = g.asked ? LevelLoadCount() > g.loads_at_ask : true;
      const bool in_world = g_local_in_world_since.load() != 0;
      if (level_in && LevelLoaded() && !ScenePoints(*g.timeline[g.scene]).empty() &&
          (in_world || Since(g.phase_at) > kSpawnWait)) {
        if (!in_world) g.notes.push_back(fmt::format("{}: the soldier did not spawn (measured anyway).", g.timeline[g.scene]->title));
        g.geo_ready = false;
        g.props_ready = false, g.props_group.clear(), g.props_read_at = {};  // the new level's list, once its scan is done
        g.props_shot_key = -1, g.props_asked = 0, g.building = -1, g.building_shot_key = -1;
        g.ruin.clear(), g.ruin_props.clear(), g.ruin_shot_key = -1;
        g.stage_ready = false, g.stage_read_at = {};
        g.hot_ready = false, g.hot_read_at = {}, g.hot_eased_at = {};
        SetPhase(Phase::kSettling);
        REXLOG_INFO("BF benchmark: {} is in: its first view held {:.0f} s", g.timeline[g.scene]->title, kSettleSeconds);
      } else if (Since(g.phase_at) > kLoadTimeout) {
        g.notes.push_back(fmt::format("{} did not load in time.", g.timeline[g.scene]->title));
        Finish(false);
      }
      break;
    }
    case Phase::kSettling:
      if (g.geo_ready && Since(g.phase_at) >= (g.scene > 0 && std::string(g.timeline[g.scene]->map) ==
                                                                  g.timeline[g.scene - 1]->map
                                                   ? kContinueSettle
                                                   : kSettleSeconds)) {
        SceneRun& run = g.runs[g.pass][g.scene];
        run.first_row = g.frames.size();
        run.marks.clear();
        run.marks.push_back(MarkNow());
        g.shot = 0;
        g.measure_at = Clock::now();
        SetPhase(Phase::kMeasuring);
        g.live_at = {};
      }
      break;
    case Phase::kMeasuring: {
      const SceneDef& def = *g.timeline[g.scene];
      if (Since(g.measure_at) < def.Seconds() && !g_fit_over) break;  // ours: or the preset test has its answer
      SceneRun& run = g.runs[g.pass][g.scene];
      while (run.marks.size() < def.shots.size() + 1) run.marks.push_back(MarkNow());
      for (size_t k = 0; k < def.shots.size() && k + 1 < run.marks.size(); ++k)
        Difference(run.marks[k], run.marks[k + 1], &run.shots[k]);
      run.end_row = g.frames.size();
      run.measured = true;
      g.shot = -1;
      REXLOG_INFO("BF benchmark: {} measured: {} frames", def.title, run.end_row - run.first_row);
      NextScene();
      break;
    }
    default:
      break;
  }
}

// ours: see benchmark.h
double FitTime() {
  if (PhaseOf() != Phase::kMeasuring) return -1;
  std::lock_guard lock(g.mutex);
  if (g.shot < 0 || g.scene >= int(g.timeline.size()) || std::string(g.timeline[g.scene]->section) != "fit") return -1;
  return Since(g.measure_at);
}
std::vector<float> FitFrames(double from, double to) {
  std::vector<float> out;
  std::lock_guard lock(g.mutex);
  for (size_t i = g.frames.size(); i-- > 0 && g.frames[i].t >= from;)
    if (g.frames[i].t < to) out.push_back(g.frames[i].ms);
  return out;
}
void FitEnd() { g_fit_over = true; }

void Cancel(const std::string& why) {
  {
    std::lock_guard lock(g.mutex);
    const Phase p = PhaseOf();
    if (p == Phase::kIdle || p == Phase::kWriting || p == Phase::kFinished) return;
    REXLOG_INFO("BF benchmark: cancelled ({})", why);
    g.notes.push_back("Cancelled: " + why + ".");
    Finish(false);
  }
  StopSampler();
}

void Abort() {
  {
    std::lock_guard lock(g.mutex);
    if (PhaseOf() == Phase::kIdle) return;
    g_sampler_stop = true;
    GiveBackSettings();
    LadderBack();
    FeaturesBack();
    g.frames.clear(), g.runs.clear(), g.finished.reset(), g.finished_ready = false;
    SetPhase(Phase::kIdle);
  }
  StopSampler();
  REXLOG_INFO("BF benchmark: dropped before its match started");
}

Phase PhaseNow() { return PhaseOf(); }
bool Running() { return PhaseOf() != Phase::kIdle; }

bool TakeFinished(fs::path* folder, std::shared_ptr<const Report>* report) {
  if (PhaseOf() != Phase::kFinished) return false;
  StopSampler();
  std::lock_guard lock(g.mutex);
  if (!g.finished_ready) return false;
  if (folder) *folder = g.finished_folder;
  if (report) *report = g.finished;
  g.finished_ready = false;
  g.frames.clear(), g.frames.shrink_to_fit();
  g.runs.clear();
  SetPhase(Phase::kIdle);
  return true;
}

std::vector<SceneInfo> TimelineFor(const Options& options) {
  std::vector<SceneInfo> out;
  for (const SceneDef& s : Scenes())
    if (InRun(options, s)) out.push_back({s.section, s.id, s.title, s.Seconds()});
  return out;
}

// A scene's time besides its measure: a level's load and first view, or (the same level as the scene before) a short
// hold.
static double LeadIn(const std::vector<const SceneDef*>& timeline, size_t i) {
  const bool same = i > 0 && std::string(timeline[i]->map) == timeline[i - 1]->map;
  return same ? kContinueSettle : kLoadEstimate + kSettleSeconds;
}

double EstimateSeconds(const Options& options) {
  std::vector<const SceneDef*> timeline;
  for (const SceneDef& s : Scenes())
    if (InRun(options, s)) timeline.push_back(&s);
  double pass = 0, once = 0;
  for (size_t i = 0; i < timeline.size(); ++i)
    (std::string(timeline[i]->section) == "features" ? once : pass) += LeadIn(timeline, i) + timeline[i]->Seconds();
  // The match's start (hosted and joined; its first level's load is the first scene's).
  return pass * std::clamp(options.passes, 1, 5) + once + 10.0;
}

std::vector<std::string> Sections() {
  std::vector<std::string> out;
  for (const SceneDef& s : Scenes())
    if (std::string(s.section) != "fit" &&  // ours
        std::find(out.begin(), out.end(), s.section) == out.end()) out.push_back(s.section);
  return out;
}

std::vector<float> LoadGraph(const fs::path& folder, size_t columns) {
  std::ifstream in(folder / "frames.csv");
  std::vector<FrameRow> rows;
  std::string line;
  std::getline(in, line);  // the header
  while (std::getline(in, line)) {
    // pass,scene,shot,seconds,frame_ms: the pass first, the frame time last.
    const size_t comma = line.find(','), last = line.rfind(',');
    if (comma == std::string::npos || last == comma) continue;
    const int pass = std::atoi(line.c_str());
    if (pass != 1) {
      if (pass > 1) break;  // pass 1's rows come first
      continue;
    }
    rows.push_back({1, 0, 0, 0, float(std::atof(line.c_str() + last + 1))});
  }
  return PeakColumns(rows, columns);
}

Options LastOptions() {
  std::lock_guard lock(g.mutex);
  return g.last_opt;
}

std::vector<fs::path> SavedReports(const fs::path& user_dir, size_t max) {
  std::vector<fs::path> out;
  std::error_code ec;
  for (const auto& e : fs::directory_iterator(user_dir / "benchmarks", ec))
    if (e.is_directory(ec) && fs::exists(e.path() / "results.json", ec)) out.push_back(e.path());
  // The folders are named by their start (yyyymmdd-hhmmss): by name, newest first.
  std::sort(out.begin(), out.end(), [](const fs::path& a, const fs::path& b) { return a.filename() > b.filename(); });
  if (out.size() > max) out.resize(max);
  return out;
}

std::shared_ptr<const Report> LoadReport(const fs::path& folder, std::string* why) {
  std::ifstream in(folder / "results.json", std::ios::binary);
  if (!in) {
    if (why) *why = "no results.json";
    return nullptr;
  }
  const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  auto r = FromJson(text, why);
  return r ? std::make_shared<const Report>(std::move(*r)) : nullptr;
}

// ours: see benchmark.h.
bool TakeUnseen(const fs::path& user_dir, fs::path* folder, std::shared_ptr<const Report>* report) {
  bool found = false;
  for (const fs::path& at : SavedReports(user_dir, 1000)) {  // the newest first
    std::error_code ec;
    if (!fs::remove(at / kUnseen, ec) || found) continue;  // none there, or it cannot be taken away
    if (auto r = LoadReport(at)) *folder = at, *report = std::move(r), found = true;
  }
  return found;
}

void NoteSeen(const fs::path& folder) {
  std::error_code ec;
  fs::remove(folder / kUnseen, ec);
}

void NoteClosed() {
  if (native_x_renderer::CardStands()) return;  // ours: the card ended the run and not the player
  const Phase phase = PhaseOf();
  if (phase == Phase::kIdle || phase == Phase::kWriting || phase == Phase::kFinished) return;
  std::unique_lock lock(g.mutex, std::try_to_lock);  // (the threads end around it: never wait for one)
  if (lock) NoteSeen(g.out);
}

// ----------------------------------------------------------------------------------------------- the hooks

void Frame() {
  const Phase phase = PhaseOf();
  if (phase == Phase::kIdle) return;
  if (native_x_renderer::CardStands()) return;  // ours: the first picture after a stop has the whole of it as its time
  const auto now = Clock::now();
  std::lock_guard lock(g.mutex);
  const float ms = g.last_frame == Clock::time_point{} ? 0.f
                                                       : std::chrono::duration<float, std::milli>(now - g.last_frame).count();
  g.last_frame = now;
  if (ms <= 0) return;
  if (!g.recent.empty()) g.recent[g.recent_next] = ms, g.recent_next = (g.recent_next + 1) % g.recent.size();
  if (phase != Phase::kMeasuring || g.shot < 0) return;
  const SceneDef& def = *g.timeline[g.scene];
  const double t = std::chrono::duration<double>(now - g.measure_at).count();
  const int shot = ShotAt(def, t, nullptr);
  if (shot < 0) return;  // past the scene's end: Tick ends it
  SceneRun& run = g.runs[g.pass][g.scene];
  while (int(run.marks.size()) <= shot) run.marks.push_back(MarkNow());  // a new shot: its start's totals
  g.shot = shot;
  g.frames.push_back({uint16_t(g.pass + 1), uint16_t(g.scene), uint16_t(shot), float(t), ms});
}

namespace {
#include <bf/reborn/game/menu_scene_pad.inc>  // ours: the main menu's scene
}  // namespace

void Pad(PPCContext& ctx, uint8_t* base, uint8_t* pad, bool hidden) {
  if (bf::reborn::menu_scene::mine()) {
    if (InMatch()) ScenePad(ctx, base, pad);
    return;
  }
  const Phase phase = PhaseOf();
  if (phase != Phase::kLoading && phase != Phase::kSettling && phase != Phase::kMeasuring) return;
  if (!InMatch()) return;
  // B, Back (View) or Start (Menu) cancels; then nothing of the pad for the game.
  const uint16_t buttons = uint16_t(pad[0] << 8 | pad[1]);
  {
    std::lock_guard lock(g.mutex);
    const uint16_t pressed = buttons & ~g.last_buttons;
    g.last_buttons = buttons;
    const bool fit = g.scene < int(g.timeline.size()) && std::string(g.timeline[g.scene]->section) == "fit";  // ours: no way out of it
    if (!hidden && !fit && (pressed & (0x2000 | 0x0020 | 0x0010))) g_cancel_asked = true;
  }
  std::memset(pad, 0, 12);
  // The server's idle kick (free_cam.cpp's way): every 600 reads the look stick goes right and left for four reads each.
  {
    static uint32_t reads = 0;
    const uint32_t phase_read = reads++ % 600;
    if (phase_read < 8) {
      const uint16_t v = uint16_t(int16_t(phase_read < 4 ? 24576 : -24576));
      pad[8] = uint8_t(v >> 8), pad[9] = uint8_t(v & 0xFF);
    }
  }
  if (phase == Phase::kLoading) return;
  const uint32_t client = freecam::Client();
  const uint32_t camera = client ? camera_path::Load32(base, client + 0xA4) : 0;
  if (!camera) return;
  std::lock_guard lock(g.mutex);
  if (g.scene >= int(g.timeline.size())) return;
  // (Again under the lock: the scene may have ended since the phase was read, its next one asked for.)
  if (PhaseOf() != phase) return;
  const SceneDef& def = *g.timeline[g.scene];
  bool switch_view = false;
  if (!g.geo_ready) {
    if (!BuildGeometry(def)) return;
    g.geo_ready = true, switch_view = true;
    rex::cvar::SetFlagByName("native_x_renderer_hide_hud", "true");
  }
  // A soldier spawned again (after a death, or the level's first): the free view again, as his spawn takes the view.
  if (const uint32_t soldier = SoldierNow(base); soldier != g.soldier) g.soldier = soldier, switch_view = true;
  if (switch_view) {
    PPCContext call = ctx;
    call.r3.u64 = client;
    call.r4.u64 = 1;  // the free view (free_cam.cpp kFreeView)
    sub_82254B28(call, base);
  }
  double into = 0;
  int shot = 0;
  bool cues = false;  // the shot's events: only inside the shot's own time
  if (phase == Phase::kMeasuring) {
    shot = ShotAt(def, std::chrono::duration<double>(Clock::now() - g.measure_at).count(), &into);
    cues = shot >= 0;
    if (shot < 0) shot = int(def.shots.size()) - 1, into = def.shots.back().seconds;
  }
  V3 place, look;
  const Cam cam = def.shots[size_t(shot)].cam;
  g.scene_len = def.Seconds();
  g.scene_t = phase == Phase::kMeasuring ? std::chrono::duration<double>(Clock::now() - g.measure_at).count() : 0.0;
  if (cues && cam == Cam::kProps) PropCues(def.shots[size_t(shot)], into);
  else if (cues && cam == Cam::kBuilding) BuildingCue(def.shots[size_t(shot)], into);
  else if (cues && cam == Cam::kDestruction) DestructionCues(def.shots[size_t(shot)], into);
  else ReadProps();  // read ahead, so a shot starts on its cluster
  ReadStage();
  ReadHot();
  Track(ctx, base);
  if (phase == Phase::kMeasuring) AssaultCue(def, std::chrono::duration<double>(Clock::now() - g.measure_at).count());
  if (cam == Cam::kAssault) AssaultFollow(def.shots[size_t(shot)]);
  else g.follow = 0, g.follow_ok = false;
  Pose(def.shots[size_t(shot)], into, &place, &look);
  camera_path::WriteCamera(base, camera, place, look, g.handed);
}

bool WantsSpawn() {
  if (bf::reborn::menu_scene::mine()) return true;  // ours: the free view needs a soldier in the world
  const Phase p = PhaseOf();
  return p == Phase::kJoining || p == Phase::kLoading || p == Phase::kSettling || p == Phase::kMeasuring;
}

std::string SceneSection() {
  if (PhaseOf() == Phase::kIdle) return {};
  std::lock_guard lock(g.mutex);
  if (g.timeline.empty()) return {};
  return g.timeline[size_t(std::clamp(g.scene, 0, int(g.timeline.size()) - 1))]->section;
}

LiveView Live() {
  LiveView v;
  v.phase = PhaseOf();
  if (v.phase == Phase::kIdle) return v;
  std::lock_guard lock(g.mutex);
  if (g.timeline.empty()) return v;
  const int scene = std::min(g.scene, int(g.timeline.size()) - 1);
  const SceneDef& def = *g.timeline[size_t(scene)];
  v.section = SectionTitle(def.section), v.scene = def.title;
  v.scene_index = scene, v.scene_count = int(g.timeline.size());
  v.pass = std::min(g.pass + 1, g.opt.passes), v.passes = g.opt.passes;
  if (g.shot >= 0 && g.shot < int(def.shots.size())) {
    v.shot = def.shots[size_t(g.shot)].title;
    if (const char* state = def.shots[size_t(g.shot)].state) v.state = state;
  }
  double fps = 0, frame_ms = 0;
  if (FrameRateNow(&fps, &frame_ms)) v.fps_now = fps;
  // This scene's figures so far, twice a second.
  if (v.phase == Phase::kMeasuring && Since(g.live_at) > 0.5) {
    g.live_at = Clock::now();
    const SceneRun& run = g.runs[size_t(g.pass)][size_t(scene)];
    std::vector<float> ms;
    for (size_t i = run.first_row; i < g.frames.size(); ++i) ms.push_back(g.frames[i].ms);
    const FrameStats s = Summarize(std::span<const float>(ms));
    g.live_avg = s.average_fps, g.live_low = s.low1_fps;
  }
  v.fps_average = g.live_avg, v.low1 = g.live_low, v.busy = g.busy_now;
  // How far through: every scene counts its load, settle and shots.
  double total = 0, done = 0;
  for (int p = 0; p < g.opt.passes; ++p)
    for (size_t s = 0; s < g.timeline.size(); ++s) {
      const double lead = LeadIn(g.timeline, s), load = lead > kContinueSettle ? kLoadEstimate : 0.0;
      const double len = lead + g.timeline[s]->Seconds();
      total += len;
      if (p < g.pass || (p == g.pass && int(s) < scene)) done += len;
      else if (p == g.pass && int(s) == scene) {
        if (v.phase == Phase::kSettling) done += load + std::min(lead - load, Since(g.phase_at));
        else if (v.phase == Phase::kMeasuring) done += lead + std::min(g.timeline[s]->Seconds(), Since(g.measure_at));
        else if (v.phase == Phase::kLoading) done += std::min(kLoadEstimate * 0.9, Since(g.phase_at));
      }
    }
  v.progress = total > 0 ? std::clamp(done / total, 0.0, 1.0) : 0;
  v.remaining_s = std::max(0.0, total - done);
  for (size_t i = 0; i < g.recent.size(); ++i) v.graph.push_back(g.recent[(g.recent_next + i) % g.recent.size()]);
  return v;
}

}  // namespace bf1943::benchmark
