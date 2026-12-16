// SPDX-License-Identifier: MIT OR Apache-2.0
// Copyright (c) 2026 Bryan J. Amrein (ZALIAS™).
//
// NativeXRenderer - rings painted on the ground (D322; ground_rings.h).

#include "ground_rings.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <rex/logging.h>

#include <native_x_renderer/native_x_renderer.h>
#include "glsl.h"
#include "terrain.h"  // TerrainFrame
#include "sky.h"    // SkyLightUnderClouds

using namespace Diligent;

namespace native_x_renderer {

namespace {

constexpr int kSegments = 128;  // quads round a ring

std::mutex g_mutex;
std::array<GroundRing, kMaxGroundRings> g_rings;
uint32_t g_count = 0;
std::chrono::steady_clock::time_point g_set_at{};
std::atomic<int64_t> g_drawn_at{0};  // steady clock, milliseconds

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

struct Constants {
  float wvp[4][4];
  float ndc_scale[4], ndc_offset[4];
  float scale[4], offset[4], uv[4];
  float height[4];  // how the heightmap's view holds the guest's 16 bits (as grass.cpp), its size
  float light[4];   // the light on the ground facing up (rgb)
  float ring[kMaxGroundRings][4];    // centre, radius
  float style[kMaxGroundRings][4];   // half the stroke's width, the turn
  float colour[kMaxGroundRings][4];  // the paint's, alpha its strength
};

constexpr const char* kCommon = R"GLSL(
#version 450
layout(std140, set = 0, binding = 0) uniform RingConstants {
  vec4 k_wvp[4];
  vec4 k_ndc_scale, k_ndc_offset;
  vec4 k_scale, k_offset, k_uv;
  vec4 k_height;
  vec4 k_light;
  vec4 k_ring[4];
  vec4 k_style[4];
  vec4 k_colour[4];
};
)GLSL";

constexpr const char* kVS = R"GLSL(
layout(set = 0, binding = 2) uniform sampler2DArray g_height;
layout(location = 0) out vec2 v_at;  // the angle less the turn; across the stroke (-1 to 1 its edges, out to 1.25)
layout(location = 1) flat out int v_ring;
const int kSegments = 128;
float Texel(ivec2 p) {
  int n = max(int(k_height.y), 1);
  p = clamp(p, ivec2(0), ivec2(n - 1));
  float h = texelFetch(g_height, ivec3(p, 0), 0).r;
  if (k_height.x == 1.0) return float(packHalf2x16(vec2(h, 0.0)) & 0xFFFFu) / 65535.0;
  if (k_height.x == 2.0) {
    float b = round(h * 32767.0);
    return (b < 0.0 ? b + 65536.0 : b) / 65535.0;
  }
  return h;
}
float Height(vec2 xz) {
  vec2 g = (xz - k_offset.xz) / k_scale.xz;
  vec2 t = (g * k_uv.xy + k_uv.zw) * k_height.y - 0.5;
  ivec2 i = ivec2(floor(t));
  vec2 f = t - vec2(i);
  float a = mix(Texel(i), Texel(i + ivec2(1, 0)), f.x);
  float b = mix(Texel(i + ivec2(0, 1)), Texel(i + ivec2(1, 1)), f.x);
  return mix(a, b, f.y) * k_scale.y + k_offset.y;
}
void main() {
  int ring = gl_VertexIndex / (kSegments * 6);
  int q = (gl_VertexIndex / 6) % kSegments, c = gl_VertexIndex % 6;
  int along = (c == 1 || c == 2 || c == 4) ? 1 : 0;
  int side = (c == 2 || c == 4 || c == 5) ? 1 : 0;
  vec4 r = k_ring[ring], s = k_style[ring];
  float a = 6.2831853 * float(q + along) / float(kSegments);
  float across = side == 1 ? 1.25 : -1.25;
  float rr = max(r.w + across * s.x, 0.0);
  vec2 xz = r.xz + rr * vec2(cos(a), sin(a));
  float y = r.y;
  float h = Height(xz);
  if (!isnan(h) && !isinf(h) && abs(h - r.y) < 1.5) y = h;  // on the terrain; flat on a floor or a roof
  vec4 p = vec4(xz.x, y + 0.06, xz.y, 1.0);
  vec4 clip = vec4(dot(k_wvp[0], p), dot(k_wvp[1], p), dot(k_wvp[2], p), dot(k_wvp[3], p));
  clip.xyz = clip.xyz * k_ndc_scale.xyz + k_ndc_offset.xyz * clip.w;
  gl_Position = clip;
  v_at = vec2(a - s.y, across);
  v_ring = ring;
}
)GLSL";

