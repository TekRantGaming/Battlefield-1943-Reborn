// AMD FSR through AMD's FSR SDK 2.4 (upscaler.h): amd_fidelityfx_loader_vk.dll and amd_fidelityfx_upscaler_vk.dll,
// which hold FSR 3.1 and FSR 4. The headers under ffx/ are AMD's (MIT, ffx/LICENSE.txt). What the SDK wants beside its
// own documentation is taken over from NativeXRenderer (MIT, ../motion/NOTICE): functions are asked for by the names of
// extensions that the device does not turn on, since Vulkan 1.1 has them itself.
#include <algorithm>
#include <cstring>
#include <iterator>
#include <vector>

#include "upscaler.h"

#if defined(_WIN32)
#include "ffx/api/include/ffx_api.h"
#include "ffx/api/include/vk/ffx_api_vk.h"
#include "ffx/upscalers/include/ffx_upscale.h"
#endif

namespace bf::render::features::temporal {

#if defined(_WIN32)

std::filesystem::path libraries_folder() {
  if (const char* const test = std::getenv("BF_TEMPORAL_LIBRARIES"); test && *test) return test;
  wchar_t path[2048];  // wide: the player's folder may have letters that Windows' own code page has not
  const DWORD length = GetModuleFileNameW(nullptr, path, DWORD(std::size(path)));
  return length && length < std::size(path) ? std::filesystem::path(path).parent_path() : std::filesystem::path();
}

namespace {

PFN_vkGetDeviceProcAddr g_get_device_proc_addr = nullptr;
backend::Device* g_device = nullptr;

// Calls for a queue, should the library make one: it would be one of ours, so it has them to itself for that long
// (Device::hold_queues). FSR 3.1 makes none. FSR 4 runs on no card of ours, so nobody has looked.
template <auto Function>
struct Held;
template <class... Arguments, VkResult (VKAPI_PTR* backend::Functions::*Function)(Arguments...)>
struct Held<Function> {
  static VkResult VKAPI_CALL call(Arguments... arguments) {
    const backend::Device::Held held = g_device->hold_queues();
    return (g_device->fn.*Function)(arguments...);
  }
};

PFN_vkVoidFunction held(const char* name) {
  using F = backend::Functions;
  static const struct {
    const char* name;
    PFN_vkVoidFunction ours;
  } kCalls[] = {
      {"vkQueueSubmit", reinterpret_cast<PFN_vkVoidFunction>(&Held<&F::vkQueueSubmit>::call)},
      {"vkQueueBindSparse", reinterpret_cast<PFN_vkVoidFunction>(&Held<&F::vkQueueBindSparse>::call)},
      {"vkQueueWaitIdle", reinterpret_cast<PFN_vkVoidFunction>(&Held<&F::vkQueueWaitIdle>::call)},
      {"vkDeviceWaitIdle", reinterpret_cast<PFN_vkVoidFunction>(&Held<&F::vkDeviceWaitIdle>::call)},
  };
  for (const auto& call : kCalls) {
    if (std::strcmp(name, call.name)) continue;
    backend::log(0, "AMD's upscaler asked for %s: it has our queues to itself in each call", name);
    return call.ours;
  }
  if (!std::strncmp(name, "vkQueue", 7) || !std::strncmp(name, "vkGetDeviceQueue", 16))
    backend::log(1, "AMD's upscaler asked for %s, which holds no queue of ours", name);
  return nullptr;
}

PFN_vkVoidFunction VKAPI_CALL function_of(VkDevice device, const char* name) {
  if (const PFN_vkVoidFunction ours = held(name)) return ours;
  if (const PFN_vkVoidFunction found = g_get_device_proc_addr(device, name)) return found;
  std::string core(name);
  if (core.size() < 4 || (core.compare(core.size() - 3, 3, "KHR") && core.compare(core.size() - 3, 3, "EXT")))
    return nullptr;
  core.resize(core.size() - 3);
  return g_get_device_proc_addr(device, core.c_str());
}

void say(uint32_t type, const wchar_t* message) {
  static int left = 16;  // a broken frame says the same every time
  if (left <= 0) return;
  --left;
  std::string text;
  for (const wchar_t* c = message; c && *c; ++c) text += *c < 128 ? char(*c) : '?';
  backend::log(type == FFX_API_MESSAGE_TYPE_ERROR ? 2 : 1, "AMD FSR: %s", text.c_str());
}

FfxApiResource resource(const motion::ScreenImage& image, bool written) {
  FfxApiResourceDescription d{};
  d.type = FFX_API_RESOURCE_TYPE_TEXTURE2D;
  d.format = ffxApiGetSurfaceFormatVK(image.format);
  d.width = image.width, d.height = image.height, d.depth = 1;
  d.mipCount = 1;
  d.usage = written ? FFX_API_RESOURCE_USAGE_UAV : FFX_API_RESOURCE_USAGE_READ_ONLY;
  return ffxApiGetResourceVK(reinterpret_cast<void*>(image.image), d,
                             written ? FFX_API_RESOURCE_STATE_UNORDERED_ACCESS : FFX_API_RESOURCE_STATE_COMPUTE_READ);
}

class Fsr final : public Upscaler {
 public:
  Fsr(backend::Device& device, const Choice& choice) : device_(device), choice_(choice) {}
  ~Fsr() override {
    if (!context_) return;
    device_.wait_idle();
    destroy_(&context_, nullptr);
  }

