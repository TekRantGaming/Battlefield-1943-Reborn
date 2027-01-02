// The game side API of our render layer (tasks T-0209 and T-0244): api.h. The time windows, clamps and copies follow
// NativeXRenderer's of Reborn 0.4.8.12 (11530c90; NativeXRenderer is MIT, Copyright (c) 2026 Gustavo Garcia), written
// again here without DiligentCore. test/ of this folder checks them against NativeXRenderer's own functions, and
// port/renderer/features/game/test the calls the frame uses.
#include "api.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <time.h>
#endif

namespace bf::render::api {

namespace {

using Clock = std::chrono::steady_clock;

// The clock, with a test's moves (advance_clock_for_test) and hold (hold_clock_for_test).
std::atomic<int64_t> g_test_offset{0};
std::atomic<bool> g_test_hold{false};
Clock::time_point now() {
  const Clock::time_point from = g_test_hold.load(std::memory_order_relaxed) ? Clock::time_point(std::chrono::hours(1))
                                                                             : Clock::now();
  return from + Clock::duration(g_test_offset.load(std::memory_order_relaxed));
}
constexpr auto kQuarter = std::chrono::milliseconds(250);
double seconds_since(Clock::time_point at) { return std::chrono::duration<double>(now() - at).count(); }
constexpr auto kHalf = std::chrono::milliseconds(500);
constexpr auto kSecond = std::chrono::seconds(1);

// When something was last told.
struct Told {
  bool known = false;
  Clock::time_point at{};
  void mark() { known = true, at = now(); }
  double age() const { return known ? seconds_since(at) : 1e9; }
  bool within(Clock::duration life) const { return known && now() - at <= life; }
};
float finite_clamp(float v, float least, float most, float otherwise) {
  return std::isfinite(v) ? std::clamp(v, least, most) : otherwise;
}

std::mutex g_mutex;  // every value below that is not atomic

std::atomic<bool> g_renders{false};
std::atomic<double> g_aspect_factor{1.0};
std::atomic<int> g_nis{-1};  // -1 not known, 0 does not run, 1 runs
std::string g_gpu_name;
std::atomic<int> g_temporal{-1};  // -1 not known; bits: 1 FSR 4, 2 FSR 3.1, 4 XeSS, 8 DLSS
std::atomic<BenchmarkProvider> g_benchmark{nullptr};
std::atomic<bool> g_benchmark_requested{false};
std::atomic<WorldProvider> g_world_provider{nullptr};
std::atomic<LightningProvider> g_lightning_provider{nullptr};

Textures g_textures;

// HUD markers: cells of 64 pixels over 1280 x 720.
struct HudMarker {
  float x, y;
  Clock::time_point at;
};
constexpr int kMarkerCell = 64, kMarkerColumns = (1280 + kMarkerCell - 1) / kMarkerCell,
              kMarkerRows = (720 + kMarkerCell - 1) / kMarkerCell;
std::array<std::vector<HudMarker>, kMarkerColumns * kMarkerRows> g_markers;
int marker_column(double x) { return std::clamp(int(std::floor(x / kMarkerCell)), 0, kMarkerColumns - 1); }
int marker_row(double y) { return std::clamp(int(std::floor(y / kMarkerCell)), 0, kMarkerRows - 1); }
constexpr auto kMarkerLife = std::chrono::milliseconds(200);

struct ScopeNote {
  bool on = false;
  float right[3] = {}, up[3] = {}, back[3] = {}, tan_half_v = 0.5f, zoom = 1.0f;
  Clock::time_point at{};
} g_scope;

struct ListenerNote {
  float eye[3] = {}, right[3] = {}, forward[3] = {};
  Clock::time_point at{};
  bool known = false;
} g_listener;

bool g_eye_covered = false;
bool g_eye_covered_known = false;
Clock::time_point g_eye_covered_at{};
bool g_game_menu_known = false;
Clock::time_point g_game_menu_at{};
std::atomic<bool> g_vsync{true};
std::atomic<bool> g_aspect_box{false};

struct ProbeSlot {
  float x = 0.0f, z = 0.0f;
  uint32_t id = 0;
  bool asked = false, answered = false;
  // GroundProbe's answer, kept apart from the slot: the camera asks again at once.
  uint32_t answer_id = 0;
  float answer = 0.0f;
} g_probe;
struct CameraGroundNote {
  float x = 0.0f, z = 0.0f, ground = 0.0f;
  bool valid = false;
  uint32_t next = 0;
} g_camera_ground;

// How often each copied set was given (set_versions).
struct Counters {
  std::atomic<uint32_t> night_lamps{0}, night_models{0}, night_rooms{0}, storm_pattern{0}, frozen_ice{0}, ground_decal{0};
  std::atomic<uint32_t> textures{0}, texture_pictures{0};
} g_versions;
void bump(std::atomic<uint32_t>& version) { version.fetch_add(1, std::memory_order_release); }
// One of textures()'s values, counted when it changes. Under g_mutex.
template <class T>
void set_texture_value(T& value, T now) {
  if (value == now) return;
  value = now;
  bump(g_versions.textures);
}

std::vector<NightLamp> g_night_lamps;
NightModelSet g_night_models;
std::atomic<bool> g_night_vehicle_seated{false};
MapArea g_map;
std::vector<float> g_player_groups;
std::atomic<bool> g_eye_on_foot{true};

WorldState g_world;
bool g_world_set = false;
Clock::time_point g_world_at{};
Clock::time_point g_snap_until{};
uint32_t g_snaps = 0;

std::vector<ViewEvent> g_view_events;

std::array<CameraMove, 16> g_attached{};
std::array<Clock::time_point, 16> g_attached_at{};
std::array<bool, 16> g_attached_written{};
uint32_t g_attached_next = 0;

bool g_weapon_move_on = false;
double g_weapon_move[16] = {};
float g_weapon_move_py = 0.0f;
Clock::time_point g_weapon_move_until{};
std::atomic<uint32_t> g_view_moves{0};  // the calls of both

bool g_crosshair_known = false;
Clock::time_point g_crosshair_until{};
float g_ads_blend = 0.0f;
Clock::time_point g_ads_until{};
int g_skin = 0;
Clock::time_point g_skin_at{};
bool g_blur_paused_known = false;
Clock::time_point g_blur_paused_until{};

// T-0244: the calls that 0.4.8.7 added.
InitializeArgs g_initialize;
std::atomic<StartProvider> g_start_provider{nullptr};
PreGamePresenter g_pre_game;
std::atomic<bool> g_device_lost{false};
TexturePictureVariants g_picture_variants;
thread_local uint32_t t_patch_variant = 0;
std::atomic<const char*> g_repatch_reason{nullptr};
SunSource g_sun_source;
bool g_sun_fed_known = false;
Clock::time_point g_sun_fed_until{};
NightRoomSet g_night_rooms;
StormPatternSet g_storm;
constexpr uint32_t kMaxFogMovers = 32, kMaxFogOnce = 16;
std::vector<FogPusher> g_fog_movers;
bool g_fog_movers_known = false;
Clock::time_point g_fog_movers_at{};
std::vector<FogPusher> g_fog_once;
std::atomic<bool> g_eye_in_world{true};
std::atomic<int> g_skin_magazine{0};
WeaponSkinShots g_skin_shots;
Clock::time_point g_skin_shot_at{};
std::atomic<FrameDiagnosticsFn> g_frame_fn{nullptr};
std::atomic<DiagnosticsTotalsProvider> g_totals_provider{nullptr};
std::atomic<VideoMemoryProvider> g_video_memory_provider{nullptr};
std::atomic<bool (*)()> g_card_stands_provider{nullptr};

// The calls of 0.4.8.12.
std::atomic<uint32_t> g_stored_queued{0}, g_stored_done{0}, g_stored_loading{0}, g_stored_finished{1};
std::mutex g_next_map_mutex;
std::string g_next_map;
uint32_t g_next_map_told = 0;
std::atomic<bool> g_driver_changed{false};
std::atomic<uint32_t> g_failed_pipelines{0};
struct Here {
  float a = 0.0f, b = 0.0f;
  Told told;
} g_rain_here, g_wind_here;
std::atomic<ThunderProvider> g_thunder_provider{nullptr};
std::atomic<float> g_cloud_buffet{0.0f};
std::atomic<uint32_t> g_ground_clears{0};
std::atomic<int> g_flash_level{0};
std::atomic<float> g_hud_lift{1.0f}, g_hud_fit{1.0f};  // the second: below 0 when the HUD's parts lie at the picture's ends
float g_colour[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
bool g_colour_on = false;
std::array<GroundRing, kMaxGroundRings> g_rings;
uint32_t g_ring_count = 0;
Told g_rings_told, g_rings_drawn;
float g_main_eye[3] = {};
Told g_main_eye_told;
HeldFlag g_held;
Told g_held_told;
Disco g_disco;
std::atomic<bool> g_christmas{false};
Told g_bombers;
float g_event_fall = 0.0f, g_event_cover = 0.0f;
Told g_event_snow;
FrozenIce g_ice;
std::atomic<bool> g_ice_set{false};
GroundDecalSet g_decal;
std::vector<GroundDecalSet> g_more_decals;
std::atomic<bool> g_decal_set{false};
BossScene g_boss;
Told g_boss_told, g_boss_round, g_present_round;
float g_quake_strength = 0.0f;
double g_quake_length = 0.0;
Told g_quake;

// The median of the last nine numbers, while the last came within half a second.
class RecentMedian {
 public:
  void add(double ms) {
    values_[next_++ % values_.size()] = float(ms);
    std::array<float, 9> sorted = values_;
    const size_t n = std::min(next_, sorted.size());
    std::nth_element(sorted.begin(), sorted.begin() + n / 2, sorted.begin() + n);
    median_ = sorted[n / 2];
    told_.mark();
  }
  bool get(float* ms) const {
    if (!told_.within(kHalf)) return false;
    *ms = median_;
    return true;
  }

 private:
  std::array<float, 9> values_{};
  size_t next_ = 0;
  float median_ = 0.0f;
  Told told_;
};
RecentMedian g_gpu_cost, g_renderer_cost;
std::mutex g_cost_mutex;  // the two above
std::atomic<uint32_t> g_frames_captured{0}, g_frames_presented{0}, g_frames_shown{0};

// NativeXRenderer's ring of GPU section times (diag.cpp): the last 512 frames, 64 sections.
constexpr int kMaxSections = 64;
constexpr uint64_t kGpuFrames = 512;
struct GpuFrame {
  uint64_t frame = UINT64_MAX;
  float ms[kMaxSections] = {};
};
std::mutex g_gpu_mutex;
std::array<GpuFrame, kGpuFrames> g_gpu_frames;
const char* g_gpu_names[kMaxSections] = {};
struct GpuTotal {
  double ms = 0.0;
  uint64_t frames = 0, last = 0;  // last: the last frame timed, plus one
};
std::array<GpuTotal, kMaxSections> g_gpu_totals;

}  // namespace

void Initialize(const Profile& profile, rex::system::IGraphicsSystem* graphics, rex::ui::Window* window,
                const std::filesystem::path& cache_root) {
  {
    std::lock_guard hold(g_mutex);
    g_initialize.profile = &profile;
    g_initialize.graphics = graphics;
    g_initialize.window = window;
    g_initialize.cache_root = cache_root;
  }
  if (const StartProvider fn = g_start_provider.load(std::memory_order_acquire))
    g_renders.store(fn(profile, graphics, window, cache_root), std::memory_order_relaxed);
}

bool StartPreGamePresenter(rex::ui::Window* window) {
  PreGamePresenter p;
  {
    std::lock_guard hold(g_mutex);
    p = g_pre_game;
  }
  return p.start && p.start(window);
}

void PresentPreGameFrame() {
  PreGamePresenter p;
  {
    std::lock_guard hold(g_mutex);
    p = g_pre_game;
  }
  if (p.present) p.present();
}

void StopPreGamePresenter() {
  PreGamePresenter p;
  {
    std::lock_guard hold(g_mutex);
    p = g_pre_game;
  }
  if (p.stop) p.stop();
}

bool Renders() { return g_renders.load(std::memory_order_relaxed); }

bool DeviceLost() { return g_device_lost.load(std::memory_order_relaxed); }

bool CardStands() {
  bool (*const fn)() = g_card_stands_provider.load(std::memory_order_acquire);
  return DeviceLost() || (fn && fn());
}

void StorageProgress(uint32_t* queued, uint32_t* done, uint32_t* loading, uint32_t* finished) {
  if (queued) *queued = g_stored_queued.load(std::memory_order_relaxed);
  if (done) *done = g_stored_done.load(std::memory_order_relaxed);
  if (loading) *loading = g_stored_loading.load(std::memory_order_relaxed);
  if (finished) *finished = g_stored_finished.load(std::memory_order_acquire);
}
void SetNextMap(const std::string& name) {
  std::lock_guard hold(g_next_map_mutex);
  ++g_next_map_told;
  if (g_next_map == name) return;
  g_next_map = name;
  g_stored_finished.store(0, std::memory_order_release);  // it was of another map: the layer says it anew at its next frame
}
std::string next_map(uint32_t* told) {
  std::lock_guard hold(g_next_map_mutex);
  if (told) *told = g_next_map_told;
  return g_next_map;
}
bool DriverChanged() { return g_driver_changed.load(std::memory_order_acquire); }
uint32_t FailedPipelines() { return g_failed_pipelines.load(std::memory_order_relaxed); }

void SetTexturePatcher(TexturePatchFn fn) {
  std::lock_guard hold(g_mutex);
  set_texture_value(g_textures.patcher, fn);
}
void SetTextureUpscaler(TextureUpscaleFn fn) {
  std::lock_guard hold(g_mutex);
  set_texture_value(g_textures.upscaler, fn);
}
void SetTextureUpscalerRgba(TextureUpscaleRgbaFn fn) {
  std::lock_guard hold(g_mutex);
  set_texture_value(g_textures.upscaler_rgba, fn);
}
void SetTextureUpscalerImage(TextureUpscaleImageFn fn) {
  std::lock_guard hold(g_mutex);
  set_texture_value(g_textures.upscaler_image, fn);
}
void SetUpscaledTextures(bool on) {
  std::lock_guard hold(g_mutex);
  set_texture_value(g_textures.upscaled_on, on);
}
int TestUtilityShaders() { return 0; }
void RepatchTextures() {
  std::lock_guard hold(g_mutex);
  ++g_textures.repatch_count;
  bump(g_versions.textures);
}
void RepatchTextures(const char* why) {
  g_repatch_reason.store(why, std::memory_order_release);
  RepatchTextures();
}
void PrepareTexturePictures(const std::vector<uint32_t>& variants) {
  std::lock_guard hold(g_mutex);
  g_picture_variants.variants = variants;
  ++g_picture_variants.generation;
  bump(g_versions.texture_pictures);
}
uint32_t TexturePatchVariant() { return t_patch_variant; }

double AspectFactor() { return Renders() ? g_aspect_factor.load(std::memory_order_relaxed) : 1.0; }
void SetGameAspectBox(bool on) {
  if (Renders()) g_aspect_box.store(on, std::memory_order_relaxed);
}

void NoteHudMarker(float x, float y) {
  if (!std::isfinite(x) || !std::isfinite(y)) return;
  const auto t = now();
  std::lock_guard hold(g_mutex);
  std::vector<HudMarker>& cell = g_markers[marker_row(y) * kMarkerColumns + marker_column(x)];
  std::erase_if(cell, [&](const HudMarker& m) { return t - m.at > kMarkerLife || (m.x == x && m.y == y); });
  if (cell.size() < 1024) cell.push_back({x, y, t});
}

bool NearHudMarker(double x, double y, double radius, double* marker_x, double* marker_y, bool newest) {
  const auto t = now();
  std::lock_guard hold(g_mutex);
  double best = radius * radius;
  bool found = false;
  Clock::time_point latest{};
  for (int row = marker_row(y - radius); row <= marker_row(y + radius); ++row) {
    for (int column = marker_column(x - radius); column <= marker_column(x + radius); ++column) {
      for (const HudMarker& m : g_markers[row * kMarkerColumns + column]) {
        if (t - m.at > kMarkerLife) continue;
        const double dx = m.x - x, dy = m.y - y;
        if (newest) {
          // The latest within the radius. A later marker of the same time does not replace it.
          if (dx * dx + dy * dy > radius * radius || (found && m.at <= latest)) continue;
          latest = m.at;
          found = true;
        } else {
          if (dx * dx + dy * dy > best) continue;
          best = dx * dx + dy * dy;
          found = true;
        }
        if (marker_x) *marker_x = m.x;
        if (marker_y) *marker_y = m.y;
      }
    }
  }
  return found;
}

void NoteScopeView(bool on, const float right[3], const float up[3], const float back[3], float tan_half_v_own,
                   float zoom) {
  std::lock_guard hold(g_mutex);
  ScopeNote& n = g_scope;
  n.on = on;
  n.zoom = std::isfinite(zoom) ? std::clamp(zoom, 0.0f, 2.0f) : 1.0f;
  n.at = now();
  for (int i = 0; i < 3; ++i) n.right[i] = right[i], n.up[i] = up[i], n.back[i] = back[i];
  n.tan_half_v = std::isfinite(tan_half_v_own) ? std::clamp(tan_half_v_own, 0.05f, 4.0f) : 0.5f;
}

bool ScopeView(float right[3], float up[3], float back[3], float& tan_half_v_own, float& zoom) {
  std::lock_guard hold(g_mutex);
  const ScopeNote& n = g_scope;
  if (!n.on || now() - n.at > kQuarter) return false;
  for (int i = 0; i < 3; ++i) right[i] = n.right[i], up[i] = n.up[i], back[i] = n.back[i];
  tan_half_v_own = n.tan_half_v;
  zoom = n.zoom;
  return true;
}

void NoteListenerView(const float eye[3], const float right[3], const float forward[3]) {
  const float lr = std::sqrt(right[0] * right[0] + right[1] * right[1] + right[2] * right[2]);
  const float lf = std::sqrt(forward[0] * forward[0] + forward[1] * forward[1] + forward[2] * forward[2]);
  if (!(lr > 1e-6f) || !(lf > 1e-6f) || !std::isfinite(eye[0] + eye[1] + eye[2])) return;
  std::lock_guard hold(g_mutex);
  ListenerNote& n = g_listener;
  for (int i = 0; i < 3; ++i) n.eye[i] = eye[i], n.right[i] = right[i] / lr, n.forward[i] = forward[i] / lf;
  n.at = now();
  n.known = true;
}

bool ListenerView(float eye[3], float right[3], float forward[3], double* age) {
  std::lock_guard hold(g_mutex);
  const ListenerNote& n = g_listener;
  if (!n.known) return false;
  for (int i = 0; i < 3; ++i) eye[i] = n.eye[i], right[i] = n.right[i], forward[i] = n.forward[i];
  if (age) *age = seconds_since(n.at);
  return true;
}

void NoteEyeCovered(bool covered) {
  std::lock_guard hold(g_mutex);
  g_eye_covered = covered;
  g_eye_covered_known = true;
  g_eye_covered_at = now();
}

bool EyeCovered(double* age) {
  std::lock_guard hold(g_mutex);
  if (age) *age = g_eye_covered_known ? seconds_since(g_eye_covered_at) : 1e9;
  return g_eye_covered_known && g_eye_covered;
}

void NoteRainHere(float rain, float wet) {
  std::lock_guard hold(g_mutex);
  g_rain_here.a = finite_clamp(rain, 0.0f, 1.0f, 0.0f);
  g_rain_here.b = finite_clamp(wet, 0.0f, 1.0f, 0.0f);
  g_rain_here.told.mark();
}
float RainHere(double* age, float* wet) {
  std::lock_guard hold(g_mutex);
  const Here& h = g_rain_here;
  if (age) *age = h.told.age();
  if (wet) *wet = h.told.known ? h.b : 0.0f;
  return h.told.known ? h.a : 0.0f;
}
void NoteWindHere(float share, float stirred) {
  std::lock_guard hold(g_mutex);
  g_wind_here.a = finite_clamp(share, 0.0f, 4.0f, 1.0f);
  g_wind_here.b = finite_clamp(stirred, 0.0f, 1.0f, 0.0f);
  g_wind_here.told.mark();
}
float WindHere(double* age, float* stirred) {
  std::lock_guard hold(g_mutex);
  const Here& h = g_wind_here;
  if (age) *age = h.told.age();
  if (stirred) *stirred = h.told.known ? h.b : 0.0f;
  return h.told.known ? h.a : 1.0f;
}

void NoteGameMenu() {
  std::lock_guard hold(g_mutex);
  g_game_menu_known = true;
  g_game_menu_at = now();
}

bool GameMenuRecently() {
  std::lock_guard hold(g_mutex);
  return g_game_menu_known && now() - g_game_menu_at < std::chrono::milliseconds(1500);
}

void SetVsync(bool on) { g_vsync.store(on, std::memory_order_relaxed); }

void GpuBenchmarkStart() {
  if (Renders()) g_benchmark_requested.store(true, std::memory_order_relaxed);
}
bool GpuBenchmarkResult(double* ms) {
  const BenchmarkProvider fn = g_benchmark.load(std::memory_order_acquire);
  return Renders() && fn && fn(ms);
}

bool NisSupport(bool* runs, std::string* gpu) {
  if (!Renders()) return false;
  const int support = g_nis.load(std::memory_order_acquire);
  if (support < 0) return false;
  if (runs) *runs = support == 1;
  if (gpu) {
    std::lock_guard hold(g_mutex);
    *gpu = g_gpu_name;
  }
  return true;
}

bool TemporalSupport(bool* fsr4, bool* fsr3, bool* xess, bool* dlss) {
  if (!Renders()) return false;
  const int support = g_temporal.load(std::memory_order_acquire);
  if (support < 0) return false;
  *fsr4 = (support & 1) != 0, *fsr3 = (support & 2) != 0, *xess = (support & 4) != 0, *dlss = (support & 8) != 0;
  return true;
}

void GroundProbe(float x, float z, uint32_t id) {
  std::lock_guard hold(g_mutex);
  g_probe.x = x, g_probe.z = z, g_probe.id = id;
  g_probe.asked = true, g_probe.answered = false;
}

bool GroundProbeResult(uint32_t* id, float* ground) {
  std::lock_guard hold(g_mutex);
  if (!g_probe.answered) return false;
  *id = g_probe.answer_id;
  *ground = g_probe.answer;
  g_probe.answered = false;  // given once; the slot is then free for the camera
  return true;
}

bool CameraGround(float x, float z, float* ground) {
  std::lock_guard hold(g_mutex);
  // Not while GroundProbe's answer waits to be read: whoever asked would never see its number again.
  if (!g_probe.asked && !g_probe.answered) {
    g_probe.x = x, g_probe.z = z, g_probe.id = kCameraProbeBase + (g_camera_ground.next++ & 0x3FFFFF);
    g_probe.asked = true;
  }
  const CameraGroundNote& c = g_camera_ground;
  if (!c.valid || std::hypot(c.x - x, c.z - z) > 40.0f) return false;
  *ground = c.ground;
  return true;
}

bool ShadowSourceDirection(const float game_ray[3], float out_ray[3]) {
  SunSource s;
  {
    std::lock_guard hold(g_mutex);
    s = g_sun_source;
  }
  if (!s.valid) return false;
  const double kPi = 3.14159265358979;
  // The game's ray points from the sun to the ground: its sun is the other way.
  const double from[3] = {-game_ray[0], -game_ray[1], -game_ray[2]};
  const double len = std::sqrt(from[0] * from[0] + from[1] * from[1] + from[2] * from[2]);
  if (!(len > 1e-6)) return false;
  const double shadow_elevation = std::asin(std::clamp(from[1] / len, -1.0, 1.0));
  const double shadow_azimuth = std::atan2(from[0], from[2]);
  // D181: the game's lead of its shadows over its light is kept, between 40 and 75 degrees up, steeper in rain, turned
  // round to the sky's sun.
  double elevation =
      std::clamp(shadow_elevation + (s.sun_elevation - s.light_elevation), 40.0 * kPi / 180.0, 75.0 * kPi / 180.0);
  elevation += (80.0 * kPi / 180.0 - elevation) * std::clamp(s.steep, 0.0, 1.0);
  const double azimuth = shadow_azimuth + std::remainder(s.sun_azimuth - s.light_azimuth, 2.0 * kPi);
  const double ce = std::cos(elevation);
  out_ray[0] = float(-ce * std::sin(azimuth));
  out_ray[1] = float(-std::sin(elevation));
  out_ray[2] = float(-ce * std::cos(azimuth));
  std::lock_guard hold(g_mutex);
  g_sun_fed_known = true;
  g_sun_fed_until = now() + std::chrono::milliseconds(500);
  return true;
}

void NightLamps(const NightLamp* lamps, uint32_t count) {
  std::lock_guard hold(g_mutex);
  if (lamps && count) {
    g_night_lamps.assign(lamps, lamps + count);
  } else {
    g_night_lamps.clear();
  }
  bump(g_versions.night_lamps);
}

void SetWorldState(const WorldState& state) {
  std::lock_guard hold(g_mutex);
  g_world = state;
  g_world_set = true;
  g_world_at = now();
}

void SetStormPattern(const StormPattern& pattern) {
  if (!pattern.frames || !pattern.width || !pattern.height || !pattern.count || pattern.count > 256) return;
  const size_t bytes = size_t(pattern.width) * pattern.height * pattern.count;
  std::lock_guard hold(g_mutex);
  g_storm.bytes.assign(pattern.frames, pattern.frames + bytes);
  g_storm.pattern = pattern;
  g_storm.pattern.frames = nullptr;
  ++g_storm.version;
  bump(g_versions.storm_pattern);
}

uint32_t LightningStrikes(double from, double to, float weather, LightningStrike* out, uint32_t max) {
  const LightningProvider fn = g_lightning_provider.load(std::memory_order_acquire);
  return fn ? fn(from, to, weather, out, max) : 0;
}

float ThunderDriver(float weather) {
  const ThunderProvider fn = g_thunder_provider.load(std::memory_order_acquire);
  return fn ? fn(weather) : 0.0f;
}

WorldState CurrentWorldState() {
  if (const WorldProvider fn = g_world_provider.load(std::memory_order_acquire)) return fn();
  std::lock_guard hold(g_mutex);
  return g_world;
}

void SnapWorld(double seconds) {
  std::lock_guard hold(g_mutex);
  g_snap_until = now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(std::max(seconds, 0.0)));
  ++g_snaps;
}

void ClearGroundWeather(const char*) { g_ground_clears.fetch_add(1, std::memory_order_relaxed); }

void SetDisco(const Disco& disco) {
  std::lock_guard hold(g_mutex);
  g_disco = disco;
}

void SetChristmas(bool on) {
  if (g_christmas.exchange(on) != on && !on) ClearGroundWeather("the Christmas event is off");
}
bool ChristmasOn() { return g_christmas.load(std::memory_order_relaxed); }
double ChristmasBombersSeconds() {
  std::lock_guard hold(g_mutex);
  return g_bombers.known ? g_bombers.age() : 1e9;
}

void SetEventSnow(float fall, float cover) {
  std::lock_guard hold(g_mutex);
  g_event_fall = finite_clamp(fall, 0.0f, 1.0f, 0.0f);
  g_event_cover = finite_clamp(cover, 0.0f, 0.75f, 0.0f);
  g_event_snow.mark();
}

void SetFrozenIce(const uint8_t* field, uint32_t width, uint32_t height, float x0, float z0, float cell, float top) {
  std::lock_guard hold(g_mutex);
  const bool given = field && width > 1 && height > 1 && cell > 0.0f && std::isfinite(top);
  if (given) {
    g_ice.bytes.assign(field, field + size_t(width) * height * 2);
  } else {
    g_ice.bytes.clear();
  }
  g_ice.width = given ? width : 0, g_ice.height = given ? height : 0;
  g_ice.x0 = x0, g_ice.z0 = z0, g_ice.cell = cell, g_ice.top = top;
  ++g_ice.version;
  g_ice_set.store(given, std::memory_order_relaxed);
  bump(g_versions.frozen_ice);
}

static GroundDecalSet copy_of(const GroundDecal& decal) {
  GroundDecalSet out;
  out.vertices.assign(decal.vertices, decal.vertices + size_t(decal.vertex_count) * 5);
  out.rgba.assign(decal.rgba, decal.rgba + size_t(decal.width) * decal.height * 4);
  out.width = decal.width, out.height = decal.height;
  std::memcpy(out.right, decal.right, sizeof(out.right));
  std::memcpy(out.up, decal.up, sizeof(out.up));
  out.fade_from = decal.fade_from, out.fade_to = decal.fade_to;
  return out;
}
static bool is_a_drawing(const GroundDecal& decal) {
  return decal.vertices && decal.vertex_count >= 3 && decal.rgba && decal.width && decal.height;
}

void SetGroundDecal(const GroundDecal* decal) {
  std::lock_guard hold(g_mutex);
  const bool given = decal && is_a_drawing(*decal);
  const uint32_t version = g_decal.version + 1;
  g_decal = given ? copy_of(*decal) : GroundDecalSet{};
  g_decal.version = version;
  g_more_decals.clear();
  g_decal_set.store(given, std::memory_order_relaxed);
  bump(g_versions.ground_decal);
}

void AddGroundDecal(const GroundDecal& decal) {
  if (!is_a_drawing(decal)) return;
  std::lock_guard hold(g_mutex);
  g_more_decals.push_back(copy_of(decal));
  g_more_decals.back().version = ++g_decal.version;
  g_decal_set.store(true, std::memory_order_relaxed);
  bump(g_versions.ground_decal);
}

void SetBoss(const BossScene& scene) {
  std::lock_guard hold(g_mutex);
  g_boss = scene;
  g_boss_told.mark();
}
void SetBossRound(bool on) {
  std::lock_guard hold(g_mutex);
  g_boss_round.known = false;
  if (on) g_boss_round.mark();
}
void SetPresentRound(bool on) {
  std::lock_guard hold(g_mutex);
  g_present_round.known = false;
  if (on) g_present_round.mark();
}
void BossQuake(float strength, float seconds) {
  std::lock_guard hold(g_mutex);
  // The running shake fades to nothing over its length: a weaker one leaves it alone.
  const double left = g_quake.known ? g_quake_length - g_quake.age() : 0.0;
  const float running =
      left > 0.0 ? g_quake_strength * float(std::min(1.0, left / std::max(g_quake_length, 0.01))) : 0.0f;
  if (strength < running) return;
  g_quake.mark();
  g_quake_length = std::max(0.1, double(seconds));
  g_quake_strength = std::clamp(strength, 0.0f, 1.0f);
}

void NightModels(const NightModelLamps* models, uint32_t count) {
  std::lock_guard hold(g_mutex);
  if (models && count) {
    g_night_models.models.assign(models, models + count);
  } else {
    g_night_models.models.clear();
  }
  ++g_night_models.version;
  bump(g_versions.night_models);
}

void NightRooms(const NightRoom* rooms, uint32_t count) {
  std::lock_guard hold(g_mutex);
  if (rooms && count) {
    g_night_rooms.rooms.assign(rooms, rooms + count);
  } else {
    g_night_rooms.rooms.clear();
  }
  ++g_night_rooms.version;
  bump(g_versions.night_rooms);
}

void NightVehicleSeated(bool seated) { g_night_vehicle_seated.store(seated, std::memory_order_relaxed); }

void SetMapArea(float x, float z, float reach) {
  std::lock_guard hold(g_mutex);
  g_map.x = x, g_map.z = z;
  if (reach > 0.0f) g_map.reach = reach;
  g_map.known = true;
}

void SetPlayerGroups(const float* xz, uint32_t count) {
  std::lock_guard hold(g_mutex);
  const uint32_t n = std::min<uint32_t>(xz ? count : 0, 8);
  g_player_groups.assign(xz, xz + 2 * n);
}

void SetFogMovers(const FogMover* movers, uint32_t count) {
  std::lock_guard hold(g_mutex);
  g_fog_movers.clear();
  for (uint32_t i = 0; movers && i < count && i < kMaxFogMovers; ++i) {
    FogPusher p;
    std::memcpy(p.position, movers[i].position, sizeof(p.position));
    std::memcpy(p.velocity, movers[i].velocity, sizeof(p.velocity));
    p.radius = movers[i].radius;
    if (movers[i].half[0] > 0.0f && movers[i].half[1] > 0.0f) {
      std::memcpy(p.axis, movers[i].axis, sizeof(p.axis));
      std::memcpy(p.half, movers[i].half, sizeof(p.half));
    }
    g_fog_movers.push_back(p);
  }
  g_fog_movers_known = true;
  g_fog_movers_at = now();
}

namespace {
std::atomic<BlastListener> g_blast_listener{nullptr};
}
void set_blast_listener(BlastListener listener) { g_blast_listener.store(listener); }

void FogBlast(const float position[3], float radius, float strength) {
  if (BlastListener const told = g_blast_listener.load()) told(position, radius);
  FogPusher p;
  p.kind = 1, p.radius = radius, p.strength = strength;
  std::memcpy(p.position, position, sizeof(p.position));
  std::lock_guard hold(g_mutex);
  if (g_fog_once.size() < kMaxFogOnce) g_fog_once.push_back(p);
}

void FogShot(const float from[3], const float to[3], float strength) {
  FogPusher p;
  p.kind = 2, p.radius = 0.8f, p.strength = strength;
  std::memcpy(p.position, from, sizeof(p.position));
  std::memcpy(p.velocity, to, sizeof(p.velocity));
  std::lock_guard hold(g_mutex);
  if (g_fog_once.size() < kMaxFogOnce) g_fog_once.push_back(p);
}

void SetEyeOnFoot(bool on_foot) { g_eye_on_foot.store(on_foot, std::memory_order_relaxed); }

void SetEyeInWorld(bool in_world) { g_eye_in_world.store(in_world, std::memory_order_relaxed); }

void BeginView(const float* scene_view_projection) {
  if (!Renders()) return;
  ViewEvent e;
  e.begin = true;
  e.has_matrix = scene_view_projection != nullptr;
  if (scene_view_projection) std::memcpy(e.matrix, scene_view_projection, sizeof(e.matrix));
  std::lock_guard hold(g_mutex);
  g_view_events.push_back(e);
}

void EndViewGeometry() {
  if (!Renders()) return;
  std::lock_guard hold(g_mutex);
  g_view_events.push_back(ViewEvent{});
}

void SetAttachedCameraMove(const float* position, const float* move, const float* placed) {
  std::lock_guard hold(g_mutex);
  const uint32_t slot = g_attached_next++ % uint32_t(g_attached.size());
  CameraMove& m = g_attached[slot];
  std::memcpy(m.position, position, sizeof(m.position));
  std::memcpy(m.placed, placed, sizeof(m.placed));
  for (int i = 0; i < 16; ++i) m.move[i] = move[i];
  g_attached_at[slot] = now();
  g_attached_written[slot] = true;
  bump(g_view_moves);
}

void SetWeaponLayerMove(const float* move, float fov_degrees) {
  std::lock_guard hold(g_mutex);
  bump(g_view_moves);
  if (!move) {
    g_weapon_move_on = false;
    return;
  }
  for (int i = 0; i < 16; ++i) g_weapon_move[i] = move[i];
  g_weapon_move_py = 1.0f / std::tan(std::clamp(fov_degrees, 1.0f, 170.0f) * 0.5f * 3.14159265f / 180.0f);
  g_weapon_move_until = now() + kQuarter;
  g_weapon_move_on = true;
}

void HideCrosshair() {
  std::lock_guard hold(g_mutex);
  g_crosshair_known = true;
  g_crosshair_until = now() + kQuarter;
}

void SetAdsBlend(float blend) {
  std::lock_guard hold(g_mutex);
  g_ads_blend = std::clamp(blend, 0.0f, 1.0f);
  g_ads_until = now() + kQuarter;
}

void SetWeaponSkin(int skin) {
  std::lock_guard hold(g_mutex);
  g_skin = skin;
  g_skin_at = now();
}

void SetWeaponSkinMagazine(int where) { g_skin_magazine.store(where, std::memory_order_relaxed); }

void NoteHeldWeapon(const char*) {}

void WeaponSkinShot() {
  std::lock_guard hold(g_mutex);
  ++g_skin_shots.count;
  g_skin_shot_at = now();
}

void SetObjectMotionBlurPaused() {
  std::lock_guard hold(g_mutex);
  g_blur_paused_known = true;
  g_blur_paused_until = now() + kQuarter;
}

void SetColourFilter(const float matrix[9]) {
  std::lock_guard hold(g_mutex);
  g_colour_on = false;
  for (int i = 0; i < 9; ++i) {
    const float plain = i % 4 == 0 ? 1.0f : 0.0f;
    g_colour[i] = matrix ? finite_clamp(matrix[i], -4.0f, 4.0f, plain) : plain;
    if (std::abs(g_colour[i] - plain) > 1e-4f) g_colour_on = true;
  }
}
int FlashLevel() { return g_flash_level.load(std::memory_order_relaxed); }

void SetGroundRings(const GroundRing* rings, uint32_t count) {
  std::lock_guard hold(g_mutex);
  g_ring_count = 0;
  for (uint32_t i = 0; rings && i < count && g_ring_count < kMaxGroundRings; ++i) {
    const GroundRing& r = rings[i];
    const bool placed = std::isfinite(r.centre[0]) && std::isfinite(r.centre[1]) && std::isfinite(r.centre[2]);
    if (placed && std::isfinite(r.radius) && r.radius > 0.0f && std::isfinite(r.turn)) g_rings[g_ring_count++] = r;
  }
  g_rings_told.mark();
}
bool GroundRingsDrawn() {
  std::lock_guard hold(g_mutex);
  return g_rings_drawn.age() < 0.25;
}

float CloudBuffet() { return g_cloud_buffet.load(std::memory_order_relaxed); }

void SetMainCameraEye(const float* eye) {
  if (!eye || !std::isfinite(eye[0]) || !std::isfinite(eye[1]) || !std::isfinite(eye[2])) return;
  std::lock_guard hold(g_mutex);
  std::memcpy(g_main_eye, eye, sizeof(g_main_eye));
  g_main_eye_told.mark();
}

void SetHeldFlagMatrices(const float* pole, const float* flag) {
  std::lock_guard hold(g_mutex);
  g_held.pole = pole != nullptr, g_held.flag = flag != nullptr;
  if (pole) std::memcpy(g_held.pole_matrix, pole, sizeof(g_held.pole_matrix));
  if (flag) std::memcpy(g_held.flag_matrix, flag, sizeof(g_held.flag_matrix));
  g_held_told.mark();
}

const char* FrameSliceName(int slice) {
  static constexpr const char* kNames[kSliceCount] = {
      "draws", "clears", "resolves", "tiling", "occlusion queries", "presents", "frame end", "view begins",
      "view geometry ends (DLAA, the view's effects)", "2D boxes",
      "frame end: the device check", "frame end: the SDK's frame", "frame end: unused targets freed",
      "frame end: occlusion results", "frame end: the frame's counts", "frame end: the 600-frame log lines",
      "frame end: the draw path's frame end"};
  return slice >= 0 && slice < kSliceCount ? kNames[slice] : "?";
}

void SetFrameDiagnostics(FrameDiagnosticsFn fn) { g_frame_fn.store(fn, std::memory_order_release); }

DiagnosticsTotals GetDiagnosticsTotals() {
  const DiagnosticsTotalsProvider fn = g_totals_provider.load(std::memory_order_acquire);
  return fn ? fn() : DiagnosticsTotals{};
}

bool QueryVideoMemory(VideoMemory* out) {
  const VideoMemoryProvider fn = g_video_memory_provider.load(std::memory_order_acquire);
  return Renders() && !DeviceLost() && fn && fn(out);
}

uint32_t GpuSectionsOfFrame(uint64_t frame, GpuSection* out, uint32_t max) {
  std::lock_guard hold(g_gpu_mutex);
  const GpuFrame& f = g_gpu_frames[frame % kGpuFrames];
  if (f.frame != frame) return 0;
  uint32_t n = 0;
  for (int i = 0; i < kMaxSections; ++i) {
    if (!(f.ms[i] > 0) || !g_gpu_names[i]) continue;
    const GpuSection s{g_gpu_names[i], f.ms[i]};
    if (n < max) {
      out[n++] = s;
      continue;
    }
    // Full: the smallest held gives way to a larger one. With max 0 nothing is held, so nothing is read.
    uint32_t small = 0;
    for (uint32_t k = 1; k < n; ++k)
      if (out[k].ms < out[small].ms) small = k;
    if (n && s.ms > out[small].ms) out[small] = s;
  }
  std::sort(out, out + n, [](const GpuSection& a, const GpuSection& b) { return a.ms > b.ms; });
  return n;
}

uint32_t GpuSectionTotals(GpuSectionTotal* out, uint32_t max) {
  std::lock_guard hold(g_gpu_mutex);
  uint32_t n = 0;
  for (int i = 0; i < kMaxSections && n < max; ++i)
    if (g_gpu_names[i] && g_gpu_totals[i].frames) out[n++] = {g_gpu_names[i], g_gpu_totals[i].ms, g_gpu_totals[i].frames};
  return n;
}

bool RecentFrameCosts(float* gpu_ms, float* renderer_ms) {
  std::lock_guard hold(g_cost_mutex);
  float gpu = 0.0f, renderer = 0.0f;
  if (!g_gpu_cost.get(&gpu) || !g_renderer_cost.get(&renderer)) return false;
  *gpu_ms = gpu, *renderer_ms = renderer;
  return true;
}

uint32_t FramesAheadOfRenderer(bool to_the_gpu) {
  return g_frames_captured.load(std::memory_order_relaxed) -
         (to_the_gpu ? g_frames_shown : g_frames_presented).load(std::memory_order_acquire);
}

double ThreadCpuMs() {
#if defined(_WIN32)
  FILETIME created, exited, kernel, user;
  if (!GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user)) return -1;
  auto ms = [](const FILETIME& f) { return double(uint64_t(f.dwHighDateTime) << 32 | f.dwLowDateTime) / 1e4; };
  return ms(kernel) + ms(user);
#else
  timespec ts{};
  if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0) return -1;
  return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
