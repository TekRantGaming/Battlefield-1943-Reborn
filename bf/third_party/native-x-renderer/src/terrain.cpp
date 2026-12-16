// NativeXRenderer - see terrain.h.

#include "terrain.h"

#include "glsl.h"

#include <native_x_renderer/native_x_renderer.h>
#include <rex/logging.h>

#include <cmath>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

namespace native_x_renderer {

using namespace Diligent;

namespace {

// std140, as the shader's TerrainProbeConstants.
struct Constants {
  float scale[4], offset[4], uv[4];  // the terrain draw's c20, c21, c22
  float target[4];                   // z: the heightmap's size
  float decode[4];  // x: how the heightmap's view holds the guest's 16 bits: 0 as they are, 1 half float, 2 snorm
  float probe[4];   // x, z, asked (1), its number
};

// One thread: the ground's height at the point asked for, written with its number. The heightmap is the guest's k_16
// (unsigned normalized) whose bits the host texture holds as R16_FLOAT (RenderDoc: texel 0.1018 where the terrain's
// vertex is at 181.70 = 0.18170 x 1000, and 0.1018 is the half float 0x2E84 = 11908 / 65535): the bits are read back,
// and filtered here (bilinear) as the guest's values.
constexpr const char* kProbeCS = R"GLSL(#version 450
layout(local_size_x = 1) in;
layout(std140, set = 0, binding = 0) uniform TerrainProbeConstants {
  vec4 k_scale, k_offset, k_uv;
  vec4 k_target;
  vec4 k_decode;
  vec4 k_probe;
};
layout(set = 0, binding = 1) uniform sampler2DArray g_height;
layout(std430, set = 0, binding = 2) writeonly buffer TerrainProbeResult { uint g_result[]; };
float Texel(ivec2 p) {
  int n = int(k_target.z);
  p = clamp(p, ivec2(0), ivec2(n - 1));
  float h = texelFetch(g_height, ivec3(p, 0), 0).r;
  if (k_decode.x == 1.0) return float(packHalf2x16(vec2(h, 0.0)) & 0xFFFFu) / 65535.0;
  if (k_decode.x == 2.0) {
    float b = round(h * 32767.0);
    return (b < 0.0 ? b + 65536.0 : b) / 65535.0;
  }
  return h;
}
float Height(vec2 xz) {
  vec2 g = (xz - k_offset.xz) / k_scale.xz;
  vec2 t = (g * k_uv.xy + k_uv.zw) * k_target.z - 0.5;
  ivec2 i = ivec2(floor(t));
  vec2 f = t - vec2(i);
  float a = mix(Texel(i), Texel(i + ivec2(1, 0)), f.x);
  float b = mix(Texel(i + ivec2(0, 1)), Texel(i + ivec2(1, 1)), f.x);
  return mix(a, b, f.y) * k_scale.y + k_offset.y;
}
void main() {
  g_result[0] = uint(k_probe.w);
  g_result[1] = floatBitsToUint(Height(k_probe.xy));
}
)GLSL";

// A ground height asked for (GroundProbe), answered a few frames later (GroundProbeResult).
struct Probe {
  std::mutex mutex;
  float x = 0, z = 0, ground = 0;
  uint32_t id = 0;
  bool asked = false, answered = false;
  // The last answer to a GroundProbe, kept apart from the ask: D205's camera asks (CameraGround, every frame while
  // the snow reaches the ground, D541) take the probe again at once and would put their number in place of it.
  uint32_t answer_id = 0;
  float answer = 0;
} g_probe;

// D205: the ground under the camera, for the turned shadows' pivot. Asked through the same probe whenever it is free
// (the developer tour's asks come first), with numbers from 2^23 up (a float holds them exactly; the tour's are small).
constexpr uint32_t kCameraProbeBase = 0x800000;
struct CameraGroundAnswer {
  float x = 0, z = 0, ground = 0;  // where it was last answered for, and the height
  bool valid = false;
  uint32_t next = 0;
} g_camera_ground;

}  // namespace

