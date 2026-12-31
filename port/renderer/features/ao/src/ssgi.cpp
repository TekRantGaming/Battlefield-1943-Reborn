// See ssgi.h (task T-0212). The rules are ssgi.cpp's of NativeXRenderer (Reborn 0.4.8.12), written again.
#include "ssgi.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <tuple>
#include <utility>

namespace bf::render::features::ao {

namespace {

#include "ssgi_spirv.inc"
#include "first_spirv.inc"

static_assert(sizeof(Ssgi::Constants) == 336, "the SsgiConstants block");

// XeGTAO.h's defaults (as ssgi.cpp).
constexpr float kDefaultRadiusMultiplier = 1.457f;
constexpr float kDefaultFalloffRange = 0.615f;
constexpr float kDefaultSampleDistributionPower = 2.0f;
constexpr float kDefaultDepthMipSamplingOffset = 3.30f;
constexpr uint32_t kDepthMipLevels = 5;

uint32_t round_up16(uint32_t v) { return (std::max(v, 1u) + 15) / 16 * 16; }

template <size_t N>
Code code(const uint32_t (&words)[N]) {
  return {words, sizeof(words)};
}

}  // namespace

SsgiSettings::Resolution SsgiSettings::resolution_of(const std::string& value) {
  return value == "full" ? Resolution::kFull : value == "half" ? Resolution::kHalf : Resolution::kAuto;
}

void SsgiSettings::parse(const std::string& text) {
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
    while (!name.empty() && name[0] == '-') name.erase(0, 1);
    const double v = std::atof(value.c_str());
    const bool truth = value == "true" || value == "1";
    if (name == "native_gi_mode") mode = std::clamp(int(v), 0, 2);
    else if (name == "native_gi_quality") quality = std::clamp(int(v), 1, 3);
    else if (name == "native_gi_distance") distance = std::clamp(int(v), 1, 4);
    else if (name == "native_gi_intensity") intensity = float(std::clamp(v, 0.0, 8.0));
    else if (name == "native_gi_resolution") resolution = resolution_of(value);
    else if (name == "native_gi_temporal") temporal = truth;
    else if (name == "native_gi_radius") radius = float(std::max(v, 0.0));
    else if (name == "native_gi_thickness") thickness = float(std::max(v, 0.0));
    else if (name == "native_gi_albedo") albedo = float(std::clamp(v, 0.05, 1.0));
    else if (name == "native_gi_occlusion") occlusion = float(std::clamp(v, 0.0, 1.0));
    else if (name == "native_gi_debug") debug = std::clamp(int(v), 0, 3);
    else if (name == "native_gi_ambient") ambient = float(std::clamp(v, 0.01, 1.0));
    else if (name == "native_gi_gamma") gamma = float(std::clamp(v, 1.0, 3.0));
    else if (name == "native_gi_sunlit") sunlit = float(std::clamp(v, 0.0, 2.0));
  }
}

SsgiLevel Ssgi::level_for(int quality) {
  switch (std::clamp(quality, 1, 3)) {
    case 1: return {1, 5, 2, true, 3.0f};
    case 2: return {2, 6, 2, true, 5.0f};
    default: return {4, 10, 3, false, 8.0f};
  }
}

float Ssgi::distance_metres(int distance) {
  switch (distance) {
    case 1: return 16.0f;
    case 2: return 32.0f;
    case 3: return 64.0f;
    default: return 0.0f;
  }
}

bool Ssgi::HistoryKey::operator==(const HistoryKey& o) const {
  return std::tie(quality, distance, step, radius, thickness, gamma, sunlit, x, y, width, height, z_min, z_max) ==
         std::tie(o.quality, o.distance, o.step, o.radius, o.thickness, o.gamma, o.sunlit, o.x, o.y, o.width,
                  o.height, o.z_min, o.z_max);
}