#endif
}

// ---- Feature side ----

void set_renders(bool on) { g_renders.store(on, std::memory_order_relaxed); }
void set_aspect_factor(double factor) { g_aspect_factor.store(factor, std::memory_order_relaxed); }
void set_nis_support(bool runs, const std::string& gpu) {
  {
    std::lock_guard hold(g_mutex);
    g_gpu_name = gpu;
  }
  g_nis.store(runs ? 1 : 0, std::memory_order_release);
}
void set_temporal_support(bool fsr4, bool fsr3, bool xess, bool dlss) {
  g_temporal.store((fsr4 ? 1 : 0) | (fsr3 ? 2 : 0) | (xess ? 4 : 0) | (dlss ? 8 : 0), std::memory_order_release);
}
void set_benchmark_provider(BenchmarkProvider fn) { g_benchmark.store(fn, std::memory_order_release); }
bool benchmark_requested() { return g_benchmark_requested.exchange(false, std::memory_order_relaxed); }
void set_world_provider(WorldProvider fn) { g_world_provider.store(fn, std::memory_order_release); }
void set_lightning_provider(LightningProvider fn) { g_lightning_provider.store(fn, std::memory_order_release); }

Textures textures() {
  std::lock_guard hold(g_mutex);
  return g_textures;
}

