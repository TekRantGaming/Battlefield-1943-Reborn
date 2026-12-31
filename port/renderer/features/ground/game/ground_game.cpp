// The marks on the ground in the game (ground_game.h). What the two passes are handed, and when, follows NativeXRenderer
// 0.4.8.12 (renderer.cpp, ApplyOpaqueEffects; MIT, Copyright (c) 2026 Gustavo Garcia).
#include "ground_game.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <rex/cvar.h>

#include "../../../draw/src/session.h"
#include "../../api/api.h"
#include "../../api/feature_switch.h"
#include "../../game/frame.h"
#include "../../sky/sky.h"
#include "../../weather/game/scene_textures.h"
#include "../../weather/game/scene_view.h"
#include "../../weather/game/world.h"
#include "../decal.h"
#include "../rings.h"
#include "../sign.h"

REXCVAR_DECLARE(double, native_x_renderer_sun_azimuth);  // port/renderer/features/api/settings.cpp

namespace {

namespace api = bf::render::api;
namespace draw = bf::render::draw;
namespace features = bf::render::features;
namespace gfx = bf::render::gfx;
namespace ground = bf::render::features::ground;
namespace weather = bf::render::weather;

ground::Terrain terrain_of(const weather::SceneTerrain& from) {
  ground::Terrain out;
  std::copy(from.scale, from.scale + 4, out.scale);
  std::copy(from.offset, from.offset + 4, out.offset);
  std::copy(from.uv, from.uv + 4, out.uv);
  out.height_size = from.height_size;
  out.depth_compare = from.depth_compare;
  out.part_count = uint32_t(std::min<size_t>(from.partition_count, std::size(out.parts)));
  for (uint32_t p = 0; p < out.part_count; ++p) {
    const weather::SceneCamera& camera = from.partitions[p];
    ground::Terrain::Part& part = out.parts[p];
    std::memcpy(part.wvp, camera.wvp, sizeof(part.wvp));
    std::copy(camera.ndc_scale, camera.ndc_scale + 3, part.ndc_scale);
    std::copy(camera.ndc_offset, camera.ndc_offset + 3, part.ndc_offset);
    part.viewport = camera.viewport;
    part.scissor = camera.scissor;
  }
  return out;
}

class GroundGame final : public features::Listener, public draw::HostSession::SubmitListener {
 public:
  GroundGame(draw::HostSession* session, features::Frame* frame) : session_(session), frame_(frame) {
    frame_->add(this, features::kTellPresent);
  }

  bool draw_start(const features::DrawStart& start) override {
    if (on_ && start.call) call_frame_ = start.call->frame;
    return true;
  }
  void drawn(const features::DrawInfo& info, const features::DrawPoints& points) override {
    if (on_) scene_.drawn(info, points);
  }
  void stage(features::Stage stage, const features::StageInfo&) override {
    if (!on_) return;
    if (stage == features::Stage::kGroundDecals && !decals_.empty()) draw_mark(Mark::kDrawing);
    if (stage == features::Stage::kGroundRings && !rings_.empty()) draw_mark(Mark::kRings);
    if (stage == features::Stage::kGroundRings && sign_.any()) draw_mark(Mark::kSign);  // what stands in the world is drawn by now
    if (stage == features::Stage::kOpaqueEnd) scene_.reset_terrain();
    if (stage == features::Stage::kViewEnd) scene_.view_end();
  }
  // The frame ends: what the next one has on its ground.
  void present() override {
    if (on_) scene_.present();
    if (const uint32_t version = api::set_versions().ground_decal; version != decal_version_) {
      decal_version_ = version;
      decals_.clear();
      const auto add = [this](api::GroundDecalSet drawing) {
        auto one = std::make_unique<ground::Decal>();
        one->set(std::move(drawing));
        if (one->any()) decals_.push_back(std::move(one));
      };
      add(api::ground_decal());
      for (api::GroundDecalSet& more : api::more_ground_decals()) add(std::move(more));
    }
    if (api::sign_version() != sign_version_) sign_.set(api::sign(&sign_version_));
    rings_ = api::ground_rings();
    const bool on = (!decals_.empty() || !rings_.empty() || sign_.any()) && ready() && made();
    if (on != on_) {
      frame_->want(this, on ? features::kTellStage | features::kTellDrawStart | features::kTellDrawn | features::kTellPresent
                            : features::kTellPresent);
    }
    on_ = on;
  }
  void submitted(uint64_t point) override {
    device_.submitted(point);
    device_.collect();
  }

