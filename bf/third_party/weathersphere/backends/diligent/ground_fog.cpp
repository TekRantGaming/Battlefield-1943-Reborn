// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
//
// NativeXRenderer - the ground fog pushed about (ground_fog.h; D231), a fluid since D267.

#include "ground_fog.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>

#include <rex/logging.h>

#include "glsl.h"
#include "weathersphere_glsl.h"  // the GLSL, embedded from WeatherSphere's shaders/ at build time
#include "weathersphere_notice.h"  // the NOTICE's ID and marks (generated from NOTICE at configure time)

using namespace Diligent;

namespace native_x_renderer {
namespace {

struct Constants {
  float now[4];    // the field's place now: its first texel's corner (x, z), its size (m), the step's dt
  float last[4];   // its place at the last step (x, z), the world's time (s, an hour round), -
  float wind[4];   // the wind (x, z; m/s), the gusts' strength (m/s), the rain (0 to 1)
  float counts[4]; // how many pushers, -, the vorticity confinement, how long the air's own motion lasts over the wind's (s)
  float noise[3][4];  // the curl noise's two octaves (their drift x, z and time in their cells, wrapped at 256; their strength, m2/s); the rain's dimples' time, how many rooms
  float tune[4];   // how long the fog takes to come back (s), how long a stir lasts (s)
  float flow[4];   // the billows' two layers: 1 where each starts again this step (x, y), their ages at the last step (z, w; s)
  float push[GroundFog::kMaxPushers * 3][4];  // each: (x, z, radius, strength), (its motion x, z; its height; kind), (a box's axis x, z; its half sizes); a shot: (x, z, its height, strength), (its end x, z, its end's height, kind)
  float rooms[GroundFog::kMaxRooms * 2][4];   // each: (its middle x, z; its axis x, z), (-, -, its half sizes along and across)
  float tscale[4], toffset[4], tuv[4];  // the terrain (grass.h's TerrainFrame)
  float terrain[4];                     // its heightmap's size, how its texels are read, 1 with one
};

// D267: what every pass of the field shares: the constants and a few helpers.
constexpr const char* kHead = ::weathersphere::glsl::ground_fog::kHead;

// A gradient noise (x, z and time; its lattice wrapped at 256 cells each way, so the time and the wind's drift, wrapped
// on the CPU at the same 256, never jump): an integer hash (pcg3d) for each corner's slope, quintic between.
constexpr const char* kNoise = ::weathersphere::glsl::ground_fog::kNoise;

// The prediction: each texel's motion and fog a step back along the air's motion, the wind and the curl noise (the
// midpoint's motion); the curl noise kept for the correction.
constexpr const char* kPredictCS = ::weathersphere::glsl::ground_fog::kPredictCS;

// The correction (MacCormack, Selle et al. 2008): the prediction carried forward again, half its error taken off,
// limited to the range of the four texels it was carried from. Then what drives the air: the vorticity confinement
// (from the last step's curl), what moves through the fog, blasts and shots; the motion dying down; the fog thinned
// where the air expands, the billows' two layers carried further (the offsets the fog pass reads its billows by), stirred,
// coming back to its rest. No motion inside what stands.
constexpr const char* kCorrectCS = ::weathersphere::glsl::ground_fog::kCorrectCS;

// The divergence to take off (the air's own, less a blast's expansion) and the curl (for the next step's
// confinement); the pressure warm-started from the last step's.
constexpr const char* kDivergenceCS = ::weathersphere::glsl::ground_fog::kDivergenceCS;

// The pressure (Jacobi): nothing at the field's edge (open air), none across what stands (its own there).
constexpr const char* kJacobiCS = ::weathersphere::glsl::ground_fog::kJacobiCS;

// The projection: the pressure's slope taken off the air's motion (what is left neither gathers nor spreads, but a
// blast's expansion), and none into what stands.
constexpr const char* kProjectCS = ::weathersphere::glsl::ground_fog::kProjectCS;

// What stands in the fog, carried to the field's new place: marked where this frame's view saw something stand,
// cleared where it saw the bare ground and nothing on it, else faded (a mark lasts about a minute unseen). The
// frame's marks are cleared for the next.
constexpr const char* kCarryCS = ::weathersphere::glsl::ground_fog::kCarryCS;

// What stands in the fog, marked from the view: every third pixel each way, what is seen there by its height over
// the terrain (its heightmap, read as grass.cpp reads it; the sea's height where the ground is under the sea).
constexpr const char* kMarkCS = ::weathersphere::glsl::ground_fog::kMarkCS;

struct ViewConstants {
  float inv[3][4];
  float eye[4];
  float to_ndc[4];
  float view[4];
  float field[4];
  float scale[4], offset[4], uv[4];
  float terrain[4];
};

std::string Source(const char* body, bool noise = false) { return std::string(kHead) + (noise ? kNoise : "") + body; }
const std::string& PredictSource() { static const std::string s = Source(kPredictCS, true); return s; }
const std::string& CorrectSource() { static const std::string s = Source(kCorrectCS, true); return s; }
const std::string& DivergenceSource() { static const std::string s = Source(kDivergenceCS); return s; }
const std::string& JacobiSource() { static const std::string s = Source(kJacobiCS); return s; }
const std::string& ProjectSource() { static const std::string s = Source(kProjectCS); return s; }
const std::string& CarrySource() { static const std::string s = Source(kCarryCS); return s; }

// A compute pass: its shader, its textures set each step (dynamic), its samplers, its constants.
bool MakePass(IRenderDevice* device, const std::string& source, const char* name, std::initializer_list<const char*> dynamic,
              std::initializer_list<ImmutableSamplerDesc> sampled, const char* block, IBuffer* buffer,
              RefCntAutoPtr<IPipelineState>& pso, RefCntAutoPtr<IShaderResourceBinding>& srb) {
  const std::vector<uint32_t> code = CompileGlsl(GlslStage::kCompute, source, name);
  if (code.empty()) return false;
  RefCntAutoPtr<IShader> cs;
  ShaderCreateInfo sci;
  sci.Desc.Name = name;
  sci.Desc.ShaderType = SHADER_TYPE_COMPUTE;
  sci.Desc.UseCombinedTextureSamplers = true;
  sci.ByteCode = code.data();
  sci.ByteCodeSize = code.size() * sizeof(uint32_t);
  device->CreateShader(sci, &cs);
  if (!cs) return false;
  ComputePipelineStateCreateInfo ci;
  ci.PSODesc.Name = name;
  ci.PSODesc.PipelineType = PIPELINE_TYPE_COMPUTE;
  ci.pCS = cs;
  std::vector<ShaderResourceVariableDesc> vars;
  for (const char* v : dynamic) vars.push_back({SHADER_TYPE_COMPUTE, v, SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC});
  const std::vector<ImmutableSamplerDesc> smp(sampled);
  ci.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
  ci.PSODesc.ResourceLayout.Variables = vars.data();
  ci.PSODesc.ResourceLayout.NumVariables = uint32_t(vars.size());
  ci.PSODesc.ResourceLayout.ImmutableSamplers = smp.data();
  ci.PSODesc.ResourceLayout.NumImmutableSamplers = uint32_t(smp.size());
  device->CreateComputePipelineState(ci, &pso);
  if (!pso) return false;
  if (auto* v = pso->GetStaticVariableByName(SHADER_TYPE_COMPUTE, block)) v->Set(buffer);
  pso->CreateShaderResourceBinding(&srb, true);
  return srb != nullptr;
}

RefCntAutoPtr<ITexture> MakeTexture(IRenderDevice* device, const std::string& name, TEXTURE_FORMAT format,
                                    const void* texels, uint32_t texel_bytes) {
  TextureDesc desc;
  desc.Name = name.c_str();
  desc.Type = RESOURCE_DIM_TEX_2D;
  desc.Width = desc.Height = GroundFog::kTexels;
  desc.Format = format;
  desc.BindFlags = BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS;
  TextureSubResData sub{texels, uint64_t(GroundFog::kTexels) * texel_bytes};
  TextureData data(&sub, 1);
  RefCntAutoPtr<ITexture> texture;
  device->CreateTexture(desc, &data, &texture);
  return texture;
}

float EnvFloat(const char* name, float fallback) {
  const char* v = std::getenv(name);
  return v && *v ? float(std::atof(v)) : fallback;
}

void Bind(IShaderResourceBinding* srb, const char* name, IDeviceObject* object) {
  if (auto* v = srb->GetVariableByName(SHADER_TYPE_COMPUTE, name)) v->Set(object);
}
ITextureView* Srv(ITexture* t) { return t->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE); }
ITextureView* Uav(ITexture* t) { return t->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS); }

}  // namespace

