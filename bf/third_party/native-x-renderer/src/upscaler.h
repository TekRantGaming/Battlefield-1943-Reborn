// NativeXRenderer - temporal antialiasing through NVIDIA DLSS or AMD FSR 3.1 (internal, Phase 5, D46, D47, D116).
//
// DiligentCore's SuperResolution module drives NVIDIA's NGX SDK on the Vulkan device (D46: its DLSS provider,
// the NGX loader and the DLSS runtime from DiligentGraphics/DLSS-Headers, the runtime copied next to the
// game's executable). DLAA is DLSS at the render resolution, used as an antialiasing mode (D47); the DLSS
// modes draw the main 3D view at a lower resolution, NGX's for the mode, and DLSS brings it to the render
// resolution (D49, targets.h):
//   - the jitter: each frame the game's main 3D view is drawn shifted by a sub-pixel offset (a Halton 2, 3
//     sequence of 64), through the host viewport of its draws (draw.cpp);
//   - the motion vectors: from the view's depth and its view-projection matrices this frame and the last
//     (the camera's motion), in a pixel pass; then the motion of the objects that moved on their own is drawn
//     over it (D48, motion.h);
//   - DLSS then takes the view's color (before the game's post-processing), depth, motion vectors and
//     jitter, and its result replaces the color (at the render resolution), so the post-processing works on
//     the antialiased image.
//
// AMD FidelityFX Super Resolution 3.1 (fsr.h, D116) is the other provider, for the GPUs DLSS does not run on: the same
// jitter, motion vectors and place in the frame, its native AA in place of DLAA and its quality modes (AMD's ratios) in
// place of NGX's. It also gets the view's depth as R32_FLOAT (a copy) and the camera's near and far planes and
// vertical field of view, found in the view-projection matrix.
//
// Without the provider in the build, or on a GPU without it, Initialize says so and returns false.

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>

#include "Buffer.h"
#include "DeviceContext.h"
#include "PipelineState.h"
#include "RefCntAutoPtr.hpp"
#include "RenderDevice.h"
#include "ShaderResourceBinding.h"
#include "Texture.h"
#include "camera_vote.h"
#include "gpu_span.h"

namespace Diligent {
struct ISuperResolutionFactory;
struct ISuperResolution;
}  // namespace Diligent

namespace native_x_renderer {

class Fsr;
class Xess;
class Taa;

// The camera's near and far planes and vertical field of view (FSR 3.1's heuristics), from a view-projection matrix
// (rows for a row vector: column c is m[c], m[4 + c], m[8 + c], m[12 + c]), or a world-view-projection (a world
// transform keeps them). With a perspective projection after a rigid view, the w column is the view's z axis, the z
// column a times that plus b in w (clip z = a view z + b: D3D's a = f / (f - n), b = -n f / (f - n); reversed depth
// swaps n and f), and the y column's length over the w column's is the projection's cot(fov / 2). Left as they are when
// the matrix is not one.
void CameraFromViewProjection(const std::array<float, 16>& m, float& near_plane, float& far_plane, float& fov_y);

class Upscaler {
 public:
  Upscaler();
  ~Upscaler();

  // DLAA, or DLSS from the input resolution NGX recommends for one of its quality modes (D49); with FSR 3.1, its
  // native AA and its quality modes (D116).
  // kUltraQualityPlus and kUltraQuality are Intel XeSS's own (D807).
  enum class Mode { kDlaa, kQuality, kBalanced, kPerformance, kUltraPerformance, kUltraQualityPlus, kUltraQuality };
  enum class Provider { kDlss, kFsr, kXess, kTaa };
  // The output's size over the input's for a provider's mode: AMD's for FSR (1, 1.5, 1.7, 2, 3), Intel's for XeSS
  // since its 1.3 (1, 1.3, 1.5, 1.7, 2, 2.3, 3: D807). Not DLSS's: NGX gives its own sizes.
  static float Ratio(Provider provider, Mode mode);
  // FSR's generation, set before Initialize: 4 (FSR 4.1 where the GPU runs it, else AMD's newest) or 3 (FSR 3.1).
  static inline int fsr_generation = 4;
  // The upscaler's own sharpening after the upscale, 0 (off) to 1 (native_x_renderer_upscaler_sharpness).
  static inline float sharpness = 0.0f;
  // D825: DLSS given the reactive mask as its bias-current-colour mask (FSR 3.1 always takes it as its reactive mask).
  static inline bool dlss_bias_mask = true;
  // D832: DLSS's model, NGX's render preset for every mode (native_x_renderer_dlss_preset; 0: NGX's default). A change
  // makes the DLSS feature again at the next upscale.
  static inline uint32_t dlss_preset = 0;
  static const char* ModeName(Provider provider, Mode mode);
  const char* Name() const { return ModeName(provider_, mode_); }

