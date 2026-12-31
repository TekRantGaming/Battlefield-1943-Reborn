// SPDX-License-Identifier: MIT OR Apache-2.0
// From NativeXRenderer christmas_models.cpp of 1943 Reborn 0.4.8.12 (MIT, LICENSE-NativeXRenderer beside
// this file), moved to our own GPU layer.
// NativeXRenderer - see christmas_models.h (D417).

#include "models.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <thread>

#include "../../sync/src/thread_name.h"
#include "files.h"
#include "glb.h"
#include "mips.h"

using namespace bf::render::gfx;

namespace bf::render::event {

namespace {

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
  uint32_t first[4];  // the first instance of this draw
};

// An RGBA8 texture with its mips, sRGB when it is colour.
RefCntAutoPtr<ITexture> MakeTexture(IRenderDevice* device, GlbImage image, bool srgb, const char* name) {
  RefCntAutoPtr<ITexture> texture;
  if (!image.width || !image.height || image.rgba.size() < size_t(image.width) * image.height * 4) return texture;
  const Mips levels = make_mips(std::move(image.rgba), image.width, image.height, srgb ? &gamma_curve() : nullptr);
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
  return MakeTexture(device, std::move(one), false, name);
}

}  // namespace

ChristmasModels& XmasModels() {
  static ChristmasModels models;
  return models;
}

ChristmasModels::~ChristmasModels() = default;

int ChristmasModels::Find(const char* name) {
  if (!Start(device_)) return -1;
  for (size_t i = 0; i < models_.size(); ++i)
    if (models_[i]->name == name) return int(i);
  models_.push_back(std::make_unique<Model>());
  Model* const model = models_.back().get();
  model->name = name;
  // On a thread of its own, so that no frame waits for it: its pictures are packed, and each gets its mips.
  std::thread([device = device_, model] {
    name_this_thread("BF Event files");
    Read(device, *model);
  }).detach();
  return int(models_.size() - 1);
}

bool ChristmasModels::Ready(int model) const {
  return model >= 0 && size_t(model) < models_.size() && models_[size_t(model)]->there.load(std::memory_order_acquire);
}

void ChristmasModels::Add(int model, const float rows[12], const float tint[3], uint8_t mode, float glow) {
  if (!Ready(model) || instances_.size() >= 4096) return;
  Instance in;
  in.model = model;
  std::memcpy(in.data, rows, 12 * sizeof(float));
  in.data[12] = tint ? tint[0] : 1.0f, in.data[13] = tint ? tint[1] : 1.0f, in.data[14] = tint ? tint[2] : 1.0f;
  in.data[15] = std::floor(std::clamp(glow, 0.0f, 100.0f) * 4.0f) + float(mode & 3) / 4.0f;
  instances_.push_back(in);
}

bool ChristmasModels::Start(IRenderDevice* device) {
  if (!device) return false;
  if (!tried_) {
    tried_ = true;
    device_ = device;
    vs_ = weather::MakeShader(device, "xmas_models_vs");
    ps_ = weather::MakeShader(device, "xmas_models_ps");
    BufferDesc desc;
    desc.Usage = USAGE_DYNAMIC;
    desc.BindFlags = BIND_UNIFORM_BUFFER;
    desc.CPUAccessFlags = CPU_ACCESS_WRITE;
    desc.Name = "Christmas models frame";
    desc.Size = sizeof(FrameConstants);
    device->CreateBuffer(desc, nullptr, &frame_constants_);
    desc.Name = "Christmas models part";
    desc.Size = sizeof(PartConstants);
    device->CreateBuffer(desc, nullptr, &part_constants_);
    white_ = Plain(device, 255, 255, 255, 255, "Christmas models white");
    flat_normal_ = Plain(device, 128, 128, 255, 255, "Christmas models flat normal");
    black_ = Plain(device, 0, 0, 0, 255, "Christmas models black");
    ready_ = vs_ && ps_ && frame_constants_ && part_constants_ && white_ && flat_normal_ && black_;
    if (!ready_) REXLOG_ERROR("event: Christmas models (D417): could not start (shaders or buffers)");
  }
  return ready_;
}

