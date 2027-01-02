// The post antialiasing in the game (task T-0211). aa_game.h says what it does.
#include "aa_game.h"

#include <cstdlib>
#include <string>

#if !(defined(BF_FEATURES_CHECK) && BF_FEATURES_CHECK)
#include <rex/cvar.h>
#endif

#include "../../../backend/pool.h"
#include "../../../draw/src/session.h"
#include "../../api/gpu_parts.h"
#include "../../game/frame.h"
#include "../aa.h"

namespace {

using bf::render::draw::HostSession;

namespace aa = bf::render::features::aa;
namespace features = bf::render::features;

// The method asked for, by its name.
std::string asked() {
  static const char* const text = std::getenv("BF_FEATURES_AA");
  if (text && *text) return *text == '0' ? "off" : text;
#if defined(BF_FEATURES_CHECK) && BF_FEATURES_CHECK
  return "off";
#else
  return rex::cvar::GetFlagByName("native_x_renderer_antialiasing");  // under the settings' lock: the menu writes it
#endif
}

// renderer.cpp, ExecuteResolve: a temporal upscaler's name.
bool temporal_name(const std::string& name) {
  return name == "dlaa" || name.rfind("dlss", 0) == 0 || name.rfind("fsr", 0) == 0 || name.rfind("xess", 0) == 0 ||
         name.rfind("taa", 0) == 0;
}

class AaListener final : public features::Listener {
 public:
  explicit AaListener(const bf::render::features::FeatureHost& host) : session_(host.session), parts_(host.timer) {
    // The pipelines are made while the program starts. A temporal upscaler says later whether it runs, and then none of
    // ours is needed.
    if (!temporal_name(asked())) ready();
  }

  // The Resolve of the finished scene (the frame's scene_copy point) comes next: its copy goes straight into the
  // picture that the passes read, instead of the texture, which saves one copy of the picture (aa.h, input). Not the
  // first time, when there is no texture to take the size from, and not when the session cannot (ResolveInto).
  void before_resolve(const features::ResolveOutcome& out) override {
    input_ = nullptr;
    into_.taken = nullptr;
    if (!out.points.scene_copy) {
      asked_for_ = false;
      return;
    }
    const bf::render::draw::ResolvedTexture* const texture = texture_of(out);
    if (texture) format_ = texture->format;
    asked_for_ = ready();
    if (!asked_for_ || !texture) return;
    input_ = aa_.input(texture->width, texture->height, texture->format);
    if (!input_) return;
    used_ = true;
    into_.image = input_->image;
    into_.view = input_->view;
    into_.format = input_->format;
    into_.width = input_->width;
    into_.height = input_->height;
    into_.use.layout = input_->layout;
    into_.use.stages = input_->stages;
    into_.use.access = input_->access;
    session_->resolve_into(&into_);
  }

  // ExecuteResolve: the scene caller, slice 0, a destination of the output size, the destination's host texture
  // antialiased. The settings were read before the Resolve: what was given out then must be used now.
  void scene_copy(const features::ResolveOutcome& out) override {
    ++scene_copies_;
    if (!asked_for_) return;
    asked_for_ = false;
    session_->resolve_into(nullptr);  // it was for this Resolve alone, also when the session recorded none
    bf::render::draw::ResolvedTexture* texture = texture_of(out);
    if (into_.taken) {
      texture = into_.taken;  // the one that waits for its picture
      input_->layout = into_.use.layout;
      input_->stages = into_.use.stages;
      input_->access = into_.use.access;
    }
    if (!texture) {
      ++no_texture_;
      return;
    }
    // The frame's command buffer with the render pass ended, as the session's own resolve and clear take it.
    const VkCommandBuffer cmd = session_->frame_commands();
    if (cmd == VK_NULL_HANDLE) return;
    aa::Image image;
    image.image = texture->image.handle;
    image.view = texture->slice0;
    image.format = texture->format;
    image.width = texture->width;
    image.height = texture->height;
    image.layout = texture->use.layout;
    image.stages = texture->use.stages;
    image.access = texture->use.access;
    {
      const bf::render::features::TimedPart part(parts_, cmd, bf::render::features::GpuPart::kAntialiasing);
      used_ = true;
      if (!(into_.taken ? aa_.apply_input(cmd, image) : aa_.apply(cmd, image))) return;
    }
    into_.taken = nullptr;
    // Where the passes left it, for the registry's next use of it (host_resolve.h resolved_use).
    texture->use.layout = image.layout;
    texture->use.stages = image.stages;
    texture->use.access = image.access;
    format_ = texture->format;
  }

  void present() override {
    used_ = false;
    if (made_) aa_.frame_end();
  }

  void set_temporal(bool running) { temporal_ = running; }

  void report(FILE* out) const {
    auto line = [&](const char* name, unsigned long long value) {
      std::fprintf(out, "feature aa\t%s\t%llu\n", name, value);
    };
    std::fprintf(out, "feature aa\tmethod\t%s\n", name_.c_str());
    line("on", on_);
    line("made", made_);
    line("smaa preset", setting_.smaa_preset);
    line("scene copies", scene_copies_);
    line("no texture", no_texture_);
    const aa::Antialiasing::Stats all = stats();
    line("applied", all.applied);
    line("without a copy of the picture", all.without_copy);
    line("skipped", all.skipped);
    line("texture sets made", all.sets_made);
    line("pipelines", all.pipelines);
    line("failed pipelines", all.failed_pipelines);
    line("changes", changes_);
    line("format", uint64_t(format_));
    if (!error_.empty()) std::fprintf(out, "feature aa\terror\t%s\n", error_.c_str());
  }

