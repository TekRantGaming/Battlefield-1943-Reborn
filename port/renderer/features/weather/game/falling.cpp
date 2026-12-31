// See falling.h. The inputs are NativeXRenderer 0.4.8.12's (renderer.cpp; MIT, Copyright (c) 2026 Gustavo Garcia).
#include "falling.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include "../../api/feature_switch.h"
#include "../../sky/strikes.h"
#include "../../sky/sun_rays_view.h"
#include "../weather_emitters.h"
#include "sky_camera.h"
#include "weathersphere.h"

namespace bf::render::weather {

namespace {

void unit(float* v) {
  const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  if (l > 1e-12f) v[0] /= l, v[1] /= l, v[2] /= l;
}

ParticleSettings particle_settings(const WeatherSettings& s) {
  ParticleSettings p;
  p.rain = s.particle_rain, p.splashes = s.particle_splashes, p.drips = s.particle_drips, p.snow = s.particle_snow;
  p.sleet = s.particle_sleet, p.snow_blowing = s.snow_blowing, p.snow_stuck = s.snow_stuck;
  p.opening_drips = s.opening_drips, p.splash_one_event = s.splash_one_event, p.splash_crisp = s.splash_crisp;
  p.splash_dense = s.splash_dense, p.splash_soft = s.splash_soft, p.splash_presence = s.splash_presence;
  p.splash_kit = s.splash_kit, p.eave_drips_seen = s.eave_drips_seen, p.clear_water = s.particle_clear_water;
  p.rain_width_measured = s.rain_width_measured, p.rain_kit_volume = s.rain_kit_volume;
  p.snow_measured = s.snow_measured, p.snow_look_measured = s.snow_look_measured, p.snow_dense = s.snow_dense;
  p.snow_one_look = s.snow_one_look, p.snow_count_measured = s.snow_count_measured;
  p.snow_to_ground = s.snow_to_ground, p.snow_count_scale = s.snow_count_scale, p.quality = s.particle_quality;
  return p;
}

}  // namespace

float cloud_base(const Sky& sky, const api::WorldState& world, const float eye[3], bool from_the_sea) {
  if (!from_the_sea) return world.cloud_height;
  float sea = 0.0f;
  if (!sky.SeaLevel(&sea)) sea = eye[1] - 30.0f;
  return sea + std::clamp(world.cloud_height, 100.0f, 3000.0f);
}

void Falling::make(gfx::IRenderDevice& device) {
  if (state_) return;
  if (!making_.valid()) {
    making_ = std::async(std::launch::async, [this, &device] { return particles_.Load(&device, 1u << 18, 1u << 12); });
  } else if (making_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    state_ = making_.get() ? 1 : -1;
  }
}

void Falling::make_ahead(gfx::IRenderDevice& device, const api::WorldState& world) {
  // Rain falls from a weather of 0.55 up, which a clear sky reaches in 14 seconds at the least (world.cpp).
  if (making_.valid() || world.weather > 0.2f || world.storm > 0.0f) make(device);
}

bool Falling::plan(const Sky& sky, const View& view, const api::WorldState& world, const Sky::Inputs& fog_in,
                   bool fog_fresh, int flash_level, const WeatherSettings& s) {
  if (state_ < 0) return false;
  const SceneCamera& cam = view.camera;
  double inv[3][3];
  float to_ndc[4];
  if (!inverse_xyw(cam.wvp, inv) ||
      !view_to_ndc(to_ndc, 1.0f, 1.0f, view.width, view.height, cam.viewport, cam.ndc_scale, cam.ndc_offset) ||
      to_ndc[0] == 0.0f || to_ndc[1] == 0.0f) {
    return false;
  }
  const double seconds = world.cloud_seconds;
  const float dt =
      last_seconds_ < 0.0 || seconds < last_seconds_ ? 0.0f : float(std::min(seconds - last_seconds_, 0.1));
  last_seconds_ = seconds;
  in_ = WeatherParticles::Inputs();
  const double t[3] = {cam.wvp[0][3], cam.wvp[1][3], cam.wvp[3][3]};
  for (int r = 0; r < 3; ++r) in_.eye[r] = float(-(inv[r][0] * t[0] + inv[r][1] * t[1] + inv[r][2] * t[2]));
  float forward[3];
  for (int r = 0; r < 3; ++r) {
    in_.right[r] = float(inv[r][0]), in_.up[r] = float(inv[r][1]), forward[r] = float(inv[r][2]);
  }
  unit(in_.right), unit(in_.up), unit(forward);
  // The world's clip matrix of the view's part of the target, its depth half of w.
  const float(*m)[4] = cam.wvp;
  for (int c = 0; c < 4; ++c) {
    in_.view_proj[c * 4 + 0] = 2.0f / to_ndc[0] * m[0][c] - (2.0f * to_ndc[2] / to_ndc[0] + 1.0f) * m[3][c];
    in_.view_proj[c * 4 + 1] = -2.0f / to_ndc[1] * m[1][c] + (2.0f * to_ndc[3] / to_ndc[1] + 1.0f) * m[3][c];
    in_.view_proj[c * 4 + 2] = 0.5f * m[3][c];
    in_.view_proj[c * 4 + 3] = m[3][c];
  }

  Sky::ParticleWorldNow now;
  const bool known = fog_fresh && sky.ParticleWorld(now);
  ParticleWeather weather;
  weather.known = known, weather.rain = now.rain, weather.snow = now.snow, weather.wet = now.wet;
  weather.wind_way[0] = now.wind_way[0], weather.wind_way[1] = now.wind_way[1], weather.wind_speed = now.wind_speed;
  float ground = 0.0f;
  if (known && now.snow > 0.001f && s.snow_to_ground && api::CameraGround(fog_in.eye[0], fog_in.eye[2], &ground)) {
    weather.ground_known = true, weather.eye_above_ground = fog_in.eye[1] - ground;
  }
  const ParticleEmitters e = particle_emitters(weather, seconds, particle_settings(s));
  count_ = e.count;
  weather_ = e.count > ParticleEmitters::kBolts;
  for (int k = 0; k < e.count; ++k) {
    std::memcpy(emitters_[k].numbers, e.numbers[k], sizeof(e.numbers[k]));
    emitters_[k].slots = e.slots[k];
    if (k >= ParticleEmitters::kBolts) in_.spawn[k] = ws_spawn_count(e.rates[k], dt, &carries_[k]);
  }
  if (weather_) {
    WeatherParticles::Inputs::World& w = in_.world;
    std::memcpy(w.block, now.block, sizeof(w.block));
    w.block[2][2] = now.puddles ? 1.0f : 0.0f;
    w.blocker = now.blocker;
    w.puddle_noise = now.puddle_noise;
    if (fog_in.terrain && fog_in.terrain_size > 0.0f) {
      w.terrain = fog_in.terrain;
      std::memcpy(w.terr[0], fog_in.terrain_scale, 16), std::memcpy(w.terr[1], fog_in.terrain_offset, 16);
      std::memcpy(w.terr[2], fog_in.terrain_uv, 16);
      w.terr[3][0] = fog_in.terrain_size, w.terr[3][1] = fog_in.terrain_decode, w.terr[3][2] = 1.0f;
    }
    w.weather[0] = now.rain, w.weather[1] = now.snow, w.weather[2] = now.wet, w.weather[3] = e.gust;
    w.drift[0] = e.drift[0], w.drift[1] = 0.0f, w.drift[2] = e.drift[1], w.drift[3] = e.wind_speed;
    std::copy(now.ambient, now.ambient + 3, in_.ambient);
    std::copy(now.sun, now.sun + 3, in_.sun_color);
    float sea = 0.0f;
    if (sky.SeaLevel(&sea)) in_.sea_level = sea;
    in_.depth_hits = s.particle_depth_hits, in_.projected_streaks = s.particle_streaks_projected;
    in_.eave_lips = s.eave_lips, in_.bolt_world = s.bolt_world, in_.runoff_keep_out = s.runoff_keep_out;
    in_.surface_mask = fog_in.surface_mask;
    in_.eave_edge = s.eave_edge, in_.sprite_cells = s.sprite_cells, in_.crown_up = s.crown_upright;
    in_.clear_splashes = s.particle_clear_splashes, in_.clear_unbent = s.particle_clear_unbent;
  }

  // The measured strikes: one bolt each, two emitters by turns.
  const float base = cloud_base(sky, world, in_.eye, s.bolt_cloud_base);
  SetStrikeView(in_.eye, forward, base);
  bolts_ = bolts_near_ = false;
  if (s.parity_lightning && s.lightning && flash_level < 2) {
    WsParityStrike strikes[2];
    const uint32_t n = ws_parity_strikes(seconds, ParityThunderFor(std::max(world.storm, world.weather)), strikes);
    std::memset(points_, 0, sizeof(points_));
    for (uint32_t i = n; i-- > 0;) {
      const WsParityStrike& st = strikes[i];
      if (st.start == bolt_start_[0] || st.start == bolt_start_[1]) continue;
      if (!LightningKept(st.start) || seconds - st.start > 0.25) continue;
      const int k = next_bolt_;
      next_bolt_ ^= 1;
      bolt_start_[k] = st.start;
      float place[3];
      PlaceStrike(st, in_.eye, forward, base, place);
      const float point[8] = {place[0], place[1], place[2], -1e30f, st.down[0], st.down[1], st.down[2], 0.0f};
      std::memcpy(points_[k], point, sizeof(point));
      in_.spawn[k] = 1;
      bolts_ = true;
    }
    for (const double start : bolt_start_) bolts_near_ |= start >= 0.0 && std::abs(seconds - start) < 10.0;
  }
  in_.seconds = seconds, in_.dt = dt;
  in_.cloud_base = base;
  // Rain, drips and droplets as clear water over the scene's copy, none needed while nothing of them bends it.
  unbent_ = s.particle_clear_unbent;
  clear_water_ = s.particle_clear_water && weather_ && (now.rain > 0.001f || now.wet > 0.01f);
  copy_scene_ = clear_water_ && (!unbent_ || !s.particle_clear_splashes);
  in_.snow_measured = s.snow_measured, in_.snow_look = s.snow_look_measured, in_.snow_lit = s.snow_lit_part;
  in_.snow_count = s.snow_count_measured && in_.snow_measured && in_.snow_look;
  in_.snow_one_look = s.snow_one_look && in_.snow_measured && in_.snow_look;
  in_.snow_dense = s.snow_dense && in_.snow_one_look;
  in_.snow_flake_measured = s.snow_flake_measured;
  if (in_.snow_dense) in_.snow_count = true;
  std::copy(now.snow_fog, now.snow_fog + 3, in_.snow_fog);
  if (in_.snow_measured && weather_ && now.snow > 0.001f) copy_scene_ = true;
  use_world_depth_ = s.particle_world_depth, under_weapon_ = s.particles_under_weapon;
  kinds_ = weather_ ? (s.particle_rain ? 1u : 0u) | (s.particle_snow ? 2u : 0u) : 0u;
  return true;
}

bool Falling::nothing() {
  if (weather_ || bolts_near_) return false;
  // What fell is gone, as it is when the emitters change.
  if (state_ == 1) particles_.SetEmitters(emitters_, count_);
  drawn_ = 0;
  return true;
}

bool Falling::draw(gfx::IRenderDevice& device, gfx::IDeviceContext& context, Sky& sky, const Scene& scene) {
  if (!scene.color || !scene.depth) return false;
  make(device);
  if (state_ != 1) return false;
  particles_.SetEmitters(emitters_, count_);
  if (bolts_) particles_.SetPoints(&context, &points_[0][0], 2);
  in_.target = scene.color->GetDefaultView(gfx::TEXTURE_VIEW_RENDER_TARGET);
  in_.width = scene.width, in_.height = scene.height;
  in_.depth = scene.depth;
  in_.world_depth = use_world_depth_ ? scene.world_depth : nullptr;
  in_.depth_uv[0] = scene.depth_uv[0], in_.depth_uv[1] = scene.depth_uv[1];
  if (copy_scene_) {
    in_.scene = sky.SceneCopyNow(&context, scene.color);
    in_.scene_uv[0] = scene.color_uv[0], in_.scene_uv[1] = scene.color_uv[1];
  }
  in_.clear_water = clear_water_ && (in_.scene != nullptr || unbent_);
  in_.under_weapon = under_weapon_ && in_.world_depth;
  // (What is left out has nothing to show, and the way back: docs/r2d/temporal.md, "What rain and snow cost".)
  static const bool idle_kinds = !features::feature_on("BF_FEATURES_LEAN_FALL");
  particles_.DoAll(idle_kinds);
  static const bool by_kind = features::feature_on("BF_FEATURES_FALL_KINDS");
  particles_.ByKind(by_kind);
  const bool drawn = particles_.Apply(&context, in_);
  drawn_ = drawn ? kinds_ : 0u;
  return drawn;
}

void Falling::release() {
  if (making_.valid()) making_.wait(), making_ = {};
  particles_ = WeatherParticles();
  state_ = 0;
}

}  // namespace bf::render::weather
