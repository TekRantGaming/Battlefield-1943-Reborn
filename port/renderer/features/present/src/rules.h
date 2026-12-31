// The rules of our present (task T-0210, docs/renderer-feature-present.md) that need no GPU: the render scale chosen
// at the start, the spatial scaling's filter, sharpness and passes, the letterbox of the picture in the window, the
// present modes, the gamma ramp's texels and NVIDIA Image Scaling's constants. Each is written again from
// NativeXRenderer (Reborn 96ff0b1f: renderer.cpp, scale.h, scaling.cpp, gamma.cpp, device.cpp; MIT, Copyright (c)
// 2026 Gustavo Garcia), DiligentCore's SwapChainVkImpl.cpp with NativeXRenderer's patch 0009 (Apache 2.0), and
// NVIDIA's NIS_Config.h (MIT, third_party/). The place each follows is named at it; test/ checks them against that
// text.
//
// Host C++20 with the Vulkan headers (for the present mode values). Nothing of the game, ReXGlue, NativeXRenderer or
// DiligentCore.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <vulkan/vulkan_core.h>

namespace bf::render::present {

// ---- The render scale (scale.h, D37) ----

// Host pixels per guest pixel, per axis.
struct RenderScale {
  float x = 1.0f, y = 1.0f;

  bool scaled() const { return x != 1.0f || y != 1.0f; }
  // A guest pixel coordinate (an edge, or a size from 0) on the host: both edges of a rectangle round alike.
  int32_t host_x(int64_t guest) const;
  int32_t host_y(int64_t guest) const;
  uint32_t host_width(uint32_t guest) const;
  uint32_t host_height(uint32_t guest) const;
};

// What the choice at the start reads (renderer.cpp, after the device is made).
struct ScaleInputs {
  uint32_t guest_width = 1280, guest_height = 720;  // the profile's output size
  bool widens_cameras = true;                       // the profile's (Battlefield 1943's: true)
  uint32_t output_width = 0, output_height = 0;     // the swap chain's size
  uint32_t max_texture_2d = 0;                      // the device's largest 2D texture (0: unknown)
  bool fill_screen = true;                          // native_x_renderer_fill_screen
  double aspect = 0.0;                              // native_x_renderer_aspect (D104), 0: the output's
  double resolution_scale = 0.0;                    // native_x_renderer_resolution_scale, 0: from the output
  double upscale_ratio = 0.0;                       // native_x_renderer_upscale_ratio (D157)
};

struct ScaleChoice {
  RenderScale scale;
  double aspect_factor = 1.0;  // the cameras widened by this (AspectFactor), 1 when not filling
  bool fill = false;           // filling the output (D43)
  bool forced = false;         // native_x_renderer_resolution_scale named it
  bool divided = false;        // the output's scale divided by native_x_renderer_upscale_ratio
};

// The render scale for the output (renderer.cpp, the block after "The render scale (D37)").
ScaleChoice choose_render_scale(const ScaleInputs& in);

// ---- The spatial scaling into the window (scaling.cpp, D115) ----

enum class Filter : uint8_t { kBilinear, kFsr, kNis };

// "fsr" and "nis"; anything else is bilinear (Scaling::ParseFilter).
Filter parse_filter(std::string_view name);

// What Scaling::Initialize makes of native_x_renderer_sharpness for a filter.
struct Sharpening {
  float rcas_stops = -1.0f;  // FSR: RCAS's sharpness in stops (0 the sharpest); negative: no RCAS
  float nis = 0.5f;          // NIS: 0 to 1
  float cas = -1.0f;         // the stretch: CAS's sharpness 0 to 1; negative: none
  bool active = false;       // a filter other than the stretch, or the stretch with sharpening
};
Sharpening sharpening_for(Filter filter, float sharpness);

struct Size {
  uint32_t width = 0, height = 0;
  bool operator==(const Size&) const = default;
};

// The sizes of the passes from `in` to `out`, at most 2x on each axis a pass; empty when an axis shrinks or the sizes
// are equal (Scaling::Steps).
std::vector<Size> scaling_steps(Size in, Size out);

// A rectangle in pixels: the first pixel, then the size.
struct Rect {
  int32_t x = 0, y = 0;
  uint32_t width = 0, height = 0;
};

// Where the picture (`width` x `height`) goes in an output of `output_width` x `output_height`: as large as fits, its
// aspect ratio kept, centred (ComposePicture).
Rect letterbox(uint32_t output_width, uint32_t output_height, uint32_t width, uint32_t height);

// NVIDIA Image Scaling's block and thread group sizes for a vendor (NIS_Config.h's NISOptimizer; NativeXRenderer picks
// the architecture from the adapter's vendor: AMD, Intel, else NVIDIA).
enum class NisArch : uint8_t { kNvidia, kAmd, kIntel };
NisArch nis_arch_for_vendor(uint32_t vendor_id);
struct NisBlocks {
  uint32_t block_width = 32;
  uint32_t block_height = 24;
  uint32_t threads = 128;
};
NisBlocks nis_blocks(NisArch arch, bool scaler);

// NIS_Config.h's NISConfig (the shader's constant block, without the alignment of the C++ struct).
struct NisConfig {
  float kDetectRatio, kDetectThres, kMinContrastRatio, kRatioNorm;
  float kContrastBoost, kEps, kSharpStartY, kSharpScaleY;
  float kSharpStrengthMin, kSharpStrengthScale, kSharpLimitMin, kSharpLimitScale;
  float kScaleX, kScaleY, kDstNormX, kDstNormY;
  float kSrcNormX, kSrcNormY;
  uint32_t kInputViewportOriginX, kInputViewportOriginY, kInputViewportWidth, kInputViewportHeight;
  uint32_t kOutputViewportOriginX, kOutputViewportOriginY, kOutputViewportWidth, kOutputViewportHeight;
  float reserved0, reserved1;
};
static_assert(sizeof(NisConfig) == 112);
// NVScalerUpdateConfig with the HDR mode None, as NativeXRenderer calls it: the input's top left `in` of a texture of
// `texture`, into an output of `out` (its whole texture). False where NVIDIA's says false; the constants are written
// as far as it writes them.
bool nis_scaler_config(NisConfig& config, float sharpness, Size in, Size texture, Size out);
// NVSharpenUpdateConfig: the same at one size.
bool nis_sharpen_config(NisConfig& config, float sharpness, Size in, Size texture);
// The filter coefficients, 64 phases of 8 floats each (NIS_Config.h's coef_scale and coef_usm).
constexpr uint32_t kNisPhases = 64, kNisFilterSize = 8;
extern const float kNisCoefScale[kNisPhases][kNisFilterSize];
extern const float kNisCoefUsm[kNisPhases][kNisFilterSize];

// ---- The gamma ramp (gamma.cpp, D36) ----

// The guest's ramp as the graphics system reports it (the SDK's GammaRamp): the 256 entry table (10 bits a channel,
// blue in bits 0 to 9, green 10 to 19, red 20 to 29) and the piecewise linear ramp (128 entries of red, green and
// blue: base in bits 0 to 15, delta in 16 to 31).
struct GammaRamp {
  uint32_t table[256] = {};
  uint32_t pwl[128][3] = {};
  uint64_t version = 0;
};
// The ramp texture's texels, 256 x 4 of R32_UINT: row 0 the table, rows 1 to 3 the red, green and blue entries of the
// piecewise linear ramp (DisplayGamma::Update).
void ramp_texels(const GammaRamp& ramp, uint32_t (&texels)[4][256]);
// The piecewise linear ramp is applied to 10 bit front buffers: guest texture formats k_2_10_10_10 (7) and
// k_2_10_10_10_AS_16_16_16_16 (54); the table to every other (DisplayGamma::Apply).
bool gamma_uses_pwl(uint32_t guest_format);

// ---- The present modes (device.cpp, D106 and D107; DiligentCore's SwapChainVkImpl) ----

// The mode Reborn asks for: SetVsync's last value (-1 never called, 0 off, 1 on), frame generation's forced V-Sync,
// and native_x_renderer_present_mode (Device::WantedPresentMode).
std::string wanted_present_mode(int vsync, bool force_vsync, const std::string& cvar);
// The present modes for that mode, in order; empty: DiligentCore's for the sync interval (PresentModesFor).
// `vsync_mailbox`: Linux without forced V-Sync (Device::VsyncMailbox).
std::vector<VkPresentModeKHR> present_modes_for(const std::string& mode, bool vsync_mailbox);
// The swap chain's mode: the first of the application's modes the surface has, or with none given DiligentCore's for
// the sync interval (V-Sync: FIFO_RELAXED, FIFO; without: MAILBOX, IMMEDIATE, FIFO); FIFO when the surface has none of
// them (SwapChainVkImpl::CreateVulkanSwapChain).
VkPresentModeKHR pick_present_mode(const std::vector<VkPresentModeKHR>& modes, bool vsync,
                                   const std::vector<VkPresentModeKHR>& supported);

// An image of the window that never came (backend::SwapchainConfig::image_fence) costs one picture and a new swap chain.
// When that happens kLostImages times within kLostWithin seconds the present mode itself is to blame, and another one is
// taken: the picture matters more than V-Sync. The mode has another chance when the player changes V-Sync, and with the
// first swap chain that is made after kModeAvoided seconds.
constexpr uint32_t kLostImages = 3;
constexpr double kLostWithin = 60.0, kModeAvoided = 600.0;
class LostImages {
 public:
  // One more, at `now` in seconds. True when it is time for another mode; then it counts from nothing again.
  bool note(double now) {
    times_.push_back(now);
    while (now - times_.front() > kLostWithin) times_.erase(times_.begin());
    if (times_.size() < kLostImages) return false;
    times_.clear();
    return true;
  }

