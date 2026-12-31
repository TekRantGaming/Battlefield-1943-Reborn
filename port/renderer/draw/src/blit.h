// The copies of a resolve on the host (task T-0041, item 5 of docs/renderer-draw.md "What is left", the copy half):
// a host target copied into a host texture with what the guest's copy does on the way, as NativeXRenderer's Blitter
// does them (its blit.h and blit.cpp), on our backend.
//
// Each copy is one triangle that covers the destination rectangle, in a render pass of its own with the one target,
// and a pixel shader that reads the source. The shaders are ours, in GLSL (../shaders), compiled to SPIR-V by
// test/run.py with our glslang into blit_spirv.inc. The kinds are those a resolve uses:
//
// - kColor: texel by texel. The value in the guest's range (a 2_10_10_10_FLOAT source within the 7e3 range and 2 bit
//   alpha, a 16 bit fixed point source within minus 32 to 32), red and blue swapped when asked, times the factor of
//   the exponent bias.
// - kDepth: texel by texel, the depth in every channel of a color texture.
// - kColorScaled: to another size, filtered (a linear filter that clamps to the edge), then swapped, in the guest's
//   range, swizzled and scaled as above.
// - kDepthScaled: to another size, the nearest texel, the depth in every channel.
// - kDepthStencilPacked: the 32 bit words a depth and stencil resolve writes to memory, as RGBA8 texels (D64).
//
// The copies of host MSAA (task T-0222, targets.h's twins), as NativeXRenderer's MsaaDown and MsaaUp make them:
//
// - kColorMsaa: a multisampled color texture into a texture of one sample, texel by texel, its samples averaged (each
//   in the guest's range) or one of them taken, swapped and scaled as kColor.
// - kDepthMsaaToDepth: one sample of a multisampled depth texture into a depth target, texel by texel.
// - kDepthToDepth: a depth texture into a depth target, the nearest texel (the up copy, into every sample).
// - kColorDelta: the source less `before` (BlitOptions::before), added to what the target holds (the up copy of a
//   float twin after an effect wrote its texture).
//
// kColor also copies into a multisampled target (the up copy of a color twin): every sample of a pixel takes the
// texel. NativeXRenderer's other kinds (presenting, the gamma ramp, its upscaler, the fills) are not here.
//
// As there, the viewport is flipped in y (DiligentCore's Vulkan backend flips every viewport, NativeXRenderer's D19)
// and the vertex shader flips its coordinate back, so a scaled copy samples the same points.
//
// Host C++20 with the Vulkan headers. Nothing of ReXGlue, NativeXRenderer or DiligentCore. Threads: one thread at a
// time.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "../../backend/backend.h"

namespace bf::render::draw {

enum class BlitSource : uint8_t {
  kColor,
  kDepth,
  kColorScaled,
  kDepthScaled,
  kDepthStencilPacked,
  kColorMsaa,         // sampler2DMS: the samples averaged, or one taken (BlitOptions::samples, sample)
  kDepthMsaaToDepth,  // sampler2DMS: one sample of a multisampled depth texture into a depth target
  kDepthToDepth,      // a depth texture into a depth target, the nearest texel
  kColorDelta,        // the source less BlitOptions::before, added to the target
  kCount,
};

// Whether a kind writes a depth target (BlitTarget::depth) rather than a color one.
inline bool blit_writes_depth(BlitSource kind) {
  return kind == BlitSource::kDepthMsaaToDepth || kind == BlitSource::kDepthToDepth;
}

// A rectangle in texels: the first texel, then the size.
struct BlitRect {
  int32_t x = 0, y = 0;
  uint32_t width = 0, height = 0;
};

// What the copy does on the way, as NativeXRenderer's BlitOptions.
struct BlitOptions {
  bool swap_red_blue = false;
  float scale = 1.0f;      // the exponent bias, as a factor
  bool float_7e3 = false;  // the source is a 2_10_10_10_FLOAT target
  bool fixed16 = false;    // the source is a 16 bit fixed point target (k_16_16, k_16_16_16_16)
  // kColorScaled: a guest texture swizzle, 3 bits a component (0 to 3 a component, 4 the constant 0, 5 the
  // constant 1). The default is RGBA.
  uint32_t swizzle = 0 | 1 << 3 | 2 << 6 | 3 << 9;
  bool depth_float24 = false;  // kDepthStencilPacked: the depth is float24 (20e4), else unorm24
  uint32_t samples = 1;  // kColorMsaa, kDepthMsaaToDepth: the source's samples
  int32_t sample = -1;   // the sample to take; below 0: the average (kColorMsaa), the first (kDepthMsaaToDepth)
  // kColorDelta: the sampled view of what the source was before, in VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL.
  VkImageView before = VK_NULL_HANDLE;
};

// The texture a copy writes: a color view of one level and one layer, in VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
// of an image made with VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT. `width` and `height` are its size in texels. For the
// kinds that write depth (blit_writes_depth), the depth and stencil view of a depth target in
// VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL: its depth is written, its stencil kept. `samples`: the image's.
struct BlitTarget {
  VkImageView view = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  uint32_t width = 0, height = 0;
  VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
};

// The push constants of every pixel shader (shaders/blit_common.glsl).
struct BlitConstants {
  int32_t source[4];  // the first source texel, then the source rectangle's size
  int32_t target[4];  // the first target texel, swap red and blue, the swizzle
  float values[4];    // the factor, a 2_10_10_10_FLOAT source, a 16 bit fixed point source, float24 depth
  int32_t msaa[4];    // the source's samples, the sample to take (T-0222)
};
BlitConstants blit_constants(const BlitRect& from, const BlitRect& to, const BlitOptions& options);

// The pixels of the target a copy writes: `to` within the target. False when none.
bool blit_scissor(const BlitRect& to, uint32_t target_width, uint32_t target_height, VkRect2D& out);

class Blitter {
 public:
  Blitter() = default;
  Blitter(const Blitter&) = delete;
  Blitter& operator=(const Blitter&) = delete;
  ~Blitter() { destroy(); }

