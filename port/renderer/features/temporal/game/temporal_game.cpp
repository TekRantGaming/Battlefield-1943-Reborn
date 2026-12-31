// The motion vectors of a temporal upscaler in the program (docs/r2d/temporal.md): what moves by itself is found while
// the main view is drawn, the vectors are made at two moments, before the game clears the depth for the held weapon and
// at the upscale point.
//
// Off, this listener is told the Present alone. For a test: BF_TEMPORAL_MOTION=1 makes the vectors and nothing reads
// them. BF_TEMPORAL_SHOW=1 puts them into the picture as numbers (shaders/show_ps.glsl). BF_TEMPORAL_LOG=<file> writes a
// line for each frame: what the upscaler was given (`write_line`). Called on the thread that uses the session.
#include <x86intrin.h>

#include <rex/cvar.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <algorithm>
#include <future>
#include <string>
#include <vector>

#include "../../../draw/src/session.h"
#include "../../api/feature_switch.h"
#include "../../api/gpu_parts.h"
#include "../../game/frame.h"
#include "../../aa/game/aa_game.h"
#include "../../motion/game/moved_draws.h"
#include "../../motion/game/moves_game.h"
#include "../../motion/motion_blur.h"
#include "../../motion/object_motion.h"
#include "../motion_vectors.h"
#include "../reactive_mask.h"
#include "../moving.h"
#include "../upscaler.h"

REXCVAR_DECLARE(double, native_x_renderer_upscaler_sharpness);
REXCVAR_DECLARE(bool, native_x_renderer_reactive_mask);
REXCVAR_DECLARE(double, native_x_renderer_reactive_scale);
REXCVAR_DECLARE(double, native_x_renderer_reactive_sea);
REXCVAR_DECLARE(bool, native_x_renderer_reactive_weather);
REXCVAR_DECLARE(bool, native_x_renderer_dlss_bias_mask);

namespace {

namespace backend = bf::render::backend;
namespace draw = bf::render::draw;
namespace features = bf::render::features;
namespace motion = bf::render::features::motion;
namespace temporal = bf::render::features::temporal;
using draw::Target;
using features::DrawInfo;
using features::DrawPoints;
using features::Stage;
using motion::Borrowed;
using motion::ScreenUse;
using temporal::Moving;

std::atomic<bool> given_up{false};
constexpr uint32_t kViewWidth = 1280, kViewHeight = 720;  // the game's

class TemporalListener final : public features::Listener {
 public:
  TemporalListener(features::Frame* frame, draw::HostSession* session, features::PartTimer* timer)
      : frame_(frame), session_(session), timer_(timer) {
    const char* alone = std::getenv("BF_TEMPORAL_MOTION");
    if (session->upscales())
      choice_ = temporal::wanted_choice(rex::cvar::GetFlagByName("native_x_renderer_antialiasing"));
    alone_ = alone && *alone && *alone != '0';
    asked_ = choice_;
    if (choice_) {
      frame->set_temporal(true);
      bf_features_aa_set_temporal(true);
    }
    on_ = choice_ || alone_;
    const char* show = std::getenv("BF_TEMPORAL_SHOW");
    show_ = show && *show && *show != '0';
    show_mask_ = show && *show == '2';
    const char* mask = std::getenv("BF_TEMPORAL_MASK");
    mask_off_ = mask && *mask == '0';
    if (const char* file = std::getenv("BF_TEMPORAL_LOG"); file && *file) {
      if ((log_ = std::fopen(file, "wb"))) moving_.watch_cameras();
    }
  }

