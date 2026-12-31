// The crosshair's rule (crosshair.h). From NativeXRenderer 0.4.8.12 (draw.cpp; MIT, Copyright (c) 2026 Gustavo Garcia).
#include "crosshair.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace bf::render::features::hud {

bool is_hit_marker(const uint8_t* vertices, uint64_t size, uint32_t stride_words, uint32_t count,
                   const float* registers) {
  if (!vertices || !registers || stride_words != 2 || !count || count > 64 || uint64_t(count) * 8 > size) return false;
  float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
  for (uint32_t v = 0; v < count; ++v) {
    uint32_t words[2];
    std::memcpy(words, vertices + size_t(v) * 8, sizeof(words));
    for (uint32_t i = 0; i < 2; ++i) {
      const float at = std::bit_cast<float>(__builtin_bswap32(words[i]));
      if (std::isfinite(at)) lo[i] = std::min(lo[i], at), hi[i] = std::max(hi[i], at);
    }
  }
  if (!(lo[0] <= hi[0] && lo[1] <= hi[1])) return false;
  // On the sheet, in its pixels: u from x by c11, v from y by c12.
  const float *across = registers + 11 * 4, *down = registers + 12 * 4;
  const float u0 = (across[0] * lo[0] + across[3]) * 256.0f, u1 = (across[0] * hi[0] + across[3]) * 256.0f;
  const float v0 = (down[1] * lo[1] + down[3]) * 256.0f, v1 = (down[1] * hi[1] + down[3]) * 256.0f;
  const float left = std::min(u0, u1), right = std::max(u0, u1), top = std::min(v0, v1), bottom = std::max(v0, v1);
  return left > 170.0f && right < 222.0f && top > -6.0f && bottom < 42.0f && right - left > 8.0f;
}

}  // namespace bf::render::features::hud
