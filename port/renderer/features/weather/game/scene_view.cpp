// See scene_view.h. The captures are NativeXRenderer 0.4.8.14's (draw.cpp: CaptureTerrain, ApplyOutdoorLight; MIT,
// Copyright (c) 2026 Gustavo Garcia).
#include "scene_view.h"

#include "../../../draw/src/lifted_ground.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>

namespace bf::render::weather {

namespace {

constexpr uint32_t kFormat16 = 24;  // the guest's texture format k_16

constexpr LightConstants kLightConstants[] = {
#include "../light_constants.inc"
};

constexpr bool sorted() {
  for (size_t i = 1; i < std::size(kLightConstants); ++i) {
    if (!(kLightConstants[i - 1].hash < kLightConstants[i].hash)) return false;
  }
  return true;
}
static_assert(sorted(), "light_constants.inc is sorted by hash");

// A float constant of a draw. The state keeps the vertex stage's 256 and then the pixel stage's (device/src/state.h).
const float* vertex_constant(const features::DrawInfo& info, uint32_t reg) { return info.vertex_registers + reg * 4; }
const float* pixel_constant(const features::DrawInfo& info, uint32_t reg) {
  return info.vertex_registers + (256 + reg) * 4;
}

// The host viewport without DiligentCore's flip.
gfx::Viewport viewport_of(const features::HostViewport& v) {
  return {v.x, v.y + v.height, v.width, -v.height, v.min_depth, v.max_depth};
}

void capture_camera(const features::DrawInfo& info, SceneCamera& out) {
  for (uint32_t r = 0; r < 4; ++r) std::memcpy(out.wvp[r], vertex_constant(info, 12 + r), sizeof(out.wvp[r]));
  for (uint32_t i = 0; i < 3; ++i) out.ndc_scale[i] = info.ndc_scale[i], out.ndc_offset[i] = info.ndc_offset[i];
  out.viewport = viewport_of(info.host_viewport);
  const features::HostScissor& s = info.host_scissor;
  out.scissor.left = s.x, out.scissor.top = s.y;
  out.scissor.right = s.x + int32_t(s.width), out.scissor.bottom = s.y + int32_t(s.height);
}

}  // namespace

const LightConstants* light_constants(uint64_t shader_hash, bool pixel) {
  shader_hash = draw::own_program(shader_hash);
  const LightConstants* const end = std::end(kLightConstants);
  const LightConstants* row =
      std::lower_bound(std::begin(kLightConstants), end, shader_hash,
                       [](const LightConstants& a, uint64_t hash) { return a.hash < hash; });
  return row != end && row->hash == shader_hash && row->pixel == uint8_t(pixel) ? row : nullptr;
}

void SceneView::drawn(const features::DrawInfo& info, const features::DrawPoints& points) {
  if (info.surfaces) {
    if (points.view_start) color_ = depth_ = draw::GuestSurface{};
    if (points.scene_color) color_ = info.surfaces[0];
    if (points.scene_depth) depth_ = info.surfaces[4];
  }
  if (!info.vertex_registers) return;
  if ((points.classes & features::kClassTerrain) && info.main_view && !info.ao_done) capture_terrain(info);
  // The light's direction is one for a map: the frame's first lit draw gives it.
  if (!light_now_ && info.pixel_shader) {
    const LightConstants* row = light_constants(info.pixel_hash, true);
    if (row && row->direction != 255) {
      const float* d = pixel_constant(info, row->direction);
      const float length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
      if (std::abs(length - 1.0f) < 0.05f) {
        for (int i = 0; i < 3; ++i) light_.direction[i] = d[i];
        light_.known = light_now_ = true;
      }
    }
  }
}

void SceneView::capture_terrain(const features::DrawInfo& info) {
  const int binding = features::terrain_binding(info);
  if (binding < 0 || !info.fetch) return;
  SceneTerrain& t = terrain_;
  ++t.draws;
  // Its depth partition, by the viewport's depth range.
  uint32_t p = 0;
  while (p < t.partition_count && (t.partitions[p].viewport.MinDepth != info.host_viewport.min_depth ||
                                   t.partitions[p].viewport.MaxDepth != info.host_viewport.max_depth)) {
    ++p;
  }
  if (p == t.partition_count && p < t.partitions.size()) {
    capture_camera(info, t.partitions[t.partition_count++]);
    t.partitions[p].draws = 0;
  }
  if (p < t.partition_count) ++t.partitions[p].draws;
  if (t.valid) return;
  capture_camera(info, t);
  std::memcpy(t.scale, vertex_constant(info, 20), sizeof(t.scale));
  std::memcpy(t.offset, vertex_constant(info, 21), sizeof(t.offset));
  std::memcpy(t.uv, vertex_constant(info, 22), sizeof(t.uv));
  t.depth_compare = info.depth_compare;
  t.depth_clamp = info.depth_clamp;
  const uint32_t* fetch = info.fetch[info.vertex_textures[size_t(binding)].fetch_constant & 31];
  std::memcpy(t.height_words, fetch, sizeof(t.height_words));
  t.height_size = (fetch[2] & 0x1FFF) + 1;
  t.height_unorm = (fetch[1] & 0x3F) == kFormat16;
  t.vertex_shader = info.vertex_hash;
  t.valid = info.view_of(uint32_t(binding), t.height);
  terrain_now_ |= t.valid;
}

float height_decode(const SceneTerrain& terrain) {
  if (!terrain.height_unorm) return 0.0f;
  return terrain.height.format == uint32_t(VK_FORMAT_R16_SFLOAT)  ? 1.0f
         : terrain.height.format == uint32_t(VK_FORMAT_R16_SNORM) ? 2.0f
                                                                  : 0.0f;
}

void SceneView::reset_terrain() {
  terrain_.valid = false;
  terrain_.height = features::VertexTextureView();
  terrain_.draws = 0;
  terrain_.partition_count = 0;
}

void SceneView::view_end() { color_ = depth_ = draw::GuestSurface{}; }

void SceneView::present() {
  ++counts_.frames;
  counts_.terrain_frames += terrain_now_;
  counts_.light_frames += light_now_;
  light_now_ = terrain_now_ = false;
  view_end();
  reset_terrain();
}

}  // namespace bf::render::weather
