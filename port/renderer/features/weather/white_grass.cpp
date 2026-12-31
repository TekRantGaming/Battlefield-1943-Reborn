// See white_grass.h. The pass is NativeXRenderer 0.4.8.12's (MIT, Copyright (c) 2026 Gustavo Garcia).
#include "white_grass.h"

#include <cstring>

#include "common.h"

namespace bf::render::weather {

using namespace gfx;

bool WhiteGrass::make(IRenderDevice& device) {
  if (state_) return state_ > 0;
  state_ = -1;
  RefCntAutoPtr<IShader> vs = MakeShader(&device, "depth_copy_vs"), ps = MakeShader(&device, "snow_grass_ps");
  if (!vs || !ps) return false;
  BufferDesc b;
  b.Name = "the snow's grass: constants";
  b.Size = 16;
  b.Usage = USAGE_DYNAMIC;
  b.BindFlags = BIND_UNIFORM_BUFFER;
  b.CPUAccessFlags = CPU_ACCESS_WRITE;
  device.CreateBuffer(b, nullptr, &constants_);
  if (!constants_) return false;
  SamplerDesc linear;
  linear.MinFilter = linear.MagFilter = linear.MipFilter = FILTER_TYPE_LINEAR;
  linear.AddressU = linear.AddressV = linear.AddressW = TEXTURE_ADDRESS_WRAP;
  const ImmutableSamplerDesc sampler{SHADER_TYPE_PIXEL, "srcTex", linear};
  for (int i = 0; i < 2; ++i) {
    GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = "the snow's grass";
    info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.PSODesc.ResourceLayout.ImmutableSamplers = &sampler;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 1;
    info.GraphicsPipeline.NumRenderTargets = 1;
    info.GraphicsPipeline.RTVFormats[0] = i ? TEX_FORMAT_RGBA8_UNORM_SRGB : TEX_FORMAT_RGBA8_UNORM;
    info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
    info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    info.pVS = vs, info.pPS = ps;
    device.CreateGraphicsPipelineState(info, &pipelines_[i]);
    if (pipelines_[i]) pipelines_[i]->CreateShaderResourceBinding(&bindings_[i], true);
    if (!bindings_[i]) {
      fail("snow: the pass that whitens the grass could not be made");
      return false;
    }
  }
  state_ = 1;
  return true;
}

bool WhiteGrass::draw(IRenderDevice& device, IDeviceContext& context, ITextureView* from, ITexture* to, float white) {
  if (!from || !to || !make(device)) return false;
  const TextureDesc& desc = to->GetDesc();
  const int srgb = desc.Format == TEX_FORMAT_RGBA8_UNORM_SRGB ? 1 : 0;
  const float values[4] = {float(desc.Width), float(desc.Height), srgb ? 0.0f : 1.0f, white};
  void* data = nullptr;
  context.MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
  if (!data) return false;
  std::memcpy(data, values, sizeof(values));
  context.UnmapBuffer(constants_, MAP_WRITE);
  IShaderResourceBinding* const srb = bindings_[srgb];
  if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, "SnowGrassConstants")) v->Set(constants_);
  if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, "srcTex")) v->Set(from);
  ITextureView* const target = to->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  context.SetRenderTargets(1, &target, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  const Viewport viewport(0.0f, 0.0f, float(desc.Width), float(desc.Height));
  context.SetViewports(1, &viewport, 0, 0);
  context.SetPipelineState(pipelines_[srgb]);
  context.CommitShaderResources(srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context.Draw(DrawAttribs(3, DRAW_FLAG_NONE));
  context.SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  context.GenerateMips(to->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  return true;
}

void WhiteGrass::release() {
  for (int i = 0; i < 2; ++i) bindings_[i].Release(), pipelines_[i].Release();
  constants_.Release();
  state_ = 0;
}

}  // namespace bf::render::weather
