// Which of the event's things a depth partition's camera can show (docs/r2d/event.md, "What it costs").
//
// The card clips a triangle by six planes. What stands wholly outside one of them has no pixel, so its vertices need
// not be run and the picture is the same without it. Anything doubtful counts as seen.
#pragma once

#include <cmath>

#include "common.h"

namespace bf::render::event {

// A box anywhere in the level: its middle and its three half edges, in metres.
struct Box {
  float middle[3] = {};
  float half[3][3] = {};
};

class InView {
 public:
  explicit InView(const TerrainFrame::Partition& p) {
    // As the vertex shaders do: clip x, y and z by the camera's rows, then the NDC's scale and move, which takes w.
    double row[4][4], size[4][4];
    for (int c = 0; c < 4; ++c) {
      row[3][c] = p.wvp[3][c], size[3][c] = std::abs(row[3][c]);
      for (int r = 0; r < 3; ++r) {
        const double scaled = double(p.wvp[r][c]) * p.ndc_scale[r], moved = double(p.ndc_offset[r]) * p.wvp[3][c];
        row[r][c] = scaled + moved, size[r][c] = std::abs(scaled) + std::abs(moved);
      }
    }
    // -w <= x <= w, -w <= y <= w and 0 <= z <= w.
    for (int c = 0; c < 4; ++c) {
      for (int side = 0; side < 4; ++side)
        plane_[side][c] = row[3][c] + (side & 1 ? -1.0 : 1.0) * row[side / 2][c], size_[side][c] = size[3][c] + size[side / 2][c];
      plane_[4][c] = row[2][c], size_[4][c] = size[2][c];
      plane_[5][c] = row[3][c] - row[2][c], size_[5][c] = size[3][c] + size[2][c];
    }
    for (int i = 0; i < 6; ++i)
      length_[i] = std::sqrt(plane_[i][0] * plane_[i][0] + plane_[i][1] * plane_[i][1] + plane_[i][2] * plane_[i][2]);
  }

  bool operator()(const Box& box) const {
    for (int i = 0; i < 6; ++i) {
      const double* const n = plane_[i];
      const double* const size = size_[i];
      double at = n[3], reach = 0.0, rounding = size[3];
      for (int e = 0; e < 3; ++e) {
        at += n[e] * box.middle[e];
        reach += std::abs(n[0] * box.half[e][0] + n[1] * box.half[e][1] + n[2] * box.half[e][2]);
        rounding += size[e] * (std::abs(double(box.middle[e])) + std::abs(box.half[0][e]) + std::abs(box.half[1][e]) +
                               std::abs(box.half[2][e]));
      }
      // To spare: 5 cm and a hundredth of the box, and what the shaders' 32 bit sums can be off, 40 times over.
      if (at + reach * 1.01 + length_[i] * 0.05 + rounding * 1e-5 < 0.0) return false;
    }
    return true;
  }

 private:
  double plane_[6][4], size_[6][4], length_[6];  // inside where plane . (place, 1) >= 0; `size_`: of the sums' terms
};

}  // namespace bf::render::event
