// SPDX-License-Identifier: MIT OR Apache-2.0
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS(TM)). See LICENSE-WeatherSphere and NOTICE in this folder.
//
// The sun's rays (D279). 0.4.8.14's sun_rays.h of its Diligent backend, changed to draw with our own GPU layer
// (../weather/gfx); the developer's views are taken out.
//
// Shafts of light from the sun round whatever stands before it: palms, buildings, clouds, the first person weapon.
// A pass over the finished view, before the game's own bloom and composite (so its bloom takes the rays too):
//   - at half size, the sky's light near the sun where nothing hides it: a texel counts by its share of sky (the
//     view's depth and the world's from before the first person weapon, four samples) and by how near the sun it is
//     on the screen, and gives its own colour (the view is in floating point here: the rays are as bright as the sky
//     they come from). Clouds are in the picture already: a thick one before the sun is dark and gives little, a gap
//     in them gives its shaft;
//   - that is smeared away from the sun in three passes of eight taps, each an eighth as long as the one before (512
//     places along the ray), fading with the distance; the first takes its taps in threes, for softer sides (`soft`);
//   - the result is added to the view as light in the air, less over what is near the eye.
// Nothing is drawn while the sun is behind the camera, far off the screen, down, or behind an overcast.

#pragma once

#include <cstdint>

#include "../weather/gfx/gfx.h"

namespace bf::render::weather {

class SunRays {
 public:
  struct Inputs {
    gfx::ITexture* color = nullptr;  // the view's colour: the rays are laid over it
    uint32_t width = 0, height = 0;       // the view's part of the colour, in its pixels
    // The view's depth at its end (Battlefield 1943: 0.1 / metres, 0 the sky) and the world's from before the first
    // person weapon (null without one), each with the share of its texture the view covers.
    gfx::ITextureView* depth = nullptr;
    float depth_uv[2] = {1.0f, 1.0f};
    gfx::ITextureView* world = nullptr;
    float world_uv[2] = {1.0f, 1.0f};
    float sun[2] = {0.5f, 0.5f};  // the sun in the view, 0 to 1 from its top left (it may lie outside)
    float strength = 0.0f;        // 0 none
    float tint[3] = {1.0f, 1.0f, 1.0f};
    float disc = 0.0f;  // over the light's own disc of this radius (a share of the height) a quarter of the rays; 0 all
    // D282: the lens's flare from the sun (0 none): as strong as the sun's disc shows through what is before it.
    // With `strength` 0 the flare alone is drawn (the mask, not smeared).
    float flare = 0.0f;
    // D284: the sun's disc's own brightness in the view (the colour's units; 0 not known): the sky's light counts by
    // how near to it it comes, so the shafts stand out from the glow.
    float bright = 0.0f;
    // How far the sides of a ray go apart up to its end, as a share of the way to the sun there (ours: shaders.py,
    // SOFT_RAYS). 0: as sharp far off as at the edge that throws it, as WeatherSphere has it.
    float soft = 0.0f;
  };
  bool Load(gfx::IRenderDevice* device);
  bool Apply(gfx::IDeviceContext* context, const Inputs& in);

 private:
  gfx::IRenderDevice* device_ = nullptr;
  struct Pass {
    gfx::RefCntAutoPtr<gfx::IPipelineState> pso;
    gfx::RefCntAutoPtr<gfx::IShaderResourceBinding> srb;
  };
  gfx::RefCntAutoPtr<gfx::IShader> vs_, composite_ps_;
  Pass mask_, smear_;
  Pass composite_;  // made for the colour's format
  gfx::RefCntAutoPtr<gfx::IBuffer> constants_;
  gfx::RefCntAutoPtr<gfx::ITexture> a_, b_;  // half the view's size
  gfx::TEXTURE_FORMAT format_ = gfx::TEX_FORMAT_UNKNOWN;
  bool failed_ = false, said_ = false;
};

}  // namespace bf::render::weather
