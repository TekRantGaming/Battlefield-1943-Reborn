// See weather_frame.h. The order and the inputs are NativeXRenderer 0.4.8.14's (renderer.cpp; MIT, Copyright (c) 2026
// Gustavo Garcia).
#include "ops_lean.h"
#include "weather_frame.h"

#include "../../event/weather.h"
#include "extra_blockers.h"
#include "extra_lamps.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <type_traits>

#include "../../api/api.h"
#include "../../api/feature_switch.h"
#include "../../api/gpu_parts.h"
#include "../../sky/sky.h"
#include "../../sky/sun_rays_view.h"
#include "../../temporal/reactive_mask.h"
#include "../common.h"

namespace bf::render::weather {

namespace {

// The game draws its view into targets of this size (NativeXRenderer's Battlefield 1943 profile).
constexpr uint32_t kOutputWidth = 1280, kOutputHeight = 720;
constexpr std::chrono::seconds kTellEvery{100};  // between two lines about the memory
constexpr float kSoftRays = 0.07f;  // SunRays::Inputs::soft
constexpr uint64_t kLookEvery = 64;  // frames between two looks for the map's sun while everything is off, and so on

// The parts by sky.cpp's and SkyPasses' numbers (common.h, SectionSink).
features::GpuPart part_of_section(int section) {
  switch (section) {
    case 0: return features::GpuPart::kSkyMarch;
    case 1: return features::GpuPart::kSkyResolve;
    case 2: return features::GpuPart::kSkyDraw;
    case 11: return features::GpuPart::kSkyCube;
    case 12: return features::GpuPart::kCloudLight;
    case 14: return features::GpuPart::kCloudShadow;
    case kCloudsOverSection: return features::GpuPart::kCloudsOver;
    case kBlockerSection: return features::GpuPart::kBlocker;
    case kFogSection: return features::GpuPart::kFog;
    default: return features::GpuPart::kCount;  // (not timed)
  }
}

bool same_size(const gfx::ITexture* a, const gfx::ITexture* b) {
  return a->GetDesc().Width == b->GetDesc().Width && a->GetDesc().Height == b->GetDesc().Height;
}

}  // namespace

void WeatherFrame::listen(features::Frame& frame, features::PartTimer* timer) {
  told_by_ = &frame;
  timer_ = timer;
  if (timer) set_section_sink({&section_begin, &section_end, this});
  frame.add(this, features::kTellPresent);
}

void WeatherFrame::section_begin(void* of, int part) {
  WeatherFrame& self = *static_cast<WeatherFrame*>(of);
  self.timer_->begin(self.context_.command_buffer(), part_of_section(part));
}

void WeatherFrame::section_end(void* of, int part) {
  WeatherFrame& self = *static_cast<WeatherFrame*>(of);
  self.timer_->end(self.context_.command_buffer(), part_of_section(part));
}

bool WeatherFrame::ready() {
  if (tried_) return ready_;
  tried_ = true;
  if (!session_.created()) return false;
  device_.create(session_.device(), session_.allocator(), session_.device().graphics);
  // The programs of a match with weather, long before its first frame: the largest take the driver seconds, once.
  const PipelineList list = pipeline_recipes(settings_, session_.targets().beside());
  device_.make_ahead(list.recipes, list.first, [this](const char* name) { return MakeShader(&device_, name); },
                     backend::Pool::Turn::kNext);
  late_.listed(settings_, session_.targets().beside());
  ahead_from_ = std::chrono::steady_clock::now();
  say("{} pipelines to make, {} of them for a level's first pictures", list.recipes.size(), list.first);
  session_.add_submit_listener(this);
  if (draw::HostTextures* const textures = session_.draws().textures()) {
    textures->add_load_hook(&grass_);
    textures->add_load_hook(&wet_);
    textures->add_load_hook(&light_.water());
  }
  return ready_ = true;
}

// How long the pipelines took that are made ahead.
void WeatherFrame::tell_ahead() {
  const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - ahead_from_).count();
  if (told_ahead_ == 0 && device_.ahead_there(true)) {
    ++told_ahead_;
    say("the pipelines of a level's first pictures are there, after {:.1f} s", took);
  }
  if (told_ahead_ == 1 && device_.ahead_there()) {
    ++told_ahead_;
    say("the pipelines made ahead are there, after {:.1f} s", took);
  }
}

// What the weather holds of the card's memory, and the whole program in its blocks.
void WeatherFrame::tell_memory() {
  const auto now = std::chrono::steady_clock::now();
  if (now - told_memory_ < kTellEvery) return;
  told_memory_ = now;
  const gfx::IRenderDevice::Held held = device_.held();
  const backend::Allocator::Stats all = device_.allocator().stats();
  say("{} MB of the card's memory in {} textures of the weather's; the program's blocks are {} MB, on the card and in "
      "the PC, {} MB of them used",
      held.bytes >> 20, held.textures, all.block_bytes >> 20, all.used_bytes >> 20);
}

void WeatherFrame::submitted(uint64_t point) {
  device_.submitted(point);
  device_.collect();
}