// Its triangles and its pictures, into the card's memory.
void ChristmasModels::Read(IRenderDevice* device, Model& model) {
  const auto from = std::chrono::steady_clock::now();
  const auto ms = [&] { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count(); };
  const std::filesystem::path path = event_folder() / model.name;
  const std::vector<uint8_t> bytes = read_file(path);
  GlbModel glb;
  std::string error = "no such file, or an empty one";
  if (bytes.empty() || !ReadGlb(bytes.data(), bytes.size(), glb, &error)) {
    REXLOG_WARN("event: Christmas models (D417): {} could not be read: {}", path_text(path), error);
    return;
  }
  const double read_ms = ms();
  std::vector<float> vertices;
  for (const GlbPart& p : glb.parts) {
    Part part{};
    part.first_index = uint32_t(vertices.size() / 8);
    part.index_count = uint32_t(p.indices.size());
    std::memcpy(part.base, p.base, sizeof(part.base));
    part.emissive[0] = p.emissive[0], part.emissive[1] = p.emissive[1], part.emissive[2] = p.emissive[2];
    part.pbr[0] = p.metallic, part.pbr[1] = p.roughness, part.pbr[2] = p.alpha_cutoff, part.pbr[3] = p.normal_scale;
    part.textures[0] = p.base_image, part.textures[1] = p.metal_rough_image;
    part.textures[2] = p.normal_image, part.textures[3] = p.emissive_image;
    for (int t = 0; t < 4; ++t) part.flags[t] = part.textures[t] >= 0 ? 1.0f : 0.0f;
    vertices.reserve(vertices.size() + p.indices.size() * 8);
    for (const uint32_t i : p.indices)
      if (size_t(i) * 8 + 8 <= p.vertices.size())
        vertices.insert(vertices.end(), p.vertices.begin() + i * 8, p.vertices.begin() + i * 8 + 8);
      else
        vertices.insert(vertices.end(), 8, 0.0f);
    model.parts.push_back(part);
  }
  // Each picture as sRGB when a part takes it as a base colour or emissive texture, else as it is.
  std::vector<bool> srgb(glb.images.size());
  for (const Part& p : model.parts) {
    if (p.textures[0] >= 0) srgb[size_t(p.textures[0])] = true;
    if (p.textures[3] >= 0) srgb[size_t(p.textures[3])] = true;
  }
  const size_t pictures = glb.images.size();
  for (size_t i = 0; i < pictures; ++i)
    model.textures.push_back(MakeTexture(device, std::move(glb.images[i]), srgb[i], "Christmas model texture"));
  BufferDesc desc;
  desc.Usage = USAGE_IMMUTABLE;
  desc.Name = "Christmas model vertices";
  desc.BindFlags = BIND_SHADER_RESOURCE;
  desc.Mode = BUFFER_MODE_STRUCTURED;
  desc.ElementByteStride = 16;
  desc.Size = vertices.size() * sizeof(float);
  BufferData data{vertices.data(), desc.Size};
  device->CreateBuffer(desc, &data, &model.vertices);
  if (!model.vertices) {
    REXLOG_ERROR("event: Christmas models (D417): {}: its buffer could not be made", model.name);
    return;
  }
  std::memcpy(model.min, glb.min, sizeof(model.min)), std::memcpy(model.max, glb.max, sizeof(model.max));
  model.there.store(true, std::memory_order_release);
  REXLOG_INFO("event: Christmas models (D417): {} read in {:.0f} ms, given to the card in {:.0f} ms: {} parts, {} "
              "triangles, {} textures, {:.2f} x {:.2f} x {:.2f} m",
              model.name, read_ms, ms() - read_ms, model.parts.size(), glb.triangles, pictures, glb.max[0] - glb.min[0],
              glb.max[1] - glb.min[1], glb.max[2] - glb.min[2]);
}

void ChristmasModels::Ahead(IRenderDevice* device, const Into& scene, Recipes& recipes) {
  if (!Start(device)) return;
  Describe(scene, [&](const GraphicsPipelineStateCreateInfo& info) { recipes.push_back(IRenderDevice::recipe(info)); });
}

