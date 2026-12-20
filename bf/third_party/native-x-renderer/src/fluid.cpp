// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™): the author's parts of this file are under
// the MIT License or Apache-2.0 (LICENSE-WeatherSphere.md); one change by TekRantGaming and contributors stays under LICENSE;
// the port keeps threejs-particle-fluids' own MIT notice (Daniel Greenheck and Bryan Amrein).
//
// NativeXRenderer - a GPU particle fluid (fluid.h; D227). Ported from threejs-particle-fluids (MIT, Daniel Greenheck
// and Bryan Amrein): its air (position based fluids, XPBD density constraints, a hash grid with a counting sort and
// neighbour lists, vorticity confinement, XSPH viscosity) and its smoke tracers, as GLSL compute passes.

#include "fluid.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <rex/logging.h>

#include "glsl.h"
#include "weathersphere_glsl.h"  // the GLSL, embedded from WeatherSphere's shaders/ at build time

using namespace Diligent;

namespace native_x_renderer {
namespace {

constexpr uint32_t kMaxNeighbours = 64;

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

constexpr const char* kCommon = ::weathersphere::glsl::fluid::kCommon;

// 1. Forces and the prediction: x* = x + v dt (Macklin and Mueller 2013, Algorithm 1), with the storm's drivers.
constexpr const char* kPredictCS = ::weathersphere::glsl::fluid::kPredictCS;

constexpr const char* kClearCS = ::weathersphere::glsl::fluid::kClearCS;

// 2. The grid: each particle's cell, counted per hash bucket, the buckets' starts (one workgroup's scan), the order.
constexpr const char* kHashCS = ::weathersphere::glsl::fluid::kHashCS;

constexpr const char* kScanCS = ::weathersphere::glsl::fluid::kScanCS;

constexpr const char* kScatterCS = ::weathersphere::glsl::fluid::kScatterCS;

// opt-win (14 Dec 2026): the buckets' starts (an exclusive prefix sum of the counts) in three passes over every
// compute unit, in place of WeatherSphere's one workgroup in which each thread walks 128 buckets after one another,
// twice (its reads 512 bytes apart): 0.11 of the step's 0.28 ms on an RTX 4070 Ti, the largest pass. Blocks of 256
// buckets scanned each by its own workgroup, the blocks' sums scanned by one, each block's offset added. Sums of whole
// numbers: the same starts and cursors to the bit. NXR_FLUID_SCAN_OLD=1 (a measuring aid): WeatherSphere's pass.
constexpr const char* kScanHead = R"(
layout(std430, set = 0, binding = 23) buffer FluidBlockSums { uint g_block[]; };
shared uint s_scan[256];
uint group_scan(uint v, uint t) {  // the group's inclusive sum to thread t
  s_scan[t] = v;
  barrier();
  for (uint off = 1u; off < 256u; off <<= 1u) {
    uint add = t >= off ? s_scan[t - off] : 0u;
    barrier();
    s_scan[t] += add;
    barrier();
  }
  return s_scan[t];
}
layout(local_size_x = 256) in;
)";
constexpr const char* kScanBlocksBody = R"(
void main() {
  uint t = gl_LocalInvocationID.x, g = gl_WorkGroupID.x, n = uint(f_counts.z), idx = g * 256u + t;
  uint v = idx < n ? g_counts[idx] : 0u;
  uint inc = group_scan(v, t);
  if (idx < n) g_starts[idx] = inc - v;
  if (t == 255u) g_block[g] = inc;
}
)";
constexpr const char* kScanSumsBody = R"(
void main() {
  uint t = gl_LocalInvocationID.x, n = uint(f_counts.z), blocks = (n + 255u) / 256u;
  uint per = (blocks + 255u) / 256u, b = t * per, sum = 0u;
  for (uint k = 0u; k < per; ++k)
    if (b + k < blocks) sum += g_block[b + k];
  uint run = group_scan(sum, t) - sum;
  for (uint k = 0u; k < per; ++k)
    if (b + k < blocks) {
      uint s = g_block[b + k];
      g_block[b + k] = run;
      run += s;
    }
}
)";
constexpr const char* kScanAddBody = R"(
void main() {
  uint t = gl_LocalInvocationID.x, g = gl_WorkGroupID.x, n = uint(f_counts.z), idx = g * 256u + t;
  if (idx >= n) return;
  uint s = g_starts[idx] + g_block[g];
  g_starts[idx] = s;
  g_cursor[idx] = s;
}
)";
bool ScanOld() {
  static const bool old = [] {
    const char* v = std::getenv("NXR_FLUID_SCAN_OLD");
    return v && *v == '1';
  }();
  return old;
}