  // Finds the provider on the device and sets up the motion vector pass. Logs the quality modes' input sizes for
  // an output of this size. False if it is not available (logged).
  bool Initialize(Diligent::IRenderDevice* device, uint32_t output_width, uint32_t output_height, Mode mode,
                  Provider provider = Provider::kDlss);
  // A live switch (D804), with the GPU idle: the provider's own state (DLSS's feature, FSR's or XeSS's context, TAA's
  // history) and the image sized resources are let go; the vendors' libraries, NGX (DiligentCore's factory) and the
  // motion vector passes stay for the next Initialize, which makes only what the new choice needs.
  void Release();
  bool available() const { return available_; }
  Mode mode() const { return mode_; }
  Provider provider() const { return provider_; }
  // The resolution the main 3D view is drawn at: the output's for DLAA.
  uint32_t input_width() const { return input_size_[0]; }
  uint32_t input_height() const { return input_size_[1]; }
  bool upscales() const { return input_size_[0] != output_size_[0] || input_size_[1] != output_size_[1]; }

  // The jitter of this frame's main 3D view, in host pixels (-0.5 to 0.5). NextFrame moves to the next.
  float jitter_x() const { return jitter_[0]; }
  float jitter_y() const { return jitter_[1]; }
  void NextFrame();
  // D811: the next Apply starts the history again (a camera cut the renderer saw: the camera vote's winner collapsed).
  void NoteCameraCut(uint32_t votes, double average) {
    cut_next_ = true;
    cut_votes_ = votes, cut_average_ = average;
  }

