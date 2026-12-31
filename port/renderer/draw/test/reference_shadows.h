// The reference side of the test of the shadow maps and the soft shadows (task T-0223): NativeXRenderer's own code,
// taken by run.py from local/reborn at test time into the ignored build folder (nxr_shadows.cc), behind plain
// functions so that test_shadows.cpp needs none of its headers.
#pragma once
#include <cstdint>

namespace ref_shadows {

// D92. A guest surface as NativeXRenderer's GuestSurface holds it.
struct Surface {
  uint32_t object = 0, surface_info = 0, info = 0, width = 0, height = 0;
  bool depth = false;
};
// The start's part (renderer.cpp, "The shadow maps' scale"): the cvar `asked`, the device's largest 2D texture and
// the render scale. `scale` is the shadow scale set on the targets and the resolved textures (when `scaled`).
struct ShadowScale {
  bool scaled = false;
  float scale = 0.0f;
};
ShadowScale shadow_scale(double asked, uint32_t max_dimension, float render_x, float render_y);
// TargetFor (renderer.cpp) with its own globals: the shadow maps on or off, the profile's output size, and no surface
// marked. No reduced view (D49 off).
void reset_targets(bool scaled, uint32_t output_width, uint32_t output_height);
// The kind TargetFor asked RenderTargets::Get for: 0 render, 1 reduced, 2 shadow. `binding`: 0 kUnknown, 1 kDepthOnly,
// 2 kWithColor. -1 when it asked for no target.
int target_for(const Surface& surface, int binding);

// D197: NativeXRenderer's DrawPath with only what its shadows.cpp and ApplyOutdoorLight's cascades use.
void reset_soft(uint32_t fetch_constant);
void set_soft_mode(const char* mode);
// ApplyOutdoorLight's steps for one stage, up to the end of the cascades' part: `regs` the stage's 256 float constants,
// four words each; `frame` the frames presented.
void soft_stage(uint64_t hash, uint32_t stage, const uint32_t* regs, const uint64_t bitmap[4], uint64_t frame);
// NoteShadowMap with a view.
void soft_bound(uint32_t stage, uint32_t fetch_constant, uint64_t frame);
void soft_values(float out[16]);
void soft_cascades(float out[36]);

// D258: the soft shadow rows of FillSystemConstants with the cvar `alpha_tested` and RB_COLORCONTROL's alpha test.
void fill_soft_rows(bool alpha_test_enable, bool alpha_tested, const float soft[16], float out[16]);

}  // namespace ref_shadows
