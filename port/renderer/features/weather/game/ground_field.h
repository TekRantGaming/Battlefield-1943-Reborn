// The ground fog pushed about by what moves in the match, stepped before the fog's pass (D231, D267). NativeXRenderer
// 0.4.8.14's StepGroundFog (renderer.cpp; MIT, Copyright (c) 2026 Gustavo Garcia: LICENSE-NativeXRenderer) round
// WeatherSphere's fluid (../ground_fog.h; NOTICE).
#pragma once

#include <chrono>
#include <cstdint>
#include <vector>

#include "../../api/api.h"
#include "../../sky/sky.h"
#include "../ground_fog.h"

namespace bf::render::weather {

class GroundField {
 public:
  struct Settings {
    bool on = true;        // native_x_renderer_fog_push
    bool wind_fog = false;  // native_x_renderer_wind_fog
  };
  // The field for this frame's fog, put into `in` (ground, ground_amount, ground_flow, ground_origin, ground_size and
  // wind_fog_shift): at most 3 steps of a sixtieth of a second. `in` has the camera, the terrain, the weather and the
  // view's depth. The level's rooms, by day too, stand in the fog and have none inside.
  void step(gfx::IRenderDevice& device, gfx::IDeviceContext& context, const Sky& sky, const Settings& settings,
            Sky::Inputs& in);
  void release();
  uint64_t steps() const { return steps_; }

 private:
  GroundFog fog_;
  int state_ = 0;  // 1 made, -1 cannot be
  std::chrono::steady_clock::time_point last_{};
  double owed_ = 0.0;
  double wind_shift_[2] = {};
  std::vector<api::NightRoom> rooms_;
  uint32_t rooms_version_ = 0;
  uint64_t steps_ = 0;
};

}  // namespace bf::render::weather