  bool open(std::string* error) {
    const std::filesystem::path folder = libraries_folder();
    // The loader looks for the other one by its bare name, and finds it when it is in the program already.
    const HMODULE upscalers =
        folder.empty() ? nullptr : LoadLibraryW((folder / "amd_fidelityfx_upscaler_vk.dll").c_str());
    const HMODULE loader = upscalers ? LoadLibraryW((folder / "amd_fidelityfx_loader_vk.dll").c_str()) : nullptr;
    if (!loader) return fail(error, "AMD's libraries are not beside the program");
    create_ = reinterpret_cast<PfnFfxCreateContext>(GetProcAddress(loader, "ffxCreateContext"));
    destroy_ = reinterpret_cast<PfnFfxDestroyContext>(GetProcAddress(loader, "ffxDestroyContext"));
    dispatch_ = reinterpret_cast<PfnFfxDispatch>(GetProcAddress(loader, "ffxDispatch"));
    query_ = reinterpret_cast<PfnFfxQuery>(GetProcAddress(loader, "ffxQuery"));
    g_get_device_proc_addr = device_.fn.vkGetDeviceProcAddr;
    g_device = &device_;
    if (!create_ || !destroy_ || !dispatch_ || !query_) return fail(error, "AMD's library lacks a function");
    version_ = version_for(error);
    return version_ != 0;
  }

 protected:
  bool ready(const UpscaleInputs& in) const override {
    return context_ && made_for_[0] == in.color.width && made_for_[1] == in.color.height &&
           made_for_[2] == in.output.width && made_for_[3] == in.output.height && flags_ == flags_for(in.color.format);
  }

  bool prepare(const UpscaleInputs& in, std::string* error) override {
    const uint32_t flags = flags_for(in.color.format);
    if (context_) {
      device_.wait_idle();
      destroy_(&context_, nullptr);
      context_ = nullptr;
    }
    ffxOverrideVersion pick{};
    pick.header.type = FFX_API_DESC_TYPE_OVERRIDE_VERSION;
    pick.versionId = version_;
    ffxCreateBackendVKDesc vk{};
    vk.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_VK;
    vk.header.pNext = &pick.header;
    vk.deviceContext = vulkan();
    ffxCreateContextDescUpscaleVersion api{};
    api.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION;
    api.header.pNext = &vk.header;
    api.version = FFX_UPSCALER_VERSION;
    ffxCreateContextDescUpscale d{};
    d.header.type = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    d.header.pNext = &api.header;
    d.flags = flags;
    d.maxRenderSize = {in.color.width, in.color.height};
    d.maxUpscaleSize = {in.output.width, in.output.height};
    d.fpMessage = &say;
    const ffxReturnCode_t result = create_(&context_, &d.header, nullptr);
    if (result != FFX_API_RETURN_OK || !context_) {
      context_ = nullptr;
      return fail(error, "AMD's upscaler could not be made", result);
    }
    made_for_[0] = in.color.width, made_for_[1] = in.color.height;
    made_for_[2] = in.output.width, made_for_[3] = in.output.height;
    flags_ = flags;
    fresh_ = true;
    return true;
  }

