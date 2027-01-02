// The colour of the game's own open water on each map, for the sea that goes on past the end of the game's mesh
// (docs/r2d/sky.md, "The sea to the horizon"). The game takes it from the map's own textures. Measured in the game's scene, off
// the coast of each map, without mirror and foam: under a light of 1 (SkyLight::sea). It follows that light in proportion: seven
// hours and weathers from 0.04 to 0.93 gave the same colour within a tenth. And where the sun of the map stands that the game's sea
// glitters under: it is the map's own at every hour, read from what the game gives its sea's shader (c1).
#pragma once

#include <algorithm>
#include <cmath>

namespace bf::render::weather {

struct SeaWater {
  float height, color[3], sun[3];
};

// The map is told by its water's height (native_x_renderer_water_level, metres). Another map's sea has no glitter out there. The Isle of
// Arran is told beside it: it lies as high as Wake Island, with Iwo Jima's water and its own weather's sun (reborn's arran_light.h).
inline const SeaWater& sea_water(float height, bool arran) {
  static constexpr SeaWater kWaters[] = {
      {173.0f, {0.004f, 0.285f, 0.58f}, {-0.807f, 0.574f, 0.142f}},  // Guadalcanal
      {215.0f, {0.004f, 0.292f, 0.80f}, {-0.816f, 0.574f, 0.072f}},  // Wake Island
      {61.5f, {0.003f, 0.097f, 0.17f}, {0.706f, 0.342f, 0.620f}},    // Coral Sea
      {5.3f, {0.010f, 0.060f, 0.081f}, {-0.857f, 0.148f, 0.495f}},   // Iwo Jima
  };
  static constexpr SeaWater kArran = {215.0f, {0.010f, 0.060f, 0.081f}, {-0.828f, 0.292f, 0.478f}};
  static constexpr SeaWater kOther = {0.0f, {0.005f, 0.18f, 0.35f}, {0.0f, 0.0f, 0.0f}};
  if (arran) return kArran;
  for (const SeaWater& of : kWaters)
    if (std::fabs(of.height - height) < 0.5f) return of;
  return kOther;
}

// The map's painted sun against the hour's light: 1 while both stand within 20 degrees of each other, 0 from 45 on.
inline float painted_sun_stands(const float* painted, const float* hour) {
  const float dot = painted[0] * hour[0] + painted[1] * hour[1] + painted[2] * hour[2];
  const float length = std::sqrt((painted[0] * painted[0] + painted[1] * painted[1] + painted[2] * painted[2]) *
                                 (hour[0] * hour[0] + hour[1] * hour[1] + hour[2] * hour[2]));
  const float t = std::clamp(((length > 1e-6f ? dot / length : 1.0f) - 0.707f) / (0.940f - 0.707f), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}

}  // namespace bf::render::weather
