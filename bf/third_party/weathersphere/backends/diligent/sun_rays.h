// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE-MIT, LICENSE-APACHE and NOTICE.
//
// NativeXRenderer - the sun's rays (internal; D279).
//
// Shafts of light from the sun round whatever stands before it: palms, buildings, clouds, the first person weapon.
// A pass over the finished view, before the game's own bloom and composite (so its bloom takes the rays too):
//   - at half size, the sky's light near the sun where nothing hides it: a texel counts by its share of sky (the
//     view's depth and the world's from before the first person weapon, four samples) and by how near the sun it is
//     on the screen, and gives its own colour (the view is in floating point here: the rays are as bright as the sky
//     they come from). Clouds are in the picture already: a thick one before the sun is dark and gives little, a gap
//     in them gives its shaft;
//   - that is smeared away from the sun in three passes of eight taps, each an eighth as long as the one before (512
//     places along the ray), fading with the distance;
//   - the result is added to the view as light in the air, less over what is near the eye.
// Nothing is drawn while the sun is behind the camera, far off the screen, down, or behind an overcast.

#pragma once

#include <cstdint>

#include "Buffer.h"
#include "DeviceContext.h"
#include "PipelineState.h"
#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "Shader.h"
#include "ShaderResourceBinding.h"
#include "Texture.h"

namespace native_x_renderer {

class SunRays {
 public:
  struct Inputs {
    Diligent::ITexture* color = nullptr;  // the view's colour: the rays are laid over it
    uint32_t width = 0, height = 0;       // the view's part of the colour, in its pixels
    // The view's depth at its end (Battlefield 1943: 0.1 / metres, 0 the sky) and the world's from before the first
    // person weapon (null without one), each with the share of its texture the view covers.
    Diligent::ITextureView* depth = nullptr;
    float depth_uv[2] = {1.0f, 1.0f};
    Diligent::ITextureView* world = nullptr;
    float world_uv[2] = {1.0f, 1.0f};
    float sun[2] = {0.5f, 0.5f};  // the sun in the view, 0 to 1 from its top left (it may lie outside)
    float strength = 0.0f;        // 0 none
    float tint[3] = {1.0f, 1.0f, 1.0f};
    float disc = 0.0f;  // over the light's own disc of this radius (a share of the height) a quarter of the rays; 0 all
    int show = 0;  // NXR_SUN_RAYS_SHOW: 1 the half size mask, 2 the rays alone
    // D282: the lens's flare from the sun (0 none): as strong as the sun's disc shows through what is before it.
    // With `strength` 0 the flare alone is drawn (the mask, not smeared).
    float flare = 0.0f;
    // D284: the sun's disc's own brightness in the view (the colour's units; 0 not known): the sky's light counts by
    // how near to it it comes, so the shafts stand out from the glow.
    float bright = 0.0f;
  };
  bool Load(Diligent::IRenderDevice* device);
  bool Apply(Diligent::IDeviceContext* context, const Inputs& in);

 private:
  Diligent::IRenderDevice* device_ = nullptr;
  struct Pass {
    Diligent::RefCntAutoPtr<Diligent::IPipelineState> pso;
    Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> srb;
  };
  Diligent::RefCntAutoPtr<Diligent::IShader> vs_, composite_ps_;
  Pass mask_, smear_;
  Pass composite_;  // made for the colour's format
  Diligent::RefCntAutoPtr<Diligent::IBuffer> constants_;
  Diligent::RefCntAutoPtr<Diligent::ITexture> a_, b_;  // half the view's size
  Diligent::TEXTURE_FORMAT format_ = Diligent::TEX_FORMAT_UNKNOWN;
  bool failed_ = false, said_ = false;
};

// The developer's shader check (aa.cpp's TestUtilityShaders): how many of its shaders failed to compile.
int TestSunRaysShaders();

}  // namespace native_x_renderer
