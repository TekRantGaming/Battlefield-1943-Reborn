// The motion blur and the depth of field while aiming in the program (docs/r2d/temporal.md): Reborn's settings, the
// draw that the camera's motion is read from, the world's depth, and the passes at their two moments of the frame, as
// NativeXRenderer 0.4.8.12 does it (renderer.cpp UpscaleScene and its calls; ../NOTICE).
//
// Both are off by default. Off, this listener is told the Present alone, where it reads two settings: no draw is told,
// nothing is kept, copied or drawn. Called on the thread that uses the session.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <rex/cvar.h>

#include "../../../backend/pool.h"
#include "../../../draw/src/session.h"
#include "../../api/api.h"
#include "../../api/feature_switch.h"
#include "../../api/gpu_parts.h"
#include "../../dof/depth_of_field.h"
#include "../../game/frame.h"
#include "../motion_blur.h"
#include "../view_motion.h"
#include "moved_draws.h"
#include "moves_game.h"

#if !(defined(BF_FEATURES_CHECK) && BF_FEATURES_CHECK)
REXCVAR_DECLARE(double, native_x_renderer_motion_blur_strength);
REXCVAR_DECLARE(bool, native_x_renderer_motion_blur_objects);
REXCVAR_DECLARE(bool, native_x_renderer_motion_blur_world_depth);
REXCVAR_DECLARE(bool, native_x_renderer_ads_dof);
#endif

namespace {

namespace api = bf::render::api;
namespace draw = bf::render::draw;
namespace features = bf::render::features;
namespace motion = bf::render::features::motion;
using draw::Target;
using features::DrawInfo;
using features::DrawPoints;
using features::Stage;
using motion::Borrowed;
using motion::ScreenImage;
using motion::ScreenUse;

struct Settings {
  int taps = 0;  // of the motion blur; 0: off
  float strength = 0.5f;
  bool objects = true, world_depth = true;
  bool dof = false;
  int dof_taps = 48;
  float dof_strength = 1.0f;
};

#if defined(BF_FEATURES_CHECK) && BF_FEATURES_CHECK
void read_settings(Settings&) {}  // NativeXRenderer's settings are its own there
#else
// The strings through the registry, whose lock guards them against the menu.
void read_settings(Settings& s) {
  const std::string blur = rex::cvar::GetFlagByName("native_x_renderer_motion_blur");
  s.taps = blur == "low" ? 6 : blur == "medium" ? 10 : blur == "high" ? 16 : 0;
  if (s.taps) {
    s.strength = float(std::clamp(REXCVAR_GET(native_x_renderer_motion_blur_strength), 0.0, 100.0) / 100.0);
    s.objects = REXCVAR_GET(native_x_renderer_motion_blur_objects);
    s.world_depth = REXCVAR_GET(native_x_renderer_motion_blur_world_depth);
    if (s.strength <= 0.0f) s.taps = 0;  // a blur of no length changes nothing
  }
  s.dof = REXCVAR_GET(native_x_renderer_ads_dof);
  if (s.dof) {
    const std::string quality = rex::cvar::GetFlagByName("native_x_renderer_dof_quality");
    const std::string strength = rex::cvar::GetFlagByName("native_x_renderer_ads_dof_strength");
    s.dof_taps = quality == "low" ? 24 : quality == "high" ? 80 : 48;
    s.dof_strength = strength == "low" ? 0.6f : strength == "strong" ? 1.6f : 1.0f;
  }
}
#endif

class MotionListener final : public features::Listener {
 public:
  MotionListener(features::Frame* frame, draw::HostSession* session, features::PartTimer* timer)
      : frame_(frame), session_(session), timer_(timer) {
    const char* show = std::getenv("NXR_DOF_SHOW");
    dof_show_ = show && *show ? std::atoi(show) : 0;
  }

