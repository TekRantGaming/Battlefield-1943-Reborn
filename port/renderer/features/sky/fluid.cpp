// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS(TM)): the author's parts of this file are under
// the MIT License or Apache 2.0 (LICENSE-WeatherSphere, with its NOTICE); one change by TekRantGaming and contributors stays under
// LICENSE; the port keeps threejs-particle-fluids' own MIT notice (Daniel Greenheck and Bryan Amrein).
//
// A GPU particle fluid (fluid.h; D227): the air (position based fluids, XPBD density constraints, a hash grid with a
// counting sort and neighbour lists, vorticity confinement, XSPH viscosity) and its smoke tracers, as compute passes.
// 0.4.8.14's fluid.cpp, changed to our own GPU layer (../weather/gfx); its shaders are made by ../weather/shaders.py.

#include "fluid.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "../api/feature_switch.h"
#include "../weather/common.h"

namespace bf::render::weather {
using namespace gfx;
namespace {

constexpr uint32_t kMaxNeighbours = 64;
constexpr uint32_t kAirCells = 4096;  // fluid_lean.glsl's kCells

struct Constants {
  float domain_min[4];   // w: 3 in 3D, 2 in 2D
  float domain_max[4];   // w: the step's dt
  float kernel[4];       // h, h², poly6's coefficient, the spiky gradient's
  float solve[4];        // rest density, its inverse, the relaxation, a particle's mass
  float counts[4];       // particles, tracers, the hash table's size, the cell size
  float flow[4];         // vorticity, viscosity, the tracers' life, drag
  float force0[4];       // gravity, swirl
  float force1[4];       // the centre, pull
  float force2[4];       // reach, Coriolis, the splat weight, tracers emitted this step
  float force3[4];       // the updraft's radius (sink), where its air comes back (source), the step's number, the most speed
  float pattern0[4];     // D229: the pattern's two layers, their blend, its turn
  float pattern1[4];     // its zoom, the organisation, the disc's radius, 1 with a pattern
  float pattern2[4];     // the cells' time
  float splat_min[4];    // w: where the emitted tracers start (a ring)
  float splat_size[4];
  float cloud0[4];       // D229: the flow's speed, 1 to restart phase a, b
  float cloud1[4];       // the weather map: the domain's origin in the sky (x, z), the sky's units a domain unit, 1 / its size
  float cloud2[4];       // phase b's share, the convection, its rate, 1 to reset
  float cloud3[4];       // the sky's drift (x, z)
  uint32_t splat_dims[4];  // w: emitters
  uint32_t cloud_dims[4];  // D229: the cloud field's texels (x, z), the velocity grid's cells (x, z)
  float emit[FluidSim::kMaxEmitters][4];
};

// MakePass's flags: what a pass has besides the buffers.
constexpr uint32_t kPassDensity = 1;  // the density volume (written)
constexpr uint32_t kPassPattern = 2;  // the storm's pattern (read)
constexpr uint32_t kPassClouds = 4;   // D229: the cloud field (read one, write the other) and the weather map
constexpr uint32_t kPassBlockSums = 8;  // the buckets' scan's sum of each block

uint32_t NextPow2(uint32_t n) {
  uint32_t p = 1;
  while (p < n) p <<= 1;
  return p;
}

}  // namespace

FluidSim::~FluidSim() = default;

bool FluidSim::MakePass(const char* program, const char* name, Pass& out, uint32_t flags) {
  RefCntAutoPtr<IShader> cs = MakeShader(device_, program);
  if (!cs) return false;
  ComputePipelineStateCreateInfo info;
  info.PSODesc.Name = name;
  info.PSODesc.PipelineType = PIPELINE_TYPE_COMPUTE;
  info.pCS = cs;
  const SpecializationConstant by_number{"BY_ID", 1};
  if (config_.by_number && std::strcmp(program, "fluid_scatter_cs") == 0)
    info.pSpecializationConstants = &by_number, info.NumSpecializationConstants = 1;
  // Only the resolve pass writes the density volume and only the tracers' pass reads the pattern (dynamic variables;
  // the rest are bound once, static). The 18
  // storage buffers as plain ones: as Vulkan's dynamic storage buffers they passed the AMD driver's limit of 8 a
  // pipeline (run fluid1).
  const bool image = flags & kPassDensity;
  static constexpr const char* kBuffers[] = {"FluidPos",   "FluidPred",  "FluidVel",    "FluidLambda",   "FluidDelta",
                                             "FluidOmega", "FluidEta",   "FluidDv",     "FluidKey",      "FluidCounts",
                                             "FluidStarts", "FluidCursor", "FluidSorted", "FluidNbr", "FluidNbrCount",
                                             "FluidTPos",  "FluidTVel",  "FluidAccum", "FluidGridSum", "FluidGridVel"};
  std::vector<ShaderResourceVariableDesc> variables;
  for (const char* b : kBuffers)
    variables.push_back({SHADER_TYPE_COMPUTE, b, SHADER_RESOURCE_VARIABLE_TYPE_STATIC, SHADER_VARIABLE_FLAG_NO_DYNAMIC_BUFFERS});
  const bool block_sums = flags & kPassBlockSums;
  if (block_sums)
    variables.push_back({SHADER_TYPE_COMPUTE, "FluidBlockSums", SHADER_RESOURCE_VARIABLE_TYPE_STATIC,
                         SHADER_VARIABLE_FLAG_NO_DYNAMIC_BUFFERS});
  if (image) variables.push_back({SHADER_TYPE_COMPUTE, "g_density", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC});
  const bool pattern = flags & kPassPattern, clouds = flags & kPassClouds;
  if (pattern) variables.push_back({SHADER_TYPE_COMPUTE, "g_pattern", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC});
  if (clouds)
    for (const char* v : {"g_cloud_in", "g_cloud_out", "g_conv_in", "g_conv_out", "g_weather", "g_shape"})
      variables.push_back({SHADER_TYPE_COMPUTE, v, SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC});
  SamplerDesc lin, wrap;
  lin.MinFilter = lin.MagFilter = lin.MipFilter = FILTER_TYPE_LINEAR;
  lin.AddressU = lin.AddressV = lin.AddressW = TEXTURE_ADDRESS_CLAMP;
  wrap.MinFilter = wrap.MagFilter = wrap.MipFilter = FILTER_TYPE_LINEAR;
  wrap.AddressU = wrap.AddressV = wrap.AddressW = TEXTURE_ADDRESS_WRAP;
  ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_COMPUTE, "g_pattern", lin},
                                     {SHADER_TYPE_COMPUTE, "g_cloud_in", lin},
                                     {SHADER_TYPE_COMPUTE, "g_conv_in", lin},
                                     {SHADER_TYPE_COMPUTE, "g_weather", wrap},
                                     {SHADER_TYPE_COMPUTE, "g_shape", wrap}};
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
  info.PSODesc.ResourceLayout.Variables = variables.data();
  info.PSODesc.ResourceLayout.NumVariables = uint32_t(variables.size());
  info.PSODesc.ResourceLayout.ImmutableSamplers = pattern ? samplers : nullptr;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = clouds ? 5 : pattern ? 1 : 0;
  device_->CreateComputePipelineState(info, &out.pso);
  if (!out.pso) return false;
  auto set = [&](const char* var, IBuffer* buffer) {
    if (auto* v = out.pso->GetStaticVariableByName(SHADER_TYPE_COMPUTE, var))
      v->Set(buffer->GetDefaultView(BUFFER_VIEW_UNORDERED_ACCESS));
  };
  if (auto* v = out.pso->GetStaticVariableByName(SHADER_TYPE_COMPUTE, "FluidConstants")) v->Set(constants_);
  set("FluidPos", pos_), set("FluidPred", pred_), set("FluidVel", vel_), set("FluidLambda", lambda_);
  set("FluidDelta", delta_), set("FluidOmega", omega_), set("FluidEta", eta_), set("FluidDv", dv_);
  set("FluidKey", key_), set("FluidCounts", counts_), set("FluidStarts", starts_), set("FluidCursor", cursor_);
  set("FluidSorted", sorted_), set("FluidNbr", nbr_), set("FluidNbrCount", nbr_count_), set("FluidTPos", tpos_);
  set("FluidTVel", tvel_), set("FluidAccum", accum_), set("FluidGridSum", grid_sum_), set("FluidGridVel", grid_vel_);
  if (block_sums) set("FluidBlockSums", block_sums_);
  out.pso->CreateShaderResourceBinding(&out.srb, true);
  if (!out.srb) return false;
  if (image)
    if (auto* v = out.srb->GetVariableByName(SHADER_TYPE_COMPUTE, "g_density"))
      v->Set(density_->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
  return true;
}

