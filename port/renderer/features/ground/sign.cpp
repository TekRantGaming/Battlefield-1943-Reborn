// See sign.h.
#include "sign.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <utility>
#include <vector>

namespace bf::render::features::ground {

using namespace gfx;

namespace {

#include "sign_spirv.inc"

struct Constants {
  float wvp[4][4];
  float ndc_scale[4], ndc_offset[4];
  float corner[4], right[4], down[4];  // right's w: how bright the paint is
};

}  // namespace

void Sign::set(std::shared_ptr<const api::Sign> sign) {
  sign_ = std::move(sign);
  made_ = false;
}

bool Sign::programs(IRenderDevice& device) {
  if (!vertex_) vertex_ = make_shader(device, SHADER_TYPE_VERTEX, "sign vs", kSignVs);
  if (!pixel_) pixel_ = make_shader(device, SHADER_TYPE_PIXEL, "sign ps", kSignPs);
  if (!constants_) {
    BufferDesc desc;
    desc.Name = "sign";
    desc.Usage = USAGE_DYNAMIC;
    desc.BindFlags = BIND_UNIFORM_BUFFER;
    desc.CPUAccessFlags = CPU_ACCESS_WRITE;
    desc.Size = sizeof(Constants);
    device.CreateBuffer(desc, nullptr, &constants_);
  }
  return vertex_ && pixel_ && constants_;
}

void Sign::rehearse(IRenderDevice& device, const Into& into) {
  Sign trial;
  if (trial.programs(device)) trial.pipeline_for(device, into);
}

bool Sign::make(IRenderDevice& device) {
  if (made_) return texture_ != nullptr;
  made_ = true;
  texture_.Release();
  std::vector<TextureSubResData> parts;
  for (size_t i = 0; i < sign_->levels.size(); ++i) {
    const uint32_t width = std::max(sign_->width >> i, 1u), height = std::max(sign_->height >> i, 1u);
    if (sign_->levels[i].size() < size_t(width) * height * 4) return false;
    parts.push_back({sign_->levels[i].data(), uint64_t(width) * 4});
  }
  if (parts.empty()) return false;
  TextureDesc desc;
  desc.Name = "sign";
  desc.Type = RESOURCE_DIM_TEX_2D;
  desc.Width = sign_->width;
  desc.Height = sign_->height;
  desc.MipLevels = uint32_t(parts.size());
  desc.Format = TEX_FORMAT_RGBA8_UNORM;
  desc.Usage = USAGE_IMMUTABLE;
  desc.BindFlags = BIND_SHADER_RESOURCE;
  const TextureData data(parts.data(), uint32_t(parts.size()));
  device.CreateTexture(desc, &data, &texture_);
  return texture_ != nullptr;
}

bool Sign::pipeline_for(IRenderDevice& device, const Into& into) {
  if (binding_ && into_ == into) return true;
  binding_.Release();
  pipeline_.Release();
  into_ = into;
  GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = "sign";
  info.GraphicsPipeline.NumRenderTargets = 1;
  info.GraphicsPipeline.RTVFormats[0] = into.color;
  info.GraphicsPipeline.DSVFormat = into.depth;
  info.GraphicsPipeline.SmplDesc.Count = into.samples;
  info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable = False;
  info.GraphicsPipeline.DepthStencilDesc.DepthFunc = COMPARISON_FUNCTION(into.depth_compare);
  // Twice the product of the two colours, as the ground's drawing.
  RenderTargetBlendDesc& blend = info.GraphicsPipeline.BlendDesc.RenderTargets[0];
  blend.BlendEnable = True;
  blend.SrcBlend = BLEND_FACTOR_DEST_COLOR;
  blend.DestBlend = BLEND_FACTOR_SRC_COLOR;
  blend.SrcBlendAlpha = BLEND_FACTOR_ZERO;
  blend.DestBlendAlpha = BLEND_FACTOR_ONE;
  blend.RenderTargetWriteMask = COLOR_MASK_RGB;
  info.pVS = vertex_;
  info.pPS = pixel_;
  SamplerDesc fine;
  fine.MinFilter = fine.MagFilter = fine.MipFilter = FILTER_TYPE_ANISOTROPIC;
  fine.MaxAnisotropy = 8;
  ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "t_sign", fine}};
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
  info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = uint32_t(std::size(samplers));
  device.CreateGraphicsPipelineState(info, &pipeline_);
  if (!pipeline_) return false;
  pipeline_->CreateShaderResourceBinding(&binding_, true);
  if (!binding_) return false;
  for (const SHADER_TYPE stage : {SHADER_TYPE_VERTEX, SHADER_TYPE_PIXEL}) {
    if (auto* v = binding_->GetVariableByName(stage, "SignConstants")) v->Set(constants_);
  }
  return true;
}

bool Sign::draw(IRenderDevice& device, IDeviceContext& context, const Scene& scene) {
  const Terrain* terrain = scene.terrain;
  if (!sign_ || !terrain || !terrain->part_count || !scene.color || !scene.depth || !programs(device) || !make(device) ||
      !pipeline_for(device, {scene.color->GetDesc().Format, scene.depth->GetDesc().Format,
                             scene.color->GetDesc().SampleCount, terrain->depth_compare})) {
    return false;
  }
  Constants k{};
  std::copy(sign_->corner, sign_->corner + 3, k.corner);
  std::copy(sign_->right, sign_->right + 3, k.right);
  std::copy(sign_->down, sign_->down + 3, k.down);
  k.right[3] = sign_->bright;
  ITextureView* target = scene.color->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  context.SetRenderTargets(1, &target, scene.depth->GetDefaultView(TEXTURE_VIEW_DEPTH_STENCIL),
                           RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context.SetPipelineState(pipeline_);
  binding_->GetVariableByName(SHADER_TYPE_PIXEL, "t_sign")->Set(texture_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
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
    context.Draw(DrawAttribs(6, DRAW_FLAG_VERIFY_ALL));
    drawn = true;
  }
  context.SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  return drawn;
}

}  // namespace bf::render::features::ground