void GroundProbe(float x, float z, uint32_t id) {
  std::lock_guard lock(g_probe.mutex);
  g_probe.x = x, g_probe.z = z, g_probe.id = id;
  g_probe.asked = true, g_probe.answered = false;
}

bool GroundProbeResult(uint32_t* id, float* ground) {
  std::lock_guard lock(g_probe.mutex);
  if (!g_probe.answered) return false;
  *id = g_probe.answer_id, *ground = g_probe.answer;  // D909: the answer kept apart from the next ask
  g_probe.answered = false;  // D831: taken once, then the probe is free for the camera's (below)
  return true;
}

bool CameraGround(float x, float z, float* ground) {
  std::lock_guard lock(g_probe.mutex);
  // D831: not while an answer to GroundProbe waits to be read: its id changed here, the asker never matched its answer
  // and never asked again (the developer tour stood still in every storm, where the turned shadows ask each frame).
  if (!g_probe.asked && !g_probe.answered) {
    g_probe.x = x, g_probe.z = z, g_probe.id = kCameraProbeBase + (g_camera_ground.next++ & 0x3FFFFF);
    g_probe.asked = true;
  }
  // An answer for a place within 40 m (a plane flies that in a few frames; the probe answers within a few).
  const CameraGroundAnswer& c = g_camera_ground;
  if (!c.valid || std::hypot(c.x - x, c.z - z) > 40.0f) return false;
  *ground = c.ground;
  return true;
}

bool TerrainProbe::Initialize(IRenderDevice* device) {
  BufferDesc constants;
  constants.Name = "NativeXRenderer terrain probe constants";
  constants.Size = sizeof(Constants);
  constants.Usage = USAGE_DYNAMIC;
  constants.BindFlags = BIND_UNIFORM_BUFFER;
  constants.CPUAccessFlags = CPU_ACCESS_WRITE;
  device->CreateBuffer(constants, nullptr, &constants_);
  BufferDesc result;
  result.Name = "NativeXRenderer terrain probe result";
  result.Size = 16;
  result.BindFlags = BIND_UNORDERED_ACCESS;
  result.Mode = BUFFER_MODE_RAW;
  device->CreateBuffer(result, nullptr, &result_);
  BufferDesc read;
  read.Name = "NativeXRenderer terrain probe read back";
  read.Size = 16;
  read.Usage = USAGE_STAGING;
  read.CPUAccessFlags = CPU_ACCESS_READ;
  device->CreateBuffer(read, nullptr, &read_);
  RefCntAutoPtr<IShader> shader;
  {
    std::vector<uint32_t> spirv = CompileGlsl(GlslStage::kCompute, kProbeCS, "terrain probe");
    if (!spirv.empty()) {
      ShaderCreateInfo info;
      info.Desc.Name = "NativeXRenderer terrain probe";
      info.Desc.ShaderType = SHADER_TYPE_COMPUTE;
      info.Desc.UseCombinedTextureSamplers = true;
      info.ByteCode = spirv.data();
      info.ByteCodeSize = spirv.size() * sizeof(uint32_t);
      device->CreateShader(info, &shader);
    }
  }
  if (!constants_ || !result_ || !read_ || !shader) {
    REXLOG_ERROR("[native_x_renderer] terrain probe: could not be set up");
    return false;
  }
  ComputePipelineStateCreateInfo info;
  info.PSODesc.Name = "NativeXRenderer terrain probe";
  info.PSODesc.PipelineType = PIPELINE_TYPE_COMPUTE;
  info.pCS = shader;
  ShaderResourceVariableDesc variables[] = {{SHADER_TYPE_COMPUTE, "g_height", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC}};
  SamplerDesc point;
  point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
  point.AddressU = point.AddressV = point.AddressW = TEXTURE_ADDRESS_CLAMP;
  ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_COMPUTE, "g_height", point}};
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
  info.PSODesc.ResourceLayout.Variables = variables;
  info.PSODesc.ResourceLayout.NumVariables = uint32_t(std::size(variables));
  info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = uint32_t(std::size(samplers));
  device->CreateComputePipelineState(info, &pso_);
  if (!pso_) {
    REXLOG_ERROR("[native_x_renderer] terrain probe: no pipeline");
    return false;
  }
  if (auto* v = pso_->GetStaticVariableByName(SHADER_TYPE_COMPUTE, "TerrainProbeConstants")) v->Set(constants_);
  if (auto* v = pso_->GetStaticVariableByName(SHADER_TYPE_COMPUTE, "TerrainProbeResult"))
    v->Set(result_->GetDefaultView(BUFFER_VIEW_UNORDERED_ACCESS));
  pso_->CreateShaderResourceBinding(&srb_, true);
  return srb_ != nullptr;
}