  // The draw that starts the main view. Without a temporal upscaler it is the only draw that NativeXRenderer matches
  // with the last frame's, and the only one that votes for the camera's motion: after a frame whose view was finished.
  void view_start(const DrawInfo& info, const DrawPoints& points) override {
    color_ = depth_ = draw::GuestSurface();
    if (!settings_.taps || !view_ended_last_ || !info.depth_write || !info.vertex_registers) return;
    features::pack_vertex_constants(info.vertex_registers, info.vertex_float_bitmap, packed_);
    draw::RecordedDraw recorded;
    if (packed_.registers.empty() || !session_->draws().recorded(recorded)) return;
    const struct {
      uint64_t vertex_hash;
      uint32_t vertex_address, index_address, vertex_count, index_source;
    } object{info.vertex_hash, recorded.first_vertex_address, session_->draws().last().primitives.guest_base,
             recorded.guest_count, uint32_t(session_->draws().last().primitives.source)};
    motion::ViewMotion::Draw d;
    d.key = motion::hash_blocks(&object, sizeof(object));
    d.vertex_hash = info.vertex_hash;
    d.constants = packed_.values.data();
    d.registers = packed_.registers.data();
    d.count = uint32_t(packed_.registers.size());
    d.textures = !info.vertex_textures.empty();
    d.z_min = info.z_min, d.z_max = info.z_max;
    ++counts_.starts;
    first_hash_ = info.vertex_hash;
    first_projection_ = points.have_projection ? points.projection : features::Projection();
    motion::ViewMotion::Moved moved;
    // A draw that is moved in the view lies elsewhere than its constants of the last frame say: it goes with the camera,
    // as in NativeXRenderer, whose second draw of it does not meet its depth.
    const bool objects = settings_.objects && !bf_features_moves_last();
    if (motion_.draw(d, objects, moved)) moved_.push_back({recorded, moved});
  }

  void drawn(const DrawInfo& info, const DrawPoints& points) override {
    if (!info.surfaces) return;
    if (points.scene_color && info.surfaces[0].object != color_.object) color_ = info.surfaces[0];
    if (points.scene_depth && info.surfaces[4].object != depth_.object) depth_ = info.surfaces[4];
  }

  void stage(Stage stage, const features::StageInfo&) override {
    switch (stage) {
      case Stage::kOpaqueEnd: keep_world_depth(); break;
      case Stage::kMotionBlur: run_blur(); break;
      case Stage::kDepthOfField: run_dof(); break;
      case Stage::kViewEnd: view_ended_ = true; break;
      default: break;
    }
  }

  void present() override {
    view_ended_last_ = view_ended_;
    view_ended_ = world_kept_ = begun_ = false;
    color_ = depth_ = draw::GuestSurface();
    moved_.clear();
    if (settings_.taps) motion_.end_frame();
    const Settings before = settings_;
    read_settings(settings_);
    if (settings_.taps && !(ready() && blur_ready())) settings_.taps = 0;
    if (settings_.dof && !(ready() && dof_ready())) settings_.dof = false;
    uint32_t calls = features::kTellPresent;
    if (settings_.taps || settings_.dof) calls |= features::kTellStage | features::kTellDrawn;
    if (settings_.taps) calls |= features::kTellDraw;  // view_start
    if (calls != calls_) frame_->want(this, calls_ = calls);
    // Before the two releases: a Present comes before its frame's commands are submitted, so what this frame drew with
    // is safe to let go at the next one.
    if (letting_go_ && !settings_.taps && !settings_.dof) letting_go_ = !passes_.drained();
    if (before.taps && !settings_.taps) blur_.release(), timed_ = false, letting_go_ = true;
    if (before.dof && !settings_.dof) dof_.release(), letting_go_ = true;
  }

