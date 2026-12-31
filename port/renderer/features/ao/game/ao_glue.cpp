// See ao_glue.h. Called under the glue's lock, on the game's thread.
#include "ao_glue.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

#include <rex/cvar.h>

#include "../../../backend/pool.h"
#include "../../../draw/src/session.h"
#include "../../api/feature_switch.h"
#include "../src/opaque_effects.h"

#if !(defined(BF_FEATURES_CHECK) && BF_FEATURES_CHECK)
REXCVAR_DECLARE(int32_t, native_ao_mode);
REXCVAR_DECLARE(int32_t, native_ao_strength);
REXCVAR_DECLARE(int32_t, native_ao_samples);
REXCVAR_DECLARE(int32_t, native_ao_normal_smoothing);
REXCVAR_DECLARE(bool, native_ao_temporal);
REXCVAR_DECLARE(bool, native_ao_gpu_time);
REXCVAR_DECLARE(bool, native_ao_keep_out);
REXCVAR_DECLARE(double, native_ao_radius);
REXCVAR_DECLARE(double, native_ao_radius_scale);
REXCVAR_DECLARE(double, native_ao_falloff);
REXCVAR_DECLARE(double, native_ao_power);
REXCVAR_DECLARE(double, native_ao_fade);
REXCVAR_DECLARE(int32_t, native_gi_mode);
REXCVAR_DECLARE(int32_t, native_gi_quality);
REXCVAR_DECLARE(int32_t, native_gi_distance);
REXCVAR_DECLARE(double, native_gi_intensity);
REXCVAR_DECLARE(bool, native_gi_temporal);
REXCVAR_DECLARE(bool, native_gi_gpu_time);
REXCVAR_DECLARE(double, native_gi_radius);
REXCVAR_DECLARE(double, native_gi_thickness);
REXCVAR_DECLARE(double, native_gi_albedo);
REXCVAR_DECLARE(double, native_gi_occlusion);
REXCVAR_DECLARE(int32_t, native_gi_debug);
REXCVAR_DECLARE(double, native_gi_ambient);
REXCVAR_DECLARE(double, native_gi_gamma);
REXCVAR_DECLARE(double, native_gi_sunlit);
#endif

