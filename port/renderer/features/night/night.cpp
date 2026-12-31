// See night.h. NativeXRenderer 0.4.8.12's (night.h; MIT, Copyright (c) 2026 Gustavo Garcia).
#include "night.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>

#include "../weather/common.h"

namespace bf::render::weather {

using namespace gfx;

namespace {

constexpr auto kTransition = RESOURCE_STATE_TRANSITION_MODE_TRANSITION;
constexpr uint32_t kTiles = Night::kTilesX * Night::kTilesY;
constexpr uint32_t kSteps = 32;      // away from the eye,
constexpr float kStepLength = 2.5f;  // metres each (StepOf in shaders/night_ps.frag.glsl)

// shaders/night_common.glsl's block.
struct Constants {
  float night[4], flags[4], glow[4], to_ndc[4];
  float inverse[3][4];
  float inverse_t[4], eye[4], counts[4], glow2[4];
  float extra[4];
  float air[4], air2[4];
  uint32_t beams[4];
  uint32_t tiles[kTiles][4];
  uint32_t sprite_tiles[kTiles / 2][4];
  uint32_t air_tiles[kTiles][4];
  float lights[Night::kMaxLights * 3][4];
  float sprites[Night::kMaxSprites * 3][4];
  float air_lights[Night::kMaxLights][4];
  uint32_t light_steps[kSteps][4];
  uint32_t air_steps[kSteps][4];
};
static_assert(sizeof(Constants) == 16240);  // (16,384 is what every card takes)

void set_bit(uint32_t* mask, uint32_t i) { mask[i / 32] |= 1u << (i % 32); }

struct TileBox {
  int x0 = 0, x1 = int(Night::kTilesX) - 1, y0 = 0, y1 = int(Night::kTilesY) - 1;
};
// The tiles under a box of the picture, with a hundredth of it for the rounding of the pixels' own places; false when it
// is off the picture.
bool tiles_of(float u0, float v0, float u1, float v1, TileBox& out) {
  u0 -= 0.01f, v0 -= 0.01f, u1 += 0.01f, v1 += 0.01f;
  if (!(u1 >= 0.0f && v1 >= 0.0f && u0 <= 1.0f && v0 <= 1.0f)) return false;
  const auto tile = [](float at, uint32_t count) { return std::clamp(int(std::floor(at * float(count))), 0, int(count) - 1); };
  out = {tile(u0, Night::kTilesX), tile(u1, Night::kTilesX), tile(v0, Night::kTilesY), tile(v1, Night::kTilesY)};
  return true;
}

// Which lights reach which tiles: a pixel then adds only its own tile's. A light reaches what is within its range, and
// that shows inside its sphere's box on the picture; a sphere that reaches behind the eye is in every tile.
class LightTiles {
 public:
  explicit LightTiles(const NightFrame& f) : f_(f) {
    // The world to clip x, y and w: the inverse of f.inverse.
    const float(*a)[3] = f.inverse;
    const float det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) -
                      a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) +
                      a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    camera_ = f.camera && std::fabs(det) > 1e-20f && f.to_ndc[0] != 0.0f && f.to_ndc[1] != 0.0f;
    if (!camera_) return;
    const float inv = 1.0f / det;
    m_[0][0] = (a[1][1] * a[2][2] - a[1][2] * a[2][1]) * inv;
    m_[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) * inv;
    m_[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) * inv;
    m_[1][0] = (a[1][2] * a[2][0] - a[1][0] * a[2][2]) * inv;
    m_[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) * inv;
    m_[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) * inv;
    m_[2][0] = (a[1][0] * a[2][1] - a[1][1] * a[2][0]) * inv;
    m_[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) * inv;
    m_[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) * inv;
  }

  void place(const NightLight& l, float range, uint32_t (*into)[4], uint32_t i) const {
    TileBox box;
    float u0, v0, u1, v1;
    if (camera_ && range > 0.0f && (!sphere_box(l, range, u0, v0, u1, v1) || !tiles_of(u0, v0, u1, v1, box))) return;
    for (int y = box.y0; y <= box.y1; ++y) {
      for (int x = box.x0; x <= box.x1; ++x) set_bit(into[uint32_t(y) * Night::kTilesX + uint32_t(x)], i);
    }
  }

