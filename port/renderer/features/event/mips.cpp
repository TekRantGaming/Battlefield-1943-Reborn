// See mips.h. The two curves and the averages are those of NativeXRenderer's christmas_textures.cpp and
// christmas_models.cpp (MIT, LICENSE-NativeXRenderer beside this file).
#include "mips.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <utility>

namespace bf::render::event {

namespace {

float srgb_light(uint8_t v) {
  const float c = v / 255.0f;
  return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}
uint8_t srgb_byte(float c) {
  c = std::clamp(c, 0.0f, 1.0f);
  const float s = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
  return uint8_t(std::lround(s * 255.0f));
}
float gamma_light(uint8_t v) { return std::pow(v / 255.0f, 2.2f); }
uint8_t gamma_byte(float v) {
  return uint8_t(std::clamp(std::pow(std::max(v, 0.0f), 1.0f / 2.2f) * 255.0f + 0.5f, 0.0f, 255.0f));
}

}  // namespace

LightCurve::LightCurve(float (*light)(uint8_t), uint8_t (*byte)(float)) {
  for (uint32_t i = 0; i < 256; ++i) light_[i] = light(uint8_t(i));
  // The numbers from 0 to 1 are in the order of their bits.
  step_[0] = 0.0f;
  for (uint32_t i = 1; i < 256; ++i) {
    uint32_t less = 0, enough = std::bit_cast<uint32_t>(1.0f);
    while (less + 1 < enough) {
      const uint32_t middle = less + (enough - less) / 2;
      (byte(std::bit_cast<float>(middle)) >= i ? enough : less) = middle;
    }
    step_[i] = std::bit_cast<float>(enough);
  }
  step_[256] = std::numeric_limits<float>::infinity();
  for (uint32_t i = 0; i <= kCells; ++i) start_[i] = byte(float(i) / float(kCells));
}

const LightCurve& srgb_curve() {
  static const LightCurve curve(srgb_light, srgb_byte);
  return curve;
}
const LightCurve& gamma_curve() {
  static const LightCurve curve(gamma_light, gamma_byte);
  return curve;
}

Mips make_mips(std::vector<uint8_t> top, uint32_t width, uint32_t height, const LightCurve* curve) {
  Mips levels;
  levels.push_back(std::move(top));
  uint32_t w = width, h = height;
  while ((w > 1 || h > 1) && levels.size() < 14) {
    const uint32_t nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
    const uint8_t* const up = levels.back().data();
    std::vector<uint8_t> down(size_t(nw) * nh * 4);
    uint8_t* to = down.data();
    for (uint32_t y = 0; y < nh; ++y) {
      const uint8_t* const upper = up + size_t(std::min(y * 2, h - 1)) * w * 4;
      const uint8_t* const lower = up + size_t(std::min(y * 2 + 1, h - 1)) * w * 4;
      for (uint32_t x = 0; x < nw; ++x) {
        const size_t left = size_t(std::min(x * 2, w - 1)) * 4, right = size_t(std::min(x * 2 + 1, w - 1)) * 4;
        for (uint32_t c = 0; c < 4; ++c) {
          const uint8_t a = upper[left + c], b = upper[right + c], d = lower[left + c], e = lower[right + c];
          *to++ = curve && c < 3
                      ? curve->byte((curve->light(a) + curve->light(b) + curve->light(d) + curve->light(e)) * 0.25f)
                      : uint8_t((a + b + d + e + 2) >> 2);
        }
      }
    }
    levels.push_back(std::move(down));
    w = nw, h = nh;
  }
  return levels;
}

}  // namespace bf::render::event
