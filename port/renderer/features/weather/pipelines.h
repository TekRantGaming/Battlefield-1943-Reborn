// The pipelines of a match with weather, made by threads at the program's start (gfx/gfx_ahead.cpp): a frame that asked for
// the largest of them first would wait seconds for the driver.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "game/weather_settings.h"
#include "gfx/gfx.h"

namespace bf::render::weather {

struct PipelineList {
  std::vector<std::string> recipes;  // in the order they are made
  size_t first = 0;  // so many of them are what a level's first picture draws with, under the settings asked with
};

// First what a level's first picture draws with, the largest first, then the other whole programs, then the variants
// the common weathers draw with. recipes.py writes the list (pipeline_recipes.inc) from the reports of game tests.
// `beside`: the haze is drawn beside the scene (Sky::Inputs::fog_beside), so its programs are others.
PipelineList pipeline_recipes(const WeatherSettings& settings, bool beside = false);

// What not every match draws, a bit each: what a player can switch off, and the snow on the ground, which comes with the
// cold.
namespace effect {
enum : uint32_t { kSea = 1, kSunRays = 2, kNight = 4, kFalling = 8, kStorm = 16, kCloudMass = 32, kLyingSnow = 64 };
}
uint32_t effects_on(const WeatherSettings& settings);

// An effect may come on after the list was given, in the middle of a match: the player changes a setting, or it snows. Its
// pipelines may not have been begun by then, and no frame of a match is to wait for the driver. So the workers make them
// next, and the frames are drawn without the effect until they are there. (The haze itself leaves out the lying snow
// for so long, Sky::Fog. Here its program is asked for, in a loading screen before the first picture that has snow.)
class LateEffects {
 public:
  void listed(const WeatherSettings& settings, bool beside = false);  // the list was given for these
  void settle(WeatherSettings& settings, gfx::IRenderDevice& device, const gfx::IRenderDevice::ProgramByName& program);

 private:
  uint32_t asked_ = 0, there_ = 0;
  bool beside_ = false;
};

}  // namespace bf::render::weather
