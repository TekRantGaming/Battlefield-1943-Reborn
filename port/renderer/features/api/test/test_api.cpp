// The test of the game side API of Reborn 0.4.8.12 (task T-0244, track api).
//
// 1. Layout: every struct and enum of the API against NativeXRenderer 0.4.8.12's own header (read from
//    local/reborn-0814 at build time, never committed): the same size, every field at the same offset with the same
//    type, the same defaults. Reborn's code fills these, so they must be the same field for field.
// 2. Rules: random calls to ours and to NativeXRenderer's own functions (nxr_api.cc, taken by run.py from its src with
//    stand ins for what they touch), the answers compared. Both sides run on a held clock that the test moves, so the
//    edges of the time windows (0.2, 0.25, 0.5 and 1 s) are hit exactly.
// 3. What has no NativeXRenderer counterpart here (the providers, DeviceLost, the texture variants, the weapon skin
//    calls, ThreadCpuMs): checked against the rules written in api.h.
//
//   test_api --seed N --rounds N
#include <native_x_renderer/native_x_renderer.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

#include "../api.h"

namespace nxr = native_x_renderer;
namespace api = bf::render::api;

// nxr_api.cc: NativeXRenderer's functions (each file's in a namespace of its own where its state needs one) and the
// test's hold on their state.
namespace native_x_renderer {
namespace held {
void RecordHeldFlagMatrices(const float* pole, const float* flag);
}
namespace probe {
void GroundProbe(float x, float z, uint32_t id);
bool GroundProbeResult(uint32_t* id, float* ground);
bool CameraGround(float x, float z, float* ground);
void answer(uint32_t id, float ground);
}  // namespace probe
namespace christmas {
void SetChristmas(bool on);
bool ChristmasOn();
void SetEventSnow(float fall, float cover);
}  // namespace christmas
namespace ice {
void SetFrozenIce(const uint8_t* field, uint32_t width, uint32_t height, float x0, float z0, float cell, float top);
}
namespace decal {
void SetGroundDecal(const GroundDecal* d);
}
namespace rings {
void SetGroundRings(const GroundRing* rings, uint32_t count);
bool GroundRingsDrawn();
}  // namespace rings
namespace boss {
void SetBoss(const BossScene& scene);
void BossQuake(float strength, float seconds);
bool BossQuaking(float* strength, double* since, double* length);
void SetBossRound(bool on);
bool BossRoundNow();
void SetPresentRound(bool on);
bool PresentRoundNow();
float BossStormNow();
}  // namespace boss
namespace comfort {
void SetColourFilter(const float matrix[9]);
}
namespace show {
void SetSkyDisco(const Disco& disco);
}
bool MainCameraEyeNow(double eye[3]);
}  // namespace native_x_renderer
namespace native_x_renderer::test {
void advance(double seconds);
void reset();
void set_sun_source(bool valid, double sun_azimuth, double sun_elevation, double steep, double light_azimuth,
                    double light_elevation);
void note_gpu_section(uint64_t frame, int id, const char* name, double ms);
struct Storm {
  std::vector<uint8_t> bytes;
  StormPattern meta;
  bool fresh = false;
};
Storm storm();
struct Pusher {
  int kind;
  float position[3], velocity[3], radius, strength, axis[2], half[2];
};
std::vector<Pusher> movers();
std::vector<Pusher> once();
std::vector<NightRoom> rooms();
uint64_t rooms_version();
void note_gpu_frame(double ms);
void note_renderer_frame(double ms);
void count_frames(uint32_t captured, uint32_t presented, uint32_t shown);
bool probe_asked(float* x, float* z, uint32_t* id);
bool event_snow(float* fall, float* cover);
uint32_t christmas_clears();
struct Ice {
  std::vector<uint8_t> bytes;
  uint32_t width, height;
  float x0, z0, cell, top;
  bool set;
};
Ice frozen_ice();
struct Decal {
  std::vector<float> vertices;
  std::vector<uint8_t> rgba;
  uint32_t width, height;
  float right[2], up[2], fade[2];
  bool set;
};
Decal ground_decal();
std::vector<GroundRing> ground_rings();
void note_rings_drawn();
bool boss_scene(BossScene* out);
bool colour(float m[9]);
Disco disco();
bool held(bool have[2], float matrix[2][16]);
}  // namespace native_x_renderer::test