bool vsync() { return g_vsync.load(std::memory_order_relaxed); }
bool game_aspect_box() { return g_aspect_box.load(std::memory_order_relaxed); }
void clear_game_aspect_box() { g_aspect_box.store(false, std::memory_order_relaxed); }

WorldSet world_set() {
  std::lock_guard hold(g_mutex);
  WorldSet out;
  out.state = g_world;
  out.age = g_world_set ? seconds_since(g_world_at) : 1e9;
  out.snap_until = g_snaps ? -seconds_since(g_snap_until) : 0.0;
  out.snaps = g_snaps;
  return out;
}

std::vector<NightLamp> night_lamps() {
  std::lock_guard hold(g_mutex);
  return g_night_lamps;
}
NightModelSet night_models() {
  std::lock_guard hold(g_mutex);
  return g_night_models;
}
bool night_vehicle_seated() { return g_night_vehicle_seated.load(std::memory_order_relaxed); }
MapArea map_area() {
  std::lock_guard hold(g_mutex);
  return g_map;
}
std::vector<float> player_groups() {
  std::lock_guard hold(g_mutex);
  return g_player_groups;
}
bool eye_on_foot() { return g_eye_on_foot.load(std::memory_order_relaxed); }

bool ground_probe_asked(Probe* probe) {
  std::lock_guard hold(g_mutex);
  if (!g_probe.asked) return false;
  if (probe) *probe = Probe{g_probe.x, g_probe.z, g_probe.id};
  return true;
}