  // While playing, between two frames (upscaler.h).
  const temporal::Choice& asked() const { return asked_; }
  temporal::Opening open(const temporal::Choice& choice, const draw::RenderScale& view,
                         const draw::RenderScale& picture, std::string* error) {
    using temporal::Opening;
    if (coming_.valid()) {
      if (coming_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return Opening::kStarting;
      next_ = coming_.get();
      if (!next_ && choice && choice.same_upscaler(next_choice_)) {
        if (error) *error = next_error_;
        return Opening::kFailed;
      }
    }
    if (!choice || (upscaler_ && !choice_failed_ && choice.same_upscaler(asked_))) {
      let_go(std::move(next_));
      return Opening::kReady;
    }
    if (next_ && choice.same_upscaler(next_choice_)) return Opening::kReady;
    let_go(std::move(next_));
    next_choice_ = choice;
    next_error_.clear();
    // The sizes and the format of the game's view: what the library makes for them, half a second of work when the
    // driver has nothing of it, is then there at its first frame. Another view would only have it made again.
    temporal::UpscaleInputs sizes;
    sizes.color.format = sizes.output.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    sizes.color.width = view.host_width(kViewWidth), sizes.color.height = view.host_height(kViewHeight);
    sizes.output.width = picture.host_width(kViewWidth), sizes.output.height = picture.host_height(kViewHeight);
    coming_ = std::async(std::launch::async, [this, choice, sizes, before = going_]() mutable {
      if (before.valid()) before.wait();
      before = {};
      auto made = temporal::make_upscaler(session_->device(), choice, &next_error_);
      if (made && !made->warm(sizes, &next_error_)) made.reset();
      return made;
    });
    return Opening::kStarting;
  }
  void settle() {
    if (coming_.valid()) coming_.wait();
    if (going_.valid()) going_.wait();
  }
  void take(const temporal::Choice& choice) {
    session_->flush();
    if (next_ || !choice) {
      // What runs is through with its last frame before it goes (Upscaler's own wait).
      session_->call_thread().finish();
      let_go(std::move(upscaler_));
      upscaler_ = std::move(next_);
      if (upscaler_) backend::log(0, "the temporal upscaler from now on: %s", upscaler_->name().c_str());
    }
    asked_ = choice_ = choice;
    choice_failed_ = false;
    given_up.store(false, std::memory_order_relaxed);
    error_.clear();
    frame_->set_temporal(bool(choice_));
    bf_features_aa_set_temporal(bool(choice_));
    on_ = choice_ || alone_;
    known_ = upscaled_ = upscaled_last_ = false;
    // As after a view, so that the next one is upscaled at once. Drawn at the window's size it would need pipelines
    // that nothing else does, and wait for them.
    view_ended_ = bool(choice_);
    ran_ = 0;
    moved_.clear();
    moving_.forget();
    session_->draws().set_jitter(jitter_[0] = 0.0f, jitter_[1] = 0.0f, 0.0f);
    session_->targets().set_full(false);
    if (on_ || !vectors_.ready()) return;
    vectors_.release();
    mask_.release();
    passes_.retire(output_);
    leaving_ = true;
    frame_->want(this, calls_ = features::kTellPresent);
  }
  uint64_t ran() const { return ran_; }
  const std::string& error() const { return error_; }

  void view_start(const DrawInfo&, const DrawPoints&) override {
    color_ = depth_ = draw::GuestSurface();
    in_view_ = true;
  }

  bool draw_start(const features::DrawStart& start) override {
    if (keep_again_) keep_before();
    if (!start.call) return true;
    // What the draws outside of the view write counts for the view's next draw.
    const draw::DrawChanges* const changes = start.call->changes;
    written_ |= changes ? changes->vertex : ~0ull;
    if (!in_view_) return true;
    const uint64_t begun = clock();
    moving_.constants_written(start.vertex_hash, start.vertex_registers, written_, true);
    written_ = 0;
    counts_.looking += clock() - begun;
    return true;
  }

  void drawn(const DrawInfo& info, const DrawPoints& points) override {
    if (!in_view_ || !info.surfaces || !(points.classes & features::kClassOutputSized)) return;
    if (points.scene_color && info.surfaces[0].object != color_.object) color_ = info.surfaces[0];
    if (points.scene_depth && info.surfaces[4].object != depth_.object) depth_ = info.surfaces[4];
    if (!info.depth_write || !info.vertex_registers) return;
    const uint64_t begun = clock();
    uint32_t mesh[4];
    session_->draws().recorded_mesh(mesh);
    const uint64_t key = motion::hash_blocks(mesh, sizeof(mesh));
    Moving::Draw d;
    d.mesh = key ^ info.vertex_hash;
    d.vertex_hash = info.vertex_hash;
    d.file = info.vertex_registers;
    d.float_bitmap = info.vertex_float_bitmap;
    d.z_min = info.z_min, d.z_max = info.z_max;
    const float* previous = nullptr;
    const Moving::Found found = moving_.look(d, previous);
    if (found == Moving::Found::kMoved && !bf_features_moves_last()) keep(previous);
    counts_.looking += clock() - begun;
    ++counts_.draws;
  }

  void before_depth_clear(const features::StageInfo& info) override {
    if (!in_view_ || !info.clear) return;
    world_vectors();
    moving_.begin_weapon();
  }

  void stage(Stage stage, const features::StageInfo&) override {
    if (!in_view_) return;
    if (stage != Stage::kUpscale) {
      if (marks()) mark(stage);
      return;
    }
    const bool cleared = world_made_;
    world_vectors();
    if (cleared) weapon_vectors();
    // Without a camera it is a page of the menu that looks like a view.
    if (choice_ && world_made_ && moving_.world().known) upscale();
    if (show_) show();
    in_view_ = false;
    view_ended_ = !choice_ || moving_.world().known;
  }

  void present() override {
    if (!on_) {
      if (leaving_) leaving_ = !passes_.drained();
      return;
    }
    if (view_ended_) ++counts_.frames, counts_.timed += timed_;
    if (log_) write_line();
    timed_ = (counts_.frames & 15) == 0;  // to read the clock at each draw costs as much as the look itself
    moved_.clear();
    in_view_ = world_made_ = begun_ = false;
    kept_ = marked_ = keep_again_ = false;
    temporal::reactive_hints().sea = {};
    if (view_ended_) {
      moving_.end_frame();
    } else {
      moving_.forget();
    }
    if (choice_ && !choice_failed_) next_frame();
    view_ended_ = false;
    const uint32_t calls =
        features::kTellPresent |
        (!choice_failed_ && ready() ? features::kTellStage | features::kTellDraw | features::kTellDrawn |
                                          features::kTellDepthClear | features::kTellView | features::kTellDrawStart
                                    : 0u);
    if (calls != calls_) frame_->want(this, calls_ = calls);
  }

  void report(FILE* out) const {
    if (!on_ && !upscales_) return;
    if (!error_.empty()) std::fprintf(out, "feature temporal\terror\t%s\n", error_.c_str());
    if (choice_) {
      std::fprintf(
          out,
          "feature temporal\tupscaler\t%s: %llu frames, %llu without history, %llu with a mask; last %u x %u to %u x %u, colour %d\n",
          upscaler_ ? upscaler_->name().c_str() : "none", (unsigned long long)upscales_, (unsigned long long)resets_, (unsigned long long)masks_,
          vectors_seen_[0], vectors_seen_[1], output_.width, output_.height, int(output_.format));
    }
    const double ms = 1e3 / ticks_a_second();
    const double n = double(std::max<uint64_t>(1, counts_.frames));
    std::fprintf(
        out,
        "feature temporal\tby the matrices\t%llu frames; of each: %.1f draws looked at in %.4f ms, %.1f repeated, "
        "recorded in %.4f ms with the passes\n",
        (unsigned long long)counts_.frames, double(counts_.draws) / n,
        double(counts_.looking) * ms / double(std::max<uint64_t>(1, counts_.timed)), double(counts_.repeated) / n,
        double(counts_.recording) * ms / n);
    const Moving::Stats& s = moving_.stats();
    std::fprintf(
        out,
        "feature temporal\tdraws\t%llu: %llu name no matrix of their own, %llu stood (%llu in order, %llu trembled), "
        "%llu new, %llu moved "
        "(%llu compared), %llu without a camera; %llu cuts\n",
        (unsigned long long)s.draws, (unsigned long long)s.nothing, (unsigned long long)s.still,
        (unsigned long long)s.due, (unsigned long long)s.trembled, (unsigned long long)s.fresh,
        (unsigned long long)s.moved, (unsigned long long)s.compared, (unsigned long long)s.no_camera,
        (unsigned long long)cuts_);
    std::fprintf(out, "feature temporal\trepeats\t%llu drawn, %llu not ready; %llu worlds, %llu weapons\n",
                 (unsigned long long)repeats_.drawn(), (unsigned long long)repeats_.waiting(),
                 (unsigned long long)worlds_, (unsigned long long)weapons_);
    for (int i = 0; i < 2; ++i) {
      const Moving::View& v = views_[i];
      std::fprintf(out, "feature temporal\t%s\tdepth range %.5f to %.5f, camera from %.3f m to %.1f m, py %.4f\n",
                   i ? "last weapon" : "last world", double(v.z_min), double(v.z_max),
                   double(v.projection.near_plane()), double(v.projection.far_plane()), double(v.projection.py));
    }
  }

 private:
  struct Counts {
    uint64_t frames = 0, draws = 0, repeated = 0, recording = 0;
    uint64_t looking = 0, timed = 0;  // the clock's ticks in the frames that were timed, and their number
  };
  struct Moved {
    draw::RecordedDraw draw;
    const float* previous;
    uint32_t was;
  };
  // An upscaler that is not used any more, behind its last frame. Its maker's shut down takes up to 60 ms, so that goes
  // to a thread, one after the other. Not when the next one is of the same maker, who may not like both at once.
  void let_go(std::unique_ptr<temporal::Upscaler> old) {
    if (!old) return;
    if (next_ && next_choice_.maker == asked_.maker) return old.reset();
    going_ = std::async(std::launch::async, [old = std::move(old), before = going_]() mutable {
               if (before.valid()) before.wait();
               before = {};
               old.reset();
             }).share();
  }

  uint64_t clock() const { return timed_ ? __rdtsc() : 0; }

  double ticks_a_second() const {
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began_).count();
    return double(__rdtsc() - began_ticks_) / seconds;
  }