 private:
  std::vector<double> times_;
};
// `wanted`, unless it is one of the `avoided` ones: then the best of the others that the surface has, without tearing
// first and FIFO last, since it holds the frames back; FIFO not at all without `fifo_too`. `wanted` again when none is
// left.
VkPresentModeKHR present_mode_instead(VkPresentModeKHR wanted, const std::vector<VkPresentModeKHR>& supported,
                                      const std::vector<VkPresentModeKHR>& avoided, bool fifo_too = true);

// When a picture is given to the driver. NVIDIA's driver on Windows has a thread of its own that asks the clock without
// a pause while the card is behind: up to 3 ms of a processor in each frame. A picture that is given later may leave
// that thread asleep, which is not settled (docs/r2d/core.md). But the present itself is work, most of a millisecond,
// and when it begins only after the card is through, the screen gets the picture so much later. So the frame's end is
// submitted in two parts: all that it draws, then the few commands of the present, and the driver gets the picture when
// the card has done the first part.
enum class ShowWhen : uint8_t {
  kAtOnce = 0,       // as soon as the frame is submitted
  kDone = 1,         // when the card is through with it (for a measurement)
  kNearlyDone = 2,   // when the card has done all but the present's own commands
  kWhenBehind = 3,   // kNearlyDone in frames whose end finds the card at work, and else at once
};
constexpr bool early_submit(ShowWhen when, bool behind) {
  return when == ShowWhen::kNearlyDone || (when == ShowWhen::kWhenBehind && behind);
}

// The frames the CPU may be ahead of the GPU: Present waits for the frame two back (Device::kMaxFramesInFlight).
constexpr uint64_t kMaxFramesInFlight = 2;

// The game waits for each mask of its undergrowth until the GPU has drawn it (D430). All that the GPU still has in
// front of the mask makes that wait longer. So in the frame of such a read and for this many frames after it, Present
// waits for the frame `depth` back (D630, native_x_renderer_read_back_frames_in_flight: 1; 0 turns it off).
constexpr uint64_t kReadBackFrames = 120;
// How far back Present looks after frame `frame`, the first of which is 1. `last_read`: the frame in which the last
// read was recorded, 0 for none.
constexpr uint64_t frames_in_flight(uint64_t frame, uint64_t last_read, uint64_t depth) {
  const bool reads = last_read != 0 && frame <= last_read + kReadBackFrames;
  return reads && depth != 0 && depth < kMaxFramesInFlight ? depth : kMaxFramesInFlight;
}

// A present that finds nothing resolved at the game's front buffer is black, as in a fade. After 30 of them in a row
// the newest picture at the last front buffer that had one is shown instead, until the game's own has one again (D408).
class LastFront {
 public:
  static constexpr uint32_t kBlack = 30;
  // The game presents `address`, which has a picture or has none. The address whose picture is to be shown in its
  // place; 0: none.
  uint32_t note(uint32_t address, bool picture) {
    if (picture) {
      ended_ = in_a_row_ >= kBlack ? in_a_row_ : 0;
      in_a_row_ = 0;
      last_ = address;
      return 0;
    }
    ended_ = 0;
    ++in_a_row_;
    ++missing_;
    return in_a_row_ >= kBlack && last_ != address ? last_ : 0;
  }
  uint64_t missing() const { return missing_; }  // of all presents
  uint32_t in_a_row() const { return in_a_row_; }
  uint32_t ended() const { return ended_; }  // so many in a row, 30 or more, had none before this one, which has one
  // The log names a present without a picture: the first 8, each power of two after them, and where the last one's
  // picture begins to stand in.
  bool tells() const {
    return in_a_row_ && (missing_ <= 8 || (missing_ & (missing_ - 1)) == 0 || in_a_row_ == kBlack);
  }

 private:
  uint32_t last_ = 0, in_a_row_ = 0, ended_ = 0;
  uint64_t missing_ = 0;
};

}  // namespace bf::render::present