// A pass of the leaner air: every buffer is named, and the layer waits for those alone that the pass before wrote.
bool FluidSim::MakeAirPass(const char* program, const char* name, Pass& out, std::initializer_list<Bound> buffers) {
  if (!out.pso) {
    RefCntAutoPtr<IShader> cs = MakeShader(device_, program);
    if (!cs) return false;
    ComputePipelineStateCreateInfo info;
    info.PSODesc.Name = name;
    info.PSODesc.PipelineType = PIPELINE_TYPE_COMPUTE;
    info.pCS = cs;
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_MUTABLE;
    const SpecializationConstant by_number{"BY_ID", 1};
    if (config_.by_number && std::strcmp(program, "fluid_lean_sort_cs") == 0)
      info.pSpecializationConstants = &by_number, info.NumSpecializationConstants = 1;
    device_->CreateComputePipelineState(info, &out.pso);
  }
  if (!out.pso) return false;
  out.pso->CreateShaderResourceBinding(&out.srb, true);
  if (!out.srb) return false;
  if (auto* v = out.srb->GetVariableByName(SHADER_TYPE_COMPUTE, "FluidConstants")) v->Set(constants_);
  for (const Bound& b : buffers) {
    auto* v = out.srb->GetVariableByName(SHADER_TYPE_COMPUTE, b.name);
    if (!v) return fail("fluid {}: {} has no {}", name_, program, b.name), false;
    v->Set(b.buffer->GetDefaultView(BUFFER_VIEW_UNORDERED_ACCESS));
  }
  return true;
}

