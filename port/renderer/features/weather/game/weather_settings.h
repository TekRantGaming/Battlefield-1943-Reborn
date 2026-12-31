// The settings of a frame of the sky, the weather and the night. Who attaches the feature fills them (weather_frame.h,
// ReadSettings); the names are native_x_renderer_<name>'s.
#pragma once

#include <cstdint>

#include "world.h"

namespace bf::render::weather {

struct WeatherSettings {
  World::Settings world;
#define WEATHER_SETTING(type, name, value) type name = value;
#include "weather_settings.inc"
#undef WEATHER_SETTING
  // Ours, from two settings that a weak PC has: the clouds' half a frame (Potato and Low) or the occlusion in half of the
  // size (Medium). The lying snow is then drawn in half of the pixels (docs/r2d/sky.md).
  bool half_snow = false;
};

}  // namespace bf::render::weather
