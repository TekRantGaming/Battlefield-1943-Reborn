// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer christmas_ice.cpp of 1943 Reborn 0.4.8.12 (MIT, LICENSE-NativeXRenderer beside
// this file), moved to our own GPU layer.
// NativeXRenderer - see christmas_ice.h (D602).

#include "ice.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "photos.h"

using namespace bf::render::gfx;

namespace bf::render::event {

namespace {

// The textures (data/christmas/ice: tools/xmas_frozen/textures.py); a neutral layer of each until they are read.
constexpr const char* kNames[] = {"ice_a", "ice_b", "drift"};
constexpr int kLayers = int(std::size(kNames));
constexpr PhotoFiles kFiles{"ice", kNames, kLayers, kLayers, 1024, "Wake Island Frozen's ice (D602)",
                            "the ice drawn plain", "Christmas ice textures", "Christmas ice normals"};

Photos& ice_photos() {
  static Photos all(kFiles);
  return all;
}

struct PhotoViews {
  ITextureView* colour = nullptr;
  ITextureView* normal = nullptr;
};

PhotoViews IcePhotos(IRenderDevice* device) {
  PhotoViews v;
  Photos& read = ice_photos();
  read.start(device);
  static const RefCntAutoPtr<ITexture> neutral_colour =
      make_array(device, 1, std::vector<Mips>(kLayers, Mips{{188, 188, 188, 60}}), true, "Christmas ice textures (none yet)");
  static const RefCntAutoPtr<ITexture> neutral_normal =
      make_array(device, 1, std::vector<Mips>(kLayers, Mips{{128, 128, 128, 255}}), false, "Christmas ice normals (none yet)");
  ITexture* const c = read.there() ? read.colours() : neutral_colour.RawPtr();
  ITexture* const n = read.there() ? read.normals() : neutral_normal.RawPtr();
  if (c && n) v.colour = c->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE), v.normal = n->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  return v;
}

// ---------------------------------------------------------------------------------------------------------------
// The shaders.
struct Constants {
  float wvp[4][4];
  float ndc_scale[4], ndc_offset[4];
  float field[4];  // uv = (xz - field.xy) * field.zw
  float ice[4];    // x the top, y seconds, z 1: the blocker map's cover, w 1: the shadow map is read
  float eye[4];
  float to_sun[4], key[4], sky[4], gain[4];
  float cover[9][4];  // the shadow map's three cascades, three rows each
};

constexpr float kTopOver = 0.04f;    // metres the top is drawn over the raised ground (no fight with it)
constexpr float kSideDown = 0.8f;    // the open sea's side: from the top to this far under it
constexpr float kSideIn = 0.15f;     // ...this far in from the field's edge (the top overhangs it a little)

// Its programs are shaders/xmas_ice_*.glsl. The cover (xmas_ice_cover_ps) stands COVER_OVER 1.95 m over the top (the fog
// pass's SNOW_BURY 1.5, its look 0.3 up), over the ice but a ragged band along its shores (where the snow lies: the
// drifts), narrower along the open sea.

// The eye: where the view's x, y and w rows are all 0 (clip = row . (p, 1)).
bool EyeOf(const float m[4][4], float eye[3]) {
  const double a[3][3] = {{m[0][0], m[0][1], m[0][2]}, {m[1][0], m[1][1], m[1][2]}, {m[3][0], m[3][1], m[3][2]}};
  const double b[3] = {-m[0][3], -m[1][3], -m[3][3]};
  const double det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                     a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
  if (!(std::abs(det) > 1e-18)) return false;
  for (int k = 0; k < 3; ++k) {
    double c[3][3];
    std::memcpy(c, a, sizeof(c));
    for (int r = 0; r < 3; ++r) c[r][k] = b[r];
    const double dk = c[0][0] * (c[1][1] * c[2][2] - c[1][2] * c[2][1]) - c[0][1] * (c[1][0] * c[2][2] - c[1][2] * c[2][0]) +
                      c[0][2] * (c[1][0] * c[2][1] - c[1][1] * c[2][0]);
    eye[k] = float(dk / det);
  }
  return std::isfinite(eye[0]) && std::isfinite(eye[1]) && std::isfinite(eye[2]);
}

double Seconds() {
  static const auto from = std::chrono::steady_clock::now();
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - from).count();
}

}  // namespace

