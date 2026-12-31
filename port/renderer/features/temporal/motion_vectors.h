// The motion vectors and the depth of a temporal upscaler: the camera's motion of every pixel from the depth, in one
// pass over the world and one over the held weapon. What moves by itself is drawn over them (../motion/game/
// moved_draws.h). docs/r2d/temporal.md.
//
// Vulkan, nothing of the game.
#pragma once
#include "../motion/screen_passes.h"
#include "moving.h"

namespace bf::render::features::temporal {

// The pixel shader of the draws of what moved by itself (../motion/game/moved_draws.h).
const uint32_t* moved_pixel_shader(size_t& bytes);

class MotionVectors {
 public:
  static constexpr VkFormat kMotion = VK_FORMAT_R16G16_SFLOAT;  // from this frame's place to the last one's, in pixels
  static constexpr VkFormat kDepth = VK_FORMAT_R32_SFLOAT;      // 1 at 0.1 m, 0 at the far plane

  bool create(motion::ScreenPasses& passes, std::string* error);
  bool ready() const { return passes_ != nullptr; }
  void release();

  // The world, before the game clears its depth for the held weapon. `reprojection` null: nothing moved. `jitter`: how
  // far the view was drawn to the right and down, in pixels; it is no motion.
  bool world(VkCommandBuffer cmd, motion::ScreenImage& depth, const Moving::View& view, const Mat4d* reprojection,
             const float (&jitter)[2]);
  // The held weapon over it, from the depth it was drawn with.
  bool weapon(VkCommandBuffer cmd, motion::ScreenImage& depth);
  // For a test: the vectors as a picture over `target`.
  bool show(VkCommandBuffer cmd, motion::ScreenImage& target);

  motion::ScreenImage& motion() { return motion_; }
  motion::ScreenImage& depth() { return depth_; }

 private:
  struct Constants;
  motion::ScreenPasses* passes_ = nullptr;
  int world_ = -1, weapon_ = -1, show_ = -1;
  motion::OwnImage motion_, depth_;
};

}  // namespace bf::render::features::temporal