namespace {

using bf::render::draw::HostSession;
namespace features = bf::render::features;
namespace ao = bf::render::features::ao;

const char* env(const char* name) {
  const char* v = std::getenv(name);
  return v && *v ? v : nullptr;
}

#if defined(BF_FEATURES_CHECK) && BF_FEATURES_CHECK
void read_settings(ao::GtaoSettings&, ao::SsgiSettings&) {}  // NativeXRenderer's cvars are its own: its defaults here
#else
// GtaoSettings::FromCvars and SsgiSettings::FromCvars (NativeXRenderer's gtao.cpp and ssgi.cpp): the settings with their
// limits. The strings through the registry, whose lock guards them against the menu.
void read_settings(ao::GtaoSettings& a, ao::SsgiSettings& g) {
  a.mode = std::clamp(int(REXCVAR_GET(native_ao_mode)), 0, 2);
  a.strength = std::clamp(int(REXCVAR_GET(native_ao_strength)), 1, 3);
  a.quality = ao::GtaoSettings::quality_of(rex::cvar::GetFlagByName("native_ao_quality"));
  a.samples = std::clamp(int(REXCVAR_GET(native_ao_samples)), 1, 3);
  a.normal_smoothing = std::clamp(int(REXCVAR_GET(native_ao_normal_smoothing)), 0, 2);
  a.temporal = REXCVAR_GET(native_ao_temporal);
  a.radius = float(std::max(REXCVAR_GET(native_ao_radius), 0.0));
  a.radius_scale = float(REXCVAR_GET(native_ao_radius_scale));
  a.falloff = float(std::max(REXCVAR_GET(native_ao_falloff), 0.0));
  a.power = float(std::max(REXCVAR_GET(native_ao_power), 0.0));
  a.fade = float(std::max(REXCVAR_GET(native_ao_fade), 0.0));
  a.keep_out = REXCVAR_GET(native_ao_keep_out);
  g.mode = std::clamp(int(REXCVAR_GET(native_gi_mode)), 0, 2);
  g.quality = std::clamp(int(REXCVAR_GET(native_gi_quality)), 1, 3);
  g.distance = std::clamp(int(REXCVAR_GET(native_gi_distance)), 1, 4);
  g.intensity = float(std::clamp(REXCVAR_GET(native_gi_intensity), 0.0, 8.0));
  g.resolution = ao::SsgiSettings::resolution_of(rex::cvar::GetFlagByName("native_gi_resolution"));
  g.temporal = REXCVAR_GET(native_gi_temporal);
  g.radius = float(std::max(REXCVAR_GET(native_gi_radius), 0.0));
  g.thickness = float(std::max(REXCVAR_GET(native_gi_thickness), 0.0));
  g.albedo = float(std::clamp(REXCVAR_GET(native_gi_albedo), 0.05, 1.0));
  g.occlusion = float(std::clamp(REXCVAR_GET(native_gi_occlusion), 0.0, 1.0));
  g.debug = std::clamp(int(REXCVAR_GET(native_gi_debug)), 0, 3);
  g.ambient = float(std::clamp(REXCVAR_GET(native_gi_ambient), 0.01, 1.0));
  g.gamma = float(std::clamp(REXCVAR_GET(native_gi_gamma), 1.0, 3.0));
  g.sunlit = float(std::clamp(REXCVAR_GET(native_gi_sunlit), 0.0, 2.0));
}
#endif

// native_ao_gpu_time or native_gi_gpu_time, or their names in BF_FEATURES_AO_SETTINGS.
bool gpu_time_wanted(const char* text) {
  if (text && (std::strstr(text, "native_ao_gpu_time=true") || std::strstr(text, "native_gi_gpu_time=true"))) return true;
#if defined(BF_FEATURES_CHECK) && BF_FEATURES_CHECK
  return false;
#else
  return REXCVAR_GET(native_ao_gpu_time) || REXCVAR_GET(native_gi_gpu_time);
#endif
}

int64_t now_ns() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

// The CPU time of our Resolves and of the effects' recording (BF_FEATURES_AO_TIMES=1).
struct Times {
  bool on = false;
  uint64_t resolves = 0;
  double resolve_ms = 0.0;
  // Resolves in which the session wrote a vertex resolve (its read back waits for the GPU).
  uint64_t vertex = 0;
  double vertex_ms = 0.0, vertex_max_ms = 0.0;
  // Of those, the ones after this frame's AO point (whether the effects ran there or not), the ones after effects
  // that ran, and the ones with no submit of the session between the AO point and the write (so the GPU began the
  // work recorded at the point, the effects included, only at the write's own submit).
  uint64_t vertex_after = 0, vertex_after_ran = 0, vertex_after_unsubmitted = 0;
  double vertex_after_ms = 0.0, vertex_after_ran_ms = 0.0;
  uint64_t vertex_before = 0;
  double vertex_before_ms = 0.0;
  // The AO point's call (the effects' recording, and the flush), and the flushes.
  uint64_t runs = 0, flushes = 0;
  double run_ms = 0.0;
  // This frame: the AO point was reached, the effects ran there, and the session's submits then.
  bool point_this_frame = false, ran_this_frame = false;
  uint64_t submits_at_point = 0;
  uint64_t frames = 0;
};

// One Resolve's timer: from the end of before_resolve to after_resolve. Counted only when the session recorded the
// Resolve (its `resolves` count rose), as the timer around HostSession::resolve was before T-0224.
struct ResolveTimer {
  int64_t start_ns = 0;
  uint64_t resolves = 0, vertex_writes = 0, submits = 0;
};

class AoListener final : public features::Listener {
 public:
  AoListener(const features::FeatureHost& host) : frame_(host.frame), session_(host.session), timer_of_parts_(host.timer) {
    const char* hide = env("BF_FEATURES_AO_HIDE_HUD");
    hide_hud_wanted_ = hide && *hide == '1';
    const char* flush = env("BF_FEATURES_AO_FLUSH");
    flush_ = !(flush && *flush == '0');
    const char* times = env("BF_FEATURES_AO_TIMES");
    times_.on = times && *times == '1';
  }

