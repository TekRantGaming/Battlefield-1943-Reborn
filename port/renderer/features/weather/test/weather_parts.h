// The parts of the weather that the game's glue steps or draws round the sky's own passes, in the test's frames
// (sky_run.h includes it; `g`, `s` and `Room` as there): the scene from above for the rain's cover, the ground fog's
// fluid, the storm's fluid, the clouds' mass, the weather's particles with the strike's bolt, and the sun's rays. Each
// gives its pass what 0.4.8.14's renderer.cpp gives it (StepGroundFog, StepStormClouds, StepCloudMass,
// ApplyWeatherParticles, ApplySunRays), from the test's scene.
#pragma once

#include "../weather_emitters.h"

namespace weather_test {

constexpr auto kMove = g::RESOURCE_STATE_TRANSITION_MODE_TRANSITION;

// A model for the wet copies, as the game's memory has it: big endian.
struct WetModel {
  std::vector<uint8_t> vertices, indices;
  uint32_t stride = 0, count = 0, primitive = 4;
  int position = 0, uv = 0, bone = 0;
  bool position_half = false, uv_32 = false, index_32 = false, weapon = false;
  std::vector<float> constants;  // the vertex shader's, 256 vec4
  uint32_t world_register = ~0u;
  uint64_t clear_parts = 0;
  uint32_t box_part = ~0u;
  float box[6] = {};
};
struct WetFrame {
  g::ITextureView *place = nullptr, *facing = nullptr;
  float down[3] = {}, uv_per_metre = 0.0f;
};

struct Host {
  g::IRenderDevice* device = nullptr;
  bool wait = true;  // false: frame() does not wait for the card. Each wait of a busy PC takes tens of milliseconds
  virtual ~Host() = default;
  virtual bool frame(const std::function<void(g::IDeviceContext&)>& record) = 0;  // submitted and waited for
  virtual bool read(g::ITexture* texture, Field& out) = 0;                         // four floats a texel, any format
  virtual void clock(double seconds) = 0;                                          // held there
  virtual double real_ms() = 0;                                                    // the PC's own clock
  virtual double held_mb() = 0;  // the PC's memory the program has been promised; what lies on the card counts in it too
  virtual g::RefCntAutoPtr<g::IShader> shader(const char* name, g::SHADER_TYPE type) = 0;  // of the folder shaders
  virtual void strike_view(const float eye[3], const float forward[3], float base) = 0;    // where strikes are placed from
  virtual void place_strike(const WsParityStrike& strike, float out[3]) = 0;
  virtual void flashes(int level) = 0;  // the player's setting for flashing lights: 0 all, 1 reduced, 2 minimal
  virtual void water(double level) = 0;  // the height of the level's own water, under -10000: not known
  virtual void wet_feed(int bake, const WetModel& model) = 0;
  // Whether the parts of a vehicle's controls reach its bake. The original loses them, 0.4.8.14 too: WetBakeFeed's job
  // keeps a pointer to itself and is then moved, so the worker reads what is left of the stack.
  virtual bool controls_kept() { return false; }
  // The copy of a grass texture made white, `sixteenths` of the way; null when it cannot be made. `srgb`: of its values.
  virtual g::ITexture* white_grass(g::ITextureView* from, bool srgb, int sixteenths) = 0;
  virtual bool wet_get(int bake, WetFrame& out) = 0;
};

// The boxes of the scene drawn into the sky's blocker map.
class Blockers {
 public:
  bool create(Host& host) {
    const std::vector<float>& corners = blocker_corners();
    count_ = uint32_t(corners.size() / 4);
    g::BufferDesc b;
    b.Name = "blockers' corners", b.Size = corners.size() * 4, b.BindFlags = g::BIND_SHADER_RESOURCE;
    b.Mode = g::BUFFER_MODE_STRUCTURED, b.ElementByteStride = 16, b.Usage = g::USAGE_IMMUTABLE;
    g::BufferData data(corners.data(), b.Size);
    host.device->CreateBuffer(b, &data, &corners_);
    g::BufferDesc c;
    c.Name = "blockers' constants", c.Size = 64, c.BindFlags = g::BIND_UNIFORM_BUFFER, c.Usage = g::USAGE_DYNAMIC;
    c.CPUAccessFlags = g::CPU_ACCESS_WRITE;
    host.device->CreateBuffer(c, nullptr, &constants_);
    const auto vs = host.shader("test_blockers_vs", g::SHADER_TYPE_VERTEX), ps = host.shader("test_blockers_ps", g::SHADER_TYPE_PIXEL);
    if (!corners_ || !constants_ || !vs || !ps) return false;
    g::GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = "blockers";
    info.pVS = vs, info.pPS = ps;
    info.GraphicsPipeline.NumRenderTargets = 1;
    info.GraphicsPipeline.RTVFormats[0] = g::TEX_FORMAT_R8_UNORM;
    info.GraphicsPipeline.DSVFormat = g::TEX_FORMAT_D32_FLOAT;
    info.GraphicsPipeline.PrimitiveTopology = g::PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.GraphicsPipeline.RasterizerDesc.CullMode = g::CULL_MODE_NONE;
    info.GraphicsPipeline.DepthStencilDesc.DepthEnable = g::True;
    info.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable = g::True;
    info.GraphicsPipeline.DepthStencilDesc.DepthFunc = g::COMPARISON_FUNC_GREATER_EQUAL;
    info.PSODesc.ResourceLayout.DefaultVariableType = g::SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
    host.device->CreateGraphicsPipelineState(info, &pso_);
    if (!pso_) return false;
    if (auto* v = pso_->GetStaticVariableByName(g::SHADER_TYPE_VERTEX, "BlockerConstants")) v->Set(constants_);
    if (auto* v = pso_->GetStaticVariableByName(g::SHADER_TYPE_VERTEX, "Corners"))
      v->Set(corners_->GetDefaultView(g::BUFFER_VIEW_SHADER_RESOURCE));
    pso_->CreateShaderResourceBinding(&srb_, true);
    return bool(srb_);
  }
  // One frame's slice of the map: all of it in the first, as the game's glue tells the sky. `boxes`: which of the
  // scene's stand there and are drawn, a bit a box.
  void step(g::IDeviceContext& x, s::Sky& sky, const s::Sky::Inputs& in, uint64_t frame, uint32_t boxes) {
    if (!sky.BlockerDue(frame)) return;
    g::ITextureView *color = nullptr, *depth = nullptr;
    double to_map[16];
    uint32_t size = 0;
    bool fresh = false;
    if (!sky.BlockerTarget(in, &color, &depth, to_map, &size, &fresh)) return;
    const float zero[4] = {};
    x.SetRenderTargets(1, &color, depth, kMove);
    x.ClearRenderTarget(color, zero, kMove);
    if (fresh) x.ClearDepthStencil(depth, g::CLEAR_DEPTH_FLAG, 0.0f, 0, kMove);
    void* data = nullptr;
    x.MapBuffer(constants_, g::MAP_WRITE, g::MAP_FLAG_DISCARD, data);
    for (int i = 0; i < 16; ++i) static_cast<float*>(data)[i] = float(to_map[i]);
    x.UnmapBuffer(constants_, g::MAP_WRITE);
    g::Viewport viewport;
    viewport.Width = viewport.Height = float(size), viewport.MaxDepth = 1.0f;
    x.SetViewports(1, &viewport, 0, 0);
    x.SetPipelineState(pso_);
    x.CommitShaderResources(srb_, kMove);
    uint32_t drawn = 0;
    for (uint32_t box = 0; box < count_ / 36; ++box) {
      if (!(boxes >> box & 1) || (drawn && !fresh)) continue;
      g::DrawAttribs draw;
      draw.NumVertices = fresh ? 36 : 3, draw.StartVertexLocation = box * 36;
      x.Draw(draw);
      ++drawn;
    }
    x.SetRenderTargets(0, nullptr, nullptr, g::RESOURCE_STATE_TRANSITION_MODE_NONE);
    sky.BlockerDrawn(drawn, 0, &x, &in);
  }

