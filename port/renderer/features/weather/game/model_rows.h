// Where a model stands, by its vertex constants: for the lamps of the night and for the wet vehicles.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>

namespace bf::render::weather {

// Three rows of the vertex constants from `first`: a turn and a place, nothing stretched.
inline bool place_rows(const float* registers, uint32_t first, float (&rows)[3][4]) {
  std::memcpy(rows, registers + first * 4, sizeof(rows));
  for (int r = 0; r < 3; ++r) {
    for (int q = 0; q < 3; ++q) {
      const float d = rows[r][0] * rows[q][0] + rows[r][1] * rows[q][1] + rows[r][2] * rows[q][2];
      if (!(std::abs(d - (r == q ? 1.0f : 0.0f)) < 0.02f)) return false;
    }
  }
  return std::abs(rows[0][3]) < 1e5f && std::abs(rows[1][3]) < 1e5f && std::abs(rows[2][3]) < 1e5f;
}

}  // namespace bf::render::weather
