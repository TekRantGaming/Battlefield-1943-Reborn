// The picture in picture sniper scope on our layer (task T-0214, row 21 of docs/renderer-parity.md, D168), as
// NativeXRenderer's Scope does it (Reborn 0.4.8.12, 11530c90: scope.h, the calls in renderer.cpp, the reticle's clip in
// draw.cpp; NativeXRenderer is MIT, Copyright (c) 2026 Gustavo Garcia), on our Vulkan backend.
//
// While the game's sniper scope is up only its lens is magnified and the world around it stays in view. Each frame the
// view is not zoomed, the game's composite (before the HUD) is remembered with the camera it was seen from (remember),
// the first person weapon left out by the view's depth. While the scope is up, right after the game's scope mask pass
// (apply), the lens keeps the middle of the pass's picture in a smaller circle, and around it the remembered view is
// drawn turned to where the camera looks now, softened (a coarser mip) and darkened, with a dark rim. The game's
// reticle, drawn later among the HUD's draws, is cut to the lens's square (lens_square, reticle_clip).
//
// The shaders are NativeXRenderer's text, compiled by shaders.py into scope_spirv.inc. Each pass is drawn as its
// DiligentCore draws it: one triangle over a viewport flipped in y (D19), the samplers of its PassFor, the remembered
// view in half floats with its whole mip chain made by linear blits (DiligentCore's GenerateMips on Vulkan).
//
// Host C++20 with the Vulkan headers. Nothing of the game, ReXGlue, NativeXRenderer or DiligentCore. One thread at a
// time.
#pragma once
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "../../backend/backend.h"

namespace bf::render::features::extras {

// The zoom below which the game's scope view counts as a sniper scope's (renderer.cpp kScopeZoom).
constexpr float kScopeZoom = 0.6f;

// The camera a view was seen from: its right, up and back in the world, and the tangent of half its vertical field of
// view (the API's ScopeView gives them).
struct ScopeCamera {
  float right[3] = {1, 0, 0}, up[3] = {0, 1, 0}, back[3] = {0, 0, 1};
  float tan_half_v = 0.5f;
};

// An image a pass reads or draws into: slice 0 of a 2D image, one sample. `sampled` is a 2D view (the depth aspect of a
// depth image), `attachment` a colour view a pass draws with (null for one only read). The layout, stages and access
// of its last use; the calls leave them as they leave the image.
struct Image {
  VkImage image = VK_NULL_HANDLE;
  VkImageView attachment = VK_NULL_HANDLE, sampled = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkImageAspectFlags aspects = VK_IMAGE_ASPECT_COLOR_BIT;  // every aspect of the image (for its barriers)
  uint32_t width = 0, height = 0;
  VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
  VkPipelineStageFlags stages = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
  VkAccessFlags access = 0;
};

// The lens's square in the pixels of a `width` x `height` picture (Scope::LensSquare).
void lens_square(uint32_t width, uint32_t height, int& left, int& top, int& right, int& bottom);

// The reticle's pieces (draw.cpp, SetScopeClip): the HUD sprite shaders' quads drawn into a target of the output's
// size, whose place in clip space (HudClipExtent: x0, x1, y0, y1) is a quarter of the screen or more one way. Such a
// draw's scissor is cut to the lens's square (`clip`: left, top, right, bottom; empty when right <= left).
constexpr uint64_t kReticleVertex = 0xBCFA50F3EA22BAE7ull, kReticlePixel = 0x90AC5F14E9463FB2ull;
bool is_reticle_piece(uint64_t vertex_hash, uint64_t pixel_hash, bool output_sized, bool placed, const double (&e)[4]);
struct Rect {
  int32_t left = 0, top = 0, right = 0, bottom = 0;
};
void reticle_clip(Rect& scissor, const Rect& clip);

// What DrawPath::HudClipExtent reads of a draw. `vertices` (null: none) are an inline draw's vertices as the guest wrote
// them (big endian), `size` bytes, `count` of them (VGT_DRAW_INITIATOR >> 16): NativeXRenderer's copies when the draw
// has exactly one, the stream of vertex fetch constant 95. `registers` are the vertex shader's 256 float constants
// (four floats each, the register file's values) and `float_bitmap` the ones it reads; null or `kept` false: the draw
// path kept none this draw (keeps_vertex_constants), so the draw is not placed.
struct HudDraw {
  const uint8_t* vertices = nullptr;
  uint32_t size = 0, count = 0;
  const float* registers = nullptr;
  uint64_t float_bitmap[4] = {};
  bool kept = false;
};
// InlineExtent: the x and y extent of the vertices' first two floats (lo x, hi x, lo y, hi y). False with no vertices,
// a count of 0, or fewer than 8 bytes a vertex.
bool inline_extent(const uint8_t* vertices, uint32_t size, uint32_t count, float out[4]);
// DrawPath::HudClipExtent: the draw's quad placed in clip space by its constants (x0, x1, y0, y1). False: not placed.
bool hud_clip_extent(const HudDraw& draw, double out[4]);

// Whether DrawPath::DrawInternal keeps the vertex shader's constants of a draw (its `keep`), which the reticle's test
// needs: the object motion (SetObjectMotion), the camera vote, tick interpolation, the night's model lamps
// (SetModelLamps given counts), the HUD's classes with the aspect box, or the planar reflection this frame. With none of
// them (the default settings by day at 16:9) NativeXRenderer never cuts the reticle.
struct KeepState {
  bool object_motion = false, camera_vote = false, tick_interpolation = false, model_lamps = false;
  bool hud_classify = false, aspect_box = false, planar = false;
};
bool keeps_vertex_constants(const KeepState& s);

class Scope {
 public:
  Scope() = default;
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;
  ~Scope() { destroy(); }

