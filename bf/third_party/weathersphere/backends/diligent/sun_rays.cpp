// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
//
// NativeXRenderer - see sun_rays.h.

#include "sun_rays.h"

#include <rex/logging.h>

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

#include "glsl.h"
#include "weathersphere_glsl.h"  // the GLSL, embedded from WeatherSphere's shaders/ at build time
#include "weathersphere_notice.h"  // the NOTICE's ID and marks (generated from NOTICE at configure time)
#include "weathersphere/blocks/sun_rays_constants.h"  // the constant block (WeatherSphere's spec/blocks)

namespace native_x_renderer {

using namespace Diligent;

namespace {

constexpr const char* kVS = ::weathersphere::glsl::sun_rays::kVS;

// Each pass's constants, the same block for all (the smear's own numbers written before each of its passes).
constexpr const char* kConstants = ::weathersphere::glsl::sun_rays::kConstants;

// The half size mask: the sky's bright part near the sun, nothing where anything stands before it.
constexpr const char* kMaskPS = ::weathersphere::glsl::sun_rays::kMaskPS;

// One pass of the smear: eight taps from the texel toward the sun.
constexpr const char* kSmearPS = ::weathersphere::glsl::sun_rays::kSmearPS;

// The rays over the view, added (the pipeline's blend), less over what is at the eye.
constexpr const char* kCompositePS = ::weathersphere::glsl::sun_rays::kCompositePS;

std::string Source(const char* body) { return std::string(kConstants) + body; }

RefCntAutoPtr<IShader> Shader(IRenderDevice* device, SHADER_TYPE type, const std::string& source, const char* name) {
  RefCntAutoPtr<IShader> shader;
  std::vector<uint32_t> spirv =
      CompileGlsl(type == SHADER_TYPE_VERTEX ? GlslStage::kVertex : GlslStage::kPixel, source.c_str(), name);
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

// `screen`: 0 written as it is; 1 added to the colour (its alpha kept); 2 written over it (the show modes).
RefCntAutoPtr<IPipelineState> Pipeline(IRenderDevice* device, const char* name, IShader* vs, IShader* ps, TEXTURE_FORMAT format,
                                       const char* const* textures, const bool* linear, int count, int screen) {
  GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = name;
  info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
  info.GraphicsPipeline.NumRenderTargets = 1;
  info.GraphicsPipeline.RTVFormats[0] = format;
  info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
  info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
  if (screen) {
    RenderTargetBlendDesc& rt = info.GraphicsPipeline.BlendDesc.RenderTargets[0];
    if (screen == 1) {  // colour + rays
      rt.BlendEnable = True;
      rt.SrcBlend = BLEND_FACTOR_ONE;
      rt.DestBlend = BLEND_FACTOR_ONE;
      rt.BlendOp = BLEND_OPERATION_ADD;
      rt.SrcBlendAlpha = BLEND_FACTOR_ZERO;
      rt.DestBlendAlpha = BLEND_FACTOR_ONE;
      rt.BlendOpAlpha = BLEND_OPERATION_ADD;
    }
    rt.RenderTargetWriteMask = COLOR_MASK_RGB;
  }
  info.pVS = vs;
  info.pPS = ps;
  SamplerDesc point_desc, linear_desc;
  point_desc.MinFilter = point_desc.MagFilter = point_desc.MipFilter = FILTER_TYPE_POINT;
  point_desc.AddressU = point_desc.AddressV = point_desc.AddressW = TEXTURE_ADDRESS_CLAMP;
  linear_desc.MinFilter = linear_desc.MagFilter = linear_desc.MipFilter = FILTER_TYPE_LINEAR;
  linear_desc.AddressU = linear_desc.AddressV = linear_desc.AddressW = TEXTURE_ADDRESS_CLAMP;
  ImmutableSamplerDesc samplers[3];
  for (int i = 0; i < count; ++i) samplers[i] = {SHADER_TYPE_PIXEL, textures[i], linear[i] ? linear_desc : point_desc};
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
  info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = uint32_t(count);
  RefCntAutoPtr<IPipelineState> pso;
  device->CreateGraphicsPipelineState(info, &pso);
  return pso;
}

constexpr TEXTURE_FORMAT kHalfFormat = TEX_FORMAT_RGBA16_FLOAT;

// The block: WeatherSphere's WsSunRaysConstants (weathersphere/blocks/sun_rays_constants.h, generated from its spec).
struct Constants : ::WsSunRaysConstants {};
static_assert(sizeof(Constants) == 128, "SunRaysConstants, std140");

}  // namespace

int TestSunRaysShaders() {
  return int(CompileGlsl(GlslStage::kVertex, kVS, "sun rays VS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, Source(kMaskPS), "sun rays mask PS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, Source(kSmearPS), "sun rays smear PS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, Source(kCompositePS), "sun rays composite PS").empty());
}

bool SunRays::Load(IRenderDevice* device) {
  weathersphere_notice_keep(WEATHERSPHERE_NOTICE_MARK("diligent sun rays"));  // (see NOTICE)
  device_ = device;
  vs_ = Shader(device, SHADER_TYPE_VERTEX, kVS, "NativeXRenderer sun rays VS");
  RefCntAutoPtr<IShader> mask = Shader(device, SHADER_TYPE_PIXEL, Source(kMaskPS), "NativeXRenderer sun rays mask PS");
  RefCntAutoPtr<IShader> smear = Shader(device, SHADER_TYPE_PIXEL, Source(kSmearPS), "NativeXRenderer sun rays smear PS");
  composite_ps_ = Shader(device, SHADER_TYPE_PIXEL, Source(kCompositePS), "NativeXRenderer sun rays composite PS");
  BufferDesc constants;
  constants.Name = "NativeXRenderer sun rays constants";
  constants.Size = sizeof(Constants);
  constants.Usage = USAGE_DYNAMIC;
  constants.BindFlags = BIND_UNIFORM_BUFFER;
  constants.CPUAccessFlags = CPU_ACCESS_WRITE;
  device->CreateBuffer(constants, nullptr, &constants_);
  if (vs_ && mask && smear) {
    static const char* const kMask[] = {"colorTex", "depthTex", "worldTex"};
    static const bool kMaskLinear[] = {true, false, false};
    static const char* const kSmear[] = {"raysTex"};
    static const bool kLinear[] = {true};
    mask_.pso = Pipeline(device, "NativeXRenderer sun rays mask", vs_, mask, kHalfFormat, kMask, kMaskLinear, 3, 0);
    smear_.pso = Pipeline(device, "NativeXRenderer sun rays smear", vs_, smear, kHalfFormat, kSmear, kLinear, 1, 0);
    if (mask_.pso) mask_.pso->CreateShaderResourceBinding(&mask_.srb, true);
    if (smear_.pso) smear_.pso->CreateShaderResourceBinding(&smear_.srb, true);
  }
  if (!vs_ || !composite_ps_ || !constants_ || !mask_.srb || !smear_.srb) {
    REXLOG_ERROR("[native_x_renderer] sun rays: its passes could not be set up");
    failed_ = true;
    return false;
  }
  return true;
}

bool SunRays::Apply(IDeviceContext* context, const Inputs& in) {
  const bool rays = in.strength > 0.003f;
  if (failed_ || !device_ || !in.color || !in.depth || !in.width || !in.height || (!rays && in.flare <= 0.0f)) return false;
  const TextureDesc& color = in.color->GetDesc();
  const int blend = in.show ? 2 : 1;
  if (!composite_.pso || format_ != color.Format) {
    composite_.pso.Release(), composite_.srb.Release();
    static const char* const kTextures[] = {"raysTex", "depthTex", "worldTex"};
    static const bool kLinear[] = {true, false, false};
    composite_.pso = Pipeline(device_, "NativeXRenderer sun rays composite", vs_, composite_ps_, color.Format, kTextures,
                              kLinear, 3, blend);
    if (composite_.pso) composite_.pso->CreateShaderResourceBinding(&composite_.srb, true);
    format_ = color.Format;
    if (!composite_.srb) {
      REXLOG_ERROR("[native_x_renderer] sun rays: no pipeline for the format {}", int(color.Format));
      failed_ = true;
      return false;
    }
  }
  const uint32_t half_width = (in.width + 1) / 2, half_height = (in.height + 1) / 2;
  auto ensure = [&](RefCntAutoPtr<ITexture>& texture, const char* name) {
    if (texture && texture->GetDesc().Width == half_width && texture->GetDesc().Height == half_height) return true;
    TextureDesc desc;
    desc.Name = name;
    desc.Type = RESOURCE_DIM_TEX_2D;
    desc.Width = half_width;
    desc.Height = half_height;
    desc.Format = kHalfFormat;
    desc.BindFlags = BIND_SHADER_RESOURCE | BIND_RENDER_TARGET;
    texture.Release();
    device_->CreateTexture(desc, nullptr, &texture);
    return bool(texture);
  };
  if (!ensure(a_, "NativeXRenderer sun rays mask") || !ensure(b_, "NativeXRenderer sun rays smear")) {
    REXLOG_ERROR("[native_x_renderer] sun rays: its {}x{} textures could not be made", half_width, half_height);
    failed_ = true;
    return false;
  }
  if (!said_) {
    said_ = true;
    REXLOG_INFO("[native_x_renderer] sun rays: the view {}x{} (format {}), smeared at {}x{}; the sun at {:.2f} {:.2f}", in.width,
                in.height, int(color.Format), half_width, half_height, in.sun[0], in.sun[1]);
  }
  // The smear: 70% of the way to the sun, no ray longer than 0.9 of the view's height, a tenth left at its end.
  const float kWay = 0.7f, kLongest = 0.9f, kFade = 0.75f;  // 0.75^8 = 0.1
  Constants k = {};
  k.view[0] = float(in.width), k.view[1] = float(in.height), k.view[2] = float(half_width), k.view[3] = float(half_height);
  k.color_uv[0] = float(in.width) / float(color.Width), k.color_uv[1] = float(in.height) / float(color.Height);
  k.color_uv[2] = in.world ? 1.0f : 0.0f, k.color_uv[3] = float(in.show);
  k.depth_uv[0] = in.depth_uv[0], k.depth_uv[1] = in.depth_uv[1], k.depth_uv[2] = in.world_uv[0], k.depth_uv[3] = in.world_uv[1];
  k.sun[0] = in.sun[0], k.sun[1] = in.sun[1], k.sun[2] = rays ? in.strength : 0.0f, k.sun[3] = float(in.width) / float(in.height);
  k.flare[0] = in.show ? 0.0f : in.flare, k.flare[1] = in.bright;
  // The glow about the sun 0.3 of the height wide.
  k.mask[0] = 3.0f, k.mask[1] = in.disc, k.mask[2] = 0.3f;
  k.smear[2] = kLongest, k.smear[3] = kWay;
  for (int i = 0; i < 3; ++i) k.tint[i] = in.tint[i];
  k.tint[3] = 0.25f;
  auto write = [&](float way, float fade) {
    k.smear[0] = way, k.smear[1] = fade;
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
  };
  DrawAttribs draw;
  draw.NumVertices = 3;
  auto run = [&](Pass& pass, ITexture* target, uint32_t width, uint32_t height,
                 std::initializer_list<std::pair<const char*, IDeviceObject*>> inputs) {
    ITextureView* rtv = target->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
    if (!rtv) return false;
    context->SetRenderTargets(1, &rtv, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    Viewport viewport;
    viewport.Width = float(width);
    viewport.Height = float(height);
    viewport.MaxDepth = 1.0f;
    context->SetViewports(1, &viewport, 0, 0);
    context->SetPipelineState(pass.pso);
    if (auto* v = pass.srb->GetVariableByName(SHADER_TYPE_PIXEL, "SunRaysConstants")) v->Set(constants_);
    for (const auto& [name, object] : inputs)
      if (auto* v = pass.srb->GetVariableByName(SHADER_TYPE_PIXEL, name)) v->Set(object);
    context->CommitShaderResources(pass.srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->Draw(draw);
    context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
    return true;
  };
  ITextureView* color_srv = in.color->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  if (!color_srv) return false;
  ITextureView* a_srv = a_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  ITextureView* b_srv = b_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  // Without the world's depth the view's own stands in for it (not read then: color_uv.z).
  ITextureView* world = in.world ? in.world : in.depth;
  // The mask into a; smeared a to b, b to a, a to b, each an eighth as far as the one before; b over the colour.
  write(kWay, kFade);
  if (!run(mask_, a_, half_width, half_height, {{"colorTex", color_srv}, {"depthTex", in.depth}, {"worldTex", world}})) return false;
  // D282: the flare alone: from the mask as it is.
  if (!rays) return run(composite_, in.color, in.width, in.height, {{"raysTex", a_srv}, {"depthTex", in.depth}, {"worldTex", world}});
  if (!run(smear_, b_, half_width, half_height, {{"raysTex", a_srv}})) return false;
  write(kWay / 8.0f, 0.964678f);  // 0.75^(1/8)
  if (!run(smear_, a_, half_width, half_height, {{"raysTex", b_srv}})) return false;
  write(kWay / 64.0f, 0.995515f);  // 0.75^(1/64)
  return run(smear_, b_, half_width, half_height, {{"raysTex", a_srv}}) &&
         run(composite_, in.color, in.width, in.height, {{"raysTex", b_srv}, {"depthTex", in.depth}, {"worldTex", world}});
}

}  // namespace native_x_renderer