 private:
  uint32_t count_ = 0;
  g::RefCntAutoPtr<g::IBuffer> corners_, constants_;
  g::RefCntAutoPtr<g::IPipelineState> pso_;
  g::RefCntAutoPtr<g::IShaderResourceBinding> srb_;
};

// The ground fog's fluid: a step a frame, with somebody walking round the eye, a blast and a shot.
class GroundField {
 public:
  bool create(Host& host) { return fog_.Initialize(host.device); }
  void step(g::IDeviceContext& x, const s::Sky& sky, s::Sky::Inputs& in, const Room& room, int index) {
    auto smooth = [](float a, float b, float v) {
      const float t = std::clamp((v - a) / (b - a), 0.0f, 1.0f);
      return t * t * (3.0f - 2.0f * t);
    };
    s::GroundFog::Room near_room;
    near_room.centre[0] = room.centre[0], near_room.centre[1] = room.centre[2];
    near_room.half[0] = room.half[0], near_room.half[1] = room.half[2];
    s::GroundFog::Step step;
    step.rooms = &near_room, step.room_count = 1;
    std::memcpy(step.eye, in.eye, sizeof(step.eye));
    step.dt = 1.0f / 60.0f, step.seconds = in.seconds;
    step.depth = in.depth_srv;
    std::memcpy(step.to_ndc, in.to_ndc, sizeof(step.to_ndc));
    std::memcpy(step.inverse, in.inverse, sizeof(step.inverse));
    step.depth_near = in.depth_near, step.width = in.width, step.height = in.height;
    step.terrain = in.terrain;
    std::memcpy(step.terrain_scale, in.terrain_scale, sizeof(step.terrain_scale));
    std::memcpy(step.terrain_offset, in.terrain_offset, sizeof(step.terrain_offset));
    std::memcpy(step.terrain_uv, in.terrain_uv, sizeof(step.terrain_uv));
    step.terrain_size = in.terrain_size, step.terrain_decode = in.terrain_decode;
    float sea = 0.0f;
    if (sky.SeaLevel(&sea)) step.sea_floor = sea;
    const float carried = 0.05f + 0.15f * smooth(0.75f, 1.0f, in.weather);
    step.wind[0] = -6.0f * carried, step.wind[1] = -3.0f * carried;
    step.gust = 0.2f + 1.2f * std::clamp(in.wind, 0.0f, 1.0f);
    step.rain = smooth(0.45f, 1.0f, in.weather);
    std::vector<s::GroundFog::Pusher> pushers;
    const float a = float(index) / 60.0f * 0.7f;
    s::GroundFog::Pusher mover;
    mover.position[0] = in.eye[0] + 12.0f * std::cos(a), mover.position[1] = in.eye[1];
    mover.position[2] = in.eye[2] + 12.0f * std::sin(a);
    mover.velocity[0] = -8.4f * std::sin(a), mover.velocity[2] = 8.4f * std::cos(a);
    mover.radius = 1.8f;
    pushers.push_back(mover);
    if (index % 20 == 4) {
      s::GroundFog::Pusher blast;
      blast.kind = 1, blast.radius = 7.0f, blast.strength = 14.0f;
      blast.position[0] = in.eye[0] + 18.0f, blast.position[1] = in.eye[1], blast.position[2] = in.eye[2] + 6.0f;
      pushers.push_back(blast);
    }
    if (index % 20 == 9) {
      s::GroundFog::Pusher shot;
      shot.kind = 2, shot.radius = 0.8f, shot.strength = 5.0f;
      shot.position[0] = in.eye[0] - 2.0f, shot.position[1] = in.eye[1], shot.position[2] = in.eye[2] + 3.0f;
      shot.velocity[0] = in.eye[0] - 30.0f, shot.velocity[1] = in.eye[1], shot.velocity[2] = in.eye[2] + 40.0f;
      pushers.push_back(shot);
    }
    fog_.Advance(&x, step, pushers.data(), int(pushers.size()));
  }
  void give(s::Sky::Inputs& in) {
    if (!fog_.View()) return;
    in.ground = fog_.View(), in.ground_amount = fog_.AmountView();
    const s::GroundFog::Flow& f = fog_.flow();
    const float flow[10] = {f.age[0],      f.age[1],      f.weight0, f.shift[0][0], f.shift[0][1],
                            f.shift[1][0], f.shift[1][1], f.wind[0], f.wind[1],     1.0f};
    std::memcpy(in.ground_flow, flow, sizeof(flow));
    in.ground_origin[0] = fog_.origin()[0], in.ground_origin[1] = fog_.origin()[1];
    in.ground_size = s::GroundFog::kSize;
  }
  g::ITextureView* view() const { return fog_.View(); }
  g::ITextureView* amount() const { return fog_.AmountView(); }

