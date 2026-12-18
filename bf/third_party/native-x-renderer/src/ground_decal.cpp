// NativeXRenderer - see ground_decal.h.
#include "ground_decal.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

#include <fmt/format.h>
#include <rex/logging.h>

#include <native_x_renderer/native_x_renderer.h>
#include "glsl.h"
#include "sky.h"      // SkyLightUnderClouds
#include "terrain.h"  // TerrainFrame
#include "Sampler.h"

using namespace Diligent;

namespace native_x_renderer {

namespace {

// The game's drawing (SetGroundDecal).
struct Given {
  std::mutex mutex;
  std::vector<float> vertices;  // x, y, z, u, v
  std::vector<uint8_t> rgba;
  uint32_t width = 0, height = 0;
  float right[2] = {}, up[2] = {}, fade[2] = {};
  uint64_t version = 0;
  std::atomic<bool> set{false};
} g_given;

constexpr float kOverGround = 0.04f;  // metres over the terrain's drawn ground (as the ice's top over its ground)

struct Constants {
  float wvp[4][4];
  float ndc_scale[4], ndc_offset[4];
  float axes[4];  // the texture's u in the world (x, z), then its up (-v)
  float info[4];  // x, y: the fade's distances; w 1: the shadow map is read
  float eye[4];
  float to_sun[4], key[4], sky[4], gain[4];
  float cover[9][4];  // the shadow map's three cascades, three rows each
  // The terrain's heightmap as its draws read it (TerrainFrame; christmas.cpp's Height): the mesh laid on the ground the
  // game draws, not on the heights it was given (the game's own terrain lies up to 0.6 m above its heightfield file
  // there, run sand6); w 1: read.
  float tscale[4], toffset[4], tuv[4], theight[4];
};

constexpr const char* kCommon = R"GLSL(
#version 450
layout(std140, set = 0, binding = 0) uniform DecalConstants {
  vec4 k_wvp[4];
  vec4 k_ndc_scale, k_ndc_offset;
  vec4 k_axes, k_info, k_eye;
  vec4 k_sun, k_key, k_sky, k_gain;
  vec4 k_cover[9];
  vec4 k_tscale, k_toffset, k_tuv, k_theight;
};
)GLSL";

constexpr const char* kVS = R"GLSL(
layout(std430, set = 0, binding = 1) readonly buffer DecalVerts { vec4 g_v[]; };
layout(set = 0, binding = 4) uniform sampler2DArray g_height;
layout(location = 0) out vec3 v_w;
layout(location = 1) out vec2 v_uv;
float Texel(ivec2 p) {
  int n = max(int(k_theight.y), 1);
  p = clamp(p, ivec2(0), ivec2(n - 1));
  float h = texelFetch(g_height, ivec3(p, 0), 0).r;
  if (k_theight.x == 1.0) return float(packHalf2x16(vec2(h, 0.0)) & 0xFFFFu) / 65535.0;
  if (k_theight.x == 2.0) {
    float b = round(h * 32767.0);
    return (b < 0.0 ? b + 65536.0 : b) / 65535.0;
  }
  return h;
}
float Height(vec2 xz) {
  vec2 g = (xz - k_toffset.xz) / k_tscale.xz;
  vec2 t = (g * k_tuv.xy + k_tuv.zw) * k_theight.y - 0.5;
  ivec2 i = ivec2(floor(t));
  vec2 f = t - vec2(i);
  float a = mix(Texel(i), Texel(i + ivec2(1, 0)), f.x);
  float b = mix(Texel(i + ivec2(0, 1)), Texel(i + ivec2(1, 1)), f.x);
  return mix(a, b, f.y) * k_tscale.y + k_toffset.y;
}
void main() {
  vec4 a = g_v[gl_VertexIndex * 2], b = g_v[gl_VertexIndex * 2 + 1];
  if (k_theight.w > 0.5) a.y = Height(a.xz) + a.w;  // (a.w: how far over the ground)
  vec4 q = vec4(a.xyz, 1.0);
  vec4 clip = vec4(dot(k_wvp[0], q), dot(k_wvp[1], q), dot(k_wvp[2], q), dot(k_wvp[3], q));
  clip.xyz = clip.xyz * k_ndc_scale.xyz + k_ndc_offset.xyz * clip.w;
  gl_Position = clip;
  v_w = a.xyz;
  v_uv = b.xy;
}
)GLSL";

