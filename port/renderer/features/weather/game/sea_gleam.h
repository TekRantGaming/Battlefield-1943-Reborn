// How much of the sun's gleam the sea shows (docs/r2d/sky.md, "The golden sea in a storm"). No game call.
//
// NativeXRenderer 0.4.8.14 gives all of the sea's light one factor: on a clear day the hour's sun (its decision D245, the
// sea as the game lights it), and under clouds 0.55 of what they leave of the sun with 0.45 of what they leave of the
// sky's light (D295), because with the sun's part alone the sea went black. That holds for the water, which the whole sky
// lights. The gleam is the sun's mirror image and nothing else: in a full storm, which lets less than 0.01 of the sun
// through, it kept 0.4 to 0.5 of its strength, and a swimmer looked over a golden sea under a black sky.
#pragma once

#include <algorithm>
#include <cstdlib>

#include "../../sky/sea_water.h"
#include "../../sky/sky.h"

namespace bf::render::weather {

// The gleam's factor at an hour under the light `at` (SkyLightUnderClouds): what comes through the clouds of the sun, and
// never more than the original's one factor or than the land's sun has. The original's own as long as the clouds leave the
// sun whole. Under 0 when the sea has no factor of its own, at night and with no sky drawn: the gleam then goes with the
// sea's other light, as in the original.
inline float sea_gleam(const SkyLight& at, double hour) {
  if (at.sea < 0.0f) return -1.0f;
  const auto bright = [](const SkyLight& l) {
    return std::clamp(0.2126f * l.key[0] + 0.7152f * l.key[1] + 0.0722f * l.key[2], 0.0f, 1.0f);
  };
  return std::min({at.sea, bright(at), bright(SkyLightAt(hour)) * SunThroughClouds(hour)});
}

// On; BF_SEA_HOUR_SUN=0 is the way back. The game's sea has the map's painted sun in it, and Reborn kept that by its D245, so at dawn and
// by night the sea glitters under a sun that is not there. The shader has one direction for its gleam and its colour: with the hour's
// put in, the water lost its blue at dawn. So the gleam goes out as the hour's sun or moon stands away from the painted one.
inline bool sea_hour_sun() {
  static const bool on = [] {
    const char* v = std::getenv("BF_SEA_HOUR_SUN");
    return !(v && *v == '0');
  }();
  return on;
}

}  // namespace bf::render::weather
