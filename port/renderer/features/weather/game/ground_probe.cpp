// See ground_probe.h. NativeXRenderer 0.4.8.12's TerrainProbe (terrain.cpp; MIT, Copyright (c) 2026 Gustavo Garcia).
#include "ground_probe.h"

#include <cstring>
#include <iterator>

#include "../../api/api.h"
#include "../common.h"

namespace bf::render::weather {

namespace {

struct Constants {
  float scale[4], offset[4], uv[4];
  float target[4];
  float decode[4];
  float probe[4];
};

}  // namespace

bool GroundProbe::make(gfx::IRenderDevice& device) {
  gfx::BufferDesc constants;
  constants.Name = "the ground probe's constants";
  constants.Size = sizeof(Constants);
  constants.Usage = gfx::USAGE_DYNAMIC;
  constants.BindFlags = gfx::BIND_UNIFORM_BUFFER;
  constants.CPUAccessFlags = gfx::CPU_ACCESS_WRITE;
  device.CreateBuffer(constants, nullptr, &constants_);
  gfx::BufferDesc result;
  result.Name = "the ground probe's result";
  result.Size = 16;
  result.BindFlags = gfx::BIND_UNORDERED_ACCESS;
  result.Mode = gfx::BUFFER_MODE_RAW;
  device.CreateBuffer(result, nullptr, &result_);
  gfx::BufferDesc read;
  read.Name = "the ground probe's read back";
  read.Size = 16;
  read.Usage = gfx::USAGE_STAGING;
  read.CPUAccessFlags = gfx::CPU_ACCESS_READ;
  device.CreateBuffer(read, nullptr, &read_);
  const gfx::RefCntAutoPtr<gfx::IShader> shader = MakeShader(&device, "terrain_probe_cs");
  if (!constants_ || !result_ || !read_ || !shader) return false;
  gfx::ComputePipelineStateCreateInfo info;
  info.PSODesc.Name = "the ground probe";
  info.pCS = shader;
  gfx::SamplerDesc point;
  point.MinFilter = point.MagFilter = point.MipFilter = gfx::FILTER_TYPE_POINT;
  const gfx::ImmutableSamplerDesc samplers[] = {{gfx::SHADER_TYPE_COMPUTE, "g_height", point}};
  info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = gfx::Uint32(std::size(samplers));
  device.CreateComputePipelineState(info, &pipeline_);
  if (!pipeline_) return false;
  if (auto* v = pipeline_->GetStaticVariableByName(gfx::SHADER_TYPE_COMPUTE, "TerrainProbeConstants")) v->Set(constants_);
  if (auto* v = pipeline_->GetStaticVariableByName(gfx::SHADER_TYPE_COMPUTE, "TerrainProbeResult")) {
    v->Set(result_->GetDefaultView(gfx::BUFFER_VIEW_UNORDERED_ACCESS));
  }
  pipeline_->CreateShaderResourceBinding(&binding_, true);
  return binding_ != nullptr;
}

bool GroundProbe::wanted() const {
  api::Probe probe;
  return state_ >= 0 && (sent_ || api::ground_probe_asked(&probe));
}

void GroundProbe::run(gfx::IRenderDevice& device, gfx::IDeviceContext& context, const SceneTerrain& terrain,
                      gfx::ITextureView* height, uint64_t frame) {
  if (state_ == 0 && !(state_ = make(device) ? 1 : -1, state_ > 0)) fail("the ground probe cannot be made");
  if (state_ < 0) return;
  if (sent_ && frame >= read_at_) {
    void* data = nullptr;
    context.MapBuffer(read_, gfx::MAP_READ, gfx::MAP_FLAG_DO_NOT_WAIT, data);
    if (data) {
      uint32_t words[2];
      std::memcpy(words, data, sizeof(words));
      context.UnmapBuffer(read_, gfx::MAP_READ);
      float ground = 0.0f;
      std::memcpy(&ground, &words[1], sizeof(ground));
      api::answer_ground_probe(words[0], ground);
      ++answers_;
      sent_ = false;
    }
  }
  api::Probe probe;
  if (sent_ || !height || !terrain.valid || !terrain.height_size || !api::ground_probe_asked(&probe)) return;
  Constants k{};
  std::memcpy(k.scale, terrain.scale, sizeof(k.scale));
  std::memcpy(k.offset, terrain.offset, sizeof(k.offset));
  std::memcpy(k.uv, terrain.uv, sizeof(k.uv));
  k.target[2] = float(terrain.height_size);
  k.decode[0] = height_decode(terrain);
  k.probe[0] = probe.x, k.probe[1] = probe.z, k.probe[2] = 1.0f, k.probe[3] = float(probe.id);
  void* data = nullptr;
  context.MapBuffer(constants_, gfx::MAP_WRITE, gfx::MAP_FLAG_DISCARD, data);
  if (!data) return;
  std::memcpy(data, &k, sizeof(k));
  context.UnmapBuffer(constants_, gfx::MAP_WRITE);
  if (auto* v = binding_->GetVariableByName(gfx::SHADER_TYPE_COMPUTE, "g_height")) v->Set(height);
  context.SetPipelineState(pipeline_);
  context.CommitShaderResources(binding_, gfx::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context.DispatchCompute(gfx::DispatchComputeAttribs(1, 1, 1));
  context.CopyBuffer(result_, 0, gfx::RESOURCE_STATE_TRANSITION_MODE_TRANSITION, read_, 0, 8,
                     gfx::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  sent_ = true;
  read_at_ = frame + 3;
}

void GroundProbe::release() {
  binding_.Release();
  pipeline_.Release();
  constants_.Release();
  result_.Release();
  read_.Release();
  sent_ = false;
  state_ = 0;
}

}  // namespace bf::render::weather
