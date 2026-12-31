// See storm_clouds.h. The steps and their numbers are NativeXRenderer 0.4.8.12's (renderer.cpp; MIT, Copyright (c)
// 2026 Gustavo Garcia).
#include "storm_clouds.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "../../api/api.h"

namespace bf::render::weather {

gfx::ITexture* StormClouds::pattern(gfx::IRenderDevice& device) {
  if (api::set_versions().storm_pattern == pattern_version_) return pattern_;
  const api::StormPatternSet set = api::storm_pattern();
  pattern_version_ = set.version;
  const uint64_t layer = uint64_t(set.pattern.width) * set.pattern.height;
  if (!layer || !set.pattern.count || set.bytes.size() < layer * set.pattern.count) return pattern_;
  gfx::TextureDesc d;
  d.Name = "storm pattern";
  d.Type = gfx::RESOURCE_DIM_TEX_2D_ARRAY;
  d.Width = set.pattern.width, d.Height = set.pattern.height, d.ArraySize = set.pattern.count;
  d.Format = gfx::TEX_FORMAT_R8_UNORM;
  d.Usage = gfx::USAGE_IMMUTABLE;
  d.BindFlags = gfx::BIND_SHADER_RESOURCE;
  std::vector<gfx::TextureSubResData> layers(set.pattern.count);
  for (uint32_t k = 0; k < set.pattern.count; ++k) {
    layers[k].pData = set.bytes.data() + layer * k, layers[k].Stride = set.pattern.width;
  }
  gfx::TextureData data(layers.data(), set.pattern.count);
  pattern_.Release();
  device.CreateTexture(d, &data, &pattern_);
  return pattern_;
}

void StormClouds::step(gfx::IRenderDevice& device, gfx::IDeviceContext& context, const Sky& sky,
                       const api::WorldState& w, bool wanted) {
  const storm::Storm s = World::storm_of(w);
  on_ = s.on && wanted;
  if (!on_) {
    rest();
    return;
  }
  if (!tried_) {
    tried_ = true;
    FluidSim::Config config;
    config.particles = 16384;
    config.tracers = 64;
    config.spacing = 18.0f;
    for (int k : {0, 2}) {
      config.domain_min[k] = config.splat_min[k] = -1400.0f;
      config.domain_max[k] = 1400.0f;
      config.splat_size[k] = 2800.0f;
    }
    config.splat_dims[0] = config.splat_dims[2] = 4;
    config.cloud_dims[0] = config.cloud_dims[1] = 256;
    config.grid_dims[0] = config.grid_dims[1] = 128;
    sim_.Initialize(&device, config, "storm");
  }
  gfx::ITextureView* weather = nullptr;
  float drift[2] = {}, scale = 1.0f;
  if (!sim_.Ready() || !sky.CloudMap(&weather, drift, &scale)) {
    c_[0] = 0.0f;
    return;
  }
  const auto now = std::chrono::steady_clock::now();
  if (!seeded_) {
    const float centre[3] = {};
    sim_.Seed(&context, centre, 0.0f);
    seeded_ = reset_ = true, owed_ = 1.0 / 30.0, last_ = now, flow_clock_ = 0.0;
  }
  owed_ = std::min(owed_ + std::chrono::duration<double>(now - last_).count(), 3.0 / 60.0);
  last_ = now;
  const bool hurricane = s.type == storm::kHurricane;
  const float stage = storm::Smooth(0.25f, 1.0f, w.storm);
  const float eye_open = hurricane ? storm::Smooth(0.65f, 0.9f, stage) : 0.0f;
  FluidSim::Forces f;
  f.pull = 0.25f, f.reach = 1500.0f, f.drag = 0.1f;
  f.swirl = hurricane ? 0.9f * std::pow(stage, 1.5f) : 0.15f;
  f.coriolis = hurricane ? 0.002f * stage : 0.0005f;
  f.vorticity = 1.5f, f.viscosity = 0.03f;
  f.sink = hurricane ? 1000.0f * (s.eye / std::max(s.radius, 1.0f)) * 0.8f * eye_open : 0.0f, f.source = 1350.0f;
  f.tracer_life = 120.0f, f.splat_weight = 0.35f;
  f.pattern_radius = 1000.0f;
  f.flow_speed = 1.0f;
  sim_.SetCloudSource(weather);
  gfx::ITextureView* shape = nullptr;
  float coverage = 0.5f, evolve = 0.0f;
  if (sky.CloudShape(&shape, &coverage, &evolve)) {
    sim_.SetCloudShape(shape);
    f.cloud_coverage = coverage, f.shape_y = evolve;
  } else {
    sim_.SetCloudShape(nullptr);
  }
  f.eye = 1000.0f * s.eye / std::max(s.radius, 1.0f), f.eye_open = eye_open;
  const float sky_scale = std::max(scale, 1e-3f);
  f.cloud_origin[0] = s.cx / sky_scale, f.cloud_origin[1] = s.cz / sky_scale;
  f.cloud_scale = s.radius / 1000.0f / sky_scale;
  f.cloud_drift[0] = drift[0], f.cloud_drift[1] = drift[1];
  f.weather_scale = 40000.0f;
  f.convection = hurricane ? 0.4f + 0.6f * stage : 0.5f + 0.4f * stage;
  f.convection_rate = 1.0f / 12.0f;
  f.organisation = hurricane ? storm::Smooth(0.3f, 0.85f, stage) : 0.12f;
  f.pattern_zoom = hurricane ? 1.0f : 0.5f;
  const float eye = std::clamp(s.eye / std::max(s.radius, 1.0f), 0.05f, 0.5f);
  f.pattern_power = hurricane ? std::clamp(std::log(8.4f / 128.0f) / std::log(eye), 1.0f, 3.0f) : 1.0f;
  gfx::ITexture* const texture = pattern(device);
  sim_.SetPattern(texture ? texture->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE) : nullptr);
  const uint32_t frames = texture ? texture->GetDesc().ArraySize : 1;
  constexpr float kStep = 1.0f / 60.0f;
  while (owed_ >= kStep) {
    owed_ -= kStep;
    turn_ += kStep * (hurricane ? 0.026 * stage : 0.004);
    cells_ += kStep;
    pattern_clock_ += kStep * 10.0 / (5.0 * 60.0);
    const double span = std::max(double(frames) - 1.0, 1.0);
    const double there_and_back = std::fmod(pattern_clock_, 2.0 * span);
    const double at = there_and_back <= span ? there_and_back : 2.0 * span - there_and_back;
    f.pattern_layer_a = float(std::floor(at));
    f.pattern_layer_b = float(std::min(std::floor(at) + 1.0, span));
    f.pattern_blend = float(at - std::floor(at));
    f.pattern_turn = -float(std::fmod(turn_, 6.283185307));
    f.cells_time = float(std::fmod(cells_, 10000.0));
    f.cloud_reset = reset_;
    reset_ = false;
    constexpr double kFlowPeriod = 90.0;
    const double before = flow_clock_ / kFlowPeriod;
    flow_clock_ += kStep;
    const double after = flow_clock_ / kFlowPeriod;
    f.restart_a = std::floor(after) != std::floor(before);
    f.restart_b = std::floor(after + 0.5) != std::floor(before + 0.5);
    f.share_b = float(std::abs(2.0 * std::fmod(after, 1.0) - 1.0));
    sim_.Step(&context, kStep, f, nullptr, 0, 0);
    ++steps_;
  }
  const double phase = std::fmod(flow_clock_ / 90.0, 1.0);
  c_[0] = 1.0f, c_[1] = float(1.0 - std::abs(2.0 * phase - 1.0)), c_[2] = 2.8f, c_[3] = eye_open;
}