  // The steps away from the eye where the light reaches a surface, and those that its glow in the air stands in or before.
  void steps(const NightLight& l, float range, uint32_t (*surfaces)[4], uint32_t (*air)[4], uint32_t i) const {
    int first = 0, last = int(kSteps) - 1;
    if (camera_) {
      double w = f_.inverse_t[2], r2 = 0.0;
      for (int c = 0; c < 3; ++c) w += double(m_[2][c]) * l.position[c], r2 += double(m_[2][c]) * m_[2][c];
      const double r = std::sqrt(r2) * range * 1.001 + 0.01;
      const auto step = [](double at) { return int(std::clamp(at / kStepLength, -1.0, double(kSteps - 1))); };
      if (w + r < 0.0) return;
      first = std::max(step(w - r), 0), last = step(w + r);
    }
    for (int s = first; surfaces && s <= last; ++s) set_bit(surfaces[s], i);
    for (int s = first; air && s < int(kSteps); ++s) set_bit(air[s], i);
  }

 private:
  // The sphere's own box on the picture, false when all of it is behind the eye. Along each axis x / w over the ball
  // |p - L| <= r is at its extremes where the plane x - u w = 0 touches the ball: (A - u C)^2 = r^2 |a - u c|^2 (A, C: x
  // and w at the light; a, c: their rows), a quadratic in u. Its first coefficient C^2 - r^2 |c|^2 is above 0 when the
  // ball is all in front of the eye or all behind it. Below 0 the ball reaches from the one to the other: what is in
  // front begins at one of the two places and goes on without end, to the side where the ball stands beside the eye. With
  // no such place, the eye among them, it is everywhere.
  bool sphere_box(const NightLight& l, float range, float& u0, float& v0, float& u1, float& v1) const {
    constexpr double kFar = 1e6;
    const double at_light[3] = {l.position[0], l.position[1], l.position[2]}, r2 = double(range) * double(range);
    double row[3][3], at[3];
    for (int q = 0; q < 3; ++q) {
      at[q] = f_.inverse_t[q];
      for (int c = 0; c < 3; ++c) row[q][c] = m_[q][c], at[q] += m_[q][c] * at_light[c];
    }
    const auto dot = [&](int p, int q) { return row[p][0] * row[q][0] + row[p][1] * row[q][1] + row[p][2] * row[q][2]; };
    const double w = at[2], ww = dot(2, 2), qa = w * w - r2 * ww;
    if (w < 0.0 && qa > 0.0) return false;
    double lo[2], hi[2];
    for (int q = 0; q < 2; ++q) {
      const double qb = at[q] * w - r2 * dot(q, 2), qc = at[q] * at[q] - r2 * dot(q, q), inside = qb * qb - qa * qc;
      lo[q] = -kFar, hi[q] = kFar;
      if (std::fabs(qa) <= 1e-6 * w * w || inside < 0.0) continue;
      const double root = std::sqrt(inside), a = (qb - root) / qa, b = (qb + root) / qa;
      if (qa > 0.0) lo[q] = a, hi[q] = b;
      else if (at[q] * ww > w * dot(q, 2)) lo[q] = std::max(a, b);
      else hi[q] = std::min(a, b);
    }
    const float ua = float((lo[0] - f_.to_ndc[2]) / f_.to_ndc[0]), ub = float((hi[0] - f_.to_ndc[2]) / f_.to_ndc[0]);
    const float va = float((lo[1] - f_.to_ndc[3]) / f_.to_ndc[1]), vb = float((hi[1] - f_.to_ndc[3]) / f_.to_ndc[1]);
    u0 = std::min(ua, ub), u1 = std::max(ua, ub), v0 = std::min(va, vb), v1 = std::max(va, vb);
    return true;
  }

  const NightFrame& f_;
  bool camera_ = false;
  float m_[3][3] = {};
};

