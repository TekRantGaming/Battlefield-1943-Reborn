// The reference side of the test of the shadow maps and the soft shadows (task T-0223). Built only by run.py: it
// includes parts of NativeXRenderer that run.py takes from local/reborn at test time into the ignored build folder
// (never committed), and run.py's stand ins for its headers (rex/cvar.h, rex/logging.h and a draw.h with only the
// members used). A .cc file and not a .cpp, because the compile check cannot reach that folder. NativeXRenderer's
// shadows.cpp is built whole beside it.
//
// Taken from NativeXRenderer (each a text of its own, unchanged):
// - renderer.cpp: the Binding enum and TargetFor (nxr_target_for.inc); the start's shadow maps' scale
//   (nxr_shadow_scale.inc)
// - targets.h: RenderTargets::MarkShadow and IsShadow (nxr_mark_shadow.inc)
// - draw.cpp: the LightRegisters table with bf_lights.inc (nxr_light_table.inc); ApplyOutdoorLight's first lines
//   (nxr_light_used.inc), its look up of the table (nxr_light_listed.inc), and its cascades and receivers
//   (nxr_light_cascades.inc); FillSystemConstants' soft shadow rows (nxr_d258.inc)
//
// Written here from reading: the stand ins for what those parts call (the targets' Get records the kind asked for),
// SurfaceKey for depth surfaces (the only ones a shadow map is), and NoteShadowMap's first lines (its log reads
// DiligentCore's descriptions). Between ApplyOutdoorLight's first lines and its look up, NativeXRenderer has the turn
// of the shadow pass, the game's sky, glass and particle shaders, all off unless the sky of its own is on (its
// shadow_turn_.on and outdoor_light_.on false), so they are left out.
#include "reference_shadows.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>

#include "draw.h"

double cvar_native_x_renderer_shadow_scale = 0.0;  // renderer.cpp's
REXCVAR_DECLARE(std::string, native_x_renderer_soft_shadows);
REXCVAR_DECLARE(bool, native_x_renderer_soft_shadows_alpha_tested);

namespace native_x_renderer::renderer {
namespace {

struct GuestSurface {
  uint32_t object = 0;
  uint32_t surface_info = 0;
  uint32_t info = 0;
  uint32_t width = 0, height = 0;
  bool depth = false;
  uint32_t pitch() const { return surface_info & 0x3FFF; }
  uint32_t msaa() const { return (surface_info >> 16) & 3; }
  uint32_t edram_base() const { return info & 0xFFF; }
  uint32_t format() const { return (info >> 16) & 0xF; }
  explicit operator bool() const { return object != 0; }
};

struct HostTarget {
  int kind = -1;
};

struct RenderScale {
  float x = 1.0f, y = 1.0f;
};

int g_asked_kind = -1;

struct RenderTargets {
  enum class Kind { kRender, kReduced, kShadow };
  using SurfaceTuple = std::tuple<bool, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t>;
  static SurfaceTuple SurfaceKey(const GuestSurface& s) {
    return {s.depth, s.edram_base(), s.pitch(), s.msaa(), s.format(), s.width, s.height};
  }
#include "nxr_mark_shadow.inc"
  HostTarget* Get(const GuestSurface& surface, Kind kind = Kind::kRender) {
    g_asked_kind = int(kind);
    target_.kind = int(kind);
    return surface ? &target_ : nullptr;
  }
  void SetShadowScale(const RenderScale& scale) { shadow_scale_ = scale; }
  std::set<SurfaceTuple> shadow_surfaces_;
  HostTarget target_;
  RenderScale shadow_scale_;
};

struct ResolvedStandIn {
  RenderScale shadow_scale_;
  void SetShadowScale(const RenderScale& scale) { shadow_scale_ = scale; }
};

struct ProfileStandIn {
  uint32_t output_width = 1280, output_height = 720;
};

ProfileStandIn g_profile_storage;
const ProfileStandIn* g_profile = &g_profile_storage;
bool g_reduced = false, g_scene_view = false, g_auto_reduced = false;
std::vector<std::pair<GuestSurface, HostTarget*>> g_reduced_used;
RenderTargets g_targets;
ResolvedStandIn g_resolved;
RenderScale g_scale, g_shadow_scale;
bool g_shadow_scaled = false;

void EnsureMsaa(HostTarget*) {}

#include "nxr_target_for.inc"

struct AdapterInfoStandIn {
  struct {
    uint32_t MaxTexture2DDimension = 0;
  } Texture;
};
struct RenderDeviceStandIn {
  AdapterInfoStandIn info;
  const AdapterInfoStandIn& GetAdapterInfo() const { return info; }
};
struct DeviceStandIn {
  RenderDeviceStandIn render;
  RenderDeviceStandIn* device() { return &render; }
};

void start_shadow_scale(DeviceStandIn* device) {
#include "nxr_shadow_scale.inc"
}

}  // namespace
}  // namespace native_x_renderer::renderer