constexpr const char* kPS = R"GLSL(
layout(set = 0, binding = 2) uniform sampler2D t_decal;
layout(set = 0, binding = 3) uniform sampler2DArray t_cover;
layout(location = 0) in vec3 v_w;
layout(location = 1) in vec2 v_uv;
layout(location = 0) out vec4 o_color;
// 1 where nothing stands between p and the sun in the game's shadow map (christmas_ice.cpp's, the snow cover's D302).
float Sunlit(vec3 p) {
  if (k_info.w < 0.5) return 1.0;
  for (int i = 0; i < 3; ++i) {
    vec4 rx = k_cover[i * 3], ry = k_cover[i * 3 + 1], rz = k_cover[i * 3 + 2];
    vec2 at = vec2(dot(rx.xyz, p) + rx.w, dot(ry.xyz, p) + ry.w);
    if (abs(at.x) < 0.48 && abs(at.y) < 0.48) {
      float stored = textureLod(t_cover, vec3(at + 0.5, float(i)), 0.0).r;
      float len = max(length(rz.xyz), 1e-6);
      return dot(rz.xyz, p) + rz.w <= stored + 0.25 * len ? 1.0 : 0.0;
    }
  }
  return 1.0;
}
void main() {
  vec4 t = texture(t_decal, v_uv);
  if (k_info.z > 0.5) { o_color = vec4(1.0, 0.25, 0.25, 1.0); return; }  // (NXR_GROUND_DECAL_TINT: where it lies)
  float dist = length(k_eye.xyz - v_w);
  float a = t.a * (1.0 - smoothstep(k_info.x, k_info.y, dist));
  if (a < 0.004) discard;
  // The drawn surface's normal: the texture's along u (the world's k_axes.xy) and along v (down: minus k_axes.zw).
  vec2 s = t.rg * 2.0 - 1.0;
  vec3 n = normalize(vec3(k_axes.x * s.x - k_axes.z * s.y, sqrt(max(1.0 - dot(s, s), 0.0)), k_axes.y * s.x - k_axes.w * s.y));
  vec3 L = normalize(k_sun.xyz);
  float lit = Sunlit(v_w + vec3(0.0, 0.3, 0.0));
  vec3 key = k_key.rgb * (k_gain.x * lit);
  vec3 sky = k_sky.rgb * k_gain.y;
  vec3 flat_ground = sky + key * max(L.y, 0.0);
  vec3 here = sky * (0.6 + 0.4 * n.y) + key * max(dot(n, L), 0.0);
  vec3 ratio = clamp(here / max(flat_ground, vec3(1e-3)), 0.0, 1.6) * t.b;
  o_color = vec4(mix(vec3(1.0), ratio, a) * 0.5, 1.0);  // (2x multiply: 0.5 keeps the scene's colour)
}
)GLSL";

RefCntAutoPtr<IShader> MakeShader(IRenderDevice* device, SHADER_TYPE type, const std::string& body, const char* name) {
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

// The eye: where the view's x, y and w rows are all 0 (clip = row . (p, 1)); christmas_ice.cpp's.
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

}  // namespace

void SetGroundDecal(const GroundDecal* d) {
  std::lock_guard lock(g_given.mutex);
  const bool given = d && d->vertices && d->vertex_count >= 3 && d->rgba && d->width && d->height;
  if (given) {
    g_given.vertices.assign(d->vertices, d->vertices + size_t(d->vertex_count) * 5);
    g_given.rgba.assign(d->rgba, d->rgba + size_t(d->width) * d->height * 4);
    g_given.width = d->width, g_given.height = d->height;
    std::memcpy(g_given.right, d->right, sizeof(g_given.right));
    std::memcpy(g_given.up, d->up, sizeof(g_given.up));
    g_given.fade[0] = d->fade_from, g_given.fade[1] = d->fade_to;
  } else {
    g_given.vertices.clear(), g_given.rgba.clear();
    g_given.width = g_given.height = 0;
  }
  ++g_given.version;
  if (g_given.set.exchange(given) != given)
    REXLOG_INFO("[native_x_renderer] ground drawing: {}",
                given ? fmt::format("{} vertices, a {} x {} texture", d->vertex_count, d->width, d->height)
                      : std::string("none"));
}