// A light without colour is a lamp by day: it lights nothing, so no tile is told of it.
bool dark(const float (&color)[3]) { return color[0] == 0.0f && color[1] == 0.0f && color[2] == 0.0f; }

void put_lights(const NightFrame& f, uint32_t count, Constants& k) {
  const LightTiles tiles(f);
  const bool air = k.air2[2] > 0.5f;
  for (uint32_t i = 0; i < count; ++i) {
    const NightLight& l = f.lights[i];
    if (dark(l.color)) continue;
    const float* d = l.direction;
    // A beacon's beam shows in the air across the whole picture.
    if (l.cos_outer >= 0.985f && l.range >= 150.0f && d[0] * d[0] + d[1] * d[1] + d[2] * d[2] >= 0.25f) set_bit(k.beams, i);
    tiles.place(l, l.range, k.tiles, i);
    tiles.steps(l, l.range, k.light_steps, nullptr, i);
    if (air) {
      const float reach = l.range * k.air2[3] * 1.001f;
      tiles.place(l, reach, k.air_tiles, i);
      tiles.steps(l, reach, nullptr, k.air_steps, i);
      float* const from_eye = k.air_lights[i];
      double away = 0.0;
      for (int c = 0; c < 3; ++c) from_eye[c] = l.position[c] - f.eye[c], away += double(from_eye[c]) * from_eye[c];
      from_eye[3] = float(away * (1.0 - 1e-6) - double(reach) * reach);
    }
    const bool spot = d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 0.5f;
    const float rows[3][4] = {{l.position[0], l.position[1], l.position[2], l.range},
                              {l.color[0], l.color[1], l.color[2], spot ? l.cos_outer : -2.0f},
                              {d[0], d[1], d[2], l.cos_inner}};
    std::memcpy(k.lights[i * 3], rows, sizeof(rows));
  }
}

void put_lamps(const NightFrame& f, uint32_t count, Constants& k) {
  for (uint32_t i = 0; i < count; ++i) {
    const NightSprite& p = f.sprites[i];
    if (dark(p.color)) continue;
    // The flare and the bulb in one number.
    const float both = 2.0f * std::round(255.0f * std::clamp(p.flare, 0.0f, 1.0f)) + std::clamp(p.bulb, 0.0f, 1.9f);
    const float rows[3][4] = {{p.uv[0], p.uv[1], p.radius[0], p.radius[1]},
                              {p.color[0], p.color[1], p.color[2], p.depth},
                              {p.world[0], p.world[1], p.world[2], both}};
    std::memcpy(k.sprites[i * 3], rows, sizeof(rows));
    const float rx = std::fabs(p.radius[0]), ry = std::fabs(p.radius[1]);
    TileBox box;
    if (!tiles_of(p.uv[0] - rx, p.uv[1] - ry, p.uv[0] + rx, p.uv[1] + ry, box)) continue;
    for (int y = box.y0; y <= box.y1; ++y) {
      for (int x = box.x0; x <= box.x1; ++x) {
        const uint32_t t = uint32_t(y) * Night::kTilesX + uint32_t(x);
        k.sprite_tiles[t / 2][(t % 2) * 2 + i / 32] |= 1u << (i % 32);
      }
    }
  }
}

void set(IShaderResourceBinding* binding, SHADER_TYPE stage, const char* name, IDeviceObject* object) {
  if (auto* v = binding->GetVariableByName(stage, name)) v->Set(object);
}

