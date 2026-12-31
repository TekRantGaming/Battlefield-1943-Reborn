// The gamma table of the game (gamma.h), with the steps of src/d3d/c1088/gamma.cpp in the same precision.
#include "gamma.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace bf::sync {
namespace {

// One of 1,024 levels of sRGB as a level of BT.709.
uint32_t converted(uint32_t level) {
  float x = float(level) * 0.0009775171f;
  if (x > 0.04045f) {
    x = float(std::pow(double((x + 0.055f) * 0.94786733f), 2.4000000953674316));
  } else {
    x = x * 0.07739938f;
  }
  float y;
  if (x < 0.018f) {
    y = x * 4.5f;
  } else {
    const float raised = float(std::pow(double(x), 0.44999998807907104));
    y = float(double(raised) * double(1.09899998f) - double(0.0989999995f));  // rounded once
  }
  return uint32_t(std::clamp(int32_t(float(double(y) * 1023.0 + 0.5)), 0, 1023));
}

}  // namespace

void game_gamma(uint32_t (&table)[256]) {
  // Asked for twice a frame: 512 powers were half a percent of the drawing thread.
  static const std::array<uint32_t, 256> made = [] {
    std::array<uint32_t, 256> out;
    for (uint32_t i = 0; i < 256; ++i) {
      const uint32_t level = converted(i * 1023 / 255);
      out[i] = (level << 20) | (level << 10) | level;
    }
    return out;
  }();
  std::memcpy(table, made.data(), sizeof(table));
}

}  // namespace bf::sync
