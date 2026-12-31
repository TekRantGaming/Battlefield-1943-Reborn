// Global illumination on our layer (task T-0212, row 14 of docs/renderer-parity.md): one bounce of light from the
// lit scene colour, added to the scene's colour at the AO point after the ambient occlusion (D133). Written again from
// NativeXRenderer's ssgi.h and ssgi.cpp (Reborn 0.4.8.12, 11530c90; MIT, Copyright (c) 2026 Gustavo Garcia), a port of King Kong
// Recompiled's screen space GI (MIT) on XeGTAO's depth passes (Intel, MIT). The shaders are NativeXRenderer's
// (../shaders), but for the last one's way to the scene's colour (../test/shaders.py, CHANGED). Every rule below follows
// ssgi.cpp, Apply.
//
//   1. the scene's colour read where it lies: the source light samples it, and the last step reads the pixel that it
//      draws. NativeXRenderer copies the whole picture for both (0.13 ms of the card a frame at 3200 x 1800);
//   2. XeGTAO's three depth passes on images of its own (stored depth padded to 16, view depth with four mips,
//      normals);
//   3. the source light per working pixel with four smaller mips;
//   4. the gather: 1 slice x 5 steps (Low), 2 x 6 (Medium), 4 x 10 (High) within 3, 5 or 8 world units;
//   5. the temporal pass (last frame's light only with a matching camera vote, none here);
//   6. 2 (Low, Medium) or 3 (High) edge aware blur passes, steps 1, 2, 4;
//   7. one triangle over the picture: the bounce light added in linear light, faded over the last quarter of the
//      distance limit (16, 32, 64 m or none), alpha and the sky untouched.
// Half resolution for Low and Medium; High is full resolution up to a render scale of 1.5 and half above.
//
// Not here: native_gi_gpu_time, BF_AO_DISCARD_AB and BF_AO_DISCARD_CHECK (NativeXRenderer's own tests).
#pragma once
#include <cstdint>
#include <string>

#include "../../../draw/src/targets.h"
#include "../../game/frame.h"
#include "compute.h"

namespace bf::render::features::ao {

namespace draw = bf::render::draw;

// The settings, with the defaults and clamps of NativeXRenderer's cvars (ssgi.cpp REXCVAR_DEFINE, FromCvars).
struct SsgiSettings {
  int mode = 1;      // native_gi_mode: 0 off, 1 on, 2 the bounce light only
  int quality = 2;   // native_gi_quality: 1 Low, 2 Medium, 3 High
  int distance = 2;  // native_gi_distance: 1 16 m, 2 32 m, 3 64 m, 4 no limit
  float intensity = 1.0f;  // native_gi_intensity 0 to 8
  enum class Resolution { kAuto, kFull, kHalf };
  Resolution resolution = Resolution::kAuto;  // native_gi_resolution
  bool temporal = true;  // native_gi_temporal
  bool temporal_upscaler = false;
  float radius = 0.0f;     // native_gi_radius (0: the quality's 3, 5 or 8)
  float thickness = 0.0f;  // native_gi_thickness (0: a fifth of the radius, 0.25 to 1)
  float albedo = 0.75f;    // native_gi_albedo 0.05 to 1
  float occlusion = 0.0f;  // native_gi_occlusion 0 to 1
  int debug = 0;           // native_gi_debug 0 to 3
  float ambient = 0.25f;   // native_gi_ambient 0.01 to 1
  float gamma = 2.2f;      // native_gi_gamma 1 to 3
  float sunlit = 0.65f;    // native_gi_sunlit 0 to 2

  // "name=value" pairs with the cvars' names, as GtaoSettings::parse.
  void parse(const std::string& text);
  static Resolution resolution_of(const std::string& value);  // native_gi_resolution, alike
};

struct SsgiLevel {
  uint32_t slices = 0, steps = 0, denoise = 0;
  bool half = true;
  float radius = 0.0f;
};

class Ssgi {
 public:
  bool create(Work& work, std::string* error);
  void destroy();
  // The pipelines that add the light to the colour, for the passes that apply() draws in: in place, and beside the picture
  // where that is asked for (null: nowhere).
  void prepare(VkRenderPass in_place, VkRenderPass beside) {
    composite_.pipeline_for(in_place, 1);
    if (beside) beside_.pipeline_for(beside, 1);
  }
  bool ready() const { return work_ != nullptr; }

  void configure(const SsgiSettings& settings) { settings_ = settings; }
  const SsgiSettings& settings() const { return settings_; }

