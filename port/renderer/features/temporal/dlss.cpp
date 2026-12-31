// NVIDIA DLSS Super Resolution through NGX of NVIDIA's DLSS SDK 310 (upscaler.h). NVIDIA's headers and its small
// library for the link are not in this repository, since its licence keeps them out of an open one: render_build.py
// says where the build looks for them. Without them DLSS is not there and all else is.
#include <cmath>
#include <cstdio>
#include <filesystem>

#include "upscaler.h"

#if defined(_WIN32) && __has_include(<nvsdk_ngx_vk.h>)
#define BF_DLSS 1
#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_vk.h>
#include <nvsdk_ngx_vk.h>
#endif

namespace bf::render::features::temporal {

#if defined(BF_DLSS)

namespace {

constexpr char kProject[] = "f228cb9b-24c5-45db-b089-7e6c6ba2be8c";

void NVSDK_CONV say(const char* message, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature) {
  static int left = 40;
  if (left <= 0 || !message) return;
  --left;
  std::string line(message);
  while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
  backend::log(0, "NVIDIA NGX: %s", line.c_str());
}

NVSDK_NGX_Resource_VK resource(const motion::ScreenImage& image, bool written) {
  return NVSDK_NGX_Create_ImageView_Resource_VK(image.sampled, image.image,
                                                {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, image.layer, 1}, image.format,
                                                image.width, image.height, written);
}

class Dlss final : public Upscaler {
 public:
  explicit Dlss(backend::Device& device) : device_(device) {}
  ~Dlss() override {
    if (!started_) return;
    device_.wait_idle();
    if (feature_) NVSDK_NGX_VULKAN_ReleaseFeature(feature_);
    if (parameters_) NVSDK_NGX_VULKAN_DestroyParameters(parameters_);
    NVSDK_NGX_VULKAN_Shutdown1(device_.handle);
  }

  bool open(std::string* error) {
    const std::filesystem::path folder = libraries_folder();
    if (folder.empty() || GetFileAttributesW((folder / "nvngx_dlss.dll").c_str()) == INVALID_FILE_ATTRIBUTES) {
      return fail(error, "NVIDIA's library is not beside the program");
    }
    const std::wstring wide = folder.wstring();
    const wchar_t* const path = wide.c_str();
    NVSDK_NGX_FeatureCommonInfo info{};
    info.PathListInfo = {&path, 1};
    info.LoggingInfo.LoggingCallback = &say;
    info.LoggingInfo.MinimumLoggingLevel =
        std::getenv("BF_TEMPORAL_NGX_LOG") ? NVSDK_NGX_LOGGING_LEVEL_ON : NVSDK_NGX_LOGGING_LEVEL_OFF;
    info.LoggingInfo.DisableOtherLoggingSinks = true;
    NVSDK_NGX_Result r = NVSDK_NGX_VULKAN_Init_with_ProjectID(kProject, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1", path,
                                                              device_.instance->handle, device_.physical,
                                                              device_.handle, nullptr, nullptr, &info);
    if (NVSDK_NGX_FAILED(r)) return fail(error, "NVIDIA's NGX does not start", r);
    started_ = true;
    // The driver's own, as the table's writes into the calls' thread, in which `record` runs.
    barrier_ = reinterpret_cast<PFN_vkCmdPipelineBarrier>(
        device_.fn.vkGetDeviceProcAddr(device_.handle, "vkCmdPipelineBarrier"));
    r = NVSDK_NGX_VULKAN_GetCapabilityParameters(&parameters_);
    if (NVSDK_NGX_FAILED(r) || !parameters_) return fail(error, "NVIDIA's NGX says nothing of this card", r);
    int available = 0, old_driver = 0;
    parameters_->Get(NVSDK_NGX_Parameter_SuperSampling_Available, &available);
    parameters_->Get(NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &old_driver);
    if (old_driver) return fail(error, "NVIDIA says that DLSS needs a newer driver");
    if (!available) return fail(error, "NVIDIA says that DLSS does not run on this card");
    name_ = "NVIDIA DLSS";
    return true;
  }