const char* GroundFog::ShaderSource() { return CorrectSource().c_str(); }

// NXR_SHADER_TEST (aa.cpp): the passes compiled offline.
int TestGroundFogShader() {
  return int(CompileGlsl(GlslStage::kCompute, PredictSource(), "ground fog predict CS").empty()) +
         int(CompileGlsl(GlslStage::kCompute, CorrectSource(), "ground fog correct CS").empty()) +
         int(CompileGlsl(GlslStage::kCompute, DivergenceSource(), "ground fog divergence CS").empty()) +
         int(CompileGlsl(GlslStage::kCompute, JacobiSource(), "ground fog Jacobi CS").empty()) +
         int(CompileGlsl(GlslStage::kCompute, ProjectSource(), "ground fog project CS").empty()) +
         int(CompileGlsl(GlslStage::kCompute, CarrySource(), "ground fog solid carry CS").empty()) +
         int(CompileGlsl(GlslStage::kCompute, kMarkCS, "ground fog solid mark CS").empty());
}

bool GroundFog::Initialize(IRenderDevice* device) {
  weathersphere_notice_keep(WEATHERSPHERE_NOTICE_MARK("diligent ground fog"));  // (see NOTICE)
  if (ready_) return true;
  device_ = device;
  // (A developer's knobs: the Jacobi iterations a step, the vorticity confinement.)
  iterations_ = std::clamp(int(EnvFloat("NXR_GROUND_FOG_ITER", 16.0f)), 0, 64);
  confinement_ = std::clamp(EnvFloat("NXR_GROUND_FOG_VORT", 0.6f), 0.0f, 8.0f);
  BufferDesc cb;
  cb.Name = "NativeXRenderer ground fog constants";
  cb.Size = sizeof(Constants);
  cb.Usage = USAGE_DYNAMIC;
  cb.BindFlags = BIND_UNIFORM_BUFFER;
  cb.CPUAccessFlags = CPU_ACCESS_WRITE;
  device->CreateBuffer(cb, nullptr, &constants_);
  const size_t n = size_t(kTexels) * kTexels;
  // At rest: no motion (the first step brings the wind in); the billows carried from nowhere; all of the fog, still.
  const std::vector<uint16_t> zero4(n * 4, 0);
  std::vector<uint16_t> rest(n * 4, 0);
  for (size_t i = 0; i < n; ++i) rest[i * 4] = 0x3C00;  // 1.0
  const std::vector<float> zero1(n, 0.0f);
  for (int k = 0; k < 2; ++k) {
    const std::string s = std::to_string(k);
    motion_[k] = MakeTexture(device, "NativeXRenderer ground fog motion " + s, TEX_FORMAT_RGBA16_FLOAT, zero4.data(), 8);
    field_[k] = MakeTexture(device, "NativeXRenderer ground fog billows " + s, TEX_FORMAT_RGBA16_FLOAT, zero4.data(), 8);
    amount_[k] = MakeTexture(device, "NativeXRenderer ground fog amount " + s, TEX_FORMAT_RGBA16_FLOAT, rest.data(), 8);
    aux_[k] = MakeTexture(device, "NativeXRenderer ground fog divergence " + s, TEX_FORMAT_RGBA16_FLOAT, zero4.data(), 8);
    pressure_[k] = MakeTexture(device, "NativeXRenderer ground fog pressure " + s, TEX_FORMAT_R32_FLOAT, zero1.data(), 4);
  }
  guess_motion_ = MakeTexture(device, "NativeXRenderer ground fog predicted motion", TEX_FORMAT_RGBA16_FLOAT, zero4.data(), 8);
  guess_fog_ = MakeTexture(device, "NativeXRenderer ground fog predicted billows", TEX_FORMAT_RGBA16_FLOAT, zero4.data(), 8);
  guess_amount_ = MakeTexture(device, "NativeXRenderer ground fog predicted amount", TEX_FORMAT_RGBA16_FLOAT, rest.data(), 8);
  picture_ = MakeTexture(device, "NativeXRenderer ground fog picture", TEX_FORMAT_R16_FLOAT, std::vector<uint16_t>(n, 0).data(), 2);
  show_picture_ = EnvFloat("NXR_GROUND_FOG_PICTURE", 0.0f) > 0.5f;
  {  // (a heightmap of nothing, bound while the terrain is not known)
    TextureDesc desc;
    desc.Name = "NativeXRenderer ground fog no terrain";
    desc.Type = RESOURCE_DIM_TEX_2D_ARRAY;
    desc.Width = desc.Height = 1;
    desc.ArraySize = 1;
    desc.Format = TEX_FORMAT_R16_FLOAT;
    desc.Usage = USAGE_IMMUTABLE;
    desc.BindFlags = BIND_SHADER_RESOURCE;
    const uint16_t none = 0;
    TextureSubResData sub{&none, 2};
    TextureData data(&sub, 1);
    device->CreateTexture(desc, &data, &no_height_);
  }
  if (!constants_ || !motion_[0] || !motion_[1] || !field_[0] || !field_[1] || !amount_[0] || !amount_[1] || !aux_[0] ||
      !aux_[1] || !pressure_[0] || !pressure_[1] || !guess_motion_ || !guess_fog_ || !guess_amount_ || !picture_ || !no_height_)
    return false;
  SamplerDesc linear;
  linear.MinFilter = linear.MagFilter = linear.MipFilter = FILTER_TYPE_LINEAR;
  linear.AddressU = linear.AddressV = linear.AddressW = TEXTURE_ADDRESS_CLAMP;
  SamplerDesc point = linear;
  point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
  auto L = [&](const char* name) { return ImmutableSamplerDesc{SHADER_TYPE_COMPUTE, name, linear}; };
  auto P = [&](const char* name) { return ImmutableSamplerDesc{SHADER_TYPE_COMPUTE, name, point}; };
  const char* block = "GroundFogConstants";
  if (!MakePass(device, PredictSource(), "NativeXRenderer ground fog predict",
                {"g_vel", "g_fog", "g_amount", "g_solid", "g_guess_motion", "g_guess_fog", "g_guess_amount"},
                {L("g_vel"), L("g_fog"), L("g_amount"), L("g_solid")}, block, constants_, predict_pso_, predict_srb_) ||
      !MakePass(device, CorrectSource(), "NativeXRenderer ground fog correct",
                {"g_vel", "g_fog", "g_amount", "g_guess_motion", "g_guess_fog", "g_guess_amount", "g_aux", "g_solid", "g_height",
                 "g_motion_out", "g_fog_out", "g_amount_out", "g_picture"},
                {L("g_vel"), L("g_fog"), L("g_amount"), L("g_guess_motion"), L("g_guess_fog"), L("g_guess_amount"), L("g_aux"),
                 P("g_solid"), P("g_height")},
                block, constants_, correct_pso_, correct_srb_) ||
      !MakePass(device, DivergenceSource(), "NativeXRenderer ground fog divergence",
                {"g_motion", "g_solid", "g_pressure_last", "g_aux_out", "g_pressure_out"},
                {P("g_motion"), P("g_solid"), L("g_pressure_last")}, block, constants_, divergence_pso_, divergence_srb_) ||
      !MakePass(device, JacobiSource(), "NativeXRenderer ground fog Jacobi", {"g_p", "g_aux", "g_solid", "g_p_out"},
                {P("g_p"), P("g_aux"), P("g_solid")}, block, constants_, jacobi_pso_, jacobi_srb_) ||
      !MakePass(device, ProjectSource(), "NativeXRenderer ground fog project", {"g_p", "g_solid", "g_motion"},
                {P("g_p"), P("g_solid")}, block, constants_, project_pso_, project_srb_))
    return false;
  // What stands in the fog: its map twice over (read one, write the other), and its two passes.
  {
    const std::vector<uint16_t> none(n, 0);
    for (int k = 0; k < 2; ++k)
      solid_[k] = MakeTexture(device, "NativeXRenderer ground fog solid " + std::to_string(k), TEX_FORMAT_R16_FLOAT, none.data(), 2);
    BufferDesc vb;
    vb.Name = "NativeXRenderer ground fog view constants";
    vb.Size = sizeof(ViewConstants);
    vb.Usage = USAGE_DYNAMIC;
    vb.BindFlags = BIND_UNIFORM_BUFFER;
    vb.CPUAccessFlags = CPU_ACCESS_WRITE;
    device->CreateBuffer(vb, nullptr, &mark_constants_);
    const std::vector<uint32_t> nothing(n, 0);
    seen_ = MakeTexture(device, "NativeXRenderer ground fog solid seen", TEX_FORMAT_R32_UINT, nothing.data(), 4);
    if (!solid_[0] || !solid_[1] || !mark_constants_ || !seen_) return false;
    if (!MakePass(device, CarrySource(), "NativeXRenderer ground fog solid carry", {"g_solid_in", "g_solid_out", "g_seen"},
                  {L("g_solid_in")}, block, constants_, carry_pso_, carry_srb_) ||
        !MakePass(device, kMarkCS, "NativeXRenderer ground fog solid mark", {"g_depth", "g_height", "g_seen"},
                  {P("g_depth"), P("g_height")}, "GroundFogView", mark_constants_, mark_pso_, mark_srb_))
      return false;
  }
  ready_ = true;
  REXLOG_INFO("[native_x_renderer] ground fog: the fluid made ({} x {} texels over {:.0f} m, {} Jacobi iterations a step, "
              "vorticity confinement {:.2f}; D267)", kTexels, kTexels, kSize, iterations_, confinement_);
  return true;
}