  // DLSS on the main 3D view: `color` (rendered with this frame's jitter, at the input resolution) is
  // antialiased, and upscaled, into `output` (at the output resolution; `color` itself for DLAA).
  // `depth` is the view's depth target, `view_projection` its matrix (16 floats, rows, as the game gives
  // them to its shaders, without jitter), and z_min, z_max the depth its viewport writes at the near and
  // far planes (reversed when z_min > z_max). `object_motion` draws the motion of the objects that moved on
  // their own into the render target view it gets, after the camera's motion (D48). False if it could not
  // run (logged once).
  // `camera_reprojection`, when given: the camera's reprojection found by the camera vote (D118, column form: last
  // clip = r x this clip), used in place of the one view_projection gives; where both are there, the difference is
  // measured (last_vote_difference_px).
  // `world`, when given (D824): the world's depth from before the first-person weapon's draws cleared the view's (an
  // R32_FLOAT copy of the same target, D162's) and the depth the world's viewports write at the near and far planes
  // (the camera vote's). The nearer of it and the view's is what the motion vectors, the objects' motion, the depth
  // copy and DLSS read; `object_motion` gets that depth's depth-stencil view to test against (null: the view's own).
  struct WorldDepth {
    Diligent::ITextureView* srv = nullptr;
    float z_min = 0.0f, z_max = 1.0f;
    // D827: the world's projection (a, b, px, py: clip z = a x view z + b, w = view z) and the first-person weapon's,
    // with its depth range (DrawPath::VoteProjection); a = b = 0 not known.
    float projection[4] = {};
    float weapon_projection[4] = {};
    float weapon_z[2] = {0.0f, 1.0f};
  };
  bool Apply(Diligent::IDeviceContext* context, Diligent::ITexture* color, Diligent::ITexture* depth,
             Diligent::ITextureView* depth_srv, Diligent::ITexture* output,
             const std::array<float, 16>& view_projection, float z_min, float z_max,
             const std::function<void(Diligent::ITextureView*, Diligent::ITextureView*)>& object_motion,
             const Mat4d* camera_reprojection = nullptr, const WorldDepth* world = nullptr);
  // D825: the reactive mask. KeepOpaque copies the view's colour at the end of its opaque draws; MarkReactive, at the
  // upscale point before the renderer's own passes, makes the mask from the change since (not where the view's depth is
  // nearer than the world's copy: drawn over with depth, the first-person weapon). The next Apply in the same frame
  // gives it to the provider. `world_srv` and `view_srv` may be null (then the whole change counts).
  void KeepOpaque(Diligent::IDeviceContext* context, Diligent::ITexture* color);
  // D834: the colour again just before the frame's first effect draw (the game's particles): the mask is the change
  // since this one, the sky's pixels too (flak, tracers and smoke against the sky).
  void KeepBeforeEffects(Diligent::IDeviceContext* context, Diligent::ITexture* color);
  // `sky_depth`, when given: the world's far plane depth; where the world's copy holds it (the sky, drawn after the
  // opaque end) the mask is 0.
  bool MarkReactive(Diligent::IDeviceContext* context, Diligent::ITexture* color, Diligent::ITextureView* world_srv,
                    Diligent::ITextureView* view_srv, bool reversed, float scale, const float* sky_depth = nullptr,
                    const float* near_test = nullptr,  // D830: world z 0, z 1, a, b, the weapon's distance
                    bool effects_only = false);  // D834: without KeepBeforeEffects this frame, the mask is 0
  // D835: the weather's particles (the near rain and snow, drawn after the mask was made): KeepBeforeWeather copies the
  // colour just before them, MarkWeather adds the change since to this frame's mask (the larger of the two).
  void KeepBeforeWeather(Diligent::IDeviceContext* context, Diligent::ITexture* color);
  bool MarkWeather(Diligent::IDeviceContext* context, Diligent::ITexture* color, float scale);
  // D837: `value` added to this frame's mask where the sea's mask (the sea's depth where it is drawn, 0 elsewhere; the
  // reactive mask's size) is not 0.
  bool MarkSea(Diligent::IDeviceContext* context, Diligent::ITextureView* sea_mask, float value);
  Diligent::ITexture* reactive_mask() const { return reactive_.RawPtr(); }
  Diligent::ITexture* effects_kept() const {  // D834 (NXR_STAGE_DUMP)
    return effects_kept_frame_ == frame_ ? effects_kept_.RawPtr() : nullptr;
  }
  // D828: this frame's combined depth (D824), as depth for a depth test (the motion blur's objects' own motion); null
  // when it was not made this frame.
  Diligent::ITextureView* combined_depth() const {
    return combined_ && combined_frame_ == frame_ ? combined_->GetDefaultView(Diligent::TEXTURE_VIEW_DEPTH_STENCIL)
                                                  : nullptr;
  }
  Diligent::ITexture* motion_vectors() const { return motion_.RawPtr(); }  // (the last Apply's, for NXR_STAGE_DUMP)

  // The last Apply's largest difference, in output pixels, between the voted reprojection and the view matrix's, over
  // points across the screen and the depth range; negative when they were not both there.
  double last_vote_difference_px() const { return last_vote_difference_px_; }

  // Frame generation's inputs (D123). Before Initialize: on, the view's depth is copied as R32_FLOAT with DLSS too.
  // After an Apply: the depth copy and the motion vectors (the input size), the jitter, the camera, and whether the
  // history started again; empty (no depth) when it is off or the Apply failed.
  struct FrameInputs {
    Diligent::ITexture* depth = nullptr;
    Diligent::ITexture* motion = nullptr;
    float jitter_x = 0.0f, jitter_y = 0.0f;
    float camera_near = 0.1f, camera_far = 1000.0f, fov_y = 1.0f;
    bool reset = false;
  };
  void SetFrameGenerationInputs(bool on) { frame_inputs_on_ = on; }
  const FrameInputs& frame_inputs() const { return frame_inputs_; }

