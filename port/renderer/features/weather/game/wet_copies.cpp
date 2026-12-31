// See wet_copies.h. The rules are NativeXRenderer 0.4.8.14's (MIT, Copyright (c) 2026 Gustavo Garcia).
#define XXH_INLINE_ALL  // the header alone, no library to link
#include "wet_copies.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "../../../device/src/state.h"
#include "../../../draw/src/programs.h"
#include "../../../draw/src/session.h"
#include "../../../shaders/keys.h"
#include "../../../shaders/translate/microcode.h"
#include "../../api/api.h"
#include "../../game/frame.h"
#include "../common.h"
#include "model_rows.h"
#include "scene_view.h"

namespace bf::render::weather {

using namespace gfx;

namespace {

constexpr float kLeast = 0.01f;         // less water than this is none
constexpr uint32_t kLeastSide = 256;    // a smaller picture is a detail laid over another
constexpr uint32_t kDxt1 = 18;

uint32_t width_of(const uint32_t (&fetch)[6]) { return (fetch[2] & 0x1FFF) + 1; }
uint32_t height_of(const uint32_t (&fetch)[6]) { return (fetch[2] >> 13 & 0x1FFF) + 1; }
uint32_t format_of(const uint32_t (&fetch)[6]) { return fetch[1] & 0x3F; }

}  // namespace

double WetCopies::seconds() const { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start_).count(); }

void WetCopies::present(float count, float show, bool in_world, const Switches& switches) {
  in_view_ = false;
  count_ = count, show_ = show;
  on_ = in_world && count * show >= kLeast;
  copies_.present(count, show, on_, switches, seconds());
  if (const uint32_t version = api::set_versions().night_models;
      on_ && (version != models_version_ || switches.unlit_models != unlit_)) {
    models_version_ = version, unlit_ = switches.unlit_models;
    models_.clear();
    for (const api::NightModelLamps& m : api::night_models().models) {
      if (!m.lamp_count && !unlit_) continue;
      Model model;
      model.vertices = m.index_count, model.matrix_register = m.matrix_register;
      model.clear.parts = m.clear_parts, model.clear.box_part = m.box_part;
      std::copy(std::begin(m.clear_box), std::end(m.clear_box), model.clear.box);
      models_.push_back(model);
    }
    // Two of one size: the later one counts, as in a list looked through to its end.
    std::stable_sort(models_.begin(), models_.end(), [](const Model& a, const Model& b) { return a.vertices < b.vertices; });
  }
}

const WetCopies::Model* WetCopies::vehicle(const draw::DrawHookInfo& draw) const {
  if (!in_view_ || !draw.last) return nullptr;
  const uint32_t vertices = draw.last->primitives.guest_count;
  const auto after = std::upper_bound(models_.begin(), models_.end(), vertices,
                                      [](uint32_t v, const Model& m) { return v < m.vertices; });
  return after != models_.begin() && (after - 1)->vertices == vertices ? &*(after - 1) : nullptr;
}

bool WetCopies::wet(const draw::DrawHookInfo& draw, const Model** model) const {
  *model = nullptr;
  if (draw.classes & features::kClassWeapon) return true;
  *model = vehicle(draw);
  return *model != nullptr;
}

// The highlights of what is wet, by the light's constants of its pixel shader.
bool WetCopies::changes_constants(const draw::DrawHookInfo& draw, uint32_t stage, uint64_t hash) {
  const Model* model;
  if (!stage || !wet(draw, &model)) return false;
  const LightConstants* const row = light_constants(hash, true);
  return row && row->specular < 255;
}

void WetCopies::constants(const draw::DrawHookInfo&, draw::DrawConstants& c) {
  const LightConstants* const row = light_constants(c.hash, true);
  if (!row || row->specular >= 255 || !c.used(row->specular)) return;
  float* const specular = c.at(row->specular);
  const float more = 1.0f + 2.0f * count_ * show_;
  for (int i = 0; i < 3; ++i) specular[i] *= more;
  ++counts_.shone;
}