void GroundFog::Advance(IDeviceContext* context, const Step& step, const Pusher* pushers, int count) {
  if (!ready_ || !context) return;
  // The field's place: round the eye, moved by whole texels (what it holds stays where it is in the world).
  const float cell = kSize / float(kTexels);
  float origin[2];
  for (int c = 0; c < 2; ++c) origin[c] = std::floor((step.eye[c * 2] - kSize * 0.5f) / cell) * cell;
  if (!placed_) origin_[0] = origin[0], origin_[1] = origin[1], placed_ = true;
  const float dt = std::clamp(step.dt, 0.001f, 0.1f);
  Constants k{};
  k.now[0] = origin[0], k.now[1] = origin[1], k.now[2] = kSize, k.now[3] = dt;
  k.last[0] = origin_[0], k.last[1] = origin_[1];
  k.last[2] = float(std::fmod(step.seconds, 3600.0));
  k.wind[0] = step.wind[0], k.wind[1] = step.wind[1], k.wind[2] = step.gust, k.wind[3] = std::clamp(step.rain, 0.0f, 1.0f);
  k.counts[2] = confinement_;
  k.counts[3] = 5.0f;  // the air's own motion dies down over five
  k.tune[0] = 12.0f, k.tune[1] = 3.0f;  // the fog comes back over twelve; a stir is over in three
  // The curl noise: its two octaves (38 m and 13.7 m cells) drift with the wind (here, in their own cells, wrapped at
  // their 256) and change with the world's time (a cell each 9 s and 4 s, wrapped likewise): never a loop or a jump.
  {
    const double size[2] = {38.0, 13.7}, every[2] = {9.0, 4.0};
    const float strength[2] = {0.4f, 0.25f};  // the eddies' speed, of the gusts' strength
    for (int o = 0; o < 2; ++o) {
      for (int c = 0; c < 2; ++c) drift_[o][c] = std::fmod(drift_[o][c] - double(step.wind[c]) * dt / size[o] + 256.0, 256.0);
      float* q = k.noise[o];
      q[0] = float(drift_[o][0]), q[1] = float(drift_[o][1]);
      q[2] = float(std::fmod(std::max(step.seconds, 0.0) / every[o], 256.0));
      q[3] = float(size[o]) * strength[o] * std::max(step.gust, 0.0f);
    }
    k.noise[2][0] = float(std::fmod(std::max(step.seconds, 0.0) * 1.5, 256.0));  // the rain's dimples
  }
  // The billows' two layers (D267, third step): each kFlowPeriod seconds long, half a period apart; one starting again
  // this step is carried from where it is (its weight then nothing), with a new shift in the noise.
  for (int l = 0; l < 2; ++l) {
    k.flow[2 + l] = float(flow_age_[l]);
    flow_age_[l] += dt;
    if (flow_age_[l] >= kFlowPeriod) {
      flow_age_[l] = std::fmod(flow_age_[l], double(kFlowPeriod));
      k.flow[l] = 1.0f;
      flow_cycle_[l] += 2;
    }
    flow_.age[l] = float(flow_age_[l]);
    for (int c = 0; c < 2; ++c) {
      uint32_t h = flow_cycle_[l] * 0x9E3779B1u + uint32_t(c) * 0x85EBCA77u;
      h ^= h >> 15, h *= 0x2C1B3C6Du, h ^= h >> 12, h *= 0x297A2D39u, h ^= h >> 15;
      flow_.shift[l][c] = float(h >> 8) / float(1u << 24) * 211.0f;
    }
  }
  flow_.weight0 = 1.0f - std::abs(2.0f * flow_.age[0] / kFlowPeriod - 1.0f);
  flow_.wind[0] = step.wind[0], flow_.wind[1] = step.wind[1];
  // The rooms (D222's boxes): standing in the fog, no fog inside.
  {
    int r = 0;
    for (int i = 0; step.rooms && i < step.room_count && r < kMaxRooms; ++i) {
      const Room& room = step.rooms[i];
      float* a = k.rooms[2 * r];
      float* b = k.rooms[2 * r + 1];
      a[0] = room.centre[0], a[1] = room.centre[1], a[2] = room.axis[0], a[3] = room.axis[1];
      b[2] = room.half[0], b[3] = room.half[1];
      ++r;
    }
    k.noise[2][1] = float(r);
  }
  int n = 0;
  for (int i = 0; i < count && n < kMaxPushers; ++i) {
    const Pusher& p = pushers[i];
    // Not what is over the layer (a plane high up): fading out over 4 m above its top.
    float weight = 1.0f;
    if (step.layer_known) weight = 1.0f - std::clamp((p.position[1] - step.sea - step.top) / 4.0f, 0.0f, 1.0f);
    if (weight <= 0.0f) continue;
    float* a = k.push[3 * n];
    float* b = k.push[3 * n + 1];
    float* c = k.push[3 * n + 2];
    a[0] = p.position[0], a[1] = p.position[2], a[2] = p.radius, a[3] = p.strength * weight;
    b[0] = p.velocity[0], b[1] = p.velocity[2], b[2] = p.position[1], b[3] = float(p.kind);
    if (p.kind == 2) a[2] = p.position[1], b[2] = p.velocity[1];  // a shot: its heights
    if (p.kind == 0 && p.half[0] > 0.0f && p.half[1] > 0.0f)  // a box
      c[0] = p.axis[0], c[1] = p.axis[1], c[2] = p.half[0], c[3] = p.half[1];
    ++n;
  }
  k.counts[0] = float(n);
  // The terrain: as last told (a step without the view keeps it).
  if (step.terrain && step.terrain_size > 0.0f) {
    terrain_ = step.terrain;
    std::memcpy(terrain_k_[0], step.terrain_scale, 16), std::memcpy(terrain_k_[1], step.terrain_offset, 16);
    std::memcpy(terrain_k_[2], step.terrain_uv, 16);
    terrain_k_[3][0] = step.terrain_size, terrain_k_[3][1] = step.terrain_decode, terrain_k_[3][2] = 1.0f;
  }
  std::memcpy(k.tscale, terrain_k_[0], 16), std::memcpy(k.toffset, terrain_k_[1], 16);
  std::memcpy(k.tuv, terrain_k_[2], 16), std::memcpy(k.terrain, terrain_k_[3], 16);
  {
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }
  TimerBegin(context);
  const DispatchComputeAttribs whole((kTexels + 7) / 8, (kTexels + 7) / 8, 1);
  // What stands in the fog: marked from the view against the terrain, then carried to the field's place now.
  if (step.depth && step.terrain && step.terrain_size > 0.0f && step.width && step.height) {
    ViewConstants vc{};
    for (int r = 0; r < 3; ++r)
      for (int c = 0; c < 3; ++c) vc.inv[r][c] = step.inverse[r][c];
    vc.eye[0] = step.eye[0], vc.eye[1] = step.eye[1], vc.eye[2] = step.eye[2], vc.eye[3] = step.depth_near;
    std::memcpy(vc.to_ndc, step.to_ndc, sizeof(vc.to_ndc));
    constexpr float kStride = 3.0f;
    vc.view[0] = float(step.width), vc.view[1] = float(step.height), vc.view[2] = kStride;
    vc.field[0] = origin[0], vc.field[1] = origin[1], vc.field[2] = kSize;
    std::memcpy(vc.scale, step.terrain_scale, sizeof(vc.scale));
    std::memcpy(vc.offset, step.terrain_offset, sizeof(vc.offset));
    std::memcpy(vc.uv, step.terrain_uv, sizeof(vc.uv));
    vc.terrain[0] = step.terrain_size, vc.terrain[1] = step.terrain_decode, vc.terrain[2] = step.sea_floor;
    {
      void* data = nullptr;
      context->MapBuffer(mark_constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
      std::memcpy(data, &vc, sizeof(vc));
      context->UnmapBuffer(mark_constants_, MAP_WRITE);
    }
    Bind(mark_srb_, "g_depth", step.depth);
    Bind(mark_srb_, "g_height", step.terrain);
    Bind(mark_srb_, "g_seen", Uav(seen_));
    context->SetPipelineState(mark_pso_);
    context->CommitShaderResources(mark_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    const uint32_t gx = (uint32_t(float(step.width) / kStride) + 7) / 8, gy = (uint32_t(float(step.height) / kStride) + 7) / 8;
    context->DispatchCompute(DispatchComputeAttribs(std::max(gx, 1u), std::max(gy, 1u), 1));
    const int sfrom = solid_index_, sto = solid_index_ ^ 1;
    Bind(carry_srb_, "g_solid_in", Srv(solid_[sfrom]));
    Bind(carry_srb_, "g_solid_out", Uav(solid_[sto]));
    Bind(carry_srb_, "g_seen", Uav(seen_));
    context->SetPipelineState(carry_pso_);
    context->CommitShaderResources(carry_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->DispatchCompute(whole);
    solid_index_ = sto;
  }
  ITextureView* solid = Srv(solid_[solid_index_]);
  ITextureView* height = terrain_ ? terrain_.RawPtr() : Srv(no_height_);
  const int from = index_, to = index_ ^ 1;
  // 1. The prediction.
  Bind(predict_srb_, "g_vel", Srv(motion_[from]));
  Bind(predict_srb_, "g_fog", Srv(field_[from]));
  Bind(predict_srb_, "g_amount", Srv(amount_[from]));
  Bind(predict_srb_, "g_solid", solid);
  Bind(predict_srb_, "g_guess_motion", Uav(guess_motion_));
  Bind(predict_srb_, "g_guess_fog", Uav(guess_fog_));
  Bind(predict_srb_, "g_guess_amount", Uav(guess_amount_));
  context->SetPipelineState(predict_pso_);
  context->CommitShaderResources(predict_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->DispatchCompute(whole);
  // 2. The correction, and what drives the air.
  Bind(correct_srb_, "g_vel", Srv(motion_[from]));
  Bind(correct_srb_, "g_fog", Srv(field_[from]));
  Bind(correct_srb_, "g_amount", Srv(amount_[from]));
  Bind(correct_srb_, "g_guess_motion", Srv(guess_motion_));
  Bind(correct_srb_, "g_guess_fog", Srv(guess_fog_));
  Bind(correct_srb_, "g_guess_amount", Srv(guess_amount_));
  Bind(correct_srb_, "g_aux", Srv(aux_[aux_index_]));
  Bind(correct_srb_, "g_solid", solid);
  Bind(correct_srb_, "g_height", height);
  Bind(correct_srb_, "g_motion_out", Uav(motion_[to]));
  Bind(correct_srb_, "g_fog_out", Uav(field_[to]));
  Bind(correct_srb_, "g_amount_out", Uav(amount_[to]));
  Bind(correct_srb_, "g_picture", Uav(picture_));
  context->SetPipelineState(correct_pso_);
  context->CommitShaderResources(correct_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->DispatchCompute(whole);
  // 3. The divergence and the curl; the pressure warm-started.
  const int aux_to = aux_index_ ^ 1;
  int p = pressure_index_ ^ 1;
  Bind(divergence_srb_, "g_motion", Srv(motion_[to]));
  Bind(divergence_srb_, "g_solid", solid);
  Bind(divergence_srb_, "g_pressure_last", Srv(pressure_[pressure_index_]));
  Bind(divergence_srb_, "g_aux_out", Uav(aux_[aux_to]));
  Bind(divergence_srb_, "g_pressure_out", Uav(pressure_[p]));
  context->SetPipelineState(divergence_pso_);
  context->CommitShaderResources(divergence_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->DispatchCompute(whole);
  aux_index_ = aux_to;
  // 4. The pressure.
  context->SetPipelineState(jacobi_pso_);
  for (int i = 0; i < iterations_; ++i) {
    Bind(jacobi_srb_, "g_p", Srv(pressure_[p]));
    Bind(jacobi_srb_, "g_aux", Srv(aux_[aux_index_]));
    Bind(jacobi_srb_, "g_solid", solid);
    Bind(jacobi_srb_, "g_p_out", Uav(pressure_[p ^ 1]));
    context->CommitShaderResources(jacobi_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->DispatchCompute(whole);
    p ^= 1;
  }
  pressure_index_ = p;
  // 5. The projection.
  Bind(project_srb_, "g_p", Srv(pressure_[p]));
  Bind(project_srb_, "g_solid", solid);
  Bind(project_srb_, "g_motion", Uav(motion_[to]));
  context->SetPipelineState(project_pso_);
  context->CommitShaderResources(project_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->DispatchCompute(whole);
  TimerEnd(context);
  index_ = to;
  origin_[0] = origin[0], origin_[1] = origin[1];
  view_ = Srv(field_[to]);
  amount_view_ = Srv(amount_[to]);
}

ITextureView* GroundFog::Solid() const {
  if (show_picture_ && picture_) return picture_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  return solid_[solid_index_] ? solid_[solid_index_]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr;
}

void GroundFog::TimerBegin(IDeviceContext* context) {
  if (queries_failed_ || query_active_ || !device_) return;
  if (!queries_[0]) {
    if (device_->GetDeviceInfo().Features.DurationQueries != DEVICE_FEATURE_STATE_ENABLED) {
      queries_failed_ = true;
      return;
    }
    for (auto& query : queries_) {
      QueryDesc desc;
      desc.Name = "NativeXRenderer ground fog time";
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

void GroundFog::TimerEnd(IDeviceContext* context) {
  if (!query_active_) return;
  context->EndQuery(queries_[query_index_]);
  query_pending_[query_index_] = true;
  query_index_ = (query_index_ + 1) % kQueries;
  query_active_ = false;
  if (timer_steps_ >= 600) {
    REXLOG_INFO("[native_x_renderer] ground fog GPU time (D267): {:.3f} ms a step on average over {} steps (the longest "
                "{:.3f} ms; 60 steps a second)", timer_total_ms_ / double(timer_steps_), timer_steps_, timer_max_ms_);
    timer_total_ms_ = timer_max_ms_ = 0.0;
    timer_steps_ = 0;
  }
}

}  // namespace native_x_renderer