  void keep(const float* previous) {
    moved_.emplace_back();
    if (!session_->draws().recorded(moved_.back().draw)) moved_.pop_back();
    else moved_.back().previous = previous, moved_.back().was = moving_.was();
  }

  bool ready() {
    if (vectors_.ready()) return true;
    if (failed_ || !session_ || !session_->created()) return false;
    size_t bytes = 0;
    const uint32_t* vertex = motion::screen_vertex_shader(bytes);
    failed_ = !passes_.create(session_->device(), session_->allocator(), vertex, bytes, &error_) ||
              !vectors_.create(passes_, &error_) || !mask_.create(passes_, &error_);
    if (failed_) return false;
    const uint32_t* const moved = temporal::moved_pixel_shader(bytes);
    repeats_.take_shader(moved, bytes);
    passes_.set_before_free(
        [](void* s, VkImageView view) { static_cast<draw::HostSession*>(s)->draws().drop_over(view); }, session_);
    return true;
  }

  VkCommandBuffer commands() {
    const VkCommandBuffer cmd = session_->frame_commands();
    if (cmd && !begun_) {
      begun_ = true;
      passes_.begin();
      repeats_.begin_frame(session_->device());
    }
    return cmd;
  }

  void world_vectors() {
    if (world_made_ || !depth_.object) return;
    Target* depth = session_->targets().get(depth_);
    if (!depth || !depth->sampled) return;
    const uint64_t begun = __rdtsc();
    known_ = false;
    features::Mat4d camera{};
    const Moving::View view = moving_.world();
    const bool known = moving_.camera(camera);
    cuts_ += !known;
    const VkCommandBuffer cmd = commands();
    if (!cmd) return;
    session_->targets().msaa_read(cmd, depth);
    Borrowed depths(*depth);
    const features::TimedPart timed(timer_, cmd, features::GpuPart::kUpscale);
    world_made_ = vectors_.world(cmd, depths, view, known ? &camera : nullptr, jitter_);
    if (!world_made_) return;
    known_ = known;
    views_[0] = view;
    ++worlds_;
    if (known) repeat(cmd, *depth, depths);
    moved_.clear();
    counts_.recording += __rdtsc() - begun;
  }

