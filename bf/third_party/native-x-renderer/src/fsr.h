// NativeXRenderer - AMD FidelityFX Super Resolution 3.1 on DiligentCore's Vulkan device (internal, D116).
//
// The temporal upscaler beside DLSS (upscaler.h), for the GPUs DLSS does not run on: AMD, Intel, NVIDIA GTX. AMD's
// FidelityFX API: its headers (thirdparty/ffx_api, MIT) and its signed amd_fidelityfx_vk.dll from the FidelityFX SDK
// 1.1.4, fetched when configuring and copied next to the game's executable, loaded at run time. FSR records its compute
// passes into DiligentCore's command buffer; the inputs are put in the states it is told they are in, and it puts them
// back in those states when it is done (the FidelityFX Vulkan backend's UnregisterResourcesVK).
//
// Linux (D809): AMD ships no library there, so FSR 3.1 is built from AMD's source (fsr_source.cpp, FidelityFX SDK 1.1.4)
// behind this same class; FSR 4 is Windows only.

#pragma once

#include <chrono>
#include <cstdint>
#include <string>

#include "DeviceContext.h"
#include "RenderDevice.h"
#include "Texture.h"

namespace native_x_renderer {

class Fsr {
 public:
  ~Fsr();

  // Loads AMD's library from the executable's folder. False (logged) when it is missing or not in this build.
  bool Load(Diligent::IRenderDevice* device);
  // The upscaler generations AMD's library lists for this GPU and driver (14 Nov 2026, TekRantGaming: only the
  // upscalers a GPU runs are offered): FSR 4 is listed on a Radeon RX 9000 only, FSR 3 everywhere it runs. False when
  // the library is missing or lists none.
  bool Generations(Diligent::IRenderDevice* device, bool* fsr4, bool* fsr3);

  // The input size FSR uses for an output and a quality mode (0 native AA, 1 quality, 2 balanced, 3 performance, 4
  // ultra performance: AMD's per-axis ratios 1, 1.5, 1.7, 2 and 3).
  static void RenderSize(uint32_t output_width, uint32_t output_height, int quality, uint32_t& width,
                         uint32_t& height);
  // AMD's jitter phase count for that pair of widths: 8 × the ratio squared.
  static uint32_t JitterPhases(uint32_t render_width, uint32_t output_width);

  struct Inputs {
    Diligent::ITexture* color = nullptr;   // the input size
    Diligent::ITexture* depth = nullptr;   // R32_FLOAT, the input size
    Diligent::ITexture* motion = nullptr;  // RG16F, input pixels, from this frame's position to the last's
    Diligent::ITexture* output = nullptr;  // the output size, an unordered access texture
    float jitter_x = 0.0f, jitter_y = 0.0f;  // input pixels, the picture's shift (x right, y down)
    bool reset = false;
    float sharpness = 0.0f;  // AMD's sharpening pass after the upscale, 0 (off) to 1
    bool inverted_depth = false;  // 1 at the near plane, 0 at the far one
    float camera_near = 0.1f, camera_far = 1000.0f, fov_y = 1.0f;
    Diligent::ITexture* reactive = nullptr;  // D825: R8_UNORM, the input size, or none
  };
  // Records the upscale into `context`'s command buffer (no render pass open). FSR's context is made on the first call
  // and again when the sizes, the color's range or the depth's direction change. False when it failed (logged).
  bool Dispatch(Diligent::IDeviceContext* context, const Inputs& in);

  // The generation asked for: 4 (FSR 4.1, machine learning; where the GPU and driver run it) or 3 (FSR 3.1). Before
  // the first Dispatch.
  void SetGeneration(int generation) { generation_ = generation; }
  // The version that runs ("FSR 4.1.2" or the like), empty before the first Dispatch.
  const std::string& version() const { return version_; }
  // Contexts made since the start (D803: one per size, flags or generation; each one an idle GPU first).
  uint32_t contexts_made() const { return contexts_made_; }
  // A live switch (D804): the context is kept (destroying it there lost the Vulkan device on an RTX 4070 Ti, runs xs3
  // and xs4) and its history started again at its next upscale; the library stays loaded.
  void Release() { reset_next_ = true; }

 private:
  bool CreateContext(uint32_t render_width, uint32_t render_height, uint32_t output_width, uint32_t output_height,
                     uint32_t flags);
  void DestroyContext();

  Diligent::IRenderDevice* device_ = nullptr;
  void* module_ = nullptr;  // amd_fidelityfx_loader_vk.dll (never unloaded)
  void* create_context_ = nullptr;
  void* destroy_context_ = nullptr;
  void* dispatch_ = nullptr;
  void* query_ = nullptr;
  void* context_ = nullptr;  // ffxContext
  uint32_t context_size_[4] = {};
  uint32_t context_flags_ = 0;
  uint32_t contexts_made_ = 0;
  bool reset_next_ = false;
  std::chrono::steady_clock::time_point last_dispatch_{};
  bool logged_version_ = false;
  int generation_ = 4;
  std::string version_;
};

}  // namespace native_x_renderer