// The neighbours within h of each particle, gathered once a step (each bucket visited once: two cells may share one).
constexpr const char* kNeighboursCS = ::weathersphere::glsl::fluid::kNeighboursCS;

// 3. The density constraint, C = rho / rho0 - 1 (only against compression, as the library's gas), XPBD's lambda.
constexpr const char* kLambdaCS = ::weathersphere::glsl::fluid::kLambdaCS;

constexpr const char* kDeltaCS = ::weathersphere::glsl::fluid::kDeltaCS;

constexpr const char* kApplyCS = ::weathersphere::glsl::fluid::kApplyCS;

// 4. Velocities from the solved positions, then vorticity confinement and XSPH viscosity.
constexpr const char* kAdvectCS = ::weathersphere::glsl::fluid::kAdvectCS;

constexpr const char* kCurlCS = ::weathersphere::glsl::fluid::kCurlCS;

constexpr const char* kGradientCS = ::weathersphere::glsl::fluid::kGradientCS;

constexpr const char* kVApplyCS = ::weathersphere::glsl::fluid::kVApplyCS;

// 5. The tracers: new ones at the emitters (a ring of slots), the rest carried by the air's velocity where they are,
// v(x) = sum v_j W / sum W (Macklin et al. 2014, eq. 28), until their life is over.
constexpr const char* kPatternGLSL = ::weathersphere::glsl::fluid::kPatternGLSL;
constexpr const char* kTracersBody = ::weathersphere::glsl::fluid::kTracersBody;

// 6. The tracers splatted into the density volume (trilinear, fixed point atomics), then resolved into it.
constexpr const char* kSplatCS = ::weathersphere::glsl::fluid::kSplatCS;

constexpr const char* kResolveCS = ::weathersphere::glsl::fluid::kResolveCS;

// D229: the cloud field. 7. The air's velocity splatted onto the grid (a tent of 1.5 cells, fixed point atomics).
constexpr const char* kGridSplatCS = ::weathersphere::glsl::fluid::kGridSplatCS;

// 8. The grid's velocities from its sums (none where the air is too thin to say), the sums cleared.
constexpr const char* kGridResolveCS = ::weathersphere::glsl::fluid::kGridResolveCS;

// 9. The flow map and the convection carried a step (semi-Lagrangian, a midpoint trace back along the grid's velocity):
// the flow map's phases where the air came from, plus how far; the convection drawn toward the pattern.
constexpr const char* kCloudBody = ::weathersphere::glsl::fluid::kCloudBody;

// A developer's view of the density, over a corner of the picture.
constexpr const char* kDebugVS = ::weathersphere::glsl::fluid::kDebugVS;
constexpr const char* kDebugPS3D = ::weathersphere::glsl::fluid::kDebugPS3D;
constexpr const char* kDebugPS2D = ::weathersphere::glsl::fluid::kDebugPS2D;
constexpr const char* kDebugPSFlow = ::weathersphere::glsl::fluid::kDebugPSFlow;
constexpr const char* kDebugPSArray = ::weathersphere::glsl::fluid::kDebugPSArray;

RefCntAutoPtr<IShader> MakeShader(IRenderDevice* device, SHADER_TYPE type, const std::string& body, const char* name,
                                  bool common) {
  RefCntAutoPtr<IShader> shader;
  const GlslStage stage = type == SHADER_TYPE_VERTEX    ? GlslStage::kVertex
                          : type == SHADER_TYPE_COMPUTE ? GlslStage::kCompute
                                                        : GlslStage::kPixel;
  const std::string source = std::string("#version 450\n") + (common ? kCommon : "") + body;
  std::vector<uint32_t> spirv = CompileGlsl(stage, source, name);
  if (spirv.empty()) return shader;
  ShaderCreateInfo info;
  info.Desc.Name = name;
  info.Desc.ShaderType = type;
  info.Desc.UseCombinedTextureSamplers = true;
  info.ByteCode = spirv.data();
  info.ByteCodeSize = spirv.size() * sizeof(uint32_t);
  device->CreateShader(info, &shader);
  return shader;
}

