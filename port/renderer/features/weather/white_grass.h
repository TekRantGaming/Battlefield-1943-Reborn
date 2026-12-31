// The pass that makes a copy of a grass texture white, as white as it snows (shaders/snow_grass_ps.frag.glsl).
//
// NativeXRenderer 0.4.8.12's (D428 in its christmas_recolour.cpp; MIT, Copyright (c) 2026 Gustavo Garcia:
// LICENSE-NativeXRenderer).
#pragma once

#include "gfx/gfx.h"

namespace bf::render::weather {

class WhiteGrass {
 public:
  // Draws `from` into the first level of `to` and makes its smaller ones. `to` is RGBA8, or RGBA8 sRGB for a texture
  // that is sampled as sRGB. `white`: 0 (the texture as it is) to 1. False when the pass cannot be made.
  bool draw(gfx::IRenderDevice& device, gfx::IDeviceContext& context, gfx::ITextureView* from, gfx::ITexture* to,
            float white);
  void release();

 private:
  bool make(gfx::IRenderDevice& device);

  int state_ = 0;  // 1 made, -1 cannot be
  gfx::RefCntAutoPtr<gfx::IPipelineState> pipelines_[2];  // into RGBA8, into RGBA8 sRGB
  gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> bindings_[2];
  gfx::RefCntAutoPtr<gfx::IBuffer> constants_;
};

}  // namespace bf::render::weather
