// The HUD in the game (hud_game.h). When a draw is one of the HUD's follows NativeXRenderer 0.4.8.12 (renderer.cpp,
// ExecuteDraw; MIT, Copyright (c) 2026 Gustavo Garcia): after the composite of a frame with a 3D view, and every draw of
// a frame that has none, nor the frame before it.
#include "../../../../platform/screens/row.h"
#include "hud_game.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>

#include <rex/cvar.h>

#include "../../../draw/src/session.h"
#include "../../api/api.h"
#include "../../api/feature_switch.h"
#include "../../game/frame.h"
#include "../comfort.h"
#include "../crosshair.h"
#include "../hud_place.h"

REXCVAR_DECLARE(double, native_x_renderer_hud_scale);  // port/renderer/features/api/settings.cpp
REXCVAR_DECLARE(double, native_x_renderer_minimap_scale);

namespace {

namespace api = bf::render::api;
namespace features = bf::render::features;
namespace hud = bf::render::features::hud;
using bf::render::draw::DrawEdit;
using bf::render::draw::DrawHookInfo;
using bf::render::draw::GuestSurface;
using bf::render::draw::HostSession;

constexpr uint32_t kOwnVertices = 31;  // the fetch slot of the vertex streams 0 to 2

// The vertices the game sent with a draw. The library's packets of such a draw point stream 0 at them and mark the
// streams 1 and 2 as not there: 1, 0, 1, 0. A draw from vertex buffers has other words for stream 1 (0, 0 when it is
// not set). NativeXRenderer copies them at the call; a draw with indices of its own has a second copy and is not read.
bool own_vertices(const DrawHookInfo& draw, hud::Draw& out) {
  const uint32_t initiator = draw.call->part.draw.initiator;
  if (((initiator >> 6) & 3) == 0 || !draw.fetch || !draw.memory.data) return false;
  const uint32_t* words = draw.fetch[kOwnVertices];
  if (words[0] != 1 || words[1] != 0 || words[2] != 1 || words[3] != 0 || (words[4] & 3) != 3) return false;
  const uint32_t size = ((words[5] >> 2) & 0xFFFFFF) * 4;
  const uint64_t at = words[4] & 0x1FFFFFFCu;
  if (!size || size > (1u << 20) || at + size > draw.memory.size) return false;
  out.vertices = draw.memory.data + at;
  out.size = size;
  return true;
}

// The first texture the pixel shader samples.
void sheet_of(const DrawHookInfo& draw, hud::Draw& out) {
  if (!draw.stages[1] || draw.stages[1]->textures.empty() || !draw.fetch) return;
  uint32_t first = 31;
  for (const auto& t : draw.stages[1]->textures) first = std::min(first, t.fetch_constant & 31);
  const uint32_t* words = draw.fetch[first];
  out.sheet_width = (words[2] & 0x1FFF) + 1;
  out.sheet_height = ((words[2] >> 13) & 0x1FFF) + 1;
  out.sheet_format = words[1] & 0x3F;
}

bool find_marker(double x, double y, double radius, double* marker_x, bool newest) {
  return api::NearHudMarker(x, y, radius, marker_x, nullptr, newest);
}

VkViewport on_host(const hud::HostView& v, const VkViewport& was) {
  // DiligentCore's flip, as every viewport of the draw path: y at the bottom, a negative height.
  return {v.x, v.y + v.height, v.width, -v.height, was.minDepth, was.maxDepth};
}
VkRect2D on_host(const hud::HostRect& r) {
  return {{r.left, r.top}, {uint32_t(r.right - r.left), uint32_t(r.bottom - r.top)}};
}

class HudGame final : public features::Listener, public bf::render::draw::DrawHook {
 public:
  HudGame(HostSession* session, features::Frame* frame) : session_(session), frame_(frame) {
    read_settings();
    session_->draws().add_hook(this);
    frame_->add(this, asked_);
  }

  // Listener: which part of the frame it is.
  void scene_copy(const features::ResolveOutcome&) override {
    copied_ = true;
    set_phase(false);
  }
  void composite(const features::DrawInfo&, const features::DrawPoints&) override {
    hide_crosshair_ = api::crosshair_hidden();
    set_phase(true);
  }
  void present() override {
    placer_.end_frame(api::GameMenuRecently());
    read_settings();
    target_surface_ = GuestSurface();
    const bool flat = !copied_;  // no 3D view in this frame: the next is a menu's too until it copies a scene
    copied_ = false;
    const bool hidden = api::crosshair_hidden();
    hide_crosshair_ = flat && hidden;
    set_phase(flat);
    ask(settings_.box || settings_.scaled() || hidden);
    ++frames_;
  }

