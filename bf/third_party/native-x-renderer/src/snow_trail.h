// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™): the MIT License or Apache-2.0 (LICENSE-WeatherSphere.md).
//
// NativeXRenderer - the snow's trail field (internal; D501, 13 Dec 2026).
//
// AtmosphereKit docs/runtime.md section 10, as measured in the original (weather-spec-package.md, phase 3): an 8-bit
// 4000 x 4000 height field of 2.5 cm texels, 100 m round the eye, resting at 0.749 (191 of 255). Prints press it
// lower and pile its rims; timed fade passes let it recover (one every 15 s / speed, speed 1 to 5 by the snowfall
// cubed, for 45 ticks after the last stamp: a full-depth print refills in about 2.4 min in a heavy fall); it moves with
// the eye by whole texels once the eye is 12.5 m off its middle. The fog pass marches the view through it (the lying
// snow's parallax, surface-weather.md 3.3) and takes its relief (3.4). WeatherSphere's kSnowTrailCS does the work.
#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <vector>

#include "Buffer.h"
#include "DeviceContext.h"
#include "PipelineState.h"
#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "Shader.h"
#include "ShaderResourceBinding.h"
#include "Texture.h"

namespace native_x_renderer {

class SnowTrail {
 public:
  static constexpr uint32_t kSize = 4000;     // texels a side (measured)
  static constexpr float kCell = 0.025f;      // m a texel (measured: 100 m)
  static constexpr float kResting = 191.0f / 255.0f;  // 0.749 (measured)

  // One stamp: a capsule from `from` to `to` (world x, z), as the kit's brush (runtime.md 10, Stamping).
  struct Capsule {
    float from[2] = {}, to[2] = {};
    float width = 0.3f;      // m
    float quad_scale = 1.1f; // lerp(1.1, 1.4, deep)
    float curve = 2.0f;      // lerp(hardness, 0.35, deep): snow 2
    float noise = 0.675f;    // lerp(0.45, 0.2, deep) x 1.5
    float piling = 0.75f;    // edge piling x rand(0.5, 1)
    float smooth = 0.6f;     // lerp(0.6, 1, deep)
    float fraction = 1.0f;   // blend strength
    float noise_offset = 0.0f;
  };

  // The program (kSnowTrailCS, made by the sky with its defines); false when it cannot be set up (logged).
  bool Init(Diligent::IRenderDevice* device, Diligent::IShader* cs);
  // Once a fog pass, before it: moves the field with the eye, stamps what was queued, runs the timed fade (or clears it
  // with no cover left). `falling` the snowfall here 0..1; `cover` whether any snow lies.
  void Update(Diligent::IDeviceContext* context, const float eye[3], float falling, bool cover);
  void Stamp(const Capsule& c) { queued_.push_back(c); }
  // What the fog pass reads (nullptr before the field is made), and its place: x, z the corner (texel 0, in texels),
  // a texel's width, the size in texels (0: none).
  Diligent::ITextureView* View() const;
  std::array<float, 4> Place() const;
  // Whether any print is in it now (the fog pass marches only then).
  bool Touched() const { return made_ && touched_; }
  void Release();

 private:
  struct Params;
  void Dispatch(Diligent::IDeviceContext* context, const Params& p, int x0, int y0, int w, int h, bool whole);

  Diligent::IRenderDevice* device_ = nullptr;
  Diligent::RefCntAutoPtr<Diligent::IShader> cs_;
  Diligent::RefCntAutoPtr<Diligent::IPipelineState> pso_;
  Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> srb_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> params_;
  std::array<Diligent::RefCntAutoPtr<Diligent::ITexture>, 2> field_;
  int now_ = 0;
  bool made_ = false, failed_ = false, touched_ = false;
  int corner_[2] = {0, 0};  // texel 0's world place over kCell
  std::vector<Capsule> queued_;
  int ticks_since_stamp_ = 1000;
  std::chrono::steady_clock::time_point last_tick_{};
  std::chrono::steady_clock::time_point first_{};
  bool test_done_ = false;
};

}  // namespace native_x_renderer
