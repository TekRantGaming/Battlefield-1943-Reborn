// See shadows_glue.h (task T-0223). Called under the glue's lock, on the game's thread.
#include "shadows_glue.h"

#include <cstdio>
#include <cstdlib>
#include <string>

#include <rex/cvar.h>

#include "../../../draw/src/session.h"
#include "../../../draw/src/soft_shadows.h"
#include "../../api/feature_switch.h"

namespace {

using bf::render::draw::HostSession;
using bf::render::draw::SoftShadowMode;
namespace draw = bf::render::draw;
namespace features = bf::render::features;

const char* env(const char* name) {
  const char* v = std::getenv(name);
  return v && *v ? v : nullptr;
}

// A setting's text as Reborn's registry gives it, or the environment's stand in.
std::string setting(const char* cvar, const char* stand_in) {
  if (const char* v = env(stand_in)) return v;
  return rex::cvar::GetFlagByName(cvar);
}

class ShadowsListener final : public features::Listener {
 public:
  explicit ShadowsListener(HostSession* session) : session_(session) {
    read_scale();
    read_soft();
  }

  void present() override {
    ++frames_;
    read_scale();
    read_soft();
  }

  void report(FILE* out) const;

 private:
  void read_scale() {
    if (!session_ || !session_->created()) return;
    const std::string asked = setting("native_x_renderer_shadow_scale", "BF_FEATURES_SHADOWS_SCALE");
    if (scale_read_ && asked == asked_text_) return;
    if (scale_read_) ++scale_changes_;
    scale_read_ = true;
    asked_text_ = asked;
    asked_ = asked.empty() ? 0.0 : std::strtod(asked.c_str(), nullptr);
    scale_ = session_->set_shadow_scale(asked_);
  }

  void read_soft() {
    if (!session_ || !session_->created()) return;
    mode_text_ = setting("native_x_renderer_soft_shadows", "BF_FEATURES_SHADOWS_SOFT");
    const SoftShadowMode mode = draw::soft_shadow_mode(mode_text_.c_str());
    // A bool: Reborn's registry gives "true" or "false".
    const std::string alpha = rex::cvar::GetFlagByName("native_x_renderer_soft_shadows_alpha_tested");
    alpha_tested_ = alpha != "false" && alpha != "0";
    if (mode != session_->soft_shadows().mode()) ++mode_changes_;
    session_->set_soft_shadows(mode);
    session_->set_soft_shadows_alpha_tested(alpha_tested_);
  }

  HostSession* session_;
  std::string asked_text_, mode_text_;
  double asked_ = 0.0;
  float scale_ = 0.0f;
  bool alpha_tested_ = true, scale_read_ = false;
  unsigned long long frames_ = 0, mode_changes_ = 0, scale_changes_ = 0;
};

void ShadowsListener::report(FILE* out) const {
  std::fprintf(out, "feature shadows\tasked\t%s (%.6f)\n", asked_text_.c_str(), asked_);
  std::fprintf(out, "feature shadows\tscale\t%.6f, %llu changes\n", double(scale_), scale_changes_);
  if (!session_ || !session_->created()) {
    std::fprintf(out, "feature shadows\tsession\tnone\n");
    return;
  }
  std::fprintf(out, "feature shadows\tshadow maps\t%llu\n", (unsigned long long)session_->targets().shadow_maps());
  const draw::SoftShadows& soft = session_->soft_shadows();
  std::fprintf(out, "feature shadows\tsoft\t%s (setting \"%s\"), alpha tested %d, fetch constant %u, %llu changes\n",
               draw::soft_shadow_mode_name(soft.mode()), mode_text_.c_str(), int(alpha_tested_),
               soft.fetch_constant(), mode_changes_);
  std::fprintf(out, "feature shadows\tsoft stats\t%llu frames, %llu cascades taken, %llu maps noted, %llu updates\n",
               frames_, (unsigned long long)soft.stats().taken, (unsigned long long)soft.stats().noted,
               (unsigned long long)soft.stats().updates);
  const float(*v)[4] = soft.values();
  for (int i = 0; i < 4; ++i) {
    std::fprintf(out, "feature shadows\tsoft row %d\t%.9g %.9g %.9g %.9g\n", i, double(v[i][0]), double(v[i][1]),
                 double(v[i][2]), double(v[i][3]));
  }
}

ShadowsListener* g_listener = nullptr;

void shadows_attach(const features::FeatureHost& host) {
  if (g_listener || !host.frame) return;
  if (!features::feature_on("BF_FEATURES_SHADOWS")) return;
  g_listener = new ShadowsListener(host.session);
  host.frame->add(g_listener, features::kTellPresent);
}

void shadows_report(FILE* out) {
  if (g_listener)
    g_listener->report(out);
  else
    std::fprintf(out, "feature shadows\ton\t0\n");
}

features::GameFeature g_feature{"shadows", &shadows_attach, &shadows_report};
[[maybe_unused]] const bool g_added = features::add_game_feature(g_feature);

}  // namespace

namespace bf::render::features::shadows {

GameFeature& game_feature() { return g_feature; }

}  // namespace bf::render::features::shadows