bool FluidSim::MakeAir() {
  Air& a = air_;
  bool ok = true;
  const auto make = [&](const char* program, const char* name, Pass& out, std::initializer_list<Bound> buffers) {
    ok = ok && MakeAirPass(program, name, out, buffers);
  };
  // (The passes of a pair share the pipeline.)
  const auto both = [&](Pass* pair) { pair[1].pso = pair[0].pso; };
  make("fluid_lean_scan_cs", "fluid air scan", a.scan, {{"AirCounts", a.counts}, {"AirStarts", a.starts}});
  make("fluid_lean_near_cs", "fluid air near", a.near_pass,
       {{"AirAhead", a.ahead[1]},
        {"AirStarts", a.starts},
        {"AirNear", a.near},
        {"AirNearCounts", a.near_counts},
        {"AirPressures", a.pressures}});
  for (int k = 0; k < 2 && ok; ++k) {
    make("fluid_lean_predict_cs", "fluid air predict", a.predict[k],
         {{"AirPlaces", a.places[k]},
          {"AirSpeeds", a.speeds[k]},
          {"AirIds", a.ids[k]},
          {"AirAhead", a.ahead[0]},
          {"AirCells", a.cells},
          {"AirCounts", a.counts}});
    make("fluid_lean_sort_cs", "fluid air sort", a.sort[k],
         {{"AirPlaces", a.places[k]},
          {"AirIds", a.ids[k]},
          {"AirAhead", a.ahead[0]},
          {"AirCells", a.cells},
          {"AirCounts", a.counts},
          {"AirStarts", a.starts},
          {"AirPlacesTo", a.places[k ^ 1]},
          {"AirIdsTo", a.ids[k ^ 1]},
          {"AirAheadTo", a.ahead[1]}});
    make("fluid_lean_pressure_cs", "fluid air pressure", a.pressure[k],
         {{"AirNear", a.near},
          {"AirNearCounts", a.near_counts},
          {"AirAhead", a.ahead[1 + k]},
          {"AirPressures", a.pressures}});
    make("fluid_lean_push_cs", "fluid air push", a.push[k],
         {{"AirNear", a.near},
          {"AirNearCounts", a.near_counts},
          {"AirAhead", a.ahead[1 + k]},
          {"AirPressures", a.pressures},
          {"AirAheadTo", a.ahead[1 + (k ^ 1)]}});
    make("fluid_lean_curl_cs", "fluid air curl", a.curl[k],
         {{"AirNear", a.near},
          {"AirNearCounts", a.near_counts},
          {"AirPlaces", a.places[k]},
          {"AirSpeeds", a.speeds[k]},
          {"AirTurns", a.turns},
          {"AirChanges", a.changes}});
    make("fluid_lean_turn_cs", "fluid air turn", a.turn[k],
         {{"AirNear", a.near},
          {"AirNearCounts", a.near_counts},
          {"AirPlaces", a.places[k]},
          {"AirSpeeds", a.speeds[k]},
          {"AirTurns", a.turns},
          {"AirChanges", a.changes}});
    make("fluid_lean_grid_splat_cs", "fluid air grid splat", a.grid_splat[k],
         {{"AirPlaces", a.places[k]}, {"AirSpeeds", a.speeds[k]}, {"FluidGridSum", grid_sum_}});
    for (int from = 0; from < 2; ++from) {
      if (k || from) a.arrive[k][from].pso = a.arrive[0][0].pso;
      make("fluid_lean_arrive_cs", "fluid air arrive", a.arrive[k][from],
           {{"AirNear", a.near},
            {"AirNearCounts", a.near_counts},
            {"AirAhead", a.ahead[1 + from]},
            {"AirPressures", a.pressures},
            {"AirPlaces", a.places[k]},
            {"AirSpeeds", a.speeds[k]}});
    }
    if (k == 0)
      both(a.predict), both(a.sort), both(a.pressure), both(a.push), both(a.curl), both(a.turn), both(a.grid_splat);
  }
  return ok;
}