  void report(FILE* out) const {
    auto line = [&](const char* name, unsigned long long value) {
      std::fprintf(out, "feature motion\t%s\t%llu\n", name, value);
    };
    line("told of draws and stages now", calls_ != features::kTellPresent);  // 0 while both are off
    line("passes made", passes_.ready());
    if (!error_.empty()) std::fprintf(out, "feature motion\terror\t%s\n", error_.c_str());
    if (!passes_.ready()) return;
    const Counts& c = counts_;
    line("views matched", c.starts);
    line("camera votes taken", c.voted);
    line("camera votes none", c.unvoted);
    line("motion blurs", c.blurs);
    line("nothing moved", c.still);
    line("not after a pause", c.late);
    line("no targets", c.no_targets);
    line("world depths kept", c.worlds);
    line("world depths read", c.worlds_read);
    line("moved draws", c.moved);
    line("moved draws drawn", repeats_.drawn());
    line("moved draws with the camera", c.moved_with_camera);
    line("moved draws not ready", repeats_.waiting());
    if (repeats_.waiting()) {
      std::fprintf(out, "feature motion\tlast not ready\t%s\n", draw::draw_result_name(repeats_.refused()));
    }
    line("depths of field", c.dofs);
    const auto& w = motion_.world();
    std::fprintf(out,
                 "feature motion\tlast view\tthe first draw's vertex shader %016llX, its camera from %.3f m to %.1f m; "
                 "the world's depth range %.5f to %.5f; the camera's motion at the farthest moved corner %.2f pixels\n",
                 (unsigned long long)first_hash_, double(first_projection_.near_plane()),
                 double(first_projection_.far_plane()), double(w.z_min), double(w.z_max), last_corner_);
  }

 private:
  struct Counts {
    uint64_t starts = 0, voted = 0, unvoted = 0, blurs = 0, still = 0, late = 0, no_targets = 0, worlds = 0,
             worlds_read = 0, moved = 0, moved_with_camera = 0, dofs = 0;
  };
  struct Moved {
    draw::RecordedDraw draw;
    motion::ViewMotion::Moved moved;
  };

  // The passes, made when one of the two is first turned on.
  bool ready() {
    if (passes_.ready()) return true;
    if (failed_ || !session_ || !session_->created()) return false;
    size_t bytes = 0;
    const uint32_t* vertex = motion::screen_vertex_shader(bytes);
    failed_ = !passes_.create(session_->device(), session_->allocator(), vertex, bytes, &error_);
    if (failed_) return false;
    // A framebuffer of the moved draws holds the motion vectors' view.
    passes_.set_before_free([](void* s, VkImageView view) { static_cast<draw::HostSession*>(s)->draws().drop_over(view); },
                            session_);
    return true;
  }
  // Whether the workers have made the pipelines of one of the two. It is off until then.
  template <typename Effect>
  bool ahead(bf::render::backend::Ahead& pipelines, const char* name) {
    bf::render::backend::Device& device = session_->device();
    bf::render::backend::Allocator& allocator = session_->allocator();
    return pipelines.ready(device, name, [&device, &allocator] {
      motion::ScreenPasses passes;
      Effect trial;
      size_t bytes = 0;
      const uint32_t* const vertex = motion::screen_vertex_shader(bytes);
      if (passes.create(device, allocator, vertex, bytes, nullptr) && trial.create(passes, nullptr)) {
        trial.prepare(VK_FORMAT_R16G16B16A16_SFLOAT);  // the scene is drawn in half floats
      }
    });
  }
  bool blur_ready() {
    if (!blur_.ready() && !blur_failed_ && ahead<motion::MotionBlur>(blur_ahead_, "motion blur")) {
      blur_failed_ = !blur_.create(passes_, &error_);
    }
    return blur_.ready();
  }
  bool dof_ready() {
    if (!dof_.ready() && !dof_failed_ &&
        ahead<bf::render::features::dof::DepthOfField>(dof_ahead_, "depth of field")) {
      dof_failed_ = !dof_.create(passes_, &error_);
    }
    return dof_.ready();
  }

  // The frame's command buffer, outside a render pass.
  VkCommandBuffer commands() {
    const VkCommandBuffer cmd = session_->frame_commands();
    if (cmd && !begun_) {
      begun_ = true;
      passes_.begin();
      repeats_.begin_frame(session_->device());
    }
    return cmd;
  }
  // The depth is the world's also behind a temporal upscaler (Targets::set_full).
  Target* target(const draw::GuestSurface& surface) {
    return !surface.object ? nullptr
           : surface.depth ? session_->targets().get_world(surface)
                           : session_->targets().get(surface);
  }

