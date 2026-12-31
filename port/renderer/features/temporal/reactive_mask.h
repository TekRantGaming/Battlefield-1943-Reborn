// The reactive mask of a temporal upscaler: how much each pixel takes of this frame's colour over its history
// (shaders/reactive_ps.glsl, docs/r2d/temporal.md). The rules are NativeXRenderer 0.4.8.12's (D825, D834, D835, D837:
// kReactivePS in its upscaler.cpp; MIT, Copyright (c) 2026 Gustavo Garcia: LICENSE-NativeXRenderer).
//
// Vulkan, nothing of the game.
#pragma once
#include "../motion/screen_passes.h"

namespace bf::render::features::temporal {

class ReactiveMask {
 public:
  static constexpr VkFormat kFormat = VK_FORMAT_R8_UNORM;
  struct Amounts {
    float scale = 2.0f, most = 0.9f, sea = 0.5f;
  };

  bool create(motion::ScreenPasses& passes, std::string* error);
  void release();

  // The picture before what is to be marked.
  bool keep(VkCommandBuffer cmd, motion::ScreenImage& color);
  // From what the picture became. `weapon`: the depth of the held weapon alone. `sea`: not 0 where the sea is, in the
  // shaders' read layout. Null: there is none. `with_kept` false: the picture kept is not of this frame.
  bool make(VkCommandBuffer cmd, motion::ScreenImage& color, bool with_kept, motion::ScreenImage* weapon,
            const motion::ScreenImage* sea, const Amounts& amounts);
  motion::ScreenImage& mask() { return mask_; }
  // For a test: the mask as a picture over `target`.
  bool show(VkCommandBuffer cmd, motion::ScreenImage& target);

 private:
  motion::ScreenPasses* passes_ = nullptr;
  int program_ = -1, show_ = -1;
  motion::OwnImage before_, mask_;
};

// What the weather's passes tell of a frame, on the thread that uses the session.
struct ReactiveHints {
  motion::ScreenImage sea;  // its mask, of this frame alone; no view: none
  bool falls = false;       // rain or snow was drawn in the last frame that had a view
};
inline ReactiveHints& reactive_hints() {
  static ReactiveHints hints;
  return hints;
}

}  // namespace bf::render::features::temporal
