// Rings painted on the ground (docs/r2d/hud.md): Capture the Flag's zones where a flag comes back. The game hands in up
// to four each frame.
//
// A ring is a band of 128 quads on the terrain's heightmap, read in the vertex shader, or flat at the ring's height
// where the terrain lies over 1.5 m away from it (a floor, a roof). The pixel shader paints it: 14 dashes of a dry brush
// of four bristle bands over a faint dark bed. It reads the scene's depth: what stands more than 0.35 m in front of the
// paint covers it.
//
// From NativeXRenderer 0.4.8.12 (ground_rings.cpp, its D322 and D906): SPDX-License-Identifier: MIT OR Apache-2.0,
// Copyright (c) 2026 Bryan J. Amrein (ZALIAS). Taken under the MIT licence; its shaders are in rings_spirv.inc.
#pragma once

#include "../api/api.h"
#include "marks.h"

namespace bf::render::features::ground {

class Rings {
 public:
  // Into the scene's colour. False when nothing was drawn.
  bool draw(gfx::IRenderDevice& device, gfx::IDeviceContext& context, const Scene& scene,
            std::span<const api::GroundRing> rings);
  void release();
  // Makes the pipeline for such a scene as draw() does: for a worker, long before (backend/pool.h).
  static void rehearse(gfx::IRenderDevice& device, const Into& into);

 private:
  bool programs(gfx::IRenderDevice& device);
  bool start(gfx::IRenderDevice& device);
  bool pipeline_for(gfx::IRenderDevice& device, const Into& into);

  bool tried_ = false, ready_ = false;
  gfx::RefCntAutoPtr<gfx::IShader> vertex_, pixel_;
  gfx::RefCntAutoPtr<gfx::IBuffer> constants_;
  Into into_;
  gfx::RefCntAutoPtr<gfx::IPipelineState> pipeline_;
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> binding_;
};

}  // namespace bf::render::features::ground
