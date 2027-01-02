// See sky_passes.h. The order, the inputs and the rules are NativeXRenderer 0.4.8.14's (renderer.cpp; MIT, Copyright
// (c) 2026 Gustavo Garcia).
#include "ops_lean.h"
#include "sky_passes.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "../../api/api.h"
#include "../../api/feature_switch.h"
#include "../common.h"
#include "arran_hours.h"
#include "fog_settings.h"
#include "pass_times.h"
#include "sea_gleam.h"

namespace bf::render::weather {

namespace {

// What the community night's shows give the world's light (kinds of api::Disco), from the light it has: `c` toward
// `color` at the same brightness times `times`, by `share`.
void toward(float c[3], const float color[3], float times, float share) {
  const float l = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
  const float own = std::sqrt(std::max(0.2126f * color[0] + 0.7152f * color[1] + 0.0722f * color[2], 0.05f));
  for (int i = 0; i < 3; ++i) c[i] += (color[i] / own * l * times - c[i]) * share;
}

}  // namespace

bool SkyPasses::loaded(gfx::IRenderDevice& device) {
  if (load_state_ == 0) load_state_ = sky_.Load(&device) ? 1 : -1;
  return load_state_ > 0;
}

bool SkyPasses::prepare(gfx::IRenderDevice& device, const WeatherSettings& settings, World& world) {
  settings_ = settings;
  world_ = &world;
  lens_due_ = false;
  now_ = world.now();
  sky_on_ = settings_.sky && loaded(device);
  take_settings();
  const bool wanted = now_.fog > 0.001f || now_.ground_fog > 0.001f || now_.weather > 0.45f ||
                      (settings_.sky_debug >= 4 && settings_.sky_debug <= 6) || SeaReflection() ||
                      settings_.rain_lens || settings_.wetness || settings_.sky;
  fog_on_ = wanted && loaded(device);
  if (!steps_wanted()) storm_.rest();
  if (settings_.weather_particles && fog_on_) falling_.make_ahead(device, now_);
  take_light(now_);
  // (What falls is drawn by what the fog's pass knows: nothing without it.)
  return sky_on_ || fog_on_ || light_.on || cycle_dark_ > 0.0f;
}

void SkyPasses::take_settings() {
  const WeatherSettings& s = settings_;
  SetSkyLightning(s.lightning);
  SetParityLightning(s.parity_lightning);
  SetSnowNoLightning(s.snow_no_lightning);
  SetSkyLightningStep(s.lightning_step);
  SetWeatherFixes(s.lightning_shared, s.thunder_shelter);
  SetStrikeByMass(s.cloud_particles && mass_state_ == 1 && sky_on_);
  const std::vector<float> groups = api::player_groups();
  SetStrikeGroups(groups.data(), uint32_t(groups.size() / 2));
  SetSkyDisco(api::disco());
  SetCloudShadows(s.cloud_shadows);
  SetStormSway(s.storm_sway);
  SetWindShake(s.wind_shake);
  sky_.SetStormEdgeSoft(s.storm_edge_soft);
  sky_.SetFrostSpec(s.lens_frost_spec);
  sky_.SetFrostMeasured(s.lens_frost_measured, s.lens_frost_bend);
  static const bool lean_lens = features::feature_on("BF_FEATURES_LEAN_LENS");
  sky_.SetLensLean(lean_lens);
  static const bool lean_wet = features::feature_on("BF_FEATURES_LEAN_WET");
  sky_.SetWetLean(lean_wet);
  static const bool wet_levels = features::feature_on("BF_FEATURES_WET_LEVELS");  // (docs/r2d/reborn-ops-speed.md)
  sky_.SetWetLevelsLean(lean_wet && wet_levels);
  sky_.SetLensLooks(s.lens_textured, s.lens_frost, s.lens_frost_layer, s.lens_sparse);
  sky_.SetWeaponWetPlain(s.weapon_wet_plain);
  SetCloudBuffet(s.cloud_buffet);
  SetEyeOnFoot(api::eye_on_foot());
  SetEyeInWorld(api::eye_in_world());
  SetPhysicalSky(s.physical_sky);
  SetCloudSize(float(s.cloud_width), float(s.cloud_depth), float(s.cloud_rain));
  SetCloudKinds(float(s.cloud_deck), float(s.cloud_deck_height), float(s.cloud_deck_depth), float(s.cloud_shear));
  SetCloudLayers(s.cloud_weather, float(s.cloud_mid), float(s.cloud_high));
  SetAurora(float(s.aurora));
  SetSkyDate(now_.day_night ? s.date : 0, float(s.latitude), now_.hour);
  SetOvercastLight(float(s.overcast_light));
  SetRainMap(float(s.rain_here), float(s.ground_wet));
  SetWindLocal(float(s.wind_local));
  SetFogGlow(float(s.fog_glow));
  SetSnow(float(s.temperature), float(s.snow_cover));
  SetAirHaze(float(s.air_haze));
  SetHaze(float(s.haze), float(s.haze_blur));
  const bool reflections = s.reflection_mode >= 0 ? s.reflection_mode >= 1 : s.reflections;
  SetSeaReflection(reflections && sky_on_);
  SetHorizonHaze(s.horizon_haze && sky_on_);
}

bool SkyPasses::sea_reflects() const { return SeaReflection(); }
bool SkyPasses::own_sea_sky() const { return SeaReflection() || (settings_.sea_sky && sky_on_); }

void SkyPasses::light_switches(OutdoorLightHook::Switches& out) const {
  out.own_glass_reflection = glass_reflects();
  out.own_sea_reflection = sea_reflects();
  out.own_sea_sky = own_sea_sky();
  out.sea_game_light = settings_.sea_game_light;
  out.ground_relief = settings_.ground_relief;
  out.ground_relief_game_sun = settings_.ground_relief_game_sun;
  out.ground_relief_strength = float(settings_.ground_relief_strength);
  out.ground_relief_game_sun_weight = float(settings_.ground_relief_game_sun_weight);
  out.ground_relief_terrain_weight = float(settings_.ground_relief_terrain_weight);
  out.sun_source = settings_.sun_source;
  out.flash_level = api::FlashLevel();
  out.own_sky = hides_game_sky();
  out.effects_sky_light = float(settings_.effects_sky_light);
}

// The light the game's own shaders draw with at this hour and weather (outdoor_light.h).
void SkyPasses::take_light(const api::WorldState& world) {
  light_ = OutdoorLight();
  cycle_dark_ = 0.0f;
  static const bool fog_first = features::feature_on("BF_FEATURES_FOG_FIRST");
  const float fog_a_metre = FogThickness(world.fog, world.weather);
  const bool thick = fog_a_metre > 0.0005f;
  fog_first_ = fog_first && fog_on_ && settings_.sea_of_arran && (!thick || (world.day_night && settings_.sky_light));
  if (world.day_night) {
    const float t = std::clamp((SkyLightAt(world.hour, world.weather).sun_elevation - 4.0f) / -10.0f, 0.0f, 1.0f);
    cycle_dark_ = t * t * (3.0f - 2.0f * t);
  }
  if (!world.day_night || !settings_.sky_light) return;
  SkyLight at = SkyLightUnderClouds(world.hour, world.weather);
  // (Its way back: docs/r2d/sky.md, "The hours on the Isle of Arran".)
  static const bool hours = features::feature_on("BF_FEATURES_ARRAN_HOURS");
  const bool arran = hours && settings_.sea_of_arran;
  if (arran) arran_hours(at);
  light_.on = true;
  light_.sea = at.sea;
  // (Its way back: docs/r2d/sky.md, "The golden sea in a storm".)
  static const bool gleam = features::feature_on("BF_FEATURES_SEA_GLEAM");
  if (gleam) light_.sea_gleam = sea_gleam(at, world.hour);
  // The same for smoke, dust and spray in the air: TekRantGaming's word of 26 December, "Yes, turn it on".
  static const bool smoke = features::feature_on("BF_FEATURES_STORM_SMOKE");
  if (arran) {
    light_.effect = arran_effects(at);
    light_.effect_water = gleam, light_.effect_smoke = smoke;
  } else if ((gleam || smoke) && at.sea >= 0.0f && SunThroughClouds(world.hour) < 1.0f) {
    light_.effect = effect_light(at, world.hour);
    light_.effect_water = gleam, light_.effect_smoke = smoke;
  }
  // In thick fog on the Isle of Arran each thing one can see through fades by its own distance, and the fog lies under them. The fog's
  // pass goes by the depth, and of a column of smoke the game writes only the thickest parts into that. So in a storm a grey scrap hung
  // in the air, and the rest of the column and its fire had the fog of the sky behind them and were gone (sky.md, "Smoke in the fog").
  // By a clear day it was the air's haze: the hills behind a column stood on its smoke as a grey shape.
  if (fog_first_ && thick) light_.fog_a_metre = fog_a_metre;
  light_.game_sky = !sky_on_;
  const float snow = 1.0f + 0.5f * std::max(sky_.SnowHere(), 0.0f);
  for (int i = 0; i < 3; ++i) {
    light_.key[i] = at.key[i], light_.sky[i] = at.sky[i], light_.ground[i] = at.ground[i] * snow;
    light_.painted[i] = at.painted[i];
  }
  if (const float flash = SkyFlashAt(world.cloud_seconds, world.storm).light; flash > 0.0f) {
    constexpr float kTint[3] = {0.72f, 0.8f, 1.0f};
    for (int i = 0; i < 3; ++i) {
      light_.sky[i] += flash * 0.9f * kTint[i];
      light_.ground[i] += flash * 0.6f * kTint[i];
      light_.painted[i] += flash * 0.5f * kTint[i];
    }
  }
  if (float glow[3]; AuroraGlow(at.sun_elevation, world.cloud_seconds, glow)) {
    for (int i = 0; i < 3; ++i) {
      light_.sky[i] += glow[i], light_.ground[i] += 0.4f * glow[i], light_.painted[i] += 0.5f * glow[i];
    }
  }
  const api::Disco disco = api::disco();
  if (disco.theme == 1 && disco.theme_amount > 0.001f) {
    const float share = std::clamp(disco.theme_amount, 0.0f, 1.0f) * 0.85f;
    constexpr float kKey[3] = {0.85f, 0.588f, 1.0f}, kSky[3] = {0.7f, 0.362f, 1.0f}, kGround[3] = {1.0f, 0.4f, 0.775f};
    toward(light_.key, kKey, 2.0f, share);
    toward(light_.sky, kSky, 2.3f, share);
    toward(light_.ground, kGround, 2.1f, share);
    toward(light_.painted, kSky, 2.0f, share);
  }
  if ((disco.show == 2 || disco.show == 3) && disco.show_amount > 0.001f) {
    const float share = std::clamp(disco.show_amount, 0.0f, 1.0f) * 0.55f;
    const float beat = 1.2f + 2.2f * std::clamp(disco.pulse, 0.0f, 1.0f);
    toward(light_.key, disco.color, beat, share);
    toward(light_.sky, disco.color, 1.2f * beat, share);
    toward(light_.ground, disco.color, beat, share);
    toward(light_.painted, disco.color, beat, share);
  }
  if (settings_.sky_sun_moves) {
    const bool moon = at.sun_elevation < -1.5f;
    constexpr float kRad = 3.14159265f / 180.0f;
    light_.turn = true;
    light_.azimuth = (world_->noon_azimuth() - at.sun_turn + (moon ? 180.0f : 0.0f)) * kRad;
    light_.elevation = std::max(moon ? -at.sun_elevation : at.sun_elevation, 5.0f) * kRad;
    if (moon && SkyDated()) {  // the moon where it is on that date
      float to[3], power = 1.0f;
      NightLightFrom(world.hour, to, power);
      light_.azimuth = std::atan2(to[0], to[2]);
      light_.elevation = std::max(std::asin(std::clamp(to[1], -1.0f, 1.0f)), 5.0f * kRad);
    }
    // Under heavy cloud, and in snow, the light comes from overhead.
    light_.steep = std::clamp((world.weather - 0.55f) / 0.4f, 0.0f, 1.0f);
    light_.steep = std::max(light_.steep, std::clamp((sky_.SnowFallingHere() - 0.1f) / 0.4f, 0.0f, 1.0f));
  }
}

void SkyPasses::world_inputs(Sky::Inputs& in) {
  now_ = world_->now();
  in.seconds = now_.cloud_seconds, in.evolve = now_.cloud_evolve;
  in.weather = now_.weather;
  storm_.give(now_, world_->snaps(), in);
  const bool mass = settings_.cloud_particles && sky_on_ && mass_state_ == 1 && mass_.View();
  in.cloud_mass = mass ? mass_.View() : nullptr;
  if (mass) {
    in.cloud_mass_origin[0] = mass_.origin()[0], in.cloud_mass_origin[1] = mass_.origin()[1];
    in.cloud_mass_size = CloudMass::kSize;
  }
  in.fog = now_.fog, in.ground_fog = now_.ground_fog;
  in.ground_fog_height = now_.ground_fog_height, in.ground_fog_sparse = now_.ground_fog_sparse;
  in.wind = now_.wind, in.hour = now_.hour;
  in.sun_azimuth = world_->noon_azimuth();
  in.coverage = now_.cloud_cover;
  in.exposure = float(settings_.sky_exposure);
  in.debug = settings_.sky_debug;
  in.cloud_height = now_.cloud_height;
  wakes_.give(sky_, in);
}

void SkyPasses::apply_sky(const Scene& scene, Sky::Inputs& in, uint64_t& count) {
  in.color = scene.color;
  in.depth_srv = scene.depth->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE);
  in.skip_hidden_clouds = true;
  in.checker_clouds = settings_.cloud_checkerboard;
  in.cloud_history_depth = settings_.cloud_history_depth;
  // (What makes the march cheaper here than in the original, and its way back: docs/r2d/sky.md, "What the clouds cost".)
  static const bool quick = features::feature_on("BF_FEATURES_QUICK_CLOUDS");
  static const char* const tiles = std::getenv("BF_FEATURES_CLOUD_TILES");  // (likewise; =turns, for a measurement: by feature_turn())
  static const bool with_tiles = features::feature_on("BF_FEATURES_CLOUD_TILES"), tile_turns = tiles && *tiles == 't';
  in.cloud_tiles = quick && (tile_turns ? features::feature_turn().load(std::memory_order_relaxed) : with_tiles);
  in.cloud_reach = quick, in.cloud_storm_kept = !quick;
  static const bool clear = features::feature_on("BF_FEATURES_CLEAR_SKY");  // (docs/r2d/reborn-ops-speed.md)
  in.clear_sky = clear;
  static const bool even = features::feature_on("BF_FEATURES_EVEN_CLOUD_SHADOW");  // ("The clouds' shadow map, evenly")
  in.cloud_shadow_even = even;
  static const bool slow_shadow = features::ops_lean("BF_FEATURES_SLOW_CLOUD_SHADOW");  // (docs/r2d/reborn-ops-speed.md)
  in.cloud_shadow_slow = slow_shadow;
  static const bool by_clock = features::ops_lean("BF_FEATURES_SKY_BY_CLOCK");  // (docs/r2d/reborn-ops-speed.md)
  in.small_by_clock = by_clock;
  static const bool slow_light = features::ops_lean("BF_FEATURES_SLOW_CLOUD_LIGHT");  // (likewise)
  in.cloud_light_slow = slow_light;
  static const bool lean_light = features::ops_lean("BF_FEATURES_LEAN_CLOUD_LIGHT");  // (likewise)
  in.cloud_light_lean = lean_light;
  // In a closed storm with its haze the clouds are marched in half of their texels a frame, as Potato and Low have them
  // in every weather. There the two ways can not be told apart (docs/r2d/reborn-ops-speed.md, "The clouds of a closed
  // storm"). Not in a hurricane with its rims and its eye, nor in a flash, nor under the event's coloured lights.
  static const bool storm_half = features::ops_lean("BF_FEATURES_STORM_CLOUDS_HALF");
  const bool closed = now_.weather >= 0.85f && now_.fog >= 0.3f && now_.storm_type != 1;
  // And in fewer steps where they stand behind thick haze.
  static const bool haze_steps = features::ops_lean("BF_FEATURES_CLOUD_HAZE_STEPS");
  in.cloud_haze_steps = haze_steps && closed;
  if (storm_half && closed && !in.checker_clouds && api::disco().show_amount <= 0.001f &&
      SkyFlashAt(now_.cloud_seconds, now_.storm).light <= 0.0f)
    in.checker_clouds = in.checker_storm = true;
  PassTimes::frame(*scene.device, *scene.context);
  if (sky_.Apply(scene.context, in)) ++count;
}