 private:
  s::GroundFog fog_;
};

// The storm's fluid: the clouds drawn round the storm.
class StormField {
 public:
  bool create(Host& host) {
    s::FluidSim::Config config;
    config.particles = 16384, config.tracers = 64, config.spacing = 18.0f;
    for (int k : {0, 2}) {
      config.domain_min[k] = config.splat_min[k] = -1400.0f;
      config.domain_max[k] = 1400.0f, config.splat_size[k] = 2800.0f;
    }
    config.splat_dims[0] = config.splat_dims[2] = 4;
    config.cloud_dims[0] = config.cloud_dims[1] = 256;
    config.grid_dims[0] = config.grid_dims[1] = 128;
    if (!sim_.Initialize(host.device, config, "storm")) return false;
    // A made up pattern: arms round an eye, four layers.
    std::vector<uint8_t> texels(kLayers * kPattern * kPattern);
    std::vector<g::TextureSubResData> layers;
    for (uint32_t l = 0; l < kLayers; ++l) {
      uint8_t* layer = &texels[size_t(l) * kPattern * kPattern];
      for (uint32_t i = 0; i < kPattern * kPattern; ++i) {
        const float px = (float(i % kPattern) + 0.5f) / kPattern * 2.0f - 1.0f, pz = (float(i / kPattern) + 0.5f) / kPattern * 2.0f - 1.0f;
        const float r = std::sqrt(px * px + pz * pz), way = std::atan2(pz, px);
        const float arm = 0.5f + 0.5f * std::cos(2.0f * way + 5.0f * std::log(r + 0.05f) + 0.3f * float(l));
        const float v = r < 0.13f ? 0.0f : arm * std::clamp(1.2f - r, 0.0f, 1.0f);
        layer[i] = uint8_t(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
      }
      layers.push_back(g::TextureSubResData(layer, kPattern));
    }
    g::TextureDesc d;
    d.Name = "storm pattern", d.Type = g::RESOURCE_DIM_TEX_2D_ARRAY, d.Width = d.Height = kPattern, d.ArraySize = kLayers;
    d.Format = g::TEX_FORMAT_R8_UNORM, d.Usage = g::USAGE_IMMUTABLE, d.BindFlags = g::BIND_SHADER_RESOURCE;
    g::TextureData data(layers.data(), kLayers);
    host.device->CreateTexture(d, &data, &pattern_);
    return bool(pattern_);
  }
  void step(g::IDeviceContext& x, const s::Sky& sky, const s::storm::Storm& storm, float weather) {
    g::ITextureView* map = nullptr;
    float drift[2] = {}, scale = 1.0f;
    if (!storm.on || !sky.CloudMap(&map, drift, &scale)) return;
    if (!seeded_) {
      const float centre[3] = {};
      sim_.Seed(&x, centre, 0.0f);
      seeded_ = reset_ = true;
    }
    const bool hurricane = storm.type == s::storm::kHurricane;
    const float stage = s::storm::Smooth(0.25f, 1.0f, weather);
    const float eye_open = hurricane ? s::storm::Smooth(0.65f, 0.9f, stage) : 0.0f;
    const float shield = std::max(storm.radius, 1.0f);
    s::FluidSim::Forces f;
    f.pull = 0.25f, f.reach = 1500.0f, f.drag = 0.1f;
    f.swirl = hurricane ? 0.9f * std::pow(stage, 1.5f) : 0.15f;
    f.coriolis = hurricane ? 0.002f * stage : 0.0005f;
    f.vorticity = 1.5f, f.viscosity = 0.03f;
    f.sink = hurricane ? 1000.0f * (storm.eye / shield) * 0.8f * eye_open : 0.0f, f.source = 1350.0f;
    f.tracer_life = 120.0f, f.splat_weight = 0.35f, f.pattern_radius = 1000.0f;
    sim_.SetCloudSource(map);
    g::ITextureView* shape = nullptr;
    float coverage = 0.5f, evolve = 0.0f;
    const bool shaped = sky.CloudShape(&shape, &coverage, &evolve);
    sim_.SetCloudShape(shaped ? shape : nullptr);
    if (shaped) f.cloud_coverage = coverage, f.shape_y = evolve;
    f.eye = 1000.0f * storm.eye / shield, f.eye_open = eye_open;
    const float sky_scale = std::max(scale, 1e-3f);
    f.cloud_origin[0] = storm.cx / sky_scale, f.cloud_origin[1] = storm.cz / sky_scale;
    f.cloud_scale = storm.radius / 1000.0f / sky_scale;
    f.cloud_drift[0] = drift[0], f.cloud_drift[1] = drift[1];
    f.weather_scale = 40000.0f;
    f.convection = hurricane ? 0.4f + 0.6f * stage : 0.5f + 0.4f * stage;
    f.convection_rate = 1.0f / 12.0f;
    f.organisation = hurricane ? s::storm::Smooth(0.3f, 0.85f, stage) : 0.12f;
    f.pattern_zoom = hurricane ? 1.0f : 0.5f;
    const float eye = std::clamp(storm.eye / shield, 0.05f, 0.5f);
    f.pattern_power = hurricane ? std::clamp(std::log(8.4f / 128.0f) / std::log(eye), 1.0f, 3.0f) : 1.0f;
    sim_.SetPattern(pattern_->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE));
    constexpr float kStep = 1.0f / 60.0f;
    constexpr double kFlowPeriod = 90.0;
    for (int i = 0; i < 2; ++i) {
      turn_ += kStep * (hurricane ? 0.026 * stage : 0.004);
      cells_ += kStep, clock_ += kStep;
      const double at = std::fmod(clock_ * 10.0 / 300.0, double(kLayers) - 1.0);
      f.pattern_layer_a = float(std::floor(at)), f.pattern_layer_b = f.pattern_layer_a + 1.0f;
      f.pattern_blend = float(at - std::floor(at));
      f.pattern_turn = -float(std::fmod(turn_, 6.283185307));
      f.cells_time = float(std::fmod(cells_, 10000.0));
      f.cloud_reset = reset_, reset_ = false;
      const double before = (clock_ - kStep) / kFlowPeriod, after = clock_ / kFlowPeriod;
      f.restart_a = std::floor(after) != std::floor(before);
      f.restart_b = std::floor(after + 0.5) != std::floor(before + 0.5);
      f.share_b = float(std::abs(2.0 * std::fmod(after, 1.0) - 1.0));
      sim_.Step(&x, kStep, f, nullptr, 0, 0);
    }
    share_ = float(1.0 - std::abs(2.0 * std::fmod(clock_ / kFlowPeriod, 1.0) - 1.0)), open_ = eye_open;
    stepped_ = true;
  }
  void give(s::Sky::Inputs& in) const {
    if (!stepped_) return;
    in.storm_c[0] = 1.0f, in.storm_c[1] = share_, in.storm_c[2] = 2.8f, in.storm_c[3] = open_;
    in.storm_cloud = sim_.Clouds(), in.storm_conv = sim_.Convection();
  }
  g::ITextureView* flow() const { return sim_.Clouds(); }
  g::ITextureView* convection() const { return sim_.Convection(); }