void WetCopies::before(const draw::DrawHookInfo& draw, draw::DrawEdit& edit) {
  const Model* model;
  if (!wet(draw, &model)) return;
  draw::StageObjects* const objects = edit.objects[1];
  const draw::ShaderInfo* const stage = draw.stages[1];
  if (!objects || !stage || !draw.fetch) return;
  // Skin and cloth take no drops: the hands' shader has a texture of 512 x 256, the soldier's own body three of 512 x 512.
  // A vehicle's colour is its largest picture without alpha, of the last fetch constant that has one.
  bool skin = false;
  uint32_t squares = 0;
  int colour = -1;
  for (const draw::TextureBinding& b : stage->textures) {
    const uint32_t(&f)[6] = draw.fetch[b.fetch_constant & 31];
    const uint32_t width = width_of(f), height = height_of(f);
    if (model) {
      if (format_of(f) == kDxt1 && width >= 1024) colour = std::max(colour, int(b.fetch_constant & 31));
    } else {
      skin |= width == 512 && height == 256;
      squares += format_of(f) == kDxt1 && width == 512 && height == 512;
    }
  }
  skin |= squares >= 3;

  // How much of a vehicle a pixel covers where it stands.
  float pixel = 0.0f, rows[3][4];
  if (model && pixels_ > 0.0f && draw.call && draw.call->state && model->matrix_register <= 253 &&
      place_rows(reinterpret_cast<const float*>(draw.call->state->sent.constants.data()), model->matrix_register, rows)) {
    const float x = rows[0][3] - eye_[0], y = rows[1][3] - eye_[1], z = rows[2][3] - eye_[2];
    pixel = std::sqrt(x * x + y * y + z * z) / pixels_;
  }

  draw::HostTextures* const textures = session_.draws().textures();
  uint64_t baked = 0;
  const size_t count = std::min({stage->textures.size(), objects->views.size(), objects->kinds.size()});
  for (size_t i = 0; i < count; ++i) {
    if (objects->kinds[i] != draw::ViewKind::kGuest) continue;
    const uint32_t constant = stage->textures[i].fetch_constant & 31;
    const uint32_t(&f)[6] = draw.fetch[constant];
    // (An HD picture is twice the size of the game's.)
    if (width_of(f) < kLeastSide / 2 || height_of(f) < kLeastSide / 2) continue;
    resources::FetchWords words;
    std::memcpy(words.dword, f, sizeof(words.dword));
    const resources::TextureKey key = resources::texture_key(words, false);
    const draw::HostTexture* const texture = key.valid ? textures->find_or_create(key) : nullptr;
    if (!texture || texture->desc.type != VK_IMAGE_TYPE_2D || texture->desc.layers != 1) continue;
    Picture picture;
    if (!picture_drawn(*texture, objects->views[i], pictures_, picture)) {
      ++counts_.replaced;
      continue;
    }
    if (picture.width < kLeastSide || picture.height < kLeastSide ||
        (picture.format != VK_FORMAT_BC1_RGBA_UNORM_BLOCK && picture.format != VK_FORMAT_BC3_UNORM_BLOCK &&
         !picture.skin)) {
      continue;
    }
    const bool relief_map = model && int(constant) != colour;
    if (relief_map && width_of(f) < 512) continue;
    const WetCopySet::Given given = copies_.ask({texture, picture, skin, model != nullptr, relief_map, pixel});
    if (!given.id) continue;
    if (copies_.meshes() && !skin && !relief_map) baked = given.id;
    if (given.view) objects->views[i] = given.view, ++counts_.given, counts_.others += picture.number != 0;
  }
  // The mesh that shows the last of its colours is what the drops lie on.
  if (baked && (draw.classes & features::kClassOutputSized) && draw.last && draw.last->fixed.state.depth_write) {
    feed(draw, baked, model);
  }
}