  void report(FILE* out) const {
    std::fprintf(out, "feature ground\ton\t%d\tdrawings\t%zu\trings\t%zu\n", int(on_), decals_.size(), rings_.size());
    std::fprintf(out, "feature ground\tdrawings drawn\t%llu\trings drawn\t%llu\tfar away\t%llu\tno terrain\t%llu\n",
                 (unsigned long long)drawings_, (unsigned long long)rings_drawn_, (unsigned long long)far_,
                 (unsigned long long)no_terrain_);
    if (signs_) std::fprintf(out, "feature ground\tsigns drawn\t%llu\n", (unsigned long long)signs_);
    std::fprintf(out, "feature ground\tcpu ms\t%.3f\n", cpu_ms_);
  }

 private:
  bool ready() {
    if (tried_) return ready_;
    tried_ = true;
    device_.create(session_->device(), session_->allocator(), session_->device().graphics);
    session_->add_submit_listener(this);
    return ready_ = true;
  }

  // Whether the workers have made the pipelines of both. They are asked for when the game first gives a mark: it gives the
  // drawing with the level, before anybody stands on that beach, and a ring when a flag falls. No frame waits for them:
  // until they are there Reborn paints the rings over the picture itself (its ctf_ui.cpp). The game's scene is half floats
  // and its depth reversed floats on every card.
  bool made() {
    const ground::Into into{gfx::TEX_FORMAT_RGBA16_FLOAT, gfx::TEX_FORMAT_D32_FLOAT_S8X24_UINT,
                            session_->targets().msaa().samples, uint8_t(gfx::COMPARISON_FUNC_GREATER_EQUAL)};
    const bool sign = sign_.any();
    return ahead_.ready(session_->device(), "the marks on the ground, samples " + std::to_string(into.samples) + (sign ? ", a sign" : ""),
                        [this, into, sign] {
                          ground::Decal::rehearse(device_, into);
                          ground::Rings::rehearse(device_, into);
                          if (sign) ground::Sign::rehearse(device_, into);
                        });
  }

  // A drawing is transparent from its fade's end on: farther from it than that nothing of it is drawn.
  bool drawing_far(const ground::Decal& decal, const weather::SceneTerrain& terrain) {
    float eye[3];
    if (!ground::eye_of(terrain.wvp, eye)) return false;
    const ground::Decal::Reach& reach = decal.reach();
    return std::hypot(eye[0] - reach.middle[0], eye[2] - reach.middle[1]) - reach.radius > reach.fade_to;
  }