void WeatherFrame::shutdown() {
  if (!ready_) return;
  set_hooks(false);
  session_.remove_submit_listener(this);
  if (draw::HostTextures* const textures = session_.draws().textures()) {
    textures->remove_load_hook(&grass_);
    textures->remove_load_hook(&wet_);
    textures->remove_load_hook(&light_.water());
  }
  grass_.release();
  wet_.release();
  sea_sky_.release();
  sky_.release();
  night_.release();
  surface_mask_.release(&session_.draws());
  roads_.release(&session_.draws());
  reflect_.release(&session_.draws());
  color_.release();
  depth_.release();
  shadow_map_.release();
  height_.release();
  world_depth_.release();
  probe_.release();
  sun_rays_ = SunRays();
  device_.shutdown();
  ready_ = on_ = false;
}

bool WeatherFrame::begin() {
  const VkCommandBuffer cmd = session_.frame_commands();
  if (!cmd) {
    ++counts_.no_commands;
    return false;
  }
  context_.begin(cmd);
  return true;
}

void WeatherFrame::end() { context_.end(); }

bool WeatherFrame::scene_targets(SceneTargets& out) {
  if (!scene_.color() || !scene_.depth()) return false;
  out.color = session_.targets().get(*scene_.color());
  out.depth = session_.targets().get_world(*scene_.depth());
  return out.color && out.depth;
}

template <typename Pass>
bool WeatherFrame::with_scene(Part part, Pass&& pass) {
  SceneTargets targets;
  if (!scene_targets(targets)) return false;
  const Spent spent(counts_.parts[part]);
  session_.target_read(targets.depth);
  session_.target_write(targets.color);
  if (!begin()) return false;
  SkyPasses::Scene scene;
  scene.device = &device_, scene.context = &context_;
  scene.color = color_.take(device_, *targets.color, "the scene's colour");
  scene.depth = depth_.take(device_, *targets.depth, "the scene's depth");
  if (scene.color && scene.depth) {
    gfx::ITexture* const before = world_depth_.of(frame_);
    if (before && same_size(before, scene.depth)) scene.world_depth = before;
    scene.other = [&]() -> gfx::ITexture* {
      if (!session_.targets().other_image(*targets.color)) return nullptr;
      return color_.take_other(device_, "the scene's colour, its other image");
    };
    scene.beside = session_.targets().beside();
    scene.moved = [&] { color_.moved(session_.targets()), scene.color = color_.texture(); };
    scene.width = targets.color->scale.host_width(kOutputWidth);
    scene.height = targets.color->scale.host_height(kOutputHeight);
    scene.color_uv[0] = float(scene.width) / float(targets.color->width);
    scene.color_uv[1] = float(scene.height) / float(targets.color->height);
    scene.depth_uv[0] = float(targets.depth->scale.host_width(kOutputWidth)) / float(targets.depth->width);
    scene.depth_uv[1] = float(targets.depth->scale.host_height(kOutputHeight)) / float(targets.depth->height);
    scene.frame = frame_;
    const features::GpuPart timed = part == kSkyPart || part == kLateSkyPart ? features::GpuPart::kSky
                                    : part == kFallingPart                   ? features::GpuPart::kParticles
                                    : part == kLensPart                      ? features::GpuPart::kLens
                                                                             : features::GpuPart::kCount;
    const features::TimedPart time(timer_, context_.command_buffer(), timed);
    pass(scene);
  }
  end();
  color_.give_back();
  depth_.give_back();
  return true;
}

// The hooks of the draws, told in this order: the wet highlights are of the colour the light gives. Theirs come after
// those of the other features: the drops lie on the picture a feature gives a gun (its skin), not under it.
void WeatherFrame::set_hooks(bool any) {
  draw::DrawHook* const hooks[] = {&light_, &grass_, &wet_, &sea_sky_};
  static_assert(std::extent_v<decltype(hooks)> == std::extent_v<decltype(hooked_)>);
  uint32_t calls[std::size(hooks)] = {};
  bool same = true;
  for (size_t i = 0; i < std::size(hooks); ++i) {
    calls[i] = any ? hooks[i]->calls() : 0;
    same &= calls[i] == hooked_[i];
  }
  if (same && session_.draws().hooks() == all_hooks_) return;
  for (size_t i = 0; i < std::size(hooks); ++i) {
    if (hooked_[i]) session_.draws().remove_hook(hooks[i]);
  }
  for (size_t i = 0; i < std::size(hooks); ++i) {
    if (calls[i]) session_.draws().add_hook(hooks[i]);
    hooked_[i] = calls[i];
  }
  all_hooks_ = session_.draws().hooks();
  session_.draws().hooks_changed();
}

