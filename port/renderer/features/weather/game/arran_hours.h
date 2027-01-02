// The hour's light on the Isle of Arran under the sky of our own (docs/r2d/sky.md, "The hours on the Isle of Arran"). No game call.
//
// The light of an hour is a share of the level's own light, and this level is lit for a late afternoon (arran_light.h of the
// layer): a low yellow sun, and little light from a grey sky. So the high sun of noon made the rocks a glaring yellow, the
// evening's warm sun was warm twice, and the land stayed brown by night under a blue sky. Here the hours start from a plain day
// instead, Wake Island's. The level's own weather, without our sky, is not touched.
#pragma once

#include <algorithm>

#include "effect_light.h"

namespace bf::render::weather {

// 0 up to `from`, 1 from `to` on, smooth between them.
inline float between(float from, float to, float x) {
  const float t = std::clamp((x - from) / (to - from), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

// How much of it is night: none as long as the sun stands 6 degrees over the sea, all of it from 3 degrees under it.
inline float arran_night(float sun_elevation) { return 1.0f - between(-3.0f, 6.0f, sun_elevation); }

inline void arran_hours(SkyLight& at) {
  // The sea has its own colours and takes only the hour's brightness: this one, not what the land gets below.
  if (at.sea < 0.0f) {
    at.sea = std::clamp(0.2126f * at.key[0] + 0.7152f * at.key[1] + 0.0722f * at.key[2], 0.0f, 1.0f);
  }
  // Wake Island's light as shares of this level's. Its sun is 6 times (1, 0.987, 0.929), from above come 0.937 1.359 1.494 and from
  // below 0.204 0.210 0.162; here they are 6.5 times (0.92, 0.74, 0.44), 0.58 0.58 0.56 and 0.30 0.27 0.20.
  constexpr float kSun[3] = {1.003f, 1.231f, 1.949f}, kSky[3] = {1.616f, 2.343f, 2.668f}, kGround[3] = {0.680f, 0.778f, 0.812f};
  // The land's pictures are bright, for a sun of 17 degrees: a high one gives less. And the eye sees the night bluer than it is.
  constexpr float kMoon[3] = {0.80f, 0.97f, 1.25f};
  const float high = between(17.0f, 40.0f, at.sun_elevation), night = arran_night(at.sun_elevation);
  const float sun = 1.0f - 0.4f * high + 0.5f * night, sky = 1.0f - 0.3f * high - 0.1f * night, plain = 1.0f - 0.4f * high;
  for (int i = 0; i < 3; ++i) {
    const float moon = 1.0f + (kMoon[i] - 1.0f) * night;
    at.key[i] *= sun * moon * kSun[i];
    at.sky[i] *= sky * moon * (1.0f + (kSky[i] - 1.0f) * plain);
    at.ground[i] *= sky * moon * (1.0f + (kGround[i] - 1.0f) * plain);
  }
}

// What smoke, dust and mist there take beside their one factor (effect_light.h): the land's light at every hour, and by night less
// than half of it. Mist is white. With the level's own sun it shone in the dark, five times as bright as the land under it.
inline EffectLight arran_effects(const SkyLight& at) {
  EffectLight out;
  const float factor = effect_factor(at.key[0], at.sky[0]);
  if (factor < 1e-3f) return out;
  const float by = (1.0f - 0.55f * arran_night(at.sun_elevation)) / factor;
  for (int i = 0; i < 3; ++i) out.sun[i] = at.key[i] * by, out.sky[i] = at.sky[i] * by, out.ground[i] = at.ground[i] * by;
  return out;
}

}  // namespace bf::render::weather
