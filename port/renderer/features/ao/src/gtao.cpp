// See gtao.h (task T-0212). The rules are gtao.cpp's of NativeXRenderer (Reborn 0.4.8.12), written again.
#include "gtao.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <tuple>
#include <utility>

namespace bf::render::features::ao {

namespace {

#include "gtao_spirv.inc"
#include "gtao_first_spirv.inc"

static_assert(sizeof(Gtao::XeGtaoConstants) == 96, "GTAOConstants is 6 vec4");
static_assert(sizeof(Gtao::Constants) == 288, "the GtaoConstants block");

// XeGTAO.h's defaults, XeGTAO's denoise beta and KK's history weight (gtao.cpp).
constexpr float kDefaultRadiusMultiplier = 1.457f;
constexpr float kDefaultFalloffRange = 0.615f;
constexpr float kDefaultSampleDistributionPower = 2.0f;
constexpr float kDefaultThinOccluderCompensation = 0.0f;
constexpr float kDefaultDepthMipSamplingOffset = 3.30f;
constexpr uint32_t kDepthMipLevels = 5;
constexpr float kDenoiseBlurBeta = 1.2f;
constexpr float kHistoryWeight = 0.8f;

uint32_t round_up16(uint32_t v) { return (std::max(v, 1u) + 15) / 16 * 16; }

template <size_t N>
Code code(const uint32_t (&words)[N]) {
  return {words, sizeof(words)};
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// Settings.

GtaoSettings::Quality GtaoSettings::quality_of(const std::string& value) {
  return value == "full" ? Quality::kFull : value == "half" ? Quality::kHalf : Quality::kAuto;
}

void GtaoSettings::parse(const std::string& text) {
  size_t at = 0;
  while (at < text.size()) {
    size_t end = text.find_first_of(" ,;", at);
    if (end == std::string::npos) end = text.size();
    const std::string pair = text.substr(at, end - at);
    at = end + 1;
    const size_t eq = pair.find('=');
    if (eq == std::string::npos) continue;
    std::string name = pair.substr(0, eq);
    const std::string value = pair.substr(eq + 1);
    while (!name.empty() && name[0] == '-') name.erase(0, 1);  // --native_ao_mode=1 as the game's flags have it
    const double v = std::atof(value.c_str());
    const bool truth = value == "true" || value == "1";
    if (name == "native_ao_mode") mode = std::clamp(int(v), 0, 2);
    else if (name == "native_ao_strength") strength = std::clamp(int(v), 1, 3);
    else if (name == "native_ao_samples") samples = std::clamp(int(v), 1, 3);
    else if (name == "native_ao_quality") quality = quality_of(value);
    else if (name == "native_ao_normal_smoothing") normal_smoothing = std::clamp(int(v), 0, 2);
    else if (name == "native_ao_temporal") temporal = truth;
    else if (name == "native_ao_radius") radius = float(std::max(v, 0.0));
    else if (name == "native_ao_radius_scale") radius_scale = float(v);
    else if (name == "native_ao_falloff") falloff = float(std::max(v, 0.0));
    else if (name == "native_ao_power") power = float(std::max(v, 0.0));
    else if (name == "native_ao_fade") fade = float(std::max(v, 0.0));
    else if (name == "native_ao_keep_out") keep_out = truth;
  }
}

float Gtao::radius_in_near_planes(int strength) {
  switch (std::clamp(strength, 1, 3)) {
    case 1: return 6.0f;
    case 2: return 8.0f;
    default: return 12.0f;
  }
}

float Gtao::final_power(int strength) {
  switch (std::clamp(strength, 1, 3)) {
    case 1: return 1.6f;
    case 2: return 2.2f;
    default: return 3.0f;
  }
}

Gtao::Smoothing Gtao::smoothing_for(int level) {
  switch (level) {
    case 1: return {8.0f, 0.25f, 20.0f, 35.0f};
    case 2: return {16.0f, 0.5f, 35.0f, 60.0f};
    default: return {};
  }
}

bool Gtao::HistoryKey::operator==(const HistoryKey& o) const {
  return std::tie(mode, strength, samples, normal_smoothing, step, radius, radius_scale, falloff, power, fade, x, y,
                  width, height, z_min, z_max) ==
         std::tie(o.mode, o.strength, o.samples, o.normal_smoothing, o.step, o.radius, o.radius_scale, o.falloff,
                  o.power, o.fade, o.x, o.y, o.width, o.height, o.z_min, o.z_max);
}

// ---------------------------------------------------------------------------------------------------------------
// Programs and images.

bool Gtao::create(Work& work, std::string* error) {
  destroy();
  work_ = &work;
  using S = Slot;
  const char* const reads = std::getenv("BF_FEATURES_AO_READS");  // 0: NativeXRenderer's own programs
  have_ours_ = !(reads && *reads == '0') && work.device().features.storage_formats;
  bool ok = smooth_h_.compute(work, have_ours_ ? code(kGtaoSmoothHFirst) : code(kGtaoSmoothH),
                              {S::kPoint, S::kPoint, S::kImage}, "ao GTAO smooth normals h") &&
            smooth_v_.compute(work, have_ours_ ? code(kGtaoSmoothVFirst) : code(kGtaoSmoothV),
                              {S::kPoint, S::kPoint, S::kImage}, "ao GTAO smooth normals v") &&
            apply_.graphics(work, code(kGtaoApplyVs), code(kGtaoApplyPs), {S::kPoint, S::kPoint}, Blend::kMultiply,
                            "ao GTAO apply") &&
            show_.graphics(work, code(kGtaoApplyVs), code(kGtaoApplyPs), {S::kPoint, S::kPoint}, Blend::kNone,
                           "ao GTAO show");
  auto main_form = [&](uint32_t i, const Code& form, const char* name) {
    return our_main_[i].compute(work, form, {S::kPoint, S::kPoint, S::kImage, S::kImage}, name);
  };
  ok = ok &&
       (have_ours_
            ? our_prefilter_.compute(work, code(kGtaoPrefilterFirst),
                                     {S::kPoint, S::kImage, S::kImage, S::kImage, S::kImage, S::kImage},
                                     "ao GTAO prefilter") &&
                  our_normals_.compute(work, code(kGtaoNormalsFirst), {S::kPoint, S::kImage}, "ao GTAO normals") &&
                  our_smooth_h_.compute(work, code(kGtaoSmoothHRow), {S::kPoint, S::kPoint, S::kImage},
                                        "ao GTAO smooth normals h") &&
                  our_smooth_v_.compute(work, code(kGtaoSmoothVRow), {S::kPoint, S::kPoint, S::kImage},
                                        "ao GTAO smooth normals v") &&
                  main_form(0, code(kGtaoMainLowFirst), "ao GTAO main low") &&
                  main_form(1, code(kGtaoMainMediumFirst), "ao GTAO main medium") &&
                  main_form(2, code(kGtaoMainHighFirst), "ao GTAO main high") &&
                  our_denoise_.compute(work, code(kGtaoDenoiseFirst), {S::kPoint, S::kPoint, S::kImage},
                                       "ao GTAO denoise") &&
                  our_last_.compute(work, code(kGtaoDenoiseLastFirst), {S::kPoint, S::kPoint, S::kImage},
                                    "ao GTAO denoise last") &&
                  our_output_.compute(work, code(kGtaoOutputFirst), {S::kPoint, S::kPoint, S::kPoint, S::kImage},
                                      "ao GTAO output") &&
                  our_last_output_.compute(work, code(kGtaoDenoiseOutput),
                                           {S::kPoint, S::kPoint, S::kPoint, S::kImage}, "ao GTAO denoise and output")
            : make_theirs());
  if (!ok) {
    if (error) *error = "ao: the ambient occlusion's programs could not be made";
    destroy();
    return false;
  }
  return true;
}

bool Gtao::make_theirs() {
  if (have_theirs_) return true;
  using S = Slot;
  Work& work = *work_;
  have_theirs_ =
      prepare_.compute(work, code(kGtaoPrepare), {S::kPoint, S::kImage}, "ao GTAO prepare") &&
      prefilter_.compute(work, code(kGtaoPrefilter), {S::kPoint, S::kImage, S::kImage, S::kImage, S::kImage, S::kImage},
                         "ao GTAO prefilter") &&
      normals_.compute(work, code(kGtaoNormals), {S::kPoint, S::kImage}, "ao GTAO normals") &&
      main_low_.compute(work, code(kGtaoMainLow), {S::kPoint, S::kPoint, S::kImage, S::kImage}, "ao GTAO main low") &&
      main_medium_.compute(work, code(kGtaoMainMedium), {S::kPoint, S::kPoint, S::kImage, S::kImage},
                           "ao GTAO main medium") &&
      main_high_.compute(work, code(kGtaoMainHigh), {S::kPoint, S::kPoint, S::kImage, S::kImage}, "ao GTAO main high") &&
      denoise_.compute(work, code(kGtaoDenoise), {S::kPoint, S::kPoint, S::kImage}, "ao GTAO denoise") &&
      denoise_last_.compute(work, code(kGtaoDenoiseLast), {S::kPoint, S::kPoint, S::kImage}, "ao GTAO denoise last") &&
      output_pass_.compute(work, code(kGtaoOutput), {S::kPoint, S::kPoint, S::kPoint, S::kImage}, "ao GTAO output") &&
      temporal_.compute(work, code(kGtaoTemporal), {S::kPoint, S::kPoint, S::kPoint, S::kPoint, S::kImage, S::kImage},
                        "ao GTAO temporal");
  return have_theirs_;
}

void Gtao::destroy() {
  for (Program* p : {&prepare_, &prefilter_, &normals_, &smooth_h_, &smooth_v_, &main_low_, &main_medium_,
                     &main_high_, &denoise_, &denoise_last_, &output_pass_, &temporal_, &apply_, &show_, &our_prefilter_,
                     &our_normals_, &our_main_[0], &our_main_[1], &our_main_[2], &our_denoise_, &our_last_,
                     &our_output_, &our_last_output_, &our_smooth_h_, &our_smooth_v_}) {
    p->destroy();
  }
  if (work_) {
    for (Texture* t : {&raw_, &depth_mips_, &normal_map_, &term_a_, &term_b_, &edges_, &output_, &spatial_,
                       &temporal_depth_, &history_ao_, &history_depth_, &no_keep_out_, &normal_b_, &term_c_}) {
      work_->retire(*t);
    }
  }
  padded_w_ = padded_h_ = out_w_ = out_h_ = 0;
  have_ours_ = have_theirs_ = images_ours_ = false;
  history_frame_ = UINT64_MAX;
  work_ = nullptr;
}

bool Gtao::ensure_images(VkCommandBuffer cmd, uint32_t pw, uint32_t ph, uint32_t ow, uint32_t oh, bool half,
                         bool temporal, bool filter, bool ours) {
  Work& w = *work_;
  const bool same = bool(output_) && pw == padded_w_ && ph == padded_h_ && ow == out_w_ && oh == out_h_ &&
                    ours == images_ours_ && (!ours || bool(term_c_) == half);
  if (!same) {
    for (Texture* t : {&raw_, &depth_mips_, &normal_map_, &term_a_, &term_b_, &edges_, &output_, &spatial_,
                       &temporal_depth_, &history_ao_, &history_depth_, &normal_b_, &term_c_}) {
      w.retire(*t);
    }
    padded_w_ = padded_h_ = out_w_ = out_h_ = 0;
    history_frame_ = UINT64_MAX;
    // Ours: 8 bits for the numbers up to 255, 16 for those of the last blur (up to 382) and for the finished occlusion,
    // which holds each of 255 levels exactly.
    const VkFormat byte = ours ? VK_FORMAT_R8_UINT : VK_FORMAT_R32_UINT;
    const bool ok =
        (ours || w.make(cmd, raw_, VK_FORMAT_R32_SFLOAT, pw, ph, 1, "ao GTAO stored depth")) &&
        w.make(cmd, depth_mips_, VK_FORMAT_R32_SFLOAT, pw, ph, kDepthMipLevels, "ao GTAO view depth") &&
        w.make(cmd, normal_map_, VK_FORMAT_R32_UINT, pw, ph, 1, "ao GTAO normals") &&
        (!ours || w.make(cmd, normal_b_, VK_FORMAT_R32_UINT, pw, ph, 1, "ao GTAO normals b")) &&
        w.make(cmd, term_a_, byte, pw, ph, 1, "ao GTAO term a") &&
        w.make(cmd, term_b_, byte, pw, ph, 1, "ao GTAO term b") &&
        (!ours || !half || w.make(cmd, term_c_, VK_FORMAT_R16_UINT, pw, ph, 1, "ao GTAO term c")) &&
        w.make(cmd, edges_, ours ? VK_FORMAT_R8_UNORM : VK_FORMAT_R32_SFLOAT, pw, ph, 1, "ao GTAO edges") &&
        w.make(cmd, output_, ours ? VK_FORMAT_R16_UNORM : VK_FORMAT_R32_SFLOAT, ow, oh, 1, "ao GTAO occlusion");
    if (!ok) {
      w.retire(output_);
      return false;
    }
    padded_w_ = pw;
    padded_h_ = ph;
    out_w_ = ow;
    out_h_ = oh;
    images_ours_ = ours;
  }
  if (!no_keep_out_) {
    if (!w.make(cmd, no_keep_out_, VK_FORMAT_R8_UNORM, 1, 1, 1, "ao GTAO no keep out", false)) return false;
    const VkClearColorValue zero{};
    const VkImageSubresourceRange whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    w.device().fn.vkCmdClearColorImage(cmd, no_keep_out_.image.handle, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &whole);
    w.after_transfer(cmd);
  }
  if (filter && !spatial_) {
    history_frame_ = UINT64_MAX;
    const bool ok = w.make(cmd, spatial_, VK_FORMAT_R32_SFLOAT, ow, oh, 1, "ao GTAO spatial result") &&
                    w.make(cmd, temporal_depth_, VK_FORMAT_R32_SFLOAT, ow, oh, 1, "ao GTAO temporal depth") &&
                    w.make(cmd, history_ao_, VK_FORMAT_R32_SFLOAT, ow, oh, 1, "ao GTAO history") &&
                    w.make(cmd, history_depth_, VK_FORMAT_R32_SFLOAT, ow, oh, 1, "ao GTAO history depth");
    if (!ok) {
      w.retire(spatial_);
      return false;
    }
  } else if (!temporal && spatial_) {
    // A switch to a temporal upscaler or native_ao_temporal off: the local images go; a switch back starts afresh.
    for (Texture* t : {&spatial_, &temporal_depth_, &history_ao_, &history_depth_}) w.retire(*t);
    history_frame_ = UINT64_MAX;
  }
  return true;
}

// ---------------------------------------------------------------------------------------------------------------
// The passes.

Gtao::Constants Gtao::constants_for(const Inputs& in, bool& half, bool& temporal, bool& history, uint32_t& pw,
                                    uint32_t& ph) {
  const GtaoSettings& s = settings_;
  const Projection& p = in.projection;
  const float zs = in.z_max - in.z_min, zo = in.z_min;
  // Half resolution from a render scale of 1.49 up (D150); with a temporal upscaler from 1.3 (D840), and where full would
  // work over 1.25 times, a side, what the display's own size works (D843).
  const float half_from = s.temporal_upscaler ? 1.3f : 1.49f;
  const float display = std::max(in.display_scale.x > 0.0f ? in.display_scale.x : in.scale.x,
                                 in.display_scale.y > 0.0f ? in.display_scale.y : in.scale.y);
  const float native_work = display >= 1.49f ? display * 0.5f : display;
  const float render = std::max(in.scale.x, in.scale.y);
  half = s.quality == GtaoSettings::Quality::kHalf ||
         (s.quality == GtaoSettings::Quality::kAuto &&
          (render >= half_from || (s.temporal_upscaler && render > 1.25f * native_work)));
  const uint32_t step = half ? 2 : 1;
  const uint32_t work_w = (in.width + step - 1) / step, work_h = (in.height + step - 1) / step;
  pw = round_up16(work_w);
  ph = round_up16(work_h);
  temporal = s.temporal && !s.temporal_upscaler;

  // Working pixel i is host pixel origin + step * i; XeGTAO's uv is (i + 0.5) / padded size. Clip x is -1 at the
  // picture's left and +1 at its right, clip y +1 at its top; view x / view z = (clip x - cx) / px, view y alike.
  // Stored depth = zs * (a + b / view z) + zo.
  Constants k{};
  XeGtaoConstants& g = k.g;
  const float fw = float(in.width), fh = float(in.height), fstep = float(step);
  const float mul_x = 2.0f * fstep * float(pw) / (fw * p.px);
  const float add_x = ((1.0f - fstep) / fw - 1.0f - p.cx) / p.px;
  const float mul_y = -2.0f * fstep * float(ph) / (fh * p.py);
  const float add_y = (1.0f - (1.0f - fstep) / fh - p.cy) / p.py;
  g.viewport_size[0] = int32_t(pw);
  g.viewport_size[1] = int32_t(ph);
  g.viewport_pixel_size[0] = 1.0f / float(pw);
  g.viewport_pixel_size[1] = 1.0f / float(ph);
  g.depth_unpack[0] = -p.b * zs;
  g.depth_unpack[1] = zs * p.a + zo;
  g.camera_tan_half_fov[0] = 1.0f / p.px;
  g.camera_tan_half_fov[1] = 1.0f / p.py;
  g.ndc_to_view_mul[0] = mul_x;
  g.ndc_to_view_mul[1] = mul_y;
  g.ndc_to_view_add[0] = add_x;
  g.ndc_to_view_add[1] = add_y;
  g.ndc_to_view_mul_x_pixel_size[0] = mul_x / float(pw);
  g.ndc_to_view_mul_x_pixel_size[1] = mul_y / float(ph);
  const float near_plane = p.near_plane();
  const float radius = s.radius > 0.0f ? s.radius
                                       : radius_in_near_planes(s.strength) * near_plane * std::max(s.radius_scale, 0.01f);
  g.effect_radius = radius;
  g.effect_falloff_range = s.falloff > 0.0f ? std::min(s.falloff, 1.0f) : kDefaultFalloffRange;
  g.radius_multiplier = kDefaultRadiusMultiplier;
  g.padding0 = 0.0f;
  g.final_value_power = s.power > 0.0f ? s.power : final_power(s.strength);
  g.denoise_blur_beta = kDenoiseBlurBeta;
  g.sample_distribution_power = kDefaultSampleDistributionPower;
  g.thin_occluder_compensation = kDefaultThinOccluderCompensation;
  g.depth_mip_sampling_offset = kDefaultDepthMipSamplingOffset;
  // The noise rotates only where a temporal filter smooths it: an upscaler's history, or a matching camera.
  const bool reprojection_valid = in.reprojection && in.votes >= 3 && in.votes * 2 >= in.offers;
  g.noise_index = (s.temporal_upscaler || (temporal && reprojection_valid)) && in.frame != UINT64_MAX
                      ? int32_t(in.frame % 64)
                      : 0;
  k.source[0] = in.x;
  k.source[1] = in.y;
  k.source[2] = int32_t(in.width);
  k.source[3] = int32_t(in.height);
  k.working[0] = work_w;
  k.working[1] = work_h;
  k.working[2] = pw;
  k.working[3] = ph;
  k.params[0] = fstep;
  // Stored depth at the far plane or beyond (within 1e-6 of the range) is sky; reversed depth tests the other way.
  const float sky_sign = zs > 0.0f ? 1.0f : -1.0f;
  k.params[1] = sky_sign;
  k.params[2] = sky_sign * (zo + zs * (1.0f - 1e-6f));
  k.params[3] = float(s.mode);
  k.fade[0] = s.fade > 0.0f ? s.fade * near_plane : 0.0f;
  k.fade[1] = 0.0f;  // NativeXRenderer's BF_AO_DISCARD_AB test is not here: the apply leaves untouched pixels alone
  k.fade[2] = in.keep_out.view ? 1.0f : 0.0f;  // D432
  k.depth_range[0] = zs;
  k.depth_range[1] = zo;
  const Smoothing smoothing = smoothing_for(s.normal_smoothing);
  if (smoothing.max_pixels_1080 > 0.0f) {
    const float rad = 3.14159265f / 180.0f;
    k.smooth[0] = std::max(smoothing.max_pixels_1080 * fh / 1080.0f / fstep, 1.0f);
    k.smooth[1] = smoothing.radius_fraction * radius;
    k.smooth[2] = std::cos(smoothing.full_angle_degrees * rad);
    k.smooth[3] = std::cos(smoothing.max_angle_degrees * rad);
    k.smooth2[0] = std::sin(std::min(smoothing.full_angle_degrees, kPlaneFullDegrees) * rad);
    k.smooth2[1] = std::sin(std::min(smoothing.max_angle_degrees, kPlaneMaxDegrees) * rad);
  }
  // A contiguous frame with the same settings and picture reuses the history.
  HistoryKey key;
  key.mode = s.mode;
  key.strength = s.strength;
  key.samples = s.samples;
  key.normal_smoothing = s.normal_smoothing;
  key.step = step;
  key.radius = s.radius;
  key.radius_scale = s.radius_scale;
  key.falloff = s.falloff;
  key.power = s.power;
  key.fade = s.fade;
  key.x = in.x;
  key.y = in.y;
  key.width = in.width;
  key.height = in.height;
  key.z_min = in.z_min;
  key.z_max = in.z_max;
  key_ = key;
  history = temporal && reprojection_valid && history_frame_ != UINT64_MAX && in.frame != UINT64_MAX &&
            in.frame == history_frame_ + 1 && key == history_key_;
  if (history) {
    k.temporal[0] = kHistoryWeight;
    for (int i = 0; i < 16; ++i) k.reprojection[i] = float((*in.reprojection)[i]);
    // Last frame's stored depth to its view depth (the same depth range: the key matched).
    k.temporal[1] = -history_projection_.b * zs;
    k.temporal[2] = zs * history_projection_.a + zo;
  }
  return k;
}

bool Gtao::apply(VkCommandBuffer cmd, const Inputs& in) {
  const GtaoSettings& s = settings_;
  if (!work_ || !cmd || s.mode <= 0) return false;
  if (!in.depth || !in.color || !in.targets || !in.depth->sampled) return false;
  if (in.width < 2 || in.height < 2 || in.x < 0 || in.y < 0 || uint64_t(in.x) + in.width > in.depth->width ||
      uint64_t(in.y) + in.height > in.depth->height || uint64_t(in.x) + in.width > in.color->width ||
      uint64_t(in.y) + in.height > in.color->height) {
    return false;
  }
  const Projection& p = in.projection;
  if (!p.valid()) return false;
  const float zs = in.z_max - in.z_min;
  if (zs == 0.0f || !std::isfinite(zs)) return false;

  bool half = false, temporal = false, history = false;
  uint32_t pw = 0, ph = 0;
  const Constants k = constants_for(in, half, temporal, history, pw, ph);
  // The local filter, and what it keeps for the next frame, only with a camera vote (constants_for's rule): without one
  // its pass gives its input back.
  const bool filter =
      temporal && (in.always_filter || (in.reprojection && in.votes >= 3 && in.votes * 2 >= in.offers));
  // The filter over the last frames is NativeXRenderer's alone. A frame that offers it, voted for or not, takes the
  // programs and the pictures it goes with.
  const bool ours = have_ours_ && !in.reprojection && !in.always_filter;
  if (!ours && !make_theirs()) return false;
  if (!ensure_images(cmd, pw, ph, in.width, in.height, half, temporal, filter, ours)) return false;
  // ensure_images may have dropped the history (new images): then this frame has none.
  Constants used = k;
  if (history && history_frame_ == UINT64_MAX) {
    history = false;
    used.temporal[0] = used.temporal[1] = used.temporal[2] = 0.0f;
    std::memset(used.reprojection, 0, sizeof(used.reprojection));
  }
  if (history) ++history_frames_;
  last_.constants = used;
  last_.half = half;
  last_.temporal = temporal;
  last_.history = history;
  last_.filtered = filter;
  last_.padded_w = pw;
  last_.padded_h = ph;

  Work& w = *work_;
  const auto& fn = w.device().fn;
  draw::Targets& targets = *in.targets;
  if (!w.write_constants({{&used, uint32_t(sizeof(used))}})) return false;
  // The depth is read as a texture: its record's barrier is for the vertex and pixel shaders, so one more makes it
  // ready for compute, and the record keeps compute among its stages for whoever writes it next.
  targets.use(cmd, *in.depth, draw::TargetUse::kSampled);
  {
    VkMemoryBarrier chain{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    chain.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &chain, 0, nullptr, 0, nullptr);
    in.depth->stages |= VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  }
  const View depth{in.depth->sampled, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  const View spatial = filter ? spatial_.level(0) : output_.level(0);

  bool ok = false;
  {
    const TimedPart part(w.parts(), cmd, GpuPart::kOcclusionDepth);
    ok = ours ? w.dispatch(cmd, our_prefilter_, 0,
                           {depth, depth_mips_.level(0), depth_mips_.level(1), depth_mips_.level(2),
                            depth_mips_.level(3), depth_mips_.level(4)},
                           pw / 16, ph / 16, After::kNothing) &&
                    w.dispatch(cmd, our_normals_, 0, {depth, normal_map_.level(0)}, pw / 8, ph / 8)
              : w.dispatch(cmd, prepare_, 0, {depth, raw_.level(0)}, pw / 8, ph / 8) &&
         w.dispatch(cmd, prefilter_, 0,
                    {raw_.general(), depth_mips_.level(0), depth_mips_.level(1), depth_mips_.level(2),
                     depth_mips_.level(3), depth_mips_.level(4)},
                    pw / 16, ph / 16, After::kNothing) &&  // the normals read the stored depth, not its mips
         w.dispatch(cmd, normals_, 0, {raw_.general(), normal_map_.level(0)}, pw / 8, ph / 8);
  }
  if (ok && smoothing_for(s.normal_smoothing).max_pixels_1080 > 0.0f) {
    // In place through another picture: theirs is term b, free until the first denoise writes it.
    const Texture& between = ours ? normal_b_ : term_b_;
    // 64 pixels of a row or a column share their reads, as far as those shaders reach: up to 32 pixels, all but the
    // largest pictures.
    if (ours && used.smooth[0] <= 32.0f) {
      ok = w.dispatch(cmd, our_smooth_h_, 0, {normal_map_.general(), depth_mips_.first(), between.level(0)},
                      (pw + 63) / 64, ph) &&
           w.dispatch(cmd, our_smooth_v_, 0, {between.general(), depth_mips_.first(), normal_map_.level(0)}, pw,
                      (ph + 63) / 64);
    } else {
      ok = w.dispatch(cmd, smooth_h_, 0, {normal_map_.general(), depth_mips_.first(), between.level(0)}, pw / 8,
                      ph / 8) &&
           w.dispatch(cmd, smooth_v_, 0, {between.general(), depth_mips_.first(), normal_map_.level(0)}, pw / 8, ph / 8);
    }
  }
  if (ok && ours) {
    const TimedPart part(w.parts(), cmd, GpuPart::kOcclusionMain);
    ok = w.dispatch(cmd, our_main_[std::clamp(s.samples, 1, 3) - 1], 0,
                    {depth_mips_.general(), normal_map_.general(), term_a_.level(0), edges_.level(0)}, pw / 8,
                    ph / 8) &&
         w.dispatch(cmd, our_denoise_, 0, {term_a_.general(), edges_.general(), term_b_.level(0)}, pw / 16, ph / 8);
    if (ok && !half) {
      ok = w.dispatch(cmd, our_last_output_, 0, {depth, term_b_.general(), edges_.general(), output_.level(0)}, pw / 16,
                      ph / 8);
    } else if (ok) {
      ok = w.dispatch(cmd, our_last_, 0, {term_b_.general(), edges_.general(), term_c_.level(0)}, pw / 16, ph / 8) &&
           w.dispatch(cmd, our_output_, 0, {term_c_.general(), depth, depth_mips_.first(), output_.level(0)},
                      (in.width + 7) / 8, (in.height + 7) / 8);
    }
  }
  Program& main_pass = s.samples <= 1 ? main_low_ : s.samples == 2 ? main_medium_ : main_high_;
  if (ok && !ours) {
    const TimedPart part(w.parts(), cmd, GpuPart::kOcclusionMain);
    ok = w.dispatch(cmd, main_pass, 0,
                    {depth_mips_.general(), normal_map_.general(), term_a_.level(0), edges_.level(0)}, pw / 8,
                    ph / 8) &&
         w.dispatch(cmd, denoise_, 0, {term_a_.general(), edges_.general(), term_b_.level(0)}, pw / 16, ph / 8) &&
         w.dispatch(cmd, denoise_last_, 0, {term_b_.general(), edges_.general(), term_a_.level(0)}, pw / 16, ph / 8) &&
         w.dispatch(cmd, output_pass_, 0, {term_a_.general(), depth, depth_mips_.first(), spatial},
                    (in.width + 7) / 8, (in.height + 7) / 8);
  }
  const TimedPart rest(w.parts(), cmd, GpuPart::kOcclusionRest);
  if (ok && filter) {
    ok = w.dispatch(cmd, temporal_, 0,
                    {spatial_.general(), depth, history_ao_.general(), history_depth_.general(), output_.level(0),
                     temporal_depth_.level(0)},
                    (in.width + 7) / 8, (in.height + 7) / 8);
    if (ok) {
      // This frame's result and depth are the next frame's history. The images change places; NativeXRenderer copies.
      std::swap(output_, history_ao_);
      std::swap(temporal_depth_, history_depth_);
      keep_history(in.frame, p);
    }
  }
  if (!ok || !filter) history_frame_ = UINT64_MAX;
  if (!ok) return false;

  // Into the scene's colour: one triangle over the picture.
  draw::Target* colors[4] = {in.color, nullptr, nullptr, nullptr};
  const bool twin = in.twin && in.color->msaa;
  const uint32_t samples = twin ? in.color->msaa_samples : 1;
  if (twin) {
    targets.use(cmd, *in.color, in.color->msaa, draw::TargetUse::kAttachment);
  } else {
    targets.use(cmd, *in.color, draw::TargetUse::kAttachment);
  }
  const draw::Targets::Pass pass = targets.pass(colors, nullptr, samples);
  if (!pass.pass) return false;
  VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  begin.renderPass = pass.pass;
  begin.framebuffer = pass.framebuffer;
  begin.renderArea = {{0, 0}, {pass.width, pass.height}};
  fn.vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
  const bool drawn = w.draw(cmd, s.mode >= 2 ? show_ : apply_, pass.pass, 0,
                            {(filter ? history_ao_ : output_).general(),
                             in.keep_out.view ? in.keep_out : no_keep_out_.general()}, in.x, in.y,
                            in.width, in.height, samples);
  fn.vkCmdEndRenderPass(cmd);
  if (!drawn) return false;
  if (twin) in.color->single_stale = true;  // the image takes the twin's picture when it is next read
  ++computed_;
  return true;
}

}  // namespace bf::render::features::ao
