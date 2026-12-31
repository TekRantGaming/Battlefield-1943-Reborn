// See scene_masks.h. The rules are NativeXRenderer 0.4.8.14's (draw.cpp and renderer.cpp; MIT, Copyright (c) 2026
// Gustavo Garcia).
#include "scene_masks.h"

#include <emmintrin.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>

#include "../../api/api.h"
#include "../../game/first_sample.h"
#include "../../game/matrices.h"

namespace bf::render::weather {

namespace {

constexpr size_t kMostDraws = 8192;  // a frame, for each of the two

// The bit of a place among 64.
uint64_t place_bit(const float* rows) {
  uint32_t at[3];
  std::memcpy(&at[0], rows + 3, 4), std::memcpy(&at[1], rows + 7, 4), std::memcpy(&at[2], rows + 11, 4);
  return 1ull << (((at[0] ^ at[1] * 0x9E3779B1u ^ at[2] * 0x85EBCA77u) * 0xC2B2AE3Du) >> 26);
}

bool same_place(const float (&at)[3], const float* rows, float near) {
  return std::abs(at[0] - rows[3]) <= near && std::abs(at[1] - rows[7]) <= near && std::abs(at[2] - rows[11]) <= near;
}

// A model's name for the still and the slice tables: its shaders, its count and its indices' place in guest memory. By
// place its shaders do not count, since a level of detail can change them.
uint64_t model_key(const features::DrawInfo& info, uint32_t count, uint32_t guest_index, bool by_place) {
  const uint64_t key = by_place && guest_index ? 0x9E3779B97F4A7C15ull
                                               : info.vertex_hash * 0x9E3779B97F4A7C15ull ^ info.pixel_hash;
  return (key ^ (uint64_t(count) << 32 | guest_index)) * 0xBF58476D1CE4E5B9ull;
}

// The guest address of the last draw's indices, 0 when it has none of its own in guest memory.
uint32_t guest_index(const draw::HostDraws& draws) {
  const draw::HostDraw& p = draws.last().primitives;
  return p.source == draw::IndexSource::kGuest ? p.guest_base : 0;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// The models.

void SceneShaders::look(uint64_t vertex, uint64_t pixel, ShaderFacts& out) const {
  out = ShaderFacts();
  out.vertex = vertex, out.pixel = pixel;
  if (const features::MatrixRegisters* row = features::matrix_registers(vertex)) {
    out.camera = true;
    const uint8_t at = row->world != features::kNoRegister ? row->world : row->bones;
    if (at != features::kNoRegister && at + 3u <= 256u) out.place = at;
  }
  const api::Profile* const profile = api::initialize_args().profile;
  if (!profile) return;  // asked again
  for (const auto& e : profile->surface_mask_shaders) {
    if (e.hash && (e.by_pixel ? pixel : vertex) == e.hash) out.channels |= e.channels;
  }
  for (const uint64_t hash : profile->ao_keep_out_vertex_shaders) out.grass |= hash && hash == vertex;
  out.known = true;
}

void SnowModels::present(bool unlit) {
  ++frame_;
  vehicles_ = 0, vehicles_here_ = 0;
  if (!listed_) {
    if (const api::Profile* profile = api::initialize_args().profile) {
      listed_ = true;
      for (const auto& e : profile->snow_light_models) {
        if (e.vertex_count) light_.push_back({e.vertex_shader, e.vertex_count}), light_counts_.add(e.vertex_count);
      }
      for (const auto& e : profile->snow_bare_models) {
        if (e.vertex_count) bare_.push_back({e.vertex_shader, e.vertex_count}), bare_counts_.add(e.vertex_count);
      }
    }
  }
  if (const uint32_t version = api::set_versions().night_models; version != version_ || unlit != unlit_) {
    version_ = version, unlit_ = unlit;
    bodies_.clear(), body_counts_ = {};
    for (const api::NightModelLamps& m : api::night_models().models) {
      if (m.lamp_count || unlit) bodies_.push_back(m.index_count), body_counts_.add(m.index_count);
    }
    std::sort(bodies_.begin(), bodies_.end());
  }
}

bool SnowModels::body(const features::DrawInfo& info) const {
  return info.main_view && body_counts_.may_have(info.index_count) &&
         std::binary_search(bodies_.begin(), bodies_.end(), info.index_count);
}

bool SnowModels::vehicle(const features::DrawInfo& info, const float* place, bool body) {
  if (bare_counts_.may_have(info.index_count)) {
    for (const Listed& e : bare_) {
      if (e.vertices == info.index_count && (!e.vertex_shader || e.vertex_shader == info.vertex_hash)) return true;
    }
  }
  if (!place) return body;
  const uint64_t bit = place_bit(place);
  if (vehicles_here_ & bit) {
    for (uint32_t i = 0; i < std::min(vehicles_, kVehicles); ++i) {
      if (same_place(vehicle_places_[i].at, place, 0.0f)) return true;
    }
  }
  if (body) {
    vehicle_places_[vehicles_++ % kVehicles] = {{place[3], place[7], place[11]}, frame_};
    vehicles_here_ |= bit;
  }
  return body;
}

bool SnowModels::light(const features::DrawInfo& info, const float* place, uint32_t vertices, bool for_good) {
  if (!place) return false;
  if (light_counts_.may_have(vertices)) {
    for (const Listed& e : light_) {
      if (e.vertices != vertices || (e.vertex_shader && e.vertex_shader != info.vertex_hash)) continue;
      Place* at = nullptr;
      for (Place& p : light_places_) {
        if (same_place(p.at, place, 0.0f)) at = &p;
      }
      if (!at) {
        at = std::min_element(std::begin(light_places_), std::end(light_places_),
                              [](const Place& a, const Place& b) { return a.frame < b.frame; });
      }
      *at = {{place[3], place[7], place[11]}, frame_ + 1};
      light_until_ = frame_ + 3;
      return true;
    }
  }
  if (!for_good && frame_ > light_until_) return false;
  for (const Place& p : light_places_) {
    if (p.frame && (for_good || p.frame + 2 >= frame_) && same_place(p.at, place, 0.01f)) return true;
  }
  return false;
}

// ---------------------------------------------------------------------------------------------------------------
// The surface mask.

void SurfaceMask::set(const Wants& wants) { wants_ = wants; }

void SurfaceMask::drawn(draw::HostDraws& draws, const features::DrawInfo& info, const ShaderFacts& facts,
                        const float* place, SnowModels& models, bool vehicle, bool wet_body) {
  if (!wants_.channels) return;
  uint8_t channels = facts.channels;
  if (wants_.vehicles_dry && wet_body) channels |= 8;
  channels &= wants_.channels;
  if ((wants_.channels & 32) && vehicle) channels |= 32;
  if ((wants_.channels & 64) && models.light(info, place, draws.last().index.count, wants_.in_world)) channels |= 64;
  if (!channels || kept_.size() >= kMostDraws) return;
  Kept k;
  if (!draws.recorded(k.draw)) return;
  k.alpha = channels & 32 ? 0.8f : channels & 16 ? 0.5f : channels & 64 ? 0.2f : 1.0f;
  k.channels = uint8_t(channels & (32 | 16 | 64) ? (channels | 8) & 15 : channels);
  k.lasts = draws.last().primitives.source != draw::IndexSource::kConverted;  // those are the frame's own
  kept_.push_back(k);
}

void SurfaceMask::present() {
  if (!wants_.channels) kept_.clear();
  // (A resolved texture may go between two frames. Those of its pixel shader are not read here.)
  std::erase_if(kept_, [](const Kept& k) { return !k.lasts || (k.draw.textures[0].set && k.draw.sampled_count); });
  for (Kept& k : kept_) k.draw.sampled_count = 0;
}

gfx::ITextureView* SurfaceMask::draw(gfx::IRenderDevice& device, gfx::IDeviceContext& context, draw::HostDraws& draws,
                                     gfx::ITexture* depth, const draw::Target& target) {
  const VkCommandBuffer cmd = context.command_buffer();
  gfx::TextureDesc desc;
  desc.Name = "the surface weather mask";
  desc.Type = gfx::RESOURCE_DIM_TEX_2D;
  desc.Width = target.width, desc.Height = target.height;
  desc.Format = gfx::TEX_FORMAT_RGBA8_UNORM;
  desc.BindFlags = gfx::BIND_RENDER_TARGET | gfx::BIND_SHADER_RESOURCE;
  desc.MipLevels = 0;
  desc.MiscFlags = gfx::MISC_TEXTURE_FLAG_GENERATE_MIPS;
  draw::DrawOver over;
  over.who = "the surfaces' mask";
  if (kept_.empty() || !depth || !program_.make(device, "surface_mask_ps") ||
      !mask_.begin(device, context, draws, desc, depth, &target, over)) {
    kept_.clear();
    return nullptr;
  }
  program_.into(over);
  float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
  over.push = color, over.push_size = sizeof(color);
  // With host MSAA the depth is each pixel's first sample's, so the draws are moved there. (NativeXRenderer draws them at
  // the pixels' middles: its mask has holes then.)
  const uint32_t samples = target.msaa ? target.msaa_samples : 1;
  uint32_t drawn = 0;
  for (const Kept& k : kept_) {
    const draw::FixedState& s = k.draw.state;
    color[3] = k.alpha;
    over.write_mask = k.channels;
    over.depth_compare = s.depth_write ? uint8_t(VK_COMPARE_OP_EQUAL) : draw::DrawOver::kKeep;
    over.change_bias = false;
    const bool reversed = s.depth_compare == VK_COMPARE_OP_GREATER || s.depth_compare == VK_COMPARE_OP_GREATER_OR_EQUAL;
    const bool forward = s.depth_compare == VK_COMPARE_OP_LESS || s.depth_compare == VK_COMPARE_OP_LESS_OR_EQUAL;
    const VkViewport viewport = features::at_first_sample(k.draw.viewport, samples);
    over.viewport = &viewport;
    if (s.depth_write && (wants_.near_side || samples > 1) && (reversed || forward)) {
      over.depth_compare = uint8_t(reversed ? VK_COMPARE_OP_GREATER_OR_EQUAL : VK_COMPARE_OP_LESS_OR_EQUAL);
      over.change_bias = true;
      over.bias_constant = s.depth_bias_constant + (reversed ? 8 : -8);
      over.bias_slope = s.depth_bias_slope;
    }
    const draw::DrawResult result = draws.replay(cmd, k.draw, over);
    if (was_drawn(result)) {
      ++drawn;
    } else if (result == draw::DrawResult::kCompiling) {
      ++counts_.waiting;
    }
  }
  mask_.end(context, draws);
  kept_.clear();
  counts_.drawn += drawn;
  if (!drawn) return nullptr;
  ++counts_.masks;
  if (wants_.mips) context.GenerateMips(mask_.read());
  return mask_.read();
}

void SurfaceMask::release(draw::HostDraws* draws) {
  kept_.clear();
  mask_.release(draws);
  program_.release(draws);
}

// ---------------------------------------------------------------------------------------------------------------
// The blocker map.

void BlockerMap::set(const Wants& wants) {
  wants_ = wants;
  wants_.slices = std::clamp(wants.slices, 1u, 16u);
}

// What moves takes no snow off the ground under it: a model counts once it stood 30 frames in one place. Each is looked
// at when its slice's turn comes, not in every frame as in NativeXRenderer: it counts up to one round later.
bool BlockerMap::moving(uint64_t model, const float* place) {
  if (!place) return false;
  uint64_t key = model;
  const auto step = [&key](float v, double steps) {  // a metre's, or a whole turn's
    key = (key ^ uint64_t(_mm_cvtsd_si64(_mm_set_sd(double(v) * steps)))) * 0x94D049BB133111EBull;
    key ^= key >> 29;
  };
  step(place[3], 20.0), step(place[7], 20.0), step(place[11], 20.0);
  step(place[0], 50.0), step(place[2], 50.0), step(place[8], 50.0);
  if (still_.size() > 32768) {
    still_.thin([&](const Still& s) { return s.last + 120 >= frame_; });
    if (still_.size() > 32768) still_.clear();
  }
  bool fresh = false;
  Still& s = still_.at(key, fresh);
  if (fresh || s.last + 3 * wants_.slices < frame_) s.first = frame_;
  s.last = frame_;
  const bool moves = frame_ - s.first < 30 && !(wants_.by_place && s.rested);
  if (!moves) s.rested = true;
  return moves;
}

uint32_t BlockerMap::slice_of(uint64_t model) {
  if (slice_of_.size() > 65536) slice_of_.clear();
  bool fresh = false;
  uint8_t& of = slice_of_.at(model ^ model >> 31, fresh);
  if (fresh) {
    uint32_t lightest = 0;
    for (uint32_t s = 1; s < wants_.slices; ++s) {
      if (load_[1][s] + load_[0][s] < load_[1][lightest] + load_[0][lightest]) lightest = s;
    }
    of = uint8_t(lightest);
  }
  const uint32_t slice = of % wants_.slices;
  ++load_[0][slice];
  return slice;
}

void BlockerMap::drawn(draw::HostDraws& draws, const features::DrawInfo& info, uint32_t classes,
                       const ShaderFacts& facts, const float* place, bool vehicle) {
  if (!wants_.on || !info.depth_write || (classes & features::kClassSea) || !info.pixel_shader) return;
  if (classes & features::kClassTerrain) {
    ++counts_.terrain;
    return;
  }
  if ((wants_.skip_vehicles && vehicle) || (wants_.skip_grass && facts.grass) || kept_.size() >= kMostDraws) return;
  const uint64_t model = model_key(info, draws.last().index.count, guest_index(draws), wants_.by_place);
  if (wants_.slices > 1 && slice_of(model) != wants_.slice) {
    ++counts_.other_slices;
    return;
  }
  if (moving(model, place)) {
    ++counts_.moving;
    return;
  }
  Kept k;
  if (!draws.recorded(k.draw)) return;
  // Its camera: the one its shader names, or up to four that look like one.
  uint32_t reg = 0;
  bool transposed = false;
  if (facts.camera) {
    if (features::find_camera(info.vertex_hash, info.vertex_registers, info.vertex_float_bitmap, scratch_, reg,
                              transposed)) {
      k.reg[0] = uint8_t(reg), k.transposed[0] = transposed;
      k.cameras = 1;
    }
  } else {
    features::pack_vertex_constants(info.vertex_registers, info.vertex_float_bitmap, scratch_);
    const uint32_t count = uint32_t(scratch_.registers.size());
    for (uint32_t start = 0; start + 4 <= count && k.cameras < 4;) {
      uint32_t at = 0;
      if (!features::find_perspective(scratch_.values.data() + size_t(start) * 16, scratch_.registers.data() + start,
                                      count - start, at, transposed)) {
        break;
      }
      k.reg[k.cameras] = scratch_.registers[start + at], k.transposed[k.cameras++] = transposed;
      start += at + 4;
    }
  }
  if (!k.cameras) {
    ++counts_.no_camera;
    return;
  }
  const auto* file = reinterpret_cast<const uint8_t*>(info.vertex_registers);
  for (uint32_t i = 0; i < k.cameras; ++i) k.camera[i] = features::matrix_at(file, k.reg[i], k.transposed[i]);
  const size_t vertex = 16 * size_t(k.draw.vertex_count), pixel = 16 * size_t(k.draw.pixel_count);
  k.values = values_.size();
  values_.resize(k.values + sizeof(draw::SystemConstants) + vertex + pixel);
  uint8_t* to = values_.data() + k.values;
  std::memcpy(to, &draws.last_system(), sizeof(draw::SystemConstants));
  if (vertex) std::memcpy(to + sizeof(draw::SystemConstants), draws.last_values(0), vertex);
  if (pixel) std::memcpy(to + sizeof(draw::SystemConstants) + vertex, draws.last_values(1), pixel);
  kept_.push_back(k);
  ++counts_.kept;
}

uint32_t BlockerMap::draw(gfx::IDeviceContext& context, draw::HostDraws& draws, gfx::ITextureView* color,
                          gfx::ITextureView* depth, const double to_map[16], uint32_t size, const SceneTerrain& terrain,
                          uint32_t* missing) {
  const VkCommandBuffer cmd = context.command_buffer();
  uint32_t drawn = 0, waiting = 0;
  if (cmd && color && depth && size && !kept_.empty() && terrain.partition_count > 0) {
    ++counts_.maps;
    hand_over(context, color->GetTexture(), depth->GetTexture());
    features::Mat4d ground{}, to{};
    for (int i = 0; i < 16; ++i) ground[i] = terrain.partitions[0].wvp[i / 4][i % 4], to[i] = to_map[i];
    const auto length = [](const features::Mat4d& m, int row) {
      return std::sqrt(m[row * 4] * m[row * 4] + m[row * 4 + 1] * m[row * 4 + 1] + m[row * 4 + 2] * m[row * 4 + 2]);
    };
    const double scene_scale = length(ground, 1) / std::max(1e-12, length(ground, 3));
    // The way from a draw's clip space to the map, by the depth range (z = a w + b) its partition was drawn with.
    struct Way {
      double a = 0.0, b = 0.0;
      features::Mat4d matrix{};
      bool made = false;
    } ways[4];
    uint32_t next = 0;
    const auto way_of = [&](const features::Mat4d& m) -> const features::Mat4d* {
      const double w2 = m[12] * m[12] + m[13] * m[13] + m[14] * m[14];
      if (!(w2 > 1e-20)) return nullptr;
      const double a = (m[8] * m[12] + m[9] * m[13] + m[10] * m[14]) / w2;
      const double b = m[11] - a * m[15];
      for (const Way& way : ways) {
        if (way.made && way.a == a && way.b == b) return &way.matrix;
      }
      features::Mat4d view = ground, back;
      for (int c = 0; c < 4; ++c) view[8 + c] = a * ground[12 + c];
      view[11] += b;
      if (!features::invert(view, back)) return nullptr;
      Way& way = ways[next++ % 4];
      way.a = a, way.b = b, way.matrix = features::multiply(to, back), way.made = true;
      return &way.matrix;
    };
    std::vector<uint32_t> order(kept_.size());
    for (uint32_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](uint32_t x, uint32_t y) {
      const draw::RecordedDraw &a = kept_[x].draw, &b = kept_[y].draw;
      if (a.vertex != b.vertex) return std::less<>()(a.vertex, b.vertex);
      return std::less<>()(a.pixel, b.pixel);
    });

    const VkViewport viewport{0.0f, float(size), float(size), -float(size), 0.0f, 1.0f};  // y up, as the draws have it
    const VkRect2D scissor{{0, 0}, {size, size}};
    MapEdit edit;
    draw::DrawOver over;
    over.who = "the map of roofs";
    over.own_pixel = true;
    over.color = color->handle(), over.color_format = VkFormat(color->GetTexture()->GetDesc().Format);
    over.depth = depth->handle(), over.depth_format = VkFormat(depth->GetTexture()->GetDesc().Format);
    over.width = over.height = size;
    over.write_mask = VK_COLOR_COMPONENT_R_BIT;
    over.depth_compare = VK_COMPARE_OP_GREATER_OR_EQUAL;
    over.depth_write = 1;
    over.cull = VK_CULL_MODE_NONE;
    over.change_bias = true;
    over.viewport = &viewport, over.scissor = &scissor;
    over.constants = edit_for_map, over.context = &edit;
    over.keep_open = true;
    for (const uint32_t i : order) {
      Kept& k = kept_[i];
      // The view's camera of the matrices it has: its projection's scale is the scene's.
      uint32_t which = k.cameras;
      for (uint32_t c = 0; c < k.cameras && which == k.cameras; ++c) {
        const double w = length(k.camera[c], 3);
        if (w > 1e-12 && std::abs(length(k.camera[c], 1) / w - scene_scale) < 0.03 * scene_scale) which = c;
      }
      const features::Mat4d* const way = which < k.cameras ? way_of(k.camera[which]) : nullptr;
      if (!way) {
        ++counts_.no_camera;
        continue;
      }
      const features::Mat4d& camera = k.camera[which];
      const features::Mat4d onto = features::multiply(*way, camera);
      // A small model of its own place that stands off the map.
      if (k.draw.index.count < 2000) {
        bool own_place = false;
        for (const int r : {0, 1, 3}) {
          for (int c = 0; c < 4; ++c) {
            const double g = ground[r * 4 + c];
            own_place |= std::abs(camera[r * 4 + c] - g) > 1e-3 * (1.0 + std::abs(g));
          }
        }
        if (own_place && !(std::abs(onto[3]) < 1.67 && std::abs(onto[7]) < 1.67 && onto[11] > -0.6 && onto[11] < 1.6)) {
          ++counts_.off_map;
          continue;
        }
      }
      edit.reg = k.reg[which];
      for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) (k.transposed[which] ? edit.rows[c][r] : edit.rows[r][c]) = float(onto[r * 4 + c]);
      }
      const uint8_t* values = values_.data() + k.values;
      k.draw.system = reinterpret_cast<const draw::SystemConstants*>(values);
      k.draw.vertex_values = reinterpret_cast<const float*>(values + sizeof(draw::SystemConstants));
      k.draw.pixel_values = k.draw.vertex_values + 4 * size_t(k.draw.vertex_count);
      const draw::DrawResult result = draws.replay(cmd, k.draw, over);
      if (was_drawn(result)) {
        ++drawn;
      } else if (result == draw::DrawResult::kCompiling) {
        ++waiting;
      }
    }
    draws.end_pass(cmd);
    context.begin(cmd);
  }
  if (missing) *missing = waiting;
  counts_.drawn += drawn, counts_.waiting += waiting;
  kept_.clear();
  values_.clear();
  return drawn;
}

void BlockerMap::present() {
  ++frame_;
  if (wants_.on) {
    std::copy(std::begin(load_[0]), std::end(load_[0]), std::begin(load_[1]));
    std::fill(std::begin(load_[0]), std::end(load_[0]), 0u);
  }
  kept_.clear();
  values_.clear();
}

}  // namespace bf::render::weather