void SkyPasses::draw_sky(const Scene& scene, const SceneTerrain& terrain) {
  Sky::Inputs in;
  if (!sky_camera(terrain, scene.width, scene.height, in)) return;
  eye_.track(in.eye, true);
  note_listener(in.eye, in.forward);
  room_depth(terrain, in);
  world_inputs(in);
  if (sky_on_) apply_sky(scene, in, counts_.skies);
  last_sky_ = in, last_sky_known_ = true;
  fog_in_ = in;
}

void SkyPasses::draw_late_sky(const Scene& scene, const float dome[4][4], const float* eye) {
  if (!last_sky_known_) return;
  Sky::Inputs in = last_sky_;
  if (!dome_camera(dome, in)) return;
  if (eye) std::memcpy(in.eye, eye, sizeof(in.eye));
  eye_.track(in.eye, eye != nullptr);
  note_listener(in.eye, in.forward);
  world_inputs(in);
  if (sky_on_) apply_sky(scene, in, counts_.late_skies);
  fog_in_ = in;
}

void SkyPasses::fog_switches(Sky::Inputs& in) const {
  fog_settings(settings_, in);
  in.sea_light = light_.on && light_.sea >= 0.0f ? light_.sea : 1.0f;
  in.sea_glitter = light_.on && light_.sea_gleam >= 0.0f ? std::min(light_.sea_gleam, in.sea_light) : in.sea_light;
  in.hour_sun[1] = 0.0f;
  if (light_.on && light_.turn && sea_hour_sun()) {
    const float across = std::cos(light_.elevation);
    in.hour_sun[0] = across * std::sin(light_.azimuth), in.hour_sun[1] = std::sin(light_.elevation), in.hour_sun[2] = across * std::cos(light_.azimuth);
  }
  // (What makes the pass cheaper here than in the original, and its way back: docs/r2d/sky.md, "What the fog costs".)
  static const bool lean = features::feature_on("BF_FEATURES_LEAN_FOG");
  in.fog_lean = lean;
  static const bool shafts = features::ops_lean("BF_FEATURES_SHAFTS_IN_HAZE");  // (0: the far rain marched behind any haze)
  in.shafts_in_haze = shafts;
  in.curtains_off = api::ChristmasOn();  // D639: no far curtains of snow in the Christmas event
  in.particles_drawn = int(falling_.drawn());
  in.ring_cells = falling_.rings();
  in.grass_white = grass_white_;
}