bool Ssgi::create(Work& work, std::string* error) {
  destroy();
  work_ = &work;
  using S = Slot;
  const char* const reads = std::getenv("BF_FEATURES_AO_READS");
  const bool ours = !(reads && *reads == '0');
  shared_blur_ = ours;
  auto radiance = [&](uint32_t i, const Code& form, const char* name) {
    return radiance_pass_[i].compute(
        work, ours ? form : code(kSsgiRadiance),
        {S::kPoint, S::kPoint, S::kImage, S::kImage, S::kImage, S::kImage, S::kImage}, name);
  };
  // g_srcViewDepth, g_srcNormalmap point; g_srcRadiance linear; g_srcRawDepth point (ssgi.cpp Initialize).
  auto gather = [&](uint32_t i, const Code& form, const char* name) {
    return gather_[i].compute(work, ours ? form : code(kSsgiGather),
                              {S::kPoint, S::kPoint, S::kLinear, S::kPoint, S::kImage}, name);
  };
  auto denoise = [&](uint32_t i, const Code& form, const char* name) {
    return denoise_[i].compute(work, ours ? form : code(kSsgiDenoise),
                               {S::kPoint, S::kPoint, S::kPoint, S::kPoint, S::kImage}, name);
  };
  const bool ok =
      prepare_.compute(work, code(kSsgiPrepare), {S::kPoint, S::kImage}, "ao GI prepare") &&
      prefilter_.compute(work, code(kSsgiPrefilter), {S::kPoint, S::kImage, S::kImage, S::kImage, S::kImage, S::kImage},
                         "ao GI prefilter") &&
      normals_.compute(work, code(kSsgiNormals), {S::kPoint, S::kImage}, "ao GI normals") &&
      radiance(0, code(kSsgiRadianceStep1), "ao GI radiance, step 1") &&
      radiance(1, code(kSsgiRadianceStep2), "ao GI radiance, step 2") &&
      gather(0, code(kSsgiGatherLow), "ao GI gather, level 1") &&
      gather(1, code(kSsgiGatherMedium), "ao GI gather, level 2") &&
      gather(2, code(kSsgiGatherHigh), "ao GI gather, level 3") &&
      temporal_.compute(work, code(kSsgiTemporal), {S::kPoint, S::kPoint, S::kPoint, S::kPoint, S::kImage},
                        "ao GI temporal") &&
      denoise(0, code(kSsgiDenoise3), "ao GI denoise, 3 x 3") &&
      denoise(1, code(kSsgiDenoise), "ao GI denoise, 5 x 5") &&
      denoise_shared_.compute(work, code(kSsgiDenoise5), {S::kPoint, S::kPoint, S::kPoint, S::kPoint, S::kImage},
                              "ao GI denoise, 5 x 5, shared") &&
      composite_.graphics(work, code(kSsgiCompositeVs), code(kSsgiCompositePs),
                          {S::kInput, S::kPoint, S::kPoint, S::kPoint}, Blend::kNone, "ao GI composite") &&
      beside_.graphics(work, code(kSsgiCompositeVs), code(kSsgiCompositeBeside),
                       {S::kPoint, S::kPoint, S::kPoint, S::kPoint}, Blend::kAll, "ao GI composite, beside");
  if (!ok) {
    if (error) *error = "ao: the global illumination's programs could not be made";
    destroy();
    return false;
  }
  return true;
}

void Ssgi::destroy() {
  for (Program* p : {&prepare_, &prefilter_, &normals_, &radiance_pass_[0], &radiance_pass_[1], &gather_[0],
                     &gather_[1], &gather_[2], &temporal_, &denoise_[0], &denoise_[1], &denoise_shared_, &beside_, &composite_}) {
    p->destroy();
  }
  if (work_) {
    for (Texture* t : {&raw_, &depth_mips_, &normal_map_, &radiance_, &gi_a_, &gi_b_, &history_, &history_depth_}) {
      work_->retire(*t);
    }
  }
  padded_w_ = padded_h_ = 0;
  history_frame_ = UINT64_MAX;
  work_ = nullptr;
}