void answer_ground_probe(uint32_t id, float ground) {
  std::lock_guard hold(g_mutex);
  if (id != g_probe.id) return;
  g_probe.asked = false;
  if (id < kCameraProbeBase) {
    g_probe.answered = true, g_probe.answer_id = id, g_probe.answer = ground;
  } else if (std::isfinite(ground) && ground > -1000.0f && ground < 5000.0f) {
    g_camera_ground.x = g_probe.x, g_camera_ground.z = g_probe.z, g_camera_ground.ground = ground;
    g_camera_ground.valid = true;
  }
}

SetVersions set_versions() {
  const auto read = [](const std::atomic<uint32_t>& v) { return v.load(std::memory_order_acquire); };
  return {read(g_versions.night_lamps),   read(g_versions.night_models), read(g_versions.night_rooms),
          read(g_versions.storm_pattern), read(g_versions.frozen_ice),   read(g_versions.ground_decal),
          read(g_versions.textures),      read(g_versions.texture_pictures)};
}

std::vector<ViewEvent> take_view_events() {
  std::lock_guard hold(g_mutex);
  std::vector<ViewEvent> out;
  out.swap(g_view_events);
  return out;
}

std::vector<CameraMove> attached_camera_moves() {
  std::lock_guard hold(g_mutex);
  std::vector<CameraMove> out(g_attached.begin(), g_attached.end());
  for (size_t i = 0; i < out.size(); ++i) out[i].age = g_attached_written[i] ? seconds_since(g_attached_at[i]) : 1e9;
  return out;
}