void SkyPasses::masks_wanted(SurfaceMask::Wants& surface, BlockerMap::Wants& blockers, uint64_t frame) const {
  const WeatherSettings& s = settings_;
  const bool snow = sky_.SnowGrassTarget() > 0.001f, wet = sky_.RainOrWetHere() > 0.001f;
  const bool ground = (s.snow_grass_neutral || s.snow_grass_match || s.snow_foliage || s.snow_roads) && snow;
  const bool puddles = s.puddle_ground_only && wet;
  surface.channels = uint8_t((ground ? 7 : 0) | ((s.runoff_keep_out && wet) || puddles ? 8 : 0) |
                             (s.wet_darken_only_cloth && wet ? 16 : 0) | (s.snow_off_vehicles && snow ? 32 : 0) |
                             (s.snow_deck_light && snow ? 64 : 0));
  surface.vehicles_dry = puddles;
  surface.near_side = s.surface_mask_near;
  // The snow held by the world: the roads come from a map of the level (road_map.h), not from the view's mask.
  surface.in_world = s.snow_in_world && ground;
  if (surface.in_world) surface.channels &= uint8_t(~2u);
  surface.mips = s.snow_roads && s.snow_roads_smooth && !s.snow_in_world;
  blockers.on = sky_on_ && sky_.BlockerDue(frame);
  blockers.slice = sky_.BlockerSlice(), blockers.slices = sky_.BlockerSlices();
  blockers.skip_grass = s.snow_open_above && snow;
  blockers.skip_vehicles = s.snow_no_vehicle_lee && (snow || sky_.SnowFallingHere() > 0.001f);
  blockers.by_place = s.snow_steady_tops;
}

