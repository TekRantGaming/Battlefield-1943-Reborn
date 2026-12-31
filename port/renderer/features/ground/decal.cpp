// See decal.h, for the licence too.
#include "decal.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <utility>

namespace bf::render::features::ground {

using namespace gfx;

namespace {

#include "decal_spirv.inc"

constexpr float kOverGround = 0.04f;  // metres

struct Constants {
  float wvp[4][4];
  float ndc_scale[4], ndc_offset[4];
  float axes[4];  // the texture's u in the world (x, z), then its up (minus v)
  float info[4];  // the fade's two distances; w 1: the shadow map is read
  float eye[4];
  float to_sun[4], key[4], sky[4], gain[4];
  float cover[9][4];  // the shadow map's three cascades, three rows each
  float terrain_scale[4], terrain_offset[4], terrain_uv[4], terrain_height[4];  // w 1: the heightmap is read
};

}  // namespace

std::vector<std::vector<uint8_t>> halvings(std::vector<uint8_t> rgba, uint32_t width, uint32_t height) {
  std::vector<std::vector<uint8_t>> out;
  out.push_back(std::move(rgba));
  while (width > 1 || height > 1) {
    const uint32_t w = std::max(1u, width / 2), h = std::max(1u, height / 2);
    const std::vector<uint8_t>& from = out.back();
    std::vector<uint8_t> to(size_t(w) * h * 4);
    for (uint32_t y = 0; y < h; ++y) {
      const uint8_t* rows[2] = {&from[size_t(std::min(height - 1, y * 2)) * width * 4],
                                &from[size_t(std::min(height - 1, y * 2 + 1)) * width * 4]};
      for (uint32_t x = 0; x < w; ++x) {
        const size_t left = size_t(std::min(width - 1, x * 2)) * 4, right = size_t(std::min(width - 1, x * 2 + 1)) * 4;
        for (size_t c = 0; c < 4; ++c) {
          to[(size_t(y) * w + x) * 4 + c] =
              uint8_t((rows[0][left + c] + rows[0][right + c] + rows[1][left + c] + rows[1][right + c] + 2) / 4);
        }
      }
    }
    out.push_back(std::move(to));
    width = w;
    height = h;
  }
  return out;
}

void Decal::set(api::GroundDecalSet drawing) {
  drawing_ = std::move(drawing);
  reach_ = Reach();
  const std::vector<float>& v = drawing_.vertices;
  if (v.size() >= 5) {
    float low[2] = {v[0], v[2]}, high[2] = {v[0], v[2]};
    for (size_t i = 0; i + 4 < v.size(); i += 5) {
      const float at[2] = {v[i], v[i + 2]};
      for (int k = 0; k < 2; ++k) low[k] = std::min(low[k], at[k]), high[k] = std::max(high[k], at[k]);
    }
    for (int k = 0; k < 2; ++k) reach_.middle[k] = (low[k] + high[k]) * 0.5f;
    reach_.radius = std::hypot(high[0] - low[0], high[1] - low[1]) * 0.5f;
  }
  reach_.fade_to = std::max(drawing_.fade_to, drawing_.fade_from + 1.0f);
  made_ = false;
  vertices_ = 0;
  texture_.Release();
  mesh_.Release();
}

bool Decal::programs(IRenderDevice& device) {
  vertex_ = make_shader(device, SHADER_TYPE_VERTEX, "ground drawing vs", kSpv_decal_vs);
  pixel_ = make_shader(device, SHADER_TYPE_PIXEL, "ground drawing ps", kSpv_decal_ps);
  return vertex_ && pixel_;
}

void Decal::rehearse(IRenderDevice& device, const Into& into) {
  Decal trial;
  if (trial.programs(device)) trial.pipeline_for(device, into);
}

bool Decal::start(IRenderDevice& device) {
  if (tried_) return ready_;
  tried_ = true;
  BufferDesc desc;
  desc.Name = "ground drawing";
  desc.Usage = USAGE_DYNAMIC;
  desc.BindFlags = BIND_UNIFORM_BUFFER;
  desc.CPUAccessFlags = CPU_ACCESS_WRITE;
  desc.Size = sizeof(Constants);
  device.CreateBuffer(desc, nullptr, &constants_);
  TextureDesc none;
  none.Name = "ground drawing: no map";
  none.Type = RESOURCE_DIM_TEX_2D_ARRAY;
  none.Width = none.Height = 1;
  none.ArraySize = 3;
  none.Format = TEX_FORMAT_R32_FLOAT;
  none.Usage = USAGE_IMMUTABLE;
  none.BindFlags = BIND_SHADER_RESOURCE;
  const float one = 1.0f;
  const TextureSubResData layers[3] = {{&one, 4}, {&one, 4}, {&one, 4}};
  const TextureData data(layers, 3);
  device.CreateTexture(none, &data, &nothing_);
  return ready_ = programs(device) && constants_ && nothing_;
}

// The texture with its smaller levels, and the mesh: two vec4 a vertex, its place with the height over the ground, and
// its u and v.
bool Decal::make(IRenderDevice& device) {
  if (made_) return texture_ && mesh_;
  made_ = true;
  if (!any()) return false;
  uint32_t width = drawing_.width, height = drawing_.height;
  if (!width || !height || drawing_.rgba.size() < size_t(width) * height * 4) return false;
  const std::vector<std::vector<uint8_t>> levels = halvings(drawing_.rgba, width, height);
  std::vector<TextureSubResData> parts;
  for (size_t i = 0; i < levels.size(); ++i) parts.push_back({levels[i].data(), uint64_t(std::max(width >> i, 1u)) * 4});
  TextureDesc desc;
  desc.Name = "ground drawing";
  desc.Type = RESOURCE_DIM_TEX_2D;
  desc.Width = width;
  desc.Height = height;
  desc.MipLevels = uint32_t(levels.size());
  desc.Format = TEX_FORMAT_RGBA8_UNORM;
  desc.Usage = USAGE_IMMUTABLE;
  desc.BindFlags = BIND_SHADER_RESOURCE;
  const TextureData data(parts.data(), uint32_t(parts.size()));
  device.CreateTexture(desc, &data, &texture_);

  std::vector<float> mesh;
  mesh.reserve(drawing_.vertices.size() / 5 * 8);
  for (size_t i = 0; i + 4 < drawing_.vertices.size(); i += 5) {
    const float* v = &drawing_.vertices[i];
    const float words[8] = {v[0], v[1], v[2], kOverGround, v[3], v[4], 0.0f, 0.0f};
    mesh.insert(mesh.end(), words, words + 8);
  }
  BufferDesc buffer;
  buffer.Name = "ground drawing mesh";
  buffer.Usage = USAGE_IMMUTABLE;
  buffer.BindFlags = BIND_SHADER_RESOURCE;
  buffer.Mode = BUFFER_MODE_STRUCTURED;
  buffer.ElementByteStride = 16;
  buffer.Size = mesh.size() * sizeof(float);
  const BufferData words(mesh.data(), buffer.Size);
  device.CreateBuffer(buffer, &words, &mesh_);
  if (!texture_ || !mesh_) {
    texture_.Release();
    mesh_.Release();
    return false;
  }
  vertices_ = uint32_t(mesh.size() / 8);
  return true;
}

bool Decal::pipeline_for(IRenderDevice& device, const Into& into) {
  if (binding_ && into_ == into) return true;
  binding_.Release();
  pipeline_.Release();
  into_ = into;
  GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = "ground drawing";
  info.GraphicsPipeline.NumRenderTargets = 1;
  info.GraphicsPipeline.RTVFormats[0] = into.color;
  info.GraphicsPipeline.DSVFormat = into.depth;
  info.GraphicsPipeline.SmplDesc.Count = into.samples;
  info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable = False;
  info.GraphicsPipeline.DepthStencilDesc.DepthFunc = COMPARISON_FUNCTION(into.depth_compare);
  // Twice the product of the two colours: a half keeps the scene's.
  RenderTargetBlendDesc& blend = info.GraphicsPipeline.BlendDesc.RenderTargets[0];
  blend.BlendEnable = True;
  blend.SrcBlend = BLEND_FACTOR_DEST_COLOR;
  blend.DestBlend = BLEND_FACTOR_SRC_COLOR;
  blend.SrcBlendAlpha = BLEND_FACTOR_ZERO;
  blend.DestBlendAlpha = BLEND_FACTOR_ONE;
  blend.RenderTargetWriteMask = COLOR_MASK_RGB;  // (the scene's alpha stays)
  info.pVS = vertex_;
  info.pPS = pixel_;
  SamplerDesc fine;
  fine.MinFilter = fine.MagFilter = fine.MipFilter = FILTER_TYPE_ANISOTROPIC;
  fine.MaxAnisotropy = 8;
  SamplerDesc point;
  point.MinFilter = point.MagFilter = point.MipFilter = FILTER_TYPE_POINT;
  ImmutableSamplerDesc samplers[] = {{SHADER_TYPE_PIXEL, "t_decal", fine},
                                     {SHADER_TYPE_PIXEL, "t_cover", point},
                                     {SHADER_TYPE_VERTEX, "g_height", point}};
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
  info.PSODesc.ResourceLayout.ImmutableSamplers = samplers;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = uint32_t(std::size(samplers));
  device.CreateGraphicsPipelineState(info, &pipeline_);
  if (!pipeline_) return false;
  pipeline_->CreateShaderResourceBinding(&binding_, true);
  if (!binding_) return false;
  for (const SHADER_TYPE stage : {SHADER_TYPE_VERTEX, SHADER_TYPE_PIXEL}) {
    if (auto* v = binding_->GetVariableByName(stage, "DecalConstants")) v->Set(constants_);
  }
  return true;
}

bool Decal::draw(IRenderDevice& device, IDeviceContext& context, const Scene& scene) {
  const Terrain* terrain = scene.terrain;
  if (!any() || !terrain || !terrain->part_count || !scene.color || !scene.depth ||
      !start(device) || !make(device) ||
      !pipeline_for(device, {scene.color->GetDesc().Format, scene.depth->GetDesc().Format,
                             scene.color->GetDesc().SampleCount, terrain->depth_compare})) {
    return false;
  }
  Constants k{};
  k.axes[0] = drawing_.right[0];
  k.axes[1] = drawing_.right[1];
  k.axes[2] = drawing_.up[0];
  k.axes[3] = drawing_.up[1];
  k.info[0] = drawing_.fade_from;
  k.info[1] = std::max(drawing_.fade_to, drawing_.fade_from + 1.0f);
  const bool shadowed = scene.shadow && scene.cascades;
  k.info[3] = shadowed ? 1.0f : 0.0f;
  if (scene.cascades) std::memcpy(k.cover, scene.cascades, sizeof(k.cover));
  if (scene.height) {
    std::memcpy(k.terrain_scale, terrain->scale, sizeof(k.terrain_scale));
    std::memcpy(k.terrain_offset, terrain->offset, sizeof(k.terrain_offset));
    std::memcpy(k.terrain_uv, terrain->uv, sizeof(k.terrain_uv));
    k.terrain_height[0] = scene.height_decode;
    k.terrain_height[1] = float(std::max(terrain->height_size, 1u));
    k.terrain_height[3] = 1.0f;
  }
  // Toward the sun, or the moon once it is well down: the moon stands opposite.
  const float degree = 3.14159265f / 180.0f;
  const float elevation = scene.light.sun_elevation * degree;
  const float azimuth = (scene.noon_azimuth - scene.light.sun_turn) * degree;
  const float side = scene.light.sun_elevation < -3.0f ? -1.0f : 1.0f;
  k.to_sun[0] = side * (std::cos(elevation) * std::sin(azimuth));
  k.to_sun[1] = side * std::sin(elevation);
  k.to_sun[2] = side * (std::cos(elevation) * std::cos(azimuth));
  for (int i = 0; i < 3; ++i) {
    k.key[i] = light_channel(scene.light.key[i]);
    k.sky[i] = light_channel(scene.light.sky[i]);
  }
  k.gain[0] = kSunGain;
  k.gain[1] = kSkyGain;

  ITextureView* target = scene.color->GetDefaultView(TEXTURE_VIEW_RENDER_TARGET);
  context.SetRenderTargets(1, &target, scene.depth->GetDefaultView(TEXTURE_VIEW_DEPTH_STENCIL),
                           RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context.SetPipelineState(pipeline_);
  ITextureView* const none = nothing_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
  binding_->GetVariableByName(SHADER_TYPE_VERTEX, "DecalVerts")->Set(mesh_->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
  binding_->GetVariableByName(SHADER_TYPE_PIXEL, "t_decal")->Set(texture_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  binding_->GetVariableByName(SHADER_TYPE_VERTEX, "g_height")->Set(scene.height ? scene.height : none);
  binding_->GetVariableByName(SHADER_TYPE_PIXEL, "t_cover")->Set(shadowed ? scene.shadow : none);
  bool drawn = false;
  for (uint32_t p = 0; p < std::min<uint32_t>(terrain->part_count, uint32_t(std::size(terrain->parts))); ++p) {
    const Terrain::Part& part = terrain->parts[p];
    float eye[3];
    if (!eye_of(part.wvp, eye)) continue;
    std::memcpy(k.wvp, part.wvp, sizeof(k.wvp));
    std::copy(eye, eye + 3, k.eye);
    std::copy(part.ndc_scale, part.ndc_scale + 3, k.ndc_scale);
    std::copy(part.ndc_offset, part.ndc_offset + 3, k.ndc_offset);
    void* mapped = nullptr;
    context.MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, mapped);
    if (!mapped) continue;
    std::memcpy(mapped, &k, sizeof(k));
    context.UnmapBuffer(constants_, MAP_WRITE);
    context.SetViewports(1, &part.viewport, 0, 0);
    context.SetScissorRects(1, &part.scissor, 0, 0);
    context.CommitShaderResources(binding_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context.Draw(DrawAttribs(vertices_, DRAW_FLAG_VERIFY_ALL));
    drawn = true;
  }
  context.SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  return drawn;
}

void Decal::release() { *this = Decal(); }

}  // namespace bf::render::features::ground