  enum class Mark { kDrawing, kRings, kSign };
  void draw_mark(Mark mark) {
    const bool drawing = mark == Mark::kDrawing, depth_tested = mark != Mark::kRings;
    const weather::SceneTerrain& terrain = scene_.terrain();
    if (!terrain.valid || !terrain.partition_count || !scene_.color() || !scene_.depth()) {
      ++no_terrain_;
      return;
    }
    std::vector<ground::Decal*> near;
    if (drawing) {
      for (const auto& decal : decals_) {
        if (!drawing_far(*decal, terrain)) near.push_back(decal.get());
      }
      if (near.empty()) {
        ++far_;
        return;
      }
    }
    const auto start = std::chrono::steady_clock::now();
    draw::Target* const color = session_->targets().get(*scene_.color());
    draw::Target* const depth = session_->targets().get(*scene_.depth());
    if (!color || !depth) return;
    // With host MSAA they go into the samples, as the game's draws do and as NativeXRenderer draws them. The rings read
    // the depth in their shader, one sample of it.
    const bool samples = color->msaa && (!depth_tested || (depth->msaa && depth->msaa_samples == color->msaa_samples));
    const bool depth_samples = samples && depth_tested;
    if (!depth_samples) session_->target_read(depth);
    if (!samples) session_->target_write(color);
    const VkCommandBuffer cmd = session_->frame_commands();
    if (!cmd) return;
    if (samples) session_->targets().msaa_draw_view(cmd, color, true, true);
    if (depth_samples) session_->targets().msaa_draw_view(cmd, depth, true, false);
    context_.begin(cmd);
    ground::Scene scene;
    const ground::Terrain own = terrain_of(terrain);
    scene.terrain = &own;
    if (terrain.height.view && terrain.height_size) {
      scene.height = height_.take(device_, terrain.height, terrain.height_size, "the terrain's heights");
    }
    scene.height_decode = weather::height_decode(terrain);
    const api::WorldState world = api::CurrentWorldState();
    const weather::SkyLight light = weather::SkyLightUnderClouds(world.hour, world.weather);
    std::copy(light.key, light.key + 3, scene.light.key);
    std::copy(light.sky, light.sky + 3, scene.light.sky);
    scene.light.sun_elevation = light.sun_elevation;
    scene.light.sun_turn = light.sun_turn;
    scene.noon_azimuth = weather::noon_azimuth(scene_.light(), REXCVAR_GET(native_x_renderer_sun_azimuth));
    bool shadowed = false;
    if (drawing) {
      const draw::HostDraws::ShadowView& shadows = session_->draws().shadow_view();
      if (shadows.view && shadows.texture && shadows.frame == call_frame_) {
        if (gfx::ITexture* map = shadow_.take(device_, *shadows.texture, shadows.view, shadows.packed, "the shadow map")) {
          scene.shadow = map->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE);
          scene.cascades = session_->draws().soft_shadows().cascades();
          shadowed = true;
        }
      }
    }
    weather::TargetTexture& color_texture = samples ? color_samples_ : color_;
    weather::TargetTexture& depth_texture = depth_samples ? depth_samples_ : depth_;
    scene.color = color_texture.take(device_, *color, "the scene's colour", samples);
    scene.depth = depth_texture.take(device_, *depth, "the scene's depth", depth_samples);
    const bool done = scene.color && scene.depth &&
                      (drawing               ? draw_all(near, scene)
                       : mark == Mark::kSign ? sign_.draw(device_, context_, scene)
                                             : rings_pass_.draw(device_, context_, scene, rings_));
    context_.end();
    color_texture.give_back();
    depth_texture.give_back();
    if (shadowed) shadow_.give_back();
    if (done && drawing) ++drawings_;
    if (done && mark == Mark::kSign) ++signs_;
    if (done && mark == Mark::kRings) {
      ++rings_drawn_;
      api::note_ground_rings_drawn();
    }
    cpu_ms_ += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  }

  bool draw_all(const std::vector<ground::Decal*>& drawings, const ground::Scene& scene) {
    bool any = false;
    for (ground::Decal* decal : drawings) any |= decal->draw(device_, context_, scene);
    return any;
  }

  draw::HostSession* session_;
  features::Frame* frame_;
  bool on_ = false, tried_ = false, ready_ = false;
  uint64_t call_frame_ = 0;  // DrawCall::frame of the last draw
  uint32_t decal_version_ = 0;
  std::vector<api::GroundRing> rings_;

  gfx::IRenderDevice device_;
  gfx::IDeviceContext context_{device_};
  bf::render::backend::Ahead ahead_;  // of the pipelines
  weather::SceneView scene_;
  weather::TargetTexture color_, depth_, color_samples_, depth_samples_;
  weather::ResolvedView shadow_;
  weather::GameTexture height_;
  std::vector<std::unique_ptr<ground::Decal>> decals_;
  ground::Rings rings_pass_;
  ground::Sign sign_;
  uint32_t sign_version_ = 0;

  uint64_t drawings_ = 0, rings_drawn_ = 0, signs_ = 0, far_ = 0, no_terrain_ = 0;
  double cpu_ms_ = 0.0;
};

// Made once and never freed: the session it draws with lives to the end of the process.
GroundGame* g_ground = nullptr;

features::GameFeature g_feature{"ground", &bf_features_ground_attach, &bf_features_ground_report};
[[maybe_unused]] const bool g_added = features::add_game_feature(g_feature);

}  // namespace

void bf_features_ground_attach(const bf::render::features::FeatureHost& host) {
  if (g_ground || !host.frame || !host.session || !host.session->created()) return;
  if (!features::feature_on("BF_FEATURES_GROUND")) return;
  g_ground = new GroundGame(host.session, host.frame);
}

void bf_features_ground_report(FILE* out) {
  if (g_ground) g_ground->report(out);
}