  // The world's depth before the held weapon's draws: the game clears the depth for them, and at the view's end the
  // depth holds the weapon alone.
  void keep_world_depth() {
    if (!settings_.taps || !settings_.world_depth || world_kept_ || !color_.object) return;
    Target* depth = target(depth_);
    if (!depth || !depth->sampled) return;
    const VkCommandBuffer cmd = commands();
    if (!cmd) return;
    session_->targets().msaa_read(cmd, depth);
    Borrowed from(*depth);
    world_kept_ = blur_.copy_depth(cmd, from);
    counts_.worlds += world_kept_;
  }

  void run_blur() {
    if (!settings_.taps) return;
    Target* color = target(color_);
    Target* depth = target(depth_);
    if (!color || !depth || !depth->sampled) {
      ++counts_.no_targets;
      return;
    }
    features::Mat4d camera{};
    uint32_t votes = 0, offers = 0;
    const bool voted = motion_.take(camera, votes, offers);
    ++(voted ? counts_.voted : counts_.unvoted);
    const auto now = std::chrono::steady_clock::now();
    const float seconds = timed_ ? std::chrono::duration<float>(now - last_).count() : 1.0f / 60.0f;
    timed_ = true;
    last_ = now;
    if (seconds >= 0.25f) {
      ++counts_.late;
      return;
    }
    motion::MotionBlur::Inputs in;
    in.width = color->scale.host_width(kWidth), in.height = color->scale.host_height(kHeight);
    in.depth_width = depth->scale.host_width(kWidth), in.depth_height = depth->scale.host_height(kHeight);
    in.reprojection = voted ? &camera : nullptr;
    in.z_min = motion_.world().z_min, in.z_max = motion_.world().z_max;
    in.strength = settings_.strength;
    in.taps = settings_.taps;
    in.seconds = seconds;
    last_corner_ = voted ? corner(camera, in) : 0.0;
    // What moved on its own, and not with the camera that the vote found. Not while the game asks for a pause (a
    // vehicle's outside view turned round it by free look).
    bool things = false;
    if (settings_.objects && !moved_.empty() && !api::object_motion_blur_paused()) {
      for (const Moved& m : moved_) things = !motion_.with_camera(m.moved) || things;
      counts_.moved += moved_.size();
    }
    if (!things && motion::MotionBlur::still(in)) {
      ++counts_.still;
      return;
    }
    const VkCommandBuffer cmd = commands();
    if (!cmd) return;
    session_->targets().msaa_write(cmd, color);
    session_->targets().msaa_read(cmd, depth);
    Borrowed colors(*color), depths(*depth);
    in.color = &colors, in.depth = &depths;
    ScreenImage& world = blur_.world();
    if (world_kept_ && in.z_min != in.z_max && world.width == depths.width && world.height == depths.height) {
      in.world = &world;
      ++counts_.worlds_read;
    }
    const features::TimedPart part(timer_, cmd, features::GpuPart::kMotionBlur);
    if (!blur_.camera(cmd, in)) return;
    if (things) draw_moved(cmd, *depth, depths);
    counts_.blurs += blur_.blur(cmd, in);
  }

  // How far the camera's motion takes the farthest of the view's corners, in pixels: for the report.
  double corner(const features::Mat4d& camera, const motion::MotionBlur::Inputs& in) const {
    double longest = 0.0;
    for (int i = 0; i < 4; ++i) {
      const double x = i & 1 ? 1.0 : -1.0, y = i & 2 ? 1.0 : -1.0;
      double p[4];
      for (size_t r = 0; r < 4; ++r) p[r] = camera[r * 4] * x + camera[r * 4 + 1] * y + camera[r * 4 + 2] + camera[r * 4 + 3];
      if (p[3] <= 1e-4) continue;
      longest = std::max(longest, std::hypot((p[0] / p[3] - x) * 0.5 * in.width, (p[1] / p[3] - y) * 0.5 * in.height));
    }
    return longest;
  }

