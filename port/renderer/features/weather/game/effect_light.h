// What smoke, dust, spray and a swimmer's splash take of the sun and of the sky's light under clouds (docs/r2d/sky.md, "The
// golden sea in a storm"). No game call.
//
// NativeXRenderer 0.4.8.14 gives an effect one factor for its whole colour, 0.35 of the land's share of the sun with 0.65 of
// its share of the sky's light, and against our sky up to 1.8 times that (D672). The effect's shaders light it by the game's
// own sun and sky, which stand in none of its tables. So in a full storm, where the land has 0.15 of the sun, a splash had
// all of the clear day's: the sea round a swimmer was golden under a black sky.
#pragma once

#include <algorithm>

#include "../../sky/sky.h"

namespace bf::render::weather {

// The original's one factor for an effect's colour, of a channel.
inline float effect_factor(float key, float sky) { return std::clamp(0.35f * key + 0.65f * sky, 0.0f, 1.5f); }

struct EffectLight {
  float sun[3] = {1.0f, 1.0f, 1.0f}, sky[3] = {1.0f, 1.0f, 1.0f}, ground[3] = {1.0f, 1.0f, 1.0f};
};

// Beside that factor, for the sun's, the sky's and the ground's light of an effect: the more the clouds take of the sun, the
// more of it is as the land has it. All 1, the original's picture, as long as the clouds leave the sun whole, and by night.
inline EffectLight effect_light(const SkyLight& at, double hour) {
  EffectLight out;
  const float taken = at.sea < 0.0f ? 0.0f : 1.0f - SunThroughClouds(hour);
  // (The colour's first value is the effect's brightness, so the first channel's factor counts for all three.)
  const float factor = effect_factor(at.key[0], at.sky[0]);
  if (!(taken > 0.0f) || factor < 1e-3f) return out;
  for (int i = 0; i < 3; ++i) {
    out.sun[i] = 1.0f + (std::min(at.key[i] / factor, 1.0f) - 1.0f) * taken;
    out.sky[i] = 1.0f + (at.sky[i] / factor - 1.0f) * taken;
    out.ground[i] = 1.0f + (at.ground[i] / factor - 1.0f) * taken;
  }
  return out;
}

}  // namespace bf::render::weather
