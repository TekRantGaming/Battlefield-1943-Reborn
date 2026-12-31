// AMD FSR 3.1 out of AMD's source (port/third_party/fidelityfx-fsr3-vk), for Linux, where AMD ships no library. On
// Windows fsr.cpp calls AMD's library in its place. FSR 4 is AMD's library alone. After NativeXRenderer's
// fsr_source.cpp (MIT, Copyright (c) 2026 Gustavo Garcia).
#if !defined(_WIN32)
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "upscaler.h"

#include <FidelityFX/host/backends/vk/ffx_vk.h>
#include <FidelityFX/host/ffx_fsr3upscaler.h>

// The Vulkan functions that AMD's backend calls by their names (bf_compat.h). The program links no Vulkan library.
#define BF_FFX_FUNCTIONS(X)                                                                                   \
  X(vkGetDeviceProcAddr)                                                                                      \
  X(vkCreateBuffer) X(vkEnumerateDeviceExtensionProperties) X(vkGetPhysicalDeviceFeatures)                    \
      X(vkGetPhysicalDeviceFeatures2) X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceProperties) \
          X(vkGetPhysicalDeviceProperties2)
#define BF_FFX_DEFINE(name) PFN_##name name = nullptr;
BF_FFX_FUNCTIONS(BF_FFX_DEFINE)

// AMD's table of functions names one of its frame generation, which is not here. The upscaler never calls it.
FFX_API FfxErrorCode ffxSetFrameGenerationConfigToSwapchainVK(FfxFrameGenerationConfig const*) {
  return FFX_ERROR_INVALID_ARGUMENT;
}

namespace bf::render::features::temporal {

namespace {

// It asks for functions by an extension's name and calls them unseen. Without the extension the core one is the same.
PFN_vkVoidFunction VKAPI_CALL function_of(VkDevice device, const char* name) {
  if (PFN_vkVoidFunction f = ::vkGetDeviceProcAddr(device, name)) return f;
  std::string core(name);
  if (core.size() > 3 && (core.ends_with("KHR") || core.ends_with("EXT"))) {
    core.resize(core.size() - 3);
    return ::vkGetDeviceProcAddr(device, core.c_str());
  }
  return nullptr;
}

void say(FfxMsgType type, const wchar_t* message) {
  static int left = 16;
  if (left <= 0) return;
  --left;
  std::string text;
  for (const wchar_t* c = message; c && *c; ++c) text += *c < 128 ? char(*c) : '?';
  backend::log(type == FFX_MESSAGE_TYPE_ERROR ? 2 : 1, "AMD FSR: %s", text.c_str());
}

FfxSurfaceFormat format_of(VkFormat f) {
  switch (f) {
    case VK_FORMAT_R32G32B32A32_SFLOAT:
      return FFX_SURFACE_FORMAT_R32G32B32A32_FLOAT;
    case VK_FORMAT_R16G16B16A16_SFLOAT:
      return FFX_SURFACE_FORMAT_R16G16B16A16_FLOAT;
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32:
      return FFX_SURFACE_FORMAT_R11G11B10_FLOAT;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
      return FFX_SURFACE_FORMAT_R10G10B10A2_UNORM;
    case VK_FORMAT_R8G8B8A8_UNORM:
      return FFX_SURFACE_FORMAT_R8G8B8A8_UNORM;
    case VK_FORMAT_R16G16_SFLOAT:
      return FFX_SURFACE_FORMAT_R16G16_FLOAT;
    case VK_FORMAT_R32_SFLOAT:
      return FFX_SURFACE_FORMAT_R32_FLOAT;
    case VK_FORMAT_R8_UNORM:
      return FFX_SURFACE_FORMAT_R8_UNORM;
    default:
      return FFX_SURFACE_FORMAT_UNKNOWN;
  }
}

FfxResource resource(const motion::ScreenImage& image, bool written) {
  FfxResourceDescription d{};
  d.type = FFX_RESOURCE_TYPE_TEXTURE2D;
  d.format = format_of(image.format);
  d.width = image.width, d.height = image.height;
  d.depth = d.mipCount = 1;
  d.usage = written ? FFX_RESOURCE_USAGE_UAV : FFX_RESOURCE_USAGE_READ_ONLY;
  return ffxGetResourceVK(reinterpret_cast<void*>(image.image), d, nullptr,
                          written ? FFX_RESOURCE_STATE_UNORDERED_ACCESS : FFX_RESOURCE_STATE_COMPUTE_READ);
}

class FsrSource final : public Upscaler {
 public:
  explicit FsrSource(backend::Device& device) : device_(device) {
#define BF_FFX_FIND(name) ::name = device.fn.name ? device.fn.name : ::name;
    BF_FFX_FUNCTIONS(BF_FFX_FIND)
#undef BF_FFX_FIND
    name_ = "AMD FSR " + std::to_string(FFX_FSR3UPSCALER_VERSION_MAJOR) + "." +
            std::to_string(FFX_FSR3UPSCALER_VERSION_MINOR) + "." + std::to_string(FFX_FSR3UPSCALER_VERSION_PATCH);
  }
  ~FsrSource() override {
    if (!made_) return;
    device_.wait_idle();
    destroy();
  }

 protected:
  bool ready(const UpscaleInputs& in) const override {
    return made_ && made_->size[0] == in.color.width && made_->size[1] == in.color.height &&
           made_->size[2] == in.output.width && made_->size[3] == in.output.height && made_->flags == flags_for(in);
  }

