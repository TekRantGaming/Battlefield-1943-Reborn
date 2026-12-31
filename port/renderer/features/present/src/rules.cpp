// The rules of our present that need no GPU (task T-0210). rules.h says where each comes from.
#include "rules.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bf::render::present {

// ---- The render scale ----

int32_t RenderScale::host_x(int64_t guest) const { return int32_t(std::floor(double(guest) * x + 0.5)); }
int32_t RenderScale::host_y(int64_t guest) const { return int32_t(std::floor(double(guest) * y + 0.5)); }
uint32_t RenderScale::host_width(uint32_t guest) const { return uint32_t(std::max(host_x(guest), int32_t(1))); }
uint32_t RenderScale::host_height(uint32_t guest) const { return uint32_t(std::max(host_y(guest), int32_t(1))); }

ScaleChoice choose_render_scale(const ScaleInputs& in) {
  // The largest scale at which the game's image fits the output, at least 1, at most what the largest texture allows;
  // or the forced one. Filling the output (D43): the scale is per axis, the vertical one computed or forced, the
  // horizontal one from the image's aspect ratio. D157: the scale from the output divided by the upscaler's ratio;
  // under 1 the image is larger than the output (supersampling).
  ScaleChoice out;
  const uint32_t guest_width = std::max(in.guest_width, 1u), guest_height = std::max(in.guest_height, 1u);
  const double guest_aspect = double(guest_width) / guest_height;
  const double output_aspect = in.output_height ? double(in.output_width) / in.output_height : guest_aspect;
  const double image_aspect = in.aspect > 0.0 ? in.aspect : output_aspect;
  out.fill = in.widens_cameras && in.fill_screen && std::abs(image_aspect / guest_aspect - 1.0) > 0.01;
  const double fit = out.fill ? std::min(double(in.output_height) / guest_height,
                                         double(in.output_width) / (guest_width * image_aspect / guest_aspect))
                              : std::min(double(in.output_width) / guest_width, double(in.output_height) / guest_height);
  const double forced = in.resolution_scale;
  const double ratio = in.upscale_ratio;
  out.forced = forced > 0.0;
  out.divided = forced <= 0.0 && ratio > 0.0 && std::abs(ratio - 1.0) > 1e-3;
  const double from_output = out.divided ? fit / ratio : fit;
  const double factor = out.fill ? image_aspect / guest_aspect : 1.0;
  const double max_scale =
      in.max_texture_2d
          ? double(in.max_texture_2d) / std::max(guest_width * std::max(factor, 1.0), double(guest_height))
          : 1.0;
  const double highest = std::max(max_scale, 1.0);
  const double scale =
      std::clamp(forced > 0.0 ? forced : from_output, std::min(1.0 / std::min(factor, 1.0), highest), highest);
  // A taller output keeps the horizontal scale at least 1 (the vertical one grows instead).
  out.scale.y = float(scale);
  out.scale.x = float(scale * factor);
  out.aspect_factor = double(out.scale.x) / double(out.scale.y);
  return out;
}

// ---- The spatial scaling ----

Filter parse_filter(std::string_view name) {
  if (name == "fsr") return Filter::kFsr;
  if (name == "nis") return Filter::kNis;
  return Filter::kBilinear;
}

Sharpening sharpening_for(Filter filter, float sharpness) {
  Sharpening s;
  switch (filter) {
    case Filter::kFsr:
      // AMD's default is 0.2 stops; 0 leaves RCAS out, 1 is RCAS's sharpest (0 stops).
      s.rcas_stops = sharpness < 0.0f    ? 0.2f
                     : sharpness == 0.0f ? -1.0f
                                         : 2.0f * (1.0f - std::min(sharpness, 1.0f));
      break;
    case Filter::kNis:
      s.nis = sharpness < 0.0f ? 0.5f : std::min(sharpness, 1.0f);
      break;
    default:
      s.cas = sharpness > 0.0f ? std::min(sharpness, 1.0f) : -1.0f;
      break;
  }
  s.active = filter != Filter::kBilinear || s.cas > 0.0f;
  return s;
}

std::vector<Size> scaling_steps(Size in, Size out) {
  std::vector<Size> steps;
  if (out.width < in.width || out.height < in.height || out == in) return steps;
  // As few passes as keep each within 2x on an axis, the ratio shared evenly between them.
  const double rx = double(out.width) / in.width, ry = double(out.height) / in.height;
  const int passes = std::max(1, int(std::ceil(std::log2(std::max(rx, ry)) - 1e-9)));
  for (int i = 1; i < passes; ++i) {
    const double t = double(i) / passes;
    steps.push_back({uint32_t(std::lround(in.width * std::pow(rx, t))),
                     uint32_t(std::lround(in.height * std::pow(ry, t)))});
  }
  steps.push_back(out);
  return steps;
}