bool TerrainProbe::Run(IDeviceContext* context, const TerrainFrame& t, uint64_t frame) {
  if (!srb_ || !context) return false;
  // The answer sent a few frames ago, if the GPU has it (never waiting).
  if (sent_ && frame >= read_at_) {
    void* data = nullptr;
    context->MapBuffer(read_, MAP_READ, MAP_FLAG_DO_NOT_WAIT, data);
    if (data) {
      uint32_t v[2];
      std::memcpy(v, data, sizeof(v));
      context->UnmapBuffer(read_, MAP_READ);
      float ground;
      std::memcpy(&ground, &v[1], 4);
      std::lock_guard lock(g_probe.mutex);
      if (v[0] == g_probe.id && v[0] >= kCameraProbeBase) {  // D205: the camera's ground
        g_probe.asked = false;
        if (std::isfinite(ground) && ground > -1000.0f && ground < 5000.0f)
          g_camera_ground.x = g_probe.x, g_camera_ground.z = g_probe.z, g_camera_ground.ground = ground,
          g_camera_ground.valid = true;
      } else if (v[0] == g_probe.id) {
        g_probe.asked = false, g_probe.answered = true, g_probe.ground = ground;
        g_probe.answer_id = v[0], g_probe.answer = ground;
      }
      sent_ = false;
    }
  }
  if (sent_ || !t.valid || !t.height || !t.height_size) return false;
  Constants k{};
  {
    std::lock_guard lock(g_probe.mutex);
    if (!g_probe.asked) return false;
    k.probe[0] = g_probe.x, k.probe[1] = g_probe.z, k.probe[2] = 1.0f, k.probe[3] = float(g_probe.id);
  }
  std::memcpy(k.scale, t.scale, 16);
  std::memcpy(k.offset, t.offset, 16);
  std::memcpy(k.uv, t.uv, 16);
  k.target[2] = float(t.height_size);
  const TEXTURE_FORMAT f = t.height->GetDesc().Format;
  k.decode[0] = !t.height_unorm ? 0.0f : f == TEX_FORMAT_R16_FLOAT ? 1.0f : f == TEX_FORMAT_R16_SNORM ? 2.0f : 0.0f;
  {
    void* data = nullptr;
    context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
    if (!data) return false;
    std::memcpy(data, &k, sizeof(k));
    context->UnmapBuffer(constants_, MAP_WRITE);
  }
  if (auto* v = srb_->GetVariableByName(SHADER_TYPE_COMPUTE, "g_height")) v->Set(t.height);
  context->SetPipelineState(pso_);
  context->CommitShaderResources(srb_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->DispatchCompute(DispatchComputeAttribs(1, 1, 1));
  context->CopyBuffer(result_, 0, RESOURCE_STATE_TRANSITION_MODE_TRANSITION, read_, 0, 8,
                      RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  sent_ = true;
  read_at_ = frame + 3;
  return true;
}

}  // namespace native_x_renderer