  // DrawHook.
  uint32_t calls() const override { return hooked_ ? bf::render::draw::kHookBefore : 0; }
  void before(const DrawHookInfo& draw, DrawEdit& edit) override;

  void report(FILE* out) const {
    const auto line = [&](const char* name, uint64_t value) {
      std::fprintf(out, "feature hud\t%s\t%llu\n", name, (unsigned long long)value);
    };
    const hud::Placer::Counts& c = placer_.counts();
    line("frames", frames_);
    line("draws placed", c.draws);
    line("stretched", c.stretched);
    line("at the left", c.left);
    line("at the right", c.right);
    line("in the middle", c.middle);
    line("on a place of the world", c.markers);
    line("not known", c.unknown);
    line("menu frames", c.menu_frames);
    line("crosshair sheet draws", sheet_draws_);
    line("crosshairs left out", crosshairs_);
    line("hit markers kept", hit_markers_);
    line("sheet draws from buffers", sheet_buffers_);
  }

 private:
  void read_settings() {
    settings_.box = api::AspectFactor() != 1.0;
    settings_.tall = api::AspectFactor() < 0.7;  // narrower than 5:4, which no screen of a player's is
    settings_.hud_scale = float(std::clamp(REXCVAR_GET(native_x_renderer_hud_scale), 50.0, 100.0) / 100.0);
    settings_.minimap_scale = float(std::clamp(REXCVAR_GET(native_x_renderer_minimap_scale), 50.0, 150.0) / 100.0);
    if (const float lift = api::HudLift(); lift > 1.0f) settings_.hud_scale *= lift, settings_.minimap_scale *= lift;
    // Texts are read under the settings' lock: the menu writes them.
    if (settings_.box || settings_.scaled()) {
      settings_.edges = rex::cvar::GetFlagByName("native_x_renderer_hud_layout") == "edges" && !bf::screens::spread();
      // (Over several monitors the edges would be on the outer ones: the box is on the monitor in the middle.)
    }
    api::set_hud_fit(settings_.box && settings_.tall && settings_.edges, settings_.hud_scale);
    const std::string flashes = rex::cvar::GetFlagByName("native_x_renderer_reduce_flashes");
    api::set_flash_level(flashes == "minimal" ? 2 : flashes == "reduced" ? 1 : 0);
  }

  // The calls of the frames to come. With nothing to place or to leave out only the scene's copy is of use, which is
  // seen without the draws. So a crosshair is left out from the frame after the one in which Reborn asks for it.
  void ask(bool draws) {
    const uint32_t calls = features::kTellResolve | features::kTellPresent | (draws ? features::kTellDraw : 0u);
    if (calls != asked_) frame_->want(this, asked_ = calls);
  }

  // `hud`: the draws from here on are the HUD's.
  void set_phase(bool hud) {
    const bool hooked = hud && (settings_.box || settings_.scaled() || hide_crosshair_);
    if (hooked == hooked_) return;
    hooked_ = hooked;
    session_->draws().hooks_changed();
  }

  // The scale of the picture a draw goes to. A HUD's draws go to one target, a few hundred in a row.
  bool target_of(const GuestSurface& color, hud::Target& out) {
    if (color.object != target_surface_.object || color.info != target_surface_.info ||
        color.surface_info != target_surface_.surface_info || color.width != target_surface_.width ||
        color.height != target_surface_.height) {
      const bf::render::draw::Target* target = session_->targets().get(color);
      if (!target) return false;
      target_surface_ = color;
      target_ = {target->guest_width, target->guest_height, target->scale.x, target->scale.y};
    }
    out = target_;
    return true;
  }

  bool leave_out(const DrawHookInfo& draw, const hud::Draw& d);