// The frame ends: how white the grass and how wet the guns and the vehicles of the next one are, and which copies its
// draws asked for.
void WeatherFrame::present_copies() {
  SnowGrass::Switches grass;
  grass.foliage_dust = settings_.snow_foliage, grass.undergrowth_white = settings_.snow_undergrowth_white;
  grass.ground_white = !settings_.snow_ground_own, grass.tint = settings_.snow_grass_tint;
  grass.speckle = settings_.snow_grass_speckle && settings_.snow_foliage;
  grass_.present(sky_wanted_ ? sky_.snow_on_grass() : 0.0f, grass);
  sky_.set_grass_white(grass_.white());
  WetCopies::Switches wet;
  wet.surface_model = settings_.wet_surface_model;
  wet.beads_metric = settings_.wet_beads_metric, wet.beads_3d = settings_.wet_beads_3d;
  wet.controls_clear = settings_.wet_controls_clear, wet.unlit_models = settings_.wet_unlit_models;
  static const bool in_turns = features::ops_lean("BF_FEATURES_WET_IN_TURNS");  // (docs/r2d/reborn-ops-speed.md)
  wet.in_turns = in_turns;
  static const bool far_slower = features::ops_lean("BF_FEATURES_FAR_WET");  // (likewise)
  wet.far_slower = far_slower;
  static const bool in_steps = features::ops_lean("BF_FEATURES_WET_STEPS");  // (likewise)
  wet.in_steps = in_steps;
  tell_eye();
  wet.plain = settings_.weapon_wet_plain;
  const bool on = sky_wanted_ && settings_.wetness && sky_.ready();
  wet_.present(on ? sky_.sky().weapon_wet_count() : 0.0f, on ? sky_.sky().weapon_wet_show() : 0.0f,
               light_.in_world(), wet);
  sea_sky_.present(sky_wanted_ && !settings_.sea_game_light && sky_.own_sea_sky(), sky_.sky());
  copies_due_ = on_ && (grass_.due() || wet_.due() || sea_sky_.due());
}

// Before the frame's first draw.
void WeatherFrame::make_copies() {
  copies_due_ = false;
  const Spent spent(counts_.parts[kCopiesPart]);
  if (!begin()) return;
  if (grass_.due()) grass_.make(device_, context_);
  if (sea_sky_.due()) sea_sky_.make(device_, context_);
  if (wet_.due()) {
    const features::TimedPart time(timer_, context_.command_buffer(), features::GpuPart::kWet);
    wet_.make(sky_.sky(), device_, context_);
  }
  end();
}

void WeatherFrame::keep_draw(const features::DrawInfo& info, uint32_t classes) {
  if (!(classes & features::kClassOutputSized) || (classes & features::kClassWeapon) || !info.depth_enable ||
      !info.vertex_registers) {
    return;
  }
  draw::HostDraws& draws = session_.draws();
  const ShaderFacts& facts = shaders_.of(info);
  const float* const place = facts.place == features::kNoRegister ? nullptr : info.vertex_registers + size_t(facts.place) * 4;
  const bool body = (tell_vehicles_ || vehicles_wet_) && models_.body(info);
  const bool vehicle = tell_vehicles_ ? models_.vehicle(info, place, body) : body;
  if (facts.channels & 2) roads_.drawn(draws, info);
  surface_mask_.drawn(draws, info, facts, place, models_, vehicle, body && vehicles_wet_);
  blockers_.drawn(draws, info, classes, facts, place, vehicle);
}

// Where the last view stood and how large a metre was in it, for the wet copies of what is far.
void WeatherFrame::tell_eye() {
  const Sky::Inputs& in = sky_.fog_inputs();
  const auto length = [](const float (&row)[3]) { return std::sqrt(row[0] * row[0] + row[1] * row[1] + row[2] * row[2]); };
  const float ahead = length(in.forward[2]);
  wet_.set_eye(in.eye, ahead > 0.0f ? length(in.forward[1]) / ahead * 0.5f * float(in.height) : 0.0f);
}

// The frame ends: which draws of the next one are kept.
void WeatherFrame::set_masks() {
  SurfaceMask::Wants surface;
  BlockerMap::Wants blockers;
  if (sky_wanted_) sky_.masks_wanted(surface, blockers, frame_);
  surface_mask_.present();
  roads_.present(surface.in_world);
  blockers_.present();
  reflect_.present();
  reflect_.set(sky_wanted_ && sky_.sea_reflects(), sky_wanted_ && sky_.glass_reflects());
  surface_ = nullptr;
  if (surface.channels || blockers.on) models_.present(settings_.wet_unlit_models);
  surface_mask_.set(surface);
  blockers_.set(blockers);
  tell_vehicles_ = (surface.channels & 32) || (blockers.on && blockers.skip_vehicles);
  vehicles_wet_ = surface.vehicles_dry && sky_.vehicles_wet();
}

void WeatherFrame::draw_surface_mask() {
  SceneTargets scene;
  if (!surface_mask_.kept() || !scene_targets(scene)) return;
  const Spent spent(counts_.parts[kMaskPart]);
  session_.target_read(scene.depth);
  if (!begin()) return;
  {
    const features::TimedPart time(timer_, context_.command_buffer(), features::GpuPart::kSurfaceMask);
    surface_ = surface_mask_.draw(device_, context_, session_.draws(),
                                  depth_.take(device_, *scene.depth, "the scene's depth"), *scene.depth);
  }
  end();
  depth_.give_back();
}

void WeatherFrame::take_after_sea() {
  SceneTargets targets;
  if (!scene_targets(targets) || targets.color->msaa) return;
  with_scene(kMaskPart, [&](const SkyPasses::Scene& scene) {
    reflect_.take_after_sea(device_, context_, scene.color, frame_);
  });
}

// What is on the lens, and the window glass's reflection with it.
void WeatherFrame::draw_lens() {
  const bool panes = sky_.lens_due() && reflect_.panes() && world_depth_.of(frame_);
  if (!panes && !sky_.lens_wanted()) return;
  with_scene(kLensPart, [&](const SkyPasses::Scene& scene) {
    gfx::ITextureView* glass = nullptr;
    if (panes && scene.world_depth) {
      // (The size the panes were drawn at, which an upscaled picture no longer has.)
      const gfx::TextureDesc& drawn = scene.depth->GetDesc();
      glass = reflect_.glass(device_, context_, session_.draws(), drawn.Width, drawn.Height);
    }
    if (glass || sky_.lens_wanted()) sky_.draw_lens(scene, glass);
  });
}

