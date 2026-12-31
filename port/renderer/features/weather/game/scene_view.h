// The scene as the frame's draws show it: its targets, the terrain's camera, the game's own light. A listener of the
// features' frame (../../game/frame.h).
//
// NativeXRenderer 0.4.8.14 takes the same from the same draws: g_scene_color and g_scene_depth (ExecuteDraw), its
// CaptureTerrain, and the light's direction in ApplyOutdoorLight (draw.cpp; MIT, Copyright (c) 2026 Gustavo Garcia:
// LICENSE-NativeXRenderer). Where the track core plans it for every feature (docs/r2d/core.md, H10 and H12), this file
// goes then.
#pragma once

#include <array>
#include <cstdint>

#include "../../../draw/src/targets.h"
#include "../../game/frame.h"
#include "../gfx/gfx.h"
#include "world.h"

namespace bf::render::weather {

// A camera of the view's draws: clip = row . (world, 1) for the four rows, the viewport it was drawn with (y down from
// the top, as Direct3D has it) and the NDC transform its vertex shaders apply.
struct SceneCamera {
  float wvp[4][4] = {};
  float ndc_scale[3] = {}, ndc_offset[3] = {};
  gfx::Viewport viewport;
  gfx::Rect scissor;
};

// The frame's terrain as its draws had it (NativeXRenderer's TerrainFrame).
struct SceneTerrain : SceneCamera {
  bool valid = false;
  float scale[4] = {}, offset[4] = {}, uv[4] = {};  // c20, c21, c22
  uint8_t depth_compare = 0;  // a VkCompareOp
  bool depth_clamp = false;   // the world's near plane is 21 m; nearer ground is clamped
  features::VertexTextureView height;
  uint32_t height_words[6] = {};  // its fetch constant
  uint32_t height_size = 0;
  bool height_unorm = false;  // the guest's k_16: the host texture holds its bits as R16_FLOAT
  uint64_t vertex_shader = 0;
  uint32_t draws = 0;
  // The depth partitions: the game draws the ground with one projection and depth range up to 7.5 m, others further
  // away. What is drawn on the ground is drawn once in each.
  struct Partition : SceneCamera {
    uint32_t draws = 0;
  };
  std::array<Partition, 4> partitions;
  uint32_t partition_count = 0;
};

// How a heightmap's texels are read: as they are (0), or a k_16's bits held by an R16_FLOAT (1) or an R16_SNORM (2).
float height_decode(const SceneTerrain& terrain);

// The row of a shader's outdoor light constants (../light_constants.inc); 255: the shader has none.
struct LightConstants {
  uint64_t hash;
  uint8_t pixel;
  uint8_t direction, hemisphere, top, bottom, key, specular, camera, shadow, envmap;
};
const LightConstants* light_constants(uint64_t shader_hash, bool pixel);

class SceneView {
 public:
  // After every draw our layer drew.
  void drawn(const features::DrawInfo& info, const features::DrawPoints& points);
  // The main view reached its end, or the frame did.
  void view_end();
  void present();

  // The scene's targets this frame, null before the first draw into one and after the view's end.
  const draw::GuestSurface* color() const { return color_.object ? &color_ : nullptr; }
  const draw::GuestSurface* depth() const { return depth_.object ? &depth_ : nullptr; }
  // The terrain of the view so far, until take_terrain empties it (at the end of the opaque draws).
  const SceneTerrain& terrain() const { return terrain_; }
  void reset_terrain();
  // Its last direction; kept between frames.
  const GameLight& light() const { return light_; }

  struct Counts {
    uint64_t terrain_frames = 0, light_frames = 0, frames = 0;
  };
  const Counts& counts() const { return counts_; }

 private:
  void capture_terrain(const features::DrawInfo& info);

  draw::GuestSurface color_, depth_;
  SceneTerrain terrain_;
  GameLight light_;
  bool light_now_ = false;  // taken this frame
  bool terrain_now_ = false;
  Counts counts_;
};

}  // namespace bf::render::weather
