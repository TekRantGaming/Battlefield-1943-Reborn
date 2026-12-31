// The draws kept out of the ambient occlusion on our layer (NativeXRenderer's D432, new in Reborn 0.4.8.12: draw.cpp
// KeepAoKeepOutDraw and DrawAoKeepOut, renderer.cpp ApplyOpaqueEffects; MIT, Copyright (c) 2026 Gustavo Garcia),
// written again. Battlefield 1943's undergrowth, its grass and ferns, was drawn with no occlusion on the Xbox 360, and
// the occlusion made the ground between the tufts read as dark bands.
//
// Each such draw of the output's size that tests depth is kept once it is drawn (its call and the native state, about 32
// a frame on Guadalcanal). The frame's own moments tell of it (Listener::draw_start and drawn): a draw hook of the
// session would have cost every other draw of the frame too. At the AO point they are drawn again into a mask of the targets' size, their depth tested
// equal to the scene's, so the mask is 1 exactly where one of them is the nearest thing. The occlusion is not
// multiplied in there. They still count as occluders for what is around them.
//
// With host MSAA the scene's one sample depth is the twin's first sample, off the pixel's centre, and a draw of one sample
// has another depth there on any slope. NativeXRenderer has that fault: with MSAA its undergrowth is darkened after all
// (VERIFIED with test_effects.cpp, which drew it its way: 125,983 of 129,632 pixels). Here the draws are moved to that
// sample (features/game/first_sample.h), and the mask is as good as without MSAA.
//
// Host C++20 with the Vulkan headers. One thread at a time, the one that draws.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../../../draw/src/host_draw.h"
#include "../../game/first_sample.h"
#include "../../game/kept_draws.h"
#include "compute.h"

namespace bf::render::features::ao {

namespace draw = bf::render::draw;

class KeepOut {
 public:
  // Battlefield 1943's profile (Reborn's shader_prep.cpp, Profile::ao_keep_out_vertex_shaders): the one vertex shader
  // of its undergrowth.
  static constexpr uint64_t kVertexShader = 0x1D287E9327272A17ull;
  static constexpr uint32_t kMostDraws = 4096;  // a frame, as NativeXRenderer

  KeepOut() = default;
  KeepOut(const KeepOut&) = delete;
  KeepOut& operator=(const KeepOut&) = delete;
  ~KeepOut() { destroy(); }
  // `work` and `draws` must live until destroy; `draws` is what draws the scene.
  bool create(Work& work, draw::HostDraws& draws, std::string* error);
  // The GPU must be done with the draws. `pipelines`: the session's, which may still compile with the mask's shader and
  // let its pipelines go here; without them no compile may be running (the program never destroys the effects).
  void destroy(draw::Pipelines* pipelines = nullptr);

  // The draws that follow are kept (native_ao_keep_out with the occlusion on).
  void set_on(bool on) {
    on_ = on;
    if (!on) used_ = 0;
  }
  // A draw of that vertex shader our layer drew: whether it tests depth, and its classes.
  void drawn(const draw::DrawCall& call, bool depth_test, uint32_t classes);
  uint32_t kept() const { return used_; }

  // At the AO point, outside any render pass: the kept draws into the mask, and the list emptied. `depth` is the scene's
  // depth target, its one sample image up to date. The mask's view for the shaders, or an empty view when nothing was
  // drawn into it.
  View mask(VkCommandBuffer cmd, draw::Targets& targets, draw::Target& depth, uint64_t frame);
  // The frame's end: draws kept after the AO point go.
  void present() { used_ = 0; }

  struct Counts {
    uint64_t kept = 0, drawn = 0, waiting = 0, masks = 0;  // waiting: not drawn, the pipeline still compiled
  };
  const Counts& counts() const { return counts_; }

 private:
  void forget_framebuffers();

  Work* work_ = nullptr;
  draw::HostDraws* draws_ = nullptr;
  bool on_ = false;
  // The kept draws, their memory used again each frame: the first `used_` are this frame's.
  struct Kept {
    features::KeptDraw draw;
    draw::FixedState state;  // as it was drawn, for host MSAA
    VkViewport viewport;
  };
  std::vector<std::unique_ptr<Kept>> kept_;
  uint32_t used_ = 0;
  VkShaderModule fragment_ = VK_NULL_HANDLE;
  // draw_over binds a set of the feature's; the mask's shader reads nothing, so this one is empty.
  VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  VkDescriptorSet set_ = VK_NULL_HANDLE;
  Texture mask_;
  // The depth target the framebuffers were made with: its view, and its image's number (a new view can have the handle
  // of one that is gone).
  VkImageView depth_view_ = VK_NULL_HANDLE;
  uint64_t depth_image_ = 0;
  Counts counts_;
};

}  // namespace bf::render::features::ao
