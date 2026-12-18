// NativeXRenderer - see fsr.h. AMD FSR 3.1 built from AMD's source (D809): the Linux build, where AMD ships no
// library. The FidelityFX SDK 1.1.4's upscaler and Vulkan backend (thirdparty/fidelityfx-fsr3-vk, MIT;
// cmake/fidelityfx_fsr3_vk.cmake), linked into the game and called through its own interface (no FidelityFX API
// loader, which is Windows only). The same Fsr as the Windows path (fsr.cpp): one context for every mode, made again
// only for another output size or flags.

#include "fsr.h"

#include <rex/logging.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#if NATIVE_X_RENDERER_FSR_SOURCE
// DiligentCore's Vulkan (its functions are volk's pointers), then FidelityFX's Vulkan backend.
#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <volk.h>

#include "DeviceContextVk.h"
#include "RefCntAutoPtr.hpp"
#include "RenderDeviceVk.h"
#include "TextureVk.h"

#include <FidelityFX/host/backends/vk/ffx_vk.h>
#include <FidelityFX/host/ffx_fsr3upscaler.h>

namespace native_x_renderer {

using namespace Diligent;

namespace {

// As fsr.cpp: FidelityFX's Vulkan backend looks some functions up by their extension's name and calls them without
// checking; where the device did not enable that extension, the core function of the same name is given instead.
PFN_vkVoidFunction VKAPI_CALL DeviceProcAddr(VkDevice device, const char* name) {
  PFN_vkVoidFunction function = vkGetDeviceProcAddr(device, name);
  if (function) return function;
  std::string core(name);
  for (const char* suffix : {"KHR", "EXT"}) {
    size_t length = std::char_traits<char>::length(suffix);
    if (core.size() > length && core.compare(core.size() - length, length, suffix) == 0) {
      core.resize(core.size() - length);
      return vkGetDeviceProcAddr(device, core.c_str());
    }
  }
  return nullptr;
}

void Message(FfxMsgType type, const wchar_t* message) {
  static std::atomic<uint32_t> count{0};
  if (count.fetch_add(1) >= 32) return;
  std::string text;
  for (const wchar_t* c = message; c && *c; ++c) text += *c < 128 ? char(*c) : '?';
  if (type == FFX_MESSAGE_TYPE_ERROR) {
    REXLOG_ERROR("[native_x_renderer] FSR: {}", text);
  } else {
    REXLOG_WARN("[native_x_renderer] FSR: {}", text);
  }
}

FfxSurfaceFormat SurfaceFormat(TEXTURE_FORMAT format) {
  switch (format) {
    case TEX_FORMAT_RGBA32_FLOAT: return FFX_SURFACE_FORMAT_R32G32B32A32_FLOAT;
    case TEX_FORMAT_RGBA16_FLOAT: return FFX_SURFACE_FORMAT_R16G16B16A16_FLOAT;
    case TEX_FORMAT_RGBA8_UNORM: return FFX_SURFACE_FORMAT_R8G8B8A8_UNORM;
    case TEX_FORMAT_RGBA8_UNORM_SRGB: return FFX_SURFACE_FORMAT_R8G8B8A8_SRGB;
    case TEX_FORMAT_BGRA8_UNORM: return FFX_SURFACE_FORMAT_B8G8R8A8_UNORM;
    case TEX_FORMAT_BGRA8_UNORM_SRGB: return FFX_SURFACE_FORMAT_B8G8R8A8_SRGB;
    case TEX_FORMAT_R11G11B10_FLOAT: return FFX_SURFACE_FORMAT_R11G11B10_FLOAT;
    case TEX_FORMAT_RGB10A2_UNORM: return FFX_SURFACE_FORMAT_R10G10B10A2_UNORM;
    case TEX_FORMAT_RG16_FLOAT: return FFX_SURFACE_FORMAT_R16G16_FLOAT;
    case TEX_FORMAT_R32_FLOAT: return FFX_SURFACE_FORMAT_R32_FLOAT;
    default: return FFX_SURFACE_FORMAT_UNKNOWN;
  }
}

FfxResource Resource(ITexture* texture, FfxResourceStates state, bool unordered_access, const wchar_t* name) {
  const TextureDesc& desc = texture->GetDesc();
  FfxResourceDescription description{};
  description.type = FFX_RESOURCE_TYPE_TEXTURE2D;
  description.format = SurfaceFormat(desc.Format);
  description.width = desc.Width;
  description.height = desc.Height;
  description.depth = 1;
  description.mipCount = 1;
  description.flags = FFX_RESOURCE_FLAGS_NONE;
  description.usage = unordered_access ? FFX_RESOURCE_USAGE_UAV : FFX_RESOURCE_USAGE_READ_ONLY;
  RefCntAutoPtr<ITextureVk> texture_vk(texture, IID_TextureVk);
  VkImage image = texture_vk ? texture_vk->GetVkImage() : VK_NULL_HANDLE;
  return ffxGetResourceVK(reinterpret_cast<void*>(image), description, name, state);
}

bool IsFloatFormat(TEXTURE_FORMAT format) {
  return format == TEX_FORMAT_RGBA16_FLOAT || format == TEX_FORMAT_RGBA32_FLOAT || format == TEX_FORMAT_R11G11B10_FLOAT;
}

// The backend's scratch memory and the context (about 1 MB: Linux's wchar_t names, thirdparty/fidelityfx-fsr3-vk),
// on the heap.
struct SourceContext {
  std::vector<unsigned char> scratch;
  FfxInterface backend{};
  // AMD's context type is a uint32_t array; its code works on it as its private structure, which Clang may store to
  // with 16 byte aligned moves (see ffx_vk.cpp's NXR_SCRATCH_ALIGN).
  alignas(16) FfxFsr3UpscalerContext context{};
  // The upscaler's "shared" resources, which AMD's low level API leaves to its caller (AMD's own API layer makes them
  // the same way): its dilated depth, dilated motion vectors and reconstructed previous nearest depth.
  FfxResourceInternal shared[3] = {};
  bool shared_made[3] = {};
};

std::string VersionName() {
  return "FSR " + std::to_string(FFX_FSR3UPSCALER_VERSION_MAJOR) + "." +
         std::to_string(FFX_FSR3UPSCALER_VERSION_MINOR) + "." + std::to_string(FFX_FSR3UPSCALER_VERSION_PATCH);
}

}  // namespace

bool Fsr::Load(IRenderDevice* device) {
  device_ = device;
  RefCntAutoPtr<IRenderDeviceVk> vk_device(device, IID_RenderDeviceVk);
  if (!vk_device || !vkGetDeviceProcAddr) return false;
  module_ = reinterpret_cast<void*>(1);  // nothing to load: built in
  return true;
}

bool Fsr::Generations(IRenderDevice* device, bool* fsr4, bool* fsr3) {
  *fsr4 = false;
  *fsr3 = Load(device);
  // FSR 3.1 runs on any Vulkan 1.1 GPU this renderer runs on (AMD's backend picks wave 32 or 64 and 16 bit maths by
  // what the device has). FSR 4 is AMD's library only (Windows).
  REXLOG_INFO("[native_x_renderer] FSR: {} built from AMD's FidelityFX SDK 1.1.4 ({})", VersionName(),
              *fsr3 ? "offered" : "not offered: no Vulkan device");
  return *fsr3;
}

bool Fsr::CreateContext(uint32_t render_width, uint32_t render_height, uint32_t output_width, uint32_t output_height,
                        uint32_t flags) {
  DestroyContext();
  RefCntAutoPtr<IRenderDeviceVk> device(device_, IID_RenderDeviceVk);
  if (!device) return false;
  auto made = std::make_unique<SourceContext>();
  VkDeviceContext vk{};
  vk.vkDevice = device->GetVkDevice();
  vk.vkPhysicalDevice = device->GetVkPhysicalDevice();
  vk.vkDeviceProcAddr = DeviceProcAddr;
  made->scratch.resize(ffxGetScratchMemorySizeVK(vk.vkPhysicalDevice, 1));
  FfxErrorCode result = ffxGetInterfaceVK(&made->backend, ffxGetDeviceVK(&vk), made->scratch.data(),
                                          made->scratch.size(), 1);
  if (result != FFX_OK) {
    REXLOG_ERROR("[native_x_renderer] FSR: AMD's Vulkan backend did not start (FidelityFX error {})", int(result));
    return false;
  }
  FfxFsr3UpscalerContextDescription desc{};
  desc.flags = flags;
  desc.maxRenderSize = {render_width, render_height};
  desc.maxUpscaleSize = {output_width, output_height};
  desc.fpMessage = Message;
  desc.backendInterface = made->backend;
  result = ffxFsr3UpscalerContextCreate(&made->context, &desc);
  if (result != FFX_OK) {
    REXLOG_ERROR("[native_x_renderer] FSR: the context could not be created (FidelityFX error {})", int(result));
    return false;
  }
  // Its shared resources (D809: without them its first upscale cleared a resource that was never made, and RADV
  // faulted). Made by the backend for the upscaler's effect context (0, the only one), as AMD's provider does.
  FfxFsr3UpscalerSharedResourceDescriptions shared{};
  result = ffxFsr3UpscalerGetSharedResourceDescriptions(&made->context, &shared);
  const FfxCreateResourceDescription shared_desc[3] = {shared.dilatedDepth, shared.dilatedMotionVectors,
                                                       shared.reconstructedPrevNearestDepth};
  for (int i = 0; i < 3 && result == FFX_OK; ++i) {
    result = made->backend.fpCreateResource(&made->backend, &shared_desc[i], 0, &made->shared[i]);
    made->shared_made[i] = result == FFX_OK;
  }
  if (result != FFX_OK) {
    REXLOG_ERROR("[native_x_renderer] FSR: its shared resources could not be made (FidelityFX error {})", int(result));
    context_ = made.release();
    DestroyContext();
    return false;
  }
  context_ = made.release();
  ++contexts_made_;
  context_size_[0] = render_width;
  context_size_[1] = render_height;
  context_size_[2] = output_width;
  context_size_[3] = output_height;
  context_flags_ = flags;
  last_dispatch_ = {};
  if (!logged_version_) {
    logged_version_ = true;
    version_ = VersionName();
    REXLOG_INFO("[native_x_renderer] FSR: {} (built from AMD's source) runs, {}x{} to {}x{}{}{}", version_, render_width,
                render_height, output_width, output_height,
                (flags & FFX_FSR3UPSCALER_ENABLE_HIGH_DYNAMIC_RANGE) ? ", HDR" : ", LDR",
                (flags & FFX_FSR3UPSCALER_ENABLE_DEPTH_INVERTED) ? ", inverted depth" : "");
  }
  return true;
}

void Fsr::DestroyContext() {
  if (!context_) return;
  device_->IdleGPU();
  auto* made = static_cast<SourceContext*>(context_);
  for (int i = 0; i < 3; ++i)
    if (made->shared_made[i]) made->backend.fpDestroyResource(&made->backend, made->shared[i], 0);
  ffxFsr3UpscalerContextDestroy(&made->context);
  delete made;
  context_ = nullptr;
}

bool Fsr::Dispatch(IDeviceContext* context, const Inputs& in) {
  if (!module_ || !in.color || !in.depth || !in.motion || !in.output) return false;
  const TextureDesc& color = in.color->GetDesc();
  const TextureDesc& output = in.output->GetDesc();
  if (SurfaceFormat(color.Format) == FFX_SURFACE_FORMAT_UNKNOWN ||
      SurfaceFormat(output.Format) == FFX_SURFACE_FORMAT_UNKNOWN) {
    REXLOG_ERROR("[native_x_renderer] FSR: a format it does not take (color {}, output {})", int(color.Format),
                 int(output.Format));
    return false;
  }
  // As fsr.cpp: a float scene is HDR with AMD's exposure; an 8 or 10 bit one is gamma encoded LDR (FSR 3.1.4 has no
  // non linear colour space flag: LDR is its default).
  bool hdr = IsFloatFormat(color.Format);
  uint32_t flags = hdr ? FFX_FSR3UPSCALER_ENABLE_HIGH_DYNAMIC_RANGE | FFX_FSR3UPSCALER_ENABLE_AUTO_EXPOSURE : 0u;
  if (in.inverted_depth) flags |= FFX_FSR3UPSCALER_ENABLE_DEPTH_INVERTED;
  bool reset = in.reset || reset_next_;
  reset_next_ = false;
  if (!context_ || context_size_[0] < color.Width || context_size_[1] < color.Height ||
      context_size_[2] != output.Width || context_size_[3] != output.Height || context_flags_ != flags) {
    if (!CreateContext(std::max(color.Width, output.Width), std::max(color.Height, output.Height), output.Width,
                       output.Height, flags))
      return false;
    reset = true;
  }

  StateTransitionDesc barriers[] = {
      {in.color, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_SHADER_RESOURCE, STATE_TRANSITION_FLAG_UPDATE_STATE},
      {in.depth, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_SHADER_RESOURCE, STATE_TRANSITION_FLAG_UPDATE_STATE},
      {in.motion, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_SHADER_RESOURCE, STATE_TRANSITION_FLAG_UPDATE_STATE},
      {in.output, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_UNORDERED_ACCESS, STATE_TRANSITION_FLAG_UPDATE_STATE},
      {in.reactive, RESOURCE_STATE_UNKNOWN, RESOURCE_STATE_SHADER_RESOURCE, STATE_TRANSITION_FLAG_UPDATE_STATE},
  };
  context->TransitionResourceStates(uint32_t(std::size(barriers)) - (in.reactive ? 0 : 1), barriers);
  RefCntAutoPtr<IDeviceContextVk> context_vk(context, IID_DeviceContextVk);
  if (!context_vk) return false;

  auto now = std::chrono::steady_clock::now();
  float frame_ms = last_dispatch_ == std::chrono::steady_clock::time_point{}
                       ? 16.7f
                       : std::chrono::duration<float, std::milli>(now - last_dispatch_).count();
  last_dispatch_ = now;

  FfxFsr3UpscalerDispatchDescription dispatch{};
  dispatch.commandList = ffxGetCommandListVK(context_vk->GetVkCommandBuffer());
  dispatch.color = Resource(in.color, FFX_RESOURCE_STATE_COMPUTE_READ, false, L"FSR3 color");
  dispatch.depth = Resource(in.depth, FFX_RESOURCE_STATE_COMPUTE_READ, false, L"FSR3 depth");
  dispatch.motionVectors = Resource(in.motion, FFX_RESOURCE_STATE_COMPUTE_READ, false, L"FSR3 motion");
  dispatch.output = Resource(in.output, FFX_RESOURCE_STATE_UNORDERED_ACCESS, true, L"FSR3 output");
  if (in.reactive) dispatch.reactive = Resource(in.reactive, FFX_RESOURCE_STATE_COMPUTE_READ, false, L"FSR3 reactive");  // D825
  auto* made = static_cast<SourceContext*>(context_);
  dispatch.dilatedDepth = made->backend.fpGetResource(&made->backend, made->shared[0]);
  dispatch.dilatedMotionVectors = made->backend.fpGetResource(&made->backend, made->shared[1]);
  dispatch.reconstructedPrevNearestDepth = made->backend.fpGetResource(&made->backend, made->shared[2]);
  dispatch.jitterOffset = {in.jitter_x, in.jitter_y};
  // NXR_FSR_MV_SCALE=<x> (tests only, perf-ally 17 Dec 2026): the motion vectors scaled (0: none, a wrong picture), to
  // time FSR 3.1's passes whose cost follows the motion (PREPARE-INPUTS' depth reconstruction, D1102).
  static const float mv_scale = [] {
    const char* v = std::getenv("NXR_FSR_MV_SCALE");
    return v && *v ? float(std::atof(v)) : 1.0f;
  }();
  dispatch.motionVectorScale = {mv_scale, mv_scale};
  dispatch.renderSize = {color.Width, color.Height};
  dispatch.upscaleSize = {output.Width, output.Height};
  dispatch.enableSharpening = in.sharpness > 0.0f;
  dispatch.sharpness = std::clamp(in.sharpness, 0.0f, 1.0f);
  dispatch.frameTimeDelta = std::clamp(frame_ms, 1.0f, 100.0f);
  dispatch.preExposure = 1.0f;
  dispatch.reset = reset;
  dispatch.cameraNear = in.camera_near;
  dispatch.cameraFar = in.camera_far;
  dispatch.cameraFovAngleVertical = in.fov_y;
  dispatch.viewSpaceToMetersFactor = 1.0f;
  FfxErrorCode result = ffxFsr3UpscalerContextDispatch(&made->context, &dispatch);
  if (result != FFX_OK) {
    REXLOG_ERROR("[native_x_renderer] FSR: the upscale failed (FidelityFX error {})", int(result));
    return false;
  }
  return true;
}

}  // namespace native_x_renderer
#endif  // NATIVE_X_RENDERER_FSR_SOURCE