bool Ssgi::ensure_images(VkCommandBuffer cmd, uint32_t pw, uint32_t ph, bool filter) {
  Work& w = *work_;
  if (raw_ && pw == padded_w_ && ph == padded_h_) {
    if (!filter || history_) return true;
    history_frame_ = UINT64_MAX;
    const bool made = w.make(cmd, history_, VK_FORMAT_R16G16B16A16_SFLOAT, pw, ph, 1, "ao GI history") &&
                      w.make(cmd, history_depth_, VK_FORMAT_R32_SFLOAT, pw, ph, kDepthMipLevels,
                             "ao GI history depth");
    if (!made) w.retire(history_);
    return made;
  }
  for (Texture* t : {&raw_, &depth_mips_, &normal_map_, &radiance_, &gi_a_, &gi_b_, &history_, &history_depth_}) {
    w.retire(*t);
  }
  padded_w_ = padded_h_ = 0;
  history_frame_ = UINT64_MAX;
  const bool ok = w.make(cmd, raw_, VK_FORMAT_R32_SFLOAT, pw, ph, 1, "ao GI stored depth") &&
                  w.make(cmd, depth_mips_, VK_FORMAT_R32_SFLOAT, pw, ph, kDepthMipLevels, "ao GI view depth") &&
                  w.make(cmd, normal_map_, VK_FORMAT_R32_UINT, pw, ph, 1, "ao GI normals") &&
                  w.make(cmd, radiance_, VK_FORMAT_R16G16B16A16_SFLOAT, pw, ph, kRadianceMips, "ao GI radiance") &&
                  w.make(cmd, gi_a_, VK_FORMAT_R16G16B16A16_SFLOAT, pw, ph, 1, "ao GI term a") &&
                  w.make(cmd, gi_b_, VK_FORMAT_R16G16B16A16_SFLOAT, pw, ph, 1, "ao GI term b");
  if (!ok) {
    w.retire(raw_);
    return false;
  }
  padded_w_ = pw;
  padded_h_ = ph;
  return !filter || ensure_images(cmd, pw, ph, true);  // the history's two
}