// MakePass's flags: what a pass has besides the buffers.
constexpr uint32_t kPassDensity = 1;  // the density volume (written)
constexpr uint32_t kPassPattern = 2;  // the storm's pattern (read)
constexpr uint32_t kPassClouds = 4;   // D229: the cloud field (read one, write the other) and the weather map

uint32_t NextPow2(uint32_t n) {
  uint32_t p = 1;
  while (p < n) p <<= 1;
  return p;
}

}  // namespace

FluidSim::~FluidSim() = default;

// opt-win (14 Dec 2026): the neighbour lists stored by column (entry k of every particle's list side by side,
// g_nbr[k * particles + i]) in place of WeatherSphere's rows (g_nbr[i * 64 + k]): the 64 threads of a group read one
// run of memory for each k instead of 64 lines 256 bytes apart, in the neighbour search that writes them and the four
// passes that read them (lambda and delta three times a step, curl, the vorticity gradient). Each particle's list holds
// the same neighbours in the same order, so every sum is as before. Done here on the shaders' text, so the submodule
// stays as ZALIAS has it; each site must be found (else the rows stay, for every pass). NXR_FLUID_NBR_ROWS=1 (a
// measuring aid): the rows, as before.
namespace {
const std::pair<const char*, const char*> kNbrColumns[] = {
    {"g_nbr[i * MAXN + k]", "g_nbr[k * particle_count() + i]"},
    {"g_nbr[i * MAXN + cnt++]", "g_nbr[(cnt++) * particle_count() + i]"},
};
bool NbrColumnsOn() {
  static const bool on = [] {
    const char* v = std::getenv("NXR_FLUID_NBR_ROWS");
    const bool rows = v && *v == '1';
    // Every site, as WeatherSphere's shaders have them: the writer once, four readers once each.
    int found = 0;
    for (const char* body : {kNeighboursCS, kLambdaCS, kDeltaCS, kCurlCS, kGradientCS}) {
      const std::string s = body;
      for (const auto& [from, to] : kNbrColumns)
        for (size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + 1)) ++found;
    }
    const bool columns = !rows && found == 5;
    REXLOG_INFO("[native_x_renderer] fluid: neighbour lists {} (opt-win; {} of 5 sites found{})",
                columns ? "by column" : "by row, as WeatherSphere's", found, rows ? ", NXR_FLUID_NBR_ROWS=1" : "");
    return columns;
  }();
  return on;
}
std::string NbrLayout(const std::string& body) {
  if (!NbrColumnsOn()) return body;
  std::string s = body;
  for (const auto& [from, to] : kNbrColumns)
    for (size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + std::strlen(to)))
      s.replace(at, std::strlen(from), to);
  return s;
}
}  // namespace