Rect letterbox(uint32_t output_width, uint32_t output_height, uint32_t width, uint32_t height) {
  const float scale = std::min(float(output_width) / float(width), float(output_height) / float(height));
  const uint32_t scaled_width = uint32_t(float(width) * scale), scaled_height = uint32_t(float(height) * scale);
  Rect to;
  to.x = int32_t((output_width - scaled_width) / 2);
  to.y = int32_t((output_height - scaled_height) / 2);
  to.width = scaled_width;
  to.height = scaled_height;
  return to;
}

NisArch nis_arch_for_vendor(uint32_t vendor_id) {
  // DiligentCore's adapter vendors from the PCI vendor ids: AMD 0x1002, Intel 0x8086; anything else is NVIDIA's.
  if (vendor_id == 0x1002) return NisArch::kAmd;
  if (vendor_id == 0x8086) return NisArch::kIntel;
  return NisArch::kNvidia;
}

NisBlocks nis_blocks(NisArch arch, bool scaler) {
  NisBlocks b;
  b.block_width = 32;
  b.block_height = scaler ? 24 : 32;
  b.threads = arch == NisArch::kNvidia ? 128 : 256;
  return b;
}

namespace {

// NVScalerUpdateConfig with both viewports at 0, 0 and the HDR mode None.
bool nis_config(NisConfig& config, float sharpness, Size in, Size texture, Size out, Size out_texture) {
  sharpness = std::max<float>(std::min<float>(1.f, sharpness), 0.f);
  const float sharpen_slider = sharpness - 0.5f;  // 0 to 1 as minus 0.5 to 0.5
  const float MaxScale = (sharpen_slider >= 0.0f) ? 1.25f : 1.75f;
  const float MinScale = (sharpen_slider >= 0.0f) ? 1.25f : 1.0f;
  const float LimitScale = (sharpen_slider >= 0.0f) ? 1.25f : 1.0f;
  const float kDetectRatio = 2 * 1127.f / 1024.f;
  const float kDetectThres = 64.0f / 1024.0f;
  const float kMinContrastRatio = 2.0f;
  const float kMaxContrastRatio = 10.0f;
  const float kSharpStartY = 0.45f;
  const float kSharpEndY = 0.9f;
  const float kSharpStrengthMin = std::max<float>(0.0f, 0.4f + sharpen_slider * MinScale * 1.2f);
  const float kSharpStrengthMax = 1.6f + sharpen_slider * MaxScale * 1.8f;
  const float kSharpLimitMin = std::max<float>(0.1f, 0.14f + sharpen_slider * LimitScale * 0.32f);
  const float kSharpLimitMax = 0.5f + sharpen_slider * LimitScale * 0.6f;
  const float kRatioNorm = 1.0f / (kMaxContrastRatio - kMinContrastRatio);
  const float kSharpScaleY = 1.0f / (kSharpEndY - kSharpStartY);
  const float kSharpStrengthScale = kSharpStrengthMax - kSharpStrengthMin;
  const float kSharpLimitScale = kSharpLimitMax - kSharpLimitMin;

  config.kInputViewportWidth = in.width == 0 ? texture.width : in.width;
  config.kInputViewportHeight = in.height == 0 ? texture.height : in.height;
  config.kOutputViewportWidth = out.width == 0 ? out_texture.width : out.width;
  config.kOutputViewportHeight = out.height == 0 ? out_texture.height : out.height;
  if (config.kInputViewportWidth == 0 || config.kInputViewportHeight == 0 || config.kOutputViewportWidth == 0 ||
      config.kOutputViewportHeight == 0)
    return false;
  config.kInputViewportOriginX = 0;
  config.kInputViewportOriginY = 0;
  config.kOutputViewportOriginX = 0;
  config.kOutputViewportOriginY = 0;
  config.kSrcNormX = 1.f / texture.width;
  config.kSrcNormY = 1.f / texture.height;
  config.kDstNormX = 1.f / out_texture.width;
  config.kDstNormY = 1.f / out_texture.height;
  config.kScaleX = config.kInputViewportWidth / float(config.kOutputViewportWidth);
  config.kScaleY = config.kInputViewportHeight / float(config.kOutputViewportHeight);
  config.kDetectRatio = kDetectRatio;
  config.kDetectThres = kDetectThres;
  config.kMinContrastRatio = kMinContrastRatio;
  config.kRatioNorm = kRatioNorm;
  config.kContrastBoost = 1.0f;
  config.kEps = 1.0f / 255.0f;
  config.kSharpStartY = kSharpStartY;
  config.kSharpScaleY = kSharpScaleY;
  config.kSharpStrengthMin = kSharpStrengthMin;
  config.kSharpStrengthScale = kSharpStrengthScale;
  config.kSharpLimitMin = kSharpLimitMin;
  config.kSharpLimitScale = kSharpLimitScale;
  if (config.kScaleX < 0.5f || config.kScaleX > 1.f || config.kScaleY < 0.5f || config.kScaleY > 1.f) return false;
  return true;
}

}  // namespace

