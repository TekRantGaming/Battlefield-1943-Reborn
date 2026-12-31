// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer christmas_sleigh.cpp of 1943 Reborn 0.4.8.12 (D423; MIT, LICENSE-NativeXRenderer beside this
// file), on our own draw hook (recolour.h tells it the draws).
//
// While the event is on, the air raid's bombers are not drawn: each plane is Santa in his sleigh with nine reindeer
// ahead, and their bombs are presents.
#pragma once

#include <cstdint>
#include <vector>

#include "common.h"

namespace bf::render::event {

class ChristmasModels;

class Sleigh {
 public:
  // The bombers' draw: the planes' world matrices from its constants.
  void planes(const float* constants, uint64_t frame);
  // True once the sleigh's models are loaded: the bombers are left out only then.
  bool ready() const { return ready_; }
  // A raid's planes were drawn in this frame or one of the two before.
  bool raid(uint64_t frame) const { return now(frame) != nullptr; }
  // Whether a draw is a part of a plane (its propellers, glass, shadows): a rigid matrix in a plane's room, at the
  // shader's `world` or at or after its `bones` register (255: it has none).
  bool part(const float* constants, uint64_t frame, uint8_t world, uint8_t bones) const;
  // A bomb's draw: true when it is one of the raid's, kept as a present and so not drawn.
  bool bomb(const float* constants, uint64_t frame);
  // The bombers' camera (c12 to c15) from a draw that is left out, for where no terrain is drawn.
  void camera(const float* view_projection, const float place[3], const gfx::Viewport& viewport,
              const gfx::Rect& scissor, const float ndc_scale[3], const float ndc_offset[3], uint8_t depth_func,
              uint64_t frame);
  // This frame's bombers' camera as `out`'s one partition; false when there is none.
  bool camera_now(TerrainFrame& out, uint64_t frame) const;
  // This frame's sleighs, reindeer and presents.
  void add(ChristmasModels& models, uint64_t frame);

 private:
  struct Plane {
    float rows[12];
  };
  struct Planes {
    uint64_t frame = 0;
    std::vector<Plane> planes;
  };
  struct Present {
    float rows[12];
    float spin;
  };
  const std::vector<Plane>* now(uint64_t frame) const;

  Planes now_, last_;
  uint64_t seen_ = 0;  // the frame a raid's plane was last drawn
  bool ready_ = false;
  std::vector<Present> presents_, presents_last_;
  uint64_t presents_frame_ = 0;
  TerrainFrame::Partition camera_{};
  uint8_t camera_depth_ = 0;
  uint64_t camera_frame_ = 0;
  uint32_t told_ = 0, bombs_told_ = 0;
  int box_ = -2, sleigh_ = -2, deer_ = -2, nose_ = -2;
};

}  // namespace bf::render::event
