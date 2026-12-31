// The motion blur of the main 3D view, as NativeXRenderer 0.4.8.12 draws it (motion_blur.cpp, its D828 and D901): each
// pixel's motion since the last frame, the camera's from the view's depth, then the motion of what moved on its own
// drawn over it by the caller, then the colour gathered along that motion. A motion is brought to the exposure of a
// sixtieth of a second, so the blur looks the same at any frame rate. NOTICE has the licence.
//
// Host C++20 on port/renderer/backend, nothing of the game. The order in a frame: begin, camera, the moved things'
// draws into vectors(), blur.
#pragma once
#include <cstdint>
#include <string>

#include "../game/frame.h"  // Mat4d
#include "screen_passes.h"

namespace bf::render::features::motion {

class MotionBlur {
 public:
  struct Inputs {
    ScreenImage* color = nullptr;  // the view's colour, blurred in place
    ScreenImage* depth = nullptr;  // its depth target
    // The world's depth from before the held weapon's draws (copy_depth), of the depth's size, with the range below.
    // Null: the view's depth alone, where what is out of its range has no motion.
    ScreenImage* world = nullptr;
    uint32_t width = 0, height = 0;              // the view's part of the colour, in its pixels
    uint32_t depth_width = 0, depth_height = 0;  // and of the depth
    const Mat4d* reprojection = nullptr;         // column form: last clip = r x this clip. Null: the camera has none
    float z_min = 0.0f, z_max = 1.0f;            // the depth stored at the near plane and at the far plane
    float strength = 0.5f;                       // 0 to 1
    int taps = 10;                               // 4 to 32
    float seconds = 1.0f / 60.0f;                // of this frame
  };
  // The passes' constants, as the shaders read them.
  struct Constants {
    float reprojection[16];
    float size[4];
    float depth[4];
    float blur[4];
  };
  static Constants constants(const Inputs& in);
  // Whether no pixel can change while nothing moved on its own: no camera motion, or one that ends where it began. The
  // passes would write the colour they read.
  static bool still(const Inputs& in);

  // The programs. The passes are the caller's and outlive this.
  bool create(ScreenPasses& passes, std::string* error);
  bool ready() const { return passes_ != nullptr; }
  // The pipeline for the colour's format, so that the first blur does not wait for it.
  bool prepare(VkFormat color) { return passes_ && passes_->prepare(blur_, color); }
  // Lets the images go (the caller drains the passes).
  void release();

  // The whole depth into the world's depth, of the same size. The depth's use afterwards is a read.
  bool copy_depth(VkCommandBuffer cmd, ScreenImage& depth);
  OwnImage& world() { return world_; }

  // The camera's motion into vectors(). False: nothing was recorded, and there is no blur in this frame.
  bool camera(VkCommandBuffer cmd, const Inputs& in);
  // The motion vectors, of the depth's size: this frame's place to the last frame's in depth pixels (RG16F). To draw
  // over them: use them as kDraw.
  ScreenImage& vectors() { return vectors_; }
  // The colour blurred along the vectors. The colour's use afterwards is a draw.
  bool blur(VkCommandBuffer cmd, const Inputs& in);

  static constexpr VkFormat kVectorFormat = VK_FORMAT_R16G16_SFLOAT;

 private:
  ScreenPasses* passes_ = nullptr;
  int velocity_ = -1, blur_ = -1, copy_ = -1;
  OwnImage vectors_, source_, world_;
};

// The pixel shader of the draws of what moved on its own, over a vertex shader of bf_shaders::MakeMotionVertexShader:
// its SPIR-V, and its push constants, {half the viewport's width, minus half its height, 0, 0}.
const uint32_t* moved_pixel_shader(size_t& bytes);

}  // namespace bf::render::features::motion