  // The undergrowth's draws, for the keep out mask: the whole call is known here, whether it was drawn in drawn().
  bool draw_start(const features::DrawStart& start) override {
    undergrowth_ = start.vertex_hash == ao::KeepOut::kVertexShader ? start.call : nullptr;
    return true;
  }

  // Every drawn draw: the effects' vote and targets, with the main view before the draw (fill_draw_info's main_view is
  // Frame::scene_view before the frame was told the draw).
  void drawn(const features::DrawInfo& info, const features::DrawPoints& points) override {
    ao::OpaqueEffects* e = effects();
    if (!e) return;
    if (undergrowth_) {
      e->undergrowth(*undergrowth_, session_->draws().last().fixed.state.depth_test, points.classes);
      undergrowth_ = nullptr;
    }
    if (!info.surfaces) {
      ++no_surfaces_;
      return;
    }
    ++draws_;
    e->draw(info, points, info.main_view, info.surfaces[0], info.surfaces[4]);
  }

  // Both effects at the occlusion's moment, before the Resolve at the AO point copies (NativeXRenderer's
  // ApplyOpaqueEffects). Nothing comes between the occlusion's and the global light's.
  void stage(features::Stage stage, const features::StageInfo& info) override {
    if (stage == features::Stage::kOcclusion) run_at_point(info.in_view);
  }

  void before_resolve(const features::ResolveOutcome& out) override {
    // The AO point passed with no target of the scene: the moments were not told, and the vote ends all the same.
    if (out.ao_main && effects_) effects_->resolve_is_point(true, true);
    begin_timer();
  }

  void after_resolve(const features::ResolveOutcome&) override { end_timer(); }

  void present() override {
    times_.point_this_frame = times_.ran_this_frame = false;
    ++times_.frames;
    if (effects_) effects_->present();
    bool wanted = configure();
    if (wanted && !prepared_) wanted = prepared_ = prepare();
    inputs_.reprojection = nullptr;  // the vote was of this frame
    // NativeXRenderer reads its cvar at each draw; once a frame is enough for the benchmark's camera, which sets it once.
    if (hide_hud_wanted_ && frame_) {
      hide_hud_ = rex::cvar::GetFlagByName("native_x_renderer_hide_hud") == "true";
      if (hide_hud_) ++hidden_frames_;
      frame_->set_hud_hidden(hide_hud_);
    }
    if (!frame_) return;
    // With both off, or not ready yet, the draws are of no use here.
    frame_->want(this, wanted || times_.on ? features::kTellAll : features::kTellPresent);
  }

  void report(FILE* out) const;

  void set_inputs(const ao::OpaqueEffects::FrameInputs& inputs) {
    inputs_ = inputs;
    if (inputs.reprojection) {
      vote_ = *inputs.reprojection;
      inputs_.reprojection = &vote_;
    }
  }

