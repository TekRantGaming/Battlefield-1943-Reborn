// The reference side of the moments' test (r2d/core). Built only by run.py: it includes files run.py takes from
// NativeXRenderer in local/reborn-0814 into the ignored build folder (never committed):
//   nxr_moments_fog.inc      ExecuteDraw's block "the fog, before the first draw that follows the game's sky dome's"
//   nxr_moments_effects.inc  ExecuteDraw's block of D834, the colour kept before the first effect draw
//   nxr_moments_clear.inc    FogBeforeDepthClear, as it is
// The stand ins give what they use. ApplyFog and ApplyLateSky are their flags and early returns only, written from
// renderer.cpp (ApplyFog: "if (!g_fog_ready) return; ... g_fog_ready = g_fog_dome = false"; ApplyLateSky: "g_sky_late =
// g_fog_dome = false", DomeCamera of this frame, then the fog at once).
#include "reference_classes.h"

#include <cstdint>
#include <cstdlib>
#include <set>

#define REXLOG_INFO(...) ((void)0)
#define REXCVAR_GET(name) true

namespace rex::graphics {
constexpr uint32_t XE_GPU_REG_VGT_DRAW_INITIATOR = 0x21FC;
constexpr uint32_t XE_GPU_REG_RB_BLENDCONTROL0 = 0x2201;
}  // namespace rex::graphics

namespace {

std::vector<ref::Moment>* g_said = nullptr;

struct Program {
  uint64_t hash = 0;
};
struct Command {
  const Program* programs[2] = {};
};
struct HostTarget {
  uint32_t guest_width = 0, guest_height = 0;
  const void* texture = nullptr;
};
struct RegisterFile {
  uint32_t values[0x5000] = {};
};
RegisterFile g_register_file;
RegisterFile* g_registers = &g_register_file;
struct Device {
  uint64_t frame = 0;
  uint64_t frames_presented() const { return frame; }
  int context() const { return 0; }
};
Device g_device_value;
Device* g_device = &g_device_value;
struct Draw {
  uint64_t PixelShaderHash(const Program& p) const { return p.hash; }
  void TargetsChanged() {}
};
Draw g_draw_value;
Draw* g_draw = &g_draw_value;
struct Profile {
  uint32_t output_width = 1280, output_height = 720;
};
Profile g_profile_value;
Profile* g_profile = &g_profile_value;
struct Upscaler {
  void KeepBeforeEffects(int, const void*) { g_said->push_back(ref::Moment::kEffects); }
};
Upscaler g_upscaler;
void MsaaRead(HostTarget*) {}

bool g_temporal = true, g_scene_view = false;
bool g_fog_ready = false, g_fog_dome = false, g_sky_late = false;
uint64_t g_fog_ready_frame = ~0ull;
uint64_t g_dome_camera_frame = ~0ull;
HostTarget g_color, g_depth, g_other;
HostTarget* g_scene_color = nullptr;
HostTarget* g_scene_depth = nullptr;

void ApplyFog() {
  if (!g_fog_ready) return;
  const bool dome = g_fog_dome;
  g_fog_ready = g_fog_dome = false;
  if (!g_scene_color || !g_scene_depth) return;
  g_said->push_back(dome ? ref::Moment::kFogAtDome : ref::Moment::kFog);
}

void ApplyLateSky() {
  if (!g_sky_late) return;
  g_sky_late = g_fog_dome = false;
  if (!g_scene_color || !g_scene_depth || g_dome_camera_frame != g_device->frames_presented()) return;
  g_said->push_back(ref::Moment::kLateSky);
  g_fog_ready = true;
  ApplyFog();
}

#include "nxr_moments_clear.inc"

void ExecuteDrawStart(const Command& c, const HostTarget* first_target) {
#include "nxr_moments_fog.inc"
#include "nxr_moments_effects.inc"
}

}  // namespace

namespace ref {

void Moments::begin(uint64_t frame) {
  g_said = &said;
  g_device->frame = frame;
  g_scene_view = false;
  g_scene_color = g_scene_depth = nullptr;
  g_fog_ready = g_fog_dome = g_sky_late = false;
}

void Moments::view(bool on, bool color, bool depth) {
  g_scene_view = on;
  g_color.texture = &g_color;
  g_scene_color = color ? &g_color : nullptr;
  g_scene_depth = depth ? &g_depth : nullptr;
}

void Moments::dome_camera(uint64_t frame) { g_dome_camera_frame = frame; }

void Moments::opaque_end(bool terrain) {
  if (!g_scene_color || !g_scene_depth) return;
  if (terrain) {
    g_fog_ready = true;
    g_fog_dome = false;
    g_fog_ready_frame = g_device->frames_presented();
  } else {
    g_sky_late = true;
    g_fog_dome = false;
  }
}

void Moments::draw(const MomentDraw& d) {
  Program pixel{d.pixel_hash};
  Command c;
  if (d.pixel_shader) c.programs[1] = &pixel;
  g_registers->values[0x2001] = d.color_info;
  g_registers->values[0x2002] = d.depth_info;
  g_registers->values[0x2200] = d.depth_control;
  g_registers->values[rex::graphics::XE_GPU_REG_VGT_DRAW_INITIATOR] = d.initiator;
  HostTarget first;
  first.guest_width = d.first_width;
  first.guest_height = d.first_height;
  ExecuteDrawStart(c, d.first_width ? &first : nullptr);
}

void Moments::clear(bool scene_depth) { FogBeforeDepthClear(scene_depth ? &g_depth : &g_other); }

void Moments::upscale() {
  if (g_sky_late) ApplyLateSky();
  if (g_fog_ready) ApplyFog();
}

}  // namespace ref
