// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer xmas_boss.cpp of 1943 Reborn 0.4.8.12 (MIT, LICENSE-NativeXRenderer beside
// this file), moved to our own GPU layer. The shapes are in things.cpp.
//
// NativeXRenderer - 1943 Reborn's Christmas boss mode (xmas_boss.h; docs/CHRISTMAS-BOSS.md).

#include "common.h"

#include "boss.h"
#include "textures.h"  // D601: the photo textures

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>

using namespace bf::render::gfx;

namespace bf::render::event {

namespace {
double Now() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
}  // namespace

namespace {

struct Constants {
  float wvp[4][4];
  float ndc_scale[4], ndc_offset[4];
  float to_sun[4];
  float key[4], sky[4];
  float gain[4];  // the sun's, the sky's, the glow's, the clock
  float boss[4];  // its foot (x, y, z) and its yaw
  float pose[4];  // its lean (x, z), its height's scale, its mouth
  float glow[4];  // its eyes, its roots, a hit's flash, its rage
  float arms[4];  // its left and right arms raised (radians)
  float eye[4];   // the camera's place (from the partition's projection: where clip x, y and w are 0)
  float more[4];   // D426: its scale, its wetness, its stage, a lightning flash
  float more2[4];  // D426: a stage's change (0 to 1), the storm (0 to 1)
};

// The camera's place from a world-view-projection's rows (clip = row . (world, 1)): the point where clip x, y and w
// are all 0. False if the rows do not meet in one point.
bool EyeOf(const float wvp[4][4], float eye[3]) {
  const float* r[3] = {wvp[0], wvp[1], wvp[3]};
  const double a = r[0][0], b = r[0][1], c = r[0][2], d = r[1][0], e = r[1][1], f = r[1][2], g = r[2][0], h = r[2][1],
               i = r[2][2];
  const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
  if (!std::isfinite(det) || std::abs(det) < 1e-12) return false;
  const double y0 = -r[0][3], y1 = -r[1][3], y2 = -r[2][3];
  eye[0] = float((y0 * (e * i - f * h) - b * (y1 * i - f * y2) + c * (y1 * h - e * y2)) / det);
  eye[1] = float((a * (y1 * i - f * y2) - y0 * (d * i - f * g) + c * (d * y2 - y1 * g)) / det);
  eye[2] = float((a * (e * y2 - y1 * h) - b * (d * y2 - y1 * g) + y0 * (d * h - e * g)) / det);
  return std::isfinite(eye[0]) && std::isfinite(eye[1]) && std::isfinite(eye[2]);
}

// D426: the see-through effects (XmasBossDraw::DrawFx: after the sea and its fog, blended over the scene, the depth
// tested and not written). The material is the effect's type (FxType), the kind its colour, the glow its strength;
// light (glows, bolts) is added, the rest blended (premultiplied), hazed by distance as the fog would.
// The effects' pass's state from the frame's opaque draw (one boss in the renderer: g_xmas_boss).
struct FxKept {
  Constants k{};
  decltype(TerrainFrame::partitions) parts;
  uint32_t count = 0;
  uint64_t frame = ~0ull;
  uint8_t depth_func = 0;
} g_fx;
}  // namespace

void XmasBossDraw::Programs(IRenderDevice* device) {
  if (vs_) return;
  vs_ = weather::MakeShader(device, "xmas_boss_vs");
  ps_ = weather::MakeShader(device, "xmas_boss_ps");
  fx_ps_ = weather::MakeShader(device, "xmas_boss_fx_ps");
}

void XmasBossDraw::Ahead(IRenderDevice* device, const Into& scene, Recipes& recipes) {
  Programs(device);
  const auto add = [&](const GraphicsPipelineStateCreateInfo& info) { recipes.push_back(IRenderDevice::recipe(info)); };
  if (vs_ && ps_) Describe(scene, false, add);
  Into effects = scene;
  effects.samples = 1;
  if (vs_ && fx_ps_) Describe(effects, true, add);
}

bool XmasBossDraw::Start(IRenderDevice* device) {
  if (!tried_) {
    tried_ = true;
    device_ = device;
    Programs(device);
    BufferDesc desc;
    desc.Name = "Christmas boss constants";
    desc.Usage = USAGE_DYNAMIC;
    desc.BindFlags = BIND_UNIFORM_BUFFER;
    desc.CPUAccessFlags = CPU_ACCESS_WRITE;
    desc.Size = sizeof(Constants);
    device->CreateBuffer(desc, nullptr, &constants_);
    const ThingVertices tree = BuildTree();
    BufferDesc mesh;
    mesh.Name = "Christmas boss tree";
    mesh.Usage = USAGE_IMMUTABLE;
    mesh.BindFlags = BIND_SHADER_RESOURCE;
    mesh.Mode = BUFFER_MODE_STRUCTURED;
    mesh.ElementByteStride = 16;
    mesh.Size = tree.size() * sizeof(ThingVertex);
    BufferData data(tree.data(), mesh.Size);
    device->CreateBuffer(mesh, &data, &tree_);
    tree_count_ = tree_ ? uint32_t(tree.size()) : 0;
    ready_ = vs_ && ps_ && constants_ && tree_count_;
    if (!ready_)
      REXLOG_ERROR("event: Christmas boss: could not start (shaders, constants or the tree's mesh)");
    else
      REXLOG_INFO("event: Christmas boss: the tree's mesh, {} vertices{}", tree_count_,
                  fx_ps_ ? "" : " (no effects' shader: its see-through effects not drawn)");
  }
  return ready_;
}

void XmasBossDraw::Describe(const Into& into, bool fx, const Described& use) {
  GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = fx ? "Christmas boss effects" : "Christmas boss";
  info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
  info.GraphicsPipeline.NumRenderTargets = 1;
  info.GraphicsPipeline.RTVFormats[0] = into.color;
  info.GraphicsPipeline.DSVFormat = into.depth;
  info.GraphicsPipeline.SmplDesc.Count = into.samples;
  info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.RasterizerDesc.DepthClipEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable = fx ? False : True;
  info.GraphicsPipeline.DepthStencilDesc.DepthFunc = COMPARISON_FUNCTION(into.depth_func);
  RenderTargetBlendDesc& blend = info.GraphicsPipeline.BlendDesc.RenderTargets[0];
  blend.RenderTargetWriteMask = COLOR_MASK_RGB;  // (the target's alpha kept)
  if (fx) {  // premultiplied: light added (alpha 0), the rest over what is there
    blend.BlendEnable = True;
    blend.SrcBlend = BLEND_FACTOR_ONE, blend.DestBlend = BLEND_FACTOR_INV_SRC_ALPHA, blend.BlendOp = BLEND_OPERATION_ADD;
    blend.SrcBlendAlpha = BLEND_FACTOR_ZERO, blend.DestBlendAlpha = BLEND_FACTOR_ONE, blend.BlendOpAlpha = BLEND_OPERATION_ADD;
  }
  info.pVS = vs_;
  info.pPS = fx ? fx_ps_ : ps_;
  // (D601: the opaque pass's photo textures, set at each draw: the neutral ones until the photos are read.)
  ShaderResourceVariableDesc variables[] = {{SHADER_TYPE_VERTEX, "BossVerts", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "t_xmas_c", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "t_xmas_n", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC}};
  SamplerDesc photo;
  photo.MinFilter = photo.MagFilter = photo.MipFilter = FILTER_TYPE_ANISOTROPIC;
  photo.MaxAnisotropy = 8;
  photo.AddressU = photo.AddressV = photo.AddressW = TEXTURE_ADDRESS_WRAP;
  ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "t_xmas_c", photo}, {SHADER_TYPE_PIXEL, "t_xmas_n", photo}};
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
  info.PSODesc.ResourceLayout.Variables = variables;
  info.PSODesc.ResourceLayout.NumVariables = fx ? 1u : uint32_t(std::size(variables));
  info.PSODesc.ResourceLayout.ImmutableSamplers = fx ? nullptr : samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = fx ? 0u : uint32_t(std::size(samplers));
  use(info);
}

