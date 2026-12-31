// See road_map.h. NativeXRenderer 0.4.8.14's (renderer.cpp and draw.cpp; MIT, Copyright (c) 2026 Gustavo Garcia).
#include "road_map.h"

#include <bit>
#include <cmath>
#include <cstring>

#include "../common.h"

namespace bf::render::weather {

namespace {

constexpr uint32_t kSize = 4096;     // texels: half a metre on a level of 2 km
constexpr size_t kMostRoads = 1024;  // a frame
constexpr uint32_t kMostTold = 16;   // lines about more roads

// Where the shader's first vertex buffer lies in the game's memory.
uint32_t first_vertex_address(const draw::HostDraws& draws, const features::DrawInfo& info) {
  const bf_shaders::ShaderAnalysis* const shader = draws.last().vertex_analysis;
  if (!shader || !info.fetch) return 0;
  for (uint32_t i = 0; i < 3; ++i) {
    if (!shader->vertex_fetch_bitmap[i]) continue;
    const uint32_t constant = 32 * i + uint32_t(std::countr_zero(shader->vertex_fetch_bitmap[i]));
    return (&info.fetch[0][0])[2 * constant] & ~3u;  // (two words each, in the words of the 32 texture constants)
  }
  return 0;
}

uint64_t name_of(const draw::HostDraws& draws, const features::DrawInfo& info) {
  const draw::HostDraw& p = draws.last().primitives;
  const uint32_t indices = p.source == draw::IndexSource::kGuest ? p.guest_base : 0;
  uint64_t name = info.vertex_hash ^ (uint64_t(first_vertex_address(draws, info)) << 32 | indices) * 0x9E3779B97F4A7C15ull;
  name = (name ^ name >> 29 ^ info.index_count) * 0xBF58476D1CE4E5B9ull;
  return name ^ name >> 31;
}

}  // namespace

void RoadMap::present(bool on) {
  on_ = on;
  kept_.clear();
  values_.clear();
}

void RoadMap::drawn(draw::HostDraws& draws, const features::DrawInfo& info) {
  if (!on_ || failed_ || kept_.size() >= kMostRoads) return;
  const uint64_t name = name_of(draws, info);
  bool fresh = false;
  if (in_map_.at(name, fresh)) return;
  Kept k;
  k.name = name;
  if (!features::find_camera(info.vertex_hash, info.vertex_registers, info.vertex_float_bitmap, scratch_, k.camera,
                             k.transposed)) {
    ++counts_.no_camera;
    return;
  }
  if (!draws.recorded(k.draw)) return;
  const size_t vertex = 16 * size_t(k.draw.vertex_count);
  k.values = values_.size();
  values_.resize(k.values + sizeof(draw::SystemConstants) + vertex);
  uint8_t* const to = values_.data() + k.values;
  std::memcpy(to, &draws.last_system(), sizeof(draw::SystemConstants));
  if (vertex) std::memcpy(to + sizeof(draw::SystemConstants), draws.last_values(0), vertex);
  kept_.push_back(k);
}

gfx::ITextureView* RoadMap::update(gfx::IRenderDevice& device, gfx::IDeviceContext& context, draw::HostDraws& draws,
                                   const SceneTerrain& terrain) {
  if (failed_ || !terrain.valid || !terrain.height_size) return nullptr;
  // uv = (x - offset) / scale x uv.xy + uv.zw.
  if (!(std::abs(terrain.scale[0]) > 1e-3f && std::abs(terrain.scale[2]) > 1e-3f)) return nullptr;
  const float ax = terrain.uv[0] / terrain.scale[0], bx = terrain.uv[2] - terrain.offset[0] * ax;
  const float az = terrain.uv[1] / terrain.scale[2], bz = terrain.uv[3] - terrain.offset[2] * az;
  // Another level's, by where the square lies (the figures that give it are those of whichever patch came first), or
  // the same one loaded again: then two seconds went by without a view of it.
  const float square[4] = {ax, bx, az, bz};
  const auto now = FrameClock::now();
  bool anew = !begun_ || now - seen_ > std::chrono::seconds(2);
  for (int i = 0; i < 4; ++i) anew |= std::abs(square_[i] - square[i]) > (i & 1 ? 1e-4f : 1e-6f);
  seen_ = now;
  if (!map_) {
    if (kept_.empty()) return nullptr;
    gfx::TextureDesc desc;
    desc.Name = "the roads' map";
    desc.Type = gfx::RESOURCE_DIM_TEX_2D;
    desc.Width = desc.Height = kSize;
    desc.Format = gfx::TEX_FORMAT_R8_UNORM;
    desc.BindFlags = gfx::BIND_RENDER_TARGET | gfx::BIND_SHADER_RESOURCE;
    desc.MipLevels = 0;
    desc.MiscFlags = gfx::MISC_TEXTURE_FLAG_GENERATE_MIPS;
    if (program_.make(device, "surface_mask_ps")) device.CreateTexture(desc, nullptr, &map_);
    if (!map_) {
      failed_ = true;
      fail("roads' map (D668): it could not be made ({} texels a side)", kSize);
      return nullptr;
    }
    say("roads' map (D668): {} texels over {:.0f} m", kSize, 1.0f / std::max(std::abs(ax), 1e-6f));
  }
  if (anew) {
    begun_ = true;
    std::memcpy(square_, square, sizeof(square_));
    in_map_.clear();
    roads_ = 0;
    const float zero[4] = {};
    context.SetRenderTargets(0, nullptr, nullptr, gfx::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    context.ClearRenderTarget(map_->GetDefaultView(gfx::TEXTURE_VIEW_RENDER_TARGET), zero,
                              gfx::RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
    ++counts_.begun;
  }
  uint32_t drawn = 0;
  if (!kept_.empty()) {
    // (The map's rows grow with v.)
    const float to_map[4][4] = {{2.0f * ax, 0.0f, 0.0f, 2.0f * bx - 1.0f},
                                {0.0f, 0.0f, -2.0f * az, 1.0f - 2.0f * bz},
                                {0.0f, 0.0f, 0.0f, 0.5f},
                                {0.0f, 0.0f, 0.0f, 1.0f}};
    drawn = draw(context, draws, to_map);
    if (drawn && told_ < kMostTold) {
      ++told_;
      say("roads' map (D668): {} more roads drawn into it, {} in all", drawn, roads_);
    }
  }
  gfx::ITextureView* const view = map_->GetDefaultView(gfx::TEXTURE_VIEW_SHADER_RESOURCE);
  if (anew || drawn) context.GenerateMips(view);
  return view;
}

uint32_t RoadMap::draw(gfx::IDeviceContext& context, draw::HostDraws& draws, const float (&to_map)[4][4]) {
  const VkCommandBuffer cmd = context.command_buffer();
  if (!cmd) return 0;
  hand_over(context, map_, nullptr);
  const VkViewport viewport{0.0f, float(kSize), float(kSize), -float(kSize), 0.0f, 1.0f};  // y up, as the draws have it
  const VkRect2D scissor{{0, 0}, {kSize, kSize}};
  const float white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
  MapEdit edit;
  draw::DrawOver over;
  over.who = "the roads' map";
  program_.into(over);
  over.color = map_->GetDefaultView(gfx::TEXTURE_VIEW_RENDER_TARGET)->handle();
  over.color_format = VkFormat(map_->GetDesc().Format);
  over.color_only = true;
  over.width = over.height = kSize;
  over.write_mask = VK_COLOR_COMPONENT_R_BIT;
  over.cull = VK_CULL_MODE_NONE;
  over.change_bias = true;
  over.viewport = &viewport, over.scissor = &scissor;
  over.constants = edit_for_map, over.context = &edit;
  over.push = white, over.push_size = sizeof(white);
  over.keep_open = true;
  uint32_t drawn = 0;
  for (Kept& k : kept_) {
    bool fresh = false;
    bool& done = in_map_.at(k.name, fresh);
    if (done) continue;  // (the ground's draws come once in each partition of the depth)
    edit.reg = k.camera;
    for (int r = 0; r < 4; ++r) {
      for (int c = 0; c < 4; ++c) (k.transposed ? edit.rows[c][r] : edit.rows[r][c]) = to_map[r][c];
    }
    const uint8_t* const values = values_.data() + k.values;
    k.draw.system = reinterpret_cast<const draw::SystemConstants*>(values);
    k.draw.vertex_values = reinterpret_cast<const float*>(values + sizeof(draw::SystemConstants));
    k.draw.pixel_count = 0;  // (its own pixel shader is not drawn with)
    const draw::DrawResult result = draws.replay(cmd, k.draw, over);
    if (was_drawn(result)) {
      done = true;
      ++drawn;
    } else if (result == draw::DrawResult::kCompiling) {
      ++counts_.waiting;  // (asked for again when it is seen next)
    } else {
      done = result == draw::DrawResult::kPipeline;  // (that one is never there)
      ++counts_.refused;
    }
  }
  draws.end_pass(cmd);
  context.begin(cmd);
  roads_ += drawn;
  counts_.drawn += drawn;
  return drawn;
}

void RoadMap::release(draw::HostDraws* draws) {
  if (draws && map_) draws->drop_over(map_->GetDefaultView(gfx::TEXTURE_VIEW_RENDER_TARGET)->handle());
  program_.release(draws);
  *this = RoadMap();
}

}  // namespace bf::render::weather