  bool prepare(const UpscaleInputs& in, std::string* error) override {
    if (made_) {
      device_.wait_idle();
      destroy();
    }
    const auto fail = [&](const char* why, FfxErrorCode code) {
      *error = std::string(why) + " (" + std::to_string(int(code)) + ")";
      destroy();
      return false;
    };
    made_ = std::make_unique<Made>();
    VkDeviceContext vk{};
    vk.vkDevice = device_.handle, vk.vkPhysicalDevice = device_.physical, vk.vkDeviceProcAddr = &function_of;
    made_->memory.resize(ffxGetScratchMemorySizeVK(vk.vkPhysicalDevice, 1));
    FfxErrorCode r =
        ffxGetInterfaceVK(&made_->backend, ffxGetDeviceVK(&vk), made_->memory.data(), made_->memory.size(), 1);
    if (r != FFX_OK) return fail("AMD's Vulkan part did not start", r);
    FfxFsr3UpscalerContextDescription d{};
    d.flags = made_->flags = flags_for(in);
    d.maxRenderSize = {in.color.width, in.color.height};
    d.maxUpscaleSize = {in.output.width, in.output.height};
    d.fpMessage = &say;
    d.backendInterface = made_->backend;
    r = ffxFsr3UpscalerContextCreate(&made_->context, &d);
    if (r != FFX_OK) return fail("AMD's upscaler could not be made", r);
    made_->context_made = true;
    // Three pictures that this interface leaves to its caller.
    FfxFsr3UpscalerSharedResourceDescriptions shared{};
    r = ffxFsr3UpscalerGetSharedResourceDescriptions(&made_->context, &shared);
    const FfxCreateResourceDescription wanted[] = {shared.dilatedDepth, shared.dilatedMotionVectors,
                                                   shared.reconstructedPrevNearestDepth};
    for (; r == FFX_OK && made_->pictures < 3; ++made_->pictures) {
      r = made_->backend.fpCreateResource(&made_->backend, &wanted[made_->pictures], 0,
                                          &made_->shared[made_->pictures]);
      if (r != FFX_OK) break;
    }
    if (r != FFX_OK) return fail("AMD's upscaler lacks its pictures", r);
    made_->size[0] = in.color.width, made_->size[1] = in.color.height;
    made_->size[2] = in.output.width, made_->size[3] = in.output.height;
    fresh_ = true;
    return true;
  }

  int record(const UpscaleInputs& in) override {
    FfxFsr3UpscalerDispatchDescription d{};
    d.commandList = ffxGetCommandListVK(in.cmd);
    d.color = resource(in.color, false), d.depth = resource(in.depth, false);
    d.motionVectors = resource(in.motion, false), d.output = resource(in.output, true);
    if (in.reactive.image) d.reactive = resource(in.reactive, false);
    d.dilatedDepth = made_->backend.fpGetResource(&made_->backend, made_->shared[0]);
    d.dilatedMotionVectors = made_->backend.fpGetResource(&made_->backend, made_->shared[1]);
    d.reconstructedPrevNearestDepth = made_->backend.fpGetResource(&made_->backend, made_->shared[2]);
    d.jitterOffset = {in.jitter[0], in.jitter[1]};
    d.motionVectorScale = {1.0f, 1.0f};
    d.renderSize = {in.color.width, in.color.height};
    d.upscaleSize = {in.output.width, in.output.height};
    d.frameTimeDelta = std::clamp(in.frame_ms, 1.0f, 100.0f);
    d.preExposure = 1.0f;
    d.enableSharpening = in.sharpness > 0.0f;
    d.sharpness = in.sharpness;
    d.reset = in.reset || fresh_;
    d.cameraNear = in.near_plane, d.cameraFar = in.far_plane;
    d.cameraFovAngleVertical = in.fov_y;
    d.viewSpaceToMetersFactor = 1.0f;
    fresh_ = false;
    return int(ffxFsr3UpscalerContextDispatch(&made_->context, &d));  // 0 is FFX_OK
  }

 private:
  struct Made {
    std::vector<unsigned char> memory;
    FfxInterface backend{};
    alignas(16) FfxFsr3UpscalerContext context{};  // AMD's own structure lies in it
    FfxResourceInternal shared[3] = {};
    int pictures = 0;  // of `shared`
    bool context_made = false;
    uint32_t size[4] = {}, flags = 0;
  };

  static uint32_t flags_for(const UpscaleInputs& in) {
    const VkFormat f = in.color.format;
    const bool light = f == VK_FORMAT_R16G16B16A16_SFLOAT || f == VK_FORMAT_B10G11R11_UFLOAT_PACK32 ||
                       f == VK_FORMAT_R32G32B32A32_SFLOAT;
    return FFX_FSR3UPSCALER_ENABLE_DEPTH_INVERTED |
           (light ? FFX_FSR3UPSCALER_ENABLE_HIGH_DYNAMIC_RANGE | FFX_FSR3UPSCALER_ENABLE_AUTO_EXPOSURE : 0u);
  }

  void destroy() {
    for (int i = 0; i < made_->pictures; ++i) made_->backend.fpDestroyResource(&made_->backend, made_->shared[i], 0);
    if (made_->context_made) ffxFsr3UpscalerContextDestroy(&made_->context);
    made_.reset();
  }

  backend::Device& device_;
  std::unique_ptr<Made> made_;
  bool fresh_ = true;
};

}  // namespace

std::filesystem::path libraries_folder() { return {}; }

std::unique_ptr<Upscaler> make_fsr(backend::Device& device, const Choice& choice, std::string* error) {
  if (choice.generation == 4) {
    if (error) *error = "AMD ships FSR 4 for Windows alone";
    return nullptr;
  }
  return std::make_unique<FsrSource>(device);
}

}  // namespace bf::render::features::temporal
#endif