 private:
  // The scene copy's texture, or nullptr without one that can be antialiased. The passes write into its own image, so
  // that is what it shows from here on (draw/src/given.h).
  bf::render::draw::ResolvedTexture* texture_of(const features::ResolveOutcome& out) {
    bf::render::draw::ResolvedTexture* t = session_->resolved().find_newest(out.points.destination.address);
    return t && t->made && !t->cube && session_->settle(*t) && t->slice0 && t->image.handle ? t : nullptr;
  }

  // Whether the workers have made the pipelines of a method for the scene's picture.
  bool ahead(const std::string& name, const aa::Setting& setting) {
    if (setting.mode == aa::Mode::kOff) return true;
    bf::render::backend::Device& device = session_->device();
    bf::render::backend::Allocator& allocator = session_->allocator();
    return ahead_.ready(device, "antialiasing " + name + " " + std::to_string(int(format_)),
                        [&device, &allocator, setting, format = format_] {
                          aa::Antialiasing::rehearse(device, allocator, setting, format);
                        });
  }

  // The method asked for now, and its passes on the session's device, made when it changes. Until the workers have made
  // the pipelines of a new one, the last one goes on.
  bool ready() {
    if (!session_ || !session_->created()) return false;
    std::string name = asked();
    if (temporal_) name = "off";
    else if (temporal_name(name)) name = "smaa";
    if (name == name_ && format_ == made_for_) return on_ && made_;
    if (!ahead(name, aa::parse_setting(name))) return on_ && made_ && format_ == made_for_;
    // A frame may take more than one copy of its scene. Once the last method has worked in this one, its sets are in commands that
    // the calls' thread has still to play, and nothing may be freed under them: the change waits for the next frame.
    if (used_ && name != name_) return on_ && made_ && format_ == made_for_;
    made_for_ = format_;
    if (name == name_) return on_ && made_;
    // So the passes of the last method are in frames that are submitted: a change is rare, and the GPU is waited for.
    if (made_) {
      bf::render::backend::Queue& queue = session_->device().graphics;
      queue.wait(queue.mark());
      before_ = stats();
      aa_.destroy();
      ++changes_;
    }
    name_ = name;
    setting_ = aa::parse_setting(name_);
    on_ = setting_.mode != aa::Mode::kOff;
    error_.clear();
    made_ = on_ && aa_.create(session_->device(), session_->allocator(), setting_, &error_);
    return on_ && made_;
  }

  // Of every method so far: destroy() clears the passes' own.
  aa::Antialiasing::Stats stats() const {
    aa::Antialiasing::Stats s = before_;
    const aa::Antialiasing::Stats& now = aa_.stats();
    s.applied += now.applied, s.skipped += now.skipped, s.sets_made += now.sets_made;
    s.without_copy += now.without_copy;
    s.pipelines += now.pipelines, s.failed_pipelines += now.failed_pipelines;
    return s;
  }

  HostSession* session_;
  bf::render::features::PartTimer* parts_;
  bool on_ = false, made_ = false, temporal_ = false;
  bool used_ = false;  // the method's passes are in the commands of this frame
  std::string name_ = "off", error_;
  aa::Setting setting_;
  aa::Antialiasing aa_;
  aa::Antialiasing::Stats before_;
  // From before the scene's Resolve to after it: whether a method runs, the picture its passes read, and the same for
  // the session.
  bool asked_for_ = false;
  aa::Image* input_ = nullptr;
  bf::render::draw::ResolveInto into_;
  uint64_t scene_copies_ = 0, no_texture_ = 0, changes_ = 0;
  // Of the scene's picture. The game draws it in half floats, so that is what the start prepares for.
  VkFormat format_ = VK_FORMAT_R16G16B16A16_SFLOAT;
  VkFormat made_for_ = VK_FORMAT_UNDEFINED;  // the format that the pipelines were made ahead for
  bf::render::backend::Ahead ahead_;
};

// Made once and never freed: the session it draws with lives to the end of the process.
AaListener* g_listener = nullptr;

// In the glue's list of features (frame.h, task T-0221): this file is linked as an object, and the glue attaches
// it when it makes its frame.
bf::render::features::GameFeature g_feature{"aa", &bf_features_aa_attach, &bf_features_aa_report};
[[maybe_unused]] const bool g_added = bf::render::features::add_game_feature(g_feature);

}  // namespace

void bf_features_aa_attach(const bf::render::features::FeatureHost& host) {
  if (g_listener || !host.frame) return;
  g_listener = new AaListener(host);
  host.frame->add(g_listener, bf::render::features::kTellResolve | bf::render::features::kTellPresent);
}

void bf_features_aa_set_temporal(bool running) {
  if (g_listener) g_listener->set_temporal(running);
}

void bf_features_aa_report(FILE* out) {
  if (g_listener) g_listener->report(out);
}