bool nis_scaler_config(NisConfig& config, float sharpness, Size in, Size texture, Size out) {
  // As NativeXRenderer calls it: the output viewport the whole output texture.
  return nis_config(config, sharpness, in, texture, out, out);
}

bool nis_sharpen_config(NisConfig& config, float sharpness, Size in, Size texture) {
  // NVSharpenUpdateConfig: the output viewport is the input's, the output texture the input texture.
  return nis_config(config, sharpness, in, texture, in, texture);
}

// ---- The gamma ramp ----

void ramp_texels(const GammaRamp& ramp, uint32_t (&texels)[4][256]) {
  std::memset(texels, 0, sizeof(texels));
  std::memcpy(texels[0], ramp.table, sizeof(ramp.table));
  for (uint32_t i = 0; i < 128; ++i) {
    for (uint32_t channel = 0; channel < 3; ++channel) texels[1 + channel][i] = ramp.pwl[i][channel];
  }
}

bool gamma_uses_pwl(uint32_t guest_format) { return guest_format == 7 || guest_format == 54; }

// ---- The present modes ----

std::string wanted_present_mode(int vsync, bool force_vsync, const std::string& cvar) {
  if (force_vsync || vsync == 1) return "vsync";
  return vsync == 0 ? "immediate" : cvar;
}

std::vector<VkPresentModeKHR> present_modes_for(const std::string& mode, bool vsync_mailbox) {
  // D107: V-Sync is FIFO, which every driver offers (NVIDIA's MAILBOX queued three frames at the display's rate).
  if (mode == "vsync" && vsync_mailbox) return {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_FIFO_KHR};
  if (mode == "vsync") return {VK_PRESENT_MODE_FIFO_KHR};
  if (mode == "mailbox") return {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_FIFO_KHR};
  if (mode == "immediate") return {VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_FIFO_KHR};
  return {};
}

VkPresentModeKHR pick_present_mode(const std::vector<VkPresentModeKHR>& modes, bool vsync,
                                   const std::vector<VkPresentModeKHR>& supported) {
  std::vector<VkPresentModeKHR> preferred = modes;
  if (preferred.empty()) {
    if (vsync) {
      preferred = {VK_PRESENT_MODE_FIFO_RELAXED_KHR, VK_PRESENT_MODE_FIFO_KHR};
    } else {
      preferred = {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_FIFO_KHR};
    }
  }
  for (VkPresentModeKHR mode : preferred) {
    if (std::find(supported.begin(), supported.end(), mode) != supported.end()) return mode;
  }
  return VK_PRESENT_MODE_FIFO_KHR;
}

VkPresentModeKHR present_mode_instead(VkPresentModeKHR wanted, const std::vector<VkPresentModeKHR>& supported,
                                      const std::vector<VkPresentModeKHR>& avoided, bool fifo_too) {
  const auto in = [](const std::vector<VkPresentModeKHR>& list, VkPresentModeKHR mode) {
    return std::find(list.begin(), list.end(), mode) != list.end();
  };
  if (!in(avoided, wanted)) return wanted;
  for (VkPresentModeKHR mode : {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_FIFO_KHR})
    if (in(supported, mode) && !in(avoided, mode) && (fifo_too || mode != VK_PRESENT_MODE_FIFO_KHR)) return mode;
  return wanted;
}

// ---- NIS's coefficients ----

const float kNisCoefScale[kNisPhases][kNisFilterSize] = {
#include "nis_coef_scale.inc"
};
const float kNisCoefUsm[kNisPhases][kNisFilterSize] = {
#include "nis_coef_usm.inc"
};

}  // namespace bf::render::present
