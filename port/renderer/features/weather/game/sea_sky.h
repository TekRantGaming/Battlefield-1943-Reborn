// What the sea reflects while the game's own light on it is off (native_x_renderer_sea_game_light, on unless a player
// sets it). The sea's shaders take a cube map of a blue day that came with the level. Then they take a small cube of the
// weather's sky in its place: the zenith's colour above, the horizon's around, darker below.
//
// The rule is NativeXRenderer 0.4.8.12's (D190, D240, D245: SeaSkyView in its draw.cpp). The two colours are those of
// WeatherSphere's sky (Sky::SeaSkyColours; NOTICE).
//
// One thread at a time, the one that draws.
#pragma once

#include <cstdint>

#include "../../../draw/src/host_draw.h"
#include "../../sky/sky.h"
#include "../gfx/gfx.h"

namespace bf::render::weather {

class SeaSky final : public draw::DrawHook {
 public:
  // Once a frame, at its end. `on`: the sea reflects the weather's sky.
  void present(bool on, const Sky& sky);
  // Whether make has work: the sky's colours are others than the cube's.
  bool due() const { return on_ && due_; }
  // `context` records, outside the draws.
  void make(gfx::IRenderDevice& device, gfx::IDeviceContext& context);
  // The GPU must be done with it.
  void release();

  // draw::DrawHook
  uint32_t calls() const override { return on_ && cube_ ? uint32_t(draw::kHookBefore) : 0u; }
  void before(const draw::DrawHookInfo& draw, draw::DrawEdit& edit) override;

  uint64_t given() const { return given_; }

 private:
  bool on_ = false, due_ = false;
  float zenith_[3] = {}, horizon_[3] = {};
  gfx::RefCntAutoPtr<gfx::ITexture> cube_;
  uint64_t given_ = 0;
};

}  // namespace bf::render::weather
