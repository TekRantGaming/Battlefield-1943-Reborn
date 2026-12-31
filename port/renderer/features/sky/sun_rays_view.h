// What the sun's rays are drawn from in a frame: where the sun stands in the view, how strong the rays are and their
// colour (NativeXRenderer 0.4.8.14's renderer.cpp, ApplySunRays; MIT, Copyright (c) 2026 Gustavo Garcia:
// LICENSE-NativeXRenderer).
#pragma once

#include "../weather/gfx/gfx.h"
#include "sun_rays.h"

namespace bf::render::weather {

// The view's 0 to 1 coordinate, times to_u and to_v, to NDC: ndc = uv * out.xy + out.zw. `view_width` and
// `view_height`: the view's part of the target. False when the viewport or the transform has no size.
bool view_to_ndc(float out[4], float to_u, float to_v, float view_width, float view_height, const gfx::Viewport& viewport,
                 const float ndc_scale[3], const float ndc_offset[3]);

struct SunRaysView {
  int mode = 1;       // native_x_renderer_sun_rays: 0 none
  bool flare = true;  // native_x_renderer_sun_flare
  float weather = 0.0f;
  // A day and night of our own: the hour's sun or moon. Else the game's own light.
  bool day_night = false;
  double hour = 16.0;
  float noon_azimuth = 135.0f;
  bool light_known = false;
  float light[3] = {0.0f, 1.0f, 0.0f};
  float disc_light = 0.0f;  // Sky::SunDiscLight, while our own sky is drawn
  // The view's camera.
  const float (*wvp)[4] = nullptr;  // clip = row . (world, 1)
  gfx::Viewport viewport;
  float ndc_scale[3] = {}, ndc_offset[3] = {};
  float view_width = 0.0f, view_height = 0.0f;  // the view's part of the scene's targets
};

// Fills the light's part of `in` (sun, strength, tint, disc, flare, bright). False: nothing to draw.
bool sun_rays_light(const SunRaysView& view, SunRays::Inputs& in);

}  // namespace bf::render::weather
