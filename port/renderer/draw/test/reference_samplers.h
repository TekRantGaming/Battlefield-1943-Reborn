// The interface between the test of the samplers (test_samplers.cpp, our side) and its reference (nxr_samplers.cc:
// NativeXRenderer's own FindSampler and AddressMode, and DiligentCore's own SamplerVkImpl body and Vulkan type
// conversions, taken by run.py from the trees in local/ and built with the SDK's and DiligentCore's headers). Plain
// types only, so neither side sees the other's headers.
#pragma once
#include <cstdint>

namespace ref {

// The VkSamplerCreateInfo DiligentCore hands to Vulkan, field for field (enums as numbers).
struct SamplerInfo {
  uint32_t s_type, has_next, flags;
  uint32_t mag_filter, min_filter, mipmap_mode;
  uint32_t address_u, address_v, address_w;
  float mip_lod_bias;
  uint32_t anisotropy_enable;
  float max_anisotropy;
  uint32_t compare_enable, compare_op;
  float min_lod, max_lod;
  uint32_t border_color, unnormalized;
};

struct SamplerCall {
  uint32_t fetch[6];  // the fetch constant's words as numbers
  uint32_t fetch_constant, mag_filter, min_filter, mip_filter, aniso_filter;  // the shader's SamplerBinding
  float lod_bias;
  bool point;                    // FindSampler's `point` (Textures::ReadsPacked)
  int32_t anisotropic_override;  // the cvar
  float max_sampler_anisotropy;  // VkPhysicalDeviceLimits, also DiligentCore's AdapterInfo.Sampler.MaxAnisotropy
};

// Empties NativeXRenderer's sampler map (Textures::samplers_).
void reset_samplers();
// NativeXRenderer's FindSampler for the call, with its map as it is, and what DiligentCore's SamplerVkImpl gives
// Vulkan for the SamplerDesc of the sampler it returns. `created`: whether FindSampler made a new sampler.
SamplerInfo nxr_sampler(const SamplerCall& call, bool* created);

}  // namespace ref
