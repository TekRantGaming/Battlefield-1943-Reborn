// See cloud_reach.h.
#include "cloud_reach.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "../weather/common.h"
#include "sky_block.h"

namespace bf::render::weather {

using namespace gfx;

namespace {

constexpr uint32_t kCells = 512;
constexpr double kCell = 3200.0 / 13.0;  // the layer's metres; the map's program has it too
constexpr double kMargin = 2.0;
constexpr uint32_t kField = 512, kFoot = 32;  // the weather map's and the shape's third level's texels a side
constexpr double kShapeTile = 4500.0;
constexpr int kMoved = 8;             // cells: how far the middle may go before the map is made again
constexpr float kCoverSlack = 0.01f;  // of the cover set and of the levels, either way
constexpr float kRise = 40.0f;        // the layer's metres of the clouds' slow change a map is good for
constexpr float kStormWay = 400.0f;   // and of the storm's own way

// (cloud_reach.glsl's ReachConstants, std140)
struct Constants {
  float map[4], cover[4], rise[4], high[4], storm[4];
};

// How many texels the reads of a cell and its margin can touch: those under it and the filter's.
uint32_t window(double tile, uint32_t texels) { return uint32_t(std::ceil((kCell + 2.0 * kMargin) / (tile / texels))) + 2; }

// Each value the most of `count` from itself on, along one way of an array that goes round.
void most_of(std::vector<uint8_t>& v, uint32_t size, uint32_t step, uint32_t count) {
  std::vector<uint8_t> line(size);
  const uint32_t mask = size - 1;
  for (uint32_t base = 0; base < v.size(); ++base) {
    if ((base / step) & mask) continue;  // (the beginning of each line)
    for (uint32_t have = 1; have < count;) {
      const uint32_t on = std::min(have, count - have);
      for (uint32_t i = 0; i < size; ++i) line[i] = std::max(v[base + i * step], v[base + ((i + on) & mask) * step]);
      for (uint32_t i = 0; i < size; ++i) v[base + i * step] = line[i];
      have += on;
    }
  }
}

RefCntAutoPtr<ITexture> kept(IRenderDevice* device, const char* name, TEXTURE_FORMAT format, uint32_t bytes, uint32_t size, bool volume,
                             const std::vector<uint8_t>& data) {
  TextureDesc d;
  d.Name = name;
  d.Type = volume ? RESOURCE_DIM_TEX_3D : RESOURCE_DIM_TEX_2D;
  d.Width = d.Height = size;
  if (volume) d.Depth = size;
  d.Format = format;
  d.Usage = USAGE_IMMUTABLE;
  d.BindFlags = BIND_SHADER_RESOURCE;
  TextureSubResData level;
  level.pData = data.data(), level.Stride = uint64_t(size) * bytes, level.DepthStride = uint64_t(size) * size * bytes;
  TextureData all(&level, 1);
  RefCntAutoPtr<ITexture> out;
  device->CreateTexture(d, &all, &out);
  return out;
}

// The layer in one piece (cloud_density's `lay` is nothing) and no clouds as particles: with these the storm's square is
// all that is not fair weather.
bool can_ask(const SkyConstantBlock& k) {
  if (k.mass_w[3] > 0.5f) return false;
  if (k.gale[1] > 0.5f || k.gale[2] > 0.5f || k.gale[3] > 0.5f) return false;
  if (!(k.cloud[3] >= 2200.0f && k.cloud[3] <= 6000.0f)) return false;
  for (const float v : {k.eye[0], k.eye[2], k.cloud[0], k.cloud[1], k.cloud[2], k.drift[0], k.drift[1], k.drift[2], k.cloud_kinds[0],
                        k.cloud_kinds[1], k.cloud_deck[0], k.cloud_deck[3], k.storm_a[0], k.storm_a[1], k.storm_a[3], k.storm_c[2]})
    if (!std::isfinite(v)) return false;
  return true;
}

// Where the storm changes the clouds, in the plan they are read in: its strength to its radius, the roll cloud round it,
// and the square of the fluid's field (cloud_density: nothing of it from 0.48 of its width on, read up to 220 of the
// layer's metres further out). The plan leans with the height, so the square is as wide as it is at any height.
void storm_square(const SkyConstantBlock& k, float out[4]) {
  if (!(k.storm_b[2] >= 0.5f) && !(k.storm_c[0] > 0.5f)) {
    out[0] = out[1] = 1e9f, out[2] = out[3] = -1e9f;
    return;
  }
  const float scale = std::max(k.misc[2], 1e-3f), radius = k.storm_a[3] / scale;
  float half = radius * 1.05f + 1300.0f;
  if (k.storm_c[0] > 0.5f) half = std::max(half, 0.49f * std::fabs(k.storm_c[2]) * radius + 240.0f);
  const float lean = std::max(k.cloud_kinds[0], 0.0f) * (k.cloud[3] + 400.0f);
  const float way[2] = {0.894427f * lean, 0.447214f * lean};
  for (int i = 0; i < 2; ++i) {
    const float middle = k.storm_a[i] / scale + k.drift[i];
    out[i] = middle - half, out[2 + i] = middle + way[i] + half;
  }
}

}  // namespace

void CloudReach::Gather(const std::vector<uint8_t>& weather, const std::vector<uint8_t>& shape) {
  if (weather.size() != size_t(kField) * kField * 4 || shape.size() != size_t(kFoot) * kFoot * kFoot * 4) return;
  const auto spread = [&weather](uint32_t channel, double tile) {
    std::vector<uint8_t> v(size_t(kField) * kField);
    for (size_t i = 0; i < v.size(); ++i) v[i] = weather[i * 4 + channel];
    most_of(v, kField, 1, window(tile, kField)), most_of(v, kField, kField, window(tile, kField));
    return v;
  };
  const auto together = [](const std::vector<std::vector<uint8_t>>& channels) {
    std::vector<uint8_t> v(channels[0].size() * 4, 0);
    for (size_t c = 0; c < channels.size(); ++c)
      for (size_t i = 0; i < channels[c].size(); ++i) v[i * 4 + c] = channels[c][i];
    return v;
  };
  field_ = together({spread(0, 40000.0), spread(1, 40000.0)});
  finer_ = together({spread(0, 9000.0), spread(1, 9000.0), spread(1, 12000.0), spread(0, 18000.0)});
  foot_.resize(shape.size() / 4);
  for (size_t i = 0; i < foot_.size(); ++i) foot_[i] = shape[i * 4];
  most_of(foot_, kFoot, 1, window(kShapeTile, kFoot)), most_of(foot_, kFoot, kFoot * kFoot, window(kShapeTile, kFoot));
}

void CloudReach::Load(IRenderDevice* device) {
  device_ = device;
  BufferDesc b;
  b.Name = "clouds' reach constants";
  b.Size = sizeof(Constants);
  b.Usage = USAGE_DYNAMIC;
  b.BindFlags = BIND_UNIFORM_BUFFER;
  b.CPUAccessFlags = CPU_ACCESS_WRITE;
  device->CreateBuffer(b, nullptr, &constants_);
  if (field_.empty()) {
    failed_ = true;
    return;
  }
  field_tex_ = kept(device, "clouds' reach, the field", TEX_FORMAT_RGBA8_UNORM, 4, kField, false, field_);
  finer_tex_ = kept(device, "clouds' reach, the finer field", TEX_FORMAT_RGBA8_UNORM, 4, kField, false, finer_);
  foot_tex_ = kept(device, "clouds' reach, the foot", TEX_FORMAT_R8_UNORM, 1, kFoot, true, foot_);
  field_ = {}, finer_ = {}, foot_ = {};
  TextureDesc d;
  d.Name = "clouds' reach";
  d.Type = RESOURCE_DIM_TEX_2D;
  d.Width = d.Height = kCells;
  d.Format = TEX_FORMAT_RGBA8_UNORM;
  d.BindFlags = BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS;
  device->CreateTexture(d, nullptr, &map_);
  if (!field_tex_ || !finer_tex_ || !foot_tex_ || !map_) {
    warn("sky: no textures for the clouds' reach: the march reads every sample's clouds");
    failed_ = true;
  }
}

bool CloudReach::Pipeline() {
  if (things_) return true;
  if (failed_) return false;
  if (const RefCntAutoPtr<IShader> program = MakeShader(device_, "cloud_reach_cs")) {
    ComputePipelineStateCreateInfo info;
    info.PSODesc.Name = "sky clouds' reach";
    info.PSODesc.PipelineType = PIPELINE_TYPE_COMPUTE;
    info.pCS = program;
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    device_->CreateComputePipelineState(info, &pipeline_);
    if (pipeline_) pipeline_->CreateShaderResourceBinding(&things_, true);
  }
  if (!things_) {
    warn("sky: no pipeline for the clouds' reach: the march reads every sample's clouds");
    failed_ = true;
  }
  return bool(things_);
}

bool CloudReach::TilePipelines() {
  if (tile_things_ && wide_things_) return true;
  if (tiles_failed_) return false;
  const auto make = [this](const char* program, const char* name, RefCntAutoPtr<IPipelineState>& pso, RefCntAutoPtr<IShaderResourceBinding>& things) {
    const RefCntAutoPtr<IShader> shader = MakeShader(device_, program);
    if (!shader) return;
    ComputePipelineStateCreateInfo info;
    info.PSODesc.Name = name;
    info.PSODesc.PipelineType = PIPELINE_TYPE_COMPUTE;
    info.pCS = shader;
    info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
    device_->CreateComputePipelineState(info, &pso);
    if (pso) pso->CreateShaderResourceBinding(&things, true);
  };
  make("cloud_reach_wide_cs", "sky clouds' reach, widened", wide_pipeline_, wide_things_);
  make("cloud_tiles_cs", "sky clouds' tiles", tile_pipeline_, tile_things_);
  TextureDesc d;
  d.Name = "clouds' reach, widened";
  d.Type = RESOURCE_DIM_TEX_2D;
  d.Width = kCells * 3, d.Height = kCells;
  d.Format = TEX_FORMAT_RGBA8_UNORM;
  d.BindFlags = BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS;
  device_->CreateTexture(d, nullptr, &wide_);
  if (tile_things_ && wide_things_ && wide_) return true;
  warn("sky: no tiles for the clouds' march: it goes through every step");
  tiles_failed_ = true;
  return false;
}

void CloudReach::Tiles(IDeviceContext* context, IBuffer* sky_constants, uint32_t width, uint32_t height) {
  if (!tiled_) return;
  const auto set = [](IShaderResourceBinding* things, const char* name, IDeviceObject* object) {
    if (auto* v = things->GetVariableByName(SHADER_TYPE_COMPUTE, name)) v->Set(object);
  };
  if (!wide_made_) {
    set(wide_things_, "cloudReachTex", view_);
    set(wide_things_, "reachWideOut", wide_->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
    context->SetPipelineState(wide_pipeline_);
    context->CommitShaderResources(wide_things_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->DispatchCompute(DispatchComputeAttribs(kCells / 8, kCells / 8, 1));
    wide_made_ = true;
  }
  set(tile_things_, "SkyConstants", sky_constants);
  set(tile_things_, "ReachConstants", constants_);
  set(tile_things_, "cloudReachWideTex", wide_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  set(tile_things_, "cloudTilesOut", tiles_->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
  context->SetPipelineState(tile_pipeline_);
  context->CommitShaderResources(tile_things_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context->DispatchCompute(DispatchComputeAttribs(((width + 7) / 8 + 7) / 8, ((height + 7) / 8 + 7) / 8, 1));
}

void CloudReach::Prepare(IDeviceContext* context, const SkyConstantBlock& k, IBuffer* sky_constants, bool on, bool tiles) {
  tiled_ = false;
  if (!constants_) return;
  asked_ = on && !failed_ && can_ask(k) && Pipeline();
  bool make = false;
  Bounds& g = good_for_;
  if (asked_) {
    // The middle: the eye's place in the clouds' plan, half the way up the layer's lean.
    const double scale = std::max(k.misc[2], 1e-3f), lean = 0.5 * std::max(k.cloud_kinds[0], 0.0f) * (k.cloud[3] + 400.0);
    const int x = int(std::floor((k.eye[0] / scale + k.drift[0] + 0.894427 * lean) / kCell));
    const int z = int(std::floor((k.eye[2] / scale + k.drift[1] + 0.447214 * lean) / kCell));
    const float cover = k.cloud[0], rain = k.cloud_kinds[1], deck = k.cloud_deck[0] > 0.0f ? k.cloud_deck[3] : 2.0f;
    const float rise = k.cloud[2] + k.drift[2] * 40.0f;
    const auto level_kept = [](float now, float least) { return now >= least && now <= least + 2.0f * kCoverSlack; };
    make = !there_ || std::abs(x - g.x) > kMoved || std::abs(z - g.z) > kMoved || cover > g.cover[0] || cover < g.cover[1] ||
           !level_kept(rain, g.rain) || !level_kept(deck, g.deck) || rise < g.rise[0] || rise > g.rise[1] ||
           k.cloud[3] != g.depth || k.cloud[1] != g.kind;
    float storm[4];
    storm_square(k, storm);
    if (storm[0] <= storm[2])
      make = make || storm[0] < g.storm[0] || storm[1] < g.storm[1] || storm[2] > g.storm[2] || storm[3] > g.storm[3];
    if (make) {
      for (int i = 0; i < 4; ++i) g.storm[i] = storm[i] + (i < 2 ? -kStormWay : kStormWay);
      g.x = x, g.z = z;
      g.cover[0] = cover + kCoverSlack, g.cover[1] = cover - kCoverSlack;
      g.rain = rain - kCoverSlack, g.deck = deck - kCoverSlack;
      g.rise[0] = rise - 1.0f, g.rise[1] = rise + kRise;
      g.depth = k.cloud[3], g.kind = k.cloud[1];
    }
  }
  Constants c{};
  if (asked_ && tiles && TilePipelines()) {
    // (From well under the layer, as the march itself has it: ALOFT_BELOW. In a storm's midst cloud is anywhere, and there is
    // nothing to leave out.)
    const float scale = std::max(k.misc[2], 1e-3f), x = k.eye[0] / scale + k.drift[0], z = k.eye[2] / scale + k.drift[1];
    const bool in_storm = x > good_for_.storm[0] && z > good_for_.storm[1] && x < good_for_.storm[2] && z < good_for_.storm[3];
    const uint32_t w = (std::max(uint32_t(k.view[0]) / 2, 1u) + 7) / 8, h = (std::max(uint32_t(k.view[1]) / 2, 1u) + 7) / 8;
    if (k.eye[1] / scale < k.cloud[2] - 460.0f && !in_storm) {
      if (!tiles_ || tiles_w_ < w || tiles_h_ < h) {
        TextureDesc d;
        d.Name = "clouds' tiles";
        d.Type = RESOURCE_DIM_TEX_2D;
        d.Width = tiles_w_ = std::max(w, tiles_w_), d.Height = tiles_h_ = std::max(h, tiles_h_);
        d.Format = TEX_FORMAT_RGBA32_UINT;
        d.BindFlags = BIND_SHADER_RESOURCE | BIND_UNORDERED_ACCESS;
        tiles_.Release();
        device_->CreateTexture(d, nullptr, &tiles_);
      }
      tiled_ = bool(tiles_);
    }
  }
  if (asked_) {
    c.map[0] = float((g.x - int(kCells / 2)) * kCell), c.map[1] = float((g.z - int(kCells / 2)) * kCell);
    c.map[2] = float(1.0 / (kCells * kCell)), c.map[3] = tiled_ ? 2.0f : 1.0f;
    c.cover[0] = g.cover[0], c.cover[1] = g.cover[1], c.cover[2] = g.rain, c.cover[3] = g.deck;
    c.rise[0] = g.rise[0], c.rise[1] = g.rise[1], c.rise[2] = g.depth, c.rise[3] = g.kind;
    c.high[0] = g.depth + 620.0f, c.high[1] = 320.0f, c.high[2] = 160.0f;
    std::memcpy(c.storm, g.storm, sizeof(c.storm));
  }
  void* at = nullptr;
  context->MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, at);
  if (!at) {
    asked_ = false;
    return;
  }
  std::memcpy(at, &c, sizeof(c));
  context->UnmapBuffer(constants_, MAP_WRITE);
  if (make) {
    const auto set = [this](const char* name, IDeviceObject* object) {
      if (auto* v = things_->GetVariableByName(SHADER_TYPE_COMPUTE, name)) v->Set(object);
    };
    set("SkyConstants", sky_constants);
    set("ReachConstants", constants_);
    set("reachOut", map_->GetDefaultView(TEXTURE_VIEW_UNORDERED_ACCESS));
    set("reachFieldTex", field_tex_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set("reachFinerTex", finer_tex_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    set("reachFootTex", foot_tex_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
    context->SetPipelineState(pipeline_);
    context->CommitShaderResources(things_, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context->DispatchCompute(DispatchComputeAttribs(kCells / 8, kCells / 8, 1));
    there_ = true, ++made_count_, wide_made_ = false;
  }
  if (there_) view_ = map_->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE);
}

}  // namespace bf::render::weather