// A target drawn over, the whole of it or these areas.
void draw_over(IDeviceContext* context, ITextureView* target, uint32_t width, uint32_t height, IPipelineState* pipeline,
               IShaderResourceBinding* binding, const std::vector<Rect>* areas = nullptr) {
  context->SetRenderTargets(1, &target, nullptr, kTransition);
  const Viewport viewport(0.0f, 0.0f, float(width), float(height));
  context->SetViewports(1, &viewport, 0, 0);
  context->SetPipelineState(pipeline);
  context->CommitShaderResources(binding, kTransition);
  if (!areas) context->Draw(DrawAttribs(3, DRAW_FLAG_NONE));
  for (size_t i = 0; areas && i < areas->size(); ++i) {
    context->SetScissorRects(1, &(*areas)[i], width, height);
    context->Draw(DrawAttribs(3, DRAW_FLAG_NONE));
  }
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

// The areas of a picture that lamps can change, a pixel wider than their tiles: the tiles a light, its glow in the air or
// a lamp's own glow reaches, those beside each other in one, and rows alike in one. None: the picture stays as it is.
void lamp_areas(const Constants& k, uint32_t width, uint32_t height, std::vector<Rect>& out) {
  constexpr int kX = int(Night::kTilesX), kY = int(Night::kTilesY);
  const auto reached = [&](int x, int y) {
    const uint32_t t = uint32_t(y * kX + x);
    const uint32_t* const lamps = &k.sprite_tiles[t / 2][(t % 2) * 2];
    uint32_t any = lamps[0] | lamps[1];
    for (int word = 0; word < 3; ++word) any |= k.tiles[t][word] | k.air_tiles[t][word];
    return any != 0;
  };
  struct Tiles {
    int x0, x1, y0, y1;  // x1 and y1 behind the last
  };
  std::vector<Tiles> boxes;
  for (int y = 0; y < kY; ++y) {
    for (int x = 0; x < kX; ++x) {
      if (!reached(x, y)) continue;
      int end = x + 1;
      while (end < kX && reached(end, y)) ++end;
      const auto above = std::find_if(boxes.begin(), boxes.end(),
                                      [&](const Tiles& b) { return b.x0 == x && b.x1 == end && b.y1 == y; });
      if (above != boxes.end()) ++above->y1;
      else boxes.push_back({x, end, y, y + 1});
      x = end;
    }
  }
  out.clear();
  const auto at = [](int tile, int count, uint32_t size) { return int(int64_t(tile) * size / count); };
  for (const Tiles& b : boxes) {
    Rect r;
    r.left = std::max(at(b.x0, kX, width) - 1, 0), r.right = std::min(at(b.x1, kX, width) + 2, int(width));
    r.top = std::max(at(b.y0, kY, height) - 1, 0), r.bottom = std::min(at(b.y1, kY, height) + 2, int(height));
    out.push_back(r);
  }
}

// Whether a texel of the format holds what the pass gives back for a pixel that no light reaches: the same value. (In
// 16 bit float a value over 1 would come back as 1.)
bool keeps_values(TEXTURE_FORMAT format) {
  return format == TEX_FORMAT_RGBA8_UNORM || format == TEX_FORMAT_RGB10A2_UNORM;
}

SamplerDesc clamped(FILTER_TYPE filter) {
  SamplerDesc s;
  s.MinFilter = s.MagFilter = s.MipFilter = filter;
  s.AddressU = s.AddressV = s.AddressW = TEXTURE_ADDRESS_CLAMP;
  return s;
}

// Every texture by its texels but the effects' layer, whose mips are its halo.
template <SHADER_TYPE kStage>
void samplers(PipelineResourceLayoutDesc& layout) {
  static const ImmutableSamplerDesc kSamplers[] = {
      {kStage, "colorTex", clamped(FILTER_TYPE_POINT)},        {kStage, "depthTex", clamped(FILTER_TYPE_POINT)},
      {kStage, "worldDepthTex", clamped(FILTER_TYPE_POINT)},   {kStage, "glowTex", clamped(FILTER_TYPE_LINEAR)},
      {kStage, "effectLightsTex", clamped(FILTER_TYPE_POINT)}, {kStage, "spriteSeenTex", clamped(FILTER_TYPE_POINT)},
      {kStage, "layerTex", clamped(FILTER_TYPE_POINT)},        {kStage, "beforeTex", clamped(FILTER_TYPE_POINT)}};
  layout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
  layout.ImmutableSamplers = kSamplers;
  layout.NumImmutableSamplers = Uint32(std::size(kSamplers));
}

RefCntAutoPtr<ITexture> texture(IRenderDevice* device, const char* name, uint32_t width, uint32_t height,
                                TEXTURE_FORMAT format, BIND_FLAGS bind) {
  TextureDesc d;
  d.Name = name;
  d.Type = RESOURCE_DIM_TEX_2D;
  d.Width = width, d.Height = height;
  d.Format = format;
  d.BindFlags = bind;
  RefCntAutoPtr<ITexture> out;
  device->CreateTexture(d, nullptr, &out);
  return out;
}

}  // namespace

