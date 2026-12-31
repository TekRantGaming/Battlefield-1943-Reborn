// The samplers of a draw (task T-0041, item 4 of docs/renderer-draw.md "What is left", the sampler half).
//
// A translated shader names each of its samplers by a fetch constant and the filters its fetch instruction sets
// (shader_info.h, SamplerBinding). The sampler a draw binds there is the one NativeXRenderer makes today: its
// Textures::Sampler and FindSampler (textures.cpp), which take the SDK's rules (texture_util's
// GetClampModesForDimension and GetSubresourcesFromFetchConstant) and hand a DiligentCore SamplerDesc to
// DiligentCore's Vulkan backend (SamplerVkImpl and VulkanTypeConversions). This file gives the
// VkSamplerCreateInfo that chain gives Vulkan, field for field:
//
// - Filters: each filter of the binding, or the fetch constant's where the binding says so. With an aniso filter
//   other than off, all three are linear with anisotropy on. Otherwise a filter is linear only when it is linear:
//   the base map and the fetch constant's own value 3 are point.
// - The aniso filter: at most 16:1, then lowered while the device cannot do it; the anisotropy is 1 << (n - 1).
//   `anisotropic_override` (NativeXRenderer's D44, -1 off) forces one onto textures with mips, linear filters and
//   no base map.
// - Address modes: repeat, clamp to edge (also for clamp to halfway), clamp to border, and mirrored repeat for
//   the four mirror modes. A cube's are all clamp to edge (the SDK's rule). Only the dimension's axes are taken.
// - The border: opaque white for the white border color, transparent black for the three others.
// - LOD: from the first mip the texture has (GetSubresourcesFromFetchConstant), to 1000, or to that plus 0.25
//   with the base map. The bias is the one passed (NativeXRenderer's reduced scale, D49).
// - `point`: the fetch reads a depth resolve's words (NativeXRenderer's D64 and D113): all point, no anisotropy.
//
// Samplers are kept by NativeXRenderer's key. That key holds the bias in steps of 1/256, so two draws whose biases
// differ by less share the sampler made first, as there.
//
// Plain C++20 with the standard library and the Vulkan headers. Nothing of ReXGlue, NativeXRenderer or
// DiligentCore. Threads: one thread at a time.
#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>

#include "../../backend/backend.h"
#include "shader_info.h"

namespace bf::render::draw {

// What the device gives the samplers.
struct SamplerLimits {
  bool anisotropy = false;            // the samplerAnisotropy feature is on
  float max_sampler_anisotropy = 1;   // VkPhysicalDeviceLimits::maxSamplerAnisotropy
};
SamplerLimits sampler_limits(const backend::Device& device);

// The fields of VkSamplerCreateInfo a draw's sampler sets. The others are 0: no flags, no compare (the compare
// operation is NEVER), normalized coordinates.
struct SamplerParameters {
  VkFilter mag_filter = VK_FILTER_NEAREST;
  VkFilter min_filter = VK_FILTER_NEAREST;
  VkSamplerMipmapMode mipmap_mode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  VkSamplerAddressMode address_u = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  VkSamplerAddressMode address_v = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  VkSamplerAddressMode address_w = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  float mip_lod_bias = 0;
  VkBool32 anisotropy_enable = VK_FALSE;
  float max_anisotropy = 0;
  float min_lod = 0, max_lod = 0;
  VkBorderColor border_color = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
};

struct SamplerChoice {
  uint64_t key = 0;  // NativeXRenderer's key of FindSampler
  SamplerParameters parameters;
};

// The sampler of a binding for the six words of its fetch constant (as numbers, the fetch slot's words read in the
// guest's byte order). Without the samplerAnisotropy feature anisotropy stays off (NativeXRenderer would turn it on
// regardless, which Vulkan does not allow); everything else is the same.
SamplerChoice choose_sampler(const uint32_t fetch[6], const SamplerBinding& binding, float lod_bias, bool point,
                             int32_t anisotropic_override, const SamplerLimits& limits);

VkSamplerCreateInfo sampler_create_info(const SamplerParameters& parameters);

class Samplers {
 public:
  Samplers() = default;
  Samplers(const Samplers&) = delete;
  Samplers& operator=(const Samplers&) = delete;
  ~Samplers() { destroy(); }

  bool create(backend::Device& device, std::string* error);
  // The GPU must be done with every sampler.
  void destroy();

  // The sampler of a binding. VK_NULL_HANDLE when vkCreateSampler failed; a key that failed stays failed, as in
  // NativeXRenderer.
  VkSampler get(const uint32_t fetch[6], const SamplerBinding& binding, float lod_bias = 0.0f, bool point = false);
  // N06 (task T-0245, NativeXRenderer 0.4.8.7's DiligentCore patch 0012): what a view gets in place of a sampler
  // that failed, the device's fallback sampler (backend.h). No view is drawn without a sampler.
  VkSampler fallback() { return device_ ? device_->fallback_sampler("a sampler that failed") : VK_NULL_HANDLE; }
  // What a key's sampler was made with, or nullptr.
  const SamplerParameters* parameters(uint64_t key) const;

  // NativeXRenderer's anisotropic_override (D44): -1 the game's filters, 0 to 5 an aniso filter forced.
  int32_t anisotropic_override = -1;
  // Whether the shaders take a texture's offsets ready made with its fetch constant (translator_config.h, SentTexture).
  bool ready_offsets = false;
  // The fetch words a draw sends to its shaders, which sample the constants of `used`: `fetch`, or `changed`, its copy.
  // NativeXRenderer's rule of 13 Nov 2026: with a filter of 2x and more forced, a texture's own negative LOD bias (word
  // 4, bits 12 to 21, which the translated shaders scale their gradients by) is taken as none. The game sets it to
  // sharpen a trilinear picture of 720 lines; with the filter it only makes far ground sparkle.
  const uint32_t* sent_fetch(const uint32_t (&fetch)[32][6], uint32_t used, uint32_t (&changed)[32][6]) const;
  // The same, written to `out`, which is not read. For a later draw with the same words: `sampled`, the constants
  // `out` holds as a draw sends them that samples them, and `fetched`, those it holds as they are.
  void send_fetch(const uint32_t (&fetch)[32][6], uint32_t used, uint32_t (*out)[6], uint32_t& sampled,
                  uint32_t& fetched) const;
  // Word 4 of a constant that a draw samples, as it is sent.
  uint32_t sent_word_4(uint32_t word) const {
    constexpr uint32_t kBias = 0x3FFu << 12, kNegative = 1u << 21;
    return changes_fetch() && (word & kNegative) ? word & ~kBias : word;
  }
  // Whether a filter is forced that has the words changed.
  bool changes_fetch() const { return anisotropic_override >= 2 && anisotropic_override <= 5; }
  size_t count() const { return samplers_.size(); }
  uint32_t failures() const { return failures_; }
  const SamplerLimits& limits() const { return limits_; }

 private:
  struct Entry {
    VkSampler sampler = VK_NULL_HANDLE;
    SamplerParameters parameters;
  };
  backend::Device* device_ = nullptr;
  SamplerLimits limits_;
  std::unordered_map<uint64_t, Entry> samplers_;
  uint32_t failures_ = 0;
};

}  // namespace bf::render::draw
