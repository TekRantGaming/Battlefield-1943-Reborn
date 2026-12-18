// NativeXRenderer - see screen_comfort.h.

#include "screen_comfort.h"

#include <native_x_renderer/native_x_renderer.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "glsl.h"

REXCVAR_DEFINE_STRING(native_x_renderer_reduce_flashes, "off", "NativeXRenderer",
                      "Reduce flashing lights (D1201): off, reduced or minimal. Tones down lightning, muzzle flashes, "
                      "explosions and their light, and limits how fast any part of the picture may get brighter");

namespace native_x_renderer {

using namespace Diligent;

namespace {

std::atomic<int> g_flash_level{0};

std::mutex g_colour_mutex;
float g_colour[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
bool g_colour_on = false;

// The limiter's settings for each level: an allowance over the reference a tile may jump at once (absolute, plus a share
// of the reference, at most d_max), and how fast the reference rises (absolute and relative, per second).
// WCAG 2.3.1 counts a flash as a pair of opposing changes of 10% of the maximum relative luminance or more: Minimal never
// lets a tile jump that much at once and lets it rise by at most ~0.08 in a sixth of a second (half a period of a
// 3 Hz flash); Reduced is gentler on a turning camera, and turns each flash down by about four fifths.
struct Limits {
  float d_abs, d_rel, d_max, r_abs, r_rel;
};
constexpr Limits kLimits[3] = {
    {0, 0, 0, 0, 0},
    {0.03f, 0.20f, 0.10f, 0.60f, 2.5f},  // Reduced
    {0.02f, 0.10f, 0.06f, 0.25f, 1.2f},  // Minimal
};

constexpr const char* kVS = R"(#version 450
void main() {
  vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

constexpr const char* kConstants = R"(#version 450
layout(std140, set = 0, binding = 0) uniform ComfortConstants {
  vec4 row0, row1, row2;  // the colour matrix (linear light), w unused
  vec4 limits;            // d_abs, d_rel, d_max, r_abs
  vec4 more;              // r_rel, the seconds since the last measure, 1: the limiter on, 1: history valid
  vec4 size;              // the picture's width, height; tiles across, down
};
float Lum(vec3 c) { return dot(pow(max(c, vec3(0.0)), vec3(2.2)), vec3(0.2126, 0.7152, 0.0722)); }
)";

// Each tile's mean relative luminance: 8 x 8 filtered taps over it (each tap the mean of 4 texels).
constexpr const char* kTilesPS = R"(
layout(set = 0, binding = 1) uniform sampler2D pictureTex;
layout(location = 0) out float out_lum;
void main() {
  const vec2 tile = floor(gl_FragCoord.xy);
  float sum = 0.0;
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 8; ++x) {
      const vec2 uv = (tile + (vec2(x, y) + 0.5) / 8.0) / size.zw;
      sum += Lum(textureLod(pictureTex, uv, 0.0).rgb);
    }
  out_lum = sum / 64.0;
}
)";

// The reference and the gain: the reference falls at once with the picture and rises at the set rate; the picture may be
// brighter than the reference by the allowance, and is scaled down to that where it is more.
constexpr const char* kStatePS = R"(
layout(set = 0, binding = 1) uniform sampler2D lumTex;
layout(set = 0, binding = 2) uniform sampler2D lastTex;
layout(location = 0) out vec2 out_state;
void main() {
  const ivec2 t = ivec2(gl_FragCoord.xy);
  const float now = max(texelFetch(lumTex, t, 0).r, 0.0);
  if (more.w < 0.5) { out_state = vec2(now, 1.0); return; }
  const float ref = max(texelFetch(lastTex, t, 0).r, 0.0);
  const float allowed = ref + clamp(limits.x + limits.y * ref, 0.0, limits.z);
  const float gain = now > allowed ? allowed / now : 1.0;
  const float rise = ref + (limits.w + more.x * ref) * more.y;
  out_state = vec2(now <= ref ? now : min(now, rise), gain);
}
)";

