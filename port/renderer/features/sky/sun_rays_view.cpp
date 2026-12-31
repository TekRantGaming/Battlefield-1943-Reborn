// See sun_rays_view.h. From NativeXRenderer 0.4.8.14's renderer.cpp (MIT, Copyright (c) 2026 Gustavo Garcia).
#include "sun_rays_view.h"

#include <algorithm>
#include <cmath>

#include "sky.h"

namespace bf::render::weather {

bool view_to_ndc(float out[4], float to_u, float to_v, float view_width, float view_height, const gfx::Viewport& vp,
                 const float ndc_scale[3], const float ndc_offset[3]) {
  if (!(vp.Width > 0.0f && vp.Height > 0.0f && ndc_scale[0] != 0.0f && ndc_scale[1] != 0.0f)) return false;
  out[0] = to_u * view_width * 2.0f / (vp.Width * ndc_scale[0]);
  out[1] = -to_v * view_height * 2.0f / (vp.Height * ndc_scale[1]);
  out[2] = (-vp.TopLeftX * 2.0f / vp.Width - 1.0f - ndc_offset[0]) / ndc_scale[0];
  out[3] = (vp.TopLeftY * 2.0f / vp.Height + 1.0f - ndc_offset[1]) / ndc_scale[1];
  return true;
}

bool sun_rays_light(const SunRaysView& view, SunRays::Inputs& in) {
  if ((view.mode <= 0 && !view.flare) || !view.wvp) return false;
  auto fade = [](float x) { return 1.0f - x * x * (3.0f - 2.0f * x); };
  float to_sun[3] = {0.0f, 1.0f, 0.0f}, tint[3] = {1.0f, 0.96f, 0.88f};
  float strength = view.mode > 0 ? 0.95f : 0.0f;
  float flare = view.flare ? 1.0f : 0.0f;
  bool moon = false;
  if (view.day_night) {
    const SkyLight at = SkyLightAt(view.hour, view.weather);
    const float rad = 3.14159265f / 180.0f;
    const float el = at.sun_elevation * rad, az = (view.noon_azimuth - at.sun_turn) * rad;
    to_sun[0] = std::cos(el) * std::sin(az), to_sun[1] = std::sin(el), to_sun[2] = std::cos(el) * std::cos(az);
    if (at.sun_elevation > -3.0f) {
      // Fading as the sun goes down, in the colour of its light.
      strength *= std::clamp((at.sun_elevation + 2.0f) / 6.0f, 0.0f, 1.0f);
      flare *= std::clamp((at.sun_elevation + 1.0f) / 4.0f, 0.0f, 1.0f);
      const float most = std::max({at.key[0], at.key[1], at.key[2], 1e-3f});
      for (int i = 0; i < 3; ++i) tint[i] = 0.35f + 0.65f * at.key[i] / most;
    } else {
      // The moon stands across from the sun.
      moon = true;
      flare = 0.0f;
      for (float& v : to_sun) v = -v;
      strength = 0.65f * std::clamp((-at.sun_elevation - 4.0f) / 8.0f, 0.0f, 1.0f);
      if (SkyDated()) {  // D662: from the moon where it is, none once it has set, less from a thin one
        float power = 1.0f;
        NightLightFrom(view.hour, to_sun, power);
        strength *= std::clamp((power - 0.45f) / 0.55f, 0.0f, 1.0f);
      }
      tint[0] = 0.72f, tint[1] = 0.84f, tint[2] = 1.0f;
    }
  } else {
    if (!view.light_known) return false;
    const float* d = view.light;
    const float length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (!(length > 1e-3f)) return false;
    for (int i = 0; i < 3; ++i) to_sun[i] = d[i] / length;
  }
  // None behind an overcast.
  const float cover = std::clamp((view.weather - 0.4f) / 0.45f, 0.0f, 1.0f);
  strength *= fade(cover);
  flare *= fade(cover);
  // Where it stands in the view.
  float clip[3] = {};
  for (int i = 0; i < 3; ++i) {
    clip[0] += view.wvp[0][i] * to_sun[i], clip[1] += view.wvp[1][i] * to_sun[i], clip[2] += view.wvp[3][i] * to_sun[i];
  }
  float to_ndc[4];
  if (!(clip[2] > 1e-4f) ||
      !view_to_ndc(to_ndc, 1.0f, 1.0f, view.view_width, view.view_height, view.viewport, view.ndc_scale,
                   view.ndc_offset) ||
      to_ndc[0] == 0.0f || to_ndc[1] == 0.0f) {
    return false;
  }
  in.sun[0] = (clip[0] / clip[2] - to_ndc[2]) / to_ndc[0];
  in.sun[1] = (clip[1] / clip[2] - to_ndc[3]) / to_ndc[1];
  // Fading as it leaves the view, none from half a view outside.
  const float off = std::max({std::abs(in.sun[0] - 0.5f) - 0.5f, std::abs(in.sun[1] - 0.5f) - 0.5f, 0.0f});
  strength *= fade(std::clamp(off / 0.5f, 0.0f, 1.0f));
  if (strength <= 0.003f && flare <= 0.003f) return false;
  in.strength = strength;
  in.flare = flare > 0.003f ? flare : 0.0f;
  in.disc = moon ? 0.03f : 0.0f;
  for (int i = 0; i < 3; ++i) in.tint[i] = tint[i];
  in.bright = !moon && view.day_night ? view.disc_light : 0.0f;
  return true;
}

}  // namespace bf::render::weather