bool WeatherFrame::draw_start(const features::DrawStart& draw) {
  if (!on_) return true;
  if (session_.draws().hooks() != all_hooks_) set_hooks(ready_);  // (a gun with a skin came into the hand)
  if (draw.call) call_frame_ = draw.call->frame;
  if (copies_due_) make_copies();
  if (night_.on()) night_.draw_start(draw);
  return !sky_wanted_ || game_sky_.keep(draw);
}

void WeatherFrame::before_resolve(const features::ResolveOutcome& out) {
  if (!on_) return;
  if (night_.on()) {
    const Spent spent(counts_.parts[kNightPart]);
    night_.before_resolve(out, world_depth_.of(frame_) != nullptr);
  }
  // The Resolve that ends the opaque draws, before its copy and its clear: the first person weapon comes after it. The
  // sun's rays want it only when they are to be drawn.
  if (!out.ao_main) return;
  SunRays::Inputs rays;
  if (night_.on() || (sky_wanted_ && sky_.wants_world_depth()) || (wants_sun_rays() && sun_rays_view(rays))) {
    make_world_depth();
  }
}

void WeatherFrame::stage(features::Stage stage, const features::StageInfo& info) {
  if (!on_) return;
  switch (stage) {
    case features::Stage::kOpaqueStart:
      if (scene_.terrain().valid && probe_.wanted()) probe_ground();
      break;
    case features::Stage::kOpaqueSky:
      if (scene_.terrain().valid) {
        terrain_ = scene_.terrain();
        terrain_frame_ = frame_;
        if (sky_wanted_ && (sky_.sky_on() || sky_.fog_on())) {
          with_scene(kSkyPart, [&](const SkyPasses::Scene& scene) { sky_.draw_sky(scene, scene_.terrain()); });
        }
      }
      break;
    case features::Stage::kSurfaceMask:
      if (surface_mask_.on()) draw_surface_mask();
      break;
    case features::Stage::kOpaqueEnd:
      note_view_camera();
      scene_.reset_terrain();
      break;
    case features::Stage::kLateSky: {
      float dome[4][4], eye[3];
      uint64_t seen = 0;
      if (!sky_wanted_ || !(sky_.sky_on() || sky_.fog_on()) || !game_sky_.dome_camera(dome)) break;
      const bool fresh = light_.world_camera(eye, &seen) && seen + 2 >= light_.frame();
      with_scene(kLateSkyPart,
                 [&](const SkyPasses::Scene& scene) { sky_.draw_late_sky(scene, dome, fresh ? eye : nullptr); });
      // (Past the game's sea the picture after the sea is the sky's, for the smoke over the sea that goes on there.)
      if (reflect_.only_sky_since(frame_)) take_after_sea();
      break;
    }
    case features::Stage::kAfterSea:
      if (reflect_.sea_on()) take_after_sea();
      break;
    case features::Stage::kFog:
      if (sky_wanted_ && sky_.fog_on()) draw_fog();
      break;
    case features::Stage::kParticles:
      if (sky_wanted_) draw_falling();
      break;
    case features::Stage::kLens:
      if (sky_wanted_) draw_lens();
      break;
    case features::Stage::kSceneEnd:
      if (sky_wanted_ && sky_.steps_wanted() && begin()) {
        const Spent spent(counts_.parts[kStepsPart]);
        {
          const features::TimedPart time(timer_, context_.command_buffer(), features::GpuPart::kCloudSteps);
          sky_.step(device_, context_);
        }
        end();
      }
      break;
    case features::Stage::kSunRays:
      if (info.in_view && wants_sun_rays()) draw_sun_rays();
      break;
    case features::Stage::kViewEnd:
      wet_.set_in_view(false);
      if (night_.on()) night_.view_end(scene_.depth());
      scene_.view_end();
      break;
    case features::Stage::kNight:
      if (night_.on() && info.drawn) draw_night(*info.drawn);
      break;
    default:
      break;
  }
}

// What the next frame needs to be told of. A frame has thousands of draws: they are asked for while a pass reads the
// scene they show, and now and then for the direction of the map's sun, which the world's hour is told from.
uint32_t WeatherFrame::calls() const {
  uint32_t calls = features::kTellPresent;
  if (!ready_) return calls;
  if (sky_wanted_ || night_seen_ || wants_sun_rays() || probe_.wanted()) {
    calls |= features::kTellStage | features::kTellResolve | features::kTellView | features::kTellDraw |
             features::kTellDrawn;
  }
  if (sky_wanted_ || night_seen_ || copies_due_) calls |= features::kTellDrawStart;
  if (frame_ % kLookEvery == 0) calls |= features::kTellDrawn;
  return calls;
}

