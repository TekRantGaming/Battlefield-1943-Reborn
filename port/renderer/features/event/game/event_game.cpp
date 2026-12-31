// The Christmas event's drawing in the game's frame (docs/r2d/event.md): where NativeXRenderer 0.4.8.12's renderer.cpp
// drew it, on our own features' points. With the event off only present() is asked for, once a frame.
#include "event_game.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>

#include <rex/cvar.h>

#include "../../../draw/src/session.h"
#include "../../api/api.h"
#include "../../api/feature_switch.h"
#include "../../api/gpu_parts.h"
#include "../../game/frame.h"
#include "../../weather/game/cost.h"
#include "../../weather/game/extra_blockers.h"
#include "../../weather/game/extra_lamps.h"
#include "../../weather/game/scene_textures.h"
#include "../../weather/game/scene_view.h"
#include "../../weather/game/world.h"
#include "../boss.h"
#include "../decorations.h"
#include "../hats.h"
#include "../ice.h"
#include "../models.h"
#include "../palms.h"
#include "../recolour.h"
#include "../textures.h"
#include "../view.h"

REXCVAR_DECLARE(double, native_x_renderer_sun_azimuth);  // port/renderer/features/api/settings.cpp
REXCVAR_DECLARE(double, native_x_renderer_xmas_lights);
REXCVAR_DECLARE(double, native_x_renderer_night_lamps);

namespace {

namespace api = bf::render::api;
namespace backend = bf::render::backend;
namespace draw = bf::render::draw;
namespace event = bf::render::event;
namespace features = bf::render::features;
namespace gfx = bf::render::gfx;
namespace weather = bf::render::weather;

// A target's multisampled twin as a texture of the GPU layer, as weather::TargetTexture takes the target itself.
class TwinTexture {
 public:
  gfx::ITexture* take(gfx::IRenderDevice& device, draw::Target& target, const char* name) {
    target_ = nullptr;
    const draw::TargetImage& twin = target.msaa;
    if (!twin) return nullptr;
    if (!texture_ || image_ != twin.image.serial || attachment_ != twin.attachment || sampled_ != twin.sampled) {
      texture_.Release();
      gfx::ImportedImage image;
      image.name = name;
      image.image = twin.image.handle;
      image.format = target.format;
      image.width = target.width, image.height = target.height;
      image.samples = target.msaa_samples;
      image.attachment = twin.attachment, image.sampled = twin.sampled;
      image.bind = gfx::BIND_SHADER_RESOURCE | (target.depth ? gfx::BIND_DEPTH_STENCIL : gfx::BIND_RENDER_TARGET);
      device.Import(image, &texture_);
      if (!texture_) return nullptr;
      image_ = twin.image.serial, attachment_ = twin.attachment, sampled_ = twin.sampled;
    }
    texture_->set_usage({twin.layout, twin.stages, twin.access});
    target_ = &target;
    return texture_;
  }
  void give_back() {
    if (!target_ || !texture_) return;
    const gfx::Usage& usage = texture_->usage();
    target_->msaa.layout = usage.layout;
    target_->msaa.stages = usage.stages;
    target_->msaa.access = usage.access;
    target_ = nullptr;
  }

 private:
  gfx::RefCntAutoPtr<gfx::ITexture> texture_;
  uint64_t image_ = 0;  // backend::Image::serial
  VkImageView attachment_ = VK_NULL_HANDLE, sampled_ = VK_NULL_HANDLE;
  draw::Target* target_ = nullptr;
};

class EventGame final : public features::Listener, public draw::HostSession::SubmitListener {
 public:
  EventGame(draw::HostSession* session, features::Frame* frame, features::PartTimer* timer)
      : session_(session), frame_(frame), timer_(timer) {
    frame_->add(this, features::kTellPresent);
  }

