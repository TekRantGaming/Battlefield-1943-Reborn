// The GPU passes of our present (task T-0210, docs/renderer-feature-present.md), on our backend (T-0153): the front
// buffer through the guest's gamma ramp (D36), AMD FSR 1's EASU and RCAS, AMD CAS, NVIDIA Image Scaling's NVScaler and
// NVSharpen (D115), a clear, and the SDK's ImGui overlays (D75). They do what NativeXRenderer's kColorGamma
// (blit.cpp), its scaling passes (scaling.cpp) and its overlay (overlay.cpp) do, drawn as DiligentCore draws them for it:
// the viewport flipped in y (its D19), the scissor the output rectangle, linear and point samplers that clamp to the
// edge. NativeXRenderer is MIT, Copyright (c) 2026 Gustavo Garcia.
//
// The shaders are ours (../shaders), with AMD's and NVIDIA's headers (MIT, ../third_party), compiled to SPIR-V by
// test/run.py with our glslang into present_spirv.inc. The constant blocks are push constants.
//
// Each pixel pass is one triangle in a render pass of its own on the one target, which is stored, and loaded when the
// caller needs what it held (Before). The caller keeps the layouts: a target in VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
// every image read in VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, the storage image of NIS in VK_IMAGE_LAYOUT_GENERAL, and
// the barriers between them.
//
// Host C++20 with the Vulkan headers. Nothing of ReXGlue, NativeXRenderer or DiligentCore. One thread at a time.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "../../../backend/backend.h"
#include "rules.h"

namespace bf::render::present {

// What a pass makes of what its target held.
enum class Before : uint8_t {
  kKept,     // loaded: the texels outside the pass's rectangle stay
  kDropped,  // not loaded: the pass writes every texel that is read later
  kBlack,    // the whole target is opaque black before the pass, by the clear of the same render pass
  kCount,
};

// The image a pass writes: a colour view of one level and one layer, of an image with
// VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, `width` x `height` texels.
struct PassTarget {
  VkImageView view = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  uint32_t width = 0, height = 0;
  Before before = Before::kKept;
  // The view's image when it has VK_IMAGE_USAGE_STORAGE_BIT too and a compute pass may write it, or null.
  VkImage storage = VK_NULL_HANDLE;
};

enum class PixelPass : uint8_t { kGamma, kEasu, kRcas, kCas, kOverlay, kLayer, kCount };

// The push constants of the gamma pass (shaders/gamma.frag).
struct GammaConstants {
  int32_t source[4];  // xy: the first source texel
  int32_t target[4];  // xy: the first target texel; w: the swizzle
  int32_t ramp[4];    // x: 0 the table, 1 the piecewise linear ramp; y: 1 rounds as a 16 bit float image does
};
// The push constants of the scaling passes (shaders/scaling_common.glsl), as NativeXRenderer's DrawPass fills them.
struct ScalingConstants {
  int32_t origin[4];
  float size[4];
  float param[4];
};

// A vertex of the overlay: Dear ImGui's ImDrawVert (position, texture coordinates, an RGBA8 colour).
struct OverlayVertex {
  float x, y, u, v;
  uint32_t color;
};
static_assert(sizeof(OverlayVertex) == 20);

// One draw of an overlay batch: indexed triangles with a texture (its view in VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
// and a scissor in the target's pixels.
struct OverlayDraw {
  uint32_t first_index = 0, index_count = 0;
  int32_t base_vertex = 0;
  VkImageView texture = VK_NULL_HANDLE;
  VkRect2D scissor{};
};

class Passes {
 public:
  Passes() = default;
  Passes(const Passes&) = delete;
  Passes& operator=(const Passes&) = delete;
  ~Passes() { destroy(); }

  // `upload` makes NIS's coefficient textures (a submit, waited for). `arch` picks NIS's block sizes. A GPU that cannot
  // run NIS gets all the rest: nis_runs is false then, and nis_error says why.
  bool create(backend::Device& device, backend::Allocator& allocator, backend::CommandPool& upload, NisArch arch,
              std::string* error);
  bool nis_runs() const { return nis_runs_; }
  const std::string& nis_error() const { return nis_error_; }
  // The GPU must be done with every pass.
  void destroy();

  // The front buffer `source` (`size` texels from its top left) through the ramp (`ramp`, 256 x 4 of R32_UINT) into
  // `target` at `x`, `y`, read through the guest `swizzle`. NativeXRenderer's Blitter::Copy of kColorGamma with
  // both rectangles at 0, 0. `cut`: the values as they come out of the RGBA16F image that is left out.
  bool gamma(VkCommandBuffer cmd, VkImageView source, VkImageView ramp, Size size, uint32_t swizzle, bool pwl,
             const PassTarget& target, int32_t x = 0, int32_t y = 0, bool cut = false);
  // `source` laid over `target`, both of `size`, from the top left on: its colours are already times its alpha.
  bool layer(VkCommandBuffer cmd, VkImageView source, Size size, const PassTarget& target);