constexpr const char* kApplyPS = R"(
layout(set = 0, binding = 1) uniform sampler2D pictureTex;
layout(set = 0, binding = 2) uniform sampler2D stateTex;
layout(location = 0) out vec4 out_color;
void main() {
  const vec4 c = texelFetch(pictureTex, ivec2(gl_FragCoord.xy), 0);
  vec3 lin = pow(max(c.rgb, vec3(0.0)), vec3(2.2));
  lin = vec3(dot(row0.xyz, lin), dot(row1.xyz, lin), dot(row2.xyz, lin));
  if (more.z > 0.5) lin *= textureLod(stateTex, gl_FragCoord.xy / size.xy, 0.0).g;  // between tile centres
  out_color = vec4(pow(max(lin, vec3(0.0)), vec3(1.0 / 2.2)), c.a);
}
)";

struct Constants {
  float row[3][4];
  float limits[4];
  float more[4];
  float size[4];
};

std::string Source(const char* body) { return std::string(kConstants) + body; }

RefCntAutoPtr<IShader> MakeShader(IRenderDevice* device, SHADER_TYPE type, const std::string& source, const char* name) {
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

bool MakePass(IRenderDevice* device, const char* name, IShader* vs, IShader* ps, TEXTURE_FORMAT format,
              const char* const* textures, const bool* linear, int count, RefCntAutoPtr<IPipelineState>& pso,
              RefCntAutoPtr<IShaderResourceBinding>& srb) {
  if (!vs || !ps) return false;
  GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = name;
  info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
  info.GraphicsPipeline.NumRenderTargets = 1;
  info.GraphicsPipeline.RTVFormats[0] = format;
  info.GraphicsPipeline.DSVFormat = TEX_FORMAT_UNKNOWN;
  info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
  info.pVS = vs;
  info.pPS = ps;
  SamplerDesc point_desc, linear_desc;
  point_desc.MinFilter = point_desc.MagFilter = point_desc.MipFilter = FILTER_TYPE_POINT;
  point_desc.AddressU = point_desc.AddressV = point_desc.AddressW = TEXTURE_ADDRESS_CLAMP;
  linear_desc.MinFilter = linear_desc.MagFilter = linear_desc.MipFilter = FILTER_TYPE_LINEAR;
  linear_desc.AddressU = linear_desc.AddressV = linear_desc.AddressW = TEXTURE_ADDRESS_CLAMP;
  ImmutableSamplerDesc samplers[2];
  for (int i = 0; i < count; ++i) samplers[i] = {SHADER_TYPE_PIXEL, textures[i], linear[i] ? linear_desc : point_desc};
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
  info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = uint32_t(count);
  device->CreateGraphicsPipelineState(info, &pso);
  if (pso) pso->CreateShaderResourceBinding(&srb, true);
  return bool(srb);
}

bool Ensure(IRenderDevice* device, RefCntAutoPtr<ITexture>& texture, const char* name, uint32_t width, uint32_t height,
            TEXTURE_FORMAT format) {
  if (texture && texture->GetDesc().Width == width && texture->GetDesc().Height == height) return true;
  texture.Release();
  TextureDesc desc;
  desc.Name = name;
  desc.Type = RESOURCE_DIM_TEX_2D;
  desc.Width = width;
  desc.Height = height;
  desc.Format = format;
  desc.Usage = USAGE_DEFAULT;
  desc.BindFlags = BIND_RENDER_TARGET | BIND_SHADER_RESOURCE;
  device->CreateTexture(desc, nullptr, &texture);
  return bool(texture);
}

void Draw(IDeviceContext* context, ITexture* target, IPipelineState* pso, IShaderResourceBinding* srb) {
  ITextureView* rtv = target->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  context->SetRenderTargets(1, &rtv, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport;
  viewport.Width = float(target->GetDesc().Width);
  viewport.Height = float(target->GetDesc().Height);
  viewport.MaxDepth = 1.0f;
  context->SetViewports(1, &viewport, 0, 0);
  context->SetPipelineState(pso);
  context->CommitShaderResources(srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  DrawAttribs draw;
  draw.NumVertices = 3;
  context->Draw(draw);
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
}

void Set(IShaderResourceBinding* srb, const char* name, IDeviceObject* object) {
  if (auto* v = srb->GetVariableByName(SHADER_TYPE_PIXEL, name)) v->Set(object);
}

}  // namespace

// The level, read from the cvar once a frame (renderer.cpp: UpdateFlashLevel) for the draws and the sky to read cheaply.
void UpdateFlashLevel() {
  const std::string v = REXCVAR_GET(native_x_renderer_reduce_flashes);
  g_flash_level.store(v == "minimal" ? 2 : v == "reduced" ? 1 : 0, std::memory_order_relaxed);
}
int FlashLevel() { return g_flash_level.load(std::memory_order_relaxed); }

void SetColourFilter(const float matrix[9]) {
  std::lock_guard lock(g_colour_mutex);
  bool identity = true;
  for (int i = 0; i < 9; ++i) {
    const float want = (i % 4 == 0) ? 1.0f : 0.0f;
    const float m = matrix && std::isfinite(matrix[i]) ? std::clamp(matrix[i], -4.0f, 4.0f) : want;
    g_colour[i] = m;
    if (std::abs(m - want) > 1e-4f) identity = false;
  }
  g_colour_on = !identity;
}

int TestScreenComfortShaders() {
  return int(CompileGlsl(GlslStage::kVertex, kVS, "screen comfort VS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, Source(kTilesPS).c_str(), "screen comfort tiles PS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, Source(kStatePS).c_str(), "screen comfort state PS").empty()) +
         int(CompileGlsl(GlslStage::kPixel, Source(kApplyPS).c_str(), "screen comfort apply PS").empty());
}

bool ScreenComfort::Load(IRenderDevice* device) {
  auto vs = MakeShader(device, SHADER_TYPE_VERTEX, kVS, "NativeXRenderer screen comfort VS");
  auto tiles = MakeShader(device, SHADER_TYPE_PIXEL, Source(kTilesPS), "NativeXRenderer screen comfort tiles PS");
  auto state = MakeShader(device, SHADER_TYPE_PIXEL, Source(kStatePS), "NativeXRenderer screen comfort state PS");
  auto apply = MakeShader(device, SHADER_TYPE_PIXEL, Source(kApplyPS), "NativeXRenderer screen comfort apply PS");
  BufferDesc constants;
  constants.Name = "NativeXRenderer screen comfort constants";
  constants.Size = sizeof(Constants);
  constants.Usage = USAGE_DYNAMIC;
  constants.BindFlags = BIND_UNIFORM_BUFFER;
  constants.CPUAccessFlags = CPU_ACCESS_WRITE;
  device->CreateBuffer(constants, nullptr, &constants_);
  static const char* const kPicture[] = {"pictureTex"};
  static const char* const kState[] = {"lumTex", "lastTex"};
  static const char* const kApply[] = {"pictureTex", "stateTex"};
  static const bool kLinear1[] = {true}, kPoint2[] = {false, false}, kApplyLinear[] = {false, true};
  const bool ok = constants_ &&
                  MakePass(device, "NativeXRenderer screen comfort tiles", vs, tiles, TEX_FORMAT_R32_FLOAT, kPicture,
                           kLinear1, 1, tiles_.pso, tiles_.srb) &&
                  MakePass(device, "NativeXRenderer screen comfort state", vs, state, TEX_FORMAT_RG32_FLOAT, kState,
                           kPoint2, 2, state_.pso, state_.srb) &&
                  MakePass(device, "NativeXRenderer screen comfort apply", vs, apply, TEX_FORMAT_RGBA16_FLOAT, kApply,
                           kApplyLinear, 2, apply_.pso, apply_.srb) &&
                  Ensure(device, measured_, "NativeXRenderer screen comfort tiles", kTilesX, kTilesY, TEX_FORMAT_R32_FLOAT) &&
                  Ensure(device, history_[0], "NativeXRenderer screen comfort state 0", kTilesX, kTilesY, TEX_FORMAT_RG32_FLOAT) &&
                  Ensure(device, history_[1], "NativeXRenderer screen comfort state 1", kTilesX, kTilesY, TEX_FORMAT_RG32_FLOAT);
  if (!ok) REXLOG_ERROR("[native_x_renderer] screen comfort: its passes could not be set up (D1201, D1211)");
  return ok;
}

ITextureView* ScreenComfort::Apply(IRenderDevice* device, IDeviceContext* context, ITextureView* source, uint32_t width,
                                   uint32_t height, bool measure) {
  const int level = FlashLevel();
  float colour[9];
  bool colour_on;
  {
    std::lock_guard lock(g_colour_mutex);
    std::memcpy(colour, g_colour, sizeof(colour));
    colour_on = g_colour_on;
  }
  if (level != logged_level_ || colour_on != logged_colour_) {
    REXLOG_INFO("[native_x_renderer] screen comfort: reduce flashing lights {}, colour filter {} (D1201, D1211)",
                level == 2 ? "minimal" : level == 1 ? "reduced" : "off",
                colour_on ? fmt::format("{:.3f} {:.3f} {:.3f} / {:.3f} {:.3f} {:.3f} / {:.3f} {:.3f} {:.3f}", colour[0],
                                        colour[1], colour[2], colour[3], colour[4], colour[5], colour[6], colour[7],
                                        colour[8])
                          : std::string("off"));
    logged_level_ = level, logged_colour_ = colour_on;
  }
  if (level == 0) have_history_ = false;  // a limiter switched on later starts from the picture as it is
  if ((level == 0 && !colour_on) || !source || !width || !height || tried_ < 0) return nullptr;
  if (tried_ == 0) tried_ = Load(device) ? 1 : -1;
  if (tried_ < 0) return nullptr;
  if (!Ensure(device, output_, "NativeXRenderer screen comfort picture", width, height, TEX_FORMAT_RGBA16_FLOAT)) return nullptr;

  Constants k{};
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c) k.row[r][c] = colour[r * 3 + c];
  const Limits& l = kLimits[std::clamp(level, 0, 2)];
  k.limits[0] = l.d_abs, k.limits[1] = l.d_rel, k.limits[2] = l.d_max, k.limits[3] = l.r_abs;
  const auto now = std::chrono::steady_clock::now();
  float seconds = have_history_ ? std::chrono::duration<float>(now - last_measure_).count() : 0.0f;
  // A long gap (a loading screen's stall, the window hidden): start again from the picture as it is.
  if (seconds > 0.5f) have_history_ = false, seconds = 0.0f;
  k.more[0] = l.r_rel, k.more[1] = std::clamp(seconds, 0.0f, 0.1f), k.more[2] = level > 0 && (have_history_ || measure) ? 1.0f : 0.0f;
  k.more[3] = have_history_ ? 1.0f : 0.0f;
  k.size[0] = float(width), k.size[1] = float(height), k.size[2] = float(kTilesX), k.size[3] = float(kTilesY);
  {
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    std::memcpy(data, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }
  if (level > 0 && measure) {
    // The tiles, then the new state from the last one.
    Set(tiles_.srb, "ComfortConstants", constants_);
    Set(tiles_.srb, "pictureTex", source);
    Draw(context, measured_, tiles_.pso, tiles_.srb);
    const uint32_t next = current_ ^ 1;
    Set(state_.srb, "ComfortConstants", constants_);
    Set(state_.srb, "lumTex", measured_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    Set(state_.srb, "lastTex", history_[current_]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    Draw(context, history_[next], state_.pso, state_.srb);
    current_ = next;
    have_history_ = true;
    last_measure_ = now;
  }
  Set(apply_.srb, "ComfortConstants", constants_);
  Set(apply_.srb, "pictureTex", source);
  Set(apply_.srb, "stateTex", history_[current_]->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  Draw(context, output_, apply_.pso, apply_.srb);
  if (++frames_ == 1)
    REXLOG_INFO("[native_x_renderer] screen comfort: first picture {}x{} ({} x {} tiles)", width, height, kTilesX, kTilesY);
  return output_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
}

}  // namespace native_x_renderer