uint32_t view_moves_told() { return g_view_moves.load(std::memory_order_acquire); }

WeaponMove weapon_layer_move() {
  std::lock_guard hold(g_mutex);
  WeaponMove out;
  out.on = g_weapon_move_on && now() <= g_weapon_move_until;
  if (out.on) {
    std::memcpy(out.move, g_weapon_move, sizeof(out.move));
    out.py = g_weapon_move_py;
  }
  return out;
}

bool crosshair_hidden() {
  std::lock_guard hold(g_mutex);
  return g_crosshair_known && now() <= g_crosshair_until;
}

float ads_blend() {
  std::lock_guard hold(g_mutex);
  return now() > g_ads_until ? 0.0f : g_ads_blend;
}

int weapon_skin() {
  std::lock_guard hold(g_mutex);
  if (!g_skin) return 0;
  return now() - g_skin_at <= kQuarter ? g_skin : 0;
}

bool object_motion_blur_paused() {
  std::lock_guard hold(g_mutex);
  return g_blur_paused_known && now() <= g_blur_paused_until;
}

InitializeArgs initialize_args() {
  std::lock_guard hold(g_mutex);
  return g_initialize;
}
void set_start_provider(StartProvider fn) { g_start_provider.store(fn, std::memory_order_release); }

void set_pre_game_presenter(const PreGamePresenter& presenter) {
  std::lock_guard hold(g_mutex);
  g_pre_game = presenter;
}