void IcePhotosAhead(IRenderDevice* device) { ice_photos().start(device); }

bool ChristmasIce::Start(IRenderDevice* device) {
  if (!tried_) {
    tried_ = true;
    device_ = device;
    vs_ = weather::MakeShader(device, "xmas_ice_vs");
    ps_ = weather::MakeShader(device, "xmas_ice_ps");
    cover_ps_ = weather::MakeShader(device, "xmas_ice_cover_ps");
    BufferDesc desc;
    desc.Name = "Christmas ice constants";
    desc.Usage = USAGE_DYNAMIC;
    desc.BindFlags = BIND_UNIFORM_BUFFER;
    desc.CPUAccessFlags = CPU_ACCESS_WRITE;
    desc.Size = sizeof(Constants);
    device->CreateBuffer(desc, nullptr, &constants_);
    ready_ = vs_ && ps_ && cover_ps_ && constants_;
    if (!ready_) REXLOG_ERROR("event: Wake Island Frozen's ice (D602): could not start (shaders or constants)");
  }
  return ready_;
}

// The field as a texture, and the meshes: the top's tiles (8 m, where the ice comes within 2 m) and the open sea's
// side (the field's edge found by marching squares in the cells near the open sea, each piece a face down from the top).
bool ChristmasIce::Update(IRenderDevice* device) {
  if (api::set_versions().frozen_ice == version_) return field_ && mesh_;
  version_ = api::set_versions().frozen_ice;
  const api::FrozenIce given = api::frozen_ice();
  const std::vector<uint8_t>& bytes = given.bytes;
  const uint32_t w = given.width, h = given.height;
  const float x0 = given.x0, z0 = given.z0, cell = given.cell, top = given.top;
  field_.Release(), mesh_.Release();
  top_vertices_ = side_vertices_ = 0;
  if (bytes.empty()) return false;
  TextureDesc desc;
  desc.Name = "Christmas ice field";
  desc.Type = RESOURCE_DIM_TEX_2D;
  desc.Width = w, desc.Height = h;
  desc.Format = TEX_FORMAT_RG8_UNORM;
  desc.Usage = USAGE_IMMUTABLE;
  desc.BindFlags = BIND_SHADER_RESOURCE;
  TextureSubResData sub{bytes.data(), uint64_t(w) * 2};
  TextureData init{&sub, 1};
  device->CreateTexture(desc, &init, &field_);
  if (!field_) {
    REXLOG_ERROR("event: Wake Island Frozen's ice (D602): its field ({} x {}) could not be made a texture", w, h);
    return false;
  }
  field_info_[0] = x0 - 0.5f * cell, field_info_[1] = z0 - 0.5f * cell;
  field_info_[2] = 1.0f / (float(w) * cell), field_info_[3] = 1.0f / (float(h) * cell);
  top_ = top;
  auto sdf = [&](uint32_t i, uint32_t j) { return (float(bytes[(size_t(j) * w + i) * 2]) - 128.0f) / 8.0f; };
  auto open = [&](uint32_t i, uint32_t j) { return bytes[(size_t(j) * w + i) * 2 + 1]; };
  std::vector<float> all;
  auto vert = [&](float x, float y, float z, float kind, float nx, float nz, float v) {
    const float q[8] = {x, y, z, kind, nx, nz, v, 0.0f};
    all.insert(all.end(), q, q + 8);
  };
  const uint32_t tile = std::max(1u, uint32_t(std::lround(8.0f / cell)));
  const float y = top + kTopOver;
  for (uint32_t tj = 0; tj < h; tj += tile)
    for (uint32_t ti = 0; ti < w; ti += tile) {
      const uint32_t i1 = std::min(ti + tile, w - 1), j1 = std::min(tj + tile, h - 1);
      bool close = false;
      for (uint32_t j = tj; j <= j1 && !close; ++j)
        for (uint32_t i = ti; i <= i1 && !close; ++i) close = sdf(i, j) > -2.0f;
      if (!close) continue;
      const float ax = x0 + float(ti) * cell, az = z0 + float(tj) * cell, bx = x0 + float(i1) * cell,
                  bz = z0 + float(j1) * cell;
      vert(ax, y, az, 0, 0, 0, 0), vert(bx, y, az, 0, 0, 0, 0), vert(bx, y, bz, 0, 0, 0, 0);
      vert(ax, y, az, 0, 0, 0, 0), vert(bx, y, bz, 0, 0, 0, 0), vert(ax, y, bz, 0, 0, 0, 0);
    }
  top_vertices_ = uint32_t(all.size() / 8);
  float side_metres = 0.0f;
  for (uint32_t j = 0; j + 1 < h; ++j)
    for (uint32_t i = 0; i + 1 < w; ++i) {
      if (std::max(std::max(open(i, j), open(i + 1, j)), std::max(open(i, j + 1), open(i + 1, j + 1))) < 205) continue;
      const float s[4] = {sdf(i, j), sdf(i + 1, j), sdf(i + 1, j + 1), sdf(i, j + 1)};  // round the cell
      const float px[4] = {0, 1, 1, 0}, pz[4] = {0, 0, 1, 1};
      float cx[4], cz[4];
      int n = 0;
      for (int e = 0; e < 4; ++e) {
        const int a = e, b = (e + 1) % 4;
        if ((s[a] > 0.0f) == (s[b] > 0.0f)) continue;
        const float t = s[a] / (s[a] - s[b]);
        cx[n] = px[a] + t * (px[b] - px[a]), cz[n] = pz[a] + t * (pz[b] - pz[a]);
        ++n;
      }
      if (n < 2) continue;
      // The way out of the ice here: down the field's slope.
      float gx = 0.5f * (s[1] - s[0] + s[2] - s[3]), gz = 0.5f * (s[3] - s[0] + s[2] - s[1]);
      const float gl = std::sqrt(gx * gx + gz * gz);
      if (gl < 1e-5f) continue;
      const float ox = -gx / gl, oz = -gz / gl;
      for (int k = 0; k + 1 < n; k += 2) {  // (a saddle's two pieces as found: rare, and a face either way)
        const float ax = x0 + (float(i) + cx[k]) * cell - ox * kSideIn, az = z0 + (float(j) + cz[k]) * cell - oz * kSideIn;
        const float bx = x0 + (float(i) + cx[k + 1]) * cell - ox * kSideIn,
                    bz = z0 + (float(j) + cz[k + 1]) * cell - oz * kSideIn;
        const float lo = top - kSideDown;
        vert(ax, y, az, 1, ox, oz, 0), vert(bx, y, bz, 1, ox, oz, 0), vert(bx, lo, bz, 1, ox, oz, 1);
        vert(ax, y, az, 1, ox, oz, 0), vert(bx, lo, bz, 1, ox, oz, 1), vert(ax, lo, az, 1, ox, oz, 1);
        side_metres += std::hypot(bx - ax, bz - az);
      }
    }
  side_vertices_ = uint32_t(all.size() / 8) - top_vertices_;
  if (!all.empty()) {
    BufferDesc b;
    b.Name = "Christmas ice mesh";
    b.Usage = USAGE_IMMUTABLE;
    b.BindFlags = BIND_SHADER_RESOURCE;
    b.Mode = BUFFER_MODE_STRUCTURED;
    b.ElementByteStride = 16;
    b.Size = all.size() * sizeof(float);
    BufferData data(all.data(), b.Size);
    device->CreateBuffer(b, &data, &mesh_);
  }
  if (!mesh_) top_vertices_ = side_vertices_ = 0;
  REXLOG_INFO("event: Wake Island Frozen's ice (D602): {} tiles of its top, {:.0f} m of its side along the "
              "open sea ({} vertices)",
              top_vertices_ / 6, side_metres, top_vertices_ + side_vertices_);
  return field_ && mesh_;
}