  // Applications since the last call, for the log.
  uint32_t TakeApplied() {
    uint32_t applied = applied_;
    applied_ = 0;
    return applied;
  }
  // What the upscaler did since the last call, for the log (D803): its history started again, its image sized
  // resources made, its provider's own state made (DLSS's feature, FSR's or XeSS's context; each one is expensive and
  // FSR's and XeSS's wait for the GPU first), the view's depth range turned over (DLSS's feature is made again for
  // it), and the GPU time of the whole upscale (motion vectors, depth copy, the provider, the copy out).
  struct Stats {
    uint32_t resets = 0, resources_made = 0, provider_made = 0, depth_flips = 0;
    uint32_t depth_turns_held = 0;  // D1003: DLSS's one-frame depth turns not passed on
    uint32_t cuts = 0;  // of the resets, camera cuts (D811)
    uint32_t combined = 0;  // upscales given the world's depth put back (D824)
    uint32_t reactive = 0;  // reactive masks made (D825)
    uint32_t reactive_weather = 0;  // the weather's particles added to them (D835)
    uint32_t reactive_sea = 0;      // the sea added to them (D837)
    double max_move = 0;  // the largest picture move measured (D811), normalized device units
    GpuSpan::Result gpu;
    GpuSpan::Result provider_gpu;  // D820
    // NXR_UPSCALE_PARTS=1 (tests, perf-ally 17 Dec 2026): our own parts timed apart: the depth combine and the camera's
    // motion pass, the objects' motion draws, the copy out (its span also holds the provider's last work finishing:
    // 0.5 ms on the ROG Ally whether a CopyTexture or a full-screen draw).
    GpuSpan::Result parts[3];
    double cpu_total_ms = 0, cpu_provider_ms = 0, cpu_provider_max_ms = 0;  // D808
    uint32_t cpu_count = 0;
  };
  Stats TakeStats();

 private:
  bool EnsureResources(Diligent::ITexture* color, Diligent::ITexture* depth, Diligent::ITexture* output);
  bool InitializeDlss(uint32_t output_width, uint32_t output_height);
  bool InitializeFsr(uint32_t output_width, uint32_t output_height);
  // D824: the nearer of the view's depth and the world's copy into combined_ (the view's depth format). False when it
  // cannot (no copy of the same size, host MSAA, the pass not made).
  bool Combine(Diligent::IDeviceContext* context, Diligent::ITexture* depth, Diligent::ITextureView* depth_srv,
               Diligent::ITextureView* world_srv);
  // The view's depth copied as R32_FLOAT into depth_copy_, 0 at the near plane (FSR 3.1 and frame generation's).
  void CopyDepth(Diligent::IDeviceContext* context, Diligent::ITextureView* depth_srv);
  // FSR 3.1: the view's depth copied, then the upscale into output_ (D116).
  bool ApplyFsr(Diligent::IDeviceContext* context, Diligent::ITexture* color, Diligent::ITextureView* depth_srv,
                const std::array<float, 16>& view_projection, bool reset);

  Diligent::IRenderDevice* device_ = nullptr;
  Diligent::RefCntAutoPtr<Diligent::ISuperResolutionFactory> factory_;
  Diligent::RefCntAutoPtr<Diligent::ISuperResolution> dlss_;
  bool available_ = false;
  bool failed_ = false;
  std::array<uint8_t, 16> variant_{};  // DLSS's variant id (an INTERFACE_ID)
  Mode mode_ = Mode::kDlaa;
  Provider provider_ = Provider::kDlss;
  std::unique_ptr<Fsr> fsr_;
  std::unique_ptr<Taa> taa_;    // our own TAA (taa.h), on FSR's path too
  std::unique_ptr<Xess> xess_;  // Intel XeSS: FSR's path (its depth copy, motion vectors and output), its own upscale
  // FSR 3.1 and frame generation: the depth copy pass, into depth_copy_ (R32_FLOAT at the input size).
  Diligent::RefCntAutoPtr<Diligent::IPipelineState> depth_copy_pso_;
  Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> depth_copy_srb_;
  Diligent::RefCntAutoPtr<Diligent::ITexture> depth_copy_;
  uint8_t optimization_type_ = 0;  // DiligentCore's SUPER_RESOLUTION_OPTIMIZATION_TYPE for the mode
  uint32_t input_size_[2] = {}, output_size_[2] = {};