  void weapon_vectors() {
    Target* depth = session_->targets().get(depth_);
    if (!depth || !depth->sampled) return;
    const uint64_t begun = __rdtsc();
    const VkCommandBuffer cmd = commands();
    if (!cmd) return;
    session_->targets().msaa_read(cmd, depth);
    Borrowed depths(*depth);
    const features::TimedPart timed(timer_, cmd, features::GpuPart::kUpscale);
    if (!vectors_.weapon(cmd, depths)) return;
    views_[1] = moving_.weapon();
    ++weapons_;
    repeat(cmd, *depth, depths);
    moved_.clear();
    counts_.recording += __rdtsc() - begun;
  }

  void repeat(VkCommandBuffer cmd, const Target& depth, motion::ScreenImage& depths) {
    static const bool off = std::getenv("BF_TEMPORAL_NO_REPEATS") != nullptr;
    if (off || moved_.empty() || !repeats_.begin(session_->draws(), session_->device(), depth)) return;
    passes_.use(cmd, {{&depths, ScreenUse::kDraw}, {&vectors_.motion(), ScreenUse::kDraw}});
    for (const Moved& m : moved_) {
      if (moving_.stands(m.was)) continue;
      repeats_.draw(cmd, m.draw, m.previous, depth, depths, vectors_.motion());
      ++counts_.repeated;
    }
    repeats_.end(cmd);
  }