  // Before the frame's first draw: the copies its last draws asked for.
  bool draw_start(const features::DrawStart& start) override {
    if (start.call) call_frame_ = start.call->frame;
    if (copies_due_) make_copies();
    return true;
  }
  void drawn(const features::DrawInfo& info, const features::DrawPoints& points) override {
    if (!on_) return;
    scene_.drawn(info, points);
    // D427: the main view's camera in each depth partition, from the draws that write depth.
    if (christmas_ && info.main_view && !info.ao_done && info.pixel_shader && info.color_count && info.depth_enable &&
        info.depth_write && (points.classes & features::kClassOutputSized))
      view_.capture(info, frames_);
    if (lights_ && recolour_.palm()) palms_.keep(session_->draws(), info, recolour_.palm());
  }
  void stage(features::Stage stage, const features::StageInfo&) override {
    if (!on_) return;
    if (stage == features::Stage::kModels && christmas_) decorations();
    if (stage == features::Stage::kModels && mode_) boss();
    if (stage == features::Stage::kModels && api::frozen_ice_set()) ice();
    if (stage == features::Stage::kLateModels && christmas_) late_models();
    // Its see-through effects go over the sea and the fog, and behind what stands before them: while the scene's depth is
    // the world's. Their cameras are those of the opaque draws, kept from kModels.
    if (stage == features::Stage::kOverFog && boss_drawn_) boss_effects();
    if (stage == features::Stage::kOpaqueEnd) scene_.reset_terrain();
    if (stage == features::Stage::kViewEnd) scene_.view_end();
  }
  void present() override {
    if (on_) {
      scene_.present();
      event::XmasModels().Clear();
      ++frames_;
      boss_drawn_ = false;
      palms_.present();
    }
    // The ice is drawn whenever the game gives its field, the event's switch or not.
    christmas_ = api::ChristmasOn();
    api::BossScene mode;
    mode_ = christmas_ && api::boss_scene(&mode);  // (as in the original: a round without the event shows none of it)
    const bool ice = api::frozen_ice_set();
    const bool on = (christmas_ || mode_ || ice) && ready() && made();
    // A start whose driver has nothing of the game's in its store has the event's made too, behind all else.
    if (recipes_.empty() && session_->stored_pipelines().rest && ready()) make_ahead(backend::Pool::Turn::kBehind);
    if (ready_ && (christmas_ || mode_)) event::XmasPhotosAhead(&device_);
    if (ready_ && ice) event::IcePhotosAhead(&device_);
    // The game's textures are known by their content at their load, so the load hook listens from the start.
    if (!loading_) {
      if (draw::HostTextures* const textures = session_->draws().textures()) textures->add_load_hook(&recolour_), loading_ = true;
    }
    if (christmas_) level();
    copies_due_ = christmas_ && recolour_.due();
    if (on != on_) {
      if (on) session_->draws().add_hook(&recolour_);
      if (!on) session_->draws().remove_hook(&recolour_);
      session_->draws().hooks_changed();
      frame_->want(this, on ? features::kTellStage | features::kTellDrawStart | features::kTellDrawn | features::kTellPresent
                            : features::kTellPresent);
    }
    // The bulbs light what is near them, at any hour (D539): the night's pass takes them.
    lights_ = christmas_ && REXCVAR_GET(native_x_renderer_xmas_lights) > 0.0 &&
              REXCVAR_GET(native_x_renderer_night_lamps) > 0.0;
    weather::extra_lamps().wanted = lights_;
    // The falling snow shows them: a glow round each bulb, 2.5 m of the tinsel's 10 (NXR_XMAS_AIR, NXR_XMAS_AIR_REACH).
    weather::extra_lamps().air = 0.015f, weather::extra_lamps().reach = 0.25f;
    weather::extra_lamps().add = [this](const weather::LampsInView& view, std::vector<api::NightLamp>& lamps) {
      this->lamps(view, lamps);
    };
    api::set_blast_listener(christmas_ ? &event::ChristmasBlast : nullptr);
    weather::extra_blockers() = [this](gfx::IDeviceContext* context, gfx::ITextureView* color, gfx::ITextureView* depth,
                                       const double to_map[16], uint32_t size, const weather::SceneTerrain* terrain,
                                       gfx::ITextureView* height) {
      if (!on_) return;
      if (christmas_ && terrain && height)  // D318: the blasts' cleared patches
        decorations_.DrawCraters(&device_, context, ground(*terrain, height), color, depth, to_map, size);
      // D602: the ice's middle is kept free of the lying snow (its drifts are along the shores).
      if (ice_.DrawCover(&device_, context, color, depth, to_map, size)) ++ice_covers_;
    };
    on_ = on;
  }
  void submitted(uint64_t point) override {
    device_.submitted(point);
    device_.collect();
  }

