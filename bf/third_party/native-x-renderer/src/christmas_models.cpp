// NativeXRenderer - see christmas_models.h (D417).

#include "christmas_models.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <thread>

#include <rex/logging.h>

#include <cstdlib>

#include "glb.h"
#include "glsl.h"
#include "terrain.h"  // TerrainFrame
#include "sky.h"    // SkyLightUnderClouds

// (After the renderer's headers: windows.h defines `far` and `near`, which WeatherSphere's header uses as names.)
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

using namespace Diligent;

namespace native_x_renderer {

namespace {

std::filesystem::path ModelFolder() {
#ifdef _WIN32
  wchar_t path[MAX_PATH] = {};
  const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
  std::filesystem::path exe(std::wstring(path, length));
#else
  char path[4096] = {};
  const ssize_t length = readlink("/proc/self/exe", path, sizeof(path) - 1);
  std::filesystem::path exe(std::string(path, length > 0 ? size_t(length) : 0));
#endif
  return exe.parent_path() / "data" / "christmas";
}

double Seconds() {
  static const auto start = std::chrono::steady_clock::now();
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

struct FrameConstants {
  float wvp[4][4];
  float ndc_scale[4], ndc_offset[4];
  float to_sun[4], key[4], sky[4], gain[4];  // gain: the sun's, the sky's, the glow's, the clock
};
struct PartConstants {
  float base[4], emissive[4];
  float pbr[4];    // metallic, roughness, alpha cut-off (-1: none), normal scale
  float flags[4];  // has a base colour, metal-rough, normal, emissive texture (1 or 0)
};

constexpr const char* kCommon = R"GLSL(
#version 450
layout(std140, set = 0, binding = 0) uniform ModelFrame {
  vec4 k_wvp[4];
  vec4 k_ndc_scale, k_ndc_offset;
  vec4 k_sun, k_key, k_sky, k_gain;
};
layout(std140, set = 0, binding = 1) uniform ModelPart {
  vec4 m_base, m_emissive, m_pbr, m_flags;
};
)GLSL";

constexpr const char* kVS = R"GLSL(
layout(std430, set = 0, binding = 2) readonly buffer ModelInstances { vec4 g_i[]; };
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_n;
layout(location = 2) in vec2 a_uv;
layout(location = 0) out vec3 v_world;
layout(location = 1) out vec3 v_n;
layout(location = 2) out vec2 v_uv;
layout(location = 3) flat out vec4 v_tint;
void main() {
  int i = gl_InstanceIndex * 4;
  vec4 r0 = g_i[i], r1 = g_i[i + 1], r2 = g_i[i + 2];
  vec4 p = vec4(a_pos, 1.0);
  vec4 w = vec4(dot(r0, p), dot(r1, p), dot(r2, p), 1.0);
  v_world = w.xyz;
  v_n = vec3(dot(r0.xyz, a_n), dot(r1.xyz, a_n), dot(r2.xyz, a_n));
  v_uv = a_uv;
  v_tint = g_i[i + 3];
  vec4 clip = vec4(dot(k_wvp[0], w), dot(k_wvp[1], w), dot(k_wvp[2], w), dot(k_wvp[3], w));
  clip.xyz = clip.xyz * k_ndc_scale.xyz + k_ndc_offset.xyz * clip.w;
  gl_Position = clip;
}
)GLSL";

constexpr const char* kPS = R"GLSL(
layout(set = 0, binding = 3) uniform sampler2D t_base;
layout(set = 0, binding = 4) uniform sampler2D t_mr;
layout(set = 0, binding = 5) uniform sampler2D t_normal;
layout(set = 0, binding = 6) uniform sampler2D t_emissive;
layout(location = 0) in vec3 v_world;
layout(location = 1) in vec3 v_n;
layout(location = 2) in vec2 v_uv;
layout(location = 3) flat in vec4 v_tint;
layout(location = 0) out vec4 o_color;
void main() {
  vec4 base = m_base * texture(t_base, v_uv);
  // D906: the alpha test's discard at the end: the normal map's derivatives and the textures' implicit level below
  // need the 2x2 group's every pixel still running (after a discard they are undefined: AMD, Intel and RADV gave
  // speckles along the cut-out edges; NVIDIA happens to keep the neighbours as helpers).
  bool cut = m_pbr.z >= 0.0 && base.a < m_pbr.z;
  // The instance's tint: mode 0 multiplies; mode 1 turns the reds (a hat's cloth) to the tint, keeping whites.
  int mode = int(fract(v_tint.w) * 4.0 + 0.5);
  float glow = floor(v_tint.w) / 4.0;
  if (mode == 1) {
    // (By its hue, in linear light: a deep red's green and blue are nearly nothing, a gold's green is 0.6 of its red.)
    float red = smoothstep(0.6, 0.85, 1.0 - max(base.g, base.b) / max(base.r, 1e-4)) * step(0.02, base.r);
    // The tint is the colour a mid red (0.34 linear, sRGB 0.62) becomes; darker and lighter reds keep their shading.
    base.rgb = mix(base.rgb, v_tint.rgb * (base.r / 0.34), red);
  } else {
    base.rgb *= v_tint.rgb;
  }
  vec3 n = normalize(v_n);
  if (m_flags.z > 0.5) {  // the normal map, on a frame from the derivatives (no tangents needed)
    vec3 dp1 = dFdx(v_world), dp2 = dFdy(v_world);
    vec2 duv1 = dFdx(v_uv), duv2 = dFdy(v_uv);
    vec3 dp2perp = cross(dp2, n), dp1perp = cross(n, dp1);
    vec3 t = dp2perp * duv1.x + dp1perp * duv2.x;
    vec3 b = dp2perp * duv1.y + dp1perp * duv2.y;
    float s = inversesqrt(max(max(dot(t, t), dot(b, b)), 1e-20));
    vec3 tn = texture(t_normal, v_uv).xyz * 2.0 - 1.0;
    tn.xy *= m_pbr.w;
    // (D906: a length test, not isnan: our GLSL is compiled without NaN-preserving float controls, glsl.cpp.)
    vec3 mapped = mat3(t * s, b * s, n) * tn;
    float ml = dot(mapped, mapped);
    if (ml > 1e-12) n = mapped * inversesqrt(ml);
  }
  float metal = m_pbr.x, rough = m_pbr.y;
  if (m_flags.y > 0.5) {
    vec4 mr = texture(t_mr, v_uv);
    rough *= mr.g;
    metal *= mr.b;
  }
  rough = clamp(rough, 0.05, 1.0);
  // The decorations' light (christmas.cpp kPS): the sky's sun and its ambient, with a soft highlight.
  float sun = max(dot(n, k_sun.xyz), 0.0);
  vec3 diffuse = base.rgb * (1.0 - metal);
  vec3 light = k_key.rgb * (sun * k_gain.x) + k_sky.rgb * ((0.6 + 0.4 * n.y) * k_gain.y);
  vec3 colour = diffuse * light;
  vec3 f0 = mix(vec3(0.04), base.rgb, metal);
  float shine = 2.0 / (rough * rough * rough * rough) - 2.0;
  // (No view vector at hand: the highlight where the normal halves the sun and straight up, a sky's reflection.)
  vec3 h = normalize(k_sun.xyz + vec3(0.0, 1.0, 0.0));
  float spec = pow(max(dot(n, h), 0.0), clamp(shine, 1.0, 2048.0)) * (shine + 8.0) / 25.0;
  colour += f0 * (k_key.rgb * (spec * sun * k_gain.x) + k_sky.rgb * (metal * 0.5 * k_gain.y));
  vec3 emissive = m_emissive.rgb;
  if (m_flags.w > 0.5) emissive *= texture(t_emissive, v_uv).rgb;
  colour += (emissive + base.rgb * glow) * k_gain.z;
  if (cut) discard;
  o_color = vec4(colour, 1.0);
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

// An RGBA8 texture with its mips (each a box filter of the one above), sRGB when it is colour.
RefCntAutoPtr<ITexture> MakeTexture(IRenderDevice* device, const GlbImage& image, bool srgb, const char* name) {
  RefCntAutoPtr<ITexture> texture;
  if (!image.width || !image.height || image.rgba.size() < size_t(image.width) * image.height * 4) return texture;
  std::vector<std::vector<uint8_t>> levels;
  levels.push_back(image.rgba);
  uint32_t w = image.width, h = image.height;
  // (In linear light for the colour textures: an sRGB average would darken the mips.)
  auto to_linear = [](uint8_t v) { return std::pow(v / 255.0f, 2.2f); };
  auto to_srgb = [](float v) { return uint8_t(std::clamp(std::pow(std::max(v, 0.0f), 1.0f / 2.2f) * 255.0f + 0.5f, 0.0f, 255.0f)); };
  while ((w > 1 || h > 1) && levels.size() < 14) {
    const uint32_t nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
    const std::vector<uint8_t>& up = levels.back();
    std::vector<uint8_t> down(size_t(nw) * nh * 4);
    for (uint32_t y = 0; y < nh; ++y)
      for (uint32_t x = 0; x < nw; ++x)
        for (int c = 0; c < 4; ++c) {
          float sum = 0.0f;
          for (uint32_t dy = 0; dy < 2; ++dy)
            for (uint32_t dx = 0; dx < 2; ++dx) {
              const uint32_t sx = std::min(x * 2 + dx, w - 1), sy = std::min(y * 2 + dy, h - 1);
              const uint8_t v = up[(size_t(sy) * w + sx) * 4 + c];
              sum += srgb && c < 3 ? to_linear(v) : float(v);
            }
          sum *= 0.25f;
          down[(size_t(y) * nw + x) * 4 + c] = srgb && c < 3 ? to_srgb(sum) : uint8_t(std::min(sum + 0.5f, 255.0f));
        }
    levels.push_back(std::move(down));
    w = nw, h = nh;
  }
  TextureDesc desc;
  desc.Name = name;
  desc.Type = RESOURCE_DIM_TEX_2D;
  desc.Width = image.width;
  desc.Height = image.height;
  desc.MipLevels = uint32_t(levels.size());
  desc.Format = srgb ? TEX_FORMAT_RGBA8_UNORM_SRGB : TEX_FORMAT_RGBA8_UNORM;
  desc.BindFlags = BIND_SHADER_RESOURCE;
  desc.Usage = USAGE_IMMUTABLE;
  std::vector<TextureSubResData> data(levels.size());
  for (size_t m = 0; m < levels.size(); ++m) {
    data[m].pData = levels[m].data();
    data[m].Stride = uint64_t(std::max(1u, image.width >> m)) * 4;
  }
  TextureData init{data.data(), uint32_t(data.size())};
  device->CreateTexture(desc, &init, &texture);
  return texture;
}

RefCntAutoPtr<ITexture> Plain(IRenderDevice* device, uint8_t r, uint8_t g, uint8_t b, uint8_t a, const char* name) {
  GlbImage one;
  one.width = one.height = 1;
  one.rgba = {r, g, b, a};
  return MakeTexture(device, one, false, name);
}

}  // namespace

ChristmasModels& XmasModels() {
  static ChristmasModels models;
  return models;
}

ChristmasModels::~ChristmasModels() = default;

int ChristmasModels::Find(const char* name) {
  for (size_t i = 0; i < models_.size(); ++i)
    if (models_[i]->name == name) return models_[i]->failed ? -1 : int(i);
  auto model = std::make_unique<Model>();
  model->name = name;
  Model* raw = model.get();
  models_.push_back(std::move(model));
  const std::filesystem::path path = ModelFolder() / name;
  // Read and decoded on a thread of its own (its textures' PNG or JPEG take tens of milliseconds): drawn once there.
  std::thread([this, raw, path] {
    auto loaded = std::make_shared<GlbModel>();
    std::string error;
    const auto from = std::chrono::steady_clock::now();
    const bool ok = ReadGlbFile(path.string(), *loaded, &error);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
    std::lock_guard lock(mutex_);
    if (!ok) {
      raw->failed = true;
      REXLOG_WARN("[native_x_renderer] Christmas models (D417): {} could not be read: {}", path.string(), error);
      return;
    }
    REXLOG_INFO("[native_x_renderer] Christmas models (D417): {} read in {:.0f} ms: {} parts, {} triangles, {} textures, "
                "{:.2f} x {:.2f} x {:.2f} m",
                raw->name, ms, loaded->parts.size(), loaded->triangles, loaded->images.size(),
                loaded->max[0] - loaded->min[0], loaded->max[1] - loaded->min[1], loaded->max[2] - loaded->min[2]);
    raw->loaded = std::move(loaded);
  }).detach();
  return int(models_.size() - 1);
}

bool ChristmasModels::Ready(int model) const {
  if (model < 0 || size_t(model) >= models_.size()) return false;
  std::lock_guard lock(mutex_);
  return models_[size_t(model)]->uploaded || models_[size_t(model)]->loaded;
}

bool ChristmasModels::Bounds(int model, float min[3], float max[3]) const {
  if (model < 0 || size_t(model) >= models_.size()) return false;
  std::lock_guard lock(mutex_);
  const Model& m = *models_[size_t(model)];
  if (m.uploaded) {
    std::memcpy(min, m.min, sizeof(m.min)), std::memcpy(max, m.max, sizeof(m.max));
    return true;
  }
  if (!m.loaded) return false;
  std::memcpy(min, m.loaded->min, sizeof(m.min)), std::memcpy(max, m.loaded->max, sizeof(m.max));
  return true;
}

void ChristmasModels::Add(int model, const float rows[12], const float tint[3], uint8_t mode, float glow) {
  if (model < 0 || size_t(model) >= models_.size() || instances_.size() >= 4096) return;
  Instance in;
  in.model = model;
  std::memcpy(in.data, rows, 12 * sizeof(float));
  in.data[12] = tint ? tint[0] : 1.0f, in.data[13] = tint ? tint[1] : 1.0f, in.data[14] = tint ? tint[2] : 1.0f;
  in.data[15] = std::floor(std::clamp(glow, 0.0f, 100.0f) * 4.0f) + float(mode & 3) / 4.0f;
  instances_.push_back(in);
}

bool ChristmasModels::Start(IRenderDevice* device) {
  if (!tried_) {
    tried_ = true;
    device_ = device;
    vs_ = MakeShader(device, SHADER_TYPE_VERTEX, kVS, "NativeXRenderer Christmas models VS");
    ps_ = MakeShader(device, SHADER_TYPE_PIXEL, kPS, "NativeXRenderer Christmas models PS");
    BufferDesc desc;
    desc.Usage = USAGE_DYNAMIC;
    desc.BindFlags = BIND_UNIFORM_BUFFER;
    desc.CPUAccessFlags = CPU_ACCESS_WRITE;
    desc.Name = "NativeXRenderer Christmas models frame";
    desc.Size = sizeof(FrameConstants);
    device->CreateBuffer(desc, nullptr, &frame_constants_);
    desc.Name = "NativeXRenderer Christmas models part";
    desc.Size = sizeof(PartConstants);
    device->CreateBuffer(desc, nullptr, &part_constants_);
    white_ = Plain(device, 255, 255, 255, 255, "NativeXRenderer Christmas models white");
    flat_normal_ = Plain(device, 128, 128, 255, 255, "NativeXRenderer Christmas models flat normal");
    black_ = Plain(device, 0, 0, 0, 255, "NativeXRenderer Christmas models black");
    ready_ = vs_ && ps_ && frame_constants_ && part_constants_ && white_ && flat_normal_ && black_;
    if (!ready_) REXLOG_ERROR("[native_x_renderer] Christmas models (D417): could not start (shaders or buffers)");
  }
  return ready_;
}

bool ChristmasModels::Upload(IRenderDevice* device, IDeviceContext* context, Model& model) {
  std::shared_ptr<GlbModel> glb;
  {
    std::lock_guard lock(mutex_);
    if (model.uploaded || model.failed || !model.loaded) return model.uploaded;
    glb = model.loaded;
  }
  std::vector<float> vertices;
  std::vector<uint32_t> indices;
  for (const GlbPart& p : glb->parts) {
    Part part{};
    part.first_index = uint32_t(indices.size());
    part.index_count = uint32_t(p.indices.size());
    part.base_vertex = uint32_t(vertices.size() / 8);
    std::memcpy(part.base, p.base, sizeof(part.base));
    part.emissive[0] = p.emissive[0], part.emissive[1] = p.emissive[1], part.emissive[2] = p.emissive[2];
    part.pbr[0] = p.metallic, part.pbr[1] = p.roughness, part.pbr[2] = p.alpha_cutoff, part.pbr[3] = p.normal_scale;
    part.textures[0] = p.base_image, part.textures[1] = p.metal_rough_image;
    part.textures[2] = p.normal_image, part.textures[3] = p.emissive_image;
    for (int t = 0; t < 4; ++t) part.flags[t] = part.textures[t] >= 0 ? 1.0f : 0.0f;
    part.double_sided = p.double_sided;
    vertices.insert(vertices.end(), p.vertices.begin(), p.vertices.end());
    indices.insert(indices.end(), p.indices.begin(), p.indices.end());
    model.parts.push_back(part);
  }
  // Each image as sRGB when a part takes it as a base colour or emissive texture, else as it is.
  std::vector<int> srgb(glb->images.size(), 0);
  for (const Part& p : model.parts) {
    if (p.textures[0] >= 0) srgb[size_t(p.textures[0])] = 1;
    if (p.textures[3] >= 0) srgb[size_t(p.textures[3])] = 1;
  }
  for (size_t i = 0; i < glb->images.size(); ++i)
    model.textures.push_back(MakeTexture(device, glb->images[i], srgb[i] != 0, "NativeXRenderer Christmas model texture"));
  BufferDesc desc;
  desc.Usage = USAGE_IMMUTABLE;
  desc.Name = "NativeXRenderer Christmas model vertices";
  desc.BindFlags = BIND_VERTEX_BUFFER;
  desc.Size = vertices.size() * sizeof(float);
  BufferData vdata{vertices.data(), desc.Size};
  device->CreateBuffer(desc, &vdata, &model.vertices);
  desc.Name = "NativeXRenderer Christmas model indices";
  desc.BindFlags = BIND_INDEX_BUFFER;
  desc.Size = indices.size() * sizeof(uint32_t);
  BufferData idata{indices.data(), desc.Size};
  device->CreateBuffer(desc, &idata, &model.indices);
  std::lock_guard lock(mutex_);
  std::memcpy(model.min, glb->min, sizeof(model.min)), std::memcpy(model.max, glb->max, sizeof(model.max));
  model.loaded.reset();
  if (!model.vertices || !model.indices) {
    model.failed = true;
    REXLOG_ERROR("[native_x_renderer] Christmas models (D417): {}: its buffers could not be made", model.name);
    return false;
  }
  model.uploaded = true;
  (void)context;
  return true;
}

ChristmasModels::Pass* ChristmasModels::GetPass(TEXTURE_FORMAT color, TEXTURE_FORMAT depth, uint8_t depth_func,
                                                uint32_t samples, bool double_sided) {
  const auto key = std::make_tuple(int(color), int(depth), int(depth_func), int(samples), int(double_sided));
  auto it = passes_.find(key);
  if (it != passes_.end()) return it->second.srb ? &it->second : nullptr;
  Pass& pass = passes_[key];
  GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = "NativeXRenderer Christmas models";
  info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
  info.GraphicsPipeline.NumRenderTargets = 1;
  info.GraphicsPipeline.RTVFormats[0] = color;
  info.GraphicsPipeline.DSVFormat = depth;
  info.GraphicsPipeline.SmplDesc.Count = Uint8(std::max(samples, 1u));
  info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  // (glTF's front faces are counter-clockwise; the level's clip space, as the game's, may mirror: none culled when
  // the material says so, else the back faces by the winding the terrain's projection gives.)
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.RasterizerDesc.ScissorEnable = True;
  info.GraphicsPipeline.RasterizerDesc.DepthClipEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthFunc = COMPARISON_FUNCTION(depth_func);
  info.GraphicsPipeline.BlendDesc.RenderTargets[0].RenderTargetWriteMask = COLOR_MASK_RGB;  // (the target's alpha kept)
  LayoutElement layout[] = {LayoutElement{0, 0, 3, VT_FLOAT32, False}, LayoutElement{1, 0, 3, VT_FLOAT32, False},
                            LayoutElement{2, 0, 2, VT_FLOAT32, False}};
  info.GraphicsPipeline.InputLayout.LayoutElements = layout;
  info.GraphicsPipeline.InputLayout.NumElements = uint32_t(std::size(layout));
  info.pVS = vs_;
  info.pPS = ps_;
  ShaderResourceVariableDesc variables[] = {{SHADER_TYPE_VERTEX, "ModelInstances", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "t_base", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "t_mr", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "t_normal", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_PIXEL, "t_emissive", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC}};
  SamplerDesc linear;
  linear.MinFilter = linear.MagFilter = linear.MipFilter = FILTER_TYPE_ANISOTROPIC;
  linear.MaxAnisotropy = 8;
  linear.AddressU = linear.AddressV = linear.AddressW = TEXTURE_ADDRESS_WRAP;
  ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "t_base", linear},
                                     {SHADER_TYPE_PIXEL, "t_mr", linear},
                                     {SHADER_TYPE_PIXEL, "t_normal", linear},
                                     {SHADER_TYPE_PIXEL, "t_emissive", linear}};
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
  info.PSODesc.ResourceLayout.Variables = variables;
  info.PSODesc.ResourceLayout.NumVariables = uint32_t(std::size(variables));
  info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = uint32_t(std::size(samplers));
  device_->CreateGraphicsPipelineState(info, &pass.pso);
  if (!pass.pso) {
    REXLOG_ERROR("[native_x_renderer] Christmas models (D417): no pipeline for formats {} {}", int(color), int(depth));
    return nullptr;
  }
  for (SHADER_TYPE stage : {SHADER_TYPE_VERTEX, SHADER_TYPE_PIXEL}) {
    if (auto* v = pass.pso->GetStaticVariableByName(stage, "ModelFrame")) v->Set(frame_constants_);
    if (auto* v = pass.pso->GetStaticVariableByName(stage, "ModelPart")) v->Set(part_constants_);
  }
  pass.pso->CreateShaderResourceBinding(&pass.srb, true);
  (void)double_sided;
  return pass.srb ? &pass : nullptr;
}

