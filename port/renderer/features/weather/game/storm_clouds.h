// The storm made of the sky's clouds: a fluid round its middle that carries them (D229, D234), stepped once a frame
// after the scene. NativeXRenderer 0.4.8.12's StepStormClouds, StormInputs and StormPatternTexture (renderer.cpp; MIT,
// Copyright (c) 2026 Gustavo Garcia: LICENSE-NativeXRenderer) round WeatherSphere's fluid (../../sky/fluid.h; NOTICE).
#pragma once

#include <chrono>
#include <cstdint>

#include "../../sky/fluid.h"
#include "../../sky/sky.h"
#include "world.h"

namespace bf::render::weather {

class StormClouds {
 public:
  // `wanted`: our sky is drawn and native_x_renderer_fluid_storm is on.
  void step(gfx::IRenderDevice& device, gfx::IDeviceContext& context, const Sky& sky, const api::WorldState& world,
            bool wanted);
  // No storm of ours: the next one starts afresh.
  void rest() {
    on_ = seeded_ = false;
    c_[0] = 0.0f;
  }
  // The storm's part of the sky's inputs, with the fluid's while it runs.
  void give(const api::WorldState& world, uint32_t world_snaps, Sky::Inputs& in) const;
  // What it holds on the GPU goes.
  void release();
  uint64_t steps() const { return steps_; }

 private:
  gfx::ITexture* pattern(gfx::IRenderDevice& device);

  FluidSim sim_;
  bool tried_ = false, seeded_ = false, reset_ = false, on_ = false;
  double owed_ = 0.0, turn_ = 0.0, cells_ = 0.0, pattern_clock_ = 0.0, flow_clock_ = 0.0;
  std::chrono::steady_clock::time_point last_{};
  float c_[4] = {};
  gfx::RefCntAutoPtr<gfx::ITexture> pattern_;
  uint32_t pattern_version_ = 0;
  uint64_t steps_ = 0;
};

}  // namespace bf::render::weather