  void report(FILE* out) const {
    std::fprintf(out, "feature event\ton\t%d\tboss\t%llu\tice\t%llu\tits cover\t%llu\tdecorations\t%llu\tmodels\t%llu\t"
                 "most at once\t%zu\tno terrain\t%llu\n",
                 int(on_), (unsigned long long)bosses_, (unsigned long long)iced_, (unsigned long long)ice_covers_,
                 (unsigned long long)decorated_, (unsigned long long)modelled_, most_,
                 (unsigned long long)no_terrain_);
    const event::Recolour::Counts& r = recolour_.counts();
    std::fprintf(out, "feature event\trecolour textures\t%llu\tcopies\t%llu\tgiven\t%llu\tat houses\t%llu\t"
                 "frames before a copy\t%llu\tmost in a row\t%u\n",
                 (unsigned long long)r.textures, (unsigned long long)r.copies, (unsigned long long)r.given,
                 (unsigned long long)r.at_huts, (unsigned long long)r.plain, r.plain_most);
    const event::Palms::Counts& p = palms_.counts();
    std::fprintf(out, "feature event\tpalm draws kept\t%llu\tdrawn\t%llu\twaiting\t%llu\tmost lamps\t%zu\n",
                 (unsigned long long)p.kept, (unsigned long long)p.drawn, (unsigned long long)p.waiting, most_lamps_);
    std::fprintf(out, "feature event\tdecorations' vertices\t%llu\tmodels' instances\t%llu\n",
                 (unsigned long long)decorations_.drawn_vertices(), (unsigned long long)event::XmasModels().drawn());
    std::fprintf(out, "feature event\tcpu ms\t%.3f\ttimes\t%llu\tworst\t%.3f\n", cost_.used,
                 (unsigned long long)cost_.times, cost_.used_worst);
    for (const std::string& recipe : device_.asked()) std::fprintf(out, "event recipe\t%s\n", recipe.c_str());
  }

 private:
  // The level's rooms and lamps, copied only when they were given anew: once a level.
  void level() {
    const api::SetVersions given = api::set_versions();
    if (given.night_rooms != rooms_given_ || given.night_lamps != lamps_given_) {
      rooms_ = api::night_rooms(), rooms_given_ = given.night_rooms;
      lamps_ = api::night_lamps(), lamps_given_ = given.night_lamps;
      laid_ = false;
    }
    if (!laid_ && ready_) decorations_.Level(&device_, rooms_.rooms, rooms_.version, lamps_), laid_ = true;
    recolour_.present(rooms_.rooms, rooms_.version);
  }

  void make_copies() {
    copies_due_ = false;
    const weather::Spent spent(cost_);
    const VkCommandBuffer cmd = session_->frame_commands();
    if (!cmd) return;
    context_.begin(cmd);
    {
      const features::TimedPart part(timer_, cmd, features::GpuPart::kChristmasRecolours);
      recolour_.make(device_, context_);
    }
    context_.end();
  }

  bool ready() {
    if (tried_) return ready_;
    tried_ = true;
    device_.create(session_->device(), session_->allocator(), session_->device().graphics);
    session_->add_submit_listener(this);
    return ready_ = true;
  }

