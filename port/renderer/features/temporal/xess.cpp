// Intel XeSS through libxess.dll of Intel's XeSS SDK 3.0.2 (upscaler.h). The two headers under xess/ are Intel's,
// unchanged, with their licence (xess/LICENSE.txt).
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

#include "upscaler.h"

// BF_NO_XESS leaves all of it out (port/app/build/render_build.py, XESS).
#if defined(_WIN32) && !defined(BF_NO_XESS)
#include "xess/xess_vk.h"
#endif

namespace bf::render::features::temporal {

#if defined(_WIN32) && !defined(BF_NO_XESS)

namespace {

HMODULE library() {
  static const HMODULE module = [] {
    const std::filesystem::path folder = libraries_folder();
    return folder.empty() ? nullptr : LoadLibraryW((folder / "libxess.dll").c_str());
  }();
  return module;
}

template <typename T>
T function(const char* name) {
  return library() ? reinterpret_cast<T>(GetProcAddress(library(), name)) : nullptr;
}

void say(const char* message, xess_logging_level_t level) {
  static int left = 16;
  if (left <= 0) return;
  --left;
  backend::log(level >= XESS_LOGGING_LEVEL_ERROR ? 2 : 1, "Intel XeSS: %s", message ? message : "");
}

xess_vk_image_view_info view_of(const motion::ScreenImage& image) {
  xess_vk_image_view_info v{};
  v.imageView = image.sampled, v.image = image.image;
  v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, image.layer, 1};
  v.format = image.format;
  v.width = image.width, v.height = image.height;
  return v;
}

class Xess final : public Upscaler {
 public:
  explicit Xess(backend::Device& device) : device_(device) {}
  ~Xess() override {
    if (!context_) return;
    device_.wait_idle();
    destroy_(context_);
  }

  bool open(std::string* error) {
    if (!library()) return fail(error, "Intel's library is not beside the program");
    create_ = function<decltype(&xessVKCreateContext)>("xessVKCreateContext");
    init_ = function<decltype(&xessVKInit)>("xessVKInit");
    execute_ = function<decltype(&xessVKExecute)>("xessVKExecute");
    destroy_ = function<decltype(&xessDestroyContext)>("xessDestroyContext");
    if (!create_ || !init_ || !execute_ || !destroy_) return fail(error, "Intel's library lacks a function");
    if (const xess_result_t made = create_(device_.instance->handle, device_.physical, device_.handle, &context_);
        made < 0 || !context_) {
      context_ = nullptr;
      return fail(error, "Intel says that XeSS does not run on this card", made);
    }
    if (auto set = function<decltype(&xessSetLoggingCallback)>("xessSetLoggingCallback")) {
      set(context_, XESS_LOGGING_LEVEL_WARNING, &say);
    }
    xess_version_t v{};
    if (auto get = function<decltype(&xessGetVersion)>("xessGetVersion")) get(&v);
    char name[64];
    std::snprintf(name, sizeof(name), "Intel XeSS %u.%u.%u", v.major, v.minor, v.patch);
    name_ = name;
    return true;
  }

 protected:
  bool ready(const UpscaleInputs& in) const override {
    return made_for_[0] == in.color.width && made_for_[1] == in.color.height && made_for_[2] == in.output.width &&
           made_for_[3] == in.output.height && light_ == is_light(in.color.format);
  }

  // xessVKInit hands its own copies to the first queue of the card, which is the one we draw on, and waits for them. So
  // it has our queues to itself: beside a submit of ours it left the card standing (docs/r2d/temporal.md, "In play").
  // What takes long, the pipelines, is made before.
  bool prepare(const UpscaleInputs& in, std::string* error) override {
    if (made_for_[0]) device_.wait_idle();
    light_ = is_light(in.color.format);
    xess_vk_init_params_t p{};
    p.outputResolution = {in.output.width, in.output.height};
    p.qualitySetting = quality(float(in.output.width) / float(in.color.width));
    p.initFlags =
        XESS_INIT_FLAG_INVERTED_DEPTH | (light_ ? XESS_INIT_FLAG_ENABLE_AUTOEXPOSURE : XESS_INIT_FLAG_LDR_INPUT_COLOR);
    made_for_[0] = 0;
    const auto build = function<decltype(&xessVKBuildPipelines)>("xessVKBuildPipelines");
    if (!built_ && build) {
      if (const xess_result_t made = build(context_, VK_NULL_HANDLE, true, p.initFlags); made < 0)
        return fail(error, "XeSS could not make its pipelines", made);
    }
    built_ = true;  // Intel takes them only before the first start of a context
    {
      const backend::Device::Held held = device_.hold_queues();
      if (device_.lost() || held.stands) return fail(error, "the card stands");
      const auto begun = std::chrono::steady_clock::now();
      if (const xess_result_t made = init_(context_, &p); made < 0) return fail(error, "XeSS could not start", made);
      backend::log(0, "Intel XeSS had the queues to itself for %.1f ms",
                   std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count());
    }
    made_for_[0] = in.color.width, made_for_[1] = in.color.height;
    made_for_[2] = in.output.width, made_for_[3] = in.output.height;
    fresh_ = true;
    return true;
  }