void ChristmasModels::Describe(const Into& into, const Described& use) {
  GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = "Christmas models";
  info.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
  info.GraphicsPipeline.NumRenderTargets = 1;
  info.GraphicsPipeline.RTVFormats[0] = into.color;
  info.GraphicsPipeline.DSVFormat = into.depth;
  info.GraphicsPipeline.SmplDesc.Count = into.samples;
  info.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  // (glTF's front faces are counter-clockwise; the level's clip space, as the game's, may mirror: none culled when
  // the material says so, else the back faces by the winding the terrain's projection gives.)
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.RasterizerDesc.DepthClipEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthWriteEnable = True;
  info.GraphicsPipeline.DepthStencilDesc.DepthFunc = COMPARISON_FUNCTION(into.depth_func);
  info.GraphicsPipeline.BlendDesc.RenderTargets[0].RenderTargetWriteMask = COLOR_MASK_RGB;  // (the target's alpha kept)
  info.pVS = vs_;
  info.pPS = ps_;
  ShaderResourceVariableDesc variables[] = {{SHADER_TYPE_VERTEX, "ModelInstances", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
                                            {SHADER_TYPE_VERTEX, "ModelVertices", SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC},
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
  use(info);
}

ChristmasModels::Pass* ChristmasModels::GetPass(const Into& into) {
  const auto [at, first] = passes_.try_emplace(into);
  Pass& pass = at->second;
  if (!first) return pass.srb ? &pass : nullptr;
  Describe(into, [&](const GraphicsPipelineStateCreateInfo& info) { device_->CreateGraphicsPipelineState(info, &pass.pso); });
  if (!pass.pso) {
    REXLOG_ERROR("event: Christmas models (D417): no pipeline for formats {} {}", int(into.color), int(into.depth));
    return nullptr;
  }
  for (SHADER_TYPE stage : {SHADER_TYPE_VERTEX, SHADER_TYPE_PIXEL}) {
    if (auto* v = pass.pso->GetStaticVariableByName(stage, "ModelFrame")) v->Set(frame_constants_);
    if (auto* v = pass.pso->GetStaticVariableByName(stage, "ModelPart")) v->Set(part_constants_);
  }
  pass.pso->CreateShaderResourceBinding(&pass.srb, true);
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
  std::stable_sort(instances_.begin(), instances_.end(), [](const Instance& a, const Instance& b) { return a.model < b.model; });
  // What each partition's camera can show of them, in their order.
  for (Instance& in : instances_) {
    const Model& m = *models_[size_t(in.model)];
    for (int r = 0; r < 3; ++r) {
      const float* const row = in.data + r * 4;
      in.box.middle[r] = row[3];
      for (int c = 0; c < 3; ++c) {
        in.box.middle[r] += row[c] * 0.5f * (m.min[c] + m.max[c]);
        in.box.half[c][r] = row[c] * 0.5f * (m.max[c] - m.min[c]);
      }
    }
  }
  shown_.clear(), runs_.clear();
  for (uint32_t p = 0; p < t.partition_count && p < t.partitions.size(); ++p) {
    const InView in_view(t.partitions[p]);
    const int only = t.partitions[p].only_model;
    for (uint32_t i = 0; i < instances_.size(); ++i) {
      const Instance& in = instances_[i];
      if ((only >= 0 && in.model != only) || !in_view(in.box)) continue;
      if (runs_.empty() || runs_.back().partition != p || runs_.back().model != uint32_t(in.model))
        runs_.push_back({p, uint32_t(in.model), uint32_t(shown_.size()), 0});
      ++runs_.back().count;
      shown_.push_back(i);
    }
  }
  if (shown_.empty()) return false;
  drawn_ += shown_.size();
  if (instance_capacity_ < shown_.size()) {
    instance_capacity_ = std::max<uint32_t>(256, uint32_t(shown_.size()) * 2);
    instance_buffer_.Release();
    BufferDesc desc;
    desc.Name = "Christmas model instances";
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
    for (size_t i = 0; i < shown_.size(); ++i)
      std::memcpy(static_cast<uint8_t*>(mapped) + i * sizeof(Instance::data), instances_[shown_[i]].data, sizeof(Instance::data));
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

  Pass* const pass = GetPass(into(color_rtv, depth_dsv, t.depth_func));
  if (!pass) return false;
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
            "event: Christmas models (D417): partition {} (depths {:.4f} to {:.4f}): model {} at ({:.2f}, "
            "{:.2f}, {:.2f}) scale {:.2f}: on the screen at ({:.2f}, {:.2f}, depth {:.3f}, w {:.2f}); viewport {} {} "
            "{}x{}",
            p, t.partitions[p].viewport.MinDepth, t.partitions[p].viewport.MaxDepth, in.model, in.data[3], in.data[7],
            in.data[11], in.data[5], c[0] / c[3], c[1] / c[3], c[2] / c[3], c[3], t.partitions[p].viewport.TopLeftX,
            t.partitions[p].viewport.TopLeftY, t.partitions[p].viewport.Width, t.partitions[p].viewport.Height);
      }
  }
  bool drew = false;
  for (size_t at = 0; at < runs_.size();) {
    const uint32_t p = runs_[at].partition;
    size_t last = at;
    while (last < runs_.size() && runs_[last].partition == p) ++last;
    const TerrainFrame::Partition& part = t.partitions[p];
    std::memcpy(k.wvp, part.wvp, sizeof(k.wvp));
    for (int i = 0; i < 3; ++i) k.ndc_scale[i] = part.ndc_scale[i], k.ndc_offset[i] = part.ndc_offset[i];
    {
      void* mapped = nullptr;
      context->MapBuffer(frame_constants_, MAP_WRITE, MAP_FLAG_DISCARD, mapped);
      if (!mapped) break;
      std::memcpy(mapped, &k, sizeof(k));
      context->UnmapBuffer(frame_constants_, MAP_WRITE);
    }
    context->SetViewports(1, &part.viewport, 0, 0);
    context->SetScissorRects(1, &part.scissor, 0, 0);
    for (; at < last; ++at) {
      const Run& run = runs_[at];
      Model& m = *models_[run.model];
      for (const Part& mp : m.parts) {
        PartConstants pc{};
        std::memcpy(pc.base, mp.base, sizeof(pc.base));
        std::memcpy(pc.emissive, mp.emissive, sizeof(pc.emissive));
        std::memcpy(pc.pbr, mp.pbr, sizeof(pc.pbr));
        std::memcpy(pc.flags, mp.flags, sizeof(pc.flags));
        pc.first[0] = run.first;
        void* mapped = nullptr;
        context->MapBuffer(part_constants_, MAP_WRITE, MAP_FLAG_DISCARD, mapped);
        if (!mapped) continue;
        std::memcpy(mapped, &pc, sizeof(pc));
        context->UnmapBuffer(part_constants_, MAP_WRITE);
        context->SetPipelineState(pass->pso);
        pass->srb->GetVariableByName(SHADER_TYPE_VERTEX, "ModelInstances")
            ->Set(instance_buffer_->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
        pass->srb->GetVariableByName(SHADER_TYPE_VERTEX, "ModelVertices")
            ->Set(m.vertices->GetDefaultView(BUFFER_VIEW_SHADER_RESOURCE));
        auto view = [&](int i, ITexture* fallback) {
          ITexture* tex = i >= 0 && size_t(i) < m.textures.size() && m.textures[size_t(i)] ? m.textures[size_t(i)].RawPtr() : fallback;
          return tex->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
        };
        pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_base")->Set(view(mp.textures[0], white_));
        pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_mr")->Set(view(mp.textures[1], white_));
        pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_normal")->Set(view(mp.textures[2], flat_normal_));
        pass->srb->GetVariableByName(SHADER_TYPE_PIXEL, "t_emissive")->Set(view(mp.textures[3], black_));
        context->CommitShaderResources(pass->srb, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
        // (No index or vertex buffer here: a part is a run of the model's corners, read by the shader.)
        DrawAttribs draw(mp.index_count, DRAW_FLAG_VERIFY_ALL, run.count);
        draw.StartVertexLocation = mp.first_index;
        context->Draw(draw);
        drew = true;
      }
    }
  }
  context->SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  return drew;
}

}  // namespace bf::render::event