  // The pipelines of every kind of round, by the program's workers. The game's scene is half floats and its depth reversed
  // floats on every card; for a target of another kind the pipeline is made when it is first drawn into.
  void make_ahead(backend::Pool::Turn turn) {
    if (recipes_.empty()) {
      const event::Into scene{gfx::TEX_FORMAT_RGBA16_FLOAT, gfx::TEX_FORMAT_D32_FLOAT_S8X24_UINT,
                              uint8_t(gfx::COMPARISON_FUNC_GREATER_EQUAL), session_->targets().msaa().samples};
      recolour_.ahead(device_, recipes_);
      decorations_.Ahead(&device_, scene, recipes_);
      event::XmasModels().Ahead(&device_, scene, recipes_);
      boss_.Ahead(&device_, scene, recipes_);
      ice_.Ahead(&device_, scene, recipes_);
    }
    device_.make_ahead(recipes_, recipes_.size(), [this](const char* name) { return weather::MakeShader(&device_, name); },
                       turn);
  }

  // Whether they are there. The server's flag comes while the level loads, some seconds before its first picture, and then
  // they go ahead of all that no draw waits for. When it comes in the middle of a match, or the driver has never seen the
  // programs, the event waits for them and not the frame: each took 50 to 80 ms of one, and one 860 ms.
  bool made() {
    if (made_) return true;
    if (!needed_) {
      needed_ = true, needed_from_ = std::chrono::steady_clock::now();
      make_ahead(backend::Pool::Turn::kFirst);
    }
    // (All of them are in the first list. The other one is empty, and a worker comes to it when all else is made.)
    if (!device_.ahead_there(true)) return false;
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - needed_from_).count();
    weather::say("event: its {} pipelines are there, {:.0f} ms after they were needed", recipes_.size(), ms);
    return made_ = true;
  }

  // The frame's targets, heightmap and cameras; `draw` records between them, timed as `part` of the frame.
  // `camera`: drawn with it where the frame has no terrain (the air raid's camera over the sea), else not at all.
  // `every`: every depth partition's camera (view.h), also where the frame has no terrain.
  template <class Draw>
  bool with_scene(features::GpuPart part, Draw&& draw, const event::TerrainFrame* camera = nullptr, bool every = false) {
    const weather::SceneTerrain& from = scene_.terrain();
    const bool ground = from.valid && from.partition_count && from.height.view && from.height_size;
    event::TerrainFrame view;
    const bool viewed = every && view_.make(ground ? &from : nullptr, frames_, view);
    if (viewed && !ground) camera = &view;  // before the raid's camera
    if (!scene_.color() || !scene_.depth() || (!ground && !camera)) {
      ++no_terrain_;
      return false;
    }
    draw::Target* const color = session_->targets().get(*scene_.color());
    draw::Target* const depth = session_->targets().get(*scene_.depth());
    if (!color || !depth) return false;
    // With multisampling the event's things go into the twins, as the game's draws do and as 0.4.8.12 draws them
    // (renderer.cpp's opaque moment): else their edges stay one sample wide.
    const bool twins = color->msaa && depth->msaa && color->msaa_samples > 1 && color->msaa_samples == depth->msaa_samples;
    if (!twins) {
      session_->target_write(color);
      session_->target_write(depth);
    }
    const VkCommandBuffer cmd = session_->frame_commands();
    if (!cmd) return false;
    if (twins) {
      draw::Targets& targets = session_->targets();
      targets.msaa_draw_view(cmd, color, true, true);
      targets.msaa_draw_view(cmd, depth, true, true);
      targets.use(cmd, *color, color->msaa, draw::TargetUse::kAttachment);
      targets.use(cmd, *depth, depth->msaa, draw::TargetUse::kAttachment);
    }
    context_.begin(cmd);
    gfx::ITexture* const color_texture =
        twins ? color_twin_.take(device_, *color, "the scene's colour, multisampled")
              : color_.take(device_, *color, "the scene's colour");
    gfx::ITexture* const depth_texture =
        twins ? depth_twin_.take(device_, *depth, "the scene's depth, multisampled")
              : depth_.take(device_, *depth, "the scene's depth");
    event::TerrainFrame terrain;
    if (ground) terrain.height = height_.take(device_, from.height, from.height_size, "the terrain's heights");
    bool done = false;
    const auto timed = [&](const event::TerrainFrame& frame) {
      const features::TimedPart time(timer_, cmd, part);
      return draw(frame, color_texture->GetDefaultView(gfx::TEXTURE_VIEW_RENDER_TARGET),
                  depth_texture->GetDefaultView(gfx::TEXTURE_VIEW_DEPTH_STENCIL));
    };
    if (color_texture && depth_texture && !ground) {
      done = timed(*camera);
    } else if (color_texture && depth_texture && terrain.height) {
      terrain = this->ground(from, terrain.height);
      terrain.partition_count = uint32_t(std::min<size_t>(from.partition_count, from.partitions.size()));
      for (uint32_t p = 0; p < terrain.partition_count; ++p) {
        const weather::SceneCamera& camera = from.partitions[p];
        auto& to = terrain.partitions[p];
        std::memcpy(to.wvp, camera.wvp, sizeof(to.wvp));
        std::copy(camera.ndc_scale, camera.ndc_scale + 3, to.ndc_scale);
        std::copy(camera.ndc_offset, camera.ndc_offset + 3, to.ndc_offset);
        to.viewport = camera.viewport;
        to.scissor = camera.scissor;
      }
      if (viewed) {
        terrain.partitions = view.partitions;
        terrain.partition_count = view.partition_count;
      }
      done = timed(terrain);
    }
    context_.end();
    color_.give_back();
    depth_.give_back();
    color_twin_.give_back();
    depth_twin_.give_back();
    return done;
  }

