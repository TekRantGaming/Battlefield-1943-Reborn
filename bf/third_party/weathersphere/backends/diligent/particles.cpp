// SPDX-License-Identifier: LicenseRef-WeatherSphere
// WeatherSphere - Copyright (c) 2026 Bryan J. Amrein (ZALIAS™). See LICENSE and NOTICE.
//
// NativeXRenderer - see particles.h.

#include "particles.h"

#include <rex/logging.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include "glsl.h"
#include "puddle_textures.h"  // D434: the sprites (MakeWeatherSprites)
#include "weathersphere_glsl.h"                         // the GLSL, embedded from WeatherSphere's shaders/
#include "weathersphere/blocks/particle_constants.h"  // the constant block (WeatherSphere's spec/blocks)
#include "weathersphere_notice.h"  // the NOTICE's ID and marks (generated from NOTICE at configure time)

namespace native_x_renderer {

using namespace Diligent;

namespace {

constexpr const char* kSimCS = ::weathersphere::glsl::particles::kSimCS;
constexpr const char* kDrawVS = ::weathersphere::glsl::particles::kDrawVS;
constexpr const char* kDrawPS = ::weathersphere::glsl::particles::kDrawPS;

RefCntAutoPtr<IShader> MakeShader(IRenderDevice* device, SHADER_TYPE type, const char* source, const char* name) {
  RefCntAutoPtr<IShader> shader;
  const GlslStage stage = type == SHADER_TYPE_VERTEX    ? GlslStage::kVertex
                          : type == SHADER_TYPE_COMPUTE ? GlslStage::kCompute
                                                        : GlslStage::kPixel;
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

RefCntAutoPtr<IBuffer> MakeStructured(IRenderDevice* device, const char* name, uint32_t vec4s, BIND_FLAGS bind) {
  BufferDesc d;
  d.Name = name;
  d.Size = uint64_t(std::max(vec4s, 1u)) * 16;
  d.BindFlags = bind;
  d.Mode = BUFFER_MODE_STRUCTURED;
  d.ElementByteStride = 16;
  d.Usage = USAGE_DEFAULT;
  std::vector<float> zeros(size_t(d.Size / 4), 0.0f);
  BufferData data(zeros.data(), d.Size);
  RefCntAutoPtr<IBuffer> out;
  device->CreateBuffer(d, &data, &out);
  return out;
}

RefCntAutoPtr<ITexture> MakeBlank(IRenderDevice* device, bool array) {
  TextureDesc d;
  d.Name = array ? "NativeXRenderer particles blank array" : "NativeXRenderer particles blank";
  d.Type = array ? RESOURCE_DIM_TEX_2D_ARRAY : RESOURCE_DIM_TEX_2D;
  d.Width = d.Height = 1;
  d.ArraySize = 1;
  d.Format = TEX_FORMAT_RGBA8_UNORM;
  d.BindFlags = BIND_SHADER_RESOURCE;
  d.Usage = USAGE_IMMUTABLE;
  const uint32_t white = 0xffffffffu;
  TextureSubResData sub(&white, 4);
  TextureData data(&sub, 1);
  RefCntAutoPtr<ITexture> out;
  device->CreateTexture(d, &data, &out);
  return out;
}

}  // namespace

int TestParticleShaders() {
  return int(CompileGlsl(GlslStage::kCompute, kSimCS, "particles sim CS").empty()) +
         int(CompileGlsl(GlslStage::kVertex, kDrawVS, "particles draw VS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, kDrawPS, "particles draw PS").empty());
}

bool WeatherParticles::Load(IRenderDevice* device, uint32_t max_slots, uint32_t max_points) {
  weathersphere_notice_keep(WEATHERSPHERE_NOTICE_MARK("diligent particles"));  // (see NOTICE)
  device_ = device;
  max_slots_ = max_slots, max_points_ = max_points;
  BufferDesc cb;
  cb.Name = "NativeXRenderer particles constants";
  cb.Size = sizeof(WsParticleConstants);
  cb.Usage = USAGE_DYNAMIC;
  cb.BindFlags = BIND_UNIFORM_BUFFER;
  cb.CPUAccessFlags = CPU_ACCESS_WRITE;
  device->CreateBuffer(cb, nullptr, &constants_);
  particles_ = MakeStructured(device, "NativeXRenderer particles", max_slots * 4,
                              BIND_UNORDERED_ACCESS | BIND_SHADER_RESOURCE);
  points_ = MakeStructured(device, "NativeXRenderer particle points", max_points * 2, BIND_UNORDERED_ACCESS);
  rings_ = MakeStructured(device, "NativeXRenderer rain rings", 256 * 256, BIND_UNORDERED_ACCESS | BIND_SHADER_RESOURCE);  // D446
  blank_2d_ = MakeBlank(device, false);
  blank_array_ = MakeBlank(device, true);
  own_sprites_ = MakeWeatherSprites(device);  // D434 (none: the blank, as before)
  RefCntAutoPtr<IShader> cs = MakeShader(device, SHADER_TYPE_COMPUTE, kSimCS, "NativeXRenderer particles sim CS");
  draw_vs_ = MakeShader(device, SHADER_TYPE_VERTEX, kDrawVS, "NativeXRenderer particles draw VS");
  draw_ps_ = MakeShader(device, SHADER_TYPE_PIXEL, kDrawPS, "NativeXRenderer particles draw PS");
  if (!constants_ || !particles_ || !points_ || !rings_ || !blank_2d_ || !blank_array_ || !cs || !draw_vs_ || !draw_ps_) {
    REXLOG_ERROR("[native_x_renderer] particles: their buffers or shaders could not be made");
    failed_ = true;
    return false;
  }
  ComputePipelineStateCreateInfo info;
  info.PSODesc.Name = "NativeXRenderer particles sim";
  info.PSODesc.PipelineType = PIPELINE_TYPE_COMPUTE;
  info.pCS = cs;
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
  // D434: the world round the eye (the heightmap, the blocker map, the puddles' noise), set each step.
  SamplerDesc sim_point, sim_wrap;
  sim_point.MinFilter = sim_point.MagFilter = sim_point.MipFilter = FILTER_TYPE_POINT;
  sim_point.AddressU = sim_point.AddressV = sim_point.AddressW = TEXTURE_ADDRESS_CLAMP;
  sim_wrap.MinFilter = sim_wrap.MagFilter = sim_wrap.MipFilter = FILTER_TYPE_LINEAR;
  sim_wrap.AddressU = sim_wrap.AddressV = sim_wrap.AddressW = TEXTURE_ADDRESS_WRAP;
  // (D467, D468: and the view's depth.)
  ImmutableSamplerDesc sim_samplers[] = {{SHADER_TYPE_COMPUTE, "g_height", sim_point},
                                         {SHADER_TYPE_COMPUTE, "g_block", sim_point},
                                         {SHADER_TYPE_COMPUTE, "g_puddle_noise", sim_wrap},
                                         {SHADER_TYPE_COMPUTE, "g_sim_depth", sim_point},
                                         {SHADER_TYPE_COMPUTE, "g_sim_surface", sim_point},  // (D475)
                                         {SHADER_TYPE_COMPUTE, "g_sim_world_depth", sim_point}};  // (D489)
  ShaderResourceVariableDesc sim_vars[] = {{SHADER_TYPE_COMPUTE, "g_height", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                           {SHADER_TYPE_COMPUTE, "g_block", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                           {SHADER_TYPE_COMPUTE, "g_puddle_noise", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                           {SHADER_TYPE_COMPUTE, "g_sim_depth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                           {SHADER_TYPE_COMPUTE, "g_sim_surface", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                           {SHADER_TYPE_COMPUTE, "g_sim_world_depth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC}};
  info.PSODesc.ResourceLayout.Variables = sim_vars;
  info.PSODesc.ResourceLayout.NumVariables = 6;
  info.PSODesc.ResourceLayout.ImmutableSamplers = sim_samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = 6;
  device->CreateComputePipelineState(info, &sim_pso_);
  if (!sim_pso_) return failed_ = true, false;
  if (auto* v = sim_pso_->GetStaticVariableByName(SHADER_TYPE_COMPUTE, "ParticleConstants")) v->Set(constants_);
  if (auto* v = sim_pso_->GetStaticVariableByName(SHADER_TYPE_COMPUTE, "Particles"))
    v->Set(particles_->GetDefaultView(BUFFER_VIEW_UNORDERED_ACCESS));
  if (auto* v = sim_pso_->GetStaticVariableByName(SHADER_TYPE_COMPUTE, "Points"))
    v->Set(points_->GetDefaultView(BUFFER_VIEW_UNORDERED_ACCESS));
  if (auto* v = sim_pso_->GetStaticVariableByName(SHADER_TYPE_COMPUTE, "RainRings"))
    v->Set(rings_->GetDefaultView(BUFFER_VIEW_UNORDERED_ACCESS));
  sim_pso_->CreateShaderResourceBinding(&sim_srb_, true);
  return bool(sim_srb_) || (failed_ = true, false);
}

bool WeatherParticles::MakeDraw(TEXTURE_FORMAT format) {
  draw_pso_.Release();
  draw_srb_.Release();
  GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = "NativeXRenderer particles draw";
  info.pVS = draw_vs_;
  info.pPS = draw_ps_;
  info.GraphicsPipeline.NumRenderTargets = 1;
  info.GraphicsPipeline.RTVFormats[0] = format;
  info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
  RenderTargetBlendDesc& rt = info.GraphicsPipeline.BlendDesc.RenderTargets[0];
  rt.BlendEnable = True;  // premultiplied: an additive emitter writes no alpha
  rt.SrcBlend = BLEND_FACTOR_ONE;
  rt.DestBlend = BLEND_FACTOR_INV_SRC_ALPHA;
  rt.BlendOp = BLEND_OPERATION_ADD;
  rt.SrcBlendAlpha = BLEND_FACTOR_ZERO;  // the view's alpha kept
  rt.DestBlendAlpha = BLEND_FACTOR_ONE;
  rt.BlendOpAlpha = BLEND_OPERATION_ADD;
  SamplerDesc wrap, point, lin;
  wrap.MinFilter = wrap.MagFilter = wrap.MipFilter = FILTER_TYPE_LINEAR;
  wrap.AddressU = wrap.AddressV = wrap.AddressW = TEXTURE_ADDRESS_CLAMP;
  point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
  point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
  lin = wrap;
  ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "g_sprites", wrap},
                                     {SHADER_TYPE_PIXEL, "g_depth", point},
                                     {SHADER_TYPE_PIXEL, "g_scene", lin},
                                     {SHADER_TYPE_PIXEL, "g_world_depth", point}};  // (D489)
  ShaderResourceVariableDesc variables[] = {{SHADER_TYPE_PIXEL, "g_sprites", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "g_depth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "g_scene", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "g_world_depth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC}};
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
  info.PSODesc.ResourceLayout.Variables = variables;
  info.PSODesc.ResourceLayout.NumVariables = 4;
  info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = 4;
  device_->CreateGraphicsPipelineState(info, &draw_pso_);
  if (!draw_pso_) return false;
  for (SHADER_TYPE s : {SHADER_TYPE_VERTEX, SHADER_TYPE_PIXEL})
    if (auto* v = draw_pso_->GetStaticVariableByName(s, "ParticleConstants")) v->Set(constants_);
  if (auto* v = draw_pso_->GetStaticVariableByName(SHADER_TYPE_VERTEX, "Particles"))
    v->Set(particles_->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
  draw_pso_->CreateShaderResourceBinding(&draw_srb_, true);
  format_ = format;
  return bool(draw_srb_);
}

void WeatherParticles::SetEmitters(const Emitter* emitters, int count) {
  count = std::clamp(count, 0, kEmitters);
  bool same = count == count_;
  uint32_t first = 0;
  for (int e = 0; e < count; ++e) {
    const uint32_t slots = std::min(emitters[e].slots, max_slots_ - std::min(first, max_slots_));
    same = same && slots == emitters_[e].slots && first == first_[e];
    emitters_[e] = emitters[e];
    emitters_[e].slots = slots;
    first_[e] = first;
    first += slots;
  }
  count_ = count;
  total_ = first;
  if (!same) {
    clear_ = true;
    std::fill(std::begin(cursor_), std::end(cursor_), 0u);
  }
}

void WeatherParticles::SetPoints(IDeviceContext* context, const float* points, uint32_t count) {
  if (!points_ || !count) return;
  count = std::min(count, max_points_);
  context->UpdateBuffer(points_, 0, uint64_t(count) * 32, points, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
}

bool WeatherParticles::Apply(IDeviceContext* context, const Inputs& in) {
  if (failed_ || !sim_srb_ || !in.target || !in.depth || !total_) return false;
  const TEXTURE_FORMAT format = in.target->GetTexture()->GetDesc().Format;
  if (format != format_ && !MakeDraw(format)) {
    REXLOG_ERROR("[native_x_renderer] particles: no pipeline for the format {}", int(format));
    return failed_ = true, false;
  }
  if (clear_) {  // every slot empty (life 0)
    std::vector<float> zeros(size_t(total_) * 16, 0.0f);
    context->UpdateBuffer(particles_, 0, zeros.size() * 4, zeros.data(), RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    clear_ = false;
  }
  {
    WsParticleConstants block{};
    WsParticleConstants* c = &block;
    std::memcpy(c->view_proj, in.view_proj, sizeof(c->view_proj));
    const float t = float(in.seconds);
    c->eye[0] = in.eye[0], c->eye[1] = in.eye[1], c->eye[2] = in.eye[2], c->eye[3] = t;
    c->right[0] = in.right[0], c->right[1] = in.right[1], c->right[2] = in.right[2], c->right[3] = in.dt;
    c->up[0] = in.up[0], c->up[1] = in.up[1], c->up[2] = in.up[2], c->up[3] = float(total_);
    for (int k = 0; k < 3; ++k) {
      c->sun_color[k] = in.sun_color[k], c->ambient[k] = in.ambient[k], c->wind[k] = in.wind[k];
    }
    std::memcpy(c->fog, in.fog, sizeof(c->fog));
    c->sun[3] = in.cloud_base;
    c->ambient[3] = in.sea_level;               // D466
    c->sun_color[3] = (in.depth_hits ? 1.0f : 0.0f) + (in.projected_streaks ? 2.0f : 0.0f) + (in.eave_lips ? 4.0f : 0.0f) +
                      (in.bolt_world ? 8.0f : 0.0f) + (in.runoff_keep_out ? 16.0f : 0.0f) +
                      (in.eave_edge ? 32.0f : 0.0f) +
                      (in.sprite_cells ? 64.0f : 0.0f) +
                      (in.clear_water && (in.scene || in.clear_unbent) ? 128.0f : 0.0f) +
                      (in.crown_up ? 256.0f : 0.0f) +
                      (in.clear_splashes ? 512.0f : 0.0f) +
                      (in.clear_unbent ? 1024.0f : 0.0f) + (in.snow_measured ? 2048.0f : 0.0f) +
                      (in.snow_look && in.snow_measured ? 4096.0f : 0.0f) +
                      (in.snow_look && in.snow_measured && in.snow_lit ? 8192.0f : 0.0f);  // D468 to D487, D492, D502, D510
    for (int k = 0; k < 3; ++k) c->snow_fog[k] = in.snow_fog[k];  // D502
    c->snow_fog[3] = (in.under_weapon && in.world_depth ? 1.0f : 0.0f) +
                     (in.snow_count && in.snow_look && in.snow_measured ? 2.0f : 0.0f) +
                     (in.snow_one_look && in.snow_look && in.snow_measured ? 4.0f : 0.0f) +
                     (in.snow_dense && in.snow_one_look && in.snow_look && in.snow_measured ? 8.0f : 0.0f) +
                     (in.snow_flake_measured && in.snow_dense && in.snow_one_look && in.snow_look && in.snow_measured
                          ? 16.0f : 0.0f);  // D506 (bit 1), D511 (bit 2), D538 (bit 4), D540 (bit 8), D546 (bit 16)
    c->wind[3] = t * 0.2f;
    c->screen[0] = float(in.width), c->screen[1] = float(in.height), c->screen[2] = in.depth_scale;
    c->screen[3] = float(count_);
    c->screen_uv[0] = in.depth_uv[0], c->screen_uv[1] = in.depth_uv[1];
    c->screen_uv[2] = in.scene_uv[0], c->screen_uv[3] = in.scene_uv[1];
    float(*fields[13])[4] = {c->e_life,  c->e_size,  c->e_vel,  c->e_force,  c->e_shape,  c->e_grow,  c->e_look,
                             c->e_spawn, c->e_spawn2, c->e_draw, c->e_bubble, c->e_fade, c->e_motion};
    // D434: the world round the eye.
    const Inputs::World& w = in.world;
    std::memcpy(c->w_block_a, w.block[0], 16), std::memcpy(c->w_block_b, w.block[1], 16);
    std::memcpy(c->w_block_c, w.block[2], 16);
    std::memcpy(c->w_terr_scale, w.terr[0], 16), std::memcpy(c->w_terr_offset, w.terr[1], 16);
    std::memcpy(c->w_terr_uv, w.terr[2], 16), std::memcpy(c->w_terr, w.terr[3], 16);
    if (!w.blocker) c->w_block_a[3] = 0.0f;
    if (!w.terrain) c->w_terr[2] = 0.0f;
    std::memcpy(c->w_weather, w.weather, 16), std::memcpy(c->w_drift, w.drift, 16);
    for (int e = 0; e < count_; ++e) {
      const uint32_t slots = emitters_[e].slots, n = slots ? std::min(in.spawn[e], slots) : 0;
      c->e_slots[e][0] = first_[e], c->e_slots[e][1] = slots, c->e_slots[e][2] = cursor_[e], c->e_slots[e][3] = n;
      cursor_[e] = slots ? (cursor_[e] + n) % slots : 0;
      for (int f = 0; f < 13; ++f) std::memcpy(fields[f][e], emitters_[e].numbers[f], 16);
    }
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    if (!data) return false;
    std::memcpy(data, &block, sizeof(block));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }
  {
    ITextureView* blank_array = blank_array_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    ITextureView* blank = blank_2d_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
    if (auto* v = sim_srb_->GetVariableByName(SHADER_TYPE_COMPUTE, "g_height"))
      v->Set(in.world.terrain ? in.world.terrain : blank_array);
    if (auto* v = sim_srb_->GetVariableByName(SHADER_TYPE_COMPUTE, "g_block")) v->Set(in.world.blocker ? in.world.blocker : blank);
    if (auto* v = sim_srb_->GetVariableByName(SHADER_TYPE_COMPUTE, "g_puddle_noise"))
      v->Set(in.world.puddle_noise ? in.world.puddle_noise : blank);
    if (auto* v = sim_srb_->GetVariableByName(SHADER_TYPE_COMPUTE, "g_sim_depth")) v->Set(in.depth);  // D467, D468
    if (auto* v = sim_srb_->GetVariableByName(SHADER_TYPE_COMPUTE, "g_sim_world_depth"))
      v->Set(in.world_depth ? in.world_depth : in.depth);  // D489
    if (auto* v = sim_srb_->GetVariableByName(SHADER_TYPE_COMPUTE, "g_sim_surface"))
      v->Set(in.surface_mask ? in.surface_mask : blank);  // D475
  }
  context->SetPipelineState(sim_pso_);
  context->CommitShaderResources(sim_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->DispatchCompute(DispatchComputeAttribs((total_ + 63) / 64, 1, 1));

  if (auto* v = draw_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "g_sprites"))
    v->Set(sprites_       ? sprites_
           : own_sprites_ ? own_sprites_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE)
                          : blank_array_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  if (auto* v = draw_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "g_depth")) v->Set(in.depth);
  if (auto* v = draw_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "g_world_depth"))
    v->Set(in.world_depth ? in.world_depth : in.depth);  // D489
  if (auto* v = draw_srb_->GetVariableByName(SHADER_TYPE_PIXEL, "g_scene"))
    v->Set(in.scene ? in.scene : blank_2d_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  ITextureView* rtv[] = {in.target};
  context->SetRenderTargets(1, rtv, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport vp;
  vp.Width = float(in.width), vp.Height = float(in.height);
  context->SetViewports(1, &vp, 0, 0);
  context->SetPipelineState(draw_pso_);
  context->CommitShaderResources(draw_srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs draw(total_ * 6, DRAW_FLAG_VERIFY_ALL);
  context->Draw(draw);
  return true;
}

}  // namespace native_x_renderer