namespace native_x_renderer {

#include "nxr_light_table.inc"

void DrawPath::Stage(uint64_t shader_hash, uint32_t stage, const uint32_t* regs, uint32_t first,
                     const uint64_t* float_bitmap) {
#include "nxr_light_used.inc"
#include "nxr_light_listed.inc"
  if (!listed) return;
  auto turn = [&](uint32_t, const float (*)[4]) {};  // shadow_turn_.on is false
  (void)turn;
#include "nxr_light_cascades.inc"
}

void DrawPath::NoteShadowMap(uint32_t stage, uint32_t fetch_constant, const void* view) {
  if (!shadow_map_pending_ || stage != 1 || fetch_constant != 0 || !view) return;
  shadow_map_pending_ = false;
  shadow_map_.frame = device_->frames_presented();
}

}  // namespace native_x_renderer

namespace ref_shadows {

namespace r = native_x_renderer::renderer;

ShadowScale shadow_scale(double asked, uint32_t max_dimension, float render_x, float render_y) {
  r::DeviceStandIn device;
  device.render.info.Texture.MaxTexture2DDimension = max_dimension;
  cvar_native_x_renderer_shadow_scale = asked;
  r::g_scale.x = render_x, r::g_scale.y = render_y;
  r::g_shadow_scaled = false;
  r::g_shadow_scale = r::RenderScale();
  r::g_targets.shadow_scale_ = r::RenderScale();
  r::g_resolved.shadow_scale_ = r::RenderScale();
  r::start_shadow_scale(&device);
  ShadowScale out;
  out.scaled = r::g_shadow_scaled;
  out.scale = r::g_shadow_scale.x;
  // The targets and the resolved textures got the same scale on both axes.
  if (out.scaled && (r::g_targets.shadow_scale_.x != out.scale || r::g_targets.shadow_scale_.y != out.scale ||
                     r::g_resolved.shadow_scale_.x != out.scale || r::g_resolved.shadow_scale_.y != out.scale ||
                     r::g_shadow_scale.y != out.scale)) {
    out.scale = -1.0f;
  }
  return out;
}

void reset_targets(bool scaled, uint32_t output_width, uint32_t output_height) {
  r::g_shadow_scaled = scaled;
  r::g_profile_storage.output_width = output_width;
  r::g_profile_storage.output_height = output_height;
  r::g_targets.shadow_surfaces_.clear();
  r::g_reduced_used.clear();
}

int target_for(const Surface& s, int binding) {
  r::GuestSurface surface;
  surface.object = s.object, surface.surface_info = s.surface_info, surface.info = s.info;
  surface.width = s.width, surface.height = s.height, surface.depth = s.depth;
  r::g_asked_kind = -1;
  r::TargetFor(surface, binding == 1   ? r::Binding::kDepthOnly
                        : binding == 2 ? r::Binding::kWithColor
                                       : r::Binding::kUnknown);
  return r::g_asked_kind;
}

native_x_renderer::DrawPath* g_path = nullptr;

void reset_soft(uint32_t fetch_constant) {
  delete g_path;
  g_path = new native_x_renderer::DrawPath();
  g_path->soft_shadow_fetch_constant_ = fetch_constant;
}

void set_soft_mode(const char* mode) { cvar_native_x_renderer_soft_shadows = mode; }

void soft_stage(uint64_t hash, uint32_t stage, const uint32_t* regs, const uint64_t bitmap[4], uint64_t frame) {
  g_path->device_->frame = frame;
  g_path->Stage(hash, stage, regs, 0, bitmap);
}

void soft_bound(uint32_t stage, uint32_t fetch_constant, uint64_t frame) {
  static const int view = 1;
  g_path->device_->frame = frame;
  g_path->NoteShadowMap(stage, fetch_constant, &view);
}

void soft_values(float out[16]) { std::memcpy(out, g_path->soft_shadow_, 64); }
void soft_cascades(float out[36]) { std::memcpy(out, g_path->shadow_map_.cascades, 144); }

void fill_soft_rows(bool alpha_test_enable, bool alpha_tested, const float soft[16], float out[16]) {
  struct {
    bool alpha_test_enable;
  } colorcontrol{alpha_test_enable};
  struct {
    float soft_shadow[4][4];
  } c{};
  float soft_shadow_[4][4];
  std::memcpy(soft_shadow_, soft, sizeof(soft_shadow_));
  cvar_native_x_renderer_soft_shadows_alpha_tested = alpha_tested;
#include "nxr_d258.inc"
  std::memcpy(out, c.soft_shadow, 64);
}

}  // namespace ref_shadows