// The dry brush: 14 dashes, each about 60 % of its slot, its ends moved a little by hand; four bristle bands across
// the stroke, each with its own trimmed ends and strength, tapered toward them as a brush lifts, its edge ragged;
// under them a faint dark bed, so white paint reads on pale sand. The paint lit as the ground facing up is (the sky's
// sun and ambient, as the Christmas snowmen), never darker than a quarter of its colour (a marker at night).
constexpr const char* kPS = R"GLSL(
layout(location = 0) in vec2 v_at;
layout(location = 1) flat in int v_ring;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 3) uniform sampler2D g_sceneDepth;
float Hash(float a, float b) { return fract(sin(a * 127.1 + b * 311.7) * 43758.5453); }
void main() {
  // Under what stands in front: the scene's depth (the game stores 0.1 / distance in every depth partition, D132, as
  // the grass reads it) nearer than this paint by over 0.35 m covers it. The tolerance lets the paint show through
  // the ground's own meshes laid a little over the terrain (the airfields' sand: run ctf26 drew it under them).
  float scene = 0.1 / max(texelFetch(g_sceneDepth, ivec2(gl_FragCoord.xy), 0).r, 1e-7);
  float here = 0.1 / max(gl_FragCoord.z, 1e-7);
  // D906: the cover's discard at the end: fwidth below needs the 2x2 group's every pixel still running (after a
  // discard, and inside a branch that differs between them, it is undefined: AMD, Intel and RADV speckle the dashes'
  // edges where the paint meets what stands in front).
  bool covered = scene < here - 0.35;
  const float kDashes = 14.0;
  float u = v_at.x / 6.2831853 * kDashes;
  float k = floor(u), t = u - k;
  float kk = mod(k, kDashes);
  float t0 = 0.08 + 0.08 * Hash(kk, 1.0), t1 = 0.68 + 0.08 * Hash(kk, 2.0);
  float along = (t - t0) / (t1 - t0);
  float across = v_at.y;
  float fa = fwidth(along) + 1e-5, fx = fwidth(across) + 1e-5;
  float e = min(1.0, min(along, 1.0 - along) * 6.0 + 0.25);
  float bed = smoothstep(-fa, fa, along) * smoothstep(-fa, fa, 1.0 - along) *
              (1.0 - smoothstep(1.24 * e - fx, 1.24 * e + fx, abs(across)));
  float b = (across + 1.0) * 2.0;
  float band = floor(b), f = b - band;
  float paint = 0.0;
  // (The band's widths worked out for every pixel, outside the branch: D906.)
  float band_c = clamp(band, 0.0, 3.0);
  float trim0 = 0.12 * Hash(kk, 10.0 + band_c), trim1 = 1.0 - 0.12 * Hash(kk, 20.0 + band_c);
  float w = (along - trim0) / (trim1 - trim0);
  float fw = fwidth(w) + 1e-5;
  float fb = fwidth(b) + 1e-5;
  if (band >= 0.0 && band <= 3.0) {
    float taper = clamp(min(w, 1.0 - w) * 5.0 + 0.2, 0.0, 1.0);
    float j = (Hash(kk * 31.0 + floor(along * 24.0), band) - 0.5) * 0.12;
    float half_w = 0.41 * taper;
    float d = abs(f - 0.41 - j);
    paint = (1.0 - smoothstep(half_w - fb, half_w + fb, d)) * smoothstep(0.0, fw, w) * smoothstep(0.0, fw, 1.0 - w) *
            (0.7 + 0.3 * Hash(kk, 30.0 + band));
  }
  vec4 c = k_colour[v_ring];
  vec3 lit = c.rgb * max(k_light.rgb, vec3(0.25));
  float pa = paint * c.a, ba = bed * c.a * 0.2;
  if (covered) discard;
  o_color = vec4(lit * pa, pa + (1.0 - pa) * ba);  // premultiplied
}
)GLSL";

RefCntAutoPtr<IShader> MakeShader(IRenderDevice* device, SHADER_TYPE type, const char* body, const char* name) {
  RefCntAutoPtr<IShader> shader;
  std::vector<uint32_t> spirv =
      CompileGlsl(type == SHADER_TYPE_VERTEX ? GlslStage::kVertex : GlslStage::kPixel, std::string(kCommon) + body, name);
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

// The rings handed in lately (none once the list is half a second old).
uint32_t Current(std::array<GroundRing, kMaxGroundRings>& out) {
  std::lock_guard lock(g_mutex);
  if (!g_count || std::chrono::steady_clock::now() - g_set_at > std::chrono::milliseconds(500)) return 0;
  out = g_rings;
  return g_count;
}

}  // namespace

