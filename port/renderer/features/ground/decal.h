// A drawing in the ground (docs/r2d/hud.md): the one in the sand of Wake Island's east beach. The game gives a mesh over
// the ground and a texture of the drawn sand's shape: the surface's normal (red along u, green along v), how much darker
// the turned up sand is (blue) and how strongly it counts (alpha).
//
// It changes only the light on what the game drew there: the colour is multiplied by the light the drawn surface gets
// from the sun and the sky over what flat ground gets, less the sun's part where the game's shadow map has something in
// front of it. So the sand keeps its colour and the grooves are light and shade at each hour. The mesh lies on the
// heightmap the terrain is drawn with, 4 cm above it, and the drawing fades out with the distance.
//
// From NativeXRenderer 0.4.8.12 (ground_decal.cpp): MIT, Copyright (c) 2026 Gustavo Garcia; its shaders are in
// decal_spirv.inc.
#pragma once

#include "../api/api.h"
#include "marks.h"

namespace bf::render::features::ground {

class Decal {
 public:
  // Another drawing, or none. What was made of the last one goes.
  void set(api::GroundDecalSet drawing);
  bool any() const { return !drawing_.vertices.empty() && !drawing_.rgba.empty(); }
  // A circle round it on the map (x and z), and the distance it is gone from.
  struct Reach {
    float middle[2] = {}, radius = 0.0f, fade_to = 0.0f;
  };
  const Reach& reach() const { return reach_; }
  // Into the scene's colour, behind the scene's depth, which it does not write. False when nothing was drawn.
  bool draw(gfx::IRenderDevice& device, gfx::IDeviceContext& context, const Scene& scene);
  void release();
  // Makes the pipeline for such a scene as draw() does: for a worker, long before (backend/pool.h).
  static void rehearse(gfx::IRenderDevice& device, const Into& into);

 private:
  bool programs(gfx::IRenderDevice& device);
  bool start(gfx::IRenderDevice& device);
  bool make(gfx::IRenderDevice& device);
  bool pipeline_for(gfx::IRenderDevice& device, const Into& into);

  api::GroundDecalSet drawing_;
  Reach reach_;
  bool made_ = false;  // of drawing_
  uint32_t vertices_ = 0;
  gfx::RefCntAutoPtr<gfx::ITexture> texture_;
  gfx::RefCntAutoPtr<gfx::IBuffer> mesh_;

  bool tried_ = false, ready_ = false;
  gfx::RefCntAutoPtr<gfx::IShader> vertex_, pixel_;
  gfx::RefCntAutoPtr<gfx::IBuffer> constants_;
  gfx::RefCntAutoPtr<gfx::ITexture> nothing_;  // for the heightmap and the shadow map while there is none
  Into into_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> pipeline_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> binding_;
};

// The drawing's texture made smaller by half until one texel is left, each texel the mean of four.
std::vector<std::vector<uint8_t>> halvings(std::vector<uint8_t> rgba, uint32_t width, uint32_t height);

}  // namespace bf::render::features::ground
