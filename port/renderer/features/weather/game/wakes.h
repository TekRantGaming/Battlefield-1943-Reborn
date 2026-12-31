// The planes' wakes through the clouds: which pieces of their paths the clouds are parted along (D234). NativeXRenderer
// 0.4.8.12's WakeInputs (renderer.cpp; MIT, Copyright (c) 2026 Gustavo Garcia: LICENSE-NativeXRenderer).
#pragma once

#include <vector>

#include "../../sky/sky.h"

namespace bf::render::weather {

class Wakes {
 public:
  // Follows the eye and what the game says moves (api::fog_movers), and gives the pieces of the last 45 seconds that
  // lie in the clouds. `in` has its eye and its cloud_height.
  void give(const Sky& sky, Sky::Inputs& in);

 private:
  struct Segment {
    float a[3], b[3];
    double at_a, at_b;
  };
  struct Source {
    float at[3], from[3];
    double from_t = 0.0, seen = 0.0;
    bool camera = false;
  };
  std::vector<Segment> done_;
  std::vector<Source> sources_;
  float eye_[3] = {};
  double eye_t_ = -1.0;
  bool eye_moving_ = false;
};

}  // namespace bf::render::weather
