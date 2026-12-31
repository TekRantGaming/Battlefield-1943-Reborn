// Ambient occlusion on our layer (task T-0212, row 13 of docs/renderer-parity.md): XeGTAO from the scene's depth,
// multiplied into the scene's colour at the AO point (D132). Written again from NativeXRenderer's gtao.h and
// gtao.cpp (Reborn 0.4.8.12, 11530c90; MIT, Copyright (c) 2026 Gustavo Garcia), itself a port of King Kong
// Recompiled's GTAO (MIT) and of Intel's XeGTAO (MIT). The shaders are NativeXRenderer's, unchanged (../shaders,
// ../test/shaders.py checks that they compile to the same words). Every rule below follows gtao.cpp, Apply.
//
// All compute, in host pixels of the scene's targets (so it follows the render scale):
//   1. the stored depth into a working image padded to a multiple of 16, every second pixel at half resolution;
//   2. XeGTAO's depth prefilter: view depth and its four smaller mips;
//   3. normals rebuilt from the depth, then smoothed (native_ao_normal_smoothing, two passes);
//   4. XeGTAO's main pass: 2 slices of 2 steps, 3 x 3 or 9 x 3 (native_ao_samples 1, 2, 3);
//   5. two of XeGTAO's denoise passes;
//   6. the occlusion over the picture (R32F, 1 = none), upsampled by depth at half resolution, the sky exactly 1;
//   7. the local temporal filter, with last frame's occlusion when the camera vote allows it. It runs only in a frame
//      with such a vote: without one it gives its input back, and NativeXRenderer ran it, and two copies of the
//      picture's size, in every frame of the game for nothing (OpaqueEffects says why there is no vote);
//   8. one triangle that multiplies it into the colour target (ao_mode 2 writes it as it is), but not where the keep out
//      mask is set (D432, keep_out.h). With host MSAA into every sample of the target's twin.
// Half resolution with native_ao_quality=auto from a render scale of 1.49 up; with a temporal upscaler from 1.3 (D840),
// and where full would work over 1.25 times, a side, what the display's own size works (D843).
//
// Not here: BF_AO_DISCARD_AB and BF_AO_DISCARD_CHECK (tests of NativeXRenderer's own).
#pragma once
#include <cstdint>
#include <string>

#include "../../../draw/src/targets.h"
#include "../../game/frame.h"
#include "compute.h"

namespace bf::render::features::ao {

namespace draw = bf::render::draw;

// The settings, with the defaults of NativeXRenderer's cvars (gtao.cpp REXCVAR_DEFINE, FromCvars' clamps).
struct GtaoSettings {
  int mode = 1;              // native_ao_mode: 0 off, 1 on, 2 the occlusion only
  int strength = 3;          // native_ao_strength 1 to 3
  int samples = 2;           // native_ao_samples: 1 Low (2 x 2), 2 Medium (3 x 3), 3 High (9 x 3)
  enum class Quality { kAuto, kFull, kHalf };
  Quality quality = Quality::kAuto;  // native_ao_quality
  int normal_smoothing = 2;  // native_ao_normal_smoothing: 0 off, 1 low, 2 high
  bool temporal = true;      // native_ao_temporal
  bool temporal_upscaler = false;  // set by the caller when a temporal upscaler runs on the view
  float radius = 0.0f;       // native_ao_radius: world units; 0 from the camera
  float radius_scale = 1.0f; // native_ao_radius_scale
  float falloff = 0.0f;      // native_ao_falloff (0: XeGTAO's 0.615)
  float power = 0.0f;        // native_ao_power (0: from the strength)
  float fade = 0.0f;         // native_ao_fade: near plane distances (0: none)
  bool keep_out = true;      // native_ao_keep_out (D432)

  // "name=value" pairs separated by spaces or commas, with the cvars' names (native_ao_mode=1 ...); unknown names
  // are left. The values are clamped as FromCvars clamps them.
  void parse(const std::string& text);
  static Quality quality_of(const std::string& value);  // native_ao_quality: full, half, or auto for anything else
};

class Gtao {
 public:
  bool create(Work& work, std::string* error);
  void destroy();
  // The pipeline that multiplies the occlusion into the colour, for a pass that apply() draws in.
  void prepare(VkRenderPass pass, uint32_t samples) { apply_.pipeline_for(pass, samples); }
  bool ready() const { return work_ != nullptr; }

  void configure(const GtaoSettings& settings) { settings_ = settings; }
  const GtaoSettings& settings() const { return settings_; }