Ssgi::Constants Ssgi::constants_for(const Inputs& in, bool& half, bool& local, bool& history, uint32_t& pw,
                                    uint32_t& ph) {
  const SsgiSettings& s = settings_;
  const Projection& p = in.projection;
  const float zs = in.z_max - in.z_min, zo = in.z_min;
  // Low and Medium half, High full up to a render scale of 1.5 (KK's auto), 1.3 with a temporal upscaler (D841).
  const SsgiLevel level = level_for(s.quality);
  half = level.half;
  if (s.resolution == SsgiSettings::Resolution::kHalf) {
    half = true;
  } else if (s.resolution == SsgiSettings::Resolution::kFull) {
    half = false;
  } else if (!level.half) {
    const float half_from = s.temporal_upscaler ? 1.3f : 1.5f;
    half = in.scale.x > half_from || in.scale.y > half_from;
    // Ours: what the light works in goes by the window that the view is enlarged to, from 1400 lines up. By the view
    // alone a smaller one was the dearer one: 1080 lines worked in all of their pixels and 1271 in a quarter of them,
    // Balanced at 2560 x 1440 in all and Quality in a quarter (0.91 against 0.39 ms, RTX 4070 Ti).
    half |= std::min(in.display_scale.x, in.display_scale.y) > 1.94f;
  }
  const uint32_t step = half ? 2 : 1;
  const uint32_t work_w = (in.width + step - 1) / step, work_h = (in.height + step - 1) / step;
  pw = round_up16(work_w);
  ph = round_up16(work_h);

  const float radius = s.radius > 0.0f ? s.radius : level.radius;
  const float thickness = s.thickness > 0.0f ? s.thickness : std::clamp(0.2f * radius, 0.25f, 1.0f);
  const float distance = distance_metres(s.distance);
  // The depth curve's own near plane, where the stored depth reaches 1 (only the prefilter's weights use it).
  float near_plane = p.near_plane();
  {
    const float d = (1.0f - zo) / zs - p.a;
    const float curve = d != 0.0f ? p.b / d : 0.0f;
    if (curve > 0.0f && std::isfinite(curve) && curve < near_plane) near_plane = curve;
  }

  // The local history: no temporal upscaler, a matching camera (at least 2 votes and half of the offers), a
  // contiguous frame with the same settings and picture.
  local = s.temporal && !s.temporal_upscaler;
  const bool reprojection_valid = in.reprojection && in.votes >= 2 && in.votes * 2 >= in.offers;
  HistoryKey key;
  key.quality = s.quality;
  key.distance = s.distance;
  key.step = step;
  key.radius = radius;
  key.thickness = thickness;
  key.gamma = s.gamma;
  key.sunlit = s.sunlit;
  key.x = in.x;
  key.y = in.y;
  key.width = in.width;
  key.height = in.height;
  key.z_min = in.z_min;
  key.z_max = in.z_max;
  key_ = key;
  history = local && reprojection_valid && history_frame_ != UINT64_MAX && in.frame != UINT64_MAX &&
            in.frame == history_frame_ + 1 && key == history_key_;
  const int32_t noise =
      (s.temporal_upscaler || (local && reprojection_valid)) && in.frame != UINT64_MAX ? int32_t(in.frame % 64) : 0;

  Constants k{};
  const float fw = float(in.width), fh = float(in.height), fstep = float(step);
  const float mul_x = 2.0f * fstep * float(pw) / (fw * p.px);
  const float add_x = ((1.0f - fstep) / fw - 1.0f - p.cx) / p.px;
  const float mul_y = -2.0f * fstep * float(ph) / (fh * p.py);
  const float add_y = (1.0f - (1.0f - fstep) / fh - p.cy) / p.py;
  k.viewport_size[0] = int32_t(pw);
  k.viewport_size[1] = int32_t(ph);
  k.viewport_pixel_size[0] = 1.0f / float(pw);
  k.viewport_pixel_size[1] = 1.0f / float(ph);
  k.depth_unpack[0] = -p.b * zs;
  k.depth_unpack[1] = zs * p.a + zo;
  k.camera_tan_half_fov[0] = 1.0f / p.px;
  k.camera_tan_half_fov[1] = 1.0f / p.py;
  k.ndc_to_view_mul[0] = mul_x;
  k.ndc_to_view_mul[1] = mul_y;
  k.ndc_to_view_add[0] = add_x;
  k.ndc_to_view_add[1] = add_y;
  k.ndc_to_view_mul_x_pixel_size[0] = mul_x / float(pw);
  k.ndc_to_view_mul_x_pixel_size[1] = mul_y / float(ph);
  k.effect_radius = kPrefilterRadiusInNearPlanes * near_plane;
  k.effect_falloff_range = kDefaultFalloffRange;
  k.radius_multiplier = kDefaultRadiusMultiplier;
  k.final_value_power = 2.2f;
  k.denoise_blur_beta = 1.2f;
  k.sample_distribution_power = kDefaultSampleDistributionPower;
  k.thin_occluder_compensation = 0.0f;
  k.depth_mip_sampling_offset = kDefaultDepthMipSamplingOffset;
  k.noise_index = noise;
  k.source[0] = in.x;
  k.source[1] = in.y;
  k.source[2] = int32_t(in.width);
  k.source[3] = int32_t(in.height);
  k.working[0] = work_w;
  k.working[1] = work_h;
  k.working[2] = pw;
  k.working[3] = ph;
  k.params[0] = fstep;
  k.params[2] = std::max(radius, 1e-3f);
  k.params[3] = std::max(thickness, 1e-4f);
  k.gather[0] = float(std::max(level.slices, 1u));
  k.gather[1] = float(std::max(level.steps, 1u));
  k.gather[2] = std::max(8.0f, kMaxScreenRadius * float(work_h));
  k.gather[3] = kCalibration * s.intensity;
  for (int i = 0; i < 3; ++i) {
    k.ambient[i] = in.ambient ? std::clamp(in.ambient[i], 0.0f, 4.0f) : s.ambient;
    if (!std::isfinite(k.ambient[i])) k.ambient[i] = s.ambient;
  }
  k.ambient[3] = std::pow(std::clamp(s.albedo, 0.05f, 1.0f), s.gamma);
  k.mode[0] = in.ao_on ? 0.0f : std::clamp(s.occlusion, 0.0f, 1.0f);
  k.mode[1] = float(s.mode >= 2 && s.debug == 0 ? 1 : s.debug);
  k.mode[2] = float(kRadianceMips);
  k.mode[3] = 1.0f;
  k.extra[0] = 0.0f;  // NativeXRenderer's BF_AO_DISCARD_AB test is not here
  k.extra[1] = float(noise);
  k.extra[2] = history ? 1.0f : 0.0f;
  k.extra[3] = kNewWeight;
  if (history) {
    for (int i = 0; i < 16; ++i) k.reprojection[i] = float((*in.reprojection)[i]);
  }
  k.depth_range[0] = zs;
  k.depth_range[1] = zo;
  const Projection& hp = history ? history_projection_ : p;
  k.depth_range[2] = -hp.b * zs;
  k.depth_range[3] = zs * hp.a + zo;
  k.shape[0] = 1.0f;
  k.shape[1] = kDarkest;
  k.shape[2] = s.gamma;
  k.shape[3] = s.sunlit;
  k.distance[0] = distance;
  k.distance[1] = distance * 0.75f;
  const float sky_sign = zs > 0.0f ? 1.0f : -1.0f;
  k.sky[0] = sky_sign;
  k.sky[1] = sky_sign * (zo + zs * (1.0f - 1e-6f));
  return k;
}