float SkyPasses::weapon_wet() const {
  return settings_.wetness && load_state_ > 0 ? sky_.weapon_wet_count() * sky_.weapon_wet_show() : 0.0f;
}
bool SkyPasses::vehicles_wet() const { return weapon_wet() >= 0.01f; }

float SkyPasses::snow_on_grass() const {
  if (!settings_.snow_grass || load_state_ <= 0) return 0.0f;
  const bool now = FrameClock::now() - sky_.SnowGrassAt() < std::chrono::seconds(3);
  return now ? sky_.SnowGrassTarget() : 0.0f;
}

void SkyPasses::draw_fog(const Scene& scene, const Cover& cover, const Ground& ground, const Masks& masks,
                         const Rooms& rooms) {
  lens_due_ = true;
  Sky::Inputs& in = fog_in_;
  fog_switches(in);  // (before the blocker map, which asks whether the snow is held by the world)
  in.road_map = masks.roads;
  in.color = scene.color;
  in.depth_srv = scene.depth->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE);
  in.world_depth = scene.world_depth ? scene.world_depth->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
  in.cover = cover.view;
  if (cover.cascades) std::memcpy(in.cover_m, cover.cascades, sizeof(in.cover_m));
  if (sky_on_) {
    SkySectionBegin(kCloudsOverSection);
    if (sky_.CloudsOver(scene.context, in)) ++counts_.over;
    SkySectionEnd(kCloudsOverSection);
  }
  sky_.planar = nullptr, sky_.planar_depth = nullptr;
  if (masks.hold) sky_.BlockerHold();
  if (masks.blockers) {
    gfx::ITextureView *map = nullptr, *depth = nullptr;
    double to_map[16];
    uint32_t size = 0, missing = 0;
    bool fresh = false;
    if (sky_.BlockerTarget(in, &map, &depth, to_map, &size, &fresh)) {
      constexpr auto kTransition = gfx::RESOURCE_STATE_TRANSITION_MODE_TRANSITION;
      const float zero[4] = {};
      SkySectionBegin(kBlockerSection);
      scene.context->SetRenderTargets(0, nullptr, nullptr, kTransition);
      scene.context->ClearRenderTarget(map, zero, kTransition);
      if (fresh) scene.context->ClearDepthStencil(depth, gfx::CLEAR_DEPTH_FLAG, 0.0f, 0, kTransition);
      const uint32_t drawn = masks.blockers(map, depth, to_map, size, &missing);
      sky_.BlockerDrawn(drawn, settings_.snow_steady_tops ? missing : 0, scene.context, &in);
      SkySectionEnd(kBlockerSection);
      ++counts_.blocker_slices;
    }
  }
  sky_.sea_mask = masks.sea, sky_.sea_after = nullptr, sky_.sea_floor = nullptr;
  sky_.sea_covered = masks.sea && masks.sea_after && masks.sea_covered;
  if (masks.sea) {
    sky_.sea_mask_uv[0] = scene.depth_uv[0], sky_.sea_mask_uv[1] = scene.depth_uv[1];
    sky_.sea_after = masks.sea_after;
    const gfx::TextureDesc& color = scene.color->GetDesc();
    if (scene.world_depth && scene.world_depth->GetDesc().Width == color.Width &&
        scene.world_depth->GetDesc().Height == color.Height) {
      sky_.sea_floor = in.world_depth;
    }
  }
  in.surface_mask = masks.surface;
  in.terrain = nullptr, in.terrain_size = 0.0f;
  if (ground.terrain && ground.height) {
    const SceneTerrain& t = *ground.terrain;
    in.terrain = ground.height;
    std::memcpy(in.terrain_scale, t.scale, sizeof(in.terrain_scale));
    std::memcpy(in.terrain_offset, t.offset, sizeof(in.terrain_offset));
    std::memcpy(in.terrain_uv, t.uv, sizeof(in.terrain_uv));
    in.terrain_size = float(t.height_size);
    in.terrain_decode = height_decode(t);
  }
  GroundField::Settings field;
  field.on = settings_.fog_push, field.wind_fog = settings_.wind_fog;
  ground_.step(*scene.device, *scene.context, sky_, field, in);
  in.rooms = rooms.rooms, in.room_count = rooms.count, in.room_amount = rooms.amount;
  in.room_debug = settings_.night_rooms_debug;
  SkySectionBegin(kFogSection);
  in.fog_beside = scene.beside;
  if (sky_.Fog(scene.context, in, scene.other)) ++counts_.fogs;
  if (sky_.fog_moved()) {
    scene.moved();
    if (!counts_.fogs_moved++) say("sky: the haze is drawn beside the scene, without a copy of it");
  }
  SkySectionEnd(kFogSection);
  if (const uint64_t made = sky_.FogConstantsMade(); made != fog_made_) fog_made_ = made, fog_made_frame_ = scene.frame;
  api::set_cloud_buffet(CloudBuffet());
}