  // The reactive mask (../reactive_mask.h): the picture is kept before the first of the effects and compared once the
  // last of them and what falls are drawn. A fog drawn in between would be all of the change, so the picture is kept
  // again after it, and compared before a fog that is drawn after the last draw.
  bool marks() const {
    return choice_ && !choice_failed_ && !mask_off_ && upscaler_ && color_.object &&
           REXCVAR_GET(native_x_renderer_reactive_mask) &&
           (asked_.maker != temporal::Maker::kDlss || REXCVAR_GET(native_x_renderer_dlss_bias_mask));
  }
  void mark(Stage stage) {
    switch (stage) {
      case Stage::kBeforeEffects:
        keep_before();
        break;
      case Stage::kFog:
      case Stage::kLateSky:
        if (kept_ && !marked_) keep_again_ = true;
        break;
      case Stage::kReactive:
        if (keep_again_) kept_ = keep_again_ = false;  // nothing was drawn since the fog
        if (frame_->fog_waits()) {
          make_mask();
        } else if (!kept_ && temporal::reactive_hints().falls && REXCVAR_GET(native_x_renderer_reactive_weather)) {
          keep_before();
        }
        break;
      case Stage::kSceneEnd:
        if (!marked_) make_mask();
        break;
      default:
        break;
    }
  }
  Target* color_now() {
    Target* const color = session_->targets().get(color_);
    return color && !color->msaa && color->sampled ? color : nullptr;
  }
  void keep_before() {
    keep_again_ = false;
    Target* const from = color_now();
    const VkCommandBuffer cmd = from ? commands() : VK_NULL_HANDLE;
    if (!cmd) return;
    const features::TimedPart timed(timer_, cmd, features::GpuPart::kUpscale);
    session_->target_read(from);
    Borrowed color(*from);
    kept_ = mask_.keep(cmd, color);
  }
  void make_mask() {
    const motion::ScreenImage& hint = temporal::reactive_hints().sea;
    temporal::ReactiveMask::Amounts amounts;
    amounts.scale = std::max(0.0f, float(REXCVAR_GET(native_x_renderer_reactive_scale)));
    amounts.sea = std::clamp(float(REXCVAR_GET(native_x_renderer_reactive_sea)), 0.0f, amounts.most);
    const motion::ScreenImage* const sea = hint.sampled && amounts.sea > 0.0f ? &hint : nullptr;
    if (!kept_ && !sea) return;
    Target* const from = color_now();
    Target* const held = from && world_made_ ? session_->targets().get(depth_) : nullptr;
    const VkCommandBuffer cmd = from ? commands() : VK_NULL_HANDLE;
    if (!cmd) return;
    const features::TimedPart timed(timer_, cmd, features::GpuPart::kUpscale);
    session_->target_read(from);
    Borrowed color(*from);
    if (held && held->sampled) {
      session_->targets().msaa_read(cmd, held);
      Borrowed weapon(*held);
      marked_ = mask_.make(cmd, color, kept_, &weapon, sea, amounts);
    } else {
      marked_ = mask_.make(cmd, color, kept_, nullptr, sea, amounts);
    }
  }

