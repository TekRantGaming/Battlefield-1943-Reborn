// The opaque effects at the AO point on our layer (task T-0212): what NativeXRenderer's renderer does around its
// Gtao and Ssgi (Reborn 0.4.8.12, 11530c90: renderer.cpp ApplyOpaqueEffects and ExecuteDraw, draw.cpp the projection
// vote and TakeProjection; MIT, Copyright (c) 2026 Gustavo Garcia), written again:
//   - the scene's targets: the colour target of the last draw of the main view whose first colour target has the
//     output's size, and that draw's depth target when it has one (ExecuteDraw, g_scene_color and g_scene_depth);
//   - the projection vote (D132): while the view is open and the effects have not run, each drawn draw of the
//     output's size that writes depth offers its camera's perspective (matrices.h); projections within 1% in px,
//     py and both planes are counted together, at most 64 a time, each with the depth range of its first draw;
//   - at the AO point (once a frame in the main view, before the Resolve copies the depth): the projection most draws
//     agreed on, when at least 3 did; the radius from the depth curve's own near plane; the keep out mask of the
//     undergrowth (D432, keep_out.h); the AO, then the GI;
//   - host MSAA: both read the depth's one sample image. The AO alone is multiplied into the colour's twin, every sample
//     of a pixel alike, so an edge's samples stay apart for what is drawn after it; the GI reads the colour too, so with
//     it on both take the one sample image.
//
// The camera vote (D118) that would let the effects keep last frame's result comes from the caller (FrameInputs). None
// comes today, here or in NativeXRenderer: without a temporal upscaler its draws offer to the vote only at the draw that
// starts the view (DrawPath jitters only that draw, jitter_scene_), so it never reaches the 3 votes of the AO or the 2 of
// the GI; with one the vote is the upscaler's alone. So neither uses history or turns its noise (VERIFIED by reading
// 0.4.8.12's draw.cpp 3514 to 3520 and 4031, renderer.cpp 3100 to 3106 and 5227; seen in the game in the log of 0.4.8,
// docs/renderer-feature-ao.md).
#pragma once
#include <cstdint>
#include <string>

#include "../../../draw/src/targets.h"
#include "../../game/frame.h"
#include "compute.h"
#include "gtao.h"
#include "keep_out.h"
#include "projection_vote.h"
#include "ssgi.h"

namespace bf::render::features::ao {

class OpaqueEffects {
 public:
  OpaqueEffects() = default;
  OpaqueEffects(const OpaqueEffects&) = delete;
  OpaqueEffects& operator=(const OpaqueEffects&) = delete;
  ~OpaqueEffects() { destroy(); }

  // Made once on our device (NativeXRenderer makes both whatever native_ao_mode says, so a menu can turn them on).
  // `draws`: what draws the scene, for the keep out mask; null: there is none. It must live until destroy.
  bool create(backend::Device& device, draw::HostDraws* draws, std::string* error);
  // The passes into the scene's colour that run() draws in: the occlusion's into its one sample image and into its twin
  // (the same without one), and the light's, in place and beside the picture.
  struct Passes {
    VkRenderPass single = VK_NULL_HANDLE, twin = VK_NULL_HANDLE, in_place = VK_NULL_HANDLE, beside = VK_NULL_HANDLE;
    uint32_t twin_samples = 1;
  };
  // Asks for every pipeline that both effects make in play, for the workers to make before (backend/pool.h).
  static void rehearse(backend::Device& device, const Passes& passes);
  // The session must still be there, the GPU done with its draws (`pipelines`: KeepOut::destroy).
  void destroy(draw::Pipelines* pipelines = nullptr);
  bool ready() const { return ready_; }

