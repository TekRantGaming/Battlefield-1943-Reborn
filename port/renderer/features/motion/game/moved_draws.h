// What the features with motion vectors share in the game: a target of the game's in a screen pass, and the draws that
// moved by themselves drawn again into the vectors, as NativeXRenderer 0.4.8.12 does it (draw.cpp DrawObjectMotion;
// ../NOTICE). Called on the thread that uses the session.
#pragma once
#include <cstdint>

#include "../../../draw/src/session.h"
#include "../screen_passes.h"

namespace bf::render::features::motion {

// A target of the game's as the passes take it, and its place in the frame given back.
struct Borrowed : ScreenImage {
  explicit Borrowed(draw::Target& target) : from(&target) {
    image = target.image.handle;
    attachment = target.attachment;
    sampled = target.sampled;
    format = target.format;
    aspects = target.aspects();
    width = target.width, height = target.height;
    layer = target.away ? target.layer : 0;
    layout = target.layout, stages = target.stages, access = target.access;
  }
  Borrowed(const Borrowed&) = delete;
  Borrowed& operator=(const Borrowed&) = delete;
  ~Borrowed() { from->layout = layout, from->stages = stages, from->access = access; }
  draw::Target* from;
};

// The draws that moved: each with last frame's constants and this frame's, where its depth is still the nearest.
class MovedDraws {
 public:
  // Another pixel shader than motion_blur.h's moved_pixel_shader, with its inputs. Before the first use.
  void take_shader(const uint32_t* words, size_t bytes) { words_ = words, bytes_ = bytes; }
  // Before the first use in a frame.
  void begin_frame(backend::Device& device);
  // Before the draws over a depth target. False: not in this frame.
  bool begin(draw::HostDraws& draws, backend::Device& device, const draw::Target& depth);
  // `previous`: the constants of its vertex shader in the last frame, packed. The depth's and the vectors' use is
  // kDraw.
  void draw(VkCommandBuffer cmd, const draw::RecordedDraw& drawn, const float* previous, const draw::Target& depth,
            const ScreenImage& depths, const ScreenImage& vectors);
  void end(VkCommandBuffer cmd) { draws_->end_pass(cmd); }

  uint64_t drawn() const { return drawn_; }
  uint64_t waiting() const { return waiting_; }          // draws whose pipeline was not there yet
  draw::DrawResult refused() const { return refused_; }  // why the last of them was not drawn

 private:
  bool make(backend::Device& device);
  const draw::Pipelines::Shader* moving(const draw::RecordedDraw& drawn);

  draw::HostDraws* draws_ = nullptr;
  const uint32_t* words_ = nullptr;
  size_t bytes_ = 0;
  VkShaderModule shader_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout layout_ = VK_NULL_HANDLE;
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  VkDescriptorSet set_ = VK_NULL_HANDLE;
  bool failed_ = false;
  // The framebuffers: the depth view they were made with, its image's number, and the submit of their last use.
  VkImageView over_depth_ = VK_NULL_HANDLE;
  uint64_t over_image_ = 0, over_point_ = 0;
  bool used_ = false;
  uint64_t drawn_ = 0, waiting_ = 0;
  draw::DrawResult refused_ = draw::DrawResult::kDrawn;
};

}  // namespace bf::render::features::motion