  // The device must have dynamic rendering. Pipelines are made at their first use.
  bool create(backend::Device& device, backend::Allocator& allocator, std::string* error);
  // Asks for every pipeline that draws over a picture of this format, for the workers to make before (backend/pool.h).
  static void rehearse(backend::Device& device, backend::Allocator& allocator, VkFormat format);
  // Frees everything. The GPU must be done with every pass.
  void destroy();

  // Not scoped: `texture` (the composite) kept with the camera now (Scope::Remember). `weapon_depth` (null: none) is
  // the view's depth at its end, `depth_uv` the share of it the view covers. Records outside any render pass.
  bool remember(VkCommandBuffer cmd, Image& texture, const ScopeCamera& camera, Image* weapon_depth,
                const float (&depth_uv)[2]);
  // Scoped: the picture in picture drawn over `target` (the scope mask pass's target), `camera` the camera now with the
  // unzoomed field of view (Scope::Apply). Records outside any render pass.
  bool apply(VkCommandBuffer cmd, Image& target, const ScopeCamera& camera);
  // At Present (Scope::EndFrame), and once a frame after its submit: textures replaced are freed when the GPU is past.
  void end_frame();
  uint64_t take_applied() {
    const uint64_t n = applied_;
    applied_ = 0;
    return n;
  }
  void forget() { have_around_ = false; }
  bool have_around() const { return have_around_; }
  // NXR_SCOPE_DEBUG (research): the world around the lens red.
  void set_debug(bool on) { debug_ = on; }

  // NativeXRenderer's constants (scope.h Constants).
  static constexpr float kLensRadius = 0.30f;  // the lens's radius, a share of the screen's height
  static constexpr float kRimWidth = 0.018f;   // its dark rim
  static constexpr float kAround = 0.45f;      // how much darker the world around the lens is

 private:
  struct Texture {
    backend::Image image;
    VkImageView view = VK_NULL_HANDLE;         // every mip
    VkImageView level0 = VK_NULL_HANDLE;       // mip 0, to draw into
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    uint32_t mips = 1;
  };
  struct Pipeline {
    VkFormat format = VK_FORMAT_UNDEFINED;
    bool remember = false;
    VkPipeline pipeline = VK_NULL_HANDLE;
  };
  struct Retired {
    Texture texture;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    uint32_t frames = 0;
    uint64_t point = 0;
  };

  const Pipeline* pipeline(VkFormat format, bool remember);
  bool ensure(Texture& t, const Image& like, bool mips);
  void free_texture(Texture& t);
  VkDescriptorSet descriptor_set(VkDescriptorSetLayout layout);
  void draw(VkCommandBuffer cmd, const Pipeline& p, VkPipelineLayout layout, VkDescriptorSet set, VkImageView target,
            uint32_t width, uint32_t height);

  backend::Device* device_ = nullptr;
  backend::Allocator* allocator_ = nullptr;
  VkSampler point_ = VK_NULL_HANDLE, linear_ = VK_NULL_HANDLE;
  VkShaderModule vs_ = VK_NULL_HANDLE, ps_ = VK_NULL_HANDLE, remember_ps_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE, remember_set_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout layout_ = VK_NULL_HANDLE, remember_layout_ = VK_NULL_HANDLE;
  std::deque<Pipeline> pipelines_;  // stable addresses
  backend::Buffer constants_;      // two slots: the scope's (0) and the remembered view's (256)
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  std::vector<Retired> retired_;
  Texture zoomed_, around_;
  ScopeCamera remembered_;
  bool have_around_ = false, mips_stale_ = false, debug_ = false;
  uint64_t frame_ = 0, remembered_at_ = 0, applied_ = 0;
};

}  // namespace bf::render::features::extras