  struct Inputs {
    draw::Target* depth = nullptr;  // the scene's depth target
    draw::Target* color = nullptr;  // the scene's colour target, multiplied in place
    draw::Targets* targets = nullptr;
    int32_t x = 0, y = 0;  // the picture in host pixels of those targets
    uint32_t width = 0, height = 0;
    Projection projection;
    float z_min = 0.0f, z_max = 1.0f;  // stored depth = z_min + (z_max - z_min) * clip z / w
    draw::RenderScale scale;
    draw::RenderScale display_scale{0.0f, 0.0f};  // D843: the display's (the scale with no upscaler); 0: as `scale`
    uint64_t frame = UINT64_MAX;
    const Mat4d* reprojection = nullptr;  // last clip = r x this clip, from the camera vote
    uint32_t votes = 0, offers = 0;
    bool always_filter = false;  // a test: the temporal pass without a vote too, as NativeXRenderer runs it
    View keep_out;      // D432: 1 where no occlusion is multiplied in, of the targets' size (KeepOut::mask); none: empty
    bool twin = false;  // host MSAA: multiplied into the colour's twin, every sample of a pixel alike
  };
  // Records the occlusion into `cmd` (outside a render pass) and multiplies it into in.color. Leaves no render pass
  // open; the targets' records (layout, stages) say where it left them. False when it did nothing.
  bool apply(VkCommandBuffer cmd, const Inputs& in);
  // A new depth target (a new render size): the history worked out from the last one is dropped.
  void forget_targets() { history_frame_ = UINT64_MAX; }

  static float radius_in_near_planes(int strength);
  static float final_power(int strength);
  struct Smoothing {
    float max_pixels_1080 = 0.0f, radius_fraction = 0.0f, full_angle_degrees = 0.0f, max_angle_degrees = 0.0f;
  };
  static constexpr float kPlaneFullDegrees = 20.0f, kPlaneMaxDegrees = 40.0f;
  static Smoothing smoothing_for(int level);

  // gtao_shaders.h's GtaoConstants block (std140), as gtao.cpp's Constants.
  struct XeGtaoConstants {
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
  };
  struct Constants {
    XeGtaoConstants g;
    int32_t source[4];
    uint32_t working[4];
    float params[4];
    float fade[4];
    float reprojection[16];
    float depth_range[4];
    float temporal[4];
    float smooth[4];
    float smooth2[4];
  };

  // What apply worked out last, for the tests and the report.
  struct Last {
    Constants constants{};
    bool half = false, temporal = false, history = false;
    bool filtered = false;  // the local temporal filter ran (a frame with a vote)
    uint32_t padded_w = 0, padded_h = 0;
  };
  const Last& last() const { return last_; }
  uint64_t applied() const { return computed_; }
  uint64_t history_frames() const { return history_frames_; }

  // After a frame whose result becomes the history: the frame, the key of the last constants_for and its camera.
  void keep_history(uint64_t frame, const Projection& projection) {
    history_frame_ = frame;
    history_key_ = key_;
    history_projection_ = projection;
  }

  // The constants of an apply, as gtao.cpp works them out (no GPU). `history` says whether last frame's occlusion is
  // used; it is worked out from the frames and the history key.
  Constants constants_for(const Inputs& in, bool& half, bool& temporal, bool& history, uint32_t& pw, uint32_t& ph);

 private:
  // `temporal`: the local filter may run (its images are kept); `filter`: it runs in this frame (they are made).
  bool ensure_images(VkCommandBuffer cmd, uint32_t pw, uint32_t ph, uint32_t ow, uint32_t oh, bool half, bool temporal,
                     bool filter, bool ours);
  // NativeXRenderer's own programs, for a card that cannot write pictures of 8 and 16 bits, for the filter over the last
  // frames and for a comparison. The game's frames take ours, so these are made when they are first asked for.
  bool make_theirs();

  Work* work_ = nullptr;
  GtaoSettings settings_;
  Program prepare_, prefilter_, normals_, smooth_h_, smooth_v_, main_low_, main_medium_, main_high_, denoise_,
      denoise_last_, output_pass_, temporal_, apply_, show_;
  // Our forms (shaders/, *_first and what test/shaders.py makes of the others): the scene's depth is read where it is,
  // numbers up to 255 lie in pictures of 8 bits, and at full size the last blur writes the output itself.
  Program our_prefilter_, our_normals_, our_main_[3], our_denoise_, our_last_, our_output_, our_last_output_,
      our_smooth_h_, our_smooth_v_;
  bool have_ours_ = false, have_theirs_ = false, images_ours_ = false;
  uint32_t padded_w_ = 0, padded_h_ = 0, out_w_ = 0, out_h_ = 0;
  Texture raw_, depth_mips_, normal_map_, term_a_, term_b_, edges_, output_;
  Texture normal_b_, term_c_;  // of our forms: the smoothing's other half, and at half size the last blur's numbers
  Texture spatial_, temporal_depth_, history_ao_, history_depth_;
  Texture no_keep_out_;  // one texel of 0, bound when there is no mask

  struct HistoryKey {
    int mode = 0, strength = 0, samples = 0, normal_smoothing = 0;
    uint32_t step = 0;
    float radius = 0, radius_scale = 0, falloff = 0, power = 0, fade = 0;
    int32_t x = 0, y = 0;
    uint32_t width = 0, height = 0;
    float z_min = 0, z_max = 0;
    bool operator==(const HistoryKey& o) const;
  };
  uint64_t history_frame_ = UINT64_MAX;
  HistoryKey history_key_, key_;
  Projection history_projection_;
  uint64_t history_frames_ = 0;
  uint64_t computed_ = 0;
  Last last_;
};

}  // namespace bf::render::features::ao