// The fetches of the vertex shader, out of its microcode in guest memory. As the translator reads them: a buffer's
// attributes are the fetches that name its constant, the first buffer is the first one named.
const WetCopies::Layout* WetCopies::layout(const draw::DrawHookInfo& draw, bool weapon) {
  namespace t = bf_shaders::translate;
  if (const auto it = layouts_[weapon].find(draw.call->vertex_hash); it != layouts_[weapon].end()) return &it->second;
  if (!read_) return nullptr;
  const device::Programs& objects = draw.call->state->programs;
  const draw::ProgramRange range =
      draw::program_registers(objects.vertex_shader.value, objects.pixel_shader.value, 0, read_).vertex_range;
  const uint64_t at = range.address & 0x1FFFFFFF;
  if (range.bytes < 12 || range.bytes > 1u << 20 || !draw.memory.data || at + range.bytes > draw.memory.size ||
      bf_shaders::MicrocodeHash(draw.memory.data + at, range.bytes) != draw.call->vertex_hash) {
    return nullptr;
  }
  Layout& out = layouts_[weapon][draw.call->vertex_hash];
  std::vector<uint32_t> words(range.bytes / 4);
  for (size_t i = 0; i < words.size(); ++i) {
    const uint8_t* const p = draw.memory.data + at + i * 4;
    words[i] = uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
  }
  uint32_t pairs = uint32_t(words.size() / 3), previous[3] = {};
  const std::vector<t::FlowInstruction> flow = t::UnpackFlow(words.data(), pairs);
  for (uint32_t i = 0; i < pairs * 2; ++i) {
    if (!flow[i].is_exec()) continue;
    pairs = std::min(pairs, flow[i].exec_address());  // the instructions begin there
    uint32_t sequence = flow[i].exec_sequence();
    for (uint32_t k = 0; k < flow[i].exec_count(); ++k, sequence >>= 2) {
      const size_t place = size_t(flow[i].exec_address() + k) * 3;
      if (place + 3 > words.size()) break;
      if (!(sequence & 1) || t::FetchOf(&words[place]) != t::Fetch::kVertexFetch) continue;
      const t::VertexFetchInstruction fetch = t::ParseVertexFetch(&words[place], previous);
      if (!fetch.result.used_result_components()) continue;
      if (out.fetch == ~0u) out.fetch = fetch.own_fetch_constant, out.stride = fetch.stride * 4;
      if (fetch.own_fetch_constant != out.fetch) continue;
      const int offset = fetch.offset * 4;
      if (fetch.format == t::VertexFormat::k_32_32_32_FLOAT && out.position < 0) {
        out.position = offset;
      } else if (fetch.format == t::VertexFormat::k_16_16_16_16_FLOAT && !weapon && out.position < 0) {
        out.position = offset, out.position_half = true;
      } else if (fetch.format == t::VertexFormat::k_16_16_FLOAT && out.uv < 0) {
        out.uv = offset;
      } else if (fetch.format == t::VertexFormat::k_32_32_FLOAT && out.uv < 0) {
        out.uv = offset, out.uv_32 = true;
      } else if (fetch.format == t::VertexFormat::k_8_8_8_8 && fetch.is_integer && out.bone < 0) {
        out.bone = offset;
      }
    }
  }
  say("wet: vertex shader {:016X} has {} bytes a vertex: place {}{}, texture {}{}, bone {}", draw.call->vertex_hash,
      out.stride, out.position, out.position_half ? " (halves)" : "", out.uv, out.uv_32 ? " (floats)" : "", out.bone);
  return &out;
}

void WetCopies::feed(const draw::DrawHookInfo& draw, uint64_t id, const Model* model) {
  if (!draw.call || !draw.call->state) return;
  const Layout* const known = layout(draw, !model);
  if (!known || known->fetch >= 96 || known->stride < 12 || known->position < 0 || known->uv < 0) {
    ++counts_.no_layout;
    return;
  }
  const Layout& l = *known;
  const auto memory = [&](uint32_t address, uint64_t bytes) -> const uint8_t* {
    const uint64_t at = address & 0x1FFFFFFF;
    return bytes && at + bytes <= draw.memory.size ? draw.memory.data + at : nullptr;
  };
  const uint32_t* const fetch = &draw.fetch[l.fetch / 3][2 * (l.fetch % 3)];
  const draw::HostDraw& host = draw.last->primitives;
  WetBake::Draw d;
  d.vertex_address = fetch[0] & ~3u, d.vertex_bytes = fetch[1] & 0x3FFFFFC;
  d.vertices = memory(d.vertex_address, d.vertex_bytes);
  d.stride = l.stride;
  d.position = l.position, d.position_half = l.position_half;
  d.uv = l.uv, d.uv_32 = l.uv_32;
  d.weapon = !model;
  d.world_register = model ? model->matrix_register : ~0u;
  d.bone = !model || model->matrix_register <= 253 ? l.bone : -1;
  if (model) d.clear = model->clear;
  d.index_count = host.guest_count;
  d.index_32 = host.format != draw::IndexFormat::k16;
  d.primitive = uint32_t(host.guest_type);
  if (host.source == draw::IndexSource::kGuest) {
    d.index_address = host.guest_base;
    d.indices = memory(d.index_address, uint64_t(d.index_count) * (d.index_32 ? 4 : 2));
    if (!d.indices) return;
  } else if (host.source != draw::IndexSource::kNone) {
    return;  // its indices are not the game's own
  }
  d.constants = reinterpret_cast<const float*>(draw.call->state->sent.constants.data());
  if (!d.vertices) return;
  copies_.bake().feed(id, d);
  ++counts_.fed;
}

void WetCopies::load(draw::GuestTextureLoad& load) {
  if (load.texture) copies_.load(load.texture, load.texture->image.handle, load.base && !load.again);
}

void WetCopies::release() {
  copies_.release();
  layouts_[0].clear(), layouts_[1].clear();
  on_ = false;
}

}  // namespace bf::render::weather