void set_device_lost() { g_device_lost.store(true, std::memory_order_relaxed); }
void set_card_stands_provider(bool (*fn)()) { g_card_stands_provider.store(fn, std::memory_order_release); }

TexturePictureVariants texture_picture_variants() {
  std::lock_guard hold(g_mutex);
  return g_picture_variants;
}
void set_texture_patch_variant(uint32_t variant) { t_patch_variant = variant; }
const char* repatch_reason() { return g_repatch_reason.load(std::memory_order_acquire); }

void set_sun_source(const SunSource& source) {
  std::lock_guard hold(g_mutex);
  g_sun_source = source;
}
bool sun_source_fed() {
  std::lock_guard hold(g_mutex);
  return g_sun_fed_known && now() < g_sun_fed_until;
}

NightRoomSet night_rooms() {
  std::lock_guard hold(g_mutex);
  return g_night_rooms;
}

StormPatternSet storm_pattern() {
  std::lock_guard hold(g_mutex);
  return g_storm;
}

std::vector<FogPusher> fog_movers(double* age) {
  std::lock_guard hold(g_mutex);
  if (age) *age = g_fog_movers_known ? seconds_since(g_fog_movers_at) : 1e9;
  if (!g_fog_movers_known || now() - g_fog_movers_at >= std::chrono::milliseconds(500)) return {};
  return g_fog_movers;
}
std::vector<FogPusher> take_fog_once() {
  std::lock_guard hold(g_mutex);
  std::vector<FogPusher> out;
  out.swap(g_fog_once);
  return out;
}
bool eye_in_world() { return g_eye_in_world.load(std::memory_order_relaxed); }
int weapon_skin_magazine() { return g_skin_magazine.load(std::memory_order_relaxed); }
WeaponSkinShots weapon_skin_shots() {
  std::lock_guard hold(g_mutex);
  WeaponSkinShots out = g_skin_shots;
  out.age = out.count ? seconds_since(g_skin_shot_at) : 1e9;
  return out;
}