bool SkyPasses::plan_falling(const Falling::View& view, uint64_t frame) {
  falls_ = false;
  if (!settings_.weather_particles) {
    falling_.none_drawn();
    return false;
  }
  const bool fresh = fog_made_ > 0 && frame - fog_made_frame_ <= 2;
  if (!falling_.plan(sky_, view, world_->now(), fog_in_, fresh, api::FlashLevel(), settings_)) {
    falling_.none_drawn();
    return false;
  }
  return falls_ = !falling_.nothing();
}

void SkyPasses::draw_falling(const Scene& scene) {
  Falling::Scene out;
  out.color = scene.color;
  out.depth = scene.depth->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE);
  out.world_depth = scene.world_depth ? scene.world_depth->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
  out.width = scene.width, out.height = scene.height;
  for (int i = 0; i < 2; ++i) out.color_uv[i] = scene.color_uv[i], out.depth_uv[i] = scene.depth_uv[i];
  if (falling_.draw(*scene.device, *scene.context, sky_, out)) ++counts_.falling;
}

bool SkyPasses::lens_wanted() const {
  const bool drops = settings_.rain_lens;
  return lens_due_ && ((drops && sky_.lens_wet() >= 0.01f) || sky_.sway() >= 0.005f || sky_.shoving() ||
                       (drops && sky_.frost() >= 0.005f));
}