void ChristmasIce::Ahead(IRenderDevice* device, const Into& scene, Recipes& recipes) {
  if (!Start(device)) return;
  const Described add = [&](const GraphicsPipelineStateCreateInfo& info) { recipes.push_back(IRenderDevice::recipe(info)); };
  Describe(scene, false, add);
  Describe({TEX_FORMAT_R8_UNORM, TEX_FORMAT_D32_FLOAT, uint8_t(COMPARISON_FUNC_GREATER), 1u}, true, add);
}

void ChristmasIce::Describe(const Into& into, bool cover, const Described& use) {
  GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = cover ? "Christmas ice cover" : "Christmas ice";
  info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
  info.GraphicsPipeline.NumRenderTargets = 1;
  info.GraphicsPipeline.RTVFormats[0] = into.color;
  info.GraphicsPipeline.DSVFormat = into.depth;
  info.GraphicsPipeline.SmplDesc.Count = into.samples;
  info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.RasterizerDesc.DepthClipEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthFunc = COMPARISON_FUNCTION(into.depth_func);
  info.GraphicsPipeline.BlendDesc.RenderTargets[0].RenderTargetWriteMask = COLOR_MASK_RGB;
  info.pVS = vs_;
  info.pPS = cover ? cover_ps_ : ps_;
  ShaderResourceVariableDesc variables[] = {{SHADER_TYPE_VERTEX, "IceVerts", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "g_field", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "t_ice_c", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "t_ice_n", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "t_cover", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC}};
  SamplerDesc linear;
  linear.MinFilter = linear.MagFilter = linear.MipFilter = FILTER_TYPE_LINEAR;
  linear.AddressU = linear.AddressV = linear.AddressW = TEXTURE_ADDRESS_CLAMP;
  SamplerDesc photo;
  photo.MinFilter = photo.MagFilter = photo.MipFilter = FILTER_TYPE_ANISOTROPIC;
  photo.MaxAnisotropy = 8;
  photo.AddressU = photo.AddressV = photo.AddressW = TEXTURE_ADDRESS_WRAP;
  SamplerDesc point;
  point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
  point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
  ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "g_field", linear},
                                     {SHADER_TYPE_PIXEL, "t_ice_c", photo},
                                     {SHADER_TYPE_PIXEL, "t_ice_n", photo},
                                     {SHADER_TYPE_PIXEL, "t_cover", point}};
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
  info.PSODesc.ResourceLayout.Variables = variables;
  info.PSODesc.ResourceLayout.NumVariables = cover ? 2u : uint32_t(std::size(variables));
  info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = cover ? 1u : uint32_t(std::size(samplers));
  use(info);
}

