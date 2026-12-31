// A picture's mips for the Christmas event: each the average of two by two texels of the one above, its colours averaged
// in linear light, since a plain average would darken them.
//
// The curve between a byte and its light is a power, and the powers were nearly all of the work: 22 million of them for
// the photos, at the start of a level. Here the way to the light is a table of the 256 bytes, and the way back a search
// among the 255 places where the byte steps, so every byte is the one the curve itself gives (test/test_mips.cpp).
#pragma once

#include <cstdint>
#include <vector>

namespace bf::render::event {

class LightCurve {
 public:
  // A byte's light, from 0 to 1, and a light's byte, never a smaller one for more light.
  LightCurve(float (*light)(uint8_t), uint8_t (*byte)(float));

  float light(uint8_t byte) const { return light_[byte]; }
  uint8_t byte(float light) const {  // of a light from 0 to 1
    uint32_t at = start_[uint32_t(light * float(kCells))];
    while (light >= step_[at + 1]) ++at;
    return uint8_t(at);
  }

 private:
  static constexpr uint32_t kCells = 1024;
  float light_[256];
  float step_[257];              // the least light of each byte; the last is out of reach
  uint8_t start_[kCells + 1];  // the byte of each cell's least light
};
const LightCurve& srgb_curve();
const LightCurve& gamma_curve();  // a power of 2.2, which the models' textures are averaged by

using Mips = std::vector<std::vector<uint8_t>>;  // the largest first, four bytes a texel
// `curve`: the first three bytes of a texel are colours of that curve; null when all four are plain values.
Mips make_mips(std::vector<uint8_t> top, uint32_t width, uint32_t height, const LightCurve* curve);

}  // namespace bf::render::event