 private:
  static constexpr uint32_t kLayers = 4, kPattern = 128;
  s::FluidSim sim_;
  g::RefCntAutoPtr<g::ITexture> pattern_;
  bool seeded_ = false, reset_ = false, stepped_ = false;
  double turn_ = 0.0, cells_ = 0.0, clock_ = 0.0;
  float share_ = 0.0f, open_ = 0.0f;
};

// The clouds' mass as particles (off by default in the game).
class MassField {
 public:
  bool create(Host& host) { return mass_.Initialize(host.device); }
  void step(g::IDeviceContext& x, const s::Sky& sky, const s::Sky::Inputs& in) {
    g::ITextureView* map = nullptr;
    float drift[2] = {}, scale = 1.0f;
    if (!sky.CloudMap(&map, drift, &scale) || !map) return;
    s::CloudMass::Step step;
    step.eye[0] = in.eye[0], step.eye[1] = in.eye[2];
    step.dt = 0.05f, step.scale = scale, step.weather = map;
    step.drift[0] = drift[0], step.drift[1] = drift[1];
    step.wind[0] = -6.0f * scale, step.wind[1] = -3.0f * scale;
    step.seconds = in.seconds;
    if (in.storm_b[2] > 0.5f) {
      step.storm[0] = in.storm_a[0], step.storm[1] = in.storm_a[1], step.storm[2] = in.storm_a[3], step.storm[3] = in.storm_b[0];
      step.storm_eye = in.storm_a[2];
    }
    mass_.Advance(&x, step);
  }
  void give(s::Sky::Inputs& in) const {
    if (!mass_.View()) return;
    in.cloud_mass = mass_.View();
    in.cloud_mass_origin[0] = mass_.origin()[0], in.cloud_mass_origin[1] = mass_.origin()[1];
    in.cloud_mass_size = s::CloudMass::kSize;
  }
  g::ITextureView* view() const { return mass_.View(); }

 private:
  s::CloudMass mass_;
};

// The rain, the snow, what they do where they land, and a strike's bolt.
class Falling {
 public:
  bool create(Host& host) { return particles_.Load(host.device, 1u << 18, 1u << 12); }
  g::IBufferView* rings() const { return particles_.RingsView(); }
  bool draw(g::IDeviceContext& x, Host& host, s::Sky& sky, const s::Sky::Inputs& in, const Camera& camera, float dt, bool strike) {
    s::Sky::ParticleWorldNow world;
    const bool known = sky.ParticleWorld(world);
    const bf::render::weather::ParticleSettings settings;
    bf::render::weather::ParticleWeather weather;
    weather.known = known, weather.rain = world.rain, weather.snow = world.snow, weather.wet = world.wet;
    weather.wind_way[0] = world.wind_way[0], weather.wind_way[1] = world.wind_way[1], weather.wind_speed = world.wind_speed;
    weather.ground_known = true, weather.eye_above_ground = in.eye[1] - ground(in.eye[0], in.eye[2]);
    const auto e = bf::render::weather::particle_emitters(weather, in.seconds, settings);
    s::WeatherParticles::Emitter emitters[16];
    s::WeatherParticles::Inputs p;
    for (int k = 0; k < e.count; ++k) {
      std::memcpy(emitters[k].numbers, e.numbers[k], sizeof(e.numbers[k]));
      emitters[k].slots = e.slots[k];
      if (k >= 2) p.spawn[k] = ws_spawn_count(e.rates[k], dt, &carries_[k]);
    }
    particles_.SetEmitters(emitters, e.count);
    // The camera: the world's clip matrix, and its axes in the world.
    float t[3];
    for (int r = 0; r < 3; ++r)
      t[r] = -(camera.forward[r][0] * camera.eye[0] + camera.forward[r][1] * camera.eye[1] + camera.forward[r][2] * camera.eye[2]);
    float forward[3];
    auto unit = [](float* v) {
      const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
      for (int i = 0; i < 3; ++i) v[i] /= l;
    };
    for (int r = 0; r < 3; ++r) p.right[r] = camera.inverse[r][0], p.up[r] = camera.inverse[r][1], forward[r] = camera.inverse[r][2];
    unit(p.right), unit(p.up), unit(forward);
    for (int c = 0; c < 4; ++c) {
      const float m0 = c < 3 ? camera.forward[0][c] : t[0], m1 = c < 3 ? camera.forward[1][c] : t[1], m3 = c < 3 ? camera.forward[2][c] : t[2];
      const float* n = camera.to_ndc;
      p.view_proj[c * 4 + 0] = 2.0f / n[0] * m0 - (2.0f * n[2] / n[0] + 1.0f) * m3;
      p.view_proj[c * 4 + 1] = -2.0f / n[1] * m1 + (2.0f * n[3] / n[1] + 1.0f) * m3;
      p.view_proj[c * 4 + 2] = 0.5f * m3;
      p.view_proj[c * 4 + 3] = m3;
    }
    std::memcpy(p.eye, in.eye, sizeof(p.eye));
    if (e.count > 2) {
      auto& w = p.world;
      std::memcpy(w.block, world.block, sizeof(w.block));
      w.block[2][2] = world.puddles ? 1.0f : 0.0f;
      w.blocker = world.blocker, w.puddle_noise = world.puddle_noise, w.terrain = in.terrain;
      std::memcpy(w.terr[0], in.terrain_scale, 16), std::memcpy(w.terr[1], in.terrain_offset, 16);
      std::memcpy(w.terr[2], in.terrain_uv, 16);
      w.terr[3][0] = in.terrain_size, w.terr[3][1] = in.terrain_decode, w.terr[3][2] = 1.0f;
      w.weather[0] = world.rain, w.weather[1] = world.snow, w.weather[2] = world.wet, w.weather[3] = e.gust;
      w.drift[0] = e.drift[0], w.drift[2] = e.drift[1], w.drift[3] = e.wind_speed;
      std::copy(world.ambient, world.ambient + 3, p.ambient), std::copy(world.sun, world.sun + 3, p.sun_color);
      float sea = 0.0f;
      if (sky.SeaLevel(&sea)) p.sea_level = sea;
      p.depth_hits = p.projected_streaks = p.eave_lips = p.bolt_world = p.runoff_keep_out = p.eave_edge = p.sprite_cells = true;
      p.crown_up = p.clear_splashes = p.clear_unbent = true;
      p.surface_mask = in.surface_mask;
      p.clear_water = world.rain > 0.001f || world.wet > 0.01f;
    }
    float sea = 0.0f;
    if (!sky.SeaLevel(&sea)) sea = in.eye[1] - 30.0f;
    p.cloud_base = sea + std::clamp(in.cloud_height, 100.0f, 3000.0f);
    host.strike_view(in.eye, forward, p.cloud_base);
    if (strike) {
      WsParityStrike strikes[2];
      const uint32_t n = ws_parity_strikes(in.seconds, s::ParityThunderFor(std::max(in.match_weather, in.weather)), strikes);
      float points[2][8] = {};
      bool any = false;
      for (uint32_t i = n; i-- > 0;) {
        const WsParityStrike& st = strikes[i];
        if (st.start == bolts_[0] || st.start == bolts_[1] || in.seconds - st.start > 0.25) continue;
        const int k = next_bolt_;
        next_bolt_ ^= 1, bolts_[k] = st.start;
        float place[3];
        host.place_strike(st, place);
        const float point[8] = {place[0], place[1], place[2], -1e30f, st.down[0], st.down[1], st.down[2], 0.0f};
        std::memcpy(points[k], point, sizeof(point));
        p.spawn[k] = 1, any = true;
      }
      if (any) particles_.SetPoints(&x, &points[0][0], 2);
    }
    p.target = in.color->GetDefaultView(g::TEXTURE_VIEW_RENDER_TARGET);
    p.width = in.width, p.height = in.height;
    p.depth = in.depth_srv, p.world_depth = in.world_depth;
    p.seconds = in.seconds, p.dt = dt;
    p.snow_measured = p.snow_look = p.snow_lit = p.snow_one_look = p.snow_dense = p.snow_flake_measured = p.snow_count = true;
    std::copy(world.snow_fog, world.snow_fog + 3, p.snow_fog);
    if (e.count > 2 && world.snow > 0.001f) p.scene = sky.SceneCopyNow(&x, in.color);
    return particles_.Apply(&x, p);
  }