  struct Inputs {
    draw::Target* depth = nullptr;
    draw::Target* color = nullptr;
    draw::Targets* targets = nullptr;
    int32_t x = 0, y = 0;
    uint32_t width = 0, height = 0;
    Projection projection;
    float z_min = 0.0f, z_max = 1.0f;
    draw::RenderScale scale;
    draw::RenderScale display_scale{0.0f, 0.0f};  // of what the view is enlarged to; 0: as `scale`
    uint64_t frame = UINT64_MAX;
    const Mat4d* reprojection = nullptr;
    uint32_t votes = 0, offers = 0;
    bool always_filter = false;  // a test: the temporal pass without a vote too, as NativeXRenderer runs it
    bool ao_on = false;  // KK's rule: with the AO on, the GI only adds light
    const float* ambient = nullptr;  // NativeXRenderer's renderer gives none: native_gi_ambient
  };
  bool apply(VkCommandBuffer cmd, const Inputs& in);
  void forget_targets() { history_frame_ = UINT64_MAX; }

  static SsgiLevel level_for(int quality);
  static float distance_metres(int distance);

  static constexpr uint32_t kRadianceMips = 5;
  static constexpr float kMaxScreenRadius = 0.45f;
  static constexpr float kCalibration = 3.0f;
  static constexpr float kNewWeight = 0.20f;
  static constexpr float kDarkest = 0.35f;
  static constexpr float kPrefilterRadiusInNearPlanes = 6.0f;

  // ssgi_shaders.h's SsgiConstants block (std140), as ssgi.cpp's Constants.
  struct Constants {
    int32_t viewport_size[2];
    float viewport_pixel_size[2];
    float depth_unpack[2];
    float camera_tan_half_fov[2];
    float ndc_to_view_mul[2];
    float ndc_to_view_add[2];
    float ndc_to_view_mul_x_pixel_size[2];
    float effect_radius;
    float effect_falloff_range;
    float radius_multiplier;
    float padding0;
    float final_value_power;
    float denoise_blur_beta;
    float sample_distribution_power;
    float thin_occluder_compensation;
    float depth_mip_sampling_offset;
    int32_t noise_index;
    int32_t source[4];
    uint32_t working[4];
    float params[4];
    float gather[4];
    float ambient[4];
    float mode[4];
    float extra[4];
    float reprojection[16];
    float depth_range[4];
    float shape[4];
    float distance[4];
    float sky[4];
  };

  struct Last {
    Constants constants{};
    bool half = false, history = false, local = false;
    bool filtered = false;  // the local temporal filter ran (a frame with a vote)
    uint32_t padded_w = 0, padded_h = 0;
  };
  const Last& last() const { return last_; }
  uint64_t applied() const { return computed_; }
  uint64_t drawn_beside() const { return beside_frames_; }  // whose last pass drew beside the picture, not in place
  uint64_t history_frames() const { return history_frames_; }

  // After a frame whose result becomes the history: the frame, the key of the last constants_for and its camera.
  void keep_history(uint64_t frame, const Projection& projection) {
    history_frame_ = frame;
    history_key_ = key_;
    history_projection_ = projection;
  }

  // The constants of an apply, as ssgi.cpp works them out (no GPU).
  Constants constants_for(const Inputs& in, bool& half, bool& local, bool& history, uint32_t& pw, uint32_t& ph);

 private:
  // `filter`: the local temporal filter runs in this frame (its history's images are made).
  bool ensure_images(VkCommandBuffer cmd, uint32_t pw, uint32_t ph, bool filter);

  Work* work_ = nullptr;
  SsgiSettings settings_;
  // The radiance by the step (1, 2), the gather by the level, the blur by its kernel (3 x 3, 5 x 5). All but the last are
  // forms of ours, their reads first (../shaders/NOTICE.md); BF_FEATURES_AO_READS=0 takes NativeXRenderer's own.
  // The last one in two forms: it draws beside the picture, or in place where that cannot be (Targets::pass_beside).
  bool shared_blur_ = false;  // take denoise_shared_ where it can
  Program prepare_, prefilter_, normals_, radiance_pass_[2], gather_[3], temporal_, denoise_[2], denoise_shared_, beside_, composite_;
  uint32_t padded_w_ = 0, padded_h_ = 0;
  Texture raw_, depth_mips_, normal_map_, radiance_, gi_a_, gi_b_, history_, history_depth_;

  struct HistoryKey {
    int quality = 0, distance = 0;
    uint32_t step = 0;
    float radius = 0, thickness = 0, gamma = 0, sunlit = 0;
    int32_t x = 0, y = 0;
    uint32_t width = 0, height = 0;
    float z_min = 0, z_max = 0;
    bool operator==(const HistoryKey& o) const;
  };
  uint64_t history_frame_ = UINT64_MAX;
  HistoryKey history_key_, key_;
  Projection history_projection_;
  uint64_t history_frames_ = 0;
  uint64_t computed_ = 0, beside_frames_ = 0;
  Last last_;
};

}  // namespace bf::render::features::ao
