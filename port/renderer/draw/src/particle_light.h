// How quickly the light of smoke, dust and fire may change (vertex_resolves.h, "The light of the frame before").
//
// The game lights each particle by eight looks into the shadow map. So that a puff which drifts through a shadow does not
// flicker, its shader keeps 0.8 of the light that the particle had in the frame before and takes 0.2 of the new one. That
// is made for the console's 30 frames a second, where a light needs three frames, a tenth of a second, for half of its
// way. At 200 frames a second three frames are a sixtieth, and the smoke is as restless as if nothing were kept. So what
// is kept follows the time: 0.8 for each thirtieth of a second that went by since the light was drawn last.
#pragma once
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "../../shaders/analysis.h"

namespace bf::render::draw {

class ParticleLight {
 public:
  using Clock = std::chrono::steady_clock;

  static constexpr uint64_t kPixelShader = 0x7106524EEAC02AEDull;  // that draws the light
  // Its constants: what is kept of the light before, in w of 250, and what each of the eight looks counts, in w of 246.
  static constexpr uint32_t kKeptRegister = 250, kLookRegister = 246;
  static constexpr float kKept = 0.8f, kLook = 0.025f;
  static constexpr double kStep = 1.0 / 30.0, kLongest = 0.25;  // seconds

  // What is kept in the light that is drawn in `frame`, at `now`; the same for each draw of the frame.
  float kept(uint64_t frame, Clock::time_point now) {
    if (drawn_ && frame == frame_) return kept_;
    kept_ = drawn_ ? kept_after(std::chrono::duration<double>(now - at_).count()) : kKept;
    drawn_ = true, frame_ = frame, at_ = now;
    return kept_;
  }

  static float kept_after(double seconds) {
    return float(std::pow(double(kKept), std::clamp(seconds, 0.0, kLongest) / kStep));
  }

  // Puts it into the shader's float constants, packed as pack_float_constants gives them. False, with nothing changed, when
  // these are not the numbers above.
  static bool put(const bf_shaders::ShaderAnalysis& analysis, float kept, uint32_t* packed) {
    float* const of_before = w_of(analysis, kKeptRegister, packed);
    float* const of_look = w_of(analysis, kLookRegister, packed);
    if (!of_before || !of_look || *of_before != kKept || *of_look != kLook) return false;
    *of_before = kept;
    *of_look = (1.0f - kept) / 8.0f;
    return true;
  }

 private:
  static float* w_of(const bf_shaders::ShaderAnalysis& analysis, uint32_t index, uint32_t* packed) {
    const uint32_t block = index / 64;
    const uint64_t bit = uint64_t(1) << (index % 64);
    if (!(analysis.float_bitmap[block] & bit)) return nullptr;
    uint32_t place = uint32_t(std::popcount(analysis.float_bitmap[block] & (bit - 1)));
    for (uint32_t i = 0; i < block; ++i) place += uint32_t(std::popcount(analysis.float_bitmap[i]));
    return reinterpret_cast<float*>(packed + 4 * place + 3);
  }

  bool drawn_ = false;
  uint64_t frame_ = 0;
  Clock::time_point at_;
  float kept_ = kKept;
};

}  // namespace bf::render::draw
