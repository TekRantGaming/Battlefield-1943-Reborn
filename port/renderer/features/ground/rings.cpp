// See rings.h, for the licence too.
#include "rings.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>

namespace bf::render::features::ground {

using namespace gfx;

namespace {

#include "rings_spirv.inc"

constexpr uint32_t kSegments = 128;  // the quads round a ring, as the vertex shader counts them

struct Constants {
  float wvp[4][4];
  float ndc_scale[4], ndc_offset[4];
  float scale[4], offset[4], uv[4];
  float height[4];  // how the heightmap's texels are read, its size
  float light[4];
  float ring[api::kMaxGroundRings][4];    // the centre, the radius
  float style[api::kMaxGroundRings][4];   // half the stroke's width, the turn
  float colour[api::kMaxGroundRings][4];  // its alpha: the paint's strength
};

}  // namespace

bool Rings::programs(IRenderDevice& device) {
  vertex_ = make_shader(device, SHADER_TYPE_VERTEX, "ground rings vs", kSpv_rings_vs);
  pixel_ = make_shader(device, SHADER_TYPE_PIXEL, "ground rings ps", kSpv_rings_ps);
  return vertex_ && pixel_;
}

void Rings::rehearse(IRenderDevice& device, const Into& into) {
  Rings trial;
  if (trial.programs(device)) trial.pipeline_for(device, into);
}

bool Rings::start(IRenderDevice& device) {
  if (tried_) return ready_;
  tried_ = true;
  BufferDesc desc;
  desc.Name = "ground rings";
  desc.Usage = USAGE_DYNAMIC;
  desc.BindFlags = BIND_UNIFORM_BUFFER;
  desc.CPUAccessFlags = CPU_ACCESS_WRITE;
  desc.Size = sizeof(Constants);
  device.CreateBuffer(desc, nullptr, &constants_);
  return ready_ = programs(device) && constants_;
}

bool Rings::pipeline_for(IRenderDevice& device, const Into& into) {
  if (binding_ && into_ == into) return true;
  binding_.Release();
  pipeline_.Release();
  into_ = into;
  GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = "ground rings";
  info.GraphicsPipeline.NumRenderTargets = 1;
  info.GraphicsPipeline.RTVFormats[0] = into.color;
  info.GraphicsPipeline.SmplDesc.Count = into.samples;
  info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;  // (the pixel shader tests it)
  info.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable = False;
  RenderTargetBlendDesc& blend = info.GraphicsPipeline.BlendDesc.RenderTargets[0];
  blend.BlendEnable = True;
  blend.SrcBlend = BLEND_FACTOR_ONE;
  blend.DestBlend = BLEND_FACTOR_INV_SRC_ALPHA;
  blend.SrcBlendAlpha = BLEND_FACTOR_ZERO;
  blend.DestBlendAlpha = BLEND_FACTOR_ONE;
  blend.RenderTargetWriteMask = COLOR_MASK_RGB;  // (the scene's alpha stays)
  info.pVS = vertex_;
  info.pPS = pixel_;
  SamplerDesc point;
  point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
  ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_VERTEX, "g_height", point}, {SHADER_TYPE_PIXEL, "g_sceneDepth", point}};
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
  info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = uint32_t(std::size(samplers));
  device.CreateGraphicsPipelineState(info, &pipeline_);
  if (!pipeline_) return false;
  pipeline_->CreateShaderResourceBinding(&binding_, true);
  if (!binding_) return false;
  for (const SHADER_TYPE stage : {SHADER_TYPE_VERTEX, SHADER_TYPE_PIXEL}) {
    if (auto* v = binding_->GetVariableByName(stage, "RingConstants")) v->Set(constants_);
  }
  return true;
}

bool Rings::draw(IRenderDevice& device, IDeviceContext& context, const Scene& scene,
                 std::span<const api::GroundRing> rings) {
  const Terrain* terrain = scene.terrain;
  if (rings.empty() || !terrain || !terrain->part_count || !scene.height || !scene.color || !scene.depth ||
      !start(device) ||
      !pipeline_for(device, {scene.color->GetDesc().Format, TEX_FORMAT_UNKNOWN, scene.color->GetDesc().SampleCount})) {
    return false;
  }
  const uint32_t count = uint32_t(std::min<size_t>(rings.size(), api::kMaxGroundRings));

  Constants k{};
  std::memcpy(k.scale, terrain->scale, sizeof(k.scale));
  std::memcpy(k.offset, terrain->offset, sizeof(k.offset));
  std::memcpy(k.uv, terrain->uv, sizeof(k.uv));
  k.height[0] = scene.height_decode;
  k.height[1] = float(std::max(terrain->height_size, 1u));
  const float sun = std::max(0.0f, std::sin(scene.light.sun_elevation * 3.14159265f / 180.0f));
  for (int i = 0; i < 3; ++i) {
    k.light[i] = light_channel(scene.light.key[i]) * sun * kSunGain + light_channel(scene.light.sky[i]) * kSkyGain;
  }
  for (uint32_t i = 0; i < count; ++i) {
    const api::GroundRing& r = rings[i];
    std::copy(r.centre, r.centre + 3, k.ring[i]);
    k.ring[i][3] = r.radius;
    k.style[i][0] = std::clamp(r.width, 0.02f, 2.0f) * 0.5f;
    k.style[i][1] = r.turn;
    for (int c = 0; c < 4; ++c) k.colour[i][c] = std::clamp(r.colour[c], 0.0f, 1.0f);
  }

  ITextureView* target = scene.color->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  context.SetRenderTargets(1, &target, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context.SetPipelineState(pipeline_);
  binding_->GetVariableByName(SHADER_TYPE_VERTEX, "g_height")->Set(scene.height);
  binding_->GetVariableByName(SHADER_TYPE_PIXEL, "g_sceneDepth")
      ->Set(scene.depth->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  bool drawn = false;
  for (uint32_t p = 0; p < std::min<uint32_t>(terrain->part_count, uint32_t(std::size(terrain->parts))); ++p) {
    const Terrain::Part& part = terrain->parts[p];
    std::memcpy(k.wvp, part.wvp, sizeof(k.wvp));
    std::copy(part.ndc_scale, part.ndc_scale + 3, k.ndc_scale);
    std::copy(part.ndc_offset, part.ndc_offset + 3, k.ndc_offset);
    void* mapped = nullptr;
    context.MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, mapped);
    if (!mapped) continue;
    std::memcpy(mapped, &k, sizeof(k));
    context.UnmapBuffer(constants_, MAP_WRITE);
    context.SetViewports(1, &part.viewport, 0, 0);
    context.SetScissorRects(1, &part.scissor, 0, 0);
    context.CommitShaderResources(binding_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context.Draw(DrawAttribs(count * kSegments * 6, DRAW_FLAG_VERIFY_ALL));
    drawn = true;
  }
  context.SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  return drawn;
}

void Rings::release() { *this = Rings(); }

}  // namespace bf::render::features::ground