 private:
  s::WeatherParticles particles_;
  float carries_[16] = {};
  double bolts_[2] = {-1.0, -1.0};
  int next_bolt_ = 0;
};

// The sun's rays and its flare over the finished view.
class Rays {
 public:
  bool create(Host& host) { return rays_.Load(host.device); }
  bool draw(g::IDeviceContext& x, const s::Sky& sky, const s::Sky::Inputs& in, const Camera& camera) {
    const s::SkyLight at = s::SkyLightAt(in.hour, in.weather);
    const float rad = 3.14159265f / 180.0f;
    const float el = at.sun_elevation * rad, az = (in.sun_azimuth - at.sun_turn) * rad;
    const float to_sun[3] = {std::cos(el) * std::sin(az), std::sin(el), std::cos(el) * std::cos(az)};
    float clip[3] = {};
    for (int r = 0; r < 3; ++r)
      for (int i = 0; i < 3; ++i) clip[r] += camera.forward[r][i] * to_sun[i];
    if (clip[2] <= 1e-4f) return false;
    s::SunRays::Inputs p;
    p.sun[0] = (clip[0] / clip[2] - camera.to_ndc[2]) / camera.to_ndc[0];
    p.sun[1] = (clip[1] / clip[2] - camera.to_ndc[3]) / camera.to_ndc[1];
    p.color = in.color, p.width = in.width, p.height = in.height, p.depth = in.depth_srv, p.world = in.world_depth;
    p.strength = 0.95f, p.flare = 1.0f, p.bright = sky.SunDiscLight();
    const float most = std::max({at.key[0], at.key[1], at.key[2], 1e-3f});
    for (int i = 0; i < 3; ++i) p.tint[i] = 0.35f + 0.65f * at.key[i] / most;
    return rays_.Apply(&x, p);
  }

 private:
  s::SunRays rays_;
};

// The night's lamps, their beams, glow and flare, and what fires and flashes light, over the finished picture (eight
// bits a channel, as the composite leaves it).
class NightLights {
 public:
  bool create(Host& host, uint32_t width, uint32_t height) {
    // The effects' layer, half the view's size: fires near and far and a flash.
    const uint32_t w = width / 2, h = height / 2;
    std::vector<uint16_t> texels(size_t(w) * h * 4);
    const float fires[5][6] = {{0.22f, 0.62f, 0.035f, 1.0f, 0.42f, 0.1f}, {0.47f, 0.55f, 0.012f, 1.0f, 0.5f, 0.15f},
                               {0.71f, 0.48f, 0.02f, 0.9f, 0.3f, 0.05f}, {0.9f, 0.6f, 0.05f, 0.7f, 0.33f, 0.09f},
                               {0.56f, 0.8f, 0.03f, 1.0f, 0.85f, 0.6f}};
    for (uint32_t y = 0; y < h; ++y) {
      for (uint32_t i = 0; i < w; ++i) {
        const float u = (float(i) + 0.5f) / float(w), v = (float(y) + 0.5f) / float(h) * float(h) / float(w);
        float c[4] = {};
        for (const auto& f : fires) {
          const float dx = u - f[0], dy = v - f[1] * float(h) / float(w);
          const float k = std::max(0.0f, 1.0f - (dx * dx + dy * dy) / (f[2] * f[2]));
          for (int n = 0; n < 3; ++n) c[n] += f[3 + n] * k * k;
        }
        c[3] = std::min(1.0f, c[0]);
        for (int n = 0; n < 4; ++n) texels[(size_t(y) * w + i) * 4 + n] = to_half(c[n]);
      }
    }
    g::TextureDesc d;
    d.Name = "effects", d.Type = g::RESOURCE_DIM_TEX_2D, d.Width = w, d.Height = h, d.Format = g::TEX_FORMAT_RGBA16_FLOAT;
    d.BindFlags = g::BIND_SHADER_RESOURCE, d.Usage = g::USAGE_IMMUTABLE;
    g::TextureSubResData sub(texels.data(), uint64_t(w) * 8);
    g::TextureData data(&sub, 1);
    host.device->CreateTexture(d, &data, &effects_);
    d.Name = "effects with mips", d.Usage = g::USAGE_DEFAULT, d.MipLevels = 0;
    d.BindFlags = g::BIND_SHADER_RESOURCE | g::BIND_RENDER_TARGET, d.MiscFlags = g::MISC_TEXTURE_FLAG_GENERATE_MIPS;
    host.device->CreateTexture(d, nullptr, &layer_);
    g::TextureDesc p;
    p.Name = "finished picture", p.Type = g::RESOURCE_DIM_TEX_2D, p.Width = width, p.Height = height;
    p.Format = g::TEX_FORMAT_RGBA8_UNORM, p.BindFlags = g::BIND_SHADER_RESOURCE | g::BIND_RENDER_TARGET;
    host.device->CreateTexture(p, nullptr, &picture_);
    return effects_ && layer_ && picture_;
  }
  // Before each frame: the picture as the game made it and the layer with its mips, as the game's glue leaves them.
  void begin(g::IDeviceContext& x, g::ITexture* finished) {
    x.CopyTexture(g::CopyTextureAttribs(finished, kMove, picture_, kMove));
    x.CopyTexture(g::CopyTextureAttribs(effects_, kMove, layer_, kMove));
    x.GenerateMips(layer_->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE));
  }
  void draw(g::IDeviceContext& x, Host& host, const s::Sky::Inputs& in, const Camera& camera, bool lamps, bool effects) {
    s::NightSettings settings;
    settings.lamps = lamps ? 1.0f : 0.0f, settings.glow = effects ? 1.0f : 0.0f;
    settings.scene_gain = 12.0f;
    const float air[7] = {0.0011f, 500.0f, 0.012f, 12.0f, kSea, 0.02f, 0.5f};
    if (in.weather > 0.0f || in.fog > 0.0f) std::memcpy(settings.air, air, sizeof(air));
    s::NightFrame f;
    f.depth = in.depth_srv, f.world = in.world_depth;
    f.glow = effects ? layer_->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
    f.camera = true;
    std::memcpy(f.to_ndc, in.to_ndc, sizeof(f.to_ndc));
    std::memcpy(f.inverse, in.inverse, sizeof(f.inverse));
    std::memcpy(f.inverse_t, in.inverse_t, sizeof(f.inverse_t));
    std::memcpy(f.eye, in.eye, sizeof(f.eye));
    lights_.clear(), sprites_.clear();
    if (lamps) choose(camera);
    f.lights = lights_.data(), f.light_count = uint32_t(lights_.size());
    f.sprites = sprites_.data(), f.sprite_count = uint32_t(sprites_.size());
    night_.Apply(host.device, &x, picture_, picture_->GetDefaultView(g::TEXTURE_VIEW_RENDER_TARGET), f, settings);
  }
  g::ITexture* picture() const { return picture_; }