  // `queue` is the queue the copies are submitted on. `sets_per_pool`: descriptor sets in each pool.
  bool create(backend::Device& device, backend::Queue& queue, std::string* error, uint32_t sets_per_pool = 256);
  // The GPU must be done with every copy.
  void destroy();
  // Makes the pipelines of the copies that every match has, for a worker (backend/pool.h).
  static void rehearse(backend::Device& device);
  // The same for those that only a change of a setting asks for: host MSAA, another scaling. `unorm24` as
  // Targets::depth_unorm24.
  static void rehearse_settings(backend::Device& device, bool unorm24);

  // Records one copy into `cmd`, outside a render pass: `from` (texels of the source) to `to` (texels of the target,
  // the same size unless the copy is scaled). `source` is the sampled view of the source in
  // VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL: its color, or its depth (multisampled for kColorMsaa and
  // kDepthMsaaToDepth). `stencil` is its stencil view in that layout, for kDepthStencilPacked only. The target stays in
  // its layout. False when nothing was recorded: no view (kColorDelta: no `before`), an empty rectangle, or no
  // pipeline.
  bool copy(VkCommandBuffer cmd, BlitSource kind, VkImageView source, VkImageView stencil, const BlitRect& from,
            const BlitTarget& target, const BlitRect& to, const BlitOptions& options = {});

  // The copies recorded since the last close are in the submit with `point` on the queue. Their descriptor sets and
  // framebuffers are freed once the queue passed it.
  void close(uint64_t point);

  struct Stats {
    uint64_t copies = 0;
    uint64_t skipped = 0;  // copy returned false
    uint32_t pipelines = 0;
    uint32_t pools = 0;
  };
  const Stats& stats() const { return stats_; }

 private:
  VkRenderPass render_pass(VkFormat format, VkSampleCountFlagBits samples, bool depth);
  VkPipeline pipeline(BlitSource kind, VkFormat format, VkSampleCountFlagBits samples);
  VkDescriptorSet allocate_set();
  bool next_pool();
  void retire();

  backend::Device* device_ = nullptr;
  backend::Queue* queue_ = nullptr;
  uint32_t sets_per_pool_ = 256;
  VkShaderModule vertex_ = VK_NULL_HANDLE;
  VkShaderModule pixel_[size_t(BlitSource::kCount)] = {};
  VkSampler linear_ = VK_NULL_HANDLE, point_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout layout_ = VK_NULL_HANDLE;
  std::map<std::tuple<VkFormat, VkSampleCountFlagBits, bool>, VkRenderPass> passes_;
  // VK_NULL_HANDLE: it failed, not tried again.
  std::map<std::tuple<BlitSource, VkFormat, VkSampleCountFlagBits>, VkPipeline> pipelines_;

  struct Pool {
    VkDescriptorPool pool = VK_NULL_HANDLE;
    uint32_t used = 0;     // sets given out since its last reset
    bool open = false;     // it gave sets since the last close
    uint64_t point = 0;    // the last submit that reads its sets
    bool full = false;
  };
  std::vector<Pool> pools_;
  size_t current_ = SIZE_MAX;
  std::vector<VkFramebuffer> open_framebuffers_;  // made since the last close
  struct Closed {
    VkFramebuffer framebuffer;
    uint64_t point;
  };
  std::vector<Closed> closed_framebuffers_;
  Stats stats_;
};

}  // namespace bf::render::draw
