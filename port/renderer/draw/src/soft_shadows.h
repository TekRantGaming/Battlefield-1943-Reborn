// The sun's soft shadows on the native draw (task T-0223, row 12 of docs/renderer-parity.md): NativeXRenderer's D197
// and D258. Written from NativeXRenderer 0.4.8.7's shadows.cpp (UpdateSoftShadows) and draw.cpp (the cascades of
// ApplyOutdoorLight, NoteShadowMap, the soft shadow rows of FillSystemConstants); NativeXRenderer is MIT, Copyright (c)
// 2026 Gustavo Garcia.
//
// The prepared shaders were translated with the soft filter on the shadow map's fetch constant (translator_config.h,
// soft_shadow_fetch_constant: 0 for Battlefield 1943). The filter reads SystemConstants::soft_shadow: all 0 is the
// game's own edge, one texel of its map wide. With soft shadows on, NativeXRenderer fills it once a frame from the three
// cascades' transforms of the sun's shadow map, as a draw that receives shadows got them:
//
// - The vertex shader of a draw that the light table lists with outdoorLightShadowTransform0 (light_shaders.inc,
//   written by test/light_list.py from NativeXRenderer's bf_lights.inc) holds the three cascades' transforms, three
//   rows each, at that float constant, +4 and +8. They are kept as the draw's own.
// - Its pixel shader, listed with cameraPos, tells where the camera is. When the camera is not at 0 (the first person
//   weapon's draws are in a space of their own with the camera at 0) and no shadow map was noted this frame, the kept
//   transforms become the frame's cascades, and the numbers are worked out again (UpdateSoftShadows).
// - The next pixel shader that binds fetch constant 0 (the shadow map, outdoorLightShadowmapTexture, in every shader
//   that has it) notes the map for the frame: no more cascades are taken until the next frame.
//
// NativeXRenderer runs these steps in ApplyOutdoorLight for each stage with float constants, after the draw's system
// constants were filled (FillSystemConstants), so a draw that takes the cascades still draws with the numbers of
// before. HostDraws keeps that order.
//
// Not here: the turn of the shadows to the sky's sun (shadow_turn_, D218, D239), which is on only with the sky of
// Reborn's own (NativeXRenderer's SetOutdoorLight with a turn), the sky task's (T-0217); and NativeXRenderer's
// developer aids NXR_SOFT_SHADOW (other numbers) and NXR_SOFT_SHADOW_AB (off and on by turns).
//
// Plain C++20, no Vulkan. Threads: one thread at a time.
#pragma once
#include <algorithm>
#include <cstdint>
#include <iterator>

#include "lifted_ground.h"

namespace bf::render::draw {

struct LightShader {
  uint64_t hash;
  uint8_t pixel;   // 1 a pixel shader, 0 a vertex shader
  uint8_t camera;  // the float constant of cameraPos; 255: none
  uint8_t shadow;  // the float constant of outdoorLightShadowTransform0 (three rows; +4 and +8); 255: none
};

inline constexpr LightShader kLightShaders[] = {
#include "light_shaders.inc"
};

// NativeXRenderer's lookup in its light table: the first row of the hash, and whether it is of this stage (0 vertex,
// 1 pixel). Null when the hash is not listed for the stage.
inline const LightShader* light_shader(uint64_t hash, uint32_t stage) {
  hash = own_program(hash);
  const LightShader* end = std::end(kLightShaders);
  const LightShader* it = std::lower_bound(std::begin(kLightShaders), end, hash,
                                           [](const LightShader& a, uint64_t h) { return a.hash < h; });
  return it != end && it->hash == hash && it->pixel == stage ? it : nullptr;
}

// native_x_renderer_soft_shadows: "off" (and any other text), "soft", "softer". Taken at once.
enum class SoftShadowMode : uint8_t { kOff, kSoft, kSofter };
SoftShadowMode soft_shadow_mode(const char* setting);
const char* soft_shadow_mode_name(SoftShadowMode mode);

// The light's penumbra per metre between a blocker and the receiver, and the other numbers of UpdateSoftShadows
// (shadows.cpp): the sun's disc, 0.53 degrees across, and "softer" twice that; blockers searched to 40 m above the
// receiver; the slope bias of a receiver 63 degrees from facing the light; the radius between 1.5 and 24 texels.
inline constexpr float kSoftPenumbra = 0.0093f, kSofterPenumbra = 0.0186f;
inline constexpr float kSoftFarthest = 40.0f, kSoftSlope = 2.0f, kSoftSmallestTexels = 1.5f, kSoftLargestTexels = 24.0f;

class SoftShadows {
 public:
  // The fetch constant the prepared shaders' soft filter reads (the set's soft_shadow_fetch_constant); UINT32_MAX: the
  // shaders have no soft filter, and the numbers stay 0 (NativeXRenderer's Profile::soft_shadow_fetch_constant).
  void set_fetch_constant(uint32_t fetch_constant) { fetch_constant_ = fetch_constant; }
  uint32_t fetch_constant() const { return fetch_constant_; }
  // The setting. It takes effect at the next cascades taken, as NativeXRenderer reads its cvar there.
  void set_mode(SoftShadowMode mode) { mode_ = mode; }
  SoftShadowMode mode() const { return mode_; }