  // The view at its own size becomes the picture at the window's: from here on every surface of the frame has a target
  // of that size (Targets::set_full). When it cannot be done, the frame goes on at the view's size as it does without
  // an upscaler, and the presenter enlarges it with AMD FSR 1.
  void upscale() {
    if (choice_failed_ || !color_.object) return;
    if (!upscaler_) {
      upscaler_ = temporal::make_upscaler(session_->device(), choice_, &error_);
      if (!upscaler_) return give_up();
      backend::log(0, "the temporal upscaler: %s", upscaler_->name().c_str());
    }
    draw::Targets& targets = session_->targets();
    if (targets.full()) return;  // the first frame with a camera
    Target* const from = targets.get(color_);
    targets.set_full(true);
    Target* const to = targets.get(color_);
    targets.set_full(false);
    const VkCommandBuffer cmd = from && to && to != from ? commands() : VK_NULL_HANDLE;
    if (!cmd) return;
    if (!passes_.make(output_, to->width, to->height, to->format,
                      VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                          VK_IMAGE_USAGE_TRANSFER_DST_BIT,  // (NGX clears it)
                      "upscaled view")) {
      error_ = "no memory for the upscaled view";
      return give_up();
    }
    choice_.ratio = float(to->width) / float(from->width);
    session_->target_read(from);
    session_->target_write(to);
    Borrowed color(*from), whole(*to);
    const auto now = std::chrono::steady_clock::now();
    temporal::UpscaleInputs in;
    in.cmd = cmd;
    in.jitter[0] = jitter_[0], in.jitter[1] = jitter_[1];
    in.reset = !known_ || !upscaled_last_;
    in.fov_y = 2.0f * std::atan(1.0f / std::abs(moving_.world().projection.py));
    in.frame_ms = std::chrono::duration<float, std::milli>(now - last_upscale_).count();
    last_upscale_ = now;
    told_ms_ = in.frame_ms, told_reset_ = in.reset;
    in.sharpness = std::clamp(float(REXCVAR_GET(native_x_renderer_upscaler_sharpness)), 0.0f, 1.0f);
    const features::TimedPart timed(timer_, cmd, features::GpuPart::kUpscale);
    passes_.use(cmd, {{&color, ScreenUse::kSample},
                      {&vectors_.depth(), ScreenUse::kSample},
                      {&vectors_.motion(), ScreenUse::kSample},
                      {&output_, ScreenUse::kStorage}});
    in.color = color, in.depth = vectors_.depth(), in.motion = vectors_.motion(), in.output = output_;
    if (marked_) {
      passes_.use(cmd, {{&mask_.mask(), ScreenUse::kSample}});
      in.reactive = mask_.mask();
      ++masks_;
    }
    if (!upscaler_->upscale(in, session_->call_thread(), &error_)) return give_up();
    passes_.use(cmd, {{&output_, ScreenUse::kCopyFrom}, {&whole, ScreenUse::kCopyTo}});
    passes_.copy(cmd, output_, whole);
    targets.set_full(true);
    upscaled_ = true;
    ++upscales_, ++ran_;
    resets_ += in.reset;
    vectors_seen_[0] = color.width, vectors_seen_[1] = color.height;
  }

  void give_up() {
    choice_failed_ = true;
    given_up.store(true, std::memory_order_relaxed);
    backend::log(1, "no temporal upscaler: %s. AMD FSR 1 enlarges the picture", error_.c_str());
    frame_->set_temporal(false);
    bf_features_aa_set_temporal(false);
    session_->draws().set_jitter(jitter_[0] = 0.0f, jitter_[1] = 0.0f, 0.0f);
  }

  // A frame after one with a view has one too, as a rule, and is drawn at the view's size. All else is drawn at the
  // window's: the menus, and a view's first frame, which is not upscaled then.
  void next_frame() {
    upscaled_last_ = upscaled_;
    upscaled_ = false;
    if (!ready()) return;
    const bool view = view_ended_;
    session_->targets().set_full(!view);
    if (view) {
      const uint32_t phase = ++phase_ % choice_.phases() + 1;
      jitter_[0] = halton(phase, 2) - 0.5f, jitter_[1] = halton(phase, 3) - 0.5f;
    } else {
      jitter_[0] = jitter_[1] = 0.0f;
    }
    session_->draws().set_jitter(jitter_[0], jitter_[1], choice_.lod_bias());
  }