// The frame ends; what the next one draws with is set.
void WeatherFrame::present() {
  ++frame_;
  FrameClock::frame();
  const double used_now = used();
  if (used_now - used_before_ > kSlowMs) ++counts_.slow, counts_.slow_ms += used_now - used_before_;
  used_before_ = used_now;
  const Spent spent(counts_.parts[kPresentPart]);
  scene_.present();
  game_sky_.present();
  light_.present();
  if (read_) read_(settings_);
  // The Christmas event's own weather (features/event): its snow here, its sky by the world's hook.
  const bool christmas = api::ChristmasOn();
  if (christmas) event::christmas_snow(&settings_.temperature, &settings_.snow_cover, &settings_.rain_here);
  sky_settings() = {settings_.snow_rates_measured, settings_.snow_lean_measured, settings_.water_level, settings_.sea_of_arran};
  world_.set(settings_.world, scene_.light(), christmas ? &event::christmas_world : nullptr);
  if (ready()) {
    if (frame_ % kLookEvery == 0) tell_memory();
    if (told_ahead_ < 2) tell_ahead();
    late_.settle(settings_, device_, [this](const char* name) { return MakeShader(&device_, name); });
  }
  const bool sky = settings_.sky || settings_.rain_lens || settings_.wetness || settings_.world.world_own ||
                   api::world_set().state.valid || christmas;
  on_ = (sky || wants_sun_rays()) && ready_;
  // A level's first picture has its sky, as the original's: its frame, behind the loading screen, waits for what the
  // threads have not made yet. Until this was so, a player on a busy PC stood half a minute under the game's own sky.
  sky_wanted_ = on_ && sky && sky_.prepare(device_, settings_, world_);
  game_sky_.set_left_out(sky_wanted_ && sky_.hides_game_sky());
  OutdoorLight light;
  OutdoorLightHook::Switches switches;
  float sea = std::numeric_limits<float>::quiet_NaN();
  if (sky_wanted_) {
    light = sky_.light();
    sky_.light_switches(switches);
    sky_.sky().SeaLevel(&sea);
  }
  night_.present(settings_, dark());
  night_seen_ = dark() > 0.0f || extra_lamps().wanted;
  set_masks();
  light_.set(light, switches, sea, sky_wanted_ && (sky_.sky_on() || sky_.fog_on()));
  present_copies();
  const api::HeldFlag held = api::held_flag();
  weapon_special_ = api::weapon_skin() != 0 || held.pole || held.flag;
  set_hooks(ready_);
  if (told_by_) told_by_->set_fog_first(sky_wanted_ && sky_.fog_first());
  const uint32_t wanted = calls();
  told_draws_ += (wanted & features::kTellDrawn) != 0;
  if (told_by_) told_by_->want(this, wanted);
}

// The last terrain seen stays the fog's ground in a view that shows none, as in NativeXRenderer: up at the sky, or close
// to a wall. No draw binds its heightmap then, so it is kept from being let go here. False when there is none: it went
// all the same, or its views were made anew.
bool WeatherFrame::keep_height() {
  if (!terrain_.height.view || !terrain_.height_size) return false;
  const bool now = terrain_frame_ == frame_;
  draw::HostTexture* kept = nullptr;
  if (now || height_serial_) {
    draw::HostTextures* const textures = session_.draws().textures();
    resources::FetchWords words;
    std::memcpy(words.dword, terrain_.height_words, sizeof(words.dword));
    const resources::TextureKey key = resources::texture_key(words, false);
    if (textures && key.valid && terrain_.height.kind == uint8_t(draw::ViewKind::kGuest)) {
      kept = textures->find_or_create(key);
    }
    if (kept && !kept->loaded) kept = nullptr;
  }
  if (now) {
    height_serial_ = kept ? kept->serial : 0;
    return true;
  }
  if (!kept || kept->serial != height_serial_) {
    terrain_.height = features::VertexTextureView();
    height_serial_ = 0;
    return false;
  }
  draw::HostTextures::use(*kept, call_frame_);
  return true;
}

void WeatherFrame::draw_fog() {
  with_scene(kFogPart, [&](const SkyPasses::Scene& scene) {
    SkyPasses::Cover cover;
    const draw::HostDraws::ShadowView& shadows = session_.draws().shadow_view();
    gfx::ITexture* map = nullptr;
    if (shadows.view && shadows.texture && shadows.frame == call_frame_) {
      map = shadow_map_.take(device_, *shadows.texture, shadows.view, shadows.packed, "the sun's shadow map");
    }
    if (map) {
      cover.view = map->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE);
      cover.cascades = session_.draws().soft_shadows().cascades();
      ++counts_.covers;
    }
    SkyPasses::Ground ground;
    if (keep_height()) {
      ground.terrain = &terrain_;
      ground.height = height_.take(device_, terrain_.height, terrain_.height_size, "the terrain's heights");
      context_.game_textures_for_compute();
    }
    SkyPasses::Masks masks;
    masks.surface = surface_;
    if (settings_.snow_in_world) masks.roads = roads_.update(device_, context_, session_.draws(), terrain_);
    if (reflect_.sea_on()) {
      SceneTargets targets;
      if (scene_targets(targets)) {
        masks.sea = reflect_.sea(device_, context_, session_.draws(), scene.depth, *targets.depth);
      }
      if (gfx::ITexture* const after = reflect_.after_sea(frame_); after && same_size(after, scene.color)) {
        masks.sea_after = after->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE);
        masks.sea_covered = reflect_.covered();
      }
    }
    // The draws of a view without terrain have no camera to be placed on the map by. With the snow held by the world the
    // last map stays then; without, they are placed by the last terrain's (as NativeXRenderer does both).
    masks.hold = blockers_.on() && settings_.snow_in_world && terrain_frame_ != frame_;
    if (blockers_.on() && terrain_.partition_count && !masks.hold) {
      masks.blockers = [&](gfx::ITextureView* color, gfx::ITextureView* depth, const double to_map[16], uint32_t size,
                           uint32_t* missing) {
        const uint32_t drawn = blockers_.draw(context_, session_.draws(), color, depth, to_map, size, terrain_, missing);
        if (extra_blockers()) extra_blockers()(&context_, color, depth, to_map, size, ground.terrain, ground.height);
        return drawn;
      };
    }
    SkyPasses::Rooms rooms;
    const std::vector<api::NightRoom>& lit = night_.rooms(sky_.fog_inputs(), rooms.amount);
    rooms.rooms = lit.data(), rooms.count = uint32_t(lit.size());
    sky_.draw_fog(scene, cover, ground, masks, rooms);
    if (masks.sea) tell_sea(masks.sea);
  });
  shadow_map_.give_back();
}

