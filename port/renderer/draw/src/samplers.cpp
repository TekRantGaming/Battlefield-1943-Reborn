// The samplers of a draw (task T-0041). samplers.h says what is done and where the rules come from.
#include "samplers.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

#include "../../resources/src/fetch.h"
#include "../../shaders/translator_config.h"

namespace bf::render::draw {

namespace {

// xenos::TextureFilter, xenos::AnisoFilter, xenos::ClampMode, xenos::BorderColor and xenos::DataDimension.
enum : uint32_t { kPoint = 0, kLinear = 1, kBaseMap = 2, kUseFetchConst = 3 };
enum : uint32_t { kAnisoDisabled = 0, kAniso1 = 1, kAniso16 = 5, kAnisoUseFetchConst = 7 };
enum : uint32_t {
  kRepeat = 0,
  kClampToEdge = 2,
  kClampToHalfway = 4,
  kClampToBorder = 6,
};
enum : uint32_t { kBorderWhite = 1 };
enum : uint32_t { kDim1D = 0, kDim2D = 1, kDim3D = 2, kDimCube = 3 };

constexpr uint32_t bits(uint32_t word, uint32_t low, uint32_t count) { return (word >> low) & ((1u << count) - 1); }

// NativeXRenderer's AddressMode, then DiligentCore's AddressModeToVkAddressMode.
VkSamplerAddressMode address_mode(uint32_t clamp) {
  switch (clamp) {
    case kRepeat:
      return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case kClampToEdge:
    case kClampToHalfway:
      return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case kClampToBorder:
      return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    default:
      // The mirror modes. NativeXRenderer maps mirror once to mirrored repeat too (DiligentCore does not enable
      // samplerMirrorClampToEdge).
      return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
  }
}

}  // namespace

SamplerLimits sampler_limits(const backend::Device& device) {
  SamplerLimits limits;
  limits.anisotropy = device.features.sampler_anisotropy;
  limits.max_sampler_anisotropy = device.properties.limits.maxSamplerAnisotropy;
  return limits;
}

SamplerChoice choose_sampler(const uint32_t fetch[6], const SamplerBinding& binding, float lod_bias, bool point,
                             int32_t anisotropic_override, const SamplerLimits& limits) {
  // GetClampModesForDimension: clamp to edge, then the axes of the dimension from the fetch constant; a cube
  // keeps all three at clamp to edge.
  const uint32_t dimension = bits(fetch[5], 9, 2);
  uint32_t clamp_x = kClampToEdge, clamp_y = kClampToEdge, clamp_z = kClampToEdge;
  if (dimension == kDim3D) clamp_z = bits(fetch[0], 16, 3);
  if (dimension == kDim3D || dimension == kDim2D) clamp_y = bits(fetch[0], 13, 3);
  if (dimension != kDimCube) clamp_x = bits(fetch[0], 10, 3);

  auto pick = [](uint32_t binding_filter, uint32_t fetch_filter) {
    return binding_filter == kUseFetchConst ? fetch_filter : binding_filter;
  };
  uint32_t mag = pick(binding.mag_filter, bits(fetch[3], 19, 2));
  uint32_t min = pick(binding.min_filter, bits(fetch[3], 21, 2));
  uint32_t mip = pick(binding.mip_filter, bits(fetch[3], 23, 2));
  uint32_t aniso = binding.aniso_filter == kAnisoUseFetchConst ? bits(fetch[3], 25, 3) : binding.aniso_filter;
  if (point) {
    mag = min = mip = kPoint;
    aniso = kAnisoDisabled;
  }

  resources::FetchWords words;
  for (uint32_t i = 0; i < 6; ++i) words.dword[i] = fetch[i];
  const resources::Subresources sub = resources::subresources(resources::read_fetch(words));
  const uint32_t mip_min_level = sub.mip_min_level, mip_max_level = sub.mip_max_level;
  const bool base_map = mip == kBaseMap;
  // D44: textures with mips, linear filters and no base map.
  if (anisotropic_override > -1 && anisotropic_override < 6 && mip_max_level > mip_min_level && !base_map &&
      mag == kLinear && min == kLinear && (mip == kPoint || mip == kLinear)) {
    aniso = uint32_t(anisotropic_override);
  }
  aniso = std::min(aniso, uint32_t(kAniso16));
  // DiligentCore's AdapterInfo.Sampler.MaxAnisotropy: the limit cut to 8 bits, and NativeXRenderer takes at least 1.
  const uint32_t supported = std::max<uint32_t>(uint32_t(uint8_t(limits.max_sampler_anisotropy)), 1);
  while (aniso > kAniso1 && (1u << (aniso - 1)) > supported) --aniso;
  const uint32_t border = bits(fetch[5], 0, 2);

  SamplerChoice choice;
  // NativeXRenderer's key: the bias in 1/256 steps, as a 16 bit number.
  const uint16_t bias_steps = uint16_t(int16_t(std::lround(lod_bias * 256.0f)));
  choice.key = uint64_t(clamp_x) | uint64_t(clamp_y) << 3 | uint64_t(clamp_z) << 6 | uint64_t(mag) << 9 |
               uint64_t(min) << 11 | uint64_t(mip) << 13 | uint64_t(aniso) << 15 | uint64_t(border) << 18 |
               uint64_t(mip_min_level) << 20 | uint64_t(bias_steps) << 24;

  SamplerParameters& p = choice.parameters;
  if (aniso != kAnisoDisabled) {
    // FILTER_TYPE_ANISOTROPIC for all three: linear, with anisotropy.
    p.mag_filter = p.min_filter = VK_FILTER_LINEAR;
    p.mipmap_mode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    if (limits.anisotropy) {
      p.anisotropy_enable = VK_TRUE;
      // DiligentCore's clamp to [1, maxSamplerAnisotropy], in its order of tests.
      const float wanted = float(1u << (aniso - kAniso1)), limit = limits.max_sampler_anisotropy;
      p.max_anisotropy = wanted < 1.0f ? 1.0f : (wanted > limit ? limit : wanted);
    }
  } else {
    p.mag_filter = mag == kLinear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    p.min_filter = min == kLinear ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    p.mipmap_mode = mip == kLinear ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
  }
  p.address_u = address_mode(clamp_x);
  p.address_v = address_mode(clamp_y);
  p.address_w = address_mode(clamp_z);
  p.border_color = border == kBorderWhite ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
  p.mip_lod_bias = lod_bias;
  p.min_lod = float(mip_min_level);
  p.max_lod = base_map ? p.min_lod + 0.25f : 1000.0f;
  return choice;
}

VkSamplerCreateInfo sampler_create_info(const SamplerParameters& p) {
  VkSamplerCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  info.magFilter = p.mag_filter;
  info.minFilter = p.min_filter;
  info.mipmapMode = p.mipmap_mode;
  info.addressModeU = p.address_u;
  info.addressModeV = p.address_v;
  info.addressModeW = p.address_w;
  info.mipLodBias = p.mip_lod_bias;
  info.anisotropyEnable = p.anisotropy_enable;
  info.maxAnisotropy = p.max_anisotropy;
  info.compareEnable = VK_FALSE;
  info.compareOp = VK_COMPARE_OP_NEVER;
  info.minLod = p.min_lod;
  info.maxLod = p.max_lod;
  info.borderColor = p.border_color;
  info.unnormalizedCoordinates = VK_FALSE;
  return info;
}

bool Samplers::create(backend::Device& device, std::string* error) {
  destroy();
  if (!device.handle || !device.fn.vkCreateSampler || !device.fn.vkDestroySampler) {
    if (error) *error = "samplers: no device";
    return false;
  }
  device_ = &device;
  limits_ = sampler_limits(device);
  return true;
}

void Samplers::destroy() {
  if (device_) {
    for (auto& [key, entry] : samplers_) {
      if (entry.sampler) device_->fn.vkDestroySampler(device_->handle, entry.sampler, nullptr);
    }
  }
  samplers_.clear();
  failures_ = 0;
  device_ = nullptr;
}

VkSampler Samplers::get(const uint32_t fetch[6], const SamplerBinding& binding, float lod_bias, bool point) {
  const SamplerChoice choice = choose_sampler(fetch, binding, lod_bias, point, anisotropic_override, limits_);
  auto [it, added] = samplers_.try_emplace(choice.key);
  if (!added) return it->second.sampler;
  it->second.parameters = choice.parameters;
  if (!device_) return VK_NULL_HANDLE;
  const VkSamplerCreateInfo info = sampler_create_info(choice.parameters);
  if (device_->fn.vkCreateSampler(device_->handle, &info, nullptr, &it->second.sampler) != VK_SUCCESS) {
    it->second.sampler = VK_NULL_HANDLE;
    ++failures_;
  }
  return it->second.sampler;
}

const uint32_t* Samplers::sent_fetch(const uint32_t (&fetch)[32][6], uint32_t used, uint32_t (&changed)[32][6]) const {
  uint32_t sampled, fetched;
  if (!changes_fetch() && !ready_offsets) return fetch[0];
  send_fetch(fetch, used, changed, sampled, fetched);
  return ~fetched ? changed[0] : fetch[0];
}

void Samplers::send_fetch(const uint32_t (&fetch)[32][6], uint32_t used, uint32_t (*out)[6], uint32_t& sampled,
                          uint32_t& fetched) const {
  sampled = fetched = ~uint32_t(0);
  if (!changes_fetch() && !ready_offsets) {
    std::memcpy(out, fetch, sizeof(fetch));
    return;
  }
  // `out` may be memory of the card, which is slow to write a few words of a line again.
  uint32_t words[32][6];
  std::memcpy(words, fetch, sizeof(fetch));
  if (ready_offsets) {
    // Only what this draw samples is made ready, and nothing that is sampled may go as it is. A constant that holds
    // vertex buffers (word 0's lowest bit) is no texture: its words stay for whoever fetches from them.
    sampled = used, fetched = ~used;
    for (uint32_t left = used; left; left &= left - 1) {
      const uint32_t i = uint32_t(std::countr_zero(left));
      if (fetch[i][0] & 1) {
        fetched |= 1u << i;
        continue;
      }
      bf_shaders::SentTexture(fetch[i], words[i]);
      words[i][4] = sent_word_4(fetch[i][4]);
    }
    std::memcpy(out, words, sizeof(words));
    return;
  }
  for (uint32_t i = 0; i < 32; ++i) {
    const uint32_t sent = sent_word_4(fetch[i][4]);
    if (sent == fetch[i][4]) continue;
    const uint32_t constant = 1u << i;
    if (used & constant) {
      words[i][4] = sent;
      fetched &= ~constant;
    } else {
      sampled &= ~constant;
    }
  }
  std::memcpy(out, words, sizeof(words));
}

const SamplerParameters* Samplers::parameters(uint64_t key) const {
  auto it = samplers_.find(key);
  return it == samplers_.end() ? nullptr : &it->second.parameters;
}

}  // namespace bf::render::draw