void StormClouds::give(const api::WorldState& world, uint32_t world_snaps, Sky::Inputs& in) const {
  const storm::Storm s = World::storm_of(world);
  in.match_weather = world.storm;
  in.world_snaps = world_snaps;
  in.ground_clears = api::ground_clears();
  in.weather_outside = s.outside;
  in.storm_a[0] = s.cx, in.storm_a[1] = s.cz, in.storm_a[2] = s.eye, in.storm_a[3] = s.radius;
  in.storm_b[0] = s.gain, in.storm_b[1] = s.spin, in.storm_b[2] = s.on ? 1.0f + float(s.type) : 0.0f;
  // Wake Island's waterspouts: in a storm's middle stages.
  in.storm_b[3] = storm::Smooth(0.33f, 0.5f, world.storm) * (1.0f - storm::Smooth(0.85f, 0.97f, world.storm));
  for (int k = 0; k < 4; ++k) in.storm_c[k] = on_ ? c_[k] : 0.0f;
  const bool fluid = on_ && c_[0] > 0.5f && sim_.Ready();
  in.storm_cloud = fluid ? sim_.Clouds() : nullptr;
  in.storm_conv = fluid ? sim_.Convection() : nullptr;
  const api::MapArea area = level_area();
  in.map_area[0] = area.x, in.map_area[1] = area.z, in.map_area[2] = area.reach;
}

void StormClouds::release() {
  sim_ = FluidSim();
  pattern_.Release();
  pattern_version_ = 0;
  tried_ = seeded_ = on_ = false;
}

}  // namespace bf::render::weather