// Where the sea is, for a temporal upscaler (../../temporal/reactive_mask.h).
void WeatherFrame::tell_sea(gfx::ITextureView* mask) {
  gfx::ITexture* const texture = mask->GetTexture();
  const gfx::StateTransitionDesc read(texture, gfx::RESOURCE_STATE_UNKNOWN, gfx::RESOURCE_STATE_SHADER_RESOURCE);
  context_.TransitionResourceStates(1, &read);
  features::motion::ScreenImage& sea = features::temporal::reactive_hints().sea;
  sea.image = texture->image(), sea.sampled = mask->handle();
  sea.width = texture->GetDesc().Width, sea.height = texture->GetDesc().Height;
  sea.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

void WeatherFrame::draw_falling() {
  features::temporal::reactive_hints().falls = false;
  if (view_camera_frame_ != frame_) return;
  Falling::View view;
  view.camera = view_camera_;
  view.width = view_width_, view.height = view_height_;
  if (!sky_.plan_falling(view, frame_)) return;
  features::temporal::reactive_hints().falls = true;
  with_scene(kFallingPart, [&](const SkyPasses::Scene& scene) { sky_.draw_falling(scene); });
}

void WeatherFrame::draw_night(const features::DrawInfo& composite) {
  const Spent spent(counts_.parts[kNightPart]);
  NightPasses::Inputs in;
  if (view_camera_frame_ == frame_) {
    in.camera = &view_camera_;
    in.view_width = view_width_, in.view_height = view_height_;
  }
  in.world_depth = world_depth_.of(frame_);
  in.world_uv[0] = world_depth_uv_[0], in.world_uv[1] = world_depth_uv_[1];
  in.weather = sky_.fog_inputs().weather, in.fog = sky_.fog_inputs().fog;
  sky_.sky().SeaLevel(&in.sea);
  in.timer = timer_;
  night_.draw(composite, in);
}

// The ground's height at a place the game's side asked for: the turned shadows' pivot, the snow under the eye.
void WeatherFrame::probe_ground() {
  const Spent spent(counts_.parts[kGroundPart]);
  const SceneTerrain& t = scene_.terrain();
  if (!begin()) return;
  gfx::ITextureView* const height =
      t.height.view && t.height_size ? height_.take(device_, t.height, t.height_size, "the terrain's heights") : nullptr;
  if (height) context_.game_textures_for_compute();
  {
    const features::TimedPart time(timer_, context_.command_buffer(), features::GpuPart::kGroundProbe);
    probe_.run(device_, context_, t, height, frame_);
  }
  end();
}

// NoteViewCamera: the terrain's camera is the view's.
void WeatherFrame::note_view_camera() {
  const SceneTerrain& t = scene_.terrain();
  if (!t.valid) return;
  view_camera_ = t;
  const draw::GuestSurface* depth = scene_.depth();
  const draw::Target* target = depth ? session_.targets().get(*depth) : nullptr;
  view_width_ = target ? float(target->scale.host_width(kOutputWidth)) : t.viewport.Width;
  view_height_ = target ? float(target->scale.host_height(kOutputHeight)) : t.viewport.Height;
  view_camera_frame_ = frame_;
  ++counts_.cameras;
}

void WeatherFrame::make_world_depth() {
  SceneTargets scene;
  if (world_depth_.of(frame_) || !scene_targets(scene)) return;
  const Spent spent(counts_.parts[kDepthPart]);
  session_.target_read(scene.depth);
  if (!begin()) return;
  if (world_depth_.make(device_, context_, depth_.take(device_, *scene.depth, "the scene's depth"), frame_)) {
    world_depth_uv_[0] = float(scene.depth->scale.host_width(kOutputWidth)) / float(scene.depth->width);
    world_depth_uv_[1] = float(scene.depth->scale.host_height(kOutputHeight)) / float(scene.depth->height);
    ++counts_.world_depths;
  }
  end();
  depth_.give_back();
}

bool WeatherFrame::sun_rays_view(SunRays::Inputs& in) {
  if (view_camera_frame_ != frame_ || sun_rays_state_ < 0) return false;
  const api::WorldState world = world_.now();
  SunRaysView view;
  view.mode = settings_.sun_rays;
  view.flare = settings_.sun_flare;
  view.weather = world.weather;
  view.day_night = world.day_night;
  view.hour = world.hour;
  view.noon_azimuth = world_.noon_azimuth();
  view.light_known = scene_.light().known;
  for (int i = 0; i < 3; ++i) view.light[i] = scene_.light().direction[i];
  view.wvp = view_camera_.wvp;
  view.viewport = view_camera_.viewport;
  for (int i = 0; i < 3; ++i) {
    view.ndc_scale[i] = view_camera_.ndc_scale[i], view.ndc_offset[i] = view_camera_.ndc_offset[i];
  }
  view.view_width = view_width_, view.view_height = view_height_;
  view.disc_light = sky_wanted_ && sky_.sky_on() ? sky_.sky().SunDiscLight() : 0.0f;
  return sun_rays_light(view, in);
}

// ApplySunRays (D279): over the view at its end, before the game's bloom and composite.
void WeatherFrame::draw_sun_rays() {
  SceneTargets scene;
  if (view_camera_frame_ != frame_ || !scene_targets(scene)) return;
  const Spent spent(counts_.parts[kSunRaysPart]);
  SunRays::Inputs in;
  if (!sun_rays_view(in)) {
    ++counts_.sun_rays_nothing;
    return;
  }
  if (sun_rays_state_ == 0) sun_rays_state_ = sun_rays_.Load(&device_) ? 1 : -1;
  if (sun_rays_state_ < 0) return;
  session_.target_read(scene.depth);
  session_.target_write(scene.color);
  if (!begin()) return;
  gfx::ITexture* const color = color_.take(device_, *scene.color, "the scene's colour");
  gfx::ITexture* const depth = depth_.take(device_, *scene.depth, "the scene's depth");
  if (color && depth) {
    in.color = color;
    in.width = scene.color->scale.host_width(kOutputWidth), in.height = scene.color->scale.host_height(kOutputHeight);
    in.depth = depth->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE);
    in.depth_uv[0] = float(scene.depth->scale.host_width(kOutputWidth)) / float(scene.depth->width);
    in.depth_uv[1] = float(scene.depth->scale.host_height(kOutputHeight)) / float(scene.depth->height);
    if (gfx::ITexture* before = world_depth_.of(frame_)) {
      in.world = before->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE);
      in.world_uv[0] = world_depth_uv_[0], in.world_uv[1] = world_depth_uv_[1];
    }
    static const bool soft = features::ops_lean("BF_FEATURES_SOFT_RAYS");  // (0: one sharp side, however far it goes)
    in.soft = soft ? kSoftRays : 0.0f;
    if (sun_rays_.Apply(&context_, in)) ++counts_.sun_rays;
  }
  end();
  color_.give_back();
  depth_.give_back();
}