  // A terrain without its cameras.
  static event::TerrainFrame ground(const weather::SceneTerrain& from, gfx::ITextureView* height) {
    event::TerrainFrame to;
    to.valid = true;
    to.depth_func = from.depth_compare;
    std::copy(from.scale, from.scale + 4, to.scale);
    std::copy(from.offset, from.offset + 4, to.offset);
    std::copy(from.uv, from.uv + 4, to.uv);
    to.height_size = from.height_size;
    to.height_decode = weather::height_decode(from);
    to.height = height;
    return to;
  }

  float noon() { return weather::noon_azimuth(scene_.light(), REXCVAR_GET(native_x_renderer_sun_azimuth)); }

  void decorations() {
    const weather::Spent spent(cost_);
    const api::WorldState world = api::CurrentWorldState();
    if (with_scene(features::GpuPart::kChristmas,
                   [&](const event::TerrainFrame& t, gfx::ITextureView* color, gfx::ITextureView* depth) {
                     return decorations_.Draw(&device_, &context_, t, world.hour, world.weather, noon(), color, depth);
                   }))
      ++decorated_;
  }

  // The palms' bulbs: their draws again (D416).
  void palm_lights() {
    if (!palms_.any() || !scene_.color() || !scene_.depth()) return;
    draw::Target* const color = session_->targets().get(*scene_.color());
    draw::Target* const depth = session_->targets().get(*scene_.depth());
    if (!color || !depth) return;
    if (!color->msaa) session_->target_write(color);  // a texture may show its picture (draw/src/given.h)
    const VkCommandBuffer cmd = session_->frame_commands();
    if (!cmd) return;
    // As a draw of the game takes its targets (HostDraws): the twins when both have one of the same samples.
    draw::Targets& targets = session_->targets();
    const bool twins = color->msaa && depth->msaa && color->msaa_samples == depth->msaa_samples;
    targets.msaa_draw_view(cmd, color, twins, true);
    targets.msaa_draw_view(cmd, depth, twins, false);
    if (twins) {
      targets.use(cmd, *color, color->msaa, draw::TargetUse::kAttachment);
      targets.use(cmd, *depth, depth->msaa, draw::TargetUse::kAttachment);
    } else {
      targets.use(cmd, *color, draw::TargetUse::kAttachment);
      targets.use(cmd, *depth, draw::TargetUse::kAttachment);
    }
    context_.begin(cmd);
    {
      const features::TimedPart part(timer_, cmd, features::GpuPart::kChristmasPalms);
      palms_.draw(device_, context_, session_->draws(), *color, *depth);
    }
    context_.end();
  }

