// See scene_textures.h.
#include "scene_textures.h"

#include <algorithm>
#include <cstring>

#include "../common.h"

namespace bf::render::weather {

using namespace gfx;

ITexture* TargetTexture::take(IRenderDevice& device, draw::Target& target, const char* name, bool twin) {
  target_ = nullptr;
  other_ = false;
  const backend::Image& own = twin ? target.msaa.image : target.image;
  const VkImageView attachment = twin ? target.msaa.attachment : target.attachment;
  const VkImageView sampled = twin ? target.msaa.sampled : target.sampled;
  if (!own.handle || !sampled) return nullptr;
  const auto is = [&](const Kept& kept) {
    return kept.texture && kept.image == own.serial && kept.attachment == attachment && kept.sampled == sampled;
  };
  if (!is(kept_[0])) std::swap(kept_[0], kept_[1]);
  Kept& kept = kept_[0];
  if (!is(kept)) {
    kept = Kept();
    ImportedImage image;
    image.name = name;
    image.image = own.handle;
    image.format = target.format;
    image.width = target.width, image.height = target.height;
    image.samples = twin ? target.msaa_samples : 1;
    image.attachment = attachment, image.sampled = sampled;
    image.bind = BIND_SHADER_RESOURCE | (target.depth ? BIND_DEPTH_STENCIL : BIND_RENDER_TARGET);
    device.Import(image, &kept.texture);
    if (!kept.texture) return nullptr;
    kept.image = own.serial, kept.attachment = attachment, kept.sampled = sampled;
  }
  if (twin) kept.texture->set_usage({target.msaa.layout, target.msaa.stages, target.msaa.access});
  else kept.texture->set_usage({target.layout, target.stages, target.access});
  target_ = &target;
  twin_ = twin;
  return kept.texture;
}

ITexture* TargetTexture::take_other(IRenderDevice& device, const char* name) {
  if (!target_ || twin_ || !target_->other || !target_->other.sampled) return nullptr;
  const draw::TargetImage& other = target_->other;
  Kept& kept = kept_[1];
  if (!kept.texture || kept.image != other.image.serial || kept.attachment != other.attachment) {
    kept = Kept();
    ImportedImage image;
    image.name = name;
    image.image = other.image.handle;
    image.format = target_->format;
    image.width = target_->width, image.height = target_->height;
    image.attachment = other.attachment, image.sampled = other.sampled;
    image.bind = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    device.Import(image, &kept.texture);
    if (!kept.texture) return nullptr;
    kept.image = other.image.serial, kept.attachment = other.attachment, kept.sampled = other.sampled;
  }
  kept.texture->set_usage({other.layout, other.stages, other.access});
  other_ = true;
  return kept.texture;
}

void TargetTexture::moved(draw::Targets& targets) {
  if (!other_) return;
  targets.change_places(*target_);
  std::swap(kept_[0], kept_[1]);
}

void TargetTexture::give_back() {
  if (!target_ || !kept_[0].texture) return;
  const Usage& usage = kept_[0].texture->usage();
  (twin_ ? target_->msaa.layout : target_->layout) = usage.layout;
  (twin_ ? target_->msaa.stages : target_->stages) = usage.stages;
  (twin_ ? target_->msaa.access : target_->access) = usage.access;
  if (other_) {
    const Usage& others = kept_[1].texture->usage();
    target_->other.layout = others.layout, target_->other.stages = others.stages, target_->other.access = others.access;
  }
  target_ = nullptr;
  other_ = false;
}

void TargetTexture::release() {
  for (Kept& kept : kept_) kept = Kept();
  target_ = nullptr;
  other_ = false;
}

ITexture* ResolvedView::take(IRenderDevice& device, draw::ResolvedTexture& texture, VkImageView view, bool packed,
                            const char* name) {
  use_ = nullptr;
  // What the texture shows: its own image, or the picture that the game's target drew for it (draw/src/given.h).
  const backend::Image& own = packed ? texture.packed : texture.shown ? texture.shown->image : texture.image;
  if (!packed && view) view = texture.view();
  if (!own.handle || !view) return nullptr;
  if (kept_[0].image != own.serial || kept_[0].view != view) std::swap(kept_[0], kept_[1]);
  Kept& kept = kept_[0];
  if (!kept.texture || kept.image != own.serial || kept.view != view) {
    kept = Kept();
    ImportedImage in;
    in.name = name;
    in.image = own.handle;
    in.format = packed ? VK_FORMAT_R8G8B8A8_UNORM : texture.view_format();
    in.width = texture.width, in.height = texture.height, in.layers = texture.slices;
    in.array = true;
    in.sampled = view;
    device.Import(in, &kept.texture);
    if (!kept.texture) return nullptr;
    kept.image = own.serial, kept.view = view;
  }
  use_ = packed ? &texture.packed_use : &texture.view_use();
  kept.texture->set_usage({use_->layout, use_->stages, use_->access});
  return kept.texture;
}

void ResolvedView::give_back() {
  if (!use_ || !kept_[0].texture) return;
  const Usage& usage = kept_[0].texture->usage();
  use_->layout = usage.layout;
  use_->stages = usage.stages;
  use_->access = usage.access;
  use_ = nullptr;
}

void ResolvedView::release() {
  for (Kept& kept : kept_) kept = Kept();
  use_ = nullptr;
}

ITextureView* GameTexture::take(IRenderDevice& device, const features::VertexTextureView& view, uint32_t size,
                                const char* name) {
  if (!view.view || view.layout != uint32_t(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) || view.kind > 1) return nullptr;
  if (!texture_ || view_ != view.view || image_ != view.image || format_ != view.format || size_ != size) {
    release();
    ImportedImage in;
    in.name = name;
    in.format = VkFormat(view.format);
    in.width = in.height = std::max(size, 1u);
    in.array = true;
    std::memcpy(&in.sampled, &view.view, sizeof(in.sampled));
    device.Import(in, &texture_);
    if (!texture_) return nullptr;
    view_ = view.view, image_ = view.image, format_ = view.format, size_ = size;
  }
  return texture_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
}

void GameTexture::release() {
  texture_.Release();
  view_ = 0;
}

bool WorldDepth::make(IRenderDevice& device, IDeviceContext& context, ITexture* depth, uint64_t frame) {
  if (!depth) return false;
  if (!pipeline_) {
    if (tried_) return false;
    tried_ = true;
    RefCntAutoPtr<IShader> vs = MakeShader(&device, "depth_copy_vs"), ps = MakeShader(&device, "depth_copy_ps");
    if (!vs || !ps) return false;
    GraphicsPipelineStateCreateInfo info;
    info.PSODesc.Name = "the world's depth";
    info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    info.GraphicsPipeline.NumRenderTargets = 1;
    info.GraphicsPipeline.RTVFormats[0] = TEX_FORMAT_R32_FLOAT;
    info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
    info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
    info.pVS = vs, info.pPS = ps;
    SamplerDesc point;
    point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
    point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
    const ImmutableSamplerDesc sampler{SHADER_TYPE_PIXEL, "depthTex", point};
    info.PSODesc.ResourceLayout.ImmutableSamplers = &sampler;
    info.PSODesc.ResourceLayout.NumImmutableSamplers = 1;
    device.CreateGraphicsPipelineState(info, &pipeline_);
    if (pipeline_) pipeline_->CreateShaderResourceBinding(&binding_, true);
    if (!binding_) {
      fail("the world's depth: its pass could not be made");
      pipeline_.Release();
      return false;
    }
  }
  const TextureDesc& d = depth->GetDesc();
  if (!texture_ || texture_->GetDesc().Width != d.Width || texture_->GetDesc().Height != d.Height) {
    texture_.Release();
    made_ = false;
    TextureDesc desc;
    desc.Name = "the world's depth";
    desc.Type = RESOURCE_DIM_TEX_2D;
    desc.Width = d.Width, desc.Height = d.Height;
    desc.Format = TEX_FORMAT_R32_FLOAT;
    desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    device.CreateTexture(desc, nullptr, &texture_);
    if (!texture_) return false;
  }
  ITextureView* target = texture_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  context.SetRenderTargets(1, &target, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  const Viewport viewport(0.0f, 0.0f, float(d.Width), float(d.Height));
  context.SetViewports(1, &viewport, 0, 0);
  context.SetPipelineState(pipeline_);
  if (auto* v = binding_->GetVariableByName(SHADER_TYPE_PIXEL, "depthTex")) {
    v->Set(depth->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  }
  context.CommitShaderResources(binding_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context.Draw(DrawAttribs(3, DRAW_FLAG_NONE));
  context.SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  frame_ = frame;
  made_ = true;
  return true;
}

void WorldDepth::release() {
  binding_.Release();
  pipeline_.Release();
  texture_.Release();
  made_ = tried_ = false;
}

}  // namespace bf::render::weather