  int record(const UpscaleInputs& in) override {
    ffxDispatchDescUpscale d{};
    d.header.type = FFX_API_DISPATCH_DESC_TYPE_UPSCALE;
    d.commandList = in.cmd;
    d.color = resource(in.color, false);
    d.depth = resource(in.depth, false);
    d.motionVectors = resource(in.motion, false);
    if (in.reactive.image) d.reactive = resource(in.reactive, false);
    d.output = resource(in.output, true);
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
    d.flags = flags_ & FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE ? FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB : 0;
    fresh_ = false;
    return int(dispatch_(&context_, &d.header));  // 0 is FFX_API_RETURN_OK
  }

 private:
  static bool fail(std::string* error, const char* why, uint32_t code = 0) {
    if (error) *error = std::string(why) + (code ? " (" + std::to_string(code) + ")" : "");
    return false;
  }

  static uint32_t flags_for(VkFormat color) {
    const bool light = color == VK_FORMAT_R16G16B16A16_SFLOAT || color == VK_FORMAT_B10G11R11_UFLOAT_PACK32 ||
                       color == VK_FORMAT_R32G32B32A32_SFLOAT;
    return FFX_UPSCALE_ENABLE_DEPTH_INVERTED |
           (light ? FFX_UPSCALE_ENABLE_HIGH_DYNAMIC_RANGE | FFX_UPSCALE_ENABLE_AUTO_EXPOSURE
                  : FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE);
  }

  VkDeviceContext vulkan() const { return {device_.handle, device_.physical, &function_of}; }

  // The newest of the generation asked for among those that AMD says run on this card with this driver.
  uint64_t version_for(std::string* error) {
    VkDeviceContext vk = vulkan();
    uint64_t count = 0;
    ffxQueryDescGetVersions q{};
    q.header.type = FFX_API_QUERY_DESC_TYPE_GET_VERSIONS;
    q.createDescType = FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE;
    q.device = &vk;
    q.outputCount = &count;
    query_(nullptr, &q.header);
    std::vector<uint64_t> ids(size_t(std::min<uint64_t>(count, 64)));
    std::vector<const char*> names(ids.size(), nullptr);
    count = ids.size();
    q.versionIds = ids.data();
    q.versionNames = names.data();
    if (!ids.empty()) query_(nullptr, &q.header);
    std::string all;
    for (size_t i = 0; i < ids.size() && i < count; ++i)
      all += (i ? ", " : "") + std::string(names[i] ? names[i] : "?");
    backend::log(0, "AMD's upscalers for this card: %s", all.empty() ? "none" : all.c_str());
    for (size_t i = 0; i < ids.size() && i < count; ++i) {
      const char* const digit = names[i] ? std::strpbrk(names[i], "0123456789") : nullptr;
      if (!digit || *digit - '0' != choice_.generation) continue;
      name_ = std::string("AMD FSR ") + digit;
      return ids[i];
    }
    fail(error,
         choice_.generation == 4 ? "AMD says that FSR 4 does not run on this card" : "AMD's library has no FSR 3");
    return 0;
  }

  backend::Device& device_;
  Choice choice_;
  PfnFfxCreateContext create_ = nullptr;
  PfnFfxDestroyContext destroy_ = nullptr;
  PfnFfxDispatch dispatch_ = nullptr;
  PfnFfxQuery query_ = nullptr;
  uint64_t version_ = 0;
  ffxContext context_ = nullptr;
  uint32_t made_for_[4] = {}, flags_ = 0;
  bool fresh_ = true;
};

}  // namespace

std::unique_ptr<Upscaler> make_fsr(backend::Device& device, const Choice& choice, std::string* error) {
  auto fsr = std::make_unique<Fsr>(device, choice);
  return fsr->open(error) ? std::move(fsr) : nullptr;
}

#endif

}  // namespace bf::render::features::temporal
