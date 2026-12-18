// NativeXRenderer - the screen comfort pass (internal; D1201, D1211).
//
// Two accessibility settings of Battlefield 1943 Reborn (TekRantGaming, 17 Dec 2026), done in one full-screen pass on
// the presented picture (after the guest's gamma ramp, before it is scaled into the window; our own menus are drawn
// after it and never touched):
//   - Colour vision (D1211): a 3x3 colour matrix in linear light, the game's choice for its colour-blind mode and
//     strength (SetColourFilter), identity when off.
//   - Reduce flashing lights (D1201, native_x_renderer_reduce_flashes): a limiter on how fast any part of the picture
//     may get brighter. The picture is measured in 16 x 9 tiles (each tile's mean relative luminance, WCAG's linear
//     Y); each tile keeps a reference that falls at once with the picture and rises no faster than a set rate; a tile
//     brighter than its reference plus a small allowance is scaled down to it. A flash (a muzzle, an explosion, a
//     lightning stroke, a white-out) is held to a slow swell; a darkening is never slowed. The gains are smoothed
//     between tile centres, so no tile edge shows.
// Off (identity matrix, no limiter) it costs nothing: Apply returns null and the picture goes on as before.

#pragma once

#include <chrono>
#include <cstdint>

#include "Buffer.h"
#include "DeviceContext.h"
#include "PipelineState.h"
#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "Shader.h"
#include "ShaderResourceBinding.h"
#include "Texture.h"

namespace native_x_renderer {

class ScreenComfort {
 public:
  // `source`: the picture (width x height, a colour the shaders read in display gamma). `measure`: this call is the
  // frame's own (false for a second picture of the same frame, frame generation's: the gains of the first are used).
  // The picture after the pass (same size, RGBA16F), or null when there is nothing to do or the pass failed.
  Diligent::ITextureView* Apply(Diligent::IRenderDevice* device, Diligent::IDeviceContext* context,
                                Diligent::ITextureView* source, uint32_t width, uint32_t height, bool measure);

  static constexpr uint32_t kTilesX = 16, kTilesY = 9;

 private:
  bool Load(Diligent::IRenderDevice* device);
  struct Pass {
    Diligent::RefCntAutoPtr<Diligent::IPipelineState> pso;
    Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> srb;
  };
  Pass tiles_, state_, apply_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> constants_;
  Diligent::RefCntAutoPtr<Diligent::ITexture> measured_;   // R32F, the tiles' luminance this frame
  Diligent::RefCntAutoPtr<Diligent::ITexture> history_[2];  // RG32F: the tiles' reference, their gain
  Diligent::RefCntAutoPtr<Diligent::ITexture> output_;
  uint32_t current_ = 0;        // the history_ written last
  bool have_history_ = false;
  std::chrono::steady_clock::time_point last_measure_{};
  int tried_ = 0;               // 0 not yet, 1 loaded, -1 failed
  uint64_t frames_ = 0;
  int logged_level_ = -1;
  bool logged_colour_ = false;
};

int TestScreenComfortShaders();  // aa.cpp's developer shader check

// Reduce flashing lights' level (0 off, 1 reduced, 2 minimal; D1201), read from its cvar once a frame by the present
// (UpdateFlashLevel) for the draws (draw.cpp), the sky (sky.cpp) and the night pass to read cheaply.
void UpdateFlashLevel();
int FlashLevel();

}  // namespace native_x_renderer