  // The draws that moved, over the camera's motion.
  void draw_moved(VkCommandBuffer cmd, const Target& depth, ScreenImage& depths) {
    ScreenImage& vectors = blur_.vectors();
    if (!repeats_.begin(session_->draws(), session_->device(), depth)) return;
    passes_.use(cmd, {{&depths, ScreenUse::kDraw}, {&vectors, ScreenUse::kDraw}});
    for (const Moved& m : moved_) {
      if (motion_.with_camera(m.moved)) {
        ++counts_.moved_with_camera;
        continue;
      }
      repeats_.draw(cmd, m.draw, reinterpret_cast<const float*>(m.moved.previous), depth, depths, vectors);
    }
    repeats_.end(cmd);
  }

  void run_dof() {
    if (!settings_.dof) return;
    Target* color = target(color_);
    if (!color || !dof_.prepare(color->format)) return;
    const float blend = api::ads_blend();
    if (blend <= bf::render::features::dof::DepthOfField::kLeastBlend) return;
    Target* depth = target(depth_);
    if (!depth || !depth->sampled) return;
    const VkCommandBuffer cmd = commands();
    if (!cmd) return;
    session_->targets().msaa_write(cmd, color);
    session_->targets().msaa_read(cmd, depth);
    Borrowed colors(*color), depths(*depth);
    bf::render::features::dof::DepthOfField::Inputs in;
    in.color = &colors, in.depth = &depths;
    in.width = color->scale.host_width(kWidth), in.height = color->scale.host_height(kHeight);
    in.depth_width = depth->scale.host_width(kWidth), in.depth_height = depth->scale.host_height(kHeight);
    in.blend = blend;
    in.strength = settings_.dof_strength;
    in.taps = settings_.dof_taps;
    in.show = dof_show_;
    const features::TimedPart part(timer_, cmd, features::GpuPart::kDepthOfField);
    counts_.dofs += dof_.apply(cmd, in);
  }

  static constexpr uint32_t kWidth = 1280, kHeight = 720;  // the game's own view

  features::Frame* frame_;
  draw::HostSession* session_;
  features::PartTimer* timer_;
  uint32_t calls_ = features::kTellPresent;
  Settings settings_;
  int dof_show_ = 0;
  motion::ScreenPasses passes_;
  motion::MotionBlur blur_;
  bf::render::features::dof::DepthOfField dof_;
  bf::render::backend::Ahead blur_ahead_, dof_ahead_;
  bool failed_ = false, blur_failed_ = false, dof_failed_ = false, letting_go_ = false;
  std::string error_;
  // This frame.
  draw::GuestSurface color_, depth_;  // of the scene
  bool view_ended_ = false, world_kept_ = false, begun_ = false;
  std::vector<Moved> moved_;
  bool view_ended_last_ = false;
  motion::ViewMotion motion_;
  features::VertexConstants packed_;
  std::chrono::steady_clock::time_point last_;  // the last blur's moment
  bool timed_ = false;
  motion::MovedDraws repeats_;
  Counts counts_;
  uint64_t first_hash_ = 0;
  features::Projection first_projection_;
  double last_corner_ = 0.0;
};

MotionListener* g_listener = nullptr;

void attach(const features::FeatureHost& host) {
  if (g_listener || !host.frame || !host.session || !features::feature_on("BF_FEATURES_MOTION")) return;
  g_listener = new MotionListener(host.frame, host.session, host.timer);
  host.frame->add(g_listener, features::kTellPresent);
}

void report(FILE* out) {
  if (g_listener) g_listener->report(out);
}

features::GameFeature g_feature{"motion", &attach, &report};
[[maybe_unused]] const bool g_added = features::add_game_feature(g_feature);

}  // namespace