bool Night::make_constants(IRenderDevice* device) {
  if (constants_) return true;
  BufferDesc d;
  d.Name = "the night's constants";
  d.Size = sizeof(Constants);
  d.Usage = USAGE_DYNAMIC;
  d.BindFlags = BIND_UNIFORM_BUFFER;
  d.CPUAccessFlags = CPU_ACCESS_WRITE;
  device->CreateBuffer(d, nullptr, &constants_);
  return constants_ != nullptr;
}

Night::Pass* Night::pass_for(Pass& pass, IRenderDevice* device, const char* program, TEXTURE_FORMAT format) {
  if (pass.format != format) pass = Pass();
  if (pass.binding || pass.failed) return pass.binding ? &pass : nullptr;
  pass.format = format;
  pass.failed = true;
  const RefCntAutoPtr<IShader> vs = MakeShader(device, "night_vs"), ps = MakeShader(device, program);
  if (!vs || !ps) return nullptr;
  GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = program;
  samplers<SHADER_TYPE_PIXEL>(info.PSODesc.ResourceLayout);
  info.GraphicsPipeline.NumRenderTargets = 1;
  info.GraphicsPipeline.RTVFormats[0] = format;
  info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
  info.pVS = vs, info.pPS = ps;
  device->CreateGraphicsPipelineState(info, &pass.pipeline);
  if (pass.pipeline) pass.pipeline->CreateShaderResourceBinding(&pass.binding, true);
  if (!pass.binding) {
    fail("night: no pipeline for {} over a target of format {}", program, int(format));
    return nullptr;
  }
  set(pass.binding, SHADER_TYPE_PIXEL, "NightConstants", constants_);
  pass.failed = false;
  return &pass;
}

bool Night::copy_picture(IRenderDevice* device, IDeviceContext* context, ITexture* picture, const Rect* part) {
  const TextureDesc& d = picture->GetDesc();
  if (!copy_ || copy_->GetDesc().Width != d.Width || copy_->GetDesc().Height != d.Height || copy_->GetDesc().Format != d.Format) {
    copy_ = texture(device, "the night's picture", d.Width, d.Height, d.Format, BIND_SHADER_RESOURCE);
  }
  if (!copy_) return false;
  CopyTextureAttribs copy{picture, kTransition, copy_, kTransition};
  const Box box = part ? Box(uint32_t(part->left), uint32_t(part->right), uint32_t(part->top), uint32_t(part->bottom)) : Box();
  if (part) copy.pSrcBox = &box, copy.DstX = box.MinX, copy.DstY = box.MinY;
  context->CopyTexture(copy);
  return true;
}

