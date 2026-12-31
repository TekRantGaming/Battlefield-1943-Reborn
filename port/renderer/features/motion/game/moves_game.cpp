// The draws that are moved in the view, in the game (moves_game.h).
#include "moves_game.h"

#include <cstdio>
#include <utility>

#include "../../../draw/src/session.h"
#include "../../api/api.h"
#include "../../api/feature_switch.h"
#include "../../game/frame.h"

namespace {

namespace api = bf::render::api;
namespace draw = bf::render::draw;
namespace features = bf::render::features;
namespace motion = bf::render::features::motion;

class MovesGame final : public features::Listener, public draw::DrawHook {
 public:
  MovesGame(draw::HostSession* session, features::Frame* frame) : session_(session) {
    frame->add(this, features::kTellPresent);
  }

  // Listener. Whether the draws of the next frame are looked at. A move begins with nothing (Reborn eases it in), so the
  // frame in which it is asked for first loses nothing.
  void present() override {
    given_ = motion::MovedDraw();
    const uint32_t told = api::view_moves_told();
    if (told == told_ && !hooked_) return;
    take(told);
    if (moves_.any() == hooked_) return;
    hooked_ = moves_.any();
    if (hooked_) session_->draws().add_hook(this);
    else session_->draws().remove_hook(this);
  }

  // DrawHook. NativeXRenderer takes the move that holds when it comes to the draw, so a newer one is taken here too.
  uint32_t calls() const override { return draw::kHookConstants; }
  bool changes_constants(const draw::DrawHookInfo& info, uint32_t stage, uint64_t hash) override {
    if (stage) return false;
    if (next_.moved() && next_hash_ == hash) return true;  // asked again, right before `constants`
    given_ = next_ = motion::MovedDraw();
    if (!info.call || !info.call->state || !info.vertex_analysis) return false;
    const uint32_t told = api::view_moves_told();
    if (told != told_) take(told);
    ++looked_;
    next_hash_ = hash;
    return moves_.look(hash, reinterpret_cast<const float*>(info.call->state->sent.constants.data()),
                       info.vertex_analysis->float_bitmap, next_);
  }
  void constants(const draw::DrawHookInfo&, draw::DrawConstants& c) override {
    given_ = std::exchange(next_, motion::MovedDraw());
    motion::put_moved(given_, c);
    ++moved_;
  }

  const motion::MovedDraw* last() const { return given_.moved() ? &given_ : nullptr; }

  void report(FILE* out) const {
    std::fprintf(out, "feature moves\tdraws looked at\t%llu\n", (unsigned long long)looked_);
    std::fprintf(out, "feature moves\tdraws moved\t%llu\n", (unsigned long long)moved_);
  }

 private:
  void take(uint32_t told) {
    told_ = told;
    const api::WeaponMove weapon = api::weapon_layer_move();
    moves_.set_weapon(weapon.on ? weapon.move : nullptr, weapon.py);
    moves_.clear_cameras();
    for (const api::CameraMove& c : api::attached_camera_moves()) {
      if (c.age <= 0.5) moves_.add_camera(c.position, c.placed, c.move);
    }
  }

  draw::HostSession* session_;
  motion::ViewMoves moves_;
  bool hooked_ = false;
  uint32_t told_ = 0;                 // api::view_moves_told at the last take
  motion::MovedDraw next_, given_;    // found for the draw that is asked about; put into the one recorded last
  uint64_t next_hash_ = 0;
  uint64_t looked_ = 0, moved_ = 0;
};

// Made once and never freed: the session it draws with lives to the end of the process.
MovesGame* g_moves = nullptr;

void attach(const features::FeatureHost& host) {
  if (g_moves || !host.frame || !host.session || !host.session->created()) return;
  if (features::feature_on("BF_FEATURES_MOVES")) g_moves = new MovesGame(host.session, host.frame);
}

void report(FILE* out) {
  if (g_moves) g_moves->report(out);
}

features::GameFeature g_feature{"moves", &attach, &report};
[[maybe_unused]] const bool g_added = features::add_game_feature(g_feature);

}  // namespace

const bf::render::features::motion::MovedDraw* bf_features_moves_last() { return g_moves ? g_moves->last() : nullptr; }