 protected:
  bool ready(const UpscaleInputs& in) const override {
    return made_for_[0] == in.color.width && made_for_[1] == in.color.height && made_for_[2] == in.output.width &&
           made_for_[3] == in.output.height && light_ == is_light(in.color.format);
  }

  bool prepare(const UpscaleInputs& in, std::string* error) override {
    if (feature_) {
      device_.wait_idle();
      NVSDK_NGX_VULKAN_ReleaseFeature(feature_);
      feature_ = nullptr;
    }
    // NVIDIA's own mode: of those that take the size of the view, the one whose best size lies nearest.
    static constexpr NVSDK_NGX_PerfQuality_Value kModes[] = {
        NVSDK_NGX_PerfQuality_Value_DLAA, NVSDK_NGX_PerfQuality_Value_MaxQuality, NVSDK_NGX_PerfQuality_Value_Balanced,
        NVSDK_NGX_PerfQuality_Value_MaxPerf, NVSDK_NGX_PerfQuality_Value_UltraPerformance};
    uint32_t nearest = ~0u;
    for (const auto mode : kModes) {
      uint32_t w = 0, h = 0, most_w = 0, most_h = 0, least_w = 0, least_h = 0;
      float sharpness = 0.0f;
      const NVSDK_NGX_Result r = NGX_DLSS_GET_OPTIMAL_SETTINGS(parameters_, in.output.width, in.output.height, mode, &w,
                                                               &h, &most_w, &most_h, &least_w, &least_h, &sharpness);
      if (NVSDK_NGX_FAILED(r) || !w) continue;
      const uint32_t away = uint32_t(std::abs(int(w) - int(in.color.width)));
      if (away < nearest) nearest = away, mode_ = mode;
    }
    if (nearest == ~0u) return fail(error, "NVIDIA has no mode for this size");
    light_ = is_light(in.color.format);
    made_for_[0] = in.color.width, made_for_[1] = in.color.height;
    made_for_[2] = in.output.width, made_for_[3] = in.output.height;
    return true;
  }

  int record(const UpscaleInputs& in) override {
    const bool fresh = !feature_;
    if (fresh) {
      NVSDK_NGX_DLSS_Create_Params p{};
      p.Feature.InWidth = in.color.width, p.Feature.InHeight = in.color.height;
      p.Feature.InTargetWidth = in.output.width, p.Feature.InTargetHeight = in.output.height;
      p.Feature.InPerfQualityValue = mode_;
      p.InFeatureCreateFlags =
          NVSDK_NGX_DLSS_Feature_Flags_MVLowRes | NVSDK_NGX_DLSS_Feature_Flags_DepthInverted |
          (light_ ? NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure : 0);
      const NVSDK_NGX_Result r = NGX_VULKAN_CREATE_DLSS_EXT1(device_.handle, in.cmd, 1, 1, &feature_, parameters_, &p);
      if (NVSDK_NGX_FAILED(r) || !feature_) {
        feature_ = nullptr;
        return NVSDK_NGX_FAILED(r) ? int(r) : -1;
      }
    }
    NVSDK_NGX_Resource_VK color = resource(in.color, false), depth = resource(in.depth, false),
                          motion = resource(in.motion, false), output = resource(in.output, true);
    NVSDK_NGX_VK_DLSS_Eval_Params e{};
    e.Feature.pInColor = &color, e.Feature.pInOutput = &output;
    e.pInDepth = &depth, e.pInMotionVectors = &motion;
    NVSDK_NGX_Resource_VK reactive{};
    if (in.reactive.image) reactive = resource(in.reactive, false), e.pInBiasCurrentColorMask = &reactive;
    e.InJitterOffsetX = in.jitter[0], e.InJitterOffsetY = in.jitter[1];
    e.InRenderSubrectDimensions = {in.color.width, in.color.height};
    e.InReset = in.reset || fresh;
    e.InMVScaleX = e.InMVScaleY = 1.0f;
    e.InFrameTimeDeltaInMsec = in.frame_ms;
    // NGX clears the output outside of any shader, and our transitions wait for shaders alone.
    wait_for_all(in.cmd);
    const NVSDK_NGX_Result r = NGX_VULKAN_EVALUATE_DLSS_EXT(in.cmd, feature_, parameters_, &e);
    wait_for_all(in.cmd);
    return NVSDK_NGX_FAILED(r) ? int(r) : 0;
  }