  // The settings, read every frame by NativeXRenderer; here whenever they change. The undergrowth is kept from the next
  // draw on while the AO is on and native_ao_keep_out is.
  void configure(const GtaoSettings& ao, const SsgiSettings& gi);
  // native_ao_gpu_time and native_gi_gpu_time: the GPU time of each effect, from timestamps around its work (as
  // NativeXRenderer's duration queries around each Apply), read four frames later.
  void set_gpu_time(bool on) { gpu_time_ = on; }
  // Told of both effects and their parts, for the frame's sections (features/api/gpu_parts.h). Null: nobody.
  void set_parts(PartTimer* parts) { work_.set_parts(parts); }
  struct GpuTime {
    uint64_t frames = 0, late = 0;
    double ao_ms = 0.0, gi_ms = 0.0, ao_max_ms = 0.0, gi_max_ms = 0.0;  // sums and longest
    double ao_min_ms = 1e9, gi_min_ms = 1e9;  // shortest: the cost itself, when other programs use the GPU too
  };
  const GpuTime& gpu_time() const { return gpu_; }
  void reset_gpu_time() { gpu_ = GpuTime(); }

  // After each draw our layer drew. `view_before`: the main view was open before this draw (the frame's state
  // before it; a draw that starts the view has points.view_start). `color0` and `depth` are its surfaces.
  void draw(const DrawInfo& info, const DrawPoints& points, bool view_before, const draw::GuestSurface& color0,
            const draw::GuestSurface& depth);
  // And of those, each draw of the undergrowth's vertex shader (KeepOut::kVertexShader): its whole call.
  void undergrowth(const draw::DrawCall& call, bool depth_test, uint32_t classes) {
    if (ready_) keep_out_.drawn(call, depth_test, classes);
  }
  // A Resolve before it copies: true when it is the AO point of this frame (the caller then hands its command
  // buffer to run()). `ao_point`: classify_resolve's, `view`: the main view is open.
  bool resolve_is_point(bool ao_point, bool view);
  // The scene's colour, which run() draws into; null while no draw of the view had one.
  const draw::GuestSurface* scene_color() const { return have_color_ ? &color_ : nullptr; }
  // What only the upscaler's feature knows of the frame.
  struct FrameInputs {
    bool temporal_upscaler = false;  // one runs on the view: the noise turns for it, and half resolution comes sooner
    draw::RenderScale display_scale{0.0f, 0.0f};  // the scale the view has with no upscaler; 0: the targets' own
    // The camera's vote (last clip = reprojection x this clip), not with a temporal upscaler; null: none.
    const Mat4d* reprojection = nullptr;
    uint32_t votes = 0, offers = 0;
    bool always_filter = false;  // a test (Gtao::Inputs)
  };
  // The effects on `cmd` (no render pass open). Returns whether either drew.
  bool run(VkCommandBuffer cmd, draw::Targets& targets) { return run(cmd, targets, FrameInputs()); }
  bool run(VkCommandBuffer cmd, draw::Targets& targets, const FrameInputs& frame);
  void present();

  struct Counts {
    uint64_t points = 0, no_projection = 0, no_targets = 0, ao_applied = 0, ao_refused = 0, gi_applied = 0,
             gi_refused = 0, radius_from_curve = 0, votes = 0, twins = 0;  // twins: the AO into the colour's twin
  };
  const Counts& counts() const { return counts_; }
  Work& work() { return work_; }
  const Gtao& gtao() const { return gtao_; }
  const Ssgi& ssgi() const { return ssgi_; }
  const KeepOut& keep_out() const { return keep_out_; }

 private:
  bool ready_ = false;
  Work work_;
  Gtao gtao_;
  Ssgi ssgi_;
  KeepOut keep_out_;
  bool has_draws_ = false;
  GtaoSettings ao_settings_;
  SsgiSettings gi_settings_;
  bool done_ = false;  // g_gtao_done: the effects ran in this frame's view
  bool have_color_ = false, have_depth_ = false;
  draw::GuestSurface color_, depth_;
  ProjectionVote vote_;
  uint64_t frames_ = 0;
  bool gpu_time_ = false, queries_failed_ = false;
  VkQueryPool queries_ = VK_NULL_HANDLE;
  static constexpr uint32_t kQuerySlots = 4;  // three timestamps a slot: before the AO, between, after the GI
  bool query_pending_[kQuerySlots] = {};
  uint32_t query_slot_ = 0;
  GpuTime gpu_;
  void read_queries(uint32_t slot);
  uint64_t last_depth_ = 0;  // the depth target's image, by its number
  Counts counts_;
};

}  // namespace bf::render::features::ao