void SetGroundRings(const GroundRing* rings, uint32_t count) {
  std::lock_guard lock(g_mutex);
  g_count = 0;
  for (uint32_t i = 0; rings && i < count && g_count < kMaxGroundRings; ++i) {
    const GroundRing& r = rings[i];
    if (!std::isfinite(r.centre[0]) || !std::isfinite(r.centre[1]) || !std::isfinite(r.centre[2]) ||
        !std::isfinite(r.radius) || !(r.radius > 0.0f) || !std::isfinite(r.turn))
      continue;
    g_rings[g_count++] = r;
  }
  g_set_at = std::chrono::steady_clock::now();
}

bool GroundRingsDrawn() { return NowMs() - g_drawn_at.load(std::memory_order_relaxed) < 250; }

bool GroundRings::Any() {
  std::array<GroundRing, kMaxGroundRings> rings;
  return Current(rings) > 0;
}

bool GroundRings::Start(IRenderDevice* device) {
  if (!tried_) {
    tried_ = true;
    device_ = device;
    vs_ = MakeShader(device, SHADER_TYPE_VERTEX, kVS, "NativeXRenderer ground rings VS");
    ps_ = MakeShader(device, SHADER_TYPE_PIXEL, kPS, "NativeXRenderer ground rings PS");
    BufferDesc desc;
    desc.Name = "NativeXRenderer ground rings constants";
    desc.Usage = USAGE_DYNAMIC;
    desc.BindFlags = BIND_UNIFORM_BUFFER;
    desc.CPUAccessFlags = CPU_ACCESS_WRITE;
    desc.Size = sizeof(Constants);
    device->CreateBuffer(desc, nullptr, &constants_);
    ready_ = vs_ && ps_ && constants_;
    if (!ready_) REXLOG_ERROR("[native_x_renderer] ground rings (D322): could not start (shaders or constants)");
  }
  return ready_;
}

GroundRings::Pass* GroundRings::GetPass(TEXTURE_FORMAT color, uint32_t samples) {
  const auto key = std::make_tuple(int(color), int(samples));
  auto it = passes_.find(key);
  if (it != passes_.end()) return it->second.srb ? &it->second : nullptr;
  Pass& pass = passes_[key];
  GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = "NativeXRenderer ground rings";
  info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
  info.GraphicsPipeline.NumRenderTargets = 1;
  info.GraphicsPipeline.RTVFormats[0] = color;
  info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;  // (the depth test made in the pixel shader, kPS)
  info.GraphicsPipeline.SmplDesc.Count = Uint8(std::max(samples, 1u));
  info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.RasterizerDesc.ScissorEnable = True;
  info.GraphicsPipeline.RasterizerDesc.DepthClipEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
  info.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable = False;
  RenderTargetBlendDesc& blend = info.GraphicsPipeline.BlendDesc.RenderTargets[0];
  blend.BlendEnable = True;
  blend.SrcBlend = BLEND_FACTOR_ONE, blend.DestBlend = BLEND_FACTOR_INV_SRC_ALPHA, blend.BlendOp = BLEND_OPERATION_ADD;
  blend.SrcBlendAlpha = BLEND_FACTOR_ZERO, blend.DestBlendAlpha = BLEND_FACTOR_ONE, blend.BlendOpAlpha = BLEND_OPERATION_ADD;
  blend.RenderTargetWriteMask = COLOR_MASK_RGB;  // (the target's alpha kept)
  info.pVS = vs_;
  info.pPS = ps_;
  ShaderResourceVariableDesc variables[] = {{SHADER_TYPE_VERTEX, "g_height", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "g_sceneDepth", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC}};
  SamplerDesc point;
  point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
  point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
  ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_VERTEX, "g_height", point}, {SHADER_TYPE_PIXEL, "g_sceneDepth", point}};
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
  info.PSODesc.ResourceLayout.Variables = variables;
  info.PSODesc.ResourceLayout.NumVariables = uint32_t(std::size(variables));
  info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = uint32_t(std::size(samplers));
  device_->CreateGraphicsPipelineState(info, &pass.pso);
  if (!pass.pso) {
    REXLOG_ERROR("[native_x_renderer] ground rings (D322): no pipeline for format {}", int(color));
    return nullptr;
  }
  for (SHADER_TYPE stage : {SHADER_TYPE_VERTEX, SHADER_TYPE_PIXEL})
    if (auto* v = pass.pso->GetStaticVariableByName(stage, "RingConstants")) v->Set(constants_);
  pass.pso->CreateShaderResourceBinding(&pass.srb, true);
  return pass.srb ? &pass : nullptr;
}

