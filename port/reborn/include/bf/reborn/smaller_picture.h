#pragma once
// A picture made smaller by the mean of what each new pixel covers, weighed by how much shows. Drawing a picture at a
// third of its size straight from its pixels leaves most of them out, and thin letters break up.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace bf::reborn {

// `rgba` (w x h pixels, 4 bytes each) as to_w x to_h, neither larger than before.
inline std::vector<uint8_t> smaller_picture(const std::vector<uint8_t>& rgba, int w, int h, int to_w, int to_h) {
  std::vector<uint8_t> out(size_t(to_w) * size_t(to_h) * 4);
  const float step_x = float(w) / float(to_w), step_y = float(h) / float(to_h);
  for (int y = 0; y < to_h; ++y)
    for (int x = 0; x < to_w; ++x) {
      const float x0 = float(x) * step_x, x1 = x0 + step_x, y0 = float(y) * step_y, y1 = y0 + step_y;
      float sum[3] = {}, shown = 0, all = 0;
      for (int v = int(y0); v < h && float(v) < y1; ++v)
        for (int u = int(x0); u < w && float(u) < x1; ++u) {
          const float covered = (std::min(x1, float(u + 1)) - std::max(x0, float(u))) *
                                (std::min(y1, float(v + 1)) - std::max(y0, float(v)));
          const uint8_t* from = &rgba[(size_t(v) * size_t(w) + size_t(u)) * 4];
          const float weight = covered * float(from[3]);
          for (int c = 0; c < 3; ++c) sum[c] += weight * float(from[c]);
          shown += weight, all += covered;
        }
      uint8_t* to = &out[(size_t(y) * size_t(to_w) + size_t(x)) * 4];
      for (int c = 0; c < 3; ++c) to[c] = shown > 0 ? uint8_t(std::lround(sum[c] / shown)) : uint8_t(0);
      to[3] = all > 0 ? uint8_t(std::lround(shown / all)) : uint8_t(0);
    }
  return out;
}

}  // namespace bf::reborn