 private:
  // Whether the pipelines of both effects are there. The workers make them: 22 programs, which took the thread that draws
  // 766 ms at the first frame of a start with an empty driver's store.
  bool prepare() {
    if (!session_ || !session_->created()) return false;
    bf::render::backend::Device& device = session_->device();
    bf::render::draw::Targets& targets = session_->targets();
    // The scene is drawn in half floats.
    const VkFormat scene[5] = {VK_FORMAT_R16G16B16A16_SFLOAT};
    ao::OpaqueEffects::Passes passes;
    passes.twin_samples = targets.msaa().samples;
    passes.single = targets.render_pass(scene);
    passes.twin = targets.render_pass(scene, passes.twin_samples);
    passes.in_place = targets.render_pass(scene, 1, true);
    if (targets.beside()) passes.beside = targets.render_pass(scene, 1, false, bf::render::draw::Targets::kDropColors);
    return ahead_.ready(device, "ambient occlusion and light",
                        [&device, passes] { ao::OpaqueEffects::rehearse(device, passes); });
  }

  // Null until one of them is on and their pipelines are there.
  ao::OpaqueEffects* effects() {
    if (!looked_) looked_ = true, prepared_ = configure() && prepare();  // draws come before the first Present
    if (tried_ || !prepared_) return effects_.get();
    tried_ = true;
    on_ = features::feature_on("BF_FEATURES_AO");
    if (!on_ || !session_ || !session_->created()) return nullptr;
    effects_ = std::make_unique<ao::OpaqueEffects>();
    if (!effects_->create(session_->device(), &session_->draws(), &error_)) {
      effects_.reset();
      return nullptr;
    }
    effects_->set_parts(timer_of_parts_);
    configure();
    return effects_.get();
  }

  // The settings of the frame that begins. False: both effects are off.
  bool configure() {
    ao::GtaoSettings a;
    ao::SsgiSettings g;
    static const char* const text = env("BF_FEATURES_AO_SETTINGS");
    read_settings(a, g);
    if (text) {
      a.parse(text);
      g.parse(text);
    }
    if (effects_) {
      effects_->configure(a, g);
      effects_->set_gpu_time(gpu_time_wanted(text));
    }
    return (a.mode || g.mode) && features::feature_on("BF_FEATURES_AO");
  }

  void run_at_point(bool in_view) {
    ao::OpaqueEffects* e = effects();
    if (!e || !e->resolve_is_point(true, in_view)) return;
    ++points_;
    // A texture may show the target's own picture since its last Resolve (draw/src/given.h). In play the frame's draws
    // have moved the target away from it by now, unless none of them could be drawn. A target with a twin gives nothing.
    const bf::render::draw::GuestSurface* const scene = e->scene_color();
    bf::render::draw::Target* const color = scene ? session_->targets().get(*scene) : nullptr;
    if (color && !color->msaa) session_->target_write(color);
    // The frame's command buffer, with the draws' render pass ended.
    const VkCommandBuffer cmd = session_->frame_commands();
    if (cmd == VK_NULL_HANDLE) {
      ++no_buffer_;
      return;
    }
    const int64_t start = times_.on ? now_ns() : 0;
    // With a temporal upscaler the effects leave their own history out, turn their noise for it and work in a quarter of
    // the pixels sooner, as NativeXRenderer has them. (Nobody said so here until 29 December 2026.)
    static const bool told = [] {
      const char* const value = std::getenv("BF_FEATURES_LIGHT_UPSCALED");
      return !value || *value != '0';
    }();
    ao::OpaqueEffects::FrameInputs inputs = inputs_;
    if (told) {
      inputs.temporal_upscaler |= frame_->temporal();
      const float shown = std::max(session_->window_scale(), frame_->temporal() ? session_->full_scale().x : 0.0f);
      inputs.display_scale.x = inputs.display_scale.y = shown;
    }
    const bool ran = e->run(cmd, session_->targets(), inputs);
    if (ran) ++ran_;
    if (times_.on) {
      times_.point_this_frame = true;
      times_.ran_this_frame = ran;
      times_.submits_at_point = session_->stats().submits;
    }
    // The session submits its commands only every 512 draws, at a read back and at the frame's end. Submitted here, the
    // GPU begins the effects while the game goes on recording, as it begins the work of the draws before them.
    if (ran && flush_) {
      session_->flush();
      ++times_.flushes;
    }
    if (times_.on) {
      times_.run_ms += double(now_ns() - start) * 1e-6;
      ++times_.runs;
    }
  }

