// Which draws fill all of their color target (fills.h).
#include "fills.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace bf::render::draw {

namespace {

float big_endian_float(const uint8_t* p) {
  return std::bit_cast<float>(uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | uint32_t(p[3]));
}

}  // namespace

bool fills(const FillDraw& d) {
  if (!d.vertices || !d.width || !d.height) return false;
  if (d.scissor.offset.x > 0 || d.scissor.offset.y > 0) return false;
  if (int64_t(d.scissor.offset.x) + d.scissor.extent.width < d.width ||
      int64_t(d.scissor.offset.y) + d.scissor.extent.height < d.height) {
    return false;
  }
  // The card clips what lies in front of its near plane or behind its far one.
  const double z = double(d.ndc_scale[2]) + d.ndc_offset[2];
  if (!(z >= 0.0 && z <= 1.0)) return false;

  // The corners in the pixels of the target.
  double x[kFillVertices], y[kFillVertices];
  for (uint32_t i = 0; i < kFillVertices; ++i) {
    const uint8_t* const v = d.vertices + size_t(i) * kFillVertexBytes;
    const double left = big_endian_float(v), top = big_endian_float(v + 4);
    const double px = (left + left) * d.c0[0] + d.c255[0], py = d.c255[1] - top * d.c0[1] - top * d.c0[1];
    x[i] = d.viewport.x + ((px * d.ndc_scale[0] + d.ndc_offset[0]) * 0.5 + 0.5) * d.viewport.width;
    y[i] = d.viewport.y + ((py * d.ndc_scale[1] + d.ndc_offset[1]) * 0.5 + 0.5) * d.viewport.height;
    if (!std::isfinite(x[i]) || !std::isfinite(y[i])) return false;
  }
  const double x0 = *std::min_element(x, x + kFillVertices), x1 = *std::max_element(x, x + kFillVertices);
  const double y0 = *std::min_element(y, y + kFillVertices), y1 = *std::max_element(y, y + kFillVertices);
  // The middles of the outermost pixels, with room for the card's own rounding: a place has at least four bits behind the
  // point there, and a float of ours is wrong by less.
  constexpr double kRoom = 0.125;
  if (x0 > 0.5 - kRoom || y0 > 0.5 - kRoom || x1 < d.width - 0.5 + kRoom || y1 < d.height - 0.5 + kRoom) return false;

  // Each triangle has three corners of the rectangle, and what they leave out lies across.
  uint32_t left_out[2];
  for (uint32_t t = 0; t < 2; ++t) {
    uint32_t corners = 0;
    for (uint32_t i = 3 * t; i < 3 * t + 3; ++i) {
      if ((x[i] != x0 && x[i] != x1) || (y[i] != y0 && y[i] != y1)) return false;
      corners |= 1u << (uint32_t(x[i] == x1) | uint32_t(y[i] == y1) << 1);
    }
    if (std::popcount(corners) != 3) return false;
    left_out[t] = uint32_t(std::countr_one(corners));
  }
  return (left_out[0] ^ left_out[1]) == 3;
}

}  // namespace bf::render::draw