XmasBossDraw::Pass* XmasBossDraw::GetPass(const Into& into, bool fx) {
  const auto [at, first] = passes_.try_emplace({into, fx});
  Pass& pass = at->second;
  if (!first) return pass.srb ? &pass : nullptr;
  if (fx && !fx_ps_) return nullptr;
  Describe(into, fx, [&](const GraphicsPipelineStateCreateInfo& info) { device_->CreateGraphicsPipelineState(info, &pass.pso); });
  if (!pass.pso) {
    REXLOG_ERROR("event: Christmas boss: no {}pipeline for formats {} {}", fx ? "effects' " : "", int(into.color),
                 int(into.depth));
    return nullptr;
  }
  for (SHADER_TYPE stage : {SHADER_TYPE_VERTEX, SHADER_TYPE_PIXEL})
    if (auto* v = pass.pso->GetStaticVariableByName(stage, "BossConstants")) v->Set(constants_);
  pass.pso->CreateShaderResourceBinding(&pass.srb, true);
  return pass.srb ? &pass : nullptr;
}

// Vertices into a buffer that grows by half when it must: only `ranges` of them while it holds the rest already.
bool XmasBossDraw::Upload(IDeviceContext* context, Kept& kept, const ThingVertices& verts, const Things::Range* ranges,
                          size_t range_count, const char* name) {
  const size_t count = verts.size();
  const Things::Range all{0, count};
  if (count > kept.capacity) {
    kept.buffer.Release();
    kept.capacity = std::max<size_t>(count + count / 2, 8192);
    BufferDesc desc;
    desc.Name = name;
    desc.Usage = USAGE_DEFAULT;
    desc.BindFlags = BIND_SHADER_RESOURCE;
    desc.Mode = BUFFER_MODE_STRUCTURED;
    desc.ElementByteStride = 16;
    desc.Size = kept.capacity * sizeof(ThingVertex);
    device_->CreateBuffer(desc, nullptr, &kept.buffer);
    if (!kept.buffer) kept.capacity = 0;
    ranges = &all, range_count = 1;
  }
  if (!kept.buffer || !count) return false;
  for (size_t i = 0; i < range_count; ++i)
    context->UpdateBuffer(kept.buffer, ranges[i].first * sizeof(ThingVertex), ranges[i].count * sizeof(ThingVertex),
                          verts.data() + ranges[i].first, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  return true;
}

bool XmasBossDraw::Draw(IRenderDevice* device, IDeviceContext* context, const TerrainFrame& t, double hour,
                        float weather, float noon_azimuth, ITextureView* color_rtv, ITextureView* depth_dsv,
                        uint64_t frame) {
  api::BossScene s;
  if (!api::boss_scene(&s)) return false;
  if (!device || !context || !color_rtv || !depth_dsv || !t.valid || !t.partition_count) return false;
  if (!Start(device)) return false;
  Pass* pass = GetPass(into(color_rtv, depth_dsv, t.depth_func), false);
  if (!pass) return false;

  // The world's things into their buffer, and the see-through effects into theirs (drawn after the sea: DrawFx). The
  // camera's place from the first partition (all share it) to turn the effects' puffs to it.
  const double now = Now();
  float eye[3] = {};
  if (!EyeOf(t.partitions[0].wvp, eye)) eye[0] = eye[1] = eye[2] = 0.0f;
  // (NXR_XMAS_MESH_OLD=1, a test's: every thing worked out and sent to the card again each frame, as the original does.)
  static const bool anew = [] {
    const char* v = std::getenv("NXR_XMAS_MESH_OLD");
    return v && *v == '1';
  }();
  const auto begin = std::chrono::steady_clock::now();
  things_.build(s, now, eye, anew);
  const uint32_t world_count = uint32_t(things_.solid().size());
  const bool things = Upload(context, world_, things_.solid(), things_.changed().data(), things_.changed().size(),
                             "Christmas boss's things");
  {
    static double ms = 0, most = 0, sent = 0;
    static uint32_t builds = 0;
    const double took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
    ms += took, most = std::max(most, took), ++builds;
    for (const Things::Range& r : things_.changed()) sent += double(r.count);
    if (builds == 600) {
      REXLOG_INFO("event: Christmas boss: its things take the drawing thread {:.3f} ms a frame ({:.3f} at most): {} vertices, "
                  "{:.0f} of them new to the card, and {} of the effects", ms / builds, most, world_count, sent / builds,
                  things_.effects().size());
      ms = most = sent = 0, builds = 0;
    }
  }

  Constants& k = g_fx.k;
  k = Constants{};
  const SkyLight at = SkyLightUnderClouds(hour, weather);
  const float rad = 3.14159265f / 180.0f;
  const float el = at.sun_elevation * rad, az = (noon_azimuth - at.sun_turn) * rad;
  float to_sun[3] = {std::cos(el) * std::sin(az), std::sin(el), std::cos(el) * std::cos(az)};
  if (at.sun_elevation < -3.0f)
    for (float& v : to_sun) v = -v;
  for (int i = 0; i < 3; ++i) {
    k.to_sun[i] = to_sun[i];
    k.key[i] = std::isfinite(at.key[i]) ? std::clamp(at.key[i], 0.0f, 4.0f) : 1.0f;
    k.sky[i] = std::isfinite(at.sky[i]) ? std::clamp(at.sky[i], 0.0f, 4.0f) : 1.0f;
  }
  k.gain[0] = 1.8f, k.gain[1] = 0.9f, k.gain[2] = 2.0f;  // (as the decorations: christmas.cpp)
  k.gain[3] = float(std::fmod(now, 3600.0));
  k.boss[0] = s.at[0], k.boss[1] = s.at[1], k.boss[2] = s.at[2], k.boss[3] = s.yaw;
  k.pose[0] = s.lean[0], k.pose[1] = s.lean[1], k.pose[2] = std::clamp(s.squash, 0.2f, 1.5f);
  k.pose[3] = std::clamp(s.mouth, 0.0f, 1.0f);
  k.glow[0] = std::clamp(s.eyes, 0.0f, 2.0f), k.glow[1] = std::clamp(s.roots, 0.0f, 1.0f);
  k.glow[2] = std::clamp(s.hurt, 0.0f, 1.0f), k.glow[3] = s.rage ? 1.0f : 0.0f;
  k.arms[0] = s.arms[0], k.arms[1] = s.arms[1];
  // D426: its size, wetness, stage and a lightning flash; a stage's change and the storm.
  k.more[0] = std::clamp(s.scale, 0.2f, 4.0f), k.more[1] = std::clamp(s.wet, 0.0f, 1.0f);
  k.more[2] = float(s.stage), k.more[3] = std::clamp(s.flash, 0.0f, 1.0f);
  k.more2[0] = std::clamp(s.shift, 0.0f, 1.0f), k.more2[1] = std::clamp(s.storm, 0.0f, 1.0f);
  // (Kept for the effects' pass later this frame: the partitions and their depth test.)
  g_fx.frame = frame, g_fx.depth_func = t.depth_func;
  g_fx.count = std::min<uint32_t>(t.partition_count, uint32_t(t.partitions.size()));
  for (uint32_t p = 0; p < g_fx.count; ++p) g_fx.parts[p] = t.partitions[p];

  ITextureView* rtv = color_rtv;
  context->SetRenderTargets(1, &rtv, depth_dsv, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->SetPipelineState(pass->pso);
  IShaderResourceVariable* verts = pass->srb->GetVariableByName(SHADER_TYPE_VERTEX, "BossVerts");
  if (!verts) return false;
  const XmasPhotoViews photos = XmasPhotos(device);
  IShaderResourceVariable* photo_c = pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_xmas_c");
  IShaderResourceVariable* photo_n = pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_xmas_n");
  if (!photo_c || !photo_n || !photos.colour || !photos.normal) return false;
  photo_c->Set(photos.colour), photo_n->Set(photos.normal);
  for (uint32_t p = 0; p < t.partition_count && p < t.partitions.size(); ++p) {
    const TerrainFrame::Partition& part = t.partitions[p];
    std::memcpy(k.wvp, part.wvp, sizeof(k.wvp));
    if (!EyeOf(part.wvp, k.eye)) k.eye[0] = k.eye[1] = k.eye[2] = 0.0f;
    for (int i = 0; i < 3; ++i) k.ndc_scale[i] = part.ndc_scale[i], k.ndc_offset[i] = part.ndc_offset[i];
    void* mapped = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, mapped);
    if (!mapped) continue;
    std::memcpy(mapped, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
    context->SetViewports(1, &part.viewport, 0, 0);
    context->SetScissorRects(1, &part.scissor, 0, 0);
    if (s.tree) {  // (Santa's Air Raid draws no tree)
      verts->Set(tree_->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
      context->CommitShaderResources(pass->srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      context->Draw(DrawAttribs(tree_count_, DRAW_FLAG_VERIFY_ALL));
    }
    if (things) {
      verts->Set(world_.buffer->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
      context->CommitShaderResources(pass->srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      context->Draw(DrawAttribs(world_count, DRAW_FLAG_VERIFY_ALL));
    }
  }
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  static int said = 0;
  if (said < 3 && ++said) {
    REXLOG_INFO("event: Christmas boss: drawn in {} partitions ({} of the tree's vertices, {} of its things', "
                "{} of its effects')", t.partition_count, tree_count_, world_count, things_.effects().size());
  }
  return true;
}

bool XmasBossDraw::DrawFx(IRenderDevice* device, IDeviceContext* context, uint64_t frame, ITextureView* color_rtv,
                          ITextureView* depth_dsv) {
  if (!ready_ || frame != g_fx.frame || !things_.effects().size() || !g_fx.count || !device || !context || !color_rtv ||
      !depth_dsv)
    return false;
  // Tests (NXR_XMAS_FX_AB=2): the whole pass left out in every other 90 frames (the frame's own time compared).
  static const int ab_mode = [] {
    const char* v = std::getenv("NXR_XMAS_FX_AB");
    return v ? std::atoi(v) : 0;
  }();
  if (ab_mode == 2 && (frame / 90) % 2 == 1) return false;
  Pass* pass = GetPass(into(color_rtv, depth_dsv, g_fx.depth_func), true);
  if (!pass) return false;
  const Things::Range all{0, things_.effects().size()};
  if (!Upload(context, effects_, things_.effects(), &all, 1, "Christmas boss's effects")) return false;
  const uint32_t count = uint32_t(all.count);
  ITextureView* rtv = color_rtv;
  context->SetRenderTargets(1, &rtv, depth_dsv, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->SetPipelineState(pass->pso);
  IShaderResourceVariable* verts = pass->srb->GetVariableByName(SHADER_TYPE_VERTEX, "BossVerts");
  if (!verts) return false;
  // Tests (NXR_XMAS_FX_AB=1, with NXR_GPU_SECTIONS_TEST=90): the draws left out in every other 90 frames, all else
  // (the upload, the targets, the state) kept: the section's time with and without the effects' own work, side by
  // side in the same views (run b11: the section rose to 0.85 ms through stage 3 whatever was cut from it).
  static const bool ab = [] {
    const char* v = std::getenv("NXR_XMAS_FX_AB");
    return v && *v == '1';
  }();
  const bool leave_out = ab && (frame / 90) % 2 == 1;  // (=2: above, the whole pass)
  Constants k = g_fx.k;
  for (uint32_t p = 0; p < g_fx.count; ++p) {
    const TerrainFrame::Partition& part = g_fx.parts[p];
    std::memcpy(k.wvp, part.wvp, sizeof(k.wvp));
    if (!EyeOf(part.wvp, k.eye)) k.eye[0] = k.eye[1] = k.eye[2] = 0.0f;
    for (int i = 0; i < 3; ++i) k.ndc_scale[i] = part.ndc_scale[i], k.ndc_offset[i] = part.ndc_offset[i];
    void* mapped = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, mapped);
    if (!mapped) continue;
    std::memcpy(mapped, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
    context->SetViewports(1, &part.viewport, 0, 0);
    context->SetScissorRects(1, &part.scissor, 0, 0);
    verts->Set(effects_.buffer->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
    context->CommitShaderResources(pass->srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    if (!leave_out) context->Draw(DrawAttribs(count, DRAW_FLAG_VERIFY_ALL));
  }
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  static int said = 0;
  if (said < 2 && ++said)
    REXLOG_INFO("event: Christmas boss: its effects drawn over the sea ({} vertices, {} partitions)", count,
                g_fx.count);
  return true;
}

}  // namespace bf::render::event