 private:
  // Seventy lamps round the eye in a spiral: round ones, lamps with a shade that points down, and a few beams. The four
  // nearest shown have the flare.
  void choose(const Camera& camera) {
    float row[2] = {};
    for (int r = 0; r < 2; ++r) {
      for (int i = 0; i < 3; ++i) row[r] += camera.forward[r][i] * camera.forward[r][i];
      row[r] = std::sqrt(row[r]);
    }
    for (int i = 0; i < 70; ++i) {
      const float turn = float(i) * 2.399963f, reach = 7.0f + 11.0f * std::sqrt(float(i));
      s::NightLight l;
      l.position[0] = camera.eye[0] + reach * std::sin(turn), l.position[2] = camera.eye[2] + reach * std::cos(turn);
      l.position[1] = std::max(ground(l.position[0], l.position[2]), kSea) + 2.6f + 0.4f * float(i % 4);
      const float warm = float(i % 5) * 0.25f, strength = 5.0f + 3.0f * float(i % 3);
      l.color[0] = strength, l.color[1] = strength * (0.85f - 0.35f * warm), l.color[2] = strength * (0.75f - 0.6f * warm);
      l.range = 14.0f + 5.0f * float(i % 4);
      constexpr float kRad = 3.14159265f / 180.0f;
      if (i % 3 == 1) {
        l.direction[1] = -1.0f, l.cos_inner = std::cos(25.0f * kRad), l.cos_outer = std::cos(55.0f * kRad);
      } else if (i % 9 == 2) {
        l.direction[0] = std::cos(turn), l.direction[2] = -std::sin(turn), l.range = 90.0f;
        l.cos_inner = std::cos(5.0f * kRad), l.cos_outer = std::cos(11.0f * kRad);
        for (float& c : l.color) c *= 12.0f;
      }
      lights_.push_back(l);
      float clip[3] = {};
      for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 3; ++k) clip[r] += camera.forward[r][k] * (l.position[k] - camera.eye[k]);
      if (!(clip[2] > 0.2f) || sprites_.size() >= s::Night::kMaxSprites) continue;
      s::NightSprite o;
      const float glass = 0.12f + 0.08f * float(i % 4);
      for (int k = 0; k < 2; ++k) {
        o.uv[k] = (clip[k] / clip[2] - camera.to_ndc[2 + k]) / camera.to_ndc[k];
        o.radius[k] = std::max(std::fabs(glass * 6.0f * row[k] / clip[2] / camera.to_ndc[k]), 0.003f);
      }
      o.depth = 0.1f / clip[2];
      for (int k = 0; k < 3; ++k) o.color[k] = l.color[k] * 0.35f, o.world[k] = l.position[k];
      o.bulb = glass, o.flare = sprites_.size() < 4 ? 0.8f - 0.15f * float(sprites_.size()) : 0.0f;
      sprites_.push_back(o);
    }
  }
  s::Night night_;
  std::vector<s::NightLight> lights_;
  std::vector<s::NightSprite> sprites_;
  g::RefCntAutoPtr<g::ITexture> effects_, layer_, picture_;
};

// A texture with its smaller levels, each a mean of four texels, from RGBA8 texels.
inline g::RefCntAutoPtr<g::ITexture> with_levels(Host& host, uint32_t side, std::vector<uint8_t> texels, bool srgb = false) {
  std::vector<std::vector<uint8_t>> levels(1, std::move(texels));
  for (uint32_t size = side / 2; size; size /= 2) {
    const std::vector<uint8_t>& from = levels.back();
    std::vector<uint8_t> to(size_t(size) * size * 4);
    for (uint32_t i = 0; i < size * size * 4; ++i) {
      const size_t at = (size_t(i / 4 / size) * 2 * size * 2 + (i / 4 % size) * 2) * 4 + i % 4, row = size_t(size) * 8;
      to[i] = uint8_t((from[at] + from[at + 4] + from[at + row] + from[at + row + 4] + 2) / 4);
    }
    levels.push_back(std::move(to));
  }
  std::vector<g::TextureSubResData> subs;
  for (size_t i = 0; i < levels.size(); ++i) subs.push_back(g::TextureSubResData(levels[i].data(), uint64_t(side >> i) * 4));
  g::TextureDesc d;
  d.Name = "a texture of the game's", d.Type = g::RESOURCE_DIM_TEX_2D, d.Width = d.Height = side, d.MipLevels = uint32_t(levels.size());
  d.Format = srgb ? g::TEX_FORMAT_RGBA8_UNORM_SRGB : g::TEX_FORMAT_RGBA8_UNORM;
  d.Usage = g::USAGE_IMMUTABLE, d.BindFlags = g::BIND_SHADER_RESOURCE;
  g::TextureData data(subs.data(), uint32_t(subs.size()));
  g::RefCntAutoPtr<g::ITexture> out;
  host.device->CreateTexture(d, &data, &out);
  return out;
}

// The game's grass as it turns white in the snow (its christmas_recolour.cpp), from values with and without sRGB.
inline bool white_grass(Host& host, const std::function<void(const char* name, g::ITexture* texture)>& keep) {
  constexpr uint32_t kSide = 256;
  std::vector<uint8_t> texels(size_t(kSide) * kSide * 4);
  for (uint32_t i = 0; i < kSide * kSide; ++i) {
    const float x = float(i % kSide), y = float(i / kSide), blade = 0.5f + 0.5f * std::sin(x * 0.45f + 2.0f * std::sin(y * 0.05f));
    const float c[4] = {0.16f + 0.25f * blade, 0.22f + 0.38f * blade, 0.06f + 0.12f * blade, blade > 0.35f ? 1.0f : 0.0f};
    for (int k = 0; k < 4; ++k) texels[size_t(i) * 4 + size_t(k)] = uint8_t(std::lround(c[k] * 255.0f));
  }
  static constexpr const char* kNames[2][2] = {{"white_grass", "white_grass_half"}, {"white_grass_srgb", "white_grass_srgb_half"}};
  for (int srgb = 0; srgb < 2; ++srgb) {
    const g::RefCntAutoPtr<g::ITexture> from = with_levels(host, kSide, texels, srgb != 0);
    if (!from) return false;
    // All white, then seven sixteenths of it: the same copy made again.
    for (int half = 0; half < 2; ++half) {
      g::ITexture* const made = host.white_grass(from->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE), srgb != 0, half ? 7 : 16);
      if (!made) return false;
      keep(kNames[srgb][half], made);
    }
  }
  return true;
}