  void begin_timer() {
    timer_ = ResolveTimer();
    if (!times_.on || !session_) return;
    timer_.resolves = session_->stats().resolves;
    timer_.vertex_writes = session_->stats().vertex_resolve_writes;
    timer_.submits = session_->stats().submits;
    timer_.start_ns = now_ns();
  }

  void end_timer() {
    if (!times_.on || !session_ || !timer_.start_ns) return;
    const HostSession::Stats& s = session_->stats();
    if (s.resolves == timer_.resolves) return;  // not recorded: a texture missing or a fault in the plan
    Times& t = times_;
    const double ms = double(now_ns() - timer_.start_ns) * 1e-6;
    ++t.resolves;
    t.resolve_ms += ms;
    if (s.vertex_resolve_writes == timer_.vertex_writes) return;
    ++t.vertex;
    t.vertex_ms += ms;
    t.vertex_max_ms = std::max(t.vertex_max_ms, ms);
    if (t.point_this_frame) {
      ++t.vertex_after;
      t.vertex_after_ms += ms;
      if (t.ran_this_frame) {
        ++t.vertex_after_ran;
        t.vertex_after_ran_ms += ms;
      }
      // The write's own read back submits once; a submit before it, since the AO point, began the work recorded there.
      if (timer_.submits == t.submits_at_point) ++t.vertex_after_unsubmitted;
    } else {
      ++t.vertex_before;
      t.vertex_before_ms += ms;
    }
  }

