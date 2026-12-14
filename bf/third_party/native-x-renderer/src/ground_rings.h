// SPDX-License-Identifier: MIT OR Apache-2.0
// Copyright (c) 2026 Bryan J. Amrein (ZALIAS™).
//
// NativeXRenderer - rings painted on the ground (D322: Capture the Flag's return zones; SetGroundRings in
// native_x_renderer.h).
//
// The game hands in up to kMaxGroundRings rings each frame (a list not renewed for half a second is dropped). They are
// drawn at the end of the main view's opaque draws (where the grass and the Christmas decorations are drawn, before
// the AO), once per depth partition of the terrain's draws, into the scene's colour, tested against the scene's depth
// in the pixel shader: what stands more than 0.35 m in front of the paint covers it, as it would a mark on the ground
// (the user, 14 Dec 2026: the ring should not draw over objects, "Just the terrain it's on"); the tolerance lets it show
// through the ground's own meshes laid a little over the terrain. Each ring is a band of 128 quads laid on the
// terrain's own heightmap (read in the vertex shader, as the grass and the snowmen read it), or flat at the ring's
// height where the terrain under it is over 1.5 m away (a floor, a roof). Its look is made in the pixel shader: 14
// dashes of a dry brush, four bristle bands across the stroke with ragged, tapered ends, over a faint dark bed.
// GroundRingsDrawn() tells the game whether they were drawn lately (the moment exists only with the AO or the GI on),
// so it can draw its own over the picture instead.
#pragma once

#include <cstdint>
#include <map>
#include <tuple>

#include "Buffer.h"
#include "DeviceContext.h"
#include "PipelineState.h"
#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "ShaderResourceBinding.h"
#include "TextureView.h"

namespace native_x_renderer {

struct TerrainFrame;

class GroundRings {
 public:
  // The rings now (if any were handed in lately) into the scene's colour, with its depth (the AO's moment). True if drawn.
  // The paint is lit as the ground facing up is at `hour` under `weather` (the sky's sun and ambient).
  bool Draw(Diligent::IRenderDevice* device, Diligent::IDeviceContext* context, const TerrainFrame& terrain, double hour,
            float weather, Diligent::ITextureView* color_rtv, Diligent::ITextureView* depth_srv);
  // Any ring to draw now (cheap; the caller skips its target set-up without).
  static bool Any();

 private:
  struct Pass {
    Diligent::RefCntAutoPtr<Diligent::IPipelineState> pso;
    Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> srb;
  };
  bool Start(Diligent::IRenderDevice* device);
  Pass* GetPass(Diligent::TEXTURE_FORMAT color, uint32_t samples);

  bool tried_ = false, ready_ = false;
  Diligent::IRenderDevice* device_ = nullptr;
  Diligent::RefCntAutoPtr<Diligent::IShader> vs_, ps_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> constants_;
  std::map<std::tuple<int, int>, Pass> passes_;
};

}  // namespace native_x_renderer