bool GroundRings::Draw(IRenderDevice* device, IDeviceContext* context, const TerrainFrame& t, double hour, float weather,
                       ITextureView* color_rtv, ITextureView* depth_srv) {
  if (!device || !context || !color_rtv || !depth_srv || !t.valid || !t.height || !t.partition_count) return false;
  std::array<GroundRing, kMaxGroundRings> rings;
  const uint32_t count = Current(rings);
  if (!count || !Start(device)) return false;
  ITexture* color = color_rtv->GetTexture();
  Pass* pass = GetPass(color_rtv->GetDesc().Format, color ? color->GetDesc().SampleCount : 1u);
  if (!pass) return false;

  Constants k{};
  std::memcpy(k.scale, t.scale, sizeof(k.scale));
  std::memcpy(k.offset, t.offset, sizeof(k.offset));
  std::memcpy(k.uv, t.uv, sizeof(k.uv));
  const TEXTURE_FORMAT f = t.height->GetDesc().Format;  // (as grass.cpp: a guest k_16 heightmap's 16 bits)
  k.height[0] = !t.height_unorm ? 0.0f : f == TEX_FORMAT_R16_FLOAT ? 1.0f : f == TEX_FORMAT_R16_SNORM ? 2.0f : 0.0f;
  k.height[1] = float(std::max(t.height_size, 1u));
  // The light on ground facing up, as the snowmen have it (christmas.cpp: the game lights its world about twice the
  // sky's own measure).
  const SkyLight at = SkyLightUnderClouds(hour, weather);
  const float sun = std::max(0.0f, std::sin(at.sun_elevation * 3.14159265f / 180.0f));
  for (int i = 0; i < 3; ++i) {
    const float key = std::isfinite(at.key[i]) ? std::clamp(at.key[i], 0.0f, 4.0f) : 1.0f;
    const float sky = std::isfinite(at.sky[i]) ? std::clamp(at.sky[i], 0.0f, 4.0f) : 1.0f;
    k.light[i] = key * sun * 1.8f + sky * 0.9f;
  }
  for (uint32_t i = 0; i < count; ++i) {
    const GroundRing& r = rings[i];
    k.ring[i][0] = r.centre[0], k.ring[i][1] = r.centre[1], k.ring[i][2] = r.centre[2], k.ring[i][3] = r.radius;
    k.style[i][0] = std::clamp(r.width, 0.02f, 2.0f) * 0.5f, k.style[i][1] = r.turn;
    for (int c = 0; c < 4; ++c) k.colour[i][c] = std::clamp(r.colour[c], 0.0f, 1.0f);
  }

  ITextureView* rtv = color_rtv;
  context->SetRenderTargets(1, &rtv, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->SetPipelineState(pass->pso);
  pass->srb->GetVariableByName(SHADER_TYPE_VERTEX, "g_height")->Set(t.height);
  pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "g_sceneDepth")->Set(depth_srv);
  for (uint32_t p = 0; p < t.partition_count && p < t.partitions.size(); ++p) {
    const TerrainFrame::Partition& part = t.partitions[p];
    std::memcpy(k.wvp, part.wvp, sizeof(k.wvp));
    for (int i = 0; i < 3; ++i) k.ndc_scale[i] = part.ndc_scale[i], k.ndc_offset[i] = part.ndc_offset[i];
    void* mapped = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, mapped);
    if (!mapped) continue;
    std::memcpy(mapped, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
    context->SetViewports(1, &part.viewport, 0, 0);
    context->SetScissorRects(1, &part.scissor, 0, 0);
    context->CommitShaderResources(pass->srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    DrawAttribs draw(count * kSegments * 6, DRAW_FLAG_VERIFY_ALL);
    context->Draw(draw);
  }
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  g_drawn_at.store(NowMs(), std::memory_order_relaxed);
  static bool said = false;
  if (!said) {
    said = true;
    REXLOG_INFO("[native_x_renderer] ground rings (D322): first drawn ({} ring(s), {} depth partition(s), light {:.2f} "
                "{:.2f} {:.2f})",
                count, t.partition_count, k.light[0], k.light[1], k.light[2]);
  }
  return true;
}

}  // namespace native_x_renderer