  features::Frame* frame_;
  HostSession* session_;
  features::PartTimer* timer_of_parts_;
  bool looked_ = false, prepared_ = false, tried_ = false, on_ = false;
  bf::render::backend::Ahead ahead_;
  std::unique_ptr<ao::OpaqueEffects> effects_;
  const bf::render::draw::DrawCall* undergrowth_ = nullptr;  // the draw that is being drawn
  ao::OpaqueEffects::FrameInputs inputs_;
  features::Mat4d vote_{};
  std::string error_;
  uint64_t draws_ = 0, no_surfaces_ = 0, points_ = 0, ran_ = 0, no_buffer_ = 0;
  bool hide_hud_wanted_ = false, hide_hud_ = false;
  uint64_t hidden_frames_ = 0;
  // The session's commands submitted right after the effects ran (docs/renderer-feature-ao.md, "Where the frame
  // time goes"). On; BF_FEATURES_AO_FLUSH=0 turns it off, for the check of what it changes.
  bool flush_ = true;
  Times times_;
  ResolveTimer timer_;
};

void AoListener::report(FILE* out) const {
  auto line = [&](const char* name, unsigned long long value) {
    std::fprintf(out, "feature ao\t%s\t%llu\n", name, value);
  };
  line("on", on_);
  line("ready", effects_ != nullptr);
  if (!error_.empty()) std::fprintf(out, "feature ao\terror\t%s\n", error_.c_str());
  if (times_.on) {
    const Times& t = times_;
    const double frames = t.frames ? double(t.frames) : 1.0;
    std::fprintf(out, "feature ao\tcpu resolves\t%llu frames, %llu resolves: %.3f ms a frame\n",
                 (unsigned long long)t.frames, (unsigned long long)t.resolves, t.resolve_ms / frames);
    std::fprintf(out,
                 "feature ao\tcpu vertex resolves\t%llu (%.3f ms a frame, longest %.3f): %llu before the AO point "
                 "(%.3f ms a frame), %llu after it (%.3f ms a frame), %llu after effects that ran (%.3f ms a "
                 "frame), %llu with no submit since the AO point\n",
                 (unsigned long long)t.vertex, t.vertex_ms / frames, t.vertex_max_ms,
                 (unsigned long long)t.vertex_before, t.vertex_before_ms / frames, (unsigned long long)t.vertex_after,
                 t.vertex_after_ms / frames, (unsigned long long)t.vertex_after_ran, t.vertex_after_ran_ms / frames,
                 (unsigned long long)t.vertex_after_unsubmitted);
    std::fprintf(out, "feature ao\tcpu ao point\t%llu calls, %.3f ms a frame; %llu flushes\n",
                 (unsigned long long)t.runs, t.run_ms / frames, (unsigned long long)t.flushes);
  }
  if (!effects_) return;
  const ao::OpaqueEffects& e = *effects_;
  const auto& c = e.counts();
  line("draws", draws_);
  line("draws without surfaces", no_surfaces_);
  line("points", points_);
  line("ran", ran_);
  line("no command buffer", no_buffer_);
  line("hud hidden frames", hidden_frames_);
  line("votes", c.votes);
  line("no projection", c.no_projection);
  line("no targets", c.no_targets);
  line("radius from curve", c.radius_from_curve);
  line("gtao applied", c.ao_applied);
  line("gtao refused", c.ao_refused);
  line("gtao history frames", e.gtao().history_frames());
  line("ssgi applied", c.gi_applied);
  line("ssgi beside the picture", e.ssgi().drawn_beside());
  line("ssgi refused", c.gi_refused);
  line("ssgi history frames", e.ssgi().history_frames());
  line("into the colour's twin", c.twins);
  const auto& out_of = e.keep_out().counts();
  line("undergrowth draws kept", out_of.kept);
  line("undergrowth draws in the mask", out_of.drawn);
  line("undergrowth draws still compiling", out_of.waiting);
  line("keep out masks", out_of.masks);
  const auto& a = e.gtao().settings();
  const auto& g = e.ssgi().settings();
  std::fprintf(out,
               "feature ao\tsettings\tao mode %d strength %d samples %d smoothing %d temporal %d; gi mode %d "
               "quality %d distance %d intensity %.2f\n",
               a.mode, a.strength, a.samples, a.normal_smoothing, int(a.temporal), g.mode, g.quality, g.distance,
               double(g.intensity));
  const auto& t = e.gpu_time();
  if (t.frames) {
    std::fprintf(out,
                 "feature ao\tgpu time\t%llu frames (%llu not read): ao %.3f ms a frame on average (longest %.3f), "
                 "gi %.3f ms (longest %.3f)\n",
                 (unsigned long long)t.frames, (unsigned long long)t.late, t.ao_ms / double(t.frames), t.ao_max_ms,
                 t.gi_ms / double(t.frames), t.gi_max_ms);
  }
  const auto& k = e.gtao().last().constants;
  std::fprintf(out, "feature ao\tgtao last\thalf %d padded %ux%u radius %.5f power %.3f depth unpack %.6g %.6g\n",
               int(e.gtao().last().half), e.gtao().last().padded_w, e.gtao().last().padded_h,
               double(k.g.effect_radius), double(k.g.final_value_power), double(k.g.depth_unpack[0]),
               double(k.g.depth_unpack[1]));
}

AoListener* g_listener = nullptr;

void ao_attach(const features::FeatureHost& host) {
  if (g_listener || !host.frame) return;
  g_listener = new AoListener(host);
  host.frame->add(g_listener);
}

void ao_report(FILE* out) {
  if (g_listener) g_listener->report(out);
}

features::GameFeature g_feature{"ao", &ao_attach, &ao_report};
[[maybe_unused]] const bool g_added = features::add_game_feature(g_feature);

}  // namespace

namespace bf::render::features::ao {

GameFeature& game_feature() { return g_feature; }

void set_frame_inputs(const OpaqueEffects::FrameInputs& inputs) {
  if (g_listener) g_listener->set_inputs(inputs);
}

}  // namespace bf::render::features::ao