void SkyPasses::draw_lens(const Scene& scene, gfx::ITextureView* panes) {
  lens_due_ = false;
  Sky::GlassInputs glass;
  glass.mask = panes;
  glass.cockpit = api::night_vehicle_seated();
  if ((glass.cockpit || panes) && scene.world_depth) {
    glass.world_depth = scene.world_depth->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE);
    glass.view_depth = scene.depth->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE);
    for (int i = 0; i < 2; ++i) glass.world_uv[i] = glass.view_uv[i] = scene.depth_uv[i];
  }
  if (sky_.Lens(scene.context, scene.color, scene.width, scene.height, settings_.rain_lens,
                glass.world_depth ? &glass : nullptr, scene.other)) {
    if (sky_.lens_moved()) {
      scene.moved();
      if (!counts_.lenses_moved++) say("sky: the lens is drawn beside the view, without a copy of it");
    }
    ++counts_.lenses;
  }
}

bool SkyPasses::steps_wanted() const {
  return sky_on_ && (settings_.cloud_particles || (settings_.fluid_storm && World::storm_of(now_).on));
}

void SkyPasses::step(gfx::IRenderDevice& device, gfx::IDeviceContext& context) {
  storm_.step(device, context, sky_, world_->now(), sky_on_ && settings_.fluid_storm);
  if (!settings_.cloud_particles || !sky_on_) return;
  // The clouds' mass as particles, 20 steps a second.
  if (mass_state_ == 0) mass_state_ = mass_.Initialize(&device) ? 1 : -1;
  gfx::ITextureView* weather = nullptr;
  float drift[2] = {}, scale = 1.0f;
  if (mass_state_ < 0 || !sky_.CloudMap(&weather, drift, &scale) || !weather) return;
  const auto now = std::chrono::steady_clock::now();
  const double frame =
      mass_last_.time_since_epoch().count() ? std::chrono::duration<double>(now - mass_last_).count() : 0.0;
  mass_last_ = now;
  mass_owed_ += frame < 0.5 ? frame : 0.0;
  if (mass_owed_ < 1.0 / 20.0) return;
  CloudMass::Step step;
  step.eye[0] = fog_in_.eye[0], step.eye[1] = fog_in_.eye[2];
  step.dt = float(std::min(mass_owed_, 0.2)), step.scale = scale, step.weather = weather;
  mass_owed_ = 0.0;
  step.drift[0] = drift[0], step.drift[1] = drift[1];
  step.wind[0] = -6.0f * scale, step.wind[1] = -3.0f * scale;
  step.seconds = fog_in_.seconds;
  if (fog_in_.storm_b[2] > 0.5f) {
    step.storm[0] = fog_in_.storm_a[0], step.storm[1] = fog_in_.storm_a[1];
    step.storm[2] = fog_in_.storm_a[3], step.storm[3] = fog_in_.storm_b[0];
    step.storm_eye = fog_in_.storm_a[2];
  }
  mass_.Advance(&context, step);
}

void SkyPasses::release() {
  sky_.FinishLoading();
  falling_.release();
  ground_.release();
  storm_.release();
  mass_ = CloudMass();
  mass_state_ = 0;
  last_sky_ = fog_in_ = Sky::Inputs();
  last_sky_known_ = false;
}

}  // namespace bf::render::weather
