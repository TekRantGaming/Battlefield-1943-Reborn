// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
//
// NativeXRenderer - the clouds' mass as particles (cloud_mass.h; D232).

#include "cloud_mass.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#include <rex/logging.h>

#include "glsl.h"
#include "weathersphere_glsl.h"  // the GLSL, embedded from WeatherSphere's shaders/ at build time
#include "weathersphere_notice.h"  // the NOTICE's ID and marks (generated from NOTICE at configure time)
#include "weathersphere/blocks/cloud_mass_constants.h"  // the constant block (WeatherSphere's spec/blocks)

using namespace Diligent;

namespace native_x_renderer {
namespace {

// The block: WeatherSphere's WsCloudMassConstants (weathersphere/blocks/cloud_mass_constants.h, generated from its
// spec, where each field's meaning is).
struct Constants : ::WsCloudMassConstants {};
static_assert(sizeof(Constants) == 112, "CloudMassConstants, std140");

constexpr const char* kCommon = ::weathersphere::glsl::cloud_mass::kCommon;

constexpr const char* kClearCS = ::weathersphere::glsl::cloud_mass::kClearCS;

// Each tracer where it is now, and counted into its cell. The same in every player's game (the user, 21 Nov 2026: "Can
// the cloud and fog data be [streamed] to the client, so the client's clouds and fog are in sync?": not the data, what
// it is made from): a tracer keeps no state. It belongs to a square of the world (1.5 km; 512 of them a square) and
// to a turn of its own life (4 to 8 minutes, begun at its own moment of the match's clock); where and whether it was
// born in this turn is a hash of its square, its number and its turn, and the sky's weather map there at that time;
// from there it has gone with the clouds' wind for its age, and round and into the storm by its age (the storm as it
// is now). So two games with the same clock, wind and storm work out the same tracers, whenever they joined.
constexpr const char* kMoveCS = ::weathersphere::glsl::cloud_mass::kMoveCS;

// The counts blurred (five cells each way, as the plume's grid is) into how much cloud is where, eased over time.
constexpr const char* kResolveCS = ::weathersphere::glsl::cloud_mass::kResolveCS;

}  // namespace

int TestCloudMassShaders() {
  return int(CompileGlsl(GlslStage::kCompute, std::string(kCommon) + kClearCS, "cloud mass clear CS").empty()) +
         int(CompileGlsl(GlslStage::kCompute, std::string(kCommon) + kMoveCS, "cloud mass move CS").empty()) +
         int(CompileGlsl(GlslStage::kCompute, std::string(kCommon) + kResolveCS, "cloud mass resolve CS").empty());
}

bool CloudMass::Initialize(IRenderDevice* device) {
  weathersphere_notice_keep(WEATHERSPHERE_NOTICE_MARK("diligent cloud mass"));  // (see NOTICE)
  if (ready_) return true;
  BufferDesc cb;
  cb.Name = "NativeXRenderer cloud mass constants";
  cb.Size = sizeof(Constants);
  cb.Usage = USAGE_DYNAMIC;
  cb.BindFlags = BIND_UNIFORM_BUFFER;
  cb.CPUAccessFlags = CPU_ACCESS_WRITE;
  device->CreateBuffer(cb, nullptr, &constants_);
  auto buffer = [&](const char* name, uint64_t count, uint32_t stride, const void* init, RefCntAutoPtr<IBuffer>& out) {
    BufferDesc d;
    d.Name = name;
    d.Size = count * stride;
    d.Usage = USAGE_DEFAULT;
    d.BindFlags = BIND_UNORDERED_ACCESS | BIND_SHADER_RESOURCE;
    d.Mode = BUFFER_MODE_STRUCTURED;
    d.ElementByteStride = stride;
    BufferData data(init, d.Size);
    device->CreateBuffer(d, &data, &out);
  };
  {
    std::vector<float> none(size_t(kTracers) * 4, 0.0f);
    for (uint32_t i = 0; i < kTracers; ++i) none[size_t(i) * 4 + 2] = -1.0f, none[size_t(i) * 4 + 3] = 300.0f;
    buffer("NativeXRenderer cloud mass tracers", kTracers, 16, none.data(), tracers_);
    const std::vector<uint32_t> zero(size_t(kCells) * kCells, 0u);
    buffer("NativeXRenderer cloud mass counts", uint64_t(kCells) * kCells, 4, zero.data(), count_);
  }
  {
    const std::vector<uint16_t> zero(size_t(kCells) * kCells, 0);
    for (int k = 0; k < 2; ++k) {
      TextureDesc desc;
      const std::string name = "NativeXRenderer cloud mass " + std::to_string(k);
      desc.Name = name.c_str();
      desc.Type = RESOURCE_DIM_TEX_2D;
      desc.Width = desc.Height = kCells;
      desc.Format = TEX_FORMAT_R16_FLOAT;
      desc.BindFlags = BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS;
      TextureSubResData sub{zero.data(), uint64_t(kCells) * 2};
      TextureData data(&sub, 1);
      device->CreateTexture(desc, &data, &mass_[k]);
    }
  }
  if (!constants_ || !tracers_ || !count_ || !mass_[0] || !mass_[1]) return false;
  SamplerDesc repeat, clamp;
  repeat.MinFilter = repeat.MagFilter = repeat.MipFilter = FILTER_TYPE_LINEAR;
  repeat.AddressU = repeat.AddressV = repeat.AddressW = TEXTURE_ADDRESS_WRAP;
  clamp.MinFilter = clamp.MagFilter = clamp.MipFilter = FILTER_TYPE_LINEAR;
  clamp.AddressU = clamp.AddressV = clamp.AddressW = TEXTURE_ADDRESS_CLAMP;
  auto pass = [&](const char* body, const char* name, std::initializer_list<const char*> dynamic,
                  std::initializer_list<ImmutableSamplerDesc> sampled, Pass& out) {
    const std::vector<uint32_t> code = CompileGlsl(GlslStage::kCompute, std::string(kCommon) + body, name);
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
    // (The storage buffers as plain ones, not Vulkan's dynamic ones: fluid.cpp's note on the AMD driver's limit.)
    std::vector<ShaderResourceVariableDesc> vars = {
        {SHADER_TYPE_COMPUTE, "CloudMassTracers", SHADER_RESOURCE_VARIABLE_TYPE_STATIC, SHADER_VARIABLE_FLAG_NO_DYNAMIC_BUFFERS},
        {SHADER_TYPE_COMPUTE, "CloudMassCount", SHADER_RESOURCE_VARIABLE_TYPE_STATIC, SHADER_VARIABLE_FLAG_NO_DYNAMIC_BUFFERS}};
    for (const char* v : dynamic) vars.push_back({SHADER_TYPE_COMPUTE, v, SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC});
    const std::vector<ImmutableSamplerDesc> smp(sampled);
    ci.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
    ci.PSODesc.ResourceLayout.Variables = vars.data();
    ci.PSODesc.ResourceLayout.NumVariables = uint32_t(vars.size());
    ci.PSODesc.ResourceLayout.ImmutableSamplers = smp.empty() ? nullptr : smp.data();
    ci.PSODesc.ResourceLayout.NumImmutableSamplers = uint32_t(smp.size());
    device->CreateComputePipelineState(ci, &out.pso);
    if (!out.pso) return false;
    if (auto* v = out.pso->GetStaticVariableByName(SHADER_TYPE_COMPUTE, "CloudMassConstants")) v->Set(constants_);
    if (auto* v = out.pso->GetStaticVariableByName(SHADER_TYPE_COMPUTE, "CloudMassTracers"))
      v->Set(tracers_->GetDefaultView(BUFFER_VIEW_UNORDERED_ACCESS));
    if (auto* v = out.pso->GetStaticVariableByName(SHADER_TYPE_COMPUTE, "CloudMassCount"))
      v->Set(count_->GetDefaultView(BUFFER_VIEW_UNORDERED_ACCESS));
    out.pso->CreateShaderResourceBinding(&out.srb, true);
    return out.srb != nullptr;
  };
  if (!pass(kClearCS, "NativeXRenderer cloud mass clear", {}, {}, clear_) ||
      !pass(kMoveCS, "NativeXRenderer cloud mass move", {"g_weather"}, {{SHADER_TYPE_COMPUTE, "g_weather", repeat}}, move_) ||
      !pass(kResolveCS, "NativeXRenderer cloud mass resolve", {"g_prev", "g_out"}, {{SHADER_TYPE_COMPUTE, "g_prev", clamp}},
            resolve_))
    return false;
  ready_ = true;
  REXLOG_INFO("[native_x_renderer] cloud mass: {} tracers over {:.0f} km, a grid of {} x {} cells (D232)", kTracers,
              kSize / 1000.0f, kCells, kCells);
  return true;
}

void CloudMass::Advance(IDeviceContext* context, const Step& step) {
  if (!ready_ || !context || !step.weather) return;
  const float cell = kSize / float(kCells);
  float origin[2];
  // (By whole squares of the tracers' own: a multiple of the grid's cells.)
  constexpr float kSquare = 1500.0f;
  constexpr uint32_t kSquares = uint32_t(kSize / kSquare);
  for (int c = 0; c < 2; ++c) origin[c] = std::floor((step.eye[c] - kSize * 0.5f) / kSquare + 0.5f) * kSquare;
  (void)cell;
  if (!placed_) origin_[0] = origin[0], origin_[1] = origin[1], placed_ = true;
  ++steps_;
  Constants k{};
  k.now[0] = origin[0], k.now[1] = origin[1], k.now[2] = kSize, k.now[3] = std::clamp(step.dt, 0.001f, 0.25f);
  k.last[0] = origin_[0], k.last[1] = origin_[1], k.last[2] = float(steps_), k.last[3] = 0.2f;
  k.wind[0] = step.wind[0], k.wind[1] = step.wind[1], k.wind[2] = float(kTracers);
  // (Nine in ten of them show at any time, the rest fading in or out: the count a cell holds at rest, which is a
  // half as the mass is read.)
  k.wind[3] = 256.0f * 0.91f * 0.55f * float(kTracers) / float(kCells * kCells);  // (55 in a hundred are born)
  k.map[0] = step.drift[0], k.map[1] = step.drift[1], k.map[2] = 1.0f / std::max(step.scale, 1e-3f), k.map[3] = 1.0f / 40000.0f;
  std::memcpy(k.storm, step.storm, sizeof(k.storm));
  k.eye[0] = step.storm_eye;
  k.grid[0] = float(kCells), k.grid[1] = float(std::fmod(step.seconds, 86400.0)), k.grid[2] = kSquare, k.grid[3] = float(kSquares);
  {
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }
  auto barrier = [&] {
    StateTransitionDesc b[] = {
        StateTransitionDesc(tracers_, RESOURCE_STATE_UNORDERED_ACCESS, RESOURCE_STATE_UNORDERED_ACCESS, STATE_TRANSITION_FLAG_UPDATE_STATE),
        StateTransitionDesc(count_, RESOURCE_STATE_UNORDERED_ACCESS, RESOURCE_STATE_UNORDERED_ACCESS, STATE_TRANSITION_FLAG_UPDATE_STATE)};
    context->TransitionResourceStates(2, b);
  };
  context->SetPipelineState(clear_.pso);
  context->CommitShaderResources(clear_.srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->DispatchCompute(DispatchComputeAttribs((kCells * kCells + 63) / 64, 1, 1));
  barrier();
  if (auto* v = move_.srb->GetVariableByName(SHADER_TYPE_COMPUTE, "g_weather")) v->Set(step.weather);
  context->SetPipelineState(move_.pso);
  context->CommitShaderResources(move_.srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->DispatchCompute(DispatchComputeAttribs((kTracers + 63) / 64, 1, 1));
  barrier();
  const int from = index_, to = index_ ^ 1;
  if (auto* v = resolve_.srb->GetVariableByName(SHADER_TYPE_COMPUTE, "g_prev"))
    v->Set(mass_[from]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  if (auto* v = resolve_.srb->GetVariableByName(SHADER_TYPE_COMPUTE, "g_out"))
    v->Set(mass_[to]->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
  context->SetPipelineState(resolve_.pso);
  context->CommitShaderResources(resolve_.srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->DispatchCompute(DispatchComputeAttribs((kCells + 7) / 8, (kCells + 7) / 8, 1));
  index_ = to;
  origin_[0] = origin[0], origin_[1] = origin[1];
  view_ = mass_[to]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
}

}  // namespace native_x_renderer
