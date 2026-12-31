// The depth of field while the player aims, as NativeXRenderer 0.4.8.12 draws it (dof.cpp): what is nearer than the
// front sight goes soft, more the nearer it is, and the middle of the view stays sharp. The colour and each pixel's
// blur radius at half size, a gather over a disc, a small tent, and the result over the colour at full size. NOTICE has
// the licence.
//
// Host C++20 on port/renderer/backend, nothing of the game.
#pragma once
#include <cstdint>
#include <string>

#include "../motion/screen_passes.h"

namespace bf::render::features::dof {

using motion::OwnImage;
using motion::ScreenImage;
using motion::ScreenPasses;

class DepthOfField {
 public:
  struct Inputs {
    ScreenImage* color = nullptr;  // the view's colour, blurred in place
    ScreenImage* depth = nullptr;  // its depth target: stored as 0.1 / metres
    uint32_t width = 0, height = 0;              // the view's part of the colour, in its pixels
    uint32_t depth_width = 0, depth_height = 0;  // and of the depth
    float blend = 0.0f;                          // how far the zoom is in, 0 to 1
    float strength = 1.0f;                       // times the blur's radius: low 0.6, strong 1.6
    int taps = 48;                               // 8 to 128
    int show = 0;                                // 1: the distance in bands; 2: on the left half (a developer's look)
  };
  // The passes' constants, as the shaders read them.
  struct Constants {
    float size[4], lens[4], half_size[4], sights[4];
  };
  static Constants constants(const Inputs& in);

  // The programs. The passes are the caller's and outlive this.
  bool create(ScreenPasses& passes, std::string* error);
  bool ready() const { return passes_ != nullptr; }
  // The pipeline for the colour's format, so that the first time the player aims does not wait for it.
  bool prepare(VkFormat color) { return passes_ && passes_->prepare(over_, color); }
  // Lets the images go (the caller drains the passes).
  void release();

  // The colour's use afterwards is a draw, the depth's a read. False: nothing was recorded.
  bool apply(VkCommandBuffer cmd, const Inputs& in);

  static constexpr VkFormat kHalfFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
  static constexpr float kLeastBlend = 0.01f;  // nothing is drawn up to this

 private:
  ScreenPasses* passes_ = nullptr;
  int half_pass_ = -1, gather_ = -1, fill_ = -1, over_ = -1;
  OwnImage half_, blur_;  // half the view's size
};

}  // namespace bf::render::features::dof
