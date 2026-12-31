// The game's own sky among its draws: the dome, the tint and the painted clouds of every map, left out while our sky is
// drawn (docs/r2d/sky.md), and the dome's camera.
//
// The rules are NativeXRenderer 0.4.8.12's (draw.cpp, SetSkipGameSky and DomeCamera: D179, D201, D608; MIT, Copyright
// (c) 2026 Gustavo Garcia: LICENSE-NativeXRenderer), with its developer switches at their defaults.
#pragma once

#include <cstdint>
#include <set>
#include <utility>

#include "../game/frame.h"

namespace bf::render::weather {

class GameSky {
 public:
  // Our sky is drawn: the game's is left out.
  void set_left_out(bool on) { left_out_ = on; }

  // Every draw of the game before it is recorded. False: it is the game's sky and is left out.
  bool keep(const features::DrawStart& draw);
  void present() { ++frame_; }

  // The matrix of this frame's dome (c0 to c3 of its vertex shader), for a view without terrain; false without one.
  bool dome_camera(float m[4][4]) const;

  // The game's pixel shaders that paint its sky, whose colour the time of day scales while the game's sky is drawn.
  static bool paints_sky(uint64_t pixel_hash);

  struct Counts {
    uint64_t domes = 0;       // draws of the dome's vertex shader
    uint64_t dome_out = 0;    // left out: the dome
    uint64_t shapes_out = 0;  // the tint and the painted clouds by their shaders
    uint64_t others_out = 0;  // other shaders that draw a sky's shape after the dome
  };
  const Counts& counts() const { return counts_; }

 private:
  static constexpr uint32_t kNever = ~0u;

  bool left_out_ = false;
  uint64_t frame_ = 0;
  uint64_t dome_frame_ = ~0ull;
  float dome_[4][4] = {};
  uint32_t since_dome_ = kNever;  // draws since the last dome's
  // What the tint and the clouds are drawn with: their vertex shader and vertex count. Other pixel shaders draw the
  // same shapes in some lights.
  std::set<std::pair<uint64_t, uint32_t>> shapes_;
  uint64_t shape_bits_[8] = {};  // one of 512 for each shape: a draw whose bit is not set is none of them
  Counts counts_;
};

}  // namespace bf::render::weather
