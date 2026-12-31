// The reference side of the test of the samplers (task T-0041). Built only by run.py: it includes files run.py takes
// from the trees in local/ into the ignored build folder (never committed):
//   nxr_samplers.inc         NativeXRenderer's AddressMode and Textures::FindSampler (textures.cpp)
//   diligent_sampler_vk.inc  DiligentCore's FilterTypeToVkFilter, FilterTypeToVkMipmapMode,
//                            AddressModeToVkAddressMode, BorderColorToVkBorderColor and ComparisonFuncToVkCompareOp
//                            (VulkanTypeConversions.cpp), IsComparisonFilter and IsAnisotropicFilter
//                            (GraphicsAccessories.hpp) and clamp (BasicMath.hpp)
//   diligent_sampler_body.inc the body of SamplerVkImpl's constructor that fills VkSamplerCreateInfo
// A .cc file and not a .cpp, because the compile check cannot reach that folder.
//
// Written here from reading: the members of Textures that FindSampler uses (device_, samplers_), DiligentCore's
// ISampler and RefCntAutoPtr as far as FindSampler uses them, the device's CreateSampler (a new sampler that keeps
// its SamplerDesc), and DiligentCore's AdapterInfo.Sampler.MaxAnisotropy (EngineFactoryVk.cpp: the limit cast to 8
// bits).
#include "reference_samplers.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <vector>

#include <rex/graphics/pipeline/shader/spirv.h>
#include <rex/graphics/pipeline/texture/util.h>
#include <rex/graphics/xenos.h>
#include <vulkan/vulkan_core.h>

#include "GraphicsTypes.h"
#include "Sampler.h"

namespace rex {
// The SDK declares it in math.h and defines it in a file the test does not build.
uint8_t lzcnt(uint32_t v) { return v ? uint8_t(__builtin_clz(v)) : 32; }
}  // namespace rex

// The SDK's cvar: REXCVAR_GET(anisotropic_override) reads it.
static int32_t g_anisotropic_override = -1;
int32_t& FLAGS_anisotropic_override_storage_() { return g_anisotropic_override; }
#ifndef REXCVAR_GET
#define REXCVAR_GET(name) (FLAGS_##name##_storage_())
#endif

// DiligentCore's checks and logs: nothing in the reference.
#define UNEXPECTED(...) ((void)0)
#define LOG_ERROR_MESSAGE(...) ((void)0)
#define DEV_CHECK_ERR(...) ((void)0)

namespace Diligent {
#include "diligent_sampler_vk.inc"

VkSamplerCreateInfo DiligentSamplerCreateInfo(const SamplerDesc& m_Desc, const VkPhysicalDeviceLimits& Limits) {
#include "diligent_sampler_body.inc"
  return SamplerCI;
}
}  // namespace Diligent

namespace native_x_renderer {

using namespace Diligent;
namespace xenos = rex::graphics::xenos;
namespace texture_util = rex::graphics::texture_util;

// DiligentCore's sampler object as far as FindSampler uses it: made by CreateSampler, it keeps its description.
struct ISampler {
  SamplerDesc desc;
};
template <typename T>
struct RefCntAutoPtr {
  T* object = nullptr;
  operator T*() const { return object; }
  T** operator&() { return &object; }
};

struct AdapterSampler {
  uint8_t MaxAnisotropy = 0;
};
struct AdapterInfoStandIn {
  AdapterSampler Sampler;
};
struct DeviceStandIn {
  AdapterInfoStandIn info;
  std::vector<std::unique_ptr<ISampler>> made;
  const AdapterInfoStandIn& GetAdapterInfo() const { return info; }
  void CreateSampler(const SamplerDesc& desc, ISampler** out) {
    made.push_back(std::make_unique<ISampler>(ISampler{desc}));
    *out = made.back().get();
  }
};

class Textures {
 public:
  ISampler* FindSampler(const xenos::xe_gpu_texture_fetch_t& fetch,
                        const rex::graphics::SpirvShader::SamplerBinding& binding, float lod_bias, bool point);
  DeviceStandIn* device_ = nullptr;
  std::unordered_map<uint64_t, RefCntAutoPtr<ISampler>> samplers_;
};

#include "nxr_samplers.inc"

}  // namespace native_x_renderer

namespace ref {

namespace {
native_x_renderer::DeviceStandIn g_device;
native_x_renderer::Textures g_textures;
}  // namespace

void reset_samplers() {
  g_textures.samplers_.clear();
  g_device.made.clear();
}

SamplerInfo nxr_sampler(const SamplerCall& call, bool* created) {
  namespace xenos = rex::graphics::xenos;
  xenos::xe_gpu_texture_fetch_t fetch;
  static_assert(sizeof(fetch) == sizeof(call.fetch));
  std::memcpy(&fetch, call.fetch, sizeof(fetch));
  rex::graphics::SpirvShader::SamplerBinding binding{};
  binding.fetch_constant = call.fetch_constant;
  binding.mag_filter = xenos::TextureFilter(call.mag_filter);
  binding.min_filter = xenos::TextureFilter(call.min_filter);
  binding.mip_filter = xenos::TextureFilter(call.mip_filter);
  binding.aniso_filter = xenos::AnisoFilter(call.aniso_filter);
  g_anisotropic_override = call.anisotropic_override;
  // EngineFactoryVk.cpp: SamProps.MaxAnisotropy = static_cast<Uint8>(vkDeviceLimits.maxSamplerAnisotropy).
  g_device.info.Sampler.MaxAnisotropy = static_cast<uint8_t>(call.max_sampler_anisotropy);
  g_textures.device_ = &g_device;
  const size_t before = g_device.made.size();
  native_x_renderer::ISampler* sampler = g_textures.FindSampler(fetch, binding, call.lod_bias, call.point);
  if (created) *created = g_device.made.size() != before;

  VkPhysicalDeviceLimits limits{};
  limits.maxSamplerAnisotropy = call.max_sampler_anisotropy;
  const VkSamplerCreateInfo ci = Diligent::DiligentSamplerCreateInfo(sampler->desc, limits);
  SamplerInfo out{};
  out.s_type = uint32_t(ci.sType);
  out.has_next = ci.pNext != nullptr;
  out.flags = ci.flags;
  out.mag_filter = uint32_t(ci.magFilter);
  out.min_filter = uint32_t(ci.minFilter);
  out.mipmap_mode = uint32_t(ci.mipmapMode);
  out.address_u = uint32_t(ci.addressModeU);
  out.address_v = uint32_t(ci.addressModeV);
  out.address_w = uint32_t(ci.addressModeW);
  out.mip_lod_bias = ci.mipLodBias;
  out.anisotropy_enable = ci.anisotropyEnable;
  out.max_anisotropy = ci.maxAnisotropy;
  out.compare_enable = ci.compareEnable;
  out.compare_op = uint32_t(ci.compareOp);
  out.min_lod = ci.minLod;
  out.max_lod = ci.maxLod;
  out.border_color = uint32_t(ci.borderColor);
  out.unnormalized = ci.unnormalizedCoordinates;
  return out;
}

}  // namespace ref