bool FluidSim::Initialize(IRenderDevice* device, const Config& config, const char* name) {
  device_ = device;
  config_ = config;
  name_ = name ? name : "fluid";
  const uint32_t n = std::max(config.particles, 64u), t = std::max(config.tracers, 64u);
  config_.particles = n, config_.tracers = t;
  if (!config.three_d) config_.splat_dims[1] = 1;
  table_ = std::min(NextPow2(n * 2), 1u << 20);
  h_ = config.spacing * config.h_factor;
  // The rest density: the kernel summed over a lattice at the rest spacing (square in 2D, cubic in 3D), a particle's
  // mass 1; the relaxation, a share of the constraint's gradient norm there (PBF's epsilon).
  {
    const double kPi = 3.14159265358979;
    const double h = h_, d = config.spacing;
    const double poly6 = config.three_d ? 315.0 / (64.0 * kPi * std::pow(h, 9)) : 4.0 / (kPi * std::pow(h, 8));
    const double spiky = config.three_d ? 45.0 / (kPi * std::pow(h, 6)) : 30.0 / (kPi * std::pow(h, 5));
    const int reach = int(std::ceil(h / d));
    double rho = 0.0, gsq = 0.0;
    for (int x = -reach; x <= reach; ++x)
      for (int y = config.three_d ? -reach : 0; y <= (config.three_d ? reach : 0); ++y)
        for (int z = -reach; z <= reach; ++z) {
          const double r2 = (x * x + y * y + z * z) * d * d;
          if (r2 >= h * h) continue;
          rho += poly6 * std::pow(h * h - r2, 3);
          const double r = std::sqrt(r2), tt = h - r;
          if (r > 0.0) gsq += std::pow(spiky * tt * tt, 2);
        }
    rest_density_ = float(rho);
    relaxation_ = float(config.relaxation * gsq / (rho * rho));
  }
  BufferDesc cb;
  cb.Name = "fluid constants";
  cb.Size = sizeof(Constants);
  cb.Usage = USAGE_DYNAMIC;
  cb.BindFlags = BIND_UNIFORM_BUFFER;
  cb.CPUAccessFlags = CPU_ACCESS_WRITE;
  device->CreateBuffer(cb, nullptr, &constants_);
  auto buffer = [&](const char* label, uint64_t count, uint32_t stride, const void* init, RefCntAutoPtr<IBuffer>& out) {
    BufferDesc d;
    const std::string full = "fluid " + name_ + " " + label;
    d.Name = full.c_str();
    d.Size = count * stride;
    d.Usage = USAGE_DEFAULT;
    d.BindFlags = BIND_UNORDERED_ACCESS | BIND_SHADER_RESOURCE;
    d.Mode = BUFFER_MODE_STRUCTURED;
    d.ElementByteStride = stride;
    BufferData data(init, init ? d.Size : 0);
    device->CreateBuffer(d, init ? &data : nullptr, &out);
  };
  // Ours: the leaner air, where its cells fit (fluid_lean.glsl: a column's next cell, too, has a start).
  const uint32_t across =
      uint32_t(std::max(std::floor((config_.domain_max[2] - config_.domain_min[2]) / h_), 0.0f)) + 1;
  lean_ = config_.lean && features::feature_on("BF_FEATURES_LEAN_STORM") && !config_.three_d &&
          config_.cloud_dims[0] > 0 && config_.cloud_dims[1] > 0 && config_.iterations > 0 &&
          across * across + 1 < kAirCells && n <= 65536 &&
          config_.domain_max[0] - config_.domain_min[0] <= config_.domain_max[2] - config_.domain_min[2];
  const std::vector<float> zeros4(size_t(std::max(n, t)) * 4, 0.0f);
  std::vector<float> dead(size_t(t) * 4, 0.0f);
  for (uint32_t i = 0; i < t; ++i) dead[size_t(i) * 4 + 3] = -1.0f;
  const uint32_t voxels = config_.splat_dims[0] * config_.splat_dims[1] * config_.splat_dims[2];
  const std::vector<uint32_t> zero_u(std::max<size_t>({size_t(table_), size_t(voxels), size_t(n) * kMaxNeighbours}), 0u);
  if (lean_) {
    Air& a = air_ = Air();
    std::vector<uint32_t> ids(n);
    for (uint32_t i = 0; i < n; ++i) ids[i] = i;
    for (int k = 0; k < 2; ++k) {
      buffer("air places", n, 8, zeros4.data(), a.places[k]);
      buffer("air speeds", n, 8, zeros4.data(), a.speeds[k]);
      buffer("air numbers", n, 4, ids.data(), a.ids[k]);
    }
    for (auto& ahead : a.ahead) buffer("air places ahead", n, 8, zeros4.data(), ahead);
    buffer("air cells", n, 4, zero_u.data(), a.cells);
    buffer("air counts", kAirCells, 4, zero_u.data(), a.counts);
    buffer("air starts", kAirCells, 4, zero_u.data(), a.starts);
    buffer("air neighbours", uint64_t(n) * kMaxNeighbours / 2, 4, zero_u.data(), a.near);
    buffer("air neighbour counts", n, 4, zero_u.data(), a.near_counts);
    buffer("air pressures", n, 4, zero_u.data(), a.pressures);
    buffer("air turns", n, 4, zero_u.data(), a.turns);
    buffer("air changes", n, 16, zeros4.data(), a.changes);
    // (Not by their addresses: a RefCntAutoPtr whose address is taken lets its object go.)
    for (const IBuffer* made :
         {a.places[0].RawPtr(), a.places[1].RawPtr(), a.speeds[0].RawPtr(), a.speeds[1].RawPtr(), a.ids[0].RawPtr(),
          a.ids[1].RawPtr(), a.ahead[0].RawPtr(), a.ahead[1].RawPtr(), a.ahead[2].RawPtr(), a.cells.RawPtr(),
          a.counts.RawPtr(), a.starts.RawPtr(), a.near.RawPtr(), a.near_counts.RawPtr(), a.pressures.RawPtr(),
          a.turns.RawPtr(), a.changes.RawPtr()})
      if (!made) return fail("fluid {}: its buffers could not be made", name_), false;
  } else {
    buffer("positions", n, 16, zeros4.data(), pos_);
    buffer("predicted", n, 16, zeros4.data(), pred_);
    buffer("velocities", n, 16, zeros4.data(), vel_);
    buffer("lambda", n, 4, zero_u.data(), lambda_);
    buffer("delta", n, 16, zeros4.data(), delta_);
    buffer("omega", n, 16, zeros4.data(), omega_);
    buffer("eta", n, 16, zeros4.data(), eta_);
    buffer("dv", n, 16, zeros4.data(), dv_);
    buffer("keys", n, 4, zero_u.data(), key_);
    buffer("counts", table_, 4, zero_u.data(), counts_);
    buffer("starts", table_, 4, zero_u.data(), starts_);
    buffer("cursor", table_, 4, zero_u.data(), cursor_);
    buffer("sorted", n, 4, zero_u.data(), sorted_);
    buffer("neighbours", uint64_t(n) * kMaxNeighbours, 4, zero_u.data(), nbr_);
    buffer("neighbour counts", n, 4, zero_u.data(), nbr_count_);
    buffer("tracer positions", t, 16, dead.data(), tpos_);
    buffer("tracer velocities", t, 16, zeros4.data(), tvel_);
    buffer("density sums", voxels, 4, zero_u.data(), accum_);
    buffer("block sums", (table_ + 255) / 256, 4, zero_u.data(), block_sums_);
  }
  // D229: the cloud field (2D only), its grid's buffers a cell's worth without one (every pass declares them).
  if (config_.three_d) config_.cloud_dims[0] = config_.cloud_dims[1] = 0;
  const bool clouds = config_.cloud_dims[0] > 0 && config_.cloud_dims[1] > 0;
  for (auto& g : config_.grid_dims) g = std::clamp(g, 2u, 1024u);
  const uint32_t cells = clouds ? config_.grid_dims[0] * config_.grid_dims[1] : 1;
  {
    const std::vector<int32_t> zero_i(size_t(cells) * 3, 0);
    buffer("grid sums", uint64_t(cells) * 3, 4, zero_i.data(), grid_sum_);
    buffer("grid velocities", cells, 8, zero_i.data(), grid_vel_);
  }
  if (clouds) {
    const std::vector<float> zero_f(size_t(config_.cloud_dims[0]) * config_.cloud_dims[1] * 4, 0.0f);
    auto field = [&](const char* what, int k, TEXTURE_FORMAT format, uint32_t texel, RefCntAutoPtr<ITexture>& out) {
      TextureDesc cd;
      const std::string cname = "fluid " + name_ + " " + what + " " + std::to_string(k);
      cd.Name = cname.c_str();
      cd.Type = RESOURCE_DIM_TEX_2D;
      cd.Width = config_.cloud_dims[0], cd.Height = config_.cloud_dims[1];
      cd.Format = format;
      cd.BindFlags = BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS;
      TextureSubResData sub{zero_f.data(), uint64_t(config_.cloud_dims[0]) * texel};
      TextureData data(&sub, 1);
      device->CreateTexture(cd, &data, &out);
    };
    for (int k = 0; k < 2; ++k) {
      field("flow", k, TEX_FORMAT_RGBA32_FLOAT, 16, cloud_[k]);
      field("convection", k, TEX_FORMAT_RGBA16_FLOAT, 8, conv_[k]);
    }
    TextureDesc wd;
    wd.Name = "fluid no weather";
    wd.Type = RESOURCE_DIM_TEX_2D;
    wd.Width = wd.Height = 1;
    wd.Format = TEX_FORMAT_RG8_UNORM;
    wd.Usage = USAGE_IMMUTABLE;
    wd.BindFlags = BIND_SHADER_RESOURCE;
    const uint8_t zero2[2] = {};
    TextureSubResData wsub{zero2, 2};
    TextureData wdata(&wsub, 1);
    device->CreateTexture(wd, &wdata, &no_weather_);
    TextureDesc sd;  // D234: bound while the sky's shape volume is not known
    sd.Name = "fluid no shape";
    sd.Type = RESOURCE_DIM_TEX_3D;
    sd.Width = sd.Height = sd.Depth = 1;
    sd.Format = TEX_FORMAT_RGBA8_UNORM;
    sd.Usage = USAGE_IMMUTABLE;
    sd.BindFlags = BIND_SHADER_RESOURCE;
    const uint8_t zero4[4] = {};
    TextureSubResData ssub{zero4, 4, 4};
    TextureData sdata(&ssub, 1);
    device->CreateTexture(sd, &sdata, &no_shape_);
    if (!cloud_[0] || !cloud_[1] || !conv_[0] || !conv_[1] || !no_weather_ || !no_shape_) {
      fail("fluid {}: its cloud field could not be made", name_);
      return false;
    }
  }
  if (!lean_) {
    TextureDesc td;
    const std::string tname = "fluid " + name_ + " density";
    td.Name = tname.c_str();
    td.Type = RESOURCE_DIM_TEX_3D;
    td.Width = config_.splat_dims[0], td.Height = config_.splat_dims[1], td.Depth = config_.splat_dims[2];
    td.Format = TEX_FORMAT_R32_FLOAT;
    td.BindFlags = BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS;
    device->CreateTexture(td, nullptr, &density_);
  }
  {  // D229: a layer of nothing for the pattern's place while there is none
    TextureDesc nd;
    nd.Name = "fluid no pattern";
    nd.Type = RESOURCE_DIM_TEX_2D_ARRAY;
    nd.Width = nd.Height = 1, nd.ArraySize = 1;
    nd.Format = TEX_FORMAT_R8_UNORM;
    nd.Usage = USAGE_IMMUTABLE;
    nd.BindFlags = BIND_SHADER_RESOURCE;
    const uint8_t zero = 0;
    TextureSubResData sub{&zero, 1};
    TextureData data(&sub, 1);
    device->CreateTexture(nd, &data, &no_pattern_);
  }
  if (!constants_ || !no_pattern_ || !grid_sum_ || !grid_vel_ ||
      (!lean_ &&
       (!pos_ || !pred_ || !vel_ || !lambda_ || !delta_ || !omega_ || !eta_ || !dv_ || !key_ || !counts_ || !starts_ ||
        !cursor_ || !sorted_ || !nbr_ || !nbr_count_ || !tpos_ || !tvel_ || !accum_ || !density_ || !block_sums_))) {
    fail("fluid {}: its buffers could not be made", name_);
    return false;
  }
  const bool ok =
      lean_ ? MakeAir() && MakePass("fluid_grid_resolve_cs", "fluid air grid resolve", grid_resolve_) &&
                  MakePass("fluid_clouds_cs", "fluid clouds", cloud_pass_, kPassPattern | kPassClouds)
            : MakePass("fluid_predict_cs", "fluid predict", predict_) &&
                  MakePass("fluid_clear_cs", "fluid clear", clear_) && MakePass("fluid_hash_cs", "fluid hash", hash_) &&
                  MakePass("fluid_scan_blocks_cs", "fluid scan blocks", scan_blocks_, kPassBlockSums) &&
                  MakePass("fluid_scan_sums_cs", "fluid scan sums", scan_sums_, kPassBlockSums) &&
                  MakePass("fluid_scan_add_cs", "fluid scan add", scan_add_, kPassBlockSums) &&
                  MakePass("fluid_scatter_cs", "fluid scatter", scatter_) &&
                  MakePass("fluid_neighbours_cs", "fluid neighbours", neighbours_) &&
                  MakePass("fluid_lambda_cs", "fluid lambda", lambda_pass_) &&
                  MakePass("fluid_delta_cs", "fluid delta", delta_pass_) &&
                  MakePass("fluid_apply_cs", "fluid apply", apply_) &&
                  MakePass("fluid_advect_cs", "fluid advect", advect_) &&
                  MakePass("fluid_curl_cs", "fluid curl", curl_) &&
                  MakePass("fluid_gradient_cs", "fluid vorticity gradient", gradient_) &&
                  MakePass("fluid_vapply_cs", "fluid velocity apply", vapply_) &&
                  MakePass("fluid_tracers_cs", "fluid tracers", tracers_, kPassPattern) &&
                  MakePass("fluid_splat_cs", "fluid splat", splat_) &&
                  MakePass("fluid_resolve_cs", "fluid resolve", resolve_, kPassDensity) &&
                  (!clouds || (MakePass("fluid_grid_splat_cs", "fluid grid splat", grid_splat_) &&
                               MakePass("fluid_grid_resolve_cs", "fluid grid resolve", grid_resolve_) &&
                               MakePass("fluid_clouds_cs", "fluid clouds", cloud_pass_, kPassPattern | kPassClouds)));
  if (!ok) {
    fail("fluid {}: its passes could not be made", name_);
    return false;
  }
  if (clouds) {
    cloud_index_ = 0;
    cloud_view_ = cloud_[0]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    conv_view_ = conv_[0]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    say("fluid {}: a flow map of {}x{} carried on a velocity grid of {}x{} (D229)", name_,
                config_.cloud_dims[0], config_.cloud_dims[1], config_.grid_dims[0], config_.grid_dims[1]);
  }
  ready_ = true;
  say("fluid {} (D227): {} particles ({}D), {} tracers, spacing {:.1f} m, h {:.1f} m, rest density {:.4g}, relaxation "
      "{:.3g}, {}, density volume {}x{}x{}",
      name_, n, config.three_d ? 3 : 2, t, config.spacing, h_, rest_density_, relaxation_,
      lean_ ? "laid in the order of " + std::to_string(across * across) + " cells" : "hash table " + std::to_string(table_),
      config_.splat_dims[0], config_.splat_dims[1], config_.splat_dims[2]);
  return true;
}