  // One stage of a draw that has float constants (NativeXRenderer's ApplyOutdoorLight calls for that stage). `hash`:
  // the stage's shader; `constants`: its 256 float constants as the register file holds them, four words each;
  // `bitmap`: the float constants the shader reads (ShaderAnalysis::float_bitmap); `frame`: the frames presented.
  void stage(uint64_t hash, uint32_t stage, const uint32_t* constants, const uint64_t (&bitmap)[4], uint64_t frame) {
    if (!stage) vertex_stage();
    if (const LightShader* row = light_shader(hash, stage)) listed(*row, stage, constants, bitmap, frame);
  }
  // Its two parts, for a caller that knows the shader's row of the light table: every vertex shader with float
  // constants, and then a listed shader of either stage.
  void vertex_stage() { draw_shadow_valid_ = false; }
  void listed(const LightShader& row, uint32_t stage, const uint32_t* constants, const uint64_t (&bitmap)[4],
              uint64_t frame);
  // A texture binding of a draw's stage after its constants (NativeXRenderer's NoteShadowMap): fetch constant 0 of the
  // pixel stage notes the shadow map for this frame, when cascades were just taken.
  void bound(uint32_t stage, uint32_t fetch_constant, uint64_t frame);

  // The numbers for SystemConstants::soft_shadow: rows 0 and 1 the three cascades' depth units per uv unit and per
  // metre, with 1 and the penumbra in their fourth column; row 2 the farthest blocker, the slope, the smallest and the
  // largest radius. All 0 with soft shadows off, before any cascades, or without a soft filter.
  const float (&values() const)[4][4] { return values_; }
  // How often they changed, for a caller that keeps a copy.
  uint64_t changes() const { return changes_; }
  // The frame's cascades as last taken (x and y within -0.5 to 0.5 inside a cascade, z the depth compared).
  const float (&cascades() const)[3][3][4] { return cascades_; }

  struct Stats {
    uint64_t taken = 0;    // cascades taken (each worked the numbers out again)
    uint64_t noted = 0;    // shadow maps noted
    uint64_t updates = 0;  // of the taken, those that gave numbers (soft shadows on, the cascades valid)
  };
  const Stats& stats() const { return stats_; }

 private:
  void update();  // NativeXRenderer's UpdateSoftShadows

  uint32_t fetch_constant_ = UINT32_MAX;
  SoftShadowMode mode_ = SoftShadowMode::kOff;
  float draw_shadow_[3][3][4] = {};  // the last vertex shader's transforms (NativeXRenderer's draw_shadow_)
  uint64_t draw_shadow_number_ = 0;  // one more each time they are others
  bool draw_shadow_valid_ = false;
  float cascades_[3][3][4] = {};     // shadow_map_.cascades
  uint64_t map_frame_ = ~uint64_t(0);  // shadow_map_.frame: the frame the map was last noted in
  bool pending_ = false;             // shadow_map_pending_
  float values_[4][4] = {};          // soft_shadow_
  uint64_t changes_ = 0;             // of values_
  // What values_ was made for, beside cascades_.
  bool made_ = false;
  SoftShadowMode made_mode_ = SoftShadowMode::kOff;
  uint32_t made_fetch_ = UINT32_MAX;
  uint64_t taken_ = 0;  // draw_shadow_number_ of cascades_
  Stats stats_;
};

}  // namespace bf::render::draw