void WeatherFrame::report(FILE* out) const {
  const SceneView::Counts& seen = scene_.counts();
  std::fprintf(out, "weather: %s%s%s\n", on_ ? "on" : "off", error_.empty() ? "" : ", ", error_.c_str());
  std::fprintf(out,
               "weather frames %llu, told of the draws in %llu, with terrain %llu, with the game's light %llu; view "
               "cameras %llu, world depths %llu, without commands %llu\n",
               static_cast<unsigned long long>(seen.frames), static_cast<unsigned long long>(told_draws_),
               static_cast<unsigned long long>(seen.terrain_frames),
               static_cast<unsigned long long>(seen.light_frames), static_cast<unsigned long long>(counts_.cameras),
               static_cast<unsigned long long>(counts_.world_depths),
               static_cast<unsigned long long>(counts_.no_commands));
  std::fprintf(out, "weather ground heights answered %llu\n", static_cast<unsigned long long>(probe_.answers()));
  std::fprintf(out, "weather sun rays drawn %llu, nothing to draw %llu\n",
               static_cast<unsigned long long>(counts_.sun_rays),
               static_cast<unsigned long long>(counts_.sun_rays_nothing));
  const SkyPasses::Counts& passes = sky_.counts();
  const auto n = [](uint64_t v) { return static_cast<unsigned long long>(v); };
  std::fprintf(out,
               "weather sky %s: skies %llu, late skies %llu, fogs %llu (with the shadow map %llu, without a copy "
               "%llu), clouds over %llu, "
               "falling %llu, lenses %llu (%llu without a copy), storm steps %llu, ground fog steps %llu\n",
               sky_.state(), n(passes.skies), n(passes.late_skies), n(passes.fogs), n(counts_.covers),
               n(passes.fogs_moved), n(passes.over), n(passes.falling), n(passes.lenses), n(passes.lenses_moved),
               n(sky_.fluid_steps()), n(sky_.ground_steps()));
  const NightPasses::Counts& night = night_.counts();
  const NightLamps::Counts& lamps = night_.lamps().counts();
  std::fprintf(out,
               "weather night passes %llu: lights %llu, lamps shown %llu, effects' layers %llu (%llu less the dome); "
               "lamps %u (%u out), rooms %u (%u lit), models with lamps drawn %llu, lit %llu, standing parts seen %llu\n",
               n(night.passes), n(night.lights), n(night.shown), n(night.layers), n(night.layers_alone), lamps.lamps,
               lamps.lamps_out, lamps.rooms, lamps.rooms_lit, n(lamps.model_draws), n(lamps.models_lit), n(lamps.parts));
  for (const std::string& recipe : device_.asked()) std::fprintf(out, "weather recipe\t%s\n", recipe.c_str());
  const SurfaceMask::Counts& mask = surface_mask_.counts();
  std::fprintf(out, "weather surface masks %llu, draws in them %llu, waiting for a pipeline %llu\n", n(mask.masks),
               n(mask.drawn), n(mask.waiting));
  const RoadMap::Counts& roads = roads_.counts();
  std::fprintf(out,
               "weather roads' map begun %llu times, roads drawn into it %llu, waiting for a pipeline %llu, refused %llu, "
               "no camera %llu\n",
               n(roads.begun), n(roads.drawn), n(roads.waiting), n(roads.refused), n(roads.no_camera));
  const BlockerMap::Counts& map = blockers_.counts();
  std::fprintf(out,
               "weather blocker map slices %llu: draws kept %llu, drawn %llu, waiting for a pipeline %llu; left out: "
               "terrain %llu, moving %llu, another slice's %llu, no camera %llu, off the map %llu\n",
               n(map.maps), n(map.kept), n(map.drawn), n(map.waiting), n(map.terrain), n(map.moving), n(map.other_slices),
               n(map.no_camera), n(map.off_map));
  const ReflectMasks::Counts &sea = reflect_.sea_counts(), &panes = reflect_.glass_counts();
  std::fprintf(out,
               "weather reflections: sea's masks %llu, draws in them %llu, waiting for a pipeline %llu, pictures after it "
               "%llu; glass's masks %llu, draws %llu, waiting %llu\n",
               n(sea.masks), n(sea.drawn), n(sea.waiting), n(sea.after), n(panes.masks), n(panes.drawn), n(panes.waiting));
  const SnowGrass::Counts& grass = grass_.counts();
  std::fprintf(out,
               "weather snow on the grass: white %.2f, textures %llu, copies made %llu, drawn with %llu, tints %llu (%llu "
               "waiting for a pipeline)\n",
               grass_.white(), n(grass.textures), n(grass.copies), n(grass.given), n(grass.tinted), n(grass.tints_waiting));
  const WetCopies::Counts& wet = wet_.counts();
  std::fprintf(out,
               "weather wet textures %zu: copies made %llu (%llu of a picture that stays the same), drawn with %llu (%llu "
               "of an HD texture or a skin), highlights %llu, meshes told %llu (%llu without a layout), other pictures left "
               "dry %llu\n",
               wet_.copies().size(), n(wet_.copies().made()), n(wet_.copies().still()), n(wet.given), n(wet.others), n(wet.shone), n(wet.fed),
               n(wet.no_layout), n(wet.replaced));
  const GameSky::Counts& dome = game_sky_.counts();
  std::fprintf(out, "weather game's sky: domes %llu; left out: domes %llu, shapes %llu, others %llu\n", n(dome.domes),
               n(dome.dome_out), n(dome.shapes_out), n(dome.others_out));
  const OutdoorLightHook::Counts lit = light_.counts();
  std::fprintf(out,
               "weather outdoor light %s: constants asked %llu, lit %llu, receivers %llu (%llu found), casters %llu "
               "(%llu unknown), effects %llu, whose light takes the clouds: foam %llu (%llu waited, %zu pictures), smoke %llu\n",
               hooked_[0] ? "on" : "off", n(lit.asked), n(lit.lit), n(lit.receivers), n(lit.found_receivers),
               n(lit.casters), n(lit.casters_unknown), n(lit.effects), n(lit.water), n(lit.water_waiting), light_.water().known(), n(lit.smoke));
  std::fprintf(out, "weather CPU to record %.4f ms a frame, besides %llu frames that made something, %.0f ms in all\n",
               seen.frames > counts_.slow ? (used() - counts_.slow_ms) / double(seen.frames - counts_.slow) : 0.0,
               n(counts_.slow), counts_.slow_ms);
  static const char* const kNames[kParts] = {"sky",      "late sky", "fog",   "falling", "lens",   "steps",  "masks",
                                             "sun rays", "night",    "depth", "ground",  "copies", "present"};
  for (int i = 0; i < kParts; ++i) {
    const Cost& cost = counts_.parts[i];
    if (!cost.times) continue;
    std::fprintf(out, "weather part %-9s %6llu times: %.4f ms a time, the longest %.2f; off the processor %.4f, %.2f\n",
                 kNames[i], n(cost.times), cost.used / double(cost.times), cost.used_worst,
                 cost.away / double(cost.times), cost.away_worst);
  }
  if (counts_.draw.times) {
    const double ns = std::max(counts_.draw.used - counts_.no_draw.used, 0.0) / double(counts_.draw.times) * 1e6;
    std::fprintf(out, "weather CPU of the draws looked at %.1f ns a draw, %.4f ms a frame\n", ns,
                 seen.frames ? ns * double(counts_.draws) / double(seen.frames) * 1e-6 : 0.0);
  }
  std::fprintf(out, "weather CPU of the light's hook %.1f ns a question, %.1f ns a change, %.4f ms a frame\n", lit.ask_ns,
               lit.change_ns, seen.frames ? (lit.ask_ns * double(lit.asked) + lit.change_ns * double(lit.changed)) /
                                                double(seen.frames) * 1e-6 : 0.0);
}

}  // namespace bf::render::weather