bool GroundDecalSet() { return g_given.set.load(std::memory_order_relaxed); }

bool GroundDecalPass::Start(IRenderDevice* device) {
  if (!tried_) {
    tried_ = true;
    device_ = device;
    vs_ = MakeShader(device, SHADER_TYPE_VERTEX, kVS, "NativeXRenderer ground drawing VS");
    ps_ = MakeShader(device, SHADER_TYPE_PIXEL, kPS, "NativeXRenderer ground drawing PS");
    BufferDesc desc;
    desc.Name = "NativeXRenderer ground drawing constants";
    desc.Usage = USAGE_DYNAMIC;
    desc.BindFlags = BIND_UNIFORM_BUFFER;
    desc.CPUAccessFlags = CPU_ACCESS_WRITE;
    desc.Size = sizeof(Constants);
    device->CreateBuffer(desc, nullptr, &constants_);
    ready_ = vs_ && ps_ && constants_;
    if (!ready_) REXLOG_ERROR("[native_x_renderer] ground drawing: could not start (shaders or constants)");
  }
  return ready_;
}

// The texture (its mips by a box filter here) and the mesh (each vertex two vec4: x, y, z, 0 and u, v, 0, 0).
bool GroundDecalPass::Update(IRenderDevice* device) {
  std::vector<float> verts;
  std::vector<uint8_t> rgba;
  uint32_t w = 0, h = 0;
  {
    std::lock_guard lock(g_given.mutex);
    if (g_given.version == version_) return texture_ && mesh_;
    version_ = g_given.version;
    verts = g_given.vertices, rgba = g_given.rgba, w = g_given.width, h = g_given.height;
    axes_[0] = g_given.right[0], axes_[1] = g_given.right[1], axes_[2] = g_given.up[0], axes_[3] = g_given.up[1];
    fade_[0] = g_given.fade[0], fade_[1] = g_given.fade[1];
  }
  texture_.Release(), mesh_.Release();
  vertices_ = 0;
  if (verts.empty() || rgba.empty()) return false;
  std::vector<std::vector<uint8_t>> mips{std::move(rgba)};
  std::vector<std::pair<uint32_t, uint32_t>> sizes{{w, h}};
  while (sizes.back().first > 1 || sizes.back().second > 1) {
    const auto [pw, ph] = sizes.back();
    const uint32_t nw = std::max(1u, pw / 2), nh = std::max(1u, ph / 2);
    const std::vector<uint8_t>& p = mips.back();
    std::vector<uint8_t> m(size_t(nw) * nh * 4);
    for (uint32_t y = 0; y < nh; ++y)
      for (uint32_t x = 0; x < nw; ++x)
        for (int c = 0; c < 4; ++c) {
          uint32_t sum = 0;
          for (uint32_t dy = 0; dy < 2; ++dy)
            for (uint32_t dx = 0; dx < 2; ++dx) {
              const uint32_t sx = std::min(pw - 1, x * 2 + dx), sy = std::min(ph - 1, y * 2 + dy);
              sum += p[(size_t(sy) * pw + sx) * 4 + c];
            }
          m[(size_t(y) * nw + x) * 4 + c] = uint8_t((sum + 2) / 4);
        }
    mips.push_back(std::move(m));
    sizes.push_back({nw, nh});
  }
  TextureDesc desc;
  desc.Name = "NativeXRenderer ground drawing";
  desc.Type = RESOURCE_DIM_TEX_2D;
  desc.Width = w, desc.Height = h;
  desc.MipLevels = uint32_t(mips.size());
  desc.Format = TEX_FORMAT_RGBA8_UNORM;
  desc.Usage = USAGE_IMMUTABLE;
  desc.BindFlags = BIND_SHADER_RESOURCE;
  std::vector<TextureSubResData> sub;
  for (size_t m = 0; m < mips.size(); ++m) {
    TextureSubResData s;
    s.pData = mips[m].data();
    s.Stride = uint64_t(sizes[m].first) * 4;
    sub.push_back(s);
  }
  TextureData init{sub.data(), uint32_t(sub.size())};
  device->CreateTexture(desc, &init, &texture_);
  std::vector<float> all;
  all.reserve(verts.size() / 5 * 8);
  for (size_t i = 0; i + 4 < verts.size(); i += 5) {
    const float q[8] = {verts[i], verts[i + 1], verts[i + 2], kOverGround, verts[i + 3], verts[i + 4], 0.0f, 0.0f};
    all.insert(all.end(), q, q + 8);
  }
  BufferDesc b;
  b.Name = "NativeXRenderer ground drawing mesh";
  b.Usage = USAGE_IMMUTABLE;
  b.BindFlags = BIND_SHADER_RESOURCE;
  b.Mode = BUFFER_MODE_STRUCTURED;
  b.ElementByteStride = 16;
  b.Size = all.size() * sizeof(float);
  BufferData data(all.data(), b.Size);
  device->CreateBuffer(b, &data, &mesh_);
  if (!texture_ || !mesh_) {
    REXLOG_ERROR("[native_x_renderer] ground drawing: its texture ({} x {}) or mesh could not be made", w, h);
    texture_.Release(), mesh_.Release();
    return false;
  }
  vertices_ = uint32_t(all.size() / 8);
  REXLOG_INFO("[native_x_renderer] ground drawing: {} x {} texture ({} mips), {} vertices, fading {:.0f} to {:.0f} m", w,
              h, mips.size(), vertices_, fade_[0], fade_[1]);
  return true;
}