  int record(const UpscaleInputs& in) override {
    xess_vk_execute_params_t p{};
    p.colorTexture = view_of(in.color);
    p.velocityTexture = view_of(in.motion);
    p.depthTexture = view_of(in.depth);
    p.outputTexture = view_of(in.output);
    p.jitterOffsetX = in.jitter[0], p.jitterOffsetY = in.jitter[1];
    p.exposureScale = 1.0f;
    p.resetHistory = in.reset || fresh_;
    p.inputWidth = in.color.width, p.inputHeight = in.color.height;
    fresh_ = false;
    const xess_result_t result = execute_(context_, in.cmd, &p);
    return result < 0 ? int(result) : 0;
  }

 private:
  static bool fail(std::string* error, const char* why, int code = 0) {
    if (error) *error = std::string(why) + (code ? " (" + std::to_string(code) + ")" : "");
    return false;
  }

  static bool is_light(VkFormat f) {
    return f == VK_FORMAT_R16G16B16A16_SFLOAT || f == VK_FORMAT_B10G11R11_UFLOAT_PACK32;
  }

  // Intel's own mode for a ratio: each stands for the ratios up to the next one.
  static xess_quality_settings_t quality(float ratio) {
    static constexpr struct {
      float ratio;
      xess_quality_settings_t setting;
    } kSettings[] = {{1.0f, XESS_QUALITY_SETTING_AA},
                     {1.3f, XESS_QUALITY_SETTING_ULTRA_QUALITY_PLUS},
                     {1.5f, XESS_QUALITY_SETTING_ULTRA_QUALITY},
                     {1.7f, XESS_QUALITY_SETTING_QUALITY},
                     {2.0f, XESS_QUALITY_SETTING_BALANCED},
                     {2.3f, XESS_QUALITY_SETTING_PERFORMANCE},
                     {3.0f, XESS_QUALITY_SETTING_ULTRA_PERFORMANCE}};
    const auto* best = &kSettings[0];
    for (const auto& s : kSettings) {
      if (std::abs(s.ratio - ratio) < std::abs(best->ratio - ratio)) best = &s;
    }
    return best->setting;
  }

  backend::Device& device_;
  decltype(&xessVKCreateContext) create_ = nullptr;
  decltype(&xessVKInit) init_ = nullptr;
  decltype(&xessVKExecute) execute_ = nullptr;
  decltype(&xessDestroyContext) destroy_ = nullptr;
  xess_context_handle_t context_ = nullptr;
  uint32_t made_for_[4] = {};
  bool light_ = false, fresh_ = true, built_ = false;
};

}  // namespace

namespace {
bool wanted_extensions(VkInstance instance, VkPhysicalDevice card, std::vector<std::string>& out) {
  auto ask = function<decltype(&xessVKGetRequiredDeviceExtensions)>("xessVKGetRequiredDeviceExtensions");
  uint32_t count = 0;
  const char* const* names = nullptr;
  if (!ask || ask(instance, card, &count, &names) != XESS_RESULT_SUCCESS) return false;
  for (uint32_t i = 0; i < count; ++i) out.push_back(names[i]);
  return true;
}
}  // namespace

void xess_extensions(VkInstance instance, VkPhysicalDevice card, std::vector<std::string>& out) {
  wanted_extensions(instance, card, out);
}

// Its context wants a device with its extensions, which this start may not have: so the card is asked for them.
bool xess_runs(backend::Device& device) {
  std::vector<std::string> wanted;
  if (!wanted_extensions(device.instance->handle, device.physical, wanted)) return false;
  uint32_t count = 0;
  device.fn.vkEnumerateDeviceExtensionProperties(device.physical, nullptr, &count, nullptr);
  std::vector<VkExtensionProperties> there(count);
  if (count) device.fn.vkEnumerateDeviceExtensionProperties(device.physical, nullptr, &count, there.data());
  return std::all_of(wanted.begin(), wanted.end(), [&](const std::string& name) {
    return std::any_of(there.begin(), there.end(), [&](const auto& e) { return name == e.extensionName; });
  });
}

std::unique_ptr<Upscaler> make_xess(backend::Device& device, std::string* error) {
  auto xess = std::make_unique<Xess>(device);
  return xess->open(error) ? std::move(xess) : nullptr;
}

#else

void xess_extensions(VkInstance, VkPhysicalDevice, std::vector<std::string>&) {}
bool xess_runs(backend::Device&) { return false; }

std::unique_ptr<Upscaler> make_xess(backend::Device&, std::string* error) {
  if (error) *error = "not in this build";
  return nullptr;
}

#endif

}  // namespace bf::render::features::temporal