FrameDiagnosticsFn frame_diagnostics_fn() { return g_frame_fn.load(std::memory_order_acquire); }
void set_diagnostics_totals_provider(DiagnosticsTotalsProvider fn) {
  g_totals_provider.store(fn, std::memory_order_release);
}
void set_video_memory_provider(VideoMemoryProvider fn) { g_video_memory_provider.store(fn, std::memory_order_release); }
void note_gpu_section(uint64_t frame, int id, const char* name, double ms) {
  if (id < 0 || id >= kMaxSections) return;
  std::lock_guard hold(g_gpu_mutex);
  GpuFrame& f = g_gpu_frames[frame % kGpuFrames];
  if (f.frame != frame) f = GpuFrame{}, f.frame = frame;
  f.ms[id] += float(ms);
  g_gpu_names[id] = name;
  GpuTotal& total = g_gpu_totals[id];
  total.ms += ms;
  if (total.last != frame + 1) total.last = frame + 1, ++total.frames;
}

void set_storage_progress(uint32_t queued, uint32_t done, uint32_t loading, uint32_t finished, uint32_t told) {
  g_stored_queued.store(queued, std::memory_order_relaxed);
  g_stored_done.store(done, std::memory_order_relaxed);
  g_stored_loading.store(loading, std::memory_order_relaxed);
  std::lock_guard hold(g_next_map_mutex);
  g_stored_finished.store(told == g_next_map_told ? finished : 0, std::memory_order_release);
}
void set_driver_changed(bool changed) { g_driver_changed.store(changed, std::memory_order_release); }
void note_failed_pipeline() { g_failed_pipelines.fetch_add(1, std::memory_order_relaxed); }
void note_gpu_frame(double ms) {
  std::lock_guard hold(g_cost_mutex);
  g_gpu_cost.add(ms);
}
void note_renderer_frame(double ms) {
  std::lock_guard hold(g_cost_mutex);
  g_renderer_cost.add(ms);
}
void note_frame_captured() { g_frames_captured.fetch_add(1, std::memory_order_relaxed); }
void note_frame_presented() { g_frames_presented.fetch_add(1, std::memory_order_release); }
void note_frame_shown() { g_frames_shown.fetch_add(1, std::memory_order_release); }

void set_thunder_provider(ThunderProvider fn) { g_thunder_provider.store(fn, std::memory_order_release); }
void set_cloud_buffet(float amount) { g_cloud_buffet.store(amount, std::memory_order_relaxed); }
uint32_t ground_clears() { return g_ground_clears.load(std::memory_order_relaxed); }
void set_flash_level(int level) { g_flash_level.store(level, std::memory_order_relaxed); }
void set_hud_lift(float lift) { g_hud_lift.store(lift, std::memory_order_relaxed); }
float HudLift() { return g_hud_lift.load(std::memory_order_relaxed); }
void set_hud_fit(bool ends, float scale) { g_hud_fit.store(ends ? -scale : scale, std::memory_order_relaxed); }
HudFit HudFitNow() {
  const float fit = g_hud_fit.load(std::memory_order_relaxed);
  return {fit < 0, std::fabs(fit)};
}
bool main_camera_eye(double eye[3]) {
  std::lock_guard hold(g_mutex);
  if (!g_main_eye_told.within(kQuarter)) return false;
  for (int i = 0; i < 3; ++i) eye[i] = g_main_eye[i];
  return true;
}