ChristmasIce::Pass* ChristmasIce::GetPass(const Into& into, bool cover) {
  const auto [at, first] = passes_.try_emplace({into, cover});
  Pass& pass = at->second;
  if (!first) return pass.srb ? &pass : nullptr;
  Describe(into, cover, [&](const GraphicsPipelineStateCreateInfo& info) { device_->CreateGraphicsPipelineState(info, &pass.pso); });
  if (!pass.pso) {
    REXLOG_ERROR("event: Wake Island Frozen's ice (D602): no pipeline for formats {} {}", int(into.color), int(into.depth));
    return nullptr;
  }
  for (SHADER_TYPE stage : {SHADER_TYPE_VERTEX, SHADER_TYPE_PIXEL})
    if (auto* v = pass.pso->GetStaticVariableByName(stage, "IceConstants")) v->Set(constants_);
  pass.pso->CreateShaderResourceBinding(&pass.srb, true);
  return pass.srb ? &pass : nullptr;
}

bool ChristmasIce::Draw(IRenderDevice* device, IDeviceContext* context, const TerrainFrame& view, double hour,
                        float weather, float noon_azimuth, ITextureView* shadow, const float cascades[3][3][4],
                        ITextureView* color_rtv, ITextureView* depth_dsv) {
  if (!api::frozen_ice_set() || !device || !context || !color_rtv || !depth_dsv || !view.valid || !view.partition_count) return false;
  if (!Start(device) || !Update(device) || !top_vertices_) return false;
  const PhotoViews photos = IcePhotos(device);
  if (!photos.colour || !photos.normal) return false;
  // (Without a shadow map this frame, a stand-in that is never read: k_ice.w 0.)
  static RefCntAutoPtr<ITexture> no_shadow;
  if (!no_shadow) {
    TextureDesc d;
    d.Name = "Christmas ice: no shadow map";
    d.Type = RESOURCE_DIM_TEX_2D_ARRAY;
    d.Width = d.Height = 1;
    d.ArraySize = 3;
    d.Format = TEX_FORMAT_R32_FLOAT;
    d.Usage = USAGE_IMMUTABLE;
    d.BindFlags = BIND_SHADER_RESOURCE;
    const float one = 1.0f;
    TextureSubResData s[3] = {{&one, 4}, {&one, 4}, {&one, 4}};
    TextureData init{s, 3};
    device->CreateTexture(d, &init, &no_shadow);
    if (!no_shadow) return false;
  }
  Pass* pass = GetPass(into(color_rtv, depth_dsv, view.depth_func));
  if (!pass) return false;
  Constants k{};
  std::memcpy(k.field, field_info_, sizeof(k.field));
  k.ice[0] = top_, k.ice[1] = float(std::fmod(Seconds(), 3600.0)), k.ice[2] = 0.0f;
  k.ice[3] = shadow && cascades ? 1.0f : 0.0f;
  if (cascades) std::memcpy(k.cover, cascades, sizeof(k.cover));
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
  k.gain[0] = 1.8f, k.gain[1] = 0.9f;  // (the game's world lit twice the sky's measure: christmas.cpp's)
  ITextureView* rtv = color_rtv;
  context->SetRenderTargets(1, &rtv, depth_dsv, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->SetPipelineState(pass->pso);
  pass->srb->GetVariableByName(SHADER_TYPE_VERTEX, "IceVerts")->Set(mesh_->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
  pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "g_field")->Set(field_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_ice_c")->Set(photos.colour);
  pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_ice_n")->Set(photos.normal);
  pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_cover")
      ->Set(shadow && cascades ? shadow : no_shadow->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  bool drawn = false;
  for (uint32_t p = 0; p < view.partition_count && p < view.partitions.size(); ++p) {
    const TerrainFrame::Partition& part = view.partitions[p];
    if (part.only_model >= 0) continue;
    std::memcpy(k.wvp, part.wvp, sizeof(k.wvp));
    if (!EyeOf(part.wvp, k.eye)) continue;
    for (int i = 0; i < 3; ++i) k.ndc_scale[i] = part.ndc_scale[i], k.ndc_offset[i] = part.ndc_offset[i];
    void* mapped = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, mapped);
    if (!mapped) continue;
    std::memcpy(mapped, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
    context->SetViewports(1, &part.viewport, 0, 0);
    context->SetScissorRects(1, &part.scissor, 0, 0);
    context->CommitShaderResources(pass->srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    DrawAttribs draw(top_vertices_ + side_vertices_, DRAW_FLAG_VERIFY_ALL);
    context->Draw(draw);
    drawn = true;
  }
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  return drawn;
}

bool ChristmasIce::DrawCover(IRenderDevice* device, IDeviceContext* context, ITextureView* color_rtv,
                             ITextureView* depth_dsv, const double to_map[16], uint32_t size) {
  if (!api::frozen_ice_set() || !device || !context || !color_rtv || !depth_dsv || !to_map || !size) return false;
  if (!Start(device) || !Update(device) || !top_vertices_) return false;
  // (The blocker map keeps the highest: its depth test GREATER, D304.)
  Pass* pass = GetPass(into(color_rtv, depth_dsv, uint8_t(COMPARISON_FUNC_GREATER)), true);
  if (!pass) return false;
  Constants k{};
  std::memcpy(k.field, field_info_, sizeof(k.field));
  k.ice[0] = top_, k.ice[2] = 1.0f;
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) k.wvp[r][c] = float(to_map[r * 4 + c]);
  k.ndc_scale[0] = k.ndc_scale[1] = k.ndc_scale[2] = 1.0f;
  void* mapped = nullptr;
  context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, mapped);
  if (!mapped) return false;
  std::memcpy(mapped, &k, sizeof(k));
  context->UnmapBuffer(constants_, MAP_WRITE);
  ITextureView* rtv = color_rtv;
  context->SetRenderTargets(1, &rtv, depth_dsv, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->SetPipelineState(pass->pso);
  pass->srb->GetVariableByName(SHADER_TYPE_VERTEX, "IceVerts")->Set(mesh_->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
  pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "g_field")->Set(field_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  Viewport viewport(0.0f, 0.0f, float(size), float(size));
  viewport.MinDepth = 0.0f, viewport.MaxDepth = 1.0f;
  const Rect scissor{0, 0, int32_t(size), int32_t(size)};
  context->SetViewports(1, &viewport, 0, 0);
  context->SetScissorRects(1, &scissor, 0, 0);
  context->CommitShaderResources(pass->srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs draw(top_vertices_, DRAW_FLAG_VERIFY_ALL);  // (the top's tiles only)
  context->Draw(draw);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  return true;
}

}  // namespace bf::render::event