GroundDecalPass::Pass* GroundDecalPass::GetPass(TEXTURE_FORMAT color, TEXTURE_FORMAT depth, uint8_t depth_func,
                                                uint32_t samples) {
  const auto key = std::make_tuple(int(color), int(depth), int(depth_func), int(samples));
  auto it = passes_.find(key);
  if (it != passes_.end()) return it->second.srb ? &it->second : nullptr;
  Pass& pass = passes_[key];
  GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = "NativeXRenderer ground drawing";
  info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
  info.GraphicsPipeline.NumRenderTargets = 1;
  info.GraphicsPipeline.RTVFormats[0] = color;
  info.GraphicsPipeline.DSVFormat = depth;
  info.GraphicsPipeline.SmplDesc.Count = Uint8(std::max(samples, 1u));
  info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.RasterizerDesc.ScissorEnable = True;
  info.GraphicsPipeline.RasterizerDesc.DepthClipEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable = False;
  info.GraphicsPipeline.DepthStencilDesc.DepthFunc = COMPARISON_FUNCTION(depth_func);
  RenderTargetBlendDesc& blend = info.GraphicsPipeline.BlendDesc.RenderTargets[0];
  blend.BlendEnable = True;
  blend.SrcBlend = BLEND_FACTOR_DEST_COLOR, blend.DestBlend = BLEND_FACTOR_SRC_COLOR, blend.BlendOp = BLEND_OPERATION_ADD;
  blend.SrcBlendAlpha = BLEND_FACTOR_ZERO, blend.DestBlendAlpha = BLEND_FACTOR_ONE, blend.BlendOpAlpha = BLEND_OPERATION_ADD;
  blend.RenderTargetWriteMask = COLOR_MASK_RGB;  // (the target's alpha kept)
  info.pVS = vs_;
  info.pPS = ps_;
  ShaderResourceVariableDesc variables[] = {{SHADER_TYPE_VERTEX, "DecalVerts", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_VERTEX, "g_height", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "t_decal", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "t_cover", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC}};
  SamplerDesc photo;
  photo.MinFilter = photo.MagFilter = photo.MipFilter = FILTER_TYPE_ANISOTROPIC;
  photo.MaxAnisotropy = 8;
  photo.AddressU = photo.AddressV = photo.AddressW = TEXTURE_ADDRESS_CLAMP;
  SamplerDesc point;
  point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
  point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
  ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "t_decal", photo}, {SHADER_TYPE_PIXEL, "t_cover", point},
                                     {SHADER_TYPE_VERTEX, "g_height", point}};
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
  info.PSODesc.ResourceLayout.Variables = variables;
  info.PSODesc.ResourceLayout.NumVariables = uint32_t(std::size(variables));
  info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = uint32_t(std::size(samplers));
  device_->CreateGraphicsPipelineState(info, &pass.pso);
  if (!pass.pso) {
    REXLOG_ERROR("[native_x_renderer] ground drawing: no pipeline for formats {} {}", int(color), int(depth));
    return nullptr;
  }
  for (SHADER_TYPE stage : {SHADER_TYPE_VERTEX, SHADER_TYPE_PIXEL})
    if (auto* v = pass.pso->GetStaticVariableByName(stage, "DecalConstants")) v->Set(constants_);
  pass.pso->CreateShaderResourceBinding(&pass.srb, true);
  return pass.srb ? &pass : nullptr;
}