// The wet copies of a gun's, a hand's and a vehicle's textures (its renderer.cpp's TakeWetRequests), with the bake of
// the places on their models.
class WetCopies {
 public:
  using Keep = std::function<void(const char* name, g::ITexture* texture)>;
  static constexpr const char* kControls = "wet_controls_facing";

  bool draw(Host& host, s::Sky& sky, const Keep& keep) {
    colour_ = picture(host, false), relief_ = picture(host, true), glowing_ = glowing(host);
    if (!colour_ || !relief_ || !glowing_) return false;
    // A gun of three parts, each on its bone, in two draws of one texture. A vehicle of four, two of them controls.
    WetModel gun = model(true), more = gun, truck = model(false);
    more.vertices.clear(), more.indices.clear();
    box(gun, 0, {0.0f, 0.0f, 0.30f}, {0.030f, 0.045f, 0.30f}, 0.02f, 0.02f, 0.46f);
    box(gun, 1, {0.0f, 0.03f, 0.75f}, {0.012f, 0.012f, 0.22f}, 0.52f, 0.04f, 0.42f);
    box(more, 2, {0.0f, -0.08f, 0.10f}, {0.015f, 0.09f, 0.03f}, 0.05f, 0.55f, 0.40f);
    finish(gun), finish(more);
    box(truck, 0, {0.0f, 0.8f, 0.0f}, {0.9f, 0.4f, 2.1f}, 0.02f, 0.02f, 0.60f);
    box(truck, 3, {0.3f, 1.3f, 0.4f}, {0.2f, 0.2f, 0.03f}, 0.66f, 0.05f, 0.30f);
    box(truck, 1, {0.8f, 0.4f, 1.4f}, {0.12f, 0.4f, 0.4f}, 0.04f, 0.66f, 0.30f);
    finish(truck);
    host.wet_feed(0, gun), host.wet_feed(0, more), host.wet_feed(1, truck);
    WetModel controls = truck;
    controls.clear_parts = 1ull << 3, controls.box_part = 1;
    const float box_of[6] = {0.6f, 0.0f, 1.0f, 1.0f, 0.42f, 1.9f};
    std::copy(box_of, box_of + 6, controls.box);
    if (host.controls_kept()) host.wet_feed(2, controls);
    WetFrame frames[3];
    // A worker bakes; what it has when no more comes is handed over last.
    for (const double until = host.real_ms() + 1500.0; host.real_ms() < until;) {
      for (int i = 0; i < 3; ++i) host.wet_get(i, frames[i]);
      host.frame([](g::IDeviceContext&) {});
    }
    host.wet_feed(0, gun), host.wet_feed(1, truck);  // nothing new but the world's down
    for (int i = 0; i < 2; ++i) {
      if (!host.wet_get(i, frames[i])) return false;
      keep(i ? "wet_truck_place" : "wet_gun_place", frames[i].place->GetTexture());
      keep(i ? "wet_truck_facing" : "wet_gun_facing", frames[i].facing->GetTexture());
    }
    if (frames[2].facing) keep(kControls, frames[2].facing->GetTexture());
    struct Copy {
      const char* name;
      int bake;
      bool relief, skin, vehicle;
      int mode;
      bool plain = false;
      bool glowing = false;  // the weapon skin's copy, brighter than white
    };
    const Copy copies[] = {
        {"wet_gun", 0, false, false, false, 3},         {"wet_gun_raised", 0, false, false, false, 2},
        {"wet_gun_flat", 0, false, false, false, 1},    {"wet_gun_unbaked", -1, false, false, false, 3},
        {"wet_gun_plain", 0, false, false, false, 3, true}, {"wet_hand", -1, false, true, false, 3},
        {"wet_truck", 1, false, false, true, 3},        {"wet_truck_relief", -1, true, false, true, 3},
        {"wet_gun_glowing", 0, false, false, false, 3, false, true},
    };
    double seconds = 40.0;
    for (const Copy& c : copies) {
      const g::RefCntAutoPtr<g::ITexture> to = target(host, 2 * kSize, c.vehicle ? 2 * kSize : kSize,
                                                      c.glowing ? g::TEX_FORMAT_RGBA16_FLOAT : g::TEX_FORMAT_RGBA8_UNORM);
      if (!to) return false;
      s::Sky::WetSurface surface;
      if (c.bake >= 0) {
        surface.a = frames[c.bake].place, surface.b = frames[c.bake].facing;
        std::copy(frames[c.bake].down, frames[c.bake].down + 3, surface.down);
        surface.uv_per_metre = frames[c.bake].uv_per_metre;
      }
      surface.eye[3] = c.vehicle ? 1.0f : 0.0f;
      surface.weapon = !c.vehicle, surface.layers[0] = 0.8f, surface.mode = c.mode;
      sky.SetWeaponWetPlain(c.plain);
      bool drawn = true;
      for (int i = 0; i < 3; ++i, seconds += 0.05) {
        host.frame([&](g::IDeviceContext& x) {
          drawn = sky.WetCopy(&x, (c.glowing ? glowing_ : c.relief ? relief_ : colour_)->GetDefaultView(g::TEXTURE_VIEW_SHADER_RESOURCE), to,
                              0.8f, 0.9f, false, seconds, c.skin, c.vehicle, c.relief, &surface) && drawn;
        });
      }
      if (!drawn) return false;
      keep(c.name, to);
    }
    return true;
  }

 private:
  static constexpr uint32_t kSize = 512;
  struct V { float x, y, z; };