  // For a test, at the end of a frame: when, whether there was a view and it was upscaled, without a history, with a
  // mask, the milliseconds told, the jitter, the eye, the way it looks, the vertical scale of its lens, the way that the
  // picture's middle and a corner went since the last frame far away and at 5 m, the draws that moved, and how many
  // of the world's draws had another camera than the one that was taken, with the first of them.
  void write_line() {
    const Moving::View& v = moving_.world();
    double eye[3] = {}, look[3] = {}, moved[6] = {};
    const auto pose = [](const Moving::View& of, double (&at)[3], double (&to)[3]) {
      const features::Mat4d& m = of.camera;
      features::Mat4d rows = {m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[12], m[13], m[14], m[15], 0, 0, 0, 1}, inverse;
      if (!features::invert(rows, inverse)) return;
      const double length = std::sqrt(m[12] * m[12] + m[13] * m[13] + m[14] * m[14]);
      for (int k = 0; k < 3; ++k) at[k] = inverse[size_t(k * 4 + 3)], to[k] = m[size_t(12 + k)] / length;
    };
    uint32_t odd = 0;
    uint64_t odd_hash = 0;
    double odd_way = 0.0, odd_turn = 0.0;
    if (v.known) {
      pose(v, eye, look);
      features::Mat4d m{};
      if (moving_.camera(m)) {
        const double places[3][3] = {{0, 0, 0.0}, {0.9, 0.9, 0.0}, {0, 0, 0.02}};  // 0.1 m over the distance
        for (int i = 0; i < 3; ++i) {
          const double z = (places[i][2] - double(v.z_min)) / (double(v.z_max) - double(v.z_min));
          const double x = places[i][0], y = places[i][1];
          const double w = m[12] * x + m[13] * y + m[14] * z + m[15];
          moved[2 * i] = ((m[0] * x + m[1] * y + m[2] * z + m[3]) / w - x) * 0.5 * double(vectors_.motion().width);
          moved[2 * i + 1] = (y - (m[4] * x + m[5] * y + m[6] * z + m[7]) / w) * 0.5 * double(vectors_.motion().height);
        }
      }
      for (const Moving::Seen& s : moving_.cameras()) {
        double at[3] = {}, to[3] = {}, way = 0.0, turn = 0.0;
        pose(s.view, at, to);
        for (int k = 0; k < 3; ++k) way += (at[k] - eye[k]) * (at[k] - eye[k]), turn += (to[k] - look[k]) * (to[k] - look[k]);
        way = std::sqrt(way), turn = std::sqrt(turn);
        if (way < 0.003 && turn < 2e-5 && std::abs(s.view.projection.py - v.projection.py) < 1e-4) continue;
        if (!odd++) odd_hash = s.vertex_hash, odd_way = way, odd_turn = turn;
      }
    }
    const double t = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began_).count();
    std::fprintf(log_, "%.3f\t%d\t%d\t%d\t%d\t%.3f\t%.3f\t%.3f\t%.4f\t%.4f\t%.4f\t%.6f\t%.6f\t%.6f\t%.5f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%.3f\t%llu\t%llu\t%zu\t%u\t%016llx\t%.4f\t%.6f\n",
                 t, int(view_ended_), int(upscaled_), int(told_reset_), int(marked_), double(told_ms_), double(jitter_[0]),
                 double(jitter_[1]), eye[0], eye[1], eye[2], look[0], look[1], look[2], double(v.projection.py), moved[0],
                 moved[1], moved[2], moved[3], moved[4], moved[5], (unsigned long long)counts_.repeated,
                 (unsigned long long)repeats_.waiting(), moving_.cameras().size(), odd, (unsigned long long)odd_hash,
                 odd_way, odd_turn);
    if (lines_ % 256 == 100) {  // the slices of depth: what the depth is of a thing at the distance w, A + B / w
      std::vector<float> told;
      for (const Moving::Seen& s : moving_.cameras()) {
        if (std::find(told.begin(), told.end(), s.view.z_max) != told.end()) continue;
        told.push_back(s.view.z_max);
        const double range = double(s.view.z_max) - double(s.view.z_min);
        std::fprintf(log_, "# slice %.9g to %.9g, planes %.7g to %.7g: depth %.9g + %.9g / w, k %.9g b %.9g kind %016llx\n", double(s.view.z_min), double(s.view.z_max),
                     double(s.view.projection.near_plane()), double(s.view.projection.far_plane()),
                     double(s.view.z_min) + double(s.view.projection.a) * range, double(s.view.projection.b) * range, double(s.view.projection.a), double(s.view.projection.b), (unsigned long long)s.vertex_hash);
      }
    }
    if (++lines_ % 64 == 0) std::fflush(log_);
  }