bool GroundDecalPass::Draw(IRenderDevice* device, IDeviceContext* context, const TerrainFrame& view, double hour,
                           float weather, float noon_azimuth, ITextureView* shadow, const float cascades[3][3][4],
                           ITextureView* color_rtv, ITextureView* depth_dsv) {
  if (!GroundDecalSet() || !device || !context || !color_rtv || !depth_dsv || !view.valid || !view.partition_count)
    return false;
  if (!Start(device) || !Update(device) || !vertices_) return false;
  static RefCntAutoPtr<ITexture> no_shadow;  // (without a shadow map this frame: never read, k_info.w 0)
  if (!no_shadow) {
    TextureDesc d;
    d.Name = "NativeXRenderer ground drawing: no shadow map";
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
  ITexture* color = color_rtv->GetTexture();
  Pass* pass = GetPass(color_rtv->GetDesc().Format, depth_dsv->GetDesc().Format, view.depth_func,
                       color ? color->GetDesc().SampleCount : 1u);
  if (!pass) return false;
  Constants k{};
  std::memcpy(k.axes, axes_, sizeof(k.axes));
  k.info[0] = fade_[0], k.info[1] = std::max(fade_[1], fade_[0] + 1.0f);
  k.info[3] = shadow && cascades ? 1.0f : 0.0f;
  static const bool tint = std::getenv("NXR_GROUND_DECAL_TINT") != nullptr;  // (tests: the whole mesh tinted red)
  k.info[2] = tint ? 1.0f : 0.0f;
  static const bool given_heights = std::getenv("NXR_GROUND_DECAL_GIVEN") != nullptr;  // (tests: the game's heights)
  const bool heights = view.height && !given_heights;
  if (heights) {
    std::memcpy(k.tscale, view.scale, sizeof(k.tscale));
    std::memcpy(k.toffset, view.offset, sizeof(k.toffset));
    std::memcpy(k.tuv, view.uv, sizeof(k.tuv));
    const TEXTURE_FORMAT f = view.height->GetDesc().Format;  // (as terrain.cpp: a guest k_16 heightmap's 16 bits)
    k.theight[0] = !view.height_unorm ? 0.0f : f == TEX_FORMAT_R16_FLOAT ? 1.0f : f == TEX_FORMAT_R16_SNORM ? 2.0f : 0.0f;
    k.theight[1] = float(std::max(view.height_size, 1u));
    k.theight[3] = 1.0f;
  }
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
  pass->srb->GetVariableByName(SHADER_TYPE_VERTEX, "DecalVerts")->Set(mesh_->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
  pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_decal")->Set(texture_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  pass->srb->GetVariableByName(SHADER_TYPE_VERTEX, "g_height")
      ->Set(heights ? view.height.RawPtr() : no_shadow->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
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
    DrawAttribs draw(vertices_, DRAW_FLAG_VERIFY_ALL);
    context->Draw(draw);
    drawn = true;
  }
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  static uint64_t frames = 0, partitions = 0;
  ++frames;
  for (uint32_t p = 0; p < view.partition_count && p < view.partitions.size(); ++p) partitions += view.partitions[p].only_model < 0;
  static const bool often = std::getenv("NXR_GROUND_DECAL_LOG") != nullptr;
  if (frames == 300 || frames == 2400 || frames % 18000 == 0 || (often && frames % 120 == 0)) {
    float eye[3] = {};
    const bool known = view.partition_count && EyeOf(view.partitions[0].wvp, eye);
    REXLOG_INFO("[native_x_renderer] ground drawing: drawn {} frames, {:.1f} partitions each; depth func {}, {} samples, "
                "eye {} ({:.1f}, {:.1f}, {:.1f})", frames, double(partitions) / double(frames), int(view.depth_func),
                color ? color->GetDesc().SampleCount : 1u, known ? "at" : "unknown", eye[0], eye[1], eye[2]);
  }
  return drawn;
}

}  // namespace native_x_renderer