  HostSession* session_;
  features::Frame* frame_;
  uint32_t asked_ = features::kTellResolve | features::kTellDraw | features::kTellPresent;
  hud::Settings settings_;
  hud::Placer placer_{&find_marker};
  bool copied_ = true;  // a scene was copied in this frame. The first frame counts as after one
  bool hooked_ = false, hide_crosshair_ = false;
  GuestSurface target_surface_;
  hud::Target target_;
  uint64_t frames_ = 0, sheet_draws_ = 0, crosshairs_ = 0, hit_markers_ = 0, sheet_buffers_ = 0;
};

bool HudGame::leave_out(const DrawHookInfo& draw, const hud::Draw& d) {
  if (!hud::is_crosshair_sheet(d.sheet_width, d.sheet_height, d.sheet_format)) return false;
  ++sheet_draws_;
  if (!d.vertices) ++sheet_buffers_;
  const uint32_t stride = d.vertices && d.count ? d.size / d.count / 4 : 0;
  if (hud::is_hit_marker(d.vertices, d.size, stride, d.count, d.registers)) {
    ++hit_markers_;
    return false;
  }
  ++crosshairs_;
  return true;
}

void HudGame::before(const DrawHookInfo& draw, DrawEdit& edit) {
  const bool placed = settings_.box || settings_.scaled();
  const GuestSurface& color = draw.call->surfaces[0];
  const features::FrameProfile& profile = features::bf1943_profile();
  if (!color || color.width != profile.output_width || color.height != profile.output_height) return;
  hud::Draw d;
  d.vertex_hash = draw.call->vertex_hash;
  d.count = draw.call->part.draw.initiator >> 16;
  if (draw.vertex_analysis) {
    d.registers = reinterpret_cast<const float*>(draw.call->state->sent.constants.data());
    std::memcpy(d.float_bitmap, draw.vertex_analysis->float_bitmap, sizeof(d.float_bitmap));
  }
  own_vertices(draw, d);
  if (draw.last->pixel_shader) sheet_of(draw, d);
  if (hide_crosshair_ && !draw.last->fixed.state.depth_test && leave_out(draw, d)) {
    edit.scissor.extent = {0, 0};
    return;
  }
  hud::Target target;
  if (!placed || !target_of(color, target)) return;
  if (!settings_.scaled() && target.scale_x == target.scale_y) return;
  const hud::Place place = placer_.place(d, settings_);
  const auto& view = draw.last->viewport;
  const auto& cut = draw.last->scissor;
  const hud::Placed at = hud::place_on(
      target, {view.xy_offset[0], view.xy_offset[1], view.xy_extent[0], view.xy_extent[1]},
      {cut.offset[0], cut.offset[1], cut.extent[0], cut.extent[1]}, place, settings_, placer_.menu());
  const VkViewport was = edit.viewport;
  edit.viewport = on_host(at.viewport, was);
  edit.scissor = on_host(at.scissor);
  for (uint32_t i = 0; i < at.bar_count && edit.more_count < 4; ++i) {
    edit.more[edit.more_count++] = {on_host(at.bars_viewport, was), on_host(at.bars[i])};
  }
}

// What the player asks of the picture's comfort: the level is read_settings', the colours are Reborn's (SetColorFilter).
hud::Comfort::Wish comfort_wish() {
  hud::Comfort::Wish wish;
  wish.level = api::FlashLevel();
  wish.colour = api::colour_filter(wish.matrix);
  return wish;
}

// Made once and never freed: the session it draws with lives to the end of the process.
HudGame* g_hud = nullptr;
hud::Comfort* g_comfort = nullptr;

features::GameFeature g_feature{"hud", &bf_features_hud_attach, &bf_features_hud_report};
[[maybe_unused]] const bool g_added = features::add_game_feature(g_feature);

}  // namespace

void bf_features_hud_attach(const bf::render::features::FeatureHost& host) {
  if (g_hud || !host.frame || !host.session || !host.session->created()) return;
  if (!features::feature_on("BF_FEATURES_HUD")) return;
  g_hud = new HudGame(host.session, host.frame);
}

void bf_features_hud_report(FILE* out) {
  if (g_hud) g_hud->report(out);
  if (g_comfort) {
    const hud::Comfort::Stats& s = g_comfort->stats();
    std::fprintf(out, "feature hud\tcomfort pictures\t%llu\tflashes measured\t%llu\tstarted again\t%llu\tfailures\t%llu\n",
                 (unsigned long long)s.pictures, (unsigned long long)s.measured, (unsigned long long)s.started_again,
                 (unsigned long long)s.failures);
  }
}

bf::render::present::PictureFilter* bf_features_hud_picture_filter() {
  if (!g_comfort && features::feature_on("BF_FEATURES_HUD")) g_comfort = new hud::Comfort(&comfort_wish);
  return g_comfort;
}