  // The motion vector pass: a full-screen triangle into motion_ (RG16F, host pixels).
  Diligent::RefCntAutoPtr<Diligent::IPipelineState> motion_pso_;
  Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> motion_srb_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> constants_;
  Diligent::RefCntAutoPtr<Diligent::ITexture> motion_;
  Diligent::RefCntAutoPtr<Diligent::ITexture> output_;  // DLSS's result, copied to the output
  // D824: the depth combine pass (kCombinePS) and its target, in the view's depth format.
  Diligent::RefCntAutoPtr<Diligent::IPipelineState> combine_pso_;
  Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> combine_srb_;
  Diligent::RefCntAutoPtr<Diligent::ITexture> combined_;
  Diligent::TEXTURE_FORMAT combine_format_ = Diligent::TEX_FORMAT_UNKNOWN;
  bool combine_failed_ = false;
  uint32_t combined_frame_ = UINT32_MAX;  // D828
  // D827: this frame's world depth copy (the motion vectors and the depth copy tell the world's pixels by it), and the
  // depth copy's own projection (near kEncodeNear, the world's far plane, its field of view) when the world's is known.
  static constexpr float kEncodeNear = 0.1f;
  Diligent::ITextureView* world_srv_ = nullptr;
  bool encoded_ = false;
  float encode_far_ = 0.0f, encode_fov_y_ = 0.0f;
  // D825: the colour at the opaque end, the reactive mask (R8_UNORM, the colour's size) and its pass.
  Diligent::RefCntAutoPtr<Diligent::ITexture> opaque_;
  Diligent::RefCntAutoPtr<Diligent::ITexture> effects_kept_;  // D834; D835's copy before the weather too
  uint32_t effects_kept_frame_ = UINT32_MAX;
  uint32_t weather_kept_frame_ = UINT32_MAX;  // D835
  Diligent::RefCntAutoPtr<Diligent::IPipelineState> reactive_max_pso_;  // D835: the mask's pass, blended by max
  Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> reactive_max_srb_;
  bool reactive_max_failed_ = false;
  bool MakeReactiveMax();  // the adding pass's pipeline (D835, D837), once
  Diligent::RefCntAutoPtr<Diligent::ITexture> reactive_;
  Diligent::RefCntAutoPtr<Diligent::IPipelineState> reactive_pso_;
  Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> reactive_srb_;
  Diligent::RefCntAutoPtr<Diligent::IBuffer> reactive_constants_;
  uint32_t opaque_frame_ = UINT32_MAX, reactive_frame_ = UINT32_MAX;
  bool reactive_ready_ = false;
  bool reactive_failed_ = false;

  uint32_t frame_ = 0;
  // The jitter's phases: at least the 8 per output pixel per input pixel NVIDIA recommends, 64 at least.
  uint32_t jitter_phases_ = 64;
  float jitter_[2] = {};
  std::array<float, 16> last_view_projection_{};
  uint32_t last_applied_frame_ = UINT32_MAX;  // the frame DLAA last ran in: history is kept across one frame
  uint32_t applied_ = 0;
  Stats stats_;
  uint32_t provider_made_seen_ = 0;  // FSR's and XeSS's own counts at the last TakeStats
  int last_depth_inverted_ = -1;  // DLSS: the last Apply's depth direction (-1 none yet)
  int depth_turn_frames_ = 0;      // D1003: upscales the other direction has lasted
  uint32_t depth_turns_logged_ = 0;
  uint32_t cuts_logged_ = 0;  // D811: the first few cuts are logged
  bool cut_next_ = false;
  uint32_t cut_votes_ = 0;
  double cut_average_ = 0.0;
  bool log_dlss_runtime_ = false;  // D805: which DLSS runtime runs, logged after the feature's first Execute
  GpuSpan gpu_span_;
  GpuSpan provider_span_;  // D820: the provider's own call (FSR's and XeSS's with the depth copy before it)
  GpuSpan part_spans_[3];  // NXR_UPSCALE_PARTS (Stats::parts)
  double last_vote_difference_px_ = -1.0;
  bool frame_inputs_on_ = false;
  FrameInputs frame_inputs_;
};

}  // namespace native_x_renderer