 private:
  void wait_for_all(VkCommandBuffer cmd) const {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    barrier_(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &barrier, 0, nullptr, 0,
             nullptr);
  }
  static bool fail(std::string* error, const char* why, unsigned code = 0) {
    char number[16] = "";
    if (code) std::snprintf(number, sizeof(number), " (%08X)", code);
    if (error) *error = std::string(why) + number;
    return false;
  }
  static bool is_light(VkFormat f) {
    return f == VK_FORMAT_R16G16B16A16_SFLOAT || f == VK_FORMAT_B10G11R11_UFLOAT_PACK32;
  }

  backend::Device& device_;
  NVSDK_NGX_Parameter* parameters_ = nullptr;
  NVSDK_NGX_Handle* feature_ = nullptr;
  PFN_vkCmdPipelineBarrier barrier_ = nullptr;
  NVSDK_NGX_PerfQuality_Value mode_ = NVSDK_NGX_PerfQuality_Value_MaxQuality;
  uint32_t made_for_[4] = {};
  bool light_ = false, started_ = false;
};

}  // namespace

namespace {
// What NVIDIA's questions about a card without a device take.
struct Question {
  std::wstring folder = libraries_folder().wstring();
  const wchar_t* path = folder.c_str();
  NVSDK_NGX_FeatureCommonInfo common{};
  NVSDK_NGX_FeatureDiscoveryInfo info{};
  Question() {
    info.SDKVersion = NVSDK_NGX_Version_API;
    info.FeatureID = NVSDK_NGX_Feature_SuperSampling;
    info.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
    info.Identifier.v.ProjectDesc = {kProject, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1"};
    common.PathListInfo = {&path, 1};
    info.ApplicationDataPath = path;
    info.FeatureInfo = &common;
  }
};
bool there() {
  const std::filesystem::path folder = libraries_folder();
  return !folder.empty() && GetFileAttributesW((folder / "nvngx_dlss.dll").c_str()) != INVALID_FILE_ATTRIBUTES;
}
}  // namespace

bool dlss_runs(backend::Device& device) {
  const Question asked;
  NVSDK_NGX_FeatureRequirement answer{};
  return there() &&
         !NVSDK_NGX_FAILED(
             NVSDK_NGX_VULKAN_GetFeatureRequirements(device.instance->handle, device.physical, &asked.info, &answer)) &&
         answer.FeatureSupported == NVSDK_NGX_FeatureSupportResult_Supported;
}

void dlss_extensions(VkInstance instance, VkPhysicalDevice card, std::vector<std::string>& out) {
  if (!there()) return;
  const Question asked;
  uint32_t count = 0;
  VkExtensionProperties* found = nullptr;
  if (NVSDK_NGX_FAILED(
          NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(instance, card, &asked.info, &count, &found))) {
    return;
  }
  for (uint32_t i = 0; i < count && found; ++i) out.push_back(found[i].extensionName);
}

std::unique_ptr<Upscaler> make_dlss(backend::Device& device, std::string* error) {
  auto dlss = std::make_unique<Dlss>(device);
  return dlss->open(error) ? std::move(dlss) : nullptr;
}

#else

void dlss_extensions(VkInstance, VkPhysicalDevice, std::vector<std::string>&) {}
bool dlss_runs(backend::Device&) { return false; }

std::unique_ptr<Upscaler> make_dlss(backend::Device&, std::string* error) {
  if (error) *error = "NVIDIA DLSS is not in this build";
  return nullptr;
}

#endif

}  // namespace bf::render::features::temporal