  // The bulbs of the tinsel and of the palms as lamps (D539), when the night's pass asks for them.
  void lamps(const weather::LampsInView& view, std::vector<api::NightLamp>& out) {
    if (!lights_) return;
    const weather::Spent spent(cost_);
    const size_t others = out.size();
    const float strength = 6.0f * float(std::clamp(REXCVAR_GET(native_x_renderer_xmas_lights), 0.0, 8.0));
    const float seconds = decorations_.BulbSeconds();
    event::bulb_lamps(decorations_.Bulbs(), view, seconds, strength, 10.0f, 0.06f, out);
    event::palm_lamps(palms_.places(), view, seconds, strength, 7.0f, 7.0f, 4, out);
    most_lamps_ = std::max(most_lamps_, out.size() - others);
  }

  void boss() {
    const weather::Spent spent(cost_);
    const api::WorldState world = api::CurrentWorldState();
    if (with_scene(
            features::GpuPart::kChristmasBoss,
            [&](const event::TerrainFrame& t, gfx::ITextureView* color, gfx::ITextureView* depth) {
              return boss_.Draw(&device_, &context_, t, world.hour, world.weather, noon(), color, depth, frames_);
            },
            nullptr, true))
      boss_drawn_ = true, ++bosses_;
  }

  // The scene's colour and depth again (the terrain has been let go of by now).
  void boss_effects() {
    boss_drawn_ = false;
    const weather::Spent spent(cost_);
    if (!scene_.color() || !scene_.depth()) return;
    draw::Target* const color = session_->targets().get(*scene_.color());
    draw::Target* const depth = session_->targets().get(*scene_.depth());
    if (!color || !depth) return;
    session_->target_write(color);
    session_->target_read(depth);
    const VkCommandBuffer cmd = session_->frame_commands();
    if (!cmd) return;
    context_.begin(cmd);
    gfx::ITexture* const color_texture = color_.take(device_, *color, "the scene's colour");
    gfx::ITexture* const depth_texture = depth_.take(device_, *depth, "the scene's depth");
    if (color_texture && depth_texture) {
      const features::TimedPart part(timer_, cmd, features::GpuPart::kChristmasBossEffects);
      boss_.DrawFx(&device_, &context_, frames_, color_texture->GetDefaultView(gfx::TEXTURE_VIEW_RENDER_TARGET),
                   depth_texture->GetDefaultView(gfx::TEXTURE_VIEW_DEPTH_STENCIL));
    }
    context_.end();
    color_.give_back();
    depth_.give_back();
  }