namespace {

// ---- 1. Layout ----

template <class A, class B>
constexpr bool same_type() {
  if constexpr (std::is_same_v<A, B>) {
    return true;
  } else {
    using a = std::remove_all_extents_t<A>;
    using b = std::remove_all_extents_t<B>;
    if constexpr (std::rank_v<A> != std::rank_v<B> || sizeof(A) != sizeof(B)) {
      return false;
    } else if constexpr (std::is_class_v<a> && std::is_class_v<b>) {
      return true;  // its own fields are checked as a struct of their own
    } else if constexpr (std::is_pointer_v<a> && std::is_pointer_v<b>) {
      using pa = std::remove_pointer_t<a>;
      using pb = std::remove_pointer_t<b>;
      return (std::is_class_v<pa> && std::is_class_v<pb>) || (std::is_function_v<pa> && std::is_function_v<pb>);
    } else {
      return false;
    }
  }
}

uint64_t g_checks = 0, g_failures = 0;

void check(bool ok, const char* what, uint64_t round) {
  ++g_checks;
  if (ok) return;
  if (++g_failures <= 30) std::printf("FAIL round %llu: %s\n", (unsigned long long)round, what);
}

// A field: the same offset and type, checked at compile time; the same default, at run time (fields of class type
// are compared as their own struct).
#define FIELD(S, f)                                                                                                    \
  static_assert(offsetof(nxr::S, f) == offsetof(api::S, f), #S "::" #f " offset");                                     \
  static_assert(same_type<decltype(nxr::S::f), decltype(api::S::f)>(), #S "::" #f " type");                            \
  if constexpr (!std::is_class_v<std::remove_all_extents_t<decltype(nxr::S::f)>>) {                                    \
    const nxr::S a{};                                                                                                  \
    const api::S b{};                                                                                                  \
    check(std::memcmp(&a.f, &b.f, sizeof(a.f)) == 0, #S "::" #f " default", 0);                                        \
  }
#define SIZE(S) static_assert(sizeof(nxr::S) == sizeof(api::S), #S " size");

void test_layout() {
  SIZE(DeviceLayout)
  FIELD(DeviceLayout, vs_constants_dirty) FIELD(DeviceLayout, ps_constants_dirty)
  FIELD(DeviceLayout, fetch_constants_dirty) FIELD(DeviceLayout, fetch_dirty_slot0_bit)
  FIELD(DeviceLayout, command_buffer_write) FIELD(DeviceLayout, fetch_constants) FIELD(DeviceLayout, vs_float_constants)
  FIELD(DeviceLayout, ps_float_constants) FIELD(DeviceLayout, bool_loop_constants) FIELD(DeviceLayout, register_groups)
  FIELD(DeviceLayout, fence_counter) FIELD(DeviceLayout, write_back_block) FIELD(DeviceLayout, flags)
  FIELD(DeviceLayout, vertex_declaration) FIELD(DeviceLayout, index_buffer) FIELD(DeviceLayout, render_targets)
  FIELD(DeviceLayout, depth_stencil) FIELD(DeviceLayout, vertex_buffers) FIELD(DeviceLayout, textures)
  FIELD(DeviceLayout, viewport) FIELD(DeviceLayout, pixel_shader) FIELD(DeviceLayout, vertex_shader)
  FIELD(DeviceLayout, predication_mask) FIELD(DeviceLayout, tile_count) FIELD(DeviceLayout, tile_rects)
  FIELD(DeviceLayout, inline_draw_end) FIELD(DeviceLayout, recording_flags) FIELD(DeviceLayout, recording_mask)
  SIZE(DeviceLayout::RegisterGroup)
  FIELD(DeviceLayout::RegisterGroup, offset) FIELD(DeviceLayout::RegisterGroup, first_register)
  FIELD(DeviceLayout::RegisterGroup, count)
  SIZE(BitField)
  FIELD(BitField, shift) FIELD(BitField, bits)
  SIZE(ObjectLayout)
  FIELD(ObjectLayout, texture_fetch) FIELD(ObjectLayout, surface_info) FIELD(ObjectLayout, surface_color_depth_info)
  FIELD(ObjectLayout, surface_size) FIELD(ObjectLayout, surface_width_minus_one)
  FIELD(ObjectLayout, surface_height_minus_one) FIELD(ObjectLayout, buffer_address) FIELD(ObjectLayout, buffer_size)
  SIZE(OverlayDraw)
  static_assert(offsetof(nxr::OverlayDraw, vertex_shader) == offsetof(api::OverlayDraw, vertex_shader));
  static_assert(offsetof(nxr::OverlayDraw, vertex_count) == offsetof(api::OverlayDraw, vertex_count));
  static_assert(offsetof(nxr::OverlayDraw, positions) == offsetof(api::OverlayDraw, positions));
  static_assert(offsetof(nxr::OverlayDraw, previous) == offsetof(api::OverlayDraw, previous));
  static_assert(offsetof(nxr::OverlayDraw, matched) == offsetof(api::OverlayDraw, matched));
  SIZE(Profile)
  FIELD(Profile, game) FIELD(Profile, xdk_version) FIELD(Profile, device) FIELD(Profile, objects)
  FIELD(Profile, output_width) FIELD(Profile, output_height) FIELD(Profile, scene_resolve_caller)
  FIELD(Profile, scene_resolve_outer_caller) FIELD(Profile, scene_resolve_once) FIELD(Profile, view_hooks)
  FIELD(Profile, upscale_resolve_caller) FIELD(Profile, ao_resolve_caller) FIELD(Profile, soft_shadow_fetch_constant)
  FIELD(Profile, ao_keep_out_vertex_shaders) FIELD(Profile, surface_mask_shaders) FIELD(Profile, snow_light_models)
  FIELD(Profile, snow_bare_models) FIELD(Profile, grass_tint_shaders)
  FIELD(Profile, cpu_read_resolves) FIELD(Profile, overlay_motion) FIELD(Profile, overlay_motion_adjust)
  FIELD(Profile, widens_cameras) FIELD(Profile, box_2d_after_composite) FIELD(Profile, texture_size_constants)
  FIELD(Profile, texture_size_constant_count) FIELD(Profile, param_gen_texel_centre)
  SIZE(Profile::CpuReadResolve)
  FIELD(Profile::CpuReadResolve, caller) FIELD(Profile::CpuReadResolve, outer_caller)
  FIELD(Profile::CpuReadResolve, width) FIELD(Profile::CpuReadResolve, height) FIELD(Profile::CpuReadResolve, format)
  SIZE(Profile::SurfaceMaskShader)
  FIELD(Profile::SurfaceMaskShader, hash) FIELD(Profile::SurfaceMaskShader, by_pixel)
  FIELD(Profile::SurfaceMaskShader, channels)
  SIZE(Profile::SnowLightModel)
  FIELD(Profile::SnowLightModel, vertex_shader) FIELD(Profile::SnowLightModel, vertex_count)
  SIZE(Profile::GrassTintShader)
  FIELD(Profile::GrassTintShader, pixel_shader) FIELD(Profile::GrassTintShader, fetch_constant)
  SIZE(Profile::TextureSizeConstant)
  FIELD(Profile::TextureSizeConstant, pixel_shader) FIELD(Profile::TextureSizeConstant, constant)
  FIELD(Profile::TextureSizeConstant, fetch_constant)
  SIZE(NightLamp)
  FIELD(NightLamp, position) FIELD(NightLamp, direction) FIELD(NightLamp, color) FIELD(NightLamp, range)
  FIELD(NightLamp, cone_inner) FIELD(NightLamp, cone_outer) FIELD(NightLamp, glow) FIELD(NightLamp, flicker)
  FIELD(NightLamp, spin) FIELD(NightLamp, intact) FIELD(NightLamp, base) FIELD(NightLamp, object)
  SIZE(WorldState)
  FIELD(WorldState, valid) FIELD(WorldState, day_night) FIELD(WorldState, hour) FIELD(WorldState, day_minutes)
  FIELD(WorldState, cloud_cover) FIELD(WorldState, cloud_rate) FIELD(WorldState, weather) FIELD(WorldState, storm)
  FIELD(WorldState, fog) FIELD(WorldState, ground_fog) FIELD(WorldState, ground_fog_height)
  FIELD(WorldState, ground_fog_sparse) FIELD(WorldState, wind) FIELD(WorldState, cloud_height)
  FIELD(WorldState, storm_type) FIELD(WorldState, cloud_seconds) FIELD(WorldState, cloud_evolve)
  FIELD(WorldState, admin_held) FIELD(WorldState, storm_none)
  SIZE(StormPattern)
  FIELD(StormPattern, frames) FIELD(StormPattern, width) FIELD(StormPattern, height) FIELD(StormPattern, count)
  FIELD(StormPattern, eye_px) FIELD(StormPattern, km_per_px) FIELD(StormPattern, minutes)
  SIZE(LightningStrike)
  FIELD(LightningStrike, at) FIELD(LightningStrike, x) FIELD(LightningStrike, z) FIELD(LightningStrike, strokes)
  FIELD(LightningStrike, strength) FIELD(LightningStrike, bolt)
  SIZE(NightModelLamps)
  FIELD(NightModelLamps, index_count) FIELD(NightModelLamps, matrix_register) FIELD(NightModelLamps, lamps)
  FIELD(NightModelLamps, lamp_count) FIELD(NightModelLamps, clear_parts) FIELD(NightModelLamps, box_part)
  FIELD(NightModelLamps, clear_box)
  SIZE(NightRoom)
  FIELD(NightRoom, to_local) FIELD(NightRoom, half) FIELD(NightRoom, lift) FIELD(NightRoom, centre)
  FIELD(NightRoom, slope) FIELD(NightRoom, intact) FIELD(NightRoom, building)
  SIZE(FogMover)
  FIELD(FogMover, position) FIELD(FogMover, velocity) FIELD(FogMover, radius) FIELD(FogMover, axis) FIELD(FogMover, half)
  SIZE(FrameDiagnostics)
  FIELD(FrameDiagnostics, frame) FIELD(FrameDiagnostics, interval_ms) FIELD(FrameDiagnostics, gpu_wait_ms)
  FIELD(FrameDiagnostics, renderer_ms) FIELD(FrameDiagnostics, swap_ms) FIELD(FrameDiagnostics, submit_ms)
  FIELD(FrameDiagnostics, draws) FIELD(FrameDiagnostics, drawn) FIELD(FrameDiagnostics, skipped_translating)
  FIELD(FrameDiagnostics, skipped_compiling) FIELD(FrameDiagnostics, failed_draws) FIELD(FrameDiagnostics, waited_draws)
  FIELD(FrameDiagnostics, waited_ms) FIELD(FrameDiagnostics, pipelines) FIELD(FrameDiagnostics, pipelines_ms)
  FIELD(FrameDiagnostics, analyses) FIELD(FrameDiagnostics, translations) FIELD(FrameDiagnostics, analyses_ms)
  FIELD(FrameDiagnostics, translations_ms) FIELD(FrameDiagnostics, texture_loads) FIELD(FrameDiagnostics, texture_load_kb)
  FIELD(FrameDiagnostics, texture_load_ms) FIELD(FrameDiagnostics, largest_load_kb)
  FIELD(FrameDiagnostics, largest_load_width) FIELD(FrameDiagnostics, largest_load_height) FIELD(FrameDiagnostics, hd_made)
  FIELD(FrameDiagnostics, hd_ms) FIELD(FrameDiagnostics, uploaded_kb) FIELD(FrameDiagnostics, game_waited_ms)
  FIELD(FrameDiagnostics, gate_waited_ms) FIELD(FrameDiagnostics, frames_behind) FIELD(FrameDiagnostics, draws_ms)
  FIELD(FrameDiagnostics, resolves_ms) FIELD(FrameDiagnostics, effects_ms) FIELD(FrameDiagnostics, present_ms)
  FIELD(FrameDiagnostics, thread_cpu_ms) FIELD(FrameDiagnostics, slice_ms) FIELD(FrameDiagnostics, idle_ms)
  FIELD(FrameDiagnostics, wall_ms)
  SIZE(DiagnosticsTotals)
  FIELD(DiagnosticsTotals, frames) FIELD(DiagnosticsTotals, pipelines) FIELD(DiagnosticsTotals, pipelines_quick)
  FIELD(DiagnosticsTotals, pipelines_slow) FIELD(DiagnosticsTotals, pipelines_failed)
  FIELD(DiagnosticsTotals, pipelines_slow_ms) FIELD(DiagnosticsTotals, pipeline_slowest_ms)
  FIELD(DiagnosticsTotals, shader_failures) FIELD(DiagnosticsTotals, texture_loads)
  FIELD(DiagnosticsTotals, texture_load_bytes) FIELD(DiagnosticsTotals, texture_load_ms) FIELD(DiagnosticsTotals, hd_made)
  FIELD(DiagnosticsTotals, hd_remade) FIELD(DiagnosticsTotals, swap_chain_resizes)
  FIELD(DiagnosticsTotals, swap_chain_rebuilds) FIELD(DiagnosticsTotals, hd_same_again)
  FIELD(DiagnosticsTotals, hd_same_again_ms) FIELD(DiagnosticsTotals, hd_reused) FIELD(DiagnosticsTotals, hd_reused_ms)
  FIELD(DiagnosticsTotals, stored_shaders) FIELD(DiagnosticsTotals, stored_translations)
  FIELD(DiagnosticsTotals, stored_pipelines) FIELD(DiagnosticsTotals, stored_bytes) FIELD(DiagnosticsTotals, storage_failed)
  FIELD(DiagnosticsTotals, skipped_translating) FIELD(DiagnosticsTotals, skipped_compiling)
  FIELD(DiagnosticsTotals, skipped_failed) FIELD(DiagnosticsTotals, waited) FIELD(DiagnosticsTotals, waited_ms)
  FIELD(DiagnosticsTotals, play_skipped_translating) FIELD(DiagnosticsTotals, play_skipped_compiling)
  FIELD(DiagnosticsTotals, play_skipped_failed) FIELD(DiagnosticsTotals, play_pipelines)
  FIELD(DiagnosticsTotals, play_waited) FIELD(DiagnosticsTotals, play_waited_ms)
  FIELD(DiagnosticsTotals, bad_constant_draws)
  SIZE(VideoMemory)
  FIELD(VideoMemory, used) FIELD(VideoMemory, budget) FIELD(VideoMemory, heap_size)
  SIZE(GpuSection)
  FIELD(GpuSection, name) FIELD(GpuSection, ms)
  SIZE(GpuSectionTotal)
  FIELD(GpuSectionTotal, name) FIELD(GpuSectionTotal, ms) FIELD(GpuSectionTotal, frames)
  SIZE(Disco)
  FIELD(Disco, amount) FIELD(Disco, color) FIELD(Disco, color2) FIELD(Disco, pulse) FIELD(Disco, bass) FIELD(Disco, high)
  FIELD(Disco, beat) FIELD(Disco, bolt) FIELD(Disco, bar) FIELD(Disco, theme) FIELD(Disco, theme_amount)
  FIELD(Disco, show) FIELD(Disco, show_amount) FIELD(Disco, song_time) FIELD(Disco, song_beat)
  SIZE(GroundDecal)
  FIELD(GroundDecal, vertices) FIELD(GroundDecal, vertex_count) FIELD(GroundDecal, rgba) FIELD(GroundDecal, width)
  FIELD(GroundDecal, height) FIELD(GroundDecal, right) FIELD(GroundDecal, up) FIELD(GroundDecal, fade_from)
  FIELD(GroundDecal, fade_to)
  SIZE(GroundRing)
  FIELD(GroundRing, centre) FIELD(GroundRing, radius) FIELD(GroundRing, width) FIELD(GroundRing, turn)
  FIELD(GroundRing, colour)
  SIZE(BossScene)
  FIELD(BossScene, on) FIELD(BossScene, at) FIELD(BossScene, yaw) FIELD(BossScene, lean) FIELD(BossScene, squash)
  FIELD(BossScene, arms) FIELD(BossScene, mouth) FIELD(BossScene, eyes) FIELD(BossScene, roots) FIELD(BossScene, hurt)
  FIELD(BossScene, rage) FIELD(BossScene, tree) FIELD(BossScene, things) FIELD(BossScene, walls)
  FIELD(BossScene, strips) FIELD(BossScene, scale) FIELD(BossScene, wet) FIELD(BossScene, shift)
  FIELD(BossScene, stage) FIELD(BossScene, wake) FIELD(BossScene, wake_rise) FIELD(BossScene, storm)
  FIELD(BossScene, storm_at) FIELD(BossScene, storm_radius) FIELD(BossScene, flash) FIELD(BossScene, bolts)
  SIZE(BossScene::Thing)
  FIELD(BossScene::Thing, pos) FIELD(BossScene::Thing, size) FIELD(BossScene::Thing, turn) FIELD(BossScene::Thing, kind)
  FIELD(BossScene::Thing, colour) FIELD(BossScene::Thing, fwd) FIELD(BossScene::Thing, amount)
  FIELD(BossScene::Thing, ground)
  SIZE(BossScene::Wall)
  FIELD(BossScene::Wall, at) FIELD(BossScene::Wall, dir) FIELD(BossScene::Wall, width) FIELD(BossScene::Wall, height)
  SIZE(BossScene::Strip)
  FIELD(BossScene::Strip, from) FIELD(BossScene::Strip, to) FIELD(BossScene::Strip, width) FIELD(BossScene::Strip, glow)
  FIELD(BossScene::Strip, colour)
  SIZE(BossScene::Bolt)
  FIELD(BossScene::Bolt, from) FIELD(BossScene::Bolt, to) FIELD(BossScene::Bolt, age) FIELD(BossScene::Bolt, seed)
  static_assert(nxr::kMaxGroundRings == api::kMaxGroundRings);
#define SAME_KIND(k) static_assert(int(nxr::BossScene::k) == int(api::BossScene::k), #k);
  SAME_KIND(kPresent) SAME_KIND(kBauble) SAME_KIND(kSparks) SAME_KIND(kBlast) SAME_KIND(kSplash) SAME_KIND(kGift)
  SAME_KIND(kCracker) SAME_KIND(kSleigh) SAME_KIND(kDepot) SAME_KIND(kBeam) SAME_KIND(kConfetti) SAME_KIND(kCrown)
  SAME_KIND(kChute) SAME_KIND(kCoal) SAME_KIND(kShardIce) SAME_KIND(kPlume) SAME_KIND(kRing) SAME_KIND(kGlow)
  SAME_KIND(kBat) SAME_KIND(kGinger) SAME_KIND(kAngel) SAME_KIND(kBoltMark) SAME_KIND(kFirTree) SAME_KIND(kPile)
  SAME_KIND(kParcel) SAME_KIND(kCarried)

  static_assert(nxr::kUnknown == api::kUnknown);
  static_assert(nxr::kQuickPipelineMs == api::kQuickPipelineMs);
  static_assert(int(nxr::kSliceDraws) == int(api::kSliceDraws) && int(nxr::kSliceClears) == int(api::kSliceClears) &&
                int(nxr::kSliceResolves) == int(api::kSliceResolves) && int(nxr::kSliceTiling) == int(api::kSliceTiling) &&
                int(nxr::kSliceQueries) == int(api::kSliceQueries) &&
                int(nxr::kSlicePresents) == int(api::kSlicePresents) &&
                int(nxr::kSliceFrameEnd) == int(api::kSliceFrameEnd) &&
                int(nxr::kSliceBeginView) == int(api::kSliceBeginView) &&
                int(nxr::kSliceEndViewGeometry) == int(api::kSliceEndViewGeometry) &&
                int(nxr::kSliceAspectBox) == int(api::kSliceAspectBox) &&
                int(nxr::kSliceTopCount) == int(api::kSliceTopCount) &&
                int(nxr::kSliceFrameEndDeviceCheck) == int(api::kSliceFrameEndDeviceCheck) &&
                int(nxr::kSliceFrameEndSdk) == int(api::kSliceFrameEndSdk) &&
                int(nxr::kSliceFrameEndFreeTargets) == int(api::kSliceFrameEndFreeTargets) &&
                int(nxr::kSliceFrameEndQueries) == int(api::kSliceFrameEndQueries) &&
                int(nxr::kSliceFrameEndStats) == int(api::kSliceFrameEndStats) &&
                int(nxr::kSliceFrameEndLogs) == int(api::kSliceFrameEndLogs) &&
                int(nxr::kSliceFrameEndDrawPath) == int(api::kSliceFrameEndDrawPath) &&
                int(nxr::kSliceCount) == int(api::kSliceCount));
  static_assert(std::is_same_v<std::underlying_type_t<nxr::FrameSlice>, std::underlying_type_t<api::FrameSlice>>);
  const nxr::BitField nb{3, 5};
  const api::BitField ab{3, 5};
  check(nb.Get(0xDEADBEEF) == ab.Get(0xDEADBEEF), "BitField::Get", 0);
}

// ---- 2. Rules, ours against NativeXRenderer's ----

struct Rng {
  std::mt19937_64 e;
  explicit Rng(uint64_t seed) : e(seed) {}
  uint32_t u(uint32_t n) { return uint32_t(e() % n); }
  float r(float a, float b) { return std::uniform_real_distribution<float>(a, b)(e); }
  double d(double a, double b) { return std::uniform_real_distribution<double>(a, b)(e); }
  bool chance(uint32_t percent) { return u(100) < percent; }
};

bool same_float(float a, float b) { return std::memcmp(&a, &b, 4) == 0; }

// Both held clocks move together, in whole milliseconds.
void advance_ms(uint32_t ms) {
  nxr::test::advance(ms / 1000.0);
  api::advance_clock_for_test(ms / 1000.0);
}
void advance_both(uint32_t steps) { advance_ms(7 * steps); }
// Now a small step, now a whole time window of the API, or just past it.
void advance_some(Rng& g) {
  static constexpr uint32_t kWindows[] = {200, 250, 500, 1000, 1500};
  if (g.chance(60)) return advance_ms(g.u(60));
  advance_ms(kWindows[g.u(5)] + (g.chance(30) ? 1 : 0));
}
void reset_both() {
  nxr::test::reset();
  api::reset_for_test();
}
// A number, now and then one no caller should give.
float odd(Rng& g, float a, float b) {
  if (g.chance(4)) return NAN;
  if (g.chance(3)) return g.chance(50) ? INFINITY : -INFINITY;
  return g.r(a, b);
}
template <class T>
bool same_bytes(const T& a, const T& b) {
  return std::memcmp(&a, &b, sizeof(T)) == 0;
}
bool same_floats(const float* a, const float* b, size_t n) { return std::memcmp(a, b, n * sizeof(float)) == 0; }

void test_hud_markers(Rng& g, uint64_t round) {
  nxr::test::reset();
  api::reset_for_test();
  struct Note {
    float x, y;
  };
  std::vector<Note> notes;
  const uint32_t n = 1 + g.u(40);
  const float cx = g.r(-50.0f, 1330.0f), cy = g.r(-50.0f, 770.0f);
  for (uint32_t i = 0; i < n; ++i) {
    Note m{cx + g.r(-80.0f, 80.0f), cy + g.r(-80.0f, 80.0f)};
    if (g.chance(10) && !notes.empty()) m = notes[g.u(uint32_t(notes.size()))];  // the same point again
    if (g.chance(3)) m.x = NAN;
    notes.push_back(m);
    advance_both(1 + g.u(6));
    nxr::NoteHudMarker(m.x, m.y);
    api::NoteHudMarker(m.x, m.y);
  }
  for (int q = 0; q < 6; ++q) {
    const double x = cx + g.r(-60.0f, 60.0f), y = cy + g.r(-60.0f, 60.0f), radius = g.r(0.0f, 70.0f);
    const bool newest = g.chance(50);
    double ax = -7, ay = -7, bx = -7, by = -7;
    const bool a = nxr::NearHudMarker(x, y, radius, &ax, &ay, newest);
    const bool b = api::NearHudMarker(x, y, radius, &bx, &by, newest);
    check(a == b && ax == bx && ay == by, newest ? "NearHudMarker, newest" : "NearHudMarker, nearest", round);
    if (g.chance(30)) advance_both(1 + g.u(20));
  }
}

void test_shadow_source(Rng& g, uint64_t round) {
  nxr::test::reset();
  api::reset_for_test();
  api::SunSource s;
  s.valid = !g.chance(10);
  s.sun_azimuth = g.d(-7, 7), s.sun_elevation = g.d(-1.6, 1.6), s.steep = g.d(-0.5, 1.5);
  s.light_azimuth = g.d(-7, 7), s.light_elevation = g.d(-1.6, 1.6);
  nxr::test::set_sun_source(s.valid, s.sun_azimuth, s.sun_elevation, s.steep, s.light_azimuth, s.light_elevation);
  api::set_sun_source(s);
  float ray[3] = {g.r(-1, 1), g.r(-1, 1), g.r(-1, 1)};
  if (g.chance(5)) ray[0] = ray[1] = ray[2] = 0.0f;
  if (g.chance(3)) ray[g.u(3)] = NAN;
  float a[3] = {9, 9, 9}, b[3] = {9, 9, 9};
  const bool ra = nxr::ShadowSourceDirection(ray, a);
  const bool rb = api::ShadowSourceDirection(ray, b);
  check(ra == rb && same_float(a[0], b[0]) && same_float(a[1], b[1]) && same_float(a[2], b[2]), "ShadowSourceDirection",
        round);
  check(api::sun_source_fed() == rb, "fed after a true answer", round);
  api::advance_clock_for_test(0.51);
  check(!api::sun_source_fed(), "fed ends after 0.5 s", round);
}

void test_gpu_sections(Rng& g, uint64_t round) {
  nxr::test::reset();
  api::reset_for_test();
  static const char* const kNames[] = {"sky", "fog", "grass", "gtao", "ssgi", "upscaler", "taa", "rain"};
  const uint64_t base = g.u(100000);
  for (uint32_t i = 0, n = g.u(80); i < n; ++i) {
    const uint64_t frame = base + g.u(4) + (g.chance(5) ? 512 : 0);
    const int id = int(g.u(72)) - 4;
    const char* name = kNames[g.u(8)];
    const double ms = g.chance(10) ? 0.0 : g.d(0.0, 3.0);
    nxr::test::note_gpu_section(frame, id, name, ms);
    api::note_gpu_section(frame, id, name, ms);
  }
  for (uint64_t frame = base; frame < base + 5 + 512; frame += (frame < base + 5 ? 1 : 507)) {
    const uint32_t max = 1 + g.u(12);
    nxr::GpuSection a[16] = {};
    api::GpuSection b[16] = {};
    const uint32_t na = nxr::GpuSectionsOfFrame(frame, a, max), nb = api::GpuSectionsOfFrame(frame, b, max);
    bool same = na == nb;
    for (uint32_t i = 0; same && i < na; ++i) same = a[i].name == b[i].name && same_float(a[i].ms, b[i].ms);
    check(same, "GpuSectionsOfFrame", round);
  }
  nxr::GpuSectionTotal a[64] = {};
  api::GpuSectionTotal b[64] = {};
  const uint32_t max = g.u(65);
  const uint32_t na = nxr::GpuSectionTotals(a, max), nb = api::GpuSectionTotals(b, max);
  bool same = na == nb;
  for (uint32_t i = 0; same && i < na; ++i) same = a[i].name == b[i].name && a[i].ms == b[i].ms && a[i].frames == b[i].frames;
  check(same, "GpuSectionTotals", round);
}

void test_slice_names(uint64_t round) {
  for (int i = -2; i < int(nxr::kSliceCount) + 2; ++i)
    check(std::strcmp(nxr::FrameSliceName(i), api::FrameSliceName(i)) == 0, "FrameSliceName", round);
}

void test_storm_pattern(Rng& g, uint64_t round) {
  nxr::test::reset();
  api::reset_for_test();
  for (int k = 0; k < 3; ++k) {
    nxr::StormPattern np;
    api::StormPattern ap;
    std::vector<uint8_t> frames;
    const uint32_t w = g.chance(10) ? 0 : 1 + g.u(9), h = g.chance(10) ? 0 : 1 + g.u(9);
    const uint32_t c = g.chance(10) ? 0 : (g.chance(5) ? 257 + g.u(3) : 1 + g.u(256));
    frames.resize(size_t(w) * h * c);
    for (uint8_t& b : frames) b = uint8_t(g.u(256));
    np.frames = ap.frames = g.chance(10) ? nullptr : frames.data();
    np.width = ap.width = w, np.height = ap.height = h, np.count = ap.count = c;
    np.eye_px = ap.eye_px = g.r(0, 9), np.km_per_px = ap.km_per_px = g.r(0, 9), np.minutes = ap.minutes = g.r(0, 9);
    nxr::SetStormPattern(np);
    api::SetStormPattern(ap);
    const nxr::test::Storm a = nxr::test::storm();
    const api::StormPatternSet b = api::storm_pattern();
    check(a.bytes == b.bytes && a.fresh == (b.version > 0), "SetStormPattern: the bytes", round);
    check(a.meta.frames == nullptr && b.pattern.frames == nullptr && a.meta.width == b.pattern.width &&
              a.meta.height == b.pattern.height && a.meta.count == b.pattern.count &&
              same_float(a.meta.eye_px, b.pattern.eye_px) && same_float(a.meta.km_per_px, b.pattern.km_per_px) &&
              same_float(a.meta.minutes, b.pattern.minutes),
          "SetStormPattern: the pattern", round);
  }
}

bool same_pushers(const std::vector<nxr::test::Pusher>& a, const std::vector<api::FogPusher>& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (a[i].kind != b[i].kind || !same_float(a[i].radius, b[i].radius) || !same_float(a[i].strength, b[i].strength))
      return false;
    for (int c = 0; c < 3; ++c)
      if (!same_float(a[i].position[c], b[i].position[c]) || !same_float(a[i].velocity[c], b[i].velocity[c])) return false;
    if (!same_floats(a[i].axis, b[i].axis, 2) || !same_floats(a[i].half, b[i].half, 2)) return false;
  }
  return true;
}

void test_fog(Rng& g, uint64_t round) {
  nxr::test::reset();
  api::reset_for_test();
  for (int k = 0; k < 4; ++k) {
    const uint32_t n = g.u(45);
    std::vector<nxr::FogMover> nm(n);
    std::vector<api::FogMover> am(n);
    for (uint32_t i = 0; i < n; ++i) {
      for (int c = 0; c < 3; ++c) {
        nm[i].position[c] = am[i].position[c] = g.r(-500, 500);
        nm[i].velocity[c] = am[i].velocity[c] = g.r(-300, 300);
      }
      nm[i].radius = am[i].radius = g.r(0, 9);
      for (int c = 0; c < 2; ++c) {
        nm[i].axis[c] = am[i].axis[c] = g.r(-1, 1);
        nm[i].half[c] = am[i].half[c] = g.chance(50) ? 0.0f : g.r(-1, 5);
      }
    }
    const bool null = g.chance(10);
    nxr::SetFogMovers(null ? nullptr : nm.data(), n);
    api::SetFogMovers(null ? nullptr : am.data(), n);
    double age = -1;
    check(same_pushers(nxr::test::movers(), api::fog_movers(&age)) && age >= 0 && age < 0.1, "SetFogMovers", round);
    for (uint32_t i = 0, m = g.u(12); i < m; ++i) {
      const float p[3] = {g.r(-9, 9), g.r(-9, 9), g.r(-9, 9)}, q[3] = {g.r(-9, 9), g.r(-9, 9), g.r(-9, 9)};
      const float radius = g.r(0, 20), strength = g.r(0, 50);
      if (g.chance(50)) {
        nxr::FogBlast(p, radius, strength);
        api::FogBlast(p, radius, strength);
      } else {
        nxr::FogShot(p, q, strength);
        api::FogShot(p, q, strength);
      }
    }
    if (g.chance(50)) check(same_pushers(nxr::test::once(), api::take_fog_once()), "FogBlast and FogShot", round);
  }
  api::advance_clock_for_test(0.5);
  check(api::fog_movers(nullptr).empty(), "the movers are dropped at 0.5 s", round);
}

void test_night_rooms(Rng& g, uint64_t round) {
  nxr::test::reset();
  api::reset_for_test();
  for (int k = 0; k < 3; ++k) {
    const uint32_t n = g.u(6);
    std::vector<nxr::NightRoom> nr(n);
    std::vector<api::NightRoom> ar(n);
    for (uint32_t i = 0; i < n; ++i) {
      float* a = &nr[i].to_local[0][0];
      for (int c = 0; c < 12; ++c) a[c] = g.r(-9, 9);
      std::memcpy(ar[i].to_local, nr[i].to_local, sizeof(nr[i].to_local));
      nr[i].lift = ar[i].lift = g.r(0, 9);
      nr[i].intact[1] = ar[i].intact[1] = g.u(5000);
      nr[i].slope[0] = ar[i].slope[0] = g.r(0, 1);
    }
    const bool null = g.chance(10);
    nxr::NightRooms(null ? nullptr : nr.data(), n);
    api::NightRooms(null ? nullptr : ar.data(), n);
    const std::vector<nxr::NightRoom> a = nxr::test::rooms();
    const api::NightRoomSet b = api::night_rooms();
    bool same = a.size() == b.rooms.size() && nxr::test::rooms_version() == b.version;
    for (size_t i = 0; same && i < a.size(); ++i) same = std::memcmp(&a[i], &b.rooms[i], sizeof(a[i])) == 0;
    check(same, "NightRooms", round);
  }
}

void test_here(Rng& g, uint64_t round) {
  reset_both();
  for (int k = 0; k < 6; ++k) {
    if (g.chance(60)) {
      const float a = odd(g, -1, 2), b = odd(g, -1, 2);
      nxr::NoteRainHere(a, b), api::NoteRainHere(a, b);
    }
    if (g.chance(60)) {
      const float a = odd(g, -1, 6), b = odd(g, -1, 2);
      nxr::NoteWindHere(a, b), api::NoteWindHere(a, b);
    }
    advance_some(g);
    double age[4] = {};
    float more[4] = {};
    const float ra = nxr::RainHere(&age[0], &more[0]), rb = api::RainHere(&age[1], &more[1]);
    const float wa = nxr::WindHere(&age[2], &more[2]), wb = api::WindHere(&age[3], &more[3]);
    check(ra == rb && age[0] == age[1] && more[0] == more[1], "RainHere", round);
    check(wa == wb && age[2] == age[3] && more[2] == more[3], "WindHere", round);
    check(nxr::RainHere(nullptr) == api::RainHere(nullptr) && nxr::WindHere(nullptr) == api::WindHere(nullptr),
          "RainHere and WindHere without an age", round);
  }
}

// The probe's slot between the developer's asks, the camera's and the GPU's answers, which come a few steps late.
void test_ground_probe(Rng& g, uint64_t round) {
  reset_both();
  struct Sent {
    uint32_t id;
    float ground;
  };
  std::vector<Sent> sent;
  uint32_t next = 1;
  float x = g.r(-900, 900), z = g.r(-900, 900);
  for (int k = 0; k < 40; ++k) {
    x += g.r(-30, 30), z += g.r(-30, 30);
    switch (g.u(5)) {
      case 0:
        nxr::probe::GroundProbe(x, z, next), api::GroundProbe(x, z, next);
        ++next;
        break;
      case 1:
      case 2: {
        float a = -7, b = -7;
        const bool ra = nxr::probe::CameraGround(x, z, &a), rb = api::CameraGround(x, z, &b);
        check(ra == rb && same_float(a, b), "CameraGround", round);
        break;
      }
      case 3: {
        uint32_t ia = 0, ib = 0;
        float a = -7, b = -7;
        const bool ra = nxr::probe::GroundProbeResult(&ia, &a), rb = api::GroundProbeResult(&ib, &b);
        check(ra == rb && ia == ib && same_float(a, b), "GroundProbeResult", round);
        break;
      }
      default:
        if (!sent.empty() && g.chance(70)) {
          nxr::probe::answer(sent[0].id, sent[0].ground), api::answer_ground_probe(sent[0].id, sent[0].ground);
          sent.erase(sent.begin());
        }
    }
    float ax = 0, az = 0;
    uint32_t id = 0;
    api::Probe p;
    const bool asked = nxr::test::probe_asked(&ax, &az, &id), ours = api::ground_probe_asked(&p);
    check(asked == ours && (!asked || (p.id == id && p.x == ax && p.z == az)), "the probe asked", round);
    if (asked && sent.empty()) sent.push_back({id, g.chance(10) ? g.r(-9000, 9000) : odd(g, -50, 300)});
  }
}

void test_event_snow(Rng& g, uint64_t round) {
  reset_both();
  for (int k = 0; k < 6; ++k) {
    if (g.chance(50)) {
      const float fall = odd(g, -1, 2), cover = odd(g, -1, 2);
      nxr::christmas::SetEventSnow(fall, cover), api::SetEventSnow(fall, cover);
    }
    if (g.chance(40)) {
      const bool on = g.chance(50);
      nxr::christmas::SetChristmas(on), api::SetChristmas(on);
    }
    advance_some(g);
    float a[2] = {-7, -7}, b[2] = {-7, -7};
    const bool ra = nxr::test::event_snow(&a[0], &a[1]), rb = api::event_snow(&b[0], &b[1]);
    check(ra == rb && same_floats(a, b, 2), "SetEventSnow", round);
    check(nxr::christmas::ChristmasOn() == api::ChristmasOn() && nxr::test::christmas_clears() == api::ground_clears(),
          "SetChristmas", round);
  }
}

void test_frozen_ice(Rng& g, uint64_t round) {
  reset_both();
  for (int k = 0; k < 3; ++k) {
    const uint32_t w = g.u(6), h = g.u(6);
    std::vector<uint8_t> field(size_t(w) * h * 2 + 1);
    for (uint8_t& b : field) b = uint8_t(g.u(256));
    const uint8_t* given = g.chance(15) ? nullptr : field.data();
    const float x0 = g.r(-500, 500), z0 = g.r(-500, 500), cell = g.chance(10) ? 0.0f : odd(g, -1, 9), top = odd(g, 0, 9);
    const uint32_t before = api::set_versions().frozen_ice;
    nxr::ice::SetFrozenIce(given, w, h, x0, z0, cell, top), api::SetFrozenIce(given, w, h, x0, z0, cell, top);
    const nxr::test::Ice a = nxr::test::frozen_ice();
    const api::FrozenIce b = api::frozen_ice();
    check(a.set == api::frozen_ice_set() && a.bytes == b.bytes && a.width == b.width && a.height == b.height &&
              same_float(a.x0, b.x0) && same_float(a.z0, b.z0) && same_float(a.cell, b.cell) && same_float(a.top, b.top),
          "SetFrozenIce", round);
    check(api::set_versions().frozen_ice == before + 1 && b.version > 0, "SetFrozenIce: its version", round);
  }
}

void test_ground_decal(Rng& g, uint64_t round) {
  reset_both();
  for (int k = 0; k < 3; ++k) {
    const uint32_t n = g.u(9), w = g.u(5), h = g.u(5);
    std::vector<float> vertices(size_t(n) * 5 + 1);
    std::vector<uint8_t> rgba(size_t(w) * h * 4 + 1);
    for (float& v : vertices) v = g.r(-9, 9);
    for (uint8_t& v : rgba) v = uint8_t(g.u(256));
    nxr::GroundDecal na;
    na.vertices = g.chance(10) ? nullptr : vertices.data(), na.vertex_count = n;
    na.rgba = g.chance(10) ? nullptr : rgba.data(), na.width = w, na.height = h;
    na.right[0] = g.r(-1, 1), na.up[1] = g.r(-1, 1), na.fade_from = g.r(0, 90), na.fade_to = g.r(0, 90);
    api::GroundDecal nb;
    std::memcpy(static_cast<void*>(&nb), &na, sizeof(na));
    const bool null = g.chance(10);
    const uint32_t before = api::set_versions().ground_decal;
    nxr::decal::SetGroundDecal(null ? nullptr : &na), api::SetGroundDecal(null ? nullptr : &nb);
    const nxr::test::Decal a = nxr::test::ground_decal();
    const api::GroundDecalSet b = api::ground_decal();
    check(a.set == api::ground_decal_set() && a.vertices == b.vertices && a.rgba == b.rgba && a.width == b.width &&
              a.height == b.height && api::set_versions().ground_decal == before + 1,
          "SetGroundDecal", round);
    check(!a.set || (same_floats(a.right, b.right, 2) && same_floats(a.up, b.up, 2) && a.fade[0] == b.fade_from &&
                     a.fade[1] == b.fade_to),
          "SetGroundDecal: its axes and distances", round);
    // Ours: more drawings beside it, gone with the next SetGroundDecal.
    const uint32_t more = g.u(4);
    uint32_t taken = 0;
    for (uint32_t k = 0; k < more; ++k) api::AddGroundDecal(nb), taken += nb.vertices && nb.vertex_count >= 3 && nb.rgba && nb.width && nb.height;
    const std::vector<api::GroundDecalSet> beside = api::more_ground_decals();
    check(beside.size() == taken && api::set_versions().ground_decal == before + 1 + taken &&
              api::ground_decal_set() == (a.set || taken > 0) && api::ground_decal().vertices == b.vertices,
          "AddGroundDecal", round);
    for (const api::GroundDecalSet& one : beside) {
      check(one.vertices == std::vector<float>(nb.vertices, nb.vertices + size_t(nb.vertex_count) * 5) && one.width == nb.width &&
                one.height == nb.height && same_floats(one.up, nb.up, 2) && one.fade_to == nb.fade_to,
            "AddGroundDecal: what was given", round);
    }
    api::SetGroundDecal(nullptr);
    check(api::more_ground_decals().empty() && !api::ground_decal_set(), "SetGroundDecal takes the others away", round);
  }
}

void test_ground_rings(Rng& g, uint64_t round) {
  reset_both();
  for (int k = 0; k < 6; ++k) {
    if (g.chance(60)) {
      const uint32_t n = g.u(8);
      std::vector<nxr::GroundRing> na(n);
      std::vector<api::GroundRing> nb(n);
      for (uint32_t i = 0; i < n; ++i) {
        for (float& c : na[i].centre) c = odd(g, -900, 900);
        na[i].radius = odd(g, -1, 9), na[i].turn = odd(g, -3, 3), na[i].width = g.r(0, 1), na[i].colour[3] = g.r(0, 1);
        std::memcpy(&nb[i], &na[i], sizeof(na[i]));
      }
      const bool null = g.chance(10);
      nxr::rings::SetGroundRings(null ? nullptr : na.data(), n), api::SetGroundRings(null ? nullptr : nb.data(), n);
    }
    if (g.chance(40)) nxr::test::note_rings_drawn(), api::note_ground_rings_drawn();
    advance_some(g);
    const std::vector<nxr::GroundRing> a = nxr::test::ground_rings();
    const std::vector<api::GroundRing> b = api::ground_rings();
    bool same = a.size() == b.size();
    for (size_t i = 0; same && i < a.size(); ++i) same = std::memcmp(&a[i], &b[i], sizeof(a[i])) == 0;
    check(same, "SetGroundRings", round);
    check(nxr::rings::GroundRingsDrawn() == api::GroundRingsDrawn(), "GroundRingsDrawn", round);
  }
}

void test_boss(Rng& g, uint64_t round) {
  reset_both();
  for (int k = 0; k < 8; ++k) {
    if (g.chance(40)) {
      nxr::BossScene a;
      api::BossScene b;
      a.on = b.on = g.chance(80), a.tree = b.tree = g.chance(80), a.storm = b.storm = odd(g, -1, 2);
      a.stage = b.stage = uint8_t(g.u(4));
      a.things.resize(g.u(4)), b.things.resize(a.things.size());
      for (size_t i = 0; i < a.things.size(); ++i) {
        a.things[i].size = b.things[i].size = g.r(0, 9);
        a.things[i].kind = b.things[i].kind = uint8_t(g.u(26));
      }
      a.bolts.resize(g.u(3)), b.bolts.resize(a.bolts.size());
      nxr::boss::SetBoss(a), api::SetBoss(b);
    }
    if (g.chance(30)) {
      const bool on = g.chance(70);
      nxr::boss::SetBossRound(on), api::SetBossRound(on);
    }
    if (g.chance(30)) {
      const bool on = g.chance(70);
      nxr::boss::SetPresentRound(on), api::SetPresentRound(on);
    }
    if (g.chance(40)) {
      const float strength = g.r(-0.2f, 1.4f), seconds = g.r(-0.5f, 3.0f);
      nxr::boss::BossQuake(strength, seconds), api::BossQuake(strength, seconds);
    }
    advance_some(g);
    nxr::BossScene a;
    api::BossScene b;
    const bool ra = nxr::test::boss_scene(&a), rb = api::boss_scene(&b);
    bool same = ra == rb && a.things.size() == b.things.size() && a.bolts.size() == b.bolts.size() && a.stage == b.stage;
    for (size_t i = 0; same && i < a.things.size(); ++i)
      same = a.things[i].size == b.things[i].size && a.things[i].kind == b.things[i].kind;
    check(same, "SetBoss", round);
    check(nxr::boss::BossStormNow() == api::boss_storm(), "the boss's storm", round);
    check(nxr::boss::BossRoundNow() == api::boss_round() && nxr::boss::PresentRoundNow() == api::present_round(),
          "SetBossRound and SetPresentRound", round);
    float sa = -7, sb = -7;
    double ta = -7, tb = -7, la = -7, lb = -7;
    bool qa = nxr::boss::BossQuaking(&sa, &ta, &la), qb = api::boss_quake(&sb, &tb, &lb);
    if (qa != qb) {
      // NativeXRenderer counts in seconds since the start of the PC, so the exact end of a shake is rounded there. It
      // has to be that end, and a millisecond later both must have stopped.
      check(std::abs((qa ? ta - la : tb - lb)) < 1e-9, "BossQuake: they differ only at the end", round);
      advance_ms(1);
      sa = sb = -7, ta = tb = -7, la = lb = -7;
      qa = nxr::boss::BossQuaking(&sa, &ta, &la), qb = api::boss_quake(&sb, &tb, &lb);
    }
    check(qa == qb && sa == sb && std::abs(ta - tb) < 1e-6 && la == lb, "BossQuake", round);
  }
}

void test_colour_filter(Rng& g, uint64_t round) {
  reset_both();
  float m[9];
  for (int i = 0; i < 9; ++i) m[i] = (i % 4 == 0 ? 1.0f : 0.0f) + (g.chance(50) ? 0.0f : odd(g, -6, 6));
  if (g.chance(20))
    for (int i = 0; i < 9; ++i) m[i] = (i % 4 == 0 ? 1.0f : 0.0f) + g.r(-2e-4f, 2e-4f);
  const bool null = g.chance(10);
  nxr::comfort::SetColourFilter(null ? nullptr : m), api::SetColourFilter(null ? nullptr : m);
  float a[9], b[9];
  const bool ra = nxr::test::colour(a), rb = api::colour_filter(b);
  check(ra == rb && same_floats(a, b, 9), "SetColourFilter", round);
}

void test_disco(Rng& g, uint64_t round) {
  reset_both();
  nxr::Disco a;
  for (float* v : {&a.amount, &a.color[0], &a.color[1], &a.color[2], &a.color2[0], &a.color2[1], &a.color2[2], &a.pulse,
                   &a.bass, &a.high, &a.bolt, &a.theme_amount, &a.show_amount, &a.song_time})
    *v = odd(g, 0, 1);
  a.beat = g.u(99), a.bar = g.u(99), a.theme = g.u(3), a.show = g.u(5), a.song_beat = g.u(999);
  api::Disco b;
  std::memcpy(&b, &a, sizeof(a));
  nxr::show::SetSkyDisco(a), api::SetDisco(b);
  a = nxr::test::disco(), b = api::disco();
  check(std::memcmp(&a, &b, sizeof(a)) == 0, "SetDisco", round);
}

void test_eye_and_flag(Rng& g, uint64_t round) {
  reset_both();
  for (int k = 0; k < 6; ++k) {
    if (g.chance(60)) {
      const float eye[3] = {odd(g, -900, 900), odd(g, -900, 900), g.r(-900, 900)};
      const bool null = g.chance(10);
      nxr::SetMainCameraEye(null ? nullptr : eye), api::SetMainCameraEye(null ? nullptr : eye);
    }
    if (g.chance(60)) {
      float pole[16], flag[16];
      for (int i = 0; i < 16; ++i) pole[i] = g.r(-9, 9), flag[i] = g.r(-9, 9);
      const float *p = g.chance(25) ? nullptr : pole, *f = g.chance(25) ? nullptr : flag;
      nxr::held::RecordHeldFlagMatrices(p, f), api::SetHeldFlagMatrices(p, f);
    }
    advance_some(g);
    double a[3] = {-7, -7, -7}, b[3] = {-7, -7, -7};
    const bool ra = nxr::MainCameraEyeNow(a), rb = api::main_camera_eye(b);
    check(ra == rb && same_bytes(a, b), "SetMainCameraEye", round);
    bool have[2];
    float matrix[2][16];
    nxr::test::held(have, matrix);
    const api::HeldFlag h = api::held_flag();
    check(have[0] == h.pole && have[1] == h.flag && (!h.pole || same_floats(matrix[0], h.pole_matrix, 16)) &&
              (!h.flag || same_floats(matrix[1], h.flag_matrix, 16)),
          "SetHeldFlagMatrices", round);
  }
}

void test_frame_costs(Rng& g, uint64_t round) {
  reset_both();
  for (int k = 0; k < 30; ++k) {
    const double ms = g.d(0, 40);
    if (g.chance(70)) nxr::test::note_gpu_frame(ms), api::note_gpu_frame(ms);
    if (g.chance(70)) nxr::test::note_renderer_frame(ms), api::note_renderer_frame(ms);
    if (g.chance(80)) nxr::test::count_frames(1, 0, 0), api::note_frame_captured();
    if (g.chance(70)) nxr::test::count_frames(0, 1, 0), api::note_frame_presented();
    if (g.chance(60)) nxr::test::count_frames(0, 0, 1), api::note_frame_shown();
    if (g.chance(20)) advance_some(g);
    float a[2] = {-7, -7}, b[2] = {-7, -7};
    const bool ra = nxr::RecentFrameCosts(&a[0], &a[1]), rb = api::RecentFrameCosts(&b[0], &b[1]);
    check(ra == rb && same_floats(a, b, 2), "RecentFrameCosts", round);
    check(nxr::FramesAheadOfRenderer() == api::FramesAheadOfRenderer() &&
              nxr::FramesAheadOfRenderer(true) == api::FramesAheadOfRenderer(true),
          "FramesAheadOfRenderer", round);
  }
}

// ---- 3. The rules of api.h with no NativeXRenderer counterpart here ----

bool g_started = false, g_pre_started = false;
int g_presented = 0, g_stopped = 0;
bool fake_start(const api::Profile& profile, rex::system::IGraphicsSystem*, rex::ui::Window*,
                const std::filesystem::path&) {
  g_started = true;
  return profile.output_width == 1280;
}
bool fake_pre_start(rex::ui::Window*) { return g_pre_started = true; }
void fake_present() { ++g_presented; }
void fake_stop() { ++g_stopped; }
bool fake_memory(api::VideoMemory* out) {
  out->used = 1, out->budget = 2, out->heap_size = 3;
  return true;
}
api::DiagnosticsTotals fake_totals() {
  api::DiagnosticsTotals t;
  t.frames = 42;
  return t;
}
void fake_frame(const api::FrameDiagnostics&) {}
float fake_thunder(float weather) { return weather * 0.5f; }

void test_rules(uint64_t round) {
  api::reset_for_test();
  api::Profile profile;
  // Before a start provider: kept, and nothing draws, as NativeXRenderer with native_x_renderer off.
  api::Initialize(profile, nullptr, nullptr, "cache");
  check(api::initialize_args().profile == &profile && api::initialize_args().cache_root == "cache" && !api::Renders(),
        "Initialize with no start provider", round);
  api::set_start_provider(fake_start);
  api::Initialize(profile, nullptr, nullptr);
  check(g_started && api::Renders(), "Initialize starts the layer", round);

  check(!api::StartPreGamePresenter(nullptr), "no pages before the game with no presenter", round);
  api::PresentPreGameFrame();
  api::StopPreGamePresenter();
  api::set_pre_game_presenter({fake_pre_start, fake_present, fake_stop});
  check(api::StartPreGamePresenter(nullptr) && g_pre_started, "the presenter starts", round);
  api::PresentPreGameFrame();
  api::StopPreGamePresenter();
  check(g_presented == 1 && g_stopped == 1, "the presenter presents and stops", round);

  api::VideoMemory memory;
  check(!api::QueryVideoMemory(&memory), "no video memory with no provider", round);
  api::set_video_memory_provider(fake_memory);
  check(api::QueryVideoMemory(&memory) && memory.budget == 2, "the video memory", round);
  check(!api::DeviceLost(), "the device is not lost at the start", round);
  check(!api::CardStands(), "nothing stands with no provider", round);
  api::set_card_stands_provider([] { return true; });
  check(api::CardStands() && !api::DeviceLost(), "a card that stands is not lost yet", round);
  api::set_card_stands_provider([] { return false; });
  check(!api::CardStands(), "a card that goes on", round);
  api::set_device_lost();
  check(api::CardStands(), "a lost device stands for good", round);
  check(api::DeviceLost() && !api::QueryVideoMemory(&memory), "a lost device stays lost, no video memory", round);

  check(api::GetDiagnosticsTotals().frames == 0, "zero totals with no provider", round);
  api::set_diagnostics_totals_provider(fake_totals);
  check(api::GetDiagnosticsTotals().frames == 42, "the totals provider", round);
  check(api::frame_diagnostics_fn() == nullptr, "no frame function at the start", round);
  api::SetFrameDiagnostics(fake_frame);
  check(api::frame_diagnostics_fn() == fake_frame, "the frame function is kept", round);

  check(api::TexturePatchVariant() == 0, "variant 0 on the game's threads", round);
  api::PrepareTexturePictures({3, 5});
  api::PrepareTexturePictures({7});
  const api::TexturePictureVariants v = api::texture_picture_variants();
  check(v.generation == 2 && v.variants == std::vector<uint32_t>{7}, "the variants replace the last list", round);
  uint32_t worker_variant = 0;
  std::thread worker([&] {
    api::set_texture_patch_variant(5);
    worker_variant = api::TexturePatchVariant();
  });
  worker.join();
  check(worker_variant == 5 && api::TexturePatchVariant() == 0, "the variant is the worker's own", round);
  const uint32_t repatched = api::textures().repatch_count;
  api::RepatchTextures("the HUD scale");
  check(api::textures().repatch_count == repatched + 1 && std::strcmp(api::repatch_reason(), "the HUD scale") == 0,
        "RepatchTextures with a reason", round);

  check(api::eye_in_world(), "the eye is in the world until told", round);
  api::SetEyeInWorld(false);
  check(!api::eye_in_world(), "SetEyeInWorld", round);
  api::SetWeaponSkinMagazine(1);
  check(api::weapon_skin_magazine() == 1, "SetWeaponSkinMagazine", round);
  api::NoteHeldWeapon("thompson");
  check(api::weapon_skin_shots().count == 0 && api::weapon_skin_shots().age == 1e9, "no shot at the start", round);
  api::WeaponSkinShot();
  api::advance_clock_for_test(0.3);
  const api::WeaponSkinShots shots = api::weapon_skin_shots();
  check(shots.count == 1 && std::abs(shots.age - 0.3) < 1e-6, "WeaponSkinShot", round);

  uint32_t queued = 9, done = 9, loading = 9, finished = 9;
  api::StorageProgress(&queued, &done, &loading, &finished);
  check(!queued && !done && !loading && finished == 1, "no stored pipelines until the layer says", round);
  api::set_storage_progress(7, 3, 1, 0);
  api::StorageProgress(&queued, &done, &loading, &finished);
  check(queued == 7 && done == 3 && loading == 1 && !finished, "StorageProgress", round);
  check(api::next_map().empty(), "no map is next until the player goes to one", round);
  api::SetNextMap("Wake Island");
  api::set_storage_progress(7, 7, 1, 1, 1);
  api::SetNextMap("Wake Island");
  api::StorageProgress(nullptr, nullptr, nullptr, &finished);
  uint32_t told = 0;
  check(finished && api::next_map(&told) == "Wake Island" && told == 2, "SetNextMap", round);
  api::SetNextMap("Coral Sea");
  api::StorageProgress(nullptr, nullptr, nullptr, &finished);
  check(!finished && api::next_map() == "Coral Sea", "what was finished for the map before says nothing of another", round);
  api::set_storage_progress(7, 7, 1, 1, told);
  api::StorageProgress(nullptr, nullptr, nullptr, &finished);
  check(!finished, "nor does what the layer says while it does not know the other yet", round);
  api::next_map(&told);
  api::set_storage_progress(7, 7, 1, 1, told);
  api::StorageProgress(nullptr, nullptr, nullptr, &finished);
  check(finished && told == 3, "until it does", round);
  check(!api::DriverChanged() && !api::FailedPipelines(), "the driver is the same, no pipeline failed", round);
  api::set_driver_changed(true);
  api::note_failed_pipeline();
  check(api::DriverChanged() && api::FailedPipelines() == 1, "DriverChanged and FailedPipelines", round);

  check(api::ThunderDriver(0.8f) == 0.0f && api::CloudBuffet() == 0.0f && api::FlashLevel() == 0,
        "no thunder, no rough cloud and full flashes until the sky says", round);
  api::set_thunder_provider(fake_thunder);
  api::set_cloud_buffet(0.25f);
  api::set_flash_level(2);
  check(api::ThunderDriver(0.8f) == 0.4f && api::CloudBuffet() == 0.25f && api::FlashLevel() == 2, "what the sky says",
        round);
  api::ClearGroundWeather("a test");
  check(api::ground_clears() == 1, "ClearGroundWeather", round);
  check(api::ChristmasBombersSeconds() > 86400.0, "no bombers yet", round);
  api::note_bombers_drawn();
  api::advance_clock_for_test(1.5);
  check(api::ChristmasBombersSeconds() == 1.5, "ChristmasBombersSeconds", round);

  const api::SetVersions before = api::set_versions();
  const api::NightLamp lamp;
  api::NightLamps(&lamp, 1);
  const api::NightModelLamps model;
  api::NightModels(&model, 1);
  api::NightRooms(nullptr, 0);
  const uint8_t frame[4] = {};
  api::StormPattern pattern;
  pattern.frames = frame, pattern.width = pattern.height = 2, pattern.count = 1;
  api::SetStormPattern(pattern);
  const api::SetVersions after = api::set_versions();
  check(after.night_lamps == before.night_lamps + 1 && after.night_models == before.night_models + 1 &&
            after.night_rooms == before.night_rooms + 1 && after.storm_pattern == before.storm_pattern + 1 &&
            after.frozen_ice == before.frozen_ice && after.ground_decal == before.ground_decal,
        "each set's version moves with its own call", round);
  api::SetUpscaledTextures(true);
  uint32_t textures = api::set_versions().textures;
  const uint32_t pictures = api::set_versions().texture_pictures;
  api::SetUpscaledTextures(true);
  api::SetTexturePatcher(api::textures().patcher);
  check(api::set_versions().textures == textures, "the textures' version stays for the values it has", round);
  api::SetUpscaledTextures(false);
  api::RepatchTextures();
  api::RepatchTextures("a test");
  textures += 3;
  check(api::set_versions().textures == textures && api::set_versions().texture_pictures == pictures,
        "the textures' version moves with a value and with each RepatchTextures", round);
  api::PrepareTexturePictures({1});
  api::PrepareTexturePictures({1});
  check(api::set_versions().textures == textures && api::set_versions().texture_pictures == pictures + 2,
        "the pictures' version moves with each PrepareTexturePictures", round);

  const double t0 = api::ThreadCpuMs();
  volatile double spin = 0;
  for (int i = 0; i < 2000000; ++i) spin = spin + std::sqrt(double(i));
  const double t1 = api::ThreadCpuMs();
  check(t0 >= 0 && t1 >= t0, "ThreadCpuMs moves forward", round);
  api::reset_for_test();
}

}  // namespace

int main(int argc, char** argv) {
  uint64_t seed = 1, rounds = 3000;
  for (int i = 1; i + 1 < argc; i += 2) {
    if (!std::strcmp(argv[i], "--seed")) seed = std::strtoull(argv[i + 1], nullptr, 10);
    if (!std::strcmp(argv[i], "--rounds")) rounds = std::strtoull(argv[i + 1], nullptr, 10);
  }
  Rng g(seed);
  api::hold_clock_for_test(true);
  test_layout();
  test_slice_names(0);
  test_rules(0);
  for (uint64_t round = 0; round < rounds; ++round) {
    test_hud_markers(g, round);
    test_shadow_source(g, round);
    test_storm_pattern(g, round);
    test_fog(g, round);
    test_night_rooms(g, round);
    test_here(g, round);
    test_ground_probe(g, round);
    test_event_snow(g, round);
    test_frozen_ice(g, round);
    test_ground_decal(g, round);
    test_ground_rings(g, round);
    test_boss(g, round);
    test_colour_filter(g, round);
    test_disco(g, round);
    test_eye_and_flag(g, round);
    if (round % 10 == 0) test_gpu_sections(g, round);
    if (round % 10 == 0) test_frame_costs(g, round);
  }
  std::printf("seed %llu: %llu checks, %llu failures\n", (unsigned long long)seed, (unsigned long long)g_checks,
              (unsigned long long)g_failures);
  return g_failures ? 1 : 0;
}