bool Ssgi::apply(VkCommandBuffer cmd, const Inputs& in) {
  const SsgiSettings& s = settings_;
  if (!work_ || !cmd || s.mode <= 0) return false;
  if (!in.depth || !in.color || !in.targets || !in.depth->sampled || !in.color->sampled) return false;
  if (in.width < 16 || in.height < 16 || in.x < 0 || in.y < 0 || uint64_t(in.x) + in.width > in.depth->width ||
      uint64_t(in.y) + in.height > in.depth->height || uint64_t(in.x) + in.width > in.color->width ||
      uint64_t(in.y) + in.height > in.color->height) {
    return false;
  }
  if (!in.projection.valid()) return false;
  const float zs = in.z_max - in.z_min;
  if (zs == 0.0f || !std::isfinite(zs)) return false;

  bool half = false, local = false, history = false;
  uint32_t pw = 0, ph = 0;
  Constants k = constants_for(in, half, local, history, pw, ph);
  // The local filter, and what it keeps for the next frame, only with a camera vote (constants_for's rule): without one
  // its pass gives its input back (gtao.h says the same of the occlusion's).
  const bool filter =
      local && (in.always_filter || (in.reprojection && in.votes >= 2 && in.votes * 2 >= in.offers));
  if (!ensure_images(cmd, pw, ph, filter)) return false;
  if (history && history_frame_ == UINT64_MAX) {
    // New images: no history after all.
    history = false;
    k.extra[2] = 0.0f;
    std::memset(k.reprojection, 0, sizeof(k.reprojection));
    k.depth_range[2] = -in.projection.b * zs;
    k.depth_range[3] = zs * in.projection.a + in.z_min;
  }
  last_.constants = k;
  last_.half = half;
  last_.local = local;
  last_.history = history;
  last_.filtered = filter;
  last_.padded_w = pw;
  last_.padded_h = ph;
  const SsgiLevel level = level_for(s.quality);
  Program& gather = gather_[std::clamp(s.quality, 1, 3) - 1];
  Program& denoise = denoise_[level.slices > 2];  // ssgi_denoise.glsl's rule for its kernel

  Work& w = *work_;
  const auto& fn = w.device().fn;
  draw::Targets& targets = *in.targets;
  // The blur's passes take steps 1, 2, 4 (mode[3]): one constant block each, the first also for every other pass.
  Constants steps[3] = {k, k, k};
  steps[1].mode[3] = 2.0f;
  steps[2].mode[3] = 4.0f;
  if (!w.write_constants({{&steps[0], uint32_t(sizeof(Constants))},
                          {&steps[1], uint32_t(sizeof(Constants))},
                          {&steps[2], uint32_t(sizeof(Constants))}})) {
    return false;
  }
  // The colour and the depth read as textures (see Gtao::apply for the chain to compute).
  targets.use(cmd, *in.color, draw::TargetUse::kSampled);
  targets.use(cmd, *in.depth, draw::TargetUse::kSampled);
  {
    VkMemoryBarrier chain{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    chain.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &chain, 0, nullptr, 0, nullptr);
    in.depth->stages |= VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  }
  const View depth{in.depth->sampled, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  const View color{in.color->sampled, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};

  // The radiance reads the picture and the target's own depth, so it runs beside the stored depth's pass; the view
  // depth's mips and the normals each read the stored depth alone.
  bool ok = false;
  {
    const TimedPart part(w.parts(), cmd, GpuPart::kLightDepth);  // with the radiance, which NativeXRenderer has below
    ok = w.dispatch(cmd, radiance_pass_[half], 0,
                    {color, depth, radiance_.level(0), radiance_.level(1), radiance_.level(2),
                     radiance_.level(3), radiance_.level(4)},
                    pw / 16, ph / 16, After::kNothing) &&
         w.dispatch(cmd, prepare_, 0, {depth, raw_.level(0)}, pw / 8, ph / 8) &&
         w.dispatch(cmd, prefilter_, 0,
                    {raw_.general(), depth_mips_.level(0), depth_mips_.level(1), depth_mips_.level(2),
                     depth_mips_.level(3), depth_mips_.level(4)},
                    pw / 16, ph / 16, After::kNothing) &&
         w.dispatch(cmd, normals_, 0, {raw_.general(), normal_map_.level(0)}, pw / 8, ph / 8);
  }
  if (ok) {
    const TimedPart part(w.parts(), cmd, GpuPart::kLightGather);
    ok = w.dispatch(cmd, gather, 0,
                    {depth_mips_.general(), normal_map_.general(), radiance_.general(), raw_.general(),
                     gi_a_.level(0)},
                    pw / 8, ph / 8);
  }
  // Temporal accumulation: a into b with the history. b and this frame's view depth are the next frame's history: the
  // images change places (NativeXRenderer copies them), and the old history's is the blur's to write.
  const Texture* last = &gi_a_;
  const Texture* view_depth = &depth_mips_;
  if (w.parts()) w.parts()->begin(cmd, GpuPart::kLightBlur);
  if (ok && filter) {
    ok = w.dispatch(cmd, temporal_, 0,
                    {gi_a_.general(), history_.general(), history_depth_.first(), raw_.general(), gi_b_.level(0)},
                    pw / 8, ph / 8);
    if (ok) {
      std::swap(gi_b_, history_);
      std::swap(depth_mips_, history_depth_);
      last = &history_;
      view_depth = &history_depth_;
      keep_history(in.frame, in.projection);
      if (history) ++history_frames_;
    }
  }
  if (!ok || !filter) history_frame_ = UINT64_MAX;
  // The blur, with steps 1, 2, 4: from the accumulation into a, then b, then a. In a frame without a vote the
  // accumulation would be a, so it goes from a into b, then a.
  uint32_t region = 0;
  for (uint32_t i = 0; ok && i < level.denoise; ++i) {
    region = std::min(i, 2u);
    const Texture& to = last == &gi_a_ ? gi_b_ : gi_a_;
    const bool shared = shared_blur_ && level.slices > 2 && region < 2;  // ssgi_denoise_shared.glsl
    const uint32_t group = shared ? 16 : 8;
    ok = w.dispatch(cmd, shared ? denoise_shared_ : denoise, region,
                    {last->general(), view_depth->first(), normal_map_.general(), raw_.general(), to.level(0)},
                    pw / group, ph / group);
    last = &to;
  }
  if (w.parts()) w.parts()->end(cmd, GpuPart::kLightBlur);
  if (!ok) return false;

  // Into the scene's colour: one triangle over the picture, which reads each pixel before it writes it. The constants
  // are the last ones the blur wrote, as NativeXRenderer's buffer holds them then. Cards of AMD need nearly twice as long
  // for a pass that writes what it reads, so it draws beside the picture where the target can go on with another image.
  const TimedPart part(w.parts(), cmd, GpuPart::kLightComposite);
  draw::Targets::Pass pass;
  VkImageView before = VK_NULL_HANDLE;
  const bool whole = !in.x && !in.y && in.width == in.color->width && in.height == in.color->height;
  const bool beside = whole && targets.pass_beside(cmd, *in.color, before, pass);
  if (!beside) {
    targets.use(cmd, *in.color, draw::TargetUse::kInPlace);
    pass = targets.pass_in_place(*in.color);
    if (!pass.pass) return false;
  }
  VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  begin.renderPass = pass.pass;
  begin.framebuffer = pass.framebuffer;
  begin.renderArea = {{0, 0}, {pass.width, pass.height}};
  fn.vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
  const View scene = beside ? View{before, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}
                            : View{in.color->attachment, VK_IMAGE_LAYOUT_GENERAL};
  const bool drawn = w.draw(cmd, beside ? beside_ : composite_, pass.pass, region,
                            {scene, last->general(), view_depth->first(), depth}, in.x, in.y, in.width, in.height);
  fn.vkCmdEndRenderPass(cmd);
  if (!drawn) {
    if (beside) targets.change_places(*in.color);
    return false;
  }
  ++computed_;
  beside_frames_ += beside;
  return true;
}

}  // namespace bf::render::features::ao