  void ice() {
    const weather::Spent spent(cost_);
    const api::WorldState world = api::CurrentWorldState();
    const draw::HostDraws::ShadowView& shadows = session_->draws().shadow_view();
    bool taken = false;
    if (with_scene(features::GpuPart::kIce, [&](const event::TerrainFrame& t, gfx::ITextureView* color,
                                                gfx::ITextureView* depth) {
          // The game's shadow map of this frame, when it has one.
          gfx::ITextureView* shadow = nullptr;
          if (shadows.view && shadows.texture && shadows.frame == call_frame_) {
            if (gfx::ITexture* map =
                    shadow_.take(device_, *shadows.texture, shadows.view, shadows.packed, "the shadow map")) {
              shadow = map->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE);
              taken = true;
            }
          }
          return ice_.Draw(&device_, &context_, t, world.hour, world.weather, noon(), shadow,
                           shadow ? session_->draws().soft_shadows().cascades() : no_cascades_, color, depth);
        }, nullptr, true))
      ++iced_;
    if (taken) shadow_.give_back();
  }

  void late_models() {
    const weather::Spent spent(cost_);
    palm_lights();
    decorations_.AddPresents(event::XmasModels());
    decorations_.AddSweets(event::XmasModels(), rooms_.rooms, recolour_.roofs_seen(rooms_.rooms), recolour_.frame());
    recolour_.sleigh().add(event::XmasModels(), recolour_.frame());  // D423
    event::ChristmasHatsAdd(event::XmasModels(), recolour_.frame());  // D421: nothing while the hats are off
    const size_t count = event::XmasModels().Count();
    if (!count) return;
    most_ = std::max(most_, count);
    const api::WorldState world = api::CurrentWorldState();
    event::TerrainFrame raid;
    const bool over_sea = recolour_.sleigh().camera_now(raid, recolour_.frame());
    if (with_scene(
            features::GpuPart::kChristmasModels,
            [&](const event::TerrainFrame& t, gfx::ITextureView* color, gfx::ITextureView* depth) {
              event::TerrainFrame heads = t;
              event::ChristmasHatCameras(heads, recolour_.frame());
              return event::XmasModels().Draw(&device_, &context_, heads, world.hour, world.weather, noon(), color,
                                              depth);
            },
            over_sea ? &raid : nullptr, true))
      ++modelled_;
    event::XmasModels().Clear();
  }

  draw::HostSession* session_;
  features::Frame* frame_;
  features::PartTimer* timer_;  // the card's clock (gpu_parts.h), may be null
  bool on_ = false, tried_ = false, ready_ = false, needed_ = false, made_ = false;
  event::Recipes recipes_;
  std::chrono::steady_clock::time_point needed_from_;

  gfx::IRenderDevice device_;
  gfx::IDeviceContext context_{device_};
  weather::SceneView scene_;
  weather::TargetTexture color_, depth_;
  TwinTexture color_twin_, depth_twin_;
  weather::GameTexture height_;
  event::ChristmasDecorations decorations_;
  event::ChristmasView view_;
  event::Recolour recolour_;
  event::ChristmasIce ice_;
  weather::ResolvedView shadow_;
  const float no_cascades_[3][3][4] = {};
  uint64_t call_frame_ = 0, iced_ = 0, ice_covers_ = 0;
  bool christmas_ = false;
  event::XmasBossDraw boss_;
  bool mode_ = false, boss_drawn_ = false;
  uint64_t frames_ = 1, bosses_ = 0;
  bool loading_ = false, copies_due_ = false;
  event::Palms palms_;
  bool lights_ = false;
  size_t most_lamps_ = 0;

  weather::Cost cost_;
  api::NightRoomSet rooms_;
  std::vector<api::NightLamp> lamps_;
  uint32_t rooms_given_ = ~0u, lamps_given_ = ~0u;  // their versions (api::set_versions)
  bool laid_ = false;
  uint64_t decorated_ = 0, modelled_ = 0, no_terrain_ = 0;
  size_t most_ = 0;
};

EventGame* g_event = nullptr;

features::GameFeature g_feature{"event", &bf_features_event_attach, &bf_features_event_report};
[[maybe_unused]] const bool g_added = features::add_game_feature(g_feature);

}  // namespace

void bf_features_event_attach(const bf::render::features::FeatureHost& host) {
  if (g_event || !host.frame || !host.session || !host.session->created()) return;
  if (!features::feature_on("BF_FEATURES_EVENT")) return;
  g_event = new EventGame(host.session, host.frame, host.timer);
}

void bf_features_event_report(FILE* out) {
  if (g_event) g_event->report(out);
}