bool ChristmasModels::Draw(IRenderDevice* device, IDeviceContext* context, const TerrainFrame& t, double hour,
                           float weather, float noon_azimuth, ITextureView* color_rtv, ITextureView* depth_dsv) {
  struct ClearAtEnd {
    std::vector<Instance>& v;
    ~ClearAtEnd() { v.clear(); }
  } clear_at_end{instances_};
  if (instances_.empty() || !device || !context || !color_rtv || !depth_dsv || !t.valid || !t.partition_count) return false;
  if (!Start(device)) return false;
  // The loaded models' upload; the instances of models not ready yet left out.
  for (auto& m : models_) Upload(device, context, *m);
  std::stable_sort(instances_.begin(), instances_.end(), [](const Instance& a, const Instance& b) { return a.model < b.model; });
  instances_.erase(std::remove_if(instances_.begin(), instances_.end(),
                                  [&](const Instance& in) { return !models_[size_t(in.model)]->uploaded; }),
                   instances_.end());
  if (instances_.empty()) return false;
  if (instance_capacity_ < instances_.size()) {
    instance_capacity_ = std::max<uint32_t>(256, uint32_t(instances_.size()) * 2);
    instance_buffer_.Release();
    BufferDesc desc;
    desc.Name = "NativeXRenderer Christmas model instances";
    desc.Usage = USAGE_DYNAMIC;
    desc.BindFlags = BIND_SHADER_RESOURCE;
    desc.Mode = BUFFER_MODE_STRUCTURED;
    desc.ElementByteStride = 16;
    desc.CPUAccessFlags = CPU_ACCESS_WRITE;
    desc.Size = uint64_t(instance_capacity_) * sizeof(Instance::data);
    device->CreateBuffer(desc, nullptr, &instance_buffer_);
    if (!instance_buffer_) {
      instance_capacity_ = 0;
      return false;
    }
  }
  {
    void* mapped = nullptr;
    context->MapBuffer(instance_buffer_, MAP_WRITE, MAP_FLAG_DISCARD, mapped);
    if (!mapped) return false;
    for (size_t i = 0; i < instances_.size(); ++i)
      std::memcpy(static_cast<uint8_t*>(mapped) + i * sizeof(Instance::data), instances_[i].data, sizeof(Instance::data));
    context->UnmapBuffer(instance_buffer_, MAP_WRITE);
  }

  FrameConstants k{};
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
  k.gain[0] = 1.8f, k.gain[1] = 0.9f, k.gain[2] = 2.0f;  // (the decorations' gains, christmas.cpp)
  k.gain[3] = float(std::fmod(Seconds(), 3600.0));

  ITexture* color = color_rtv->GetTexture();
  ITextureView* rtv = color_rtv;
  context->SetRenderTargets(1, &rtv, depth_dsv, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  // NXR_XMAS_MODELS_LOG (tests, D421's run xl65 on): every 120 frames, the instances each partition puts on the screen
  // (or within 3 m of its camera), at most 24 lines.
  static const bool tell = std::getenv("NXR_XMAS_MODELS_LOG") != nullptr;
  static uint32_t told = 0;
  if (tell && t.partition_count && told++ % 120 == 0) {
    uint32_t lines = 0;
    for (uint32_t p = 0; p < t.partition_count; ++p)
      for (const Instance& in : instances_) {
        if (lines >= 24) break;
        if (t.partitions[p].only_model >= 0 && in.model != t.partitions[p].only_model) continue;
        const float* m = t.partitions[p].wvp[0];
        float c[4];
        for (int r = 0; r < 4; ++r)
          c[r] = m[r * 4] * in.data[3] + m[r * 4 + 1] * in.data[7] + m[r * 4 + 2] * in.data[11] + m[r * 4 + 3];
        const bool near_camera = std::abs(c[3]) < 3.0f;
        if (!near_camera && !(c[3] > 0.0f && c[2] > -0.01f * c[3] && c[2] < 1.01f * c[3] &&
                              std::abs(c[0]) < 1.2f * c[3] && std::abs(c[1]) < 1.2f * c[3]))
          continue;
        ++lines;
        REXLOG_INFO(
            "[native_x_renderer] Christmas models (D417): partition {} (depths {:.4f} to {:.4f}): model {} at ({:.2f}, "
            "{:.2f}, {:.2f}) scale {:.2f}: on the screen at ({:.2f}, {:.2f}, depth {:.3f}, w {:.2f}); viewport {} {} "
            "{}x{}",
            p, t.partitions[p].viewport.MinDepth, t.partitions[p].viewport.MaxDepth, in.model, in.data[3], in.data[7],
            in.data[11], in.data[5], c[0] / c[3], c[1] / c[3], c[2] / c[3], c[3], t.partitions[p].viewport.TopLeftX,
            t.partitions[p].viewport.TopLeftY, t.partitions[p].viewport.Width, t.partitions[p].viewport.Height);
      }
  }
  bool drew = false;
  for (uint32_t p = 0; p < t.partition_count && p < t.partitions.size(); ++p) {
    const TerrainFrame::Partition& part = t.partitions[p];
    std::memcpy(k.wvp, part.wvp, sizeof(k.wvp));
    for (int i = 0; i < 3; ++i) k.ndc_scale[i] = part.ndc_scale[i], k.ndc_offset[i] = part.ndc_offset[i];
    {
      void* mapped = nullptr;
      context->MapBuffer(frame_constants_, MAP_WRITE, MAP_FLAG_DISCARD, mapped);
      if (!mapped) continue;
      std::memcpy(mapped, &k, sizeof(k));
      context->UnmapBuffer(frame_constants_, MAP_WRITE);
    }
    context->SetViewports(1, &part.viewport, 0, 0);
    context->SetScissorRects(1, &part.scissor, 0, 0);
    for (size_t first = 0; first < instances_.size();) {
      const int mi = instances_[first].model;
      size_t end = first;
      while (end < instances_.size() && instances_[end].model == mi) ++end;
      if (part.only_model >= 0 && mi != part.only_model) {
        first = end;
        continue;
      }
      Model& m = *models_[size_t(mi)];
      IBuffer* vb = m.vertices;
      const uint64_t offset = 0;
      context->SetVertexBuffers(0, 1, &vb, &offset, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, SET_VERTEX_BUFFERS_FLAG_RESET);
      context->SetIndexBuffer(m.indices, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
      for (const Part& mp : m.parts) {
        Pass* pass = GetPass(color_rtv->GetDesc().Format, depth_dsv->GetDesc().Format, t.depth_func,
                             color ? color->GetDesc().SampleCount : 1u, mp.double_sided);
        if (!pass) continue;
        PartConstants pc{};
        std::memcpy(pc.base, mp.base, sizeof(pc.base));
        std::memcpy(pc.emissive, mp.emissive, sizeof(pc.emissive));
        std::memcpy(pc.pbr, mp.pbr, sizeof(pc.pbr));
        std::memcpy(pc.flags, mp.flags, sizeof(pc.flags));
        void* mapped = nullptr;
        context->MapBuffer(part_constants_, MAP_WRITE, MAP_FLAG_DISCARD, mapped);
        if (!mapped) continue;
        std::memcpy(mapped, &pc, sizeof(pc));
        context->UnmapBuffer(part_constants_, MAP_WRITE);
        context->SetPipelineState(pass->pso);
        pass->srb->GetVariableByName(SHADER_TYPE_VERTEX, "ModelInstances")
            ->Set(instance_buffer_->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
        auto view = [&](int i, ITexture* fallback) {
          ITexture* tex = i >= 0 && size_t(i) < m.textures.size() && m.textures[size_t(i)] ? m.textures[size_t(i)].RawPtr() : fallback;
          return tex->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
        };
        pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_base")->Set(view(mp.textures[0], white_));
        pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_mr")->Set(view(mp.textures[1], white_));
        pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_normal")->Set(view(mp.textures[2], flat_normal_));
        pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_emissive")->Set(view(mp.textures[3], black_));
        context->CommitShaderResources(pass->srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        DrawIndexedAttribs draw(mp.index_count, VT_UINT32, DRAW_FLAG_VERIFY_ALL);
        draw.FirstIndexLocation = mp.first_index;
        draw.BaseVertex = mp.base_vertex;
        draw.NumInstances = uint32_t(end - first);
        draw.FirstInstanceLocation = uint32_t(first);
        context->DrawIndexed(draw);
        drew = true;
      }
      first = end;
    }
  }
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  return drew;
}

}  // namespace native_x_renderer