// The effects' lights: the brightest places of a small mip of their layer, by a compute program.
bool Night::search_lights(IRenderDevice* device, IDeviceContext* context, const NightFrame& f, bool history) {
  if (!search_.binding) {
    if (search_.failed) return false;
    search_.failed = true;
    constexpr BIND_FLAGS kBind = BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS;
    effect_lights_ = texture(device, "the effects' lights", 4, 2, TEX_FORMAT_RGBA32_FLOAT, kBind);
    last_effect_lights_ = texture(device, "the effects' lights, last frame's", 4, 2, TEX_FORMAT_RGBA32_FLOAT, kBind);
    const RefCntAutoPtr<IShader> cs = MakeShader(device, "night_lights_cs");
    if (!effect_lights_ || !last_effect_lights_ || !cs) return false;
    ComputePipelineStateCreateInfo info;
    info.PSODesc.Name = "night_lights_cs";
    samplers<SHADER_TYPE_COMPUTE>(info.PSODesc.ResourceLayout);
    info.pCS = cs;
    device->CreateComputePipelineState(info, &search_.pipeline);
    if (search_.pipeline) search_.pipeline->CreateShaderResourceBinding(&search_.binding, true);
    if (!search_.binding) {
      fail("night: no pipeline for the effects' lights: they light nothing");
      return false;
    }
    set(search_.binding, SHADER_TYPE_COMPUTE, "NightConstants", constants_);
    search_.failed = false;
  }
  std::swap(effect_lights_, last_effect_lights_);
  const auto give = [&](const char* name, ITextureView* view) { set(search_.binding, SHADER_TYPE_COMPUTE, name, view); };
  give("glowTex", f.glow);
  give("depthTex", f.depth);
  give("worldDepthTex", f.world);
  give("effectLightsTex", history ? last_effect_lights_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr);
  give("effectLightsOut", effect_lights_->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
  context->SetPipelineState(search_.pipeline);
  context->CommitShaderResources(search_.binding, kTransition);
  context->DispatchCompute(DispatchComputeAttribs(1, 1, 1));
  searched_ = passes_;
  return true;
}

// How much of each lamp is seen, once for the frame: each lamp's glow asks for it over many pixels.
bool Night::see_lamps(IRenderDevice* device, IDeviceContext* context, const NightFrame& f, uint32_t sprites) {
  if (!lamps_seen_) {
    lamps_seen_ = texture(device, "the lamps seen", kMaxSprites, 1, TEX_FORMAT_RGBA32_FLOAT,
                          BIND_SHADER_RESOURCE | BIND_RENDER_TARGET);
  }
  Pass* const pass = lamps_seen_ ? pass_for(seen_, device, "night_seen_ps", TEX_FORMAT_RGBA32_FLOAT) : nullptr;
  if (!pass) return false;
  set(pass->binding, SHADER_TYPE_PIXEL, "depthTex", f.depth);
  set(pass->binding, SHADER_TYPE_PIXEL, "worldDepthTex", f.world);
  draw_over(context, lamps_seen_->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET), sprites, 1, pass->pipeline, pass->binding);
  return true;
}

