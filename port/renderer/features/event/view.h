// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer renderer.cpp's ChristmasView and draw.cpp's CaptureXmasView of 1943 Reborn 0.4.8.12 (D427,
// D605; MIT, LICENSE-NativeXRenderer beside this file).
//
// The camera the event's tree, boss and models are drawn with. The terrain's depth partitions alone lose them where no
// terrain is drawn (looking up from a carrier) or only some are. So: every partition the main view has had, the
// terrain's as they are and the rest from one camera (the terrain's, else one the world's listed draws vote for).
#pragma once

#include <array>
#include <cstdint>

#include "../weather/game/scene_view.h"
#include "common.h"

namespace bf::render::features {
struct MatrixRegisters;
}

namespace bf::render::event {

class ChristmasView {
 public:
  // A draw of the main view that writes depth: its camera's vote, when the matrix table names its shader.
  void capture(const features::DrawInfo& info, uint64_t frame);
  // `out`'s partitions and depth test for this frame; `terrain` null where the frame has none. False: no camera.
  bool make(const weather::SceneTerrain* terrain, uint64_t frame, TerrainFrame& out);

  struct Band {
    TerrainFrame::Partition part;
    std::array<uint32_t, 6> votes{};
    std::array<std::array<float, 16>, 6> cams{};
    uint32_t count = 0;
  };
  struct Votes {
    uint64_t frame = ~0ull;
    std::array<Band, 4> bands;
    uint32_t band_count = 0;
    uint8_t depth_func = 0;
  };
  const Votes& votes() const { return now_; }  // for the test

 private:
  // A depth partition once seen: its z row is a times its w row plus (0, 0, 0, b).
  struct Depth {
    bool known = false;
    float min_depth = 0.0f, max_depth = 0.0f, a = 0.0f, b = 0.0f;
    float ndc_scale[3] = {}, ndc_offset[3] = {};
  };
  // A carrier's own space: world = r p + t, the eye of the last camera seen in it, and how often it stood still.
  struct Space {
    bool known = false;
    double r[3][3] = {}, t[3] = {}, eye[3] = {};
    uint64_t frame = 0;
    uint32_t steady = 0;
  };
  static void vote(Band& band, const std::array<float, 16>& camera, uint32_t weight);
  const Votes* votes_at(uint64_t frame) const;
  void learn_depth(const TerrainFrame::Partition& p);
  void learn_space(const float (*world_cam)[4], const float (*cam)[4], const double* eye, uint64_t frame);

  Votes now_, last_;
  // The matrix table's rows of the shaders seen last, null for one it does not name.
  struct Listed {
    uint64_t hash = 0;
    const features::MatrixRegisters* row = nullptr;
  };
  std::array<Listed, 128> listed_;
  std::array<Depth, 4> depths_;
  std::array<Space, 4> spaces_;
  double eye_was_[3] = {};
  uint64_t eye_frame_ = 0;
  bool have_eye_ = false;
  uint8_t depth_func_ = 0;  // the terrain's, once seen
  uint32_t told_ = 0, told_spaces_ = 0, refused_ = 0;
};

}  // namespace bf::render::event