bool colour_filter(float matrix[9]) {
  std::lock_guard hold(g_mutex);
  std::memcpy(matrix, g_colour, sizeof(g_colour));
  return g_colour_on;
}
std::vector<GroundRing> ground_rings() {
  std::lock_guard hold(g_mutex);
  if (!g_rings_told.within(kHalf)) return {};
  return {g_rings.begin(), g_rings.begin() + g_ring_count};
}
void note_ground_rings_drawn() {
  std::lock_guard hold(g_mutex);
  g_rings_drawn.mark();
}
HeldFlag held_flag() {
  std::lock_guard hold(g_mutex);
  return g_held_told.within(kQuarter) ? g_held : HeldFlag{};
}

Disco disco() {
  std::lock_guard hold(g_mutex);
  Disco d = g_disco;
  for (float* v : {&d.amount, &d.color[0], &d.color[1], &d.color[2], &d.color2[0], &d.color2[1], &d.color2[2], &d.pulse,
                   &d.bass, &d.high, &d.bolt, &d.theme_amount, &d.show_amount, &d.song_time})
    if (!std::isfinite(*v)) *v = 0.0f;
  return d;
}
void note_bombers_drawn() {
  std::lock_guard hold(g_mutex);
  g_bombers.mark();
}
bool event_snow(float* fall, float* cover) {
  std::lock_guard hold(g_mutex);
  if (!g_event_snow.within(kSecond)) return false;
  *fall = g_event_fall, *cover = g_event_cover;
  return true;
}
FrozenIce frozen_ice() {
  std::lock_guard hold(g_mutex);
  return g_ice;
}
bool frozen_ice_set() { return g_ice_set.load(std::memory_order_relaxed); }
GroundDecalSet ground_decal() {
  std::lock_guard hold(g_mutex);
  return g_decal;
}
std::vector<GroundDecalSet> more_ground_decals() {
  std::lock_guard hold(g_mutex);
  return g_more_decals;
}
bool ground_decal_set() { return g_decal_set.load(std::memory_order_relaxed); }

namespace {
std::shared_ptr<const Sign> g_sign;  // under g_mutex
std::atomic<uint32_t> g_sign_version{0};
}  // namespace

void set_sign(std::shared_ptr<const Sign> sign) {
  std::lock_guard hold(g_mutex);
  if (!sign && !g_sign) return;
  g_sign = std::move(sign);
  g_sign_version.fetch_add(1, std::memory_order_release);
}
std::shared_ptr<const Sign> sign(uint32_t* version) {
  std::lock_guard hold(g_mutex);
  *version = g_sign_version.load(std::memory_order_relaxed);
  return g_sign;
}
uint32_t sign_version() { return g_sign_version.load(std::memory_order_acquire); }
bool boss_scene(BossScene* out) {
  std::lock_guard hold(g_mutex);
  if (!g_boss.on || !g_boss_told.within(kSecond)) return false;
  *out = g_boss;
  return true;
}
float boss_storm() {
  std::lock_guard hold(g_mutex);
  if (!g_boss.on || !g_boss.tree || !g_boss_told.within(kSecond)) return 0.0f;
  return finite_clamp(g_boss.storm, 0.0f, 1.0f, 0.0f);
}
bool boss_round() {
  std::lock_guard hold(g_mutex);
  return g_boss_round.age() < 1.0;
}
bool present_round() {
  std::lock_guard hold(g_mutex);
  return g_present_round.age() < 1.0;
}
bool boss_quake(float* strength, double* since, double* length) {
  std::lock_guard hold(g_mutex);
  if (!g_quake.known || g_quake.age() >= g_quake_length || !(g_quake_strength > 0.0f)) return false;
  if (strength) *strength = g_quake_strength;
  if (since) *since = g_quake.age();
  if (length) *length = g_quake_length;
  return true;
}

void reset_for_test() {
  {
    std::lock_guard hold(g_gpu_mutex);
    g_gpu_frames.fill(GpuFrame{});
    for (const char*& name : g_gpu_names) name = nullptr;
    g_gpu_totals.fill(GpuTotal{});
  }
  {
    std::lock_guard hold(g_cost_mutex);
    g_gpu_cost = g_renderer_cost = RecentMedian{};
  }
  std::lock_guard hold(g_mutex);
  g_initialize = InitializeArgs{};
  g_start_provider = nullptr;
  g_pre_game = PreGamePresenter{};
  g_device_lost = false;
  g_picture_variants = TexturePictureVariants{};
  t_patch_variant = 0;
  g_repatch_reason = nullptr;
  g_sun_source = SunSource{};
  g_sun_fed_known = false;
  g_night_rooms = NightRoomSet{};
  g_storm = StormPatternSet{};
  g_fog_movers.clear();
  g_fog_movers_known = false;
  g_fog_once.clear();
  g_eye_in_world = true;
  g_skin_magazine = 0;
  g_skin_shots = WeaponSkinShots{};
  g_frame_fn = nullptr;
  g_totals_provider = nullptr;
  g_video_memory_provider = nullptr;
  g_card_stands_provider = nullptr;
  g_test_offset.store(0);
  g_renders = false;
  g_aspect_factor = 1.0;
  g_nis = -1;
  g_gpu_name.clear();
  g_temporal = -1;
  g_benchmark = nullptr;
  g_benchmark_requested = false;
  g_world_provider = nullptr;
  g_lightning_provider = nullptr;
  g_textures = Textures{};
  for (auto& cell : g_markers) cell.clear();
  g_scope = ScopeNote{};
  g_listener = ListenerNote{};
  g_eye_covered = g_eye_covered_known = false;
  g_game_menu_known = false;
  g_vsync = true;
  g_aspect_box = false;
  g_probe = ProbeSlot{};
  g_camera_ground = CameraGroundNote{};
  {
    std::lock_guard hold(g_next_map_mutex);
    g_next_map.clear(), g_next_map_told = 0;
  }
  set_storage_progress(0, 0, 0, 1);
  g_driver_changed = false;
  g_failed_pipelines = 0;
  g_rain_here = g_wind_here = Here{};
  g_thunder_provider = nullptr;
  g_cloud_buffet = 0.0f;
  g_ground_clears = 0;
  g_flash_level = 0;
  g_hud_lift = g_hud_fit = 1.0f;
  for (int i = 0; i < 9; ++i) g_colour[i] = i % 4 == 0 ? 1.0f : 0.0f;
  g_colour_on = false;
  g_ring_count = 0;
  g_rings_told = g_rings_drawn = g_main_eye_told = g_held_told = Told{};
  g_held = HeldFlag{};
  g_disco = Disco{};
  g_christmas = false;
  g_bombers = g_event_snow = Told{};
  g_ice = FrozenIce{};
  g_ice_set = false;
  g_decal = GroundDecalSet{};
  g_more_decals.clear();
  g_decal_set = false;
  g_boss = BossScene{};
  g_boss_told = g_boss_round = g_present_round = g_quake = Told{};
  g_quake_strength = 0.0f;
  g_quake_length = 0.0;
  g_frames_captured = g_frames_presented = g_frames_shown = 0;
  g_night_lamps.clear();
  g_night_models = NightModelSet{};
  g_night_vehicle_seated = false;
  g_map = MapArea{};
  g_player_groups.clear();
  g_eye_on_foot = true;
  g_world = WorldState{};
  g_world_set = false;
  g_snaps = 0;
  g_view_events.clear();
  g_attached = {};
  g_attached_written = {};
  g_attached_next = 0;
  g_weapon_move_on = false;
  g_crosshair_known = false;
  g_ads_blend = 0.0f;
  g_ads_until = Clock::time_point{};
  g_skin = 0;
  g_blur_paused_known = false;
}

void advance_clock_for_test(double seconds) {
  g_test_offset.fetch_add(std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds)).count());
}
void hold_clock_for_test(bool on) { g_test_hold.store(on, std::memory_order_relaxed); }

}  // namespace bf::render::api