  // One of EASU, RCAS and CAS: `source` (its top left `in`) into `to` of `target`, `param` the pass's sharpness.
  // NativeXRenderer's Scaling::DrawPass.
  bool scaling(VkCommandBuffer cmd, PixelPass pass, VkImageView source, Size in, const PassTarget& target,
               const Rect& to, float param);
  // NVScaler (`scaler`) or NVSharpen with `config`, reading `source`, writing the storage view `storage` of an RGBA16F
  // image, for an output of `out`. NativeXRenderer's Scaling::DispatchNis after its constants. `window`: `storage` is
  // the window's own image, of a format of nis_writes, and the picture goes to the config's kOutputViewportOrigin in it.
  bool nis(VkCommandBuffer cmd, bool scaler, VkImageView source, const NisConfig& config, VkImageView storage,
           Size out, bool window = false);
  // Whether NIS can write a window's image of this format itself.
  bool nis_writes(VkFormat format) const {
    return nis_runs_ && nis_pipelines_[2] && nis_pipelines_[3] && format == VK_FORMAT_R8G8B8A8_UNORM;
  }
  // The whole of `target` set to `rgba` (ClearRenderTarget).
  bool clear(VkCommandBuffer cmd, const PassTarget& target, const float (&rgba)[4]);
  // An overlay batch over `target`: `vertices` and `indices` (16 bit) at their offsets, the coordinate space mapped to
  // the target by `scale_offset`, each draw with its texture and scissor. NativeXRenderer's Overlay::Render.
  bool overlay(VkCommandBuffer cmd, const PassTarget& target, VkBuffer vertices, VkDeviceSize vertex_offset,
               VkBuffer indices, VkDeviceSize index_offset, const float (&scale_offset)[4],
               const std::vector<OverlayDraw>& draws);

  // The passes recorded since the last close are in the submit with `point`. Their descriptor sets and framebuffers
  // are freed once the queue passed it.
  void close(uint64_t point);

  NisBlocks nis_blocks(bool scaler) const { return scaler ? nis_scaler_ : nis_sharpen_; }

  struct Stats {
    uint64_t passes = 0, dispatches = 0, overlay_draws = 0, skipped = 0;
    uint32_t pipelines = 0, pools = 0;
  };
  const Stats& stats() const { return stats_; }

 private:
  VkRenderPass render_pass(VkFormat format, Before before = Before::kKept);
  VkPipeline pipeline(PixelPass pass, VkFormat format);
  VkDescriptorSet allocate_set(bool compute);
  bool next_pool();
  void retire();
  // Begins a render pass on `target` over `area` (the whole target when it is cleared). False when it could not.
  bool begin(VkCommandBuffer cmd, const PassTarget& target, const VkRect2D& area);
  void flipped_viewport(VkCommandBuffer cmd, const Rect& to);

  backend::Device* device_ = nullptr;
  backend::Queue* queue_ = nullptr;
  backend::Allocator* allocator_ = nullptr;
  NisBlocks nis_scaler_, nis_sharpen_;
  VkShaderModule vertex_ = VK_NULL_HANDLE, overlay_vertex_ = VK_NULL_HANDLE;
  VkShaderModule pixel_[size_t(PixelPass::kCount)] = {};
  VkShaderModule nis_modules_[4] = {};  // sharpen, scaler, and both into the window's image
  VkSampler linear_ = VK_NULL_HANDLE, point_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout pixel_layout_ = VK_NULL_HANDLE, nis_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout pixel_pipeline_layout_ = VK_NULL_HANDLE, nis_pipeline_layout_ = VK_NULL_HANDLE;
  VkPipeline nis_pipelines_[4] = {};  // as nis_modules_
  bool nis_runs_ = false;
  std::string nis_error_;
  std::map<std::pair<VkFormat, Before>, VkRenderPass> passes_;
  std::map<std::pair<PixelPass, VkFormat>, VkPipeline> pipelines_;  // VK_NULL_HANDLE: it failed, not tried again
  backend::Image coef_scaler_, coef_usm_;
  VkImageView coef_scaler_view_ = VK_NULL_HANDLE, coef_usm_view_ = VK_NULL_HANDLE;

  struct Pool {
    VkDescriptorPool pool = VK_NULL_HANDLE;
    uint32_t used = 0;
    bool open = false;
    uint64_t point = 0;
    bool full = false;
  };
  std::vector<Pool> pools_;
  size_t current_ = SIZE_MAX;
  std::vector<VkFramebuffer> open_framebuffers_;
  struct Closed {
    VkFramebuffer framebuffer;
    uint64_t point;
  };
  std::vector<Closed> closed_framebuffers_;
  Stats stats_;
};

}  // namespace bf::render::present