bool FluidSim::MakePass(const std::string& body, const char* name, uint32_t, Pass& out, uint32_t flags) {
  RefCntAutoPtr<IShader> cs = MakeShader(device_, SHADER_TYPE_COMPUTE, NbrLayout(body), name, true);
  if (!cs) return false;
  out.name = name;
  ComputePipelineStateCreateInfo info;
  info.PSODesc.Name = name;
  info.PSODesc.PipelineType = PIPELINE_TYPE_COMPUTE;
  info.pCS = cs;
  // Only the resolve pass writes the density volume and only the tracers' pass reads the pattern (dynamic variables;
  // the rest are bound once, static). The 18
  // storage buffers as plain ones: as Vulkan's dynamic storage buffers (Diligent's default) they passed the AMD
  // driver's limit of 8 a pipeline (run fluid1).
  const bool image = flags & kPassDensity;
  static constexpr const char* kBuffers[] = {"FluidPos",   "FluidPred",  "FluidVel",    "FluidLambda",   "FluidDelta",
                                             "FluidOmega", "FluidEta",   "FluidDv",     "FluidKey",      "FluidCounts",
                                             "FluidStarts", "FluidCursor", "FluidSorted", "FluidNbr", "FluidNbrCount",
                                             "FluidTPos",  "FluidTVel",  "FluidAccum", "FluidGridSum", "FluidGridVel"};
  std::vector<ShaderResourceVariableDesc> variables;
  for (const char* b : kBuffers)
    variables.push_back({SHADER_TYPE_COMPUTE, b, SHADER_RESOURCE_VARIABLE_TYPE_STATIC, SHADER_VARIABLE_FLAG_NO_DYNAMIC_BUFFERS});
  const bool block_sums = body.find("FluidBlockSums") != std::string::npos;  // (opt-win's scan passes only)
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
  cb.Name = "NativeXRenderer fluid constants";
  cb.Size = sizeof(Constants);
  cb.Usage = USAGE_DYNAMIC;
  cb.BindFlags = BIND_UNIFORM_BUFFER;
  cb.CPUAccessFlags = CPU_ACCESS_WRITE;
  device->CreateBuffer(cb, nullptr, &constants_);
  auto buffer = [&](const char* label, uint64_t count, uint32_t stride, const void* init, RefCntAutoPtr<IBuffer>& out) {
    BufferDesc d;
    const std::string full = "NativeXRenderer fluid " + name_ + " " + label;
    d.Name = full.c_str();
    d.Size = count * stride;
    d.Usage = USAGE_DEFAULT;
    d.BindFlags = BIND_UNORDERED_ACCESS | BIND_SHADER_RESOURCE;
    d.Mode = BUFFER_MODE_STRUCTURED;
    d.ElementByteStride = stride;
    BufferData data(init, init ? d.Size : 0);
    device->CreateBuffer(d, init ? &data : nullptr, &out);
  };
  const std::vector<float> zeros4(size_t(std::max(n, t)) * 4, 0.0f);
  std::vector<float> dead(size_t(t) * 4, 0.0f);
  for (uint32_t i = 0; i < t; ++i) dead[size_t(i) * 4 + 3] = -1.0f;
  const uint32_t voxels = config_.splat_dims[0] * config_.splat_dims[1] * config_.splat_dims[2];
  const std::vector<uint32_t> zero_u(std::max<size_t>({size_t(table_), size_t(voxels), size_t(n) * kMaxNeighbours}), 0u);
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
  buffer("block sums", (table_ + 255) / 256, 4, zero_u.data(), block_sums_);  // opt-win's scan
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
      const std::string cname = "NativeXRenderer fluid " + name_ + " " + what + " " + std::to_string(k);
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
    wd.Name = "NativeXRenderer fluid no weather";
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
    sd.Name = "NativeXRenderer fluid no shape";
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
      REXLOG_ERROR("[native_x_renderer] fluid {}: its cloud field could not be made", name_);
      return false;
    }
  }
  TextureDesc td;
  const std::string tname = "NativeXRenderer fluid " + name_ + " density";
  td.Name = tname.c_str();
  td.Type = RESOURCE_DIM_TEX_3D;
  td.Width = config_.splat_dims[0], td.Height = config_.splat_dims[1], td.Depth = config_.splat_dims[2];
  td.Format = TEX_FORMAT_R32_FLOAT;
  td.BindFlags = BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS;
  device->CreateTexture(td, nullptr, &density_);
  {  // D229: a layer of nothing for the pattern's place while there is none
    TextureDesc nd;
    nd.Name = "NativeXRenderer fluid no pattern";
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
  if (!constants_ || !no_pattern_ || !pos_ || !pred_ || !vel_ || !lambda_ || !delta_ || !omega_ || !eta_ || !dv_ || !key_ || !counts_ ||
      !starts_ || !cursor_ || !sorted_ || !nbr_ || !nbr_count_ || !tpos_ || !tvel_ || !accum_ || !density_ ||
      !grid_sum_ || !grid_vel_ || !block_sums_) {
    REXLOG_ERROR("[native_x_renderer] fluid {}: its buffers could not be made", name_);
    return false;
  }
  const bool ok = MakePass(kPredictCS, "NativeXRenderer fluid predict", 64, predict_) &&
                  MakePass(kClearCS, "NativeXRenderer fluid clear", 64, clear_) &&
                  MakePass(kHashCS, "NativeXRenderer fluid hash", 64, hash_) &&
                  MakePass(kScanCS, "NativeXRenderer fluid scan", 256, scan_) &&
                  MakePass(std::string(kScanHead) + kScanBlocksBody, "NativeXRenderer fluid scan blocks", 256,
                           scan_blocks_) &&
                  MakePass(std::string(kScanHead) + kScanSumsBody, "NativeXRenderer fluid scan sums", 256, scan_sums_) &&
                  MakePass(std::string(kScanHead) + kScanAddBody, "NativeXRenderer fluid scan add", 256, scan_add_) &&
                  MakePass(kScatterCS, "NativeXRenderer fluid scatter", 64, scatter_) &&
                  MakePass(kNeighboursCS, "NativeXRenderer fluid neighbours", 64, neighbours_) &&
                  MakePass(kLambdaCS, "NativeXRenderer fluid lambda", 64, lambda_pass_) &&
                  MakePass(kDeltaCS, "NativeXRenderer fluid delta", 64, delta_pass_) &&
                  MakePass(kApplyCS, "NativeXRenderer fluid apply", 64, apply_) &&
                  MakePass(kAdvectCS, "NativeXRenderer fluid advect", 64, advect_) &&
                  MakePass(kCurlCS, "NativeXRenderer fluid curl", 64, curl_) &&
                  MakePass(kGradientCS, "NativeXRenderer fluid vorticity gradient", 64, gradient_) &&
                  MakePass(kVApplyCS, "NativeXRenderer fluid velocity apply", 64, vapply_) &&
                  MakePass(std::string(kPatternGLSL) + kTracersBody, "NativeXRenderer fluid tracers", 64, tracers_,
                           kPassPattern) &&
                  MakePass(kSplatCS, "NativeXRenderer fluid splat", 64, splat_) &&
                  MakePass(kResolveCS, "NativeXRenderer fluid resolve", 64, resolve_, kPassDensity) &&
                  (!clouds || (MakePass(kGridSplatCS, "NativeXRenderer fluid grid splat", 64, grid_splat_) &&
                               MakePass(kGridResolveCS, "NativeXRenderer fluid grid resolve", 64, grid_resolve_) &&
                               MakePass(std::string(kPatternGLSL) + kCloudBody, "NativeXRenderer fluid clouds", 64,
                                        cloud_pass_, kPassPattern | kPassClouds)));
  if (!ok) {
    REXLOG_ERROR("[native_x_renderer] fluid {}: its passes could not be made", name_);
    return false;
  }
  if (clouds) {
    cloud_index_ = 0;
    cloud_view_ = cloud_[0]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    conv_view_ = conv_[0]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    REXLOG_INFO("[native_x_renderer] fluid {}: a flow map of {}x{} carried on a velocity grid of {}x{} (D229)", name_,
                config_.cloud_dims[0], config_.cloud_dims[1], config_.grid_dims[0], config_.grid_dims[1]);
  }
  ready_ = true;
  REXLOG_INFO("[native_x_renderer] fluid {} (D227): {} particles ({}D), {} tracers, spacing {:.1f} m, h {:.1f} m, rest "
              "density {:.4g}, relaxation {:.3g}, hash table {}, density volume {}x{}x{}",
              name_, n, config.three_d ? 3 : 2, t, config.spacing, h_, rest_density_, relaxation_, table_,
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
  context->UpdateBuffer(pos_, 0, p.size() * 4, p.data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->UpdateBuffer(pred_, 0, p.size() * 4, p.data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->UpdateBuffer(vel_, 0, zeros.size() * 4, zeros.data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
}

void FluidSim::Dispatch(IDeviceContext* context, Pass& pass, uint32_t threads, uint32_t local_size) {
  context->SetPipelineState(pass.pso);
  context->CommitShaderResources(pass.srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  const uint32_t groups = (threads + local_size - 1) / local_size;
  // opt-win: NXR_FLUID_PASSES=1, this pass's own duration query (within the step's).
  static const bool pass_times = [] {
    const char* v = std::getenv("NXR_FLUID_PASSES");
    return v && *v == '1';
  }();
  IQuery* pass_query = nullptr;
  if (pass_times && query_active_ && pass_query_count_[query_index_] < kMaxPassTimes) {
    const int n = pass_query_count_[query_index_];
    auto& q = pass_queries_[query_index_][n];
    if (!q) {
      QueryDesc desc;
      desc.Name = "NativeXRenderer fluid pass time";
      desc.Type = QUERY_TYPE_DURATION;
      device_->CreateQuery(desc, &q);
    }
    if (q) {
      pass_query = q;
      pass_query_names_[query_index_][n] = pass.name;
      ++pass_query_count_[query_index_];
      context->BeginQuery(pass_query);
    }
  }
  context->DispatchCompute(DispatchComputeAttribs(std::min(groups, 65535u), 1, 1));  // (to 4 million threads)
  if (pass_query) context->EndQuery(pass_query);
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
  Dispatch(context, predict_, n);
  Dispatch(context, clear_, table_);
  Dispatch(context, hash_, n);
  if (ScanOld()) {
    Dispatch(context, scan_, 256, 256);
  } else {
    Dispatch(context, scan_blocks_, table_, 256);
    Dispatch(context, scan_sums_, 256, 256);
    Dispatch(context, scan_add_, table_, 256);
  }
  if (steps_ == 120) CheckScan(context);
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
  // D229: the cloud field carried by the air's velocity on the grid.
  if (HasClouds()) {
    Dispatch(context, grid_splat_, n);
    Dispatch(context, grid_resolve_, config_.grid_dims[0] * config_.grid_dims[1]);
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
    Dispatch(context, cloud_pass_, config_.cloud_dims[0] * config_.cloud_dims[1]);
    cloud_index_ = to;
    cloud_view_ = cloud_[to]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    conv_view_ = conv_[to]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  }
  if (auto* v = tracers_.srb->GetVariableByName(SHADER_TYPE_COMPUTE, "g_pattern"))
    v->Set(pattern_ ? pattern_ : no_pattern_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  Dispatch(context, tracers_, t);
  Dispatch(context, splat_, t);
  Dispatch(context, resolve_, voxels);
  emit_base_ = (emit_base_ + emit) % t;
  ++steps_;
  TimerEnd(context);
}

void FluidSim::LogState(IDeviceContext* context) {
  if (!ready_) return;
  const uint32_t n = config_.particles, t = config_.tracers;
  const uint64_t bytes = uint64_t(n) * 16 * 2 + uint64_t(t) * 16;
  if (!readback_) {
    BufferDesc d;
    d.Name = "NativeXRenderer fluid readback";
    d.Size = bytes;
    d.Usage = USAGE_STAGING;
    d.CPUAccessFlags = CPU_ACCESS_READ;
    device_->CreateBuffer(d, nullptr, &readback_);
    if (!readback_) return;
  }
  context->CopyBuffer(pos_, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, readback_, 0, uint64_t(n) * 16,
                      RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->CopyBuffer(vel_, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, readback_, uint64_t(n) * 16, uint64_t(n) * 16,
                      RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->CopyBuffer(tpos_, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, readback_, uint64_t(n) * 32, uint64_t(t) * 16,
                      RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->WaitForIdle();
  void* data = nullptr;
  context->MapBuffer(readback_, MAP_READ, MAP_FLAG_NONE, data);
  if (!data) return;
  const float* f = static_cast<const float*>(data);
  double speed = 0.0, fastest = 0.0, r_sum = 0.0;
  uint32_t nan = 0, alive = 0, tnan = 0;
  for (uint32_t i = 0; i < n; ++i) {
    const float* p = f + size_t(i) * 4;
    const float* v = f + size_t(n) * 4 + size_t(i) * 4;
    if (!std::isfinite(p[0]) || !std::isfinite(v[0])) {
      ++nan;
      continue;
    }
    const double s = std::sqrt(double(v[0]) * v[0] + double(v[1]) * v[1] + double(v[2]) * v[2]);
    speed += s, fastest = std::max(fastest, s), r_sum += std::sqrt(double(p[0]) * p[0] + double(p[2]) * p[2]);
  }
  double t_age = 0.0;
  for (uint32_t s = 0; s < t; ++s) {
    const float* p = f + size_t(n) * 8 + size_t(s) * 4;
    if (!std::isfinite(p[0])) ++tnan;
    else if (p[3] >= 0.0f) ++alive, t_age += p[3];
  }
  context->UnmapBuffer(readback_, MAP_READ);
  REXLOG_INFO("[native_x_renderer] fluid {} state (D227), step {}: particles' speed {:.2f} m/s on average, {:.2f} the "
              "fastest, {:.0f} m from the centre on average, {} not finite; tracers {} alive ({:.1f} s old on average), {} not finite; particle 0 "
              "at {:.1f} {:.1f} {:.1f} moving {:.3f} {:.3f} {:.3f}",
              name_, steps_, n > nan ? speed / (n - nan) : 0.0, fastest, n > nan ? r_sum / (n - nan) : 0.0, nan, alive,
              alive ? t_age / alive : 0.0, tnan, f[0], f[1], f[2], f[size_t(n) * 4], f[size_t(n) * 4 + 1], f[size_t(n) * 4 + 2]);
}

void FluidSim::SetPattern(ITextureView* pattern) { pattern_ = pattern; }

ITextureView* FluidSim::Clouds() const { return cloud_view_; }

ITextureView* FluidSim::Convection() const { return conv_view_; }

void FluidSim::SetCloudSource(ITextureView* weather) { weather_ = weather; }
void FluidSim::SetCloudShape(ITextureView* shape) { shape_ = shape; }

ITextureView* FluidSim::Density() const {
  return density_ ? density_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
}

void DebugTextureView::Draw(IRenderDevice* device, IDeviceContext* context, ITextureView* view, int kind, float layer,
                            ITexture* target, uint32_t width, uint32_t height, uint32_t size, uint32_t left) {
  if (!device || !view || !target) return;
  const int k = std::clamp(kind, 0, 3);
  const TextureDesc& desc = target->GetDesc();
  if (!constants_) {
    BufferDesc cb;
    cb.Name = "NativeXRenderer debug texture view constants";
    cb.Size = 16;
    cb.Usage = USAGE_DYNAMIC;
    cb.BindFlags = BIND_UNIFORM_BUFFER;
    cb.CPUAccessFlags = CPU_ACCESS_WRITE;
    device->CreateBuffer(cb, nullptr, &constants_);
    if (!constants_) return;
  }
  if (!pso_[k] || format_[k] != desc.Format) {
    pso_[k].Release(), srb_[k].Release();
    RefCntAutoPtr<IShader> vs = MakeShader(device, SHADER_TYPE_VERTEX, kDebugVS, "NativeXRenderer debug view VS", false);
    RefCntAutoPtr<IShader> ps =
        MakeShader(device, SHADER_TYPE_PIXEL, k == 3 ? kDebugPSFlow : k == 2 ? kDebugPS2D : k == 1 ? kDebugPSArray : kDebugPS3D,
                   "NativeXRenderer debug view PS", false);
    if (!vs || !ps) return;
    GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = "NativeXRenderer debug texture view";
    info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    info.GraphicsPipeline.NumRenderTargets = 1;
    info.GraphicsPipeline.RTVFormats[0] = desc.Format;
    info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
    info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
    info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    auto& rt = info.GraphicsPipeline.BlendDesc.RenderTargets[0];
    rt.BlendEnable = True;
    rt.SrcBlend = BLEND_FACTOR_SRC_ALPHA, rt.DestBlend = BLEND_FACTOR_INV_SRC_ALPHA, rt.BlendOp = BLEND_OPERATION_ADD;
    info.pVS = vs;
    info.pPS = ps;
    SamplerDesc lin;
    lin.MinFilter = lin.MagFilter = lin.MipFilter = FILTER_TYPE_LINEAR;
    lin.AddressU = lin.AddressV = lin.AddressW = TEXTURE_ADDRESS_CLAMP;
    ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "g_view", lin}};
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 1;
    device->CreateGraphicsPipelineState(info, &pso_[k]);
    if (!pso_[k]) return;
    pso_[k]->CreateShaderResourceBinding(&srb_[k], true);
    format_[k] = desc.Format;
  }
  if (!srb_[k]) return;
  {
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    const float params[4] = {layer, 0.0f, 0.0f, 0.0f};
    std::memcpy(data, params, sizeof(params));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }
  if (auto* v = srb_[k]->GetVariableByName(SHADER_TYPE_PIXEL, "g_view")) v->Set(view);
  if (auto* v = srb_[k]->GetVariableByName(SHADER_TYPE_PIXEL, "DebugConstants")) v->Set(constants_);
  ITextureView* rtv = target->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  context->SetRenderTargets(1, &rtv, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  const float side = float(std::min({size, width, height}));
  Viewport vp;
  vp.TopLeftX = float(left), vp.TopLeftY = 16.0f, vp.Width = side, vp.Height = side, vp.MaxDepth = 1.0f;
  context->SetViewports(1, &vp, 0, 0);
  context->SetPipelineState(pso_[k]);
  context->CommitShaderResources(srb_[k], RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs attribs;
  attribs.NumVertices = 3;
  context->Draw(attribs);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

void FluidSim::DrawDebug(IDeviceContext* context, ITexture* target, uint32_t width, uint32_t height, uint32_t size) {
  if (!ready_) return;
  if (HasClouds()) {
    debug_view_.Draw(device_, context, Convection(), 2, 0.0f, target, width, height, size, 16);
    debug_flow_.Draw(device_, context, Clouds(), 3, config_.domain_max[0] - config_.domain_min[0], target, width, height,
                     size, 32 + size);
  }
  else debug_view_.Draw(device_, context, Density(), 0, 0.0f, target, width, height, size, 16);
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
      desc.Name = "NativeXRenderer fluid time";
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
    ReadPassTimes(query_index_);
  }
  pass_query_count_[query_index_] = 0;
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
    REXLOG_INFO("[native_x_renderer] fluid {} GPU time (D227): {:.3f} ms a step on average over {} steps (the longest "
                "{:.3f} ms); {} particles, {} tracers",
                name_, timer_total_ms_ / double(timer_steps_), timer_steps_, timer_max_ms_, config_.particles,
                config_.tracers);
    if (!pass_ms_.empty()) {
      std::string text;
      for (const auto& [pass, ms] : pass_ms_)
        text += fmt::format("{}{} {:.3f}", text.empty() ? "" : ", ", pass, ms / double(timer_steps_));
      REXLOG_INFO("[native_x_renderer] fluid {} GPU time by pass (opt-win, ms a step, a pass run several times a step "
                  "summed): {}",
                  name_, text);
      pass_ms_.clear();
    }
    timer_total_ms_ = timer_max_ms_ = 0.0;
    timer_steps_ = 0;
  }
}

// NXR_FLUID_SCAN_CHECK=1 (opt-win, a check of the scan): once, at step 120, the counts, starts and cursors read back
// (the GPU waited for) and the starts compared with the counts' exclusive sum made here.
void FluidSim::CheckScan(IDeviceContext* context) {
  static const bool on = [] {
    const char* v = std::getenv("NXR_FLUID_SCAN_CHECK");
    return v && *v == '1';
  }();
  if (!on) return;
  const uint64_t bytes = uint64_t(table_) * 4;
  RefCntAutoPtr<IBuffer> staging;
  BufferDesc d;
  d.Name = "NativeXRenderer fluid scan check";
  d.Size = bytes * 3;
  d.Usage = USAGE_STAGING;
  d.CPUAccessFlags = CPU_ACCESS_READ;
  device_->CreateBuffer(d, nullptr, &staging);
  if (!staging) return;
  context->CopyBuffer(counts_, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, staging, 0, bytes,
                      RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->CopyBuffer(starts_, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, staging, bytes, bytes,
                      RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->CopyBuffer(cursor_, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, staging, bytes * 2, bytes,
                      RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->WaitForIdle();
  void* data = nullptr;
  context->MapBuffer(staging, MAP_READ, MAP_FLAG_NONE, data);
  if (!data) return;
  const uint32_t* u = static_cast<const uint32_t*>(data);
  uint64_t run = 0, wrong = 0, total = 0;
  uint32_t first_wrong = UINT32_MAX;
  for (uint32_t k = 0; k < table_; ++k) {
    if (u[table_ + k] != run || u[table_ * 2 + k] != run) {
      ++wrong;
      first_wrong = std::min(first_wrong, k);
    }
    run += u[k], total += u[k];
  }
  context->UnmapBuffer(staging, MAP_READ);
  REXLOG_INFO("[native_x_renderer] fluid {} scan check (opt-win, {}): {} buckets, {} particles counted, {} starts or "
              "cursors wrong{}",
              name_, ScanOld() ? "WeatherSphere's pass" : "three passes", table_, total, wrong,
              wrong ? fmt::format(" (the first at {})", first_wrong) : std::string());
}

void FluidSim::ReadPassTimes(int slot) {
  for (int n = 0; n < pass_query_count_[slot]; ++n) {
    QueryDataDuration data;
    if (!pass_queries_[slot][n] || !pass_queries_[slot][n]->GetData(&data, sizeof(data), true) || !data.Frequency) continue;
    std::string name = pass_query_names_[slot][n] ? pass_query_names_[slot][n] : "?";
    if (name.rfind("NativeXRenderer fluid ", 0) == 0) name = name.substr(22);
    const double ms = double(data.Duration) * 1000.0 / double(data.Frequency);
    auto it = std::find_if(pass_ms_.begin(), pass_ms_.end(), [&](const auto& e) { return e.first == name; });
    if (it == pass_ms_.end()) pass_ms_.emplace_back(name, ms);
    else it->second += ms;
  }
}

}  // namespace native_x_renderer