void FluidSim::Seed(IDeviceContext* context, const float centre[3], float) {
  if (!ready_) return;
  const uint32_t n = config_.particles;
  std::vector<float> p(size_t(n) * 4, 0.0f);
  const double golden = 2.399963229728653;
  if (!config_.three_d) {
    // A sunflower: even spacing in a disc of the rest spacing's area per particle.
    const double radius = config_.spacing * std::sqrt(double(n) / 3.14159265358979);
    for (uint32_t k = 0; k < n; ++k) {
      const double r = radius * std::sqrt((k + 0.5) / n), a = k * golden;
      p[size_t(k) * 4 + 0] = centre[0] + float(r * std::cos(a));
      p[size_t(k) * 4 + 1] = config_.domain_min[1];
      p[size_t(k) * 4 + 2] = centre[2] + float(r * std::sin(a));
    }
  } else {
    // A cubic lattice cut to a ball, nearest first.
    const int side = int(std::ceil(std::cbrt(double(n) * 6.0 / 3.14159265358979))) + 2;
    std::vector<std::array<float, 3>> pts;
    for (int x = -side / 2; x <= side / 2; ++x)
      for (int y = -side / 2; y <= side / 2; ++y)
        for (int z = -side / 2; z <= side / 2; ++z) pts.push_back({float(x), float(y), float(z)});
    std::sort(pts.begin(), pts.end(), [](const auto& a, const auto& b) {
      return a[0] * a[0] + a[1] * a[1] + a[2] * a[2] < b[0] * b[0] + b[1] * b[1] + b[2] * b[2];
    });
    for (uint32_t k = 0; k < n && k < pts.size(); ++k)
      for (int c = 0; c < 3; ++c) p[size_t(k) * 4 + c] = centre[c] + pts[k][c] * config_.spacing;
  }
  const std::vector<float> zeros(p.size(), 0.0f);
  if (lean_) {
    std::vector<float> places(size_t(n) * 2);
    std::vector<uint32_t> ids(n);
    for (uint32_t k = 0; k < n; ++k)
      places[size_t(k) * 2] = p[size_t(k) * 4], places[size_t(k) * 2 + 1] = p[size_t(k) * 4 + 2], ids[k] = k;
    context->UpdateBuffer(air_.places[air_.now], 0, places.size() * 4, places.data(),
                          RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->UpdateBuffer(air_.speeds[air_.now], 0, places.size() * 4, zeros.data(),
                          RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->UpdateBuffer(air_.ids[air_.now], 0, ids.size() * 4, ids.data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    return;
  }
  context->UpdateBuffer(pos_, 0, p.size() * 4, p.data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->UpdateBuffer(pred_, 0, p.size() * 4, p.data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->UpdateBuffer(vel_, 0, zeros.size() * 4, zeros.data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
}

void FluidSim::Dispatch(IDeviceContext* context, Pass& pass, uint32_t threads, uint32_t local_size) {
  context->SetPipelineState(pass.pso);
  context->CommitShaderResources(pass.srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  const uint32_t groups = (threads + local_size - 1) / local_size;
  context->DispatchCompute(DispatchComputeAttribs(std::min(groups, 65535u), 1, 1));  // (to 4 million threads)
  // What one pass writes the next reads: a barrier on every buffer (UAV to UAV).
  IBuffer* all[] = {pos_, pred_, vel_, lambda_, delta_, omega_, eta_, dv_, key_, counts_,
                    starts_, cursor_, sorted_, nbr_, nbr_count_, tpos_, tvel_, accum_, grid_sum_, grid_vel_,
                    block_sums_};
  StateTransitionDesc barriers[std::size(all)];
  for (size_t k = 0; k < std::size(all); ++k)
    barriers[k] = StateTransitionDesc(all[k], RESOURCE_STATE_UNORDERED_ACCESS, RESOURCE_STATE_UNORDERED_ACCESS,
                                      STATE_TRANSITION_FLAG_UPDATE_STATE);
  context->TransitionResourceStates(uint32_t(std::size(barriers)), barriers);
}

void FluidSim::DispatchAir(IDeviceContext* context, Pass& pass, uint32_t threads, uint32_t local_size) {
  context->SetPipelineState(pass.pso);
  context->CommitShaderResources(pass.srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->DispatchCompute(DispatchComputeAttribs((threads + local_size - 1) / local_size, 1, 1));
}

// The air's part of a step (fluid_lean.glsl), up to its speeds on the grid's sums.
void FluidSim::StepAir(IDeviceContext* context) {
  Air& a = air_;
  const uint32_t n = config_.particles;
  const int to = a.now ^ 1;
  DispatchAir(context, a.predict[a.now], n);
  DispatchAir(context, a.scan, 256, 256);
  DispatchAir(context, a.sort[a.now], n);
  DispatchAir(context, a.near_pass, n);
  for (uint32_t it = 0; it < config_.iterations; ++it) {
    if (it) DispatchAir(context, a.pressure[it & 1], n);
    DispatchAir(context, it + 1 < config_.iterations ? a.push[it & 1] : a.arrive[to][it & 1], n);
  }
  DispatchAir(context, a.curl[to], n);
  DispatchAir(context, a.turn[to], n);
  DispatchAir(context, a.grid_splat[to], n);
  a.now = to;
}

void FluidSim::Step(IDeviceContext* context, float dt, const Forces& f, const Emitter* emitters, int emitter_count,
                    uint32_t emit) {
  if (!ready_ || dt <= 0.0f) return;
  TimerBegin(context);
  Constants k{};
  const double kPi = 3.14159265358979;
  for (int c = 0; c < 3; ++c) {
    k.domain_min[c] = config_.domain_min[c], k.domain_max[c] = config_.domain_max[c];
    k.splat_min[c] = config_.splat_min[c], k.splat_size[c] = config_.splat_size[c];
    k.splat_dims[c] = config_.splat_dims[c];
    k.force0[c] = f.gravity[c], k.force1[c] = f.centre[c];
  }
  if (!config_.three_d) k.domain_max[1] = k.domain_min[1];
  k.domain_min[3] = config_.three_d ? 3.0f : 2.0f;
  k.domain_max[3] = dt;
  k.kernel[0] = h_, k.kernel[1] = h_ * h_;
  k.kernel[2] = float(config_.three_d ? 315.0 / (64.0 * kPi * std::pow(double(h_), 9)) : 4.0 / (kPi * std::pow(double(h_), 8)));
  k.kernel[3] = float(config_.three_d ? 45.0 / (kPi * std::pow(double(h_), 6)) : 30.0 / (kPi * std::pow(double(h_), 5)));
  k.solve[0] = rest_density_, k.solve[1] = 1.0f / rest_density_, k.solve[2] = relaxation_, k.solve[3] = 1.0f;
  k.counts[0] = float(config_.particles), k.counts[1] = float(config_.tracers), k.counts[2] = float(table_);
  k.counts[3] = h_;
  k.flow[0] = f.vorticity, k.flow[1] = f.viscosity, k.flow[2] = f.tracer_life, k.flow[3] = f.drag;
  k.force0[3] = f.swirl, k.force1[3] = f.pull;
  k.force2[0] = f.reach, k.force2[1] = f.coriolis, k.force2[2] = f.splat_weight;
  k.force3[0] = f.sink, k.force3[1] = f.source, k.force3[2] = float(steps_ % 1000000), k.force3[3] = config_.max_speed;
  k.pattern0[0] = f.pattern_layer_a, k.pattern0[1] = f.pattern_layer_b, k.pattern0[2] = f.pattern_blend;
  k.pattern0[3] = f.pattern_turn;
  k.pattern1[0] = f.pattern_zoom, k.pattern1[1] = f.organisation, k.pattern1[2] = f.pattern_radius;
  k.pattern1[3] = f.pattern_radius > 0.0f ? 1.0f : 0.0f;
  k.pattern2[0] = f.cells_time;
  k.pattern2[1] = f.pattern_power;
  k.cloud0[0] = f.flow_speed, k.cloud0[1] = f.restart_a ? 1.0f : 0.0f, k.cloud0[2] = f.restart_b ? 1.0f : 0.0f;
  k.cloud2[0] = f.share_b, k.cloud2[1] = f.convection, k.cloud2[2] = f.convection_rate;
  k.cloud1[0] = f.cloud_origin[0], k.cloud1[1] = f.cloud_origin[1], k.cloud1[2] = f.cloud_scale;
  k.cloud1[3] = 1.0f / std::max(f.weather_scale, 1.0f);
  k.cloud3[0] = f.cloud_drift[0], k.cloud3[1] = f.cloud_drift[1];
  k.cloud3[2] = f.cloud_coverage, k.cloud3[3] = f.shape_y;  // D234
  k.pattern2[2] = f.eye, k.pattern2[3] = f.eye_open;
  k.cloud2[3] = f.cloud_reset ? 1.0f : 0.0f;
  k.cloud_dims[0] = config_.cloud_dims[0], k.cloud_dims[1] = config_.cloud_dims[1];
  k.cloud_dims[2] = config_.grid_dims[0], k.cloud_dims[3] = config_.grid_dims[1];
  const int ec = std::clamp(emitter_count, 0, kMaxEmitters);
  emit = ec > 0 || f.pattern_radius > 0.0f ? std::min(emit, config_.tracers) : 0;
  k.force2[3] = float(emit);
  k.splat_min[3] = float(emit_base_);
  k.splat_dims[3] = uint32_t(ec);
  for (int e = 0; e < ec; ++e) {
    for (int c = 0; c < 3; ++c) k.emit[e][c] = emitters[e].position[c];
    k.emit[e][3] = emitters[e].radius;
  }
  {
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }
  const uint32_t n = config_.particles, t = config_.tracers;
  const uint32_t voxels = config_.splat_dims[0] * config_.splat_dims[1] * config_.splat_dims[2];
  if (lean_) {
    StepAir(context);
  } else {
    Dispatch(context, predict_, n);
    Dispatch(context, clear_, table_);
    Dispatch(context, hash_, n);
    // The buckets' starts (an exclusive prefix sum of the counts) in three passes over every compute unit: blocks of
    // 256 buckets scanned each by its own workgroup, the blocks' sums scanned by one, each block's offset added. Sums
    // of whole numbers, so the starts are the same as one workgroup's to the bit (0.11 of the step's 0.28 ms before).
    Dispatch(context, scan_blocks_, table_, 256);
    Dispatch(context, scan_sums_, 256, 256);
    Dispatch(context, scan_add_, table_, 256);
    Dispatch(context, scatter_, n);
    Dispatch(context, neighbours_, n);
    for (uint32_t it = 0; it < config_.iterations; ++it) {
      Dispatch(context, lambda_pass_, n);
      Dispatch(context, delta_pass_, n);
      Dispatch(context, apply_, n);
    }
    Dispatch(context, advect_, n);
    Dispatch(context, curl_, n);
    if (f.vorticity > 0.0f) Dispatch(context, gradient_, n);
    Dispatch(context, vapply_, n);
    if (HasClouds()) Dispatch(context, grid_splat_, n);
  }
  // (Of the leaner air each pass waits for what it reads alone, of the original's for all.)
  const auto dispatch = [&](Pass& pass, uint32_t threads) {
    lean_ ? DispatchAir(context, pass, threads) : Dispatch(context, pass, threads);
  };
  // D229: the cloud field carried by the air's velocity on the grid.
  if (HasClouds()) {
    dispatch(grid_resolve_, config_.grid_dims[0] * config_.grid_dims[1]);
    const int from = cloud_index_, to = cloud_index_ ^ 1;
    auto bind = [&](const char* var, ITexture* tex, TEXTURE_VIEW_TYPE view) {
      if (auto* v = cloud_pass_.srb->GetVariableByName(SHADER_TYPE_COMPUTE, var)) v->Set(tex->GetDefaultView(view));
    };
    bind("g_cloud_in", cloud_[from], TEXTURE_VIEW_SHADER_RESOURCE);
    bind("g_cloud_out", cloud_[to], TEXTURE_VIEW_UNORDERED_ACCESS);
    bind("g_conv_in", conv_[from], TEXTURE_VIEW_SHADER_RESOURCE);
    bind("g_conv_out", conv_[to], TEXTURE_VIEW_UNORDERED_ACCESS);
    if (auto* v = cloud_pass_.srb->GetVariableByName(SHADER_TYPE_COMPUTE, "g_weather"))
      v->Set(weather_ ? weather_ : no_weather_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    if (auto* v = cloud_pass_.srb->GetVariableByName(SHADER_TYPE_COMPUTE, "g_shape"))
      v->Set(shape_ ? shape_ : no_shape_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    if (auto* v = cloud_pass_.srb->GetVariableByName(SHADER_TYPE_COMPUTE, "g_pattern"))
      v->Set(pattern_ ? pattern_ : no_pattern_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    dispatch(cloud_pass_, config_.cloud_dims[0] * config_.cloud_dims[1]);
    cloud_index_ = to;
    cloud_view_ = cloud_[to]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    conv_view_ = conv_[to]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  }
  if (!lean_) {
    if (auto* v = tracers_.srb->GetVariableByName(SHADER_TYPE_COMPUTE, "g_pattern"))
      v->Set(pattern_ ? pattern_ : no_pattern_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    Dispatch(context, tracers_, t);
    Dispatch(context, splat_, t);
    Dispatch(context, resolve_, voxels);
  }
  emit_base_ = (emit_base_ + emit) % t;
  ++steps_;
  TimerEnd(context);
}


void FluidSim::SetPattern(ITextureView* pattern) { pattern_ = pattern; }

ITextureView* FluidSim::Clouds() const { return cloud_view_; }

ITextureView* FluidSim::Convection() const { return conv_view_; }

void FluidSim::SetCloudSource(ITextureView* weather) { weather_ = weather; }
void FluidSim::SetCloudShape(ITextureView* shape) { shape_ = shape; }

ITextureView* FluidSim::Density() const {
  return density_ ? density_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
}


void FluidSim::TimerBegin(IDeviceContext* context) {
  if (queries_failed_ || query_active_) return;
  if (!queries_[0]) {
    if (device_->GetDeviceInfo().Features.DurationQueries != DEVICE_FEATURE_STATE_ENABLED) {
      queries_failed_ = true;
      return;
    }
    for (auto& query : queries_) {
      QueryDesc desc;
      desc.Name = "fluid time";
      desc.Type = QUERY_TYPE_DURATION;
      device_->CreateQuery(desc, &query);
      if (!query) {
        queries_failed_ = true;
        return;
      }
    }
  }
  if (query_pending_[query_index_]) {
    QueryDataDuration data;
    if (queries_[query_index_]->GetData(&data, sizeof(data), true) && data.Frequency) {
      const double ms = double(data.Duration) * 1000.0 / double(data.Frequency);
      timer_total_ms_ += ms;
      timer_max_ms_ = std::max(timer_max_ms_, ms);
      ++timer_steps_;
    }
    query_pending_[query_index_] = false;
  }
  context->BeginQuery(queries_[query_index_]);
  query_active_ = true;
}

void FluidSim::TimerEnd(IDeviceContext* context) {
  if (!query_active_) return;
  context->EndQuery(queries_[query_index_]);
  query_pending_[query_index_] = true;
  query_index_ = (query_index_ + 1) % kQueries;
  query_active_ = false;
  if (timer_steps_ >= 300) {
    say("fluid {} GPU time (D227): {:.3f} ms a step on average over {} steps (the longest "
                "{:.3f} ms); {} particles, {} tracers",
                name_, timer_total_ms_ / double(timer_steps_), timer_steps_, timer_max_ms_, config_.particles,
                config_.tracers);
    timer_total_ms_ = timer_max_ms_ = 0.0;
    timer_steps_ = 0;
  }
}

}  // namespace bf::render::weather