bool Night::Apply(IRenderDevice* device, IDeviceContext* context, ITexture* picture, ITextureView* target,
                  const NightFrame& f, const NightSettings& s) {
  if (!device || !context || !picture || !target) return false;
  ++passes_;
  const uint32_t lights = f.camera && s.lamps > 0.0f ? std::min(f.light_count, kMaxLights) : 0;
  const uint32_t sprites = s.lamps > 0.0f ? std::min(f.sprite_count, kMaxSprites) : 0;
  const bool glow = f.glow && s.glow > 0.0f;
  if ((!lights && !sprites && !glow) || !make_constants(device)) return false;
  const TextureDesc& desc = picture->GetDesc();
  Pass* const pass = pass_for(picture_, device, "night_ps", desc.Format);
  if (!pass) return false;
  const bool history = searched_ && searched_ + 1 == passes_;
  const bool wants_seen = sprites > 0 && (s.bloom > 0.0f || s.flare > 0.0f);
  Constants k = {};
  k.night[0] = std::clamp(s.scene_gain, 1.0f, 64.0f);
  k.night[1] = std::clamp(s.bloom, 0.0f, 2.0f);
  k.night[2] = f.depth_uv[0], k.night[3] = f.depth_uv[1];
  k.flags[0] = f.depth ? 1.0f : 0.0f, k.flags[1] = f.world ? 1.0f : 0.0f;
  k.flags[2] = f.world_uv[0], k.flags[3] = f.world_uv[1];
  k.glow[0] = glow ? 1.0f : 0.0f, k.glow[1] = s.glow, k.glow[2] = f.glow_uv[0], k.glow[3] = f.glow_uv[1];
  std::memcpy(k.to_ndc, f.to_ndc, sizeof(k.to_ndc));
  for (int r = 0; r < 3; ++r) std::memcpy(k.inverse[r], f.inverse[r], sizeof(f.inverse[r]));
  for (int i = 0; i < 3; ++i) k.inverse_t[i] = f.inverse_t[i], k.eye[i] = f.eye[i];
  k.inverse_t[3] = f.camera ? 1.0f : 0.0f;
  k.eye[3] = s.lamps;
  k.counts[0] = float(lights), k.counts[1] = float(sprites);
  k.counts[2] = float(desc.Width) / float(std::max(1u, desc.Height));
  k.counts[3] = float(s.debug);
  k.extra[0] = history ? 1.0f : 0.0f;
  k.air[0] = std::max(s.air[0], 0.0f), k.air[1] = std::max(s.air[1], 1.0f);
  k.air[2] = std::max(s.air[2], 0.0f), k.air[3] = std::max(s.air[3], 1.0f);
  k.air2[0] = s.air[4], k.air2[1] = std::max(s.air[5], 0.0f);
  k.air2[2] = k.air[0] + k.air[2] + k.air2[1] > 1e-5f && s.air[6] > 0.01f ? 1.0f : 0.0f;
  k.air2[3] = std::clamp(s.air[6], 0.01f, 1.0f);
  k.glow2[3] = std::clamp(s.flare, 0.0f, 2.0f);
  const bool search = glow && f.camera;
  if (search) {
    // In the mip about 48 texels wide.
    const float width = float(f.glow->GetTexture()->GetDesc().Width);
    k.glow2[0] = std::max(0.0f, std::round(std::log2(std::max(width, 1.0f) / 48.0f)));
    k.glow2[1] = 1.1f * s.glow;
    k.glow2[2] = 1.0f;
  }
  put_lights(f, lights, k);
  put_lamps(f, sprites, k);
  // Lamps alone change the picture where they reach. The effects' own light, a beam, a flare and a test's look are
  // everywhere.
  const bool everywhere = s.whole || s.debug || glow || (sprites && s.flare > 0.0f) || !f.camera ||
                          (k.beams[0] | k.beams[1] | k.beams[2]) != 0 || !keeps_values(desc.Format);
  Rect around;
  if (!everywhere) {
    lamp_areas(k, desc.Width, desc.Height, areas_);
    if (areas_.empty()) return false;
    around = areas_[0];
    for (const Rect& a : areas_) {
      around.left = std::min(around.left, a.left), around.right = std::max(around.right, a.right);
      around.top = std::min(around.top, a.top), around.bottom = std::max(around.bottom, a.bottom);
    }
  }
  void* data = nullptr;
  context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
  if (!data) return false;
  std::memcpy(data, &k, sizeof(k));
  context->UnmapBuffer(constants_, MAP_WRITE);

  const bool searched = search && search_lights(device, context, f, history);
  const bool seen = wants_seen && see_lamps(device, context, f, sprites);
  if (!copy_picture(device, context, picture, everywhere ? nullptr : &around)) return false;
  const auto give = [&](const char* name, ITextureView* view) { set(pass->binding, SHADER_TYPE_PIXEL, name, view); };
  give("colorTex", copy_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  give("depthTex", f.depth);
  give("worldDepthTex", f.world);
  give("glowTex", glow ? f.glow : nullptr);
  give("effectLightsTex", searched ? effect_lights_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr);
  give("spriteSeenTex", seen ? lamps_seen_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE) : nullptr);
  const TextureDesc& out = target->GetTexture()->GetDesc();
  draw_over(context, target, out.Width, out.Height, pass->pipeline, pass->binding, everywhere ? nullptr : &areas_);
  return true;
}

bool Night::Subtract(IRenderDevice* device, IDeviceContext* context, ITextureView* layer, ITextureView* before,
                     ITextureView* target) {
  if (!device || !context || !layer || !target) return false;
  const TextureDesc& out = target->GetTexture()->GetDesc();
  Pass* const pass = pass_for(subtract_, device, "night_layer_ps", out.Format);
  if (!pass) return false;
  set(pass->binding, SHADER_TYPE_PIXEL, "layerTex", layer);
  set(pass->binding, SHADER_TYPE_PIXEL, "beforeTex", before);
  draw_over(context, target, out.Width, out.Height, pass->pipeline, pass->binding);
  return true;
}

}  // namespace bf::render::weather