  static float halton(uint32_t index, uint32_t base) {
    float f = 1.0f, r = 0.0f;
    for (; index; index /= base) f /= float(base), r += f * float(index % base);
    return r;
  }

  void show() {
    Target* color = color_.object ? session_->targets().get(color_) : nullptr;
    const VkCommandBuffer cmd = color ? commands() : VK_NULL_HANDLE;
    if (!cmd) return;
    session_->targets().msaa_write(cmd, color);
    Borrowed colors(*color);
    if (!show_mask_) vectors_.show(cmd, colors);
    else if (marked_) mask_.show(cmd, colors);
  }

  features::Frame* frame_;
  draw::HostSession* session_;
  features::PartTimer* timer_;
  bool on_ = false, failed_ = false, timed_ = false;
  uint64_t written_ = 0;  // the groups of constants since the view's last draw
  temporal::Choice choice_;
  temporal::Choice asked_;  // before the real sizes are known
  bool choice_failed_ = false, alone_ = false, leaving_ = false;
  std::unique_ptr<temporal::Upscaler> upscaler_, next_;
  temporal::Choice next_choice_;  // of `next_` and `coming_`
  std::string next_error_;        // written by the thread that makes `coming_`
  std::future<std::unique_ptr<temporal::Upscaler>> coming_;
  std::shared_future<void> going_;
  uint64_t ran_ = 0;  // frames of the one that runs
  motion::OwnImage output_;
  float jitter_[2] = {};
  uint32_t phase_ = 0;
  bool known_ = false, upscaled_ = false, upscaled_last_ = false;
  std::chrono::steady_clock::time_point last_upscale_{};
  uint64_t upscales_ = 0, resets_ = 0;
  uint32_t vectors_seen_[2] = {};
  bool show_ = false;
  uint32_t calls_ = features::kTellPresent;
  motion::ScreenPasses passes_;
  temporal::MotionVectors vectors_;
  temporal::ReactiveMask mask_;
  bool mask_off_ = false, show_mask_ = false;
  motion::MovedDraws repeats_;
  Moving moving_;
  std::string error_;
  // This frame.
  draw::GuestSurface color_, depth_;
  bool in_view_ = false, world_made_ = false, view_ended_ = false, begun_ = false;
  bool kept_ = false, keep_again_ = false, marked_ = false;  // of the reactive mask
  std::vector<Moved> moved_;
  std::FILE* log_ = nullptr;  // BF_TEMPORAL_LOG
  uint64_t lines_ = 0;
  float told_ms_ = 0.0f;
  bool told_reset_ = false;
  // For the report.
  Counts counts_;
  uint64_t masks_ = 0, worlds_ = 0, weapons_ = 0, cuts_ = 0;
  Moving::View views_[2];
  std::chrono::steady_clock::time_point began_ = std::chrono::steady_clock::now();
  uint64_t began_ticks_ = __rdtsc();
};

TemporalListener* g_listener = nullptr;

void attach(const features::FeatureHost& host) {
  if (g_listener || !host.frame || !host.session || !features::feature_on("BF_FEATURES_TEMPORAL")) return;
  g_listener = new TemporalListener(host.frame, host.session, host.timer);
  host.frame->add(g_listener, features::kTellPresent);
}

void report(FILE* out) {
  if (g_listener) g_listener->report(out);
}

features::GameFeature g_feature{"temporal", &attach, &report};
[[maybe_unused]] const bool g_added = features::add_game_feature(g_feature);

}  // namespace

namespace bf::render::features::temporal {
bool gave_up() { return given_up.load(std::memory_order_relaxed); }
std::string failure() { return g_listener ? g_listener->error() : std::string(); }
Choice running() { return g_listener ? g_listener->asked() : Choice(); }
uint64_t ran() { return g_listener ? g_listener->ran() : 0; }
Opening open(const Choice& choice, const draw::RenderScale& view, const draw::RenderScale& picture,
             std::string* error) {
  if (!g_listener) {
    if (choice && error) *error = "the renderer's features are off";
    return choice ? Opening::kFailed : Opening::kReady;
  }
  return g_listener->open(choice, view, picture, error);
}
void settle() {
  if (g_listener) g_listener->settle();
}
void take(const Choice& choice) {
  if (g_listener) g_listener->take(choice);
}
}  // namespace bf::render::features::temporal