  static void word(std::vector<uint8_t>& out, uint32_t v) {
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(uint8_t(v >> shift));
  }
  static void real(std::vector<uint8_t>& out, float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    word(out, bits);
  }
  // Values a half has room for (no infinities, no denormals).
  static void half(std::vector<uint8_t>& out, float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, 4);
    const int exponent = int(bits >> 23 & 255) - 112;
    const uint32_t h = exponent <= 0 ? bits >> 16 & 0x8000 : (bits >> 16 & 0x8000) | uint32_t(exponent) << 10 | (bits >> 13 & 1023);
    out.push_back(uint8_t(h >> 8)), out.push_back(uint8_t(h));
  }

  static WetModel model(bool weapon) {
    WetModel m;
    m.weapon = weapon;
    m.constants.assign(1024, 0.0f);
    m.position_half = m.uv_32 = !weapon, m.index_32 = !weapon;
    m.bone = weapon ? 12 : 8, m.uv = weapon ? 16 : 12, m.stride = weapon ? 24 : 20;
    if (weapon) {
      m.constants[255 * 4] = 3.0f;  // three rows a bone
      for (int b = 0; b < 3; ++b) {
        const float a = 0.4f + 0.3f * float(b), c = std::cos(a), n = std::sin(a);
        const float rows[12] = {c, 0.0f, n, 0.2f * float(b), 0.0f, 1.0f, 0.0f, 10.0f, -n, 0.0f, c, 5.0f};
        std::copy(rows, rows + 12, &m.constants[size_t(17 + 3 * b) * 4]);
      }
    } else {
      const float c = std::cos(0.25f), n = std::sin(0.25f);  // it stands on a slope
      const float rows[12] = {1.0f, 0.0f, 0.0f, 100.0f, 0.0f, c, -n, 20.0f, 0.0f, n, c, 50.0f};
      m.world_register = 9;
      std::copy(rows, rows + 12, &m.constants[9 * 4]);
    }
    return m;
  }
  // The six sides of a box, each in its own square of the texture.
  static void box(WetModel& m, int bone, V at, V h, float u0, float v0, float size) {
    const float cell = size / 3.0f;
    const float half_of[3] = {h.x, h.y, h.z}, middle[3] = {at.x, at.y, at.z};
    for (int side = 0; side < 6; ++side) {
      const int axis = side / 2, a = (axis + 1) % 3, b = (axis + 2) % 3;
      const float sign = side & 1 ? -1.0f : 1.0f;
      const uint32_t first = uint32_t(m.vertices.size() / m.stride);
      for (int corner = 0; corner < 4; ++corner) {
        const float s1 = corner & 1 ? 1.0f : -1.0f, s2 = corner & 2 ? 1.0f : -1.0f;
        float p[3];
        p[axis] = middle[axis] + sign * half_of[axis], p[a] = middle[a] + s1 * half_of[a], p[b] = middle[b] + s2 * half_of[b];
        for (float each : p) m.position_half ? half(m.vertices, each) : real(m.vertices, each);
        if (m.position_half) half(m.vertices, 1.0f);
        word(m.vertices, uint32_t(bone));  // its number is the fourth byte
        const float u = u0 + cell * (float(side % 3) + 0.05f + 0.9f * (s1 * 0.5f + 0.5f));
        const float v = v0 + cell * (float(side / 3) + 0.05f + 0.9f * (s2 * 0.5f + 0.5f));
        for (float each : {u, v}) m.uv_32 ? real(m.vertices, each) : half(m.vertices, each);
        if (!m.uv_32) word(m.vertices, 0);
      }
      const uint32_t list[6] = {first, first + 1, first + 2, first + 2, first + 1, first + 3};
      order_.insert(order_.end(), list, list + 6);
    }
  }
  // The triangles collected become the model's: a list, or for a vehicle a strip with its ends doubled.
  static void finish(WetModel& m) {
    std::vector<uint32_t> out;
    if (m.weapon) {
      out = order_;
    } else {
      m.primitive = 6;
      for (size_t i = 0; i < order_.size(); i += 6) {
        const uint32_t f = order_[i];
        if (!out.empty()) out.push_back(out.back()), out.push_back(f);
        for (uint32_t k = 0; k < 4; ++k) out.push_back(f + k);
      }
    }
    for (uint32_t i : out) {
      if (m.index_32) word(m.indices, i);
      else m.indices.push_back(uint8_t(i >> 8)), m.indices.push_back(uint8_t(i));
    }
    m.count = uint32_t(out.size());
    order_.clear();
  }

  // A model's colour, metal on the left and wood on the right, or its normals; with the smaller levels, whose last one
  // tells the shader what kind of texture it is.
  static g::RefCntAutoPtr<g::ITexture> picture(Host& host, bool relief) {
    std::vector<uint8_t> texels(size_t(kSize) * kSize * 4);
    for (uint32_t i = 0; i < kSize * kSize; ++i) {
      const float x = float(i % kSize), y = float(i / kSize), grain = 0.5f + 0.5f * std::sin(x * 0.11f + 3.0f * std::sin(y * 0.021f));
      const bool wood = x > 0.75f * float(kSize);
      const float c[4] = {relief ? 0.5f + 0.2f * std::sin(x * 0.19635f) : wood ? 0.45f + 0.2f * grain : 0.26f + 0.1f * grain,
                          relief ? 0.5f + 0.2f * std::sin(y * 0.09817f) : wood ? 0.27f + 0.1f * grain : 0.24f + 0.1f * grain,
                          relief ? 0.9f : wood ? 0.09f : 0.2f + 0.1f * grain, 0.6f + 0.4f * grain};
      for (int k = 0; k < 4; ++k) texels[size_t(i) * 4 + size_t(k)] = uint8_t(std::lround(c[k] * 255.0f));
    }
    return with_levels(host, kSize, std::move(texels));
  }
  // A gun with a skin: near black, with lightning up to two and a half times white. Its smaller levels too.
  static g::RefCntAutoPtr<g::ITexture> glowing(Host& host) {
    std::vector<std::vector<float>> levels;
    std::vector<g::TextureSubResData> subs;
    for (uint32_t side = kSize; side; side /= 2) {
      std::vector<float>& t = levels.emplace_back(size_t(side) * side * 4);
      for (uint32_t i = 0; i < side * side; ++i) {
        const float x = (float(i % side) + 0.5f) / float(side), y = (float(i / side) + 0.5f) / float(side);
        const float arc = std::exp(-std::fabs(y - 0.5f - 0.2f * std::sin(x * 9.0f)) * 40.0f);
        const float c[4] = {0.03f + 0.9f * arc, 0.035f + 1.6f * arc, 0.05f + 2.4f * arc, 0.7f};
        std::copy(c, c + 4, &t[size_t(i) * 4]);
      }
    }
    for (size_t i = 0; i < levels.size(); ++i) subs.push_back(g::TextureSubResData(levels[i].data(), uint64_t(kSize >> i) * 16));
    g::TextureDesc d;
    d.Name = "a skin's copy", d.Type = g::RESOURCE_DIM_TEX_2D, d.Width = d.Height = kSize, d.MipLevels = uint32_t(levels.size());
    d.Format = g::TEX_FORMAT_RGBA32_FLOAT;
    d.Usage = g::USAGE_IMMUTABLE, d.BindFlags = g::BIND_SHADER_RESOURCE;
    g::TextureData data(subs.data(), uint32_t(subs.size()));
    g::RefCntAutoPtr<g::ITexture> out;
    host.device->CreateTexture(d, &data, &out);
    return out;
  }
  static g::RefCntAutoPtr<g::ITexture> target(Host& host, uint32_t width, uint32_t height, g::TEXTURE_FORMAT format) {
    g::TextureDesc d;
    d.Name = "a wet texture", d.Type = g::RESOURCE_DIM_TEX_2D_ARRAY, d.Width = width, d.Height = height, d.ArraySize = 1;
    d.Format = format, d.MipLevels = 0;
    d.BindFlags = g::BIND_SHADER_RESOURCE | g::BIND_RENDER_TARGET, d.MiscFlags = g::MISC_TEXTURE_FLAG_GENERATE_MIPS;
    g::RefCntAutoPtr<g::ITexture> out;
    host.device->CreateTexture(d, nullptr, &out);
    return out;
  }

  static inline std::vector<uint32_t> order_;
  g::RefCntAutoPtr<g::ITexture> colour_, relief_, glowing_;
};

}  // namespace weather_test
