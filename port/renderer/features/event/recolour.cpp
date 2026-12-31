// SPDX-License-Identifier: MIT OR Apache-2.0
// See recolour.h. From NativeXRenderer (MIT, LICENSE-NativeXRenderer beside this file).
#define XXH_INLINE_ALL  // the header alone, no library to link
#include "recolour.h"

#include <xxhash.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>

#include "../game/matrices.h"

namespace bf::render::event {

using namespace gfx;

namespace {

enum Kind : uint8_t {
  kNone = 0,
  kBazookaUS = 6,  // both armies'
  kRifleJP,        // the infantry's rifles: their wood alone (D667)
  kRifleUS,
  kGrenadeUS,  // thrown and launched: one texture for each army's (D671)
  kGrenadeJP,
  kUniformUS,
  kUniformJP,
  kUniform1pUS,
  kTnt,
  kGingerbread,  // the beach houses far off (their baked colour)
  kHutWall,      // near: textures shared with other models, taken only at a building with rooms
  kHutTrim,
  kHutRoof,
  kHutWoodDf,
  kHutGrey,  // made the frames' or the roof's by the draw's detail texture
  kHutRoofDf,
  kPalmBark = 32,  // the palms' trunks and crowns: no copy, their draws are told (palms.h)
  kPalmTop,
  kBomberUS = 40,  // the air raid's bombers and bombs: no copy, told to the sleigh (sleigh.h)
  kBomberJP,
  kBomb,
  kSoldierHeadUS = 48,  // the soldiers' heads and kits: no copy, read for their places (hats.h)
  kSoldierHeadJP,
  kSoldierKitUS,
  kSoldierKitJP,
};
bool hut_kind(uint8_t kind) { return kind >= kHutWall && kind <= kHutWoodDf; }
// What a soldier carries and wears, for the log.
const char* name_of(uint8_t kind) {
  constexpr const char* kNames[] = {"bazooka", "Type 5 rifle", "Garand", "US grenade", "Japanese grenade",
                                    "US uniform", "Japanese uniform", "US sleeves", "Scout's charge"};
  static_assert(std::size(kNames) == kTnt - kBazookaUS + 1);
  return kind >= kBazookaUS && kind <= kTnt ? kNames[kind - kBazookaUS] : nullptr;
}
constexpr uint32_t kTold = 48;  // lines of the log about them
constexpr uint64_t kKeepFrames = 1800;  // a copy nobody drew with for so long goes

// The textures by their content: the XXH3 of the first 64 KB of the first level as guest memory has it, with the guest
// format and the size in it (christmas_look.cpp's kKnown).
struct Listed {
  uint64_t content;
  uint16_t width, height;
  uint8_t format, kind;
};
constexpr Listed kListed[] = {
    {0xc8873b0ce098c69dull, 2048, 1024, 18, kSoldierHeadUS},
    {0x19177e5f5ec13612ull, 1024, 512, 18, kSoldierHeadUS},
    {0xdd740580ad9783bfull, 2048, 1024, 18, kSoldierHeadJP},
    {0xb5b349de7621dbf2ull, 1024, 1024, 20, kSoldierKitUS},
    {0xd456795c543316d4ull, 512, 512, 18, kSoldierKitJP},
    {0x8fa3f25aeb1f3743ull, 1024, 512, 18, kBomberUS},  // Vehicles/Air/Mitchell: mithchell_d
    {0xf5fcf3d8cbe0f56cull, 1024, 512, 18, kBomberJP},  // Vehicles/Air/Sally: T_jap_Sally_bomber_D
    {0x201871bd18202e97ull, 256, 512, 18, kBomb},       // Vehicles/Beach/Gen_Bomb: Gen_Bomb_CM
    {0x1bb269bfb8b0797cull, 512, 1024, 18, kPalmBark},  // Textures/Trees/PalmTreeBark_01
    {0xd54fde195bed517bull, 256, 512, 18, kPalmTop},    // Textures/Trees/PalmTreeBarkTop_01
    {0xee5682a7aa5da043ull, 1024, 1024, 18, kBazookaUS},  // US_M18_CM
    {0xefb2f07c0cf2773full, 1024, 512, 18, kRifleJP},     // Jap_Type5_D
    {0x5afeb8d54d4bb502ull, 1024, 512, 18, kRifleUS},     // the M1 Garand's colour
    {0x6f38cbcf9a859c36ull, 256, 512, 18, kGrenadeUS},    // the Americans' grenades' colour
    {0x030fcbe1c0b1b9bcull, 512, 256, 18, kGrenadeJP},    // the Japanese ones'
    {0xf2a52840fde6fd8bull, 2048, 2048, 18, kUniformUS},  // US_Body_Color
    {0x2192effd347d5213ull, 2048, 2048, 18, kUniformJP},  // Jap_Body_Color
    {0x8d59dd41c57a44e5ull, 512, 512, 18, kUniform1pUS},  // US_1pBody_Color
    {0xb961775fa6d60592ull, 1024, 512, 18, kTnt},         // US_Explosive_tnt_D
    {0x9abbbce3bd6bff49ull, 1024, 1024, 18, kGingerbread},
    {0x4c1fc162b14aa7a3ull, 1024, 1024, 18, kGingerbread},
    {0x13b1e005b2754586ull, 1024, 1024, 18, kHutWall},  // Fasade_t03_C
    {0x14379ffcde1dc558ull, 64, 64, 18, kHutGrey},      // Grey_t01_C
    {0xcf3b7572618dc837ull, 256, 256, 18, kHutWoodDf},  // Wood_t09_Df
    {0xba92de9b2017860aull, 256, 256, 18, kHutWoodDf},  // Wood_t31_Df
    {0xa5378938a5003965ull, 128, 128, 18, kHutRoofDf},  // RoofTiles_t06_Df
    {0xa1c8dc28510e7e08ull, 128, 128, 18, kHutRoofDf},  // RoofTiles_t06v02_Df
};

uint8_t kind_of(const resources::TextureKey& key, const uint8_t* guest, uint64_t bytes) {
  bool candidate = false;
  for (const Listed& e : kListed) {
    candidate |= uint32_t(key.format) == e.format && key.width == e.width && key.height == e.height;
  }
  if (!candidate || !guest || !bytes) return kNone;
  const uint64_t level = uint64_t(key.width) * key.height / 2;  // (all of them DXT1)
  const uint64_t content = XXH3_64bits(guest, size_t(std::min<uint64_t>({level, bytes, 65536}))) ^
                           uint64_t(key.format) << 56 ^ uint64_t(key.width) << 32 ^ uint64_t(key.height) << 16;
  for (const Listed& e : kListed) {
    if (e.content == content) return e.kind;
  }
  return kNone;
}

bool is_srgb(VkFormat format) {
  return format == VK_FORMAT_BC1_RGBA_SRGB_BLOCK || format == VK_FORMAT_BC1_RGB_SRGB_BLOCK ||
         format == VK_FORMAT_BC2_SRGB_BLOCK || format == VK_FORMAT_BC3_SRGB_BLOCK || format == VK_FORMAT_R8G8B8A8_SRGB;
}

}  // namespace

void Recolour::load(draw::GuestTextureLoad& load) {
  if (!load.texture) return;
  for (Known& k : known_)
    for (Known::Copy& c : k.copies) c.texture.forget(load.texture->image.handle);
  const resources::TextureKey& key = load.texture->key;
  const auto known = std::find_if(known_.begin(), known_.end(),
                                  [&](const Known& k) { return k.key.base_page == key.base_page; });
  if (!load.base) {  // its other levels alone: the picture is still the one it was
    if (known != known_.end() && known->texture == load.texture) ++known->loads;
    return;
  }
  const uint8_t kind = kind_of(key, load.guest_base, load.guest_base_size);
  if (kind == kNone) {
    if (known != known_.end()) known_.erase(known), known_changed();  // something else is there now
    return;
  }
  Known& k = known != known_.end() ? *known : known_.emplace_back();
  if (k.kind == kNone) ++counts_.textures;
  k.key = key;
  k.texture = load.texture;
  k.kind = kind;
  ++k.loads;
  // (Not before the event made its first copy: this hook listens without it too.)
  if (const char* const name = name_of(kind); name && state_ > 0 && told_ < kTold) {
    ++told_;
    weather::say("event: the game's texture of the {} is there, load {}", name, k.loads);
  }
  known_changed();
}

void Recolour::known_changed() {
  ++known_version_;
  std::fill(std::begin(pages_), std::end(pages_), 0ull);
  for (const Known& k : known_) pages_[k.key.base_page >> 6 & 31] |= 1ull << (k.key.base_page & 63);
}

Recolour::Known* Recolour::find(const uint32_t (&fetch)[6]) {
  const uint32_t page = fetch[1] >> 12 & 0x1FFFF;
  if (!(pages_[page >> 6 & 31] >> (page & 63) & 1)) return nullptr;
  for (Known& k : known_) {
    if (k.key.base_page == page) return &k;
  }
  return nullptr;
}

bool Recolour::knows(const draw::ShaderInfo& stage, const uint32_t (*fetch)[6], bool anew) {
  if (anew || draw_.stage != &stage || draw_.version != known_version_) {
    draw_ = {&stage, known_version_, false};
    for (const draw::TextureBinding& b : stage.textures) draw_.any |= find(fetch[b.fetch_constant & 31]) != nullptr;
  }
  return draw_.any;
}

void Recolour::present(const std::vector<NightRoom>& rooms, uint32_t rooms_version) {
  if (rooms_version != houses_version_) {
    houses_version_ = rooms_version;
    houses_.clear(), far_.clear();
    for (const NightRoom& r : rooms) {
      bool known = false;
      for (size_t i = 0; i + 2 < houses_.size() && !known; i += 3)
        known = houses_[i] == r.building[0] && houses_[i + 1] == r.building[1] && houses_[i + 2] == r.building[2];
      if (known) continue;
      houses_.insert(houses_.end(), r.building, r.building + 3);
      far_.push_back(r.intact[1]);
    }
    seen_.assign(houses_.size() / 3, 0);
  }
  ++frame_;
  if (frame_ % 600 == 0) {
    for (Known& k : known_) {
      if (k.asked + kKeepFrames >= frame_) continue;
      for (Known::Copy& c : k.copies) c.texture.release(), c.made_from = 0, c.wanted = false;
    }
  }
}

std::vector<uint64_t> Recolour::roofs_seen(const std::vector<NightRoom>& rooms) const {
  std::vector<uint64_t> out(rooms.size(), 0);
  for (size_t r = 0; r < rooms.size(); ++r)
    for (size_t i = 0; i + 2 < houses_.size() && i / 3 < seen_.size(); i += 3)
      if (houses_[i] == rooms[r].building[0] && houses_[i + 1] == rooms[r].building[1] &&
          houses_[i + 2] == rooms[r].building[2])
        out[r] = seen_[i / 3];
  return out;
}

uint32_t Recolour::calls() const {
  return uint32_t(draw::kHookChoose) | uint32_t(draw::kHookConstants) | uint32_t(draw::kHookBefore);
}

void Recolour::choose(const draw::DrawHookInfo& draw, draw::DrawChoice&) {
  at_hut_ = false, palm_ = Palms::kNone, hide_ = false, raid_draw_ = kNone, head_draw_ = 0;
  const draw::ShaderInfo* const pixel = draw.stages[1];
  if (!pixel || !draw.fetch || known_.empty() || !knows(*pixel, draw.fetch, true)) return;
  for (const draw::TextureBinding& b : pixel->textures) {
    const Known* const k = find(draw.fetch[b.fetch_constant & 31]);
    if (!k) continue;
    if (k->kind >= kBomberUS && k->kind <= kBomb) raid_draw_ = k->kind;
    if (!ChristmasHeadsWanted()) continue;
    // (The Japanese uniform is their scout's cap too.)
    if (k->kind >= kSoldierHeadUS) head_draw_ = uint8_t(kHeadUS + k->kind - kSoldierHeadUS);
    if (k->kind == kUniformJP && !head_draw_) head_draw_ = kKitJP;
  }
  // (Helmets and caps matter to the hats alone: a carried present sits by the head.)
  if (head_draw_ > kHeadJP && !ChristmasHatsOn()) head_draw_ = 0;
}

// Whether a draw may be a house's mesh from far off, by its index count. BF_FEATURES_EVENT_FAR_ROOFS=0: never, so the
// sweets stand on the roofs near the camera only.
bool Recolour::far_house(const draw::DrawHookInfo& draw) const {
  static const bool on = [] {
    const char* v = std::getenv("BF_FEATURES_EVENT_FAR_ROOFS");
    return !v || *v != '0';
  }();
  if (!on || !draw.call || !draw.stages[1]) return false;
  const uint32_t indices = draw.call->part.draw.initiator >> 16;
  return indices && std::find(far_.begin(), far_.end(), indices) != far_.end();
}

// The vertex stage's constants are looked at (never changed) for the draws with a house's shared texture.
bool Recolour::changes_constants(const draw::DrawHookInfo& draw, uint32_t stage, uint64_t) {
  const draw::ShaderInfo* const pixel = draw.stages[1];
  if (stage != 0) return false;
  if (raid_draw_ || head_draw_ || sleigh_.raid(frame_)) return true;
  if (far_house(draw)) return true;
  if (!pixel || !draw.fetch || houses_.empty() || known_.empty() || !knows(*pixel, draw.fetch)) return false;
  for (const draw::TextureBinding& b : pixel->textures) {
    const Known* const k = find(draw.fetch[b.fetch_constant & 31]);
    if (k && (hut_kind(k->kind) || k->kind == kHutGrey)) return true;
  }
  return false;
}

// At a building with rooms: a rigid 3x4 matrix in c16 to c47 whose place is within 0.75 m of one.
void Recolour::constants(const draw::DrawHookInfo& draw, draw::DrawConstants& c) {
  if (c.stage != 0 || !c.registers) return;
  if (head_draw_) head(draw, c.registers);
  // The air raid (D423): the bombers' places kept for the sleigh; once it can be drawn, the bombers, their parts and
  // shadows are left out, and their bombs are presents.
  int object = -1;
  if (raid_draw_ == kBomberUS || raid_draw_ == kBomberJP) {
    sleigh_.planes(c.registers, frame_);
    hide_ = sleigh_.ready(), object = 17;
  } else if (sleigh_.ready() && raid_draw_ == kBomb) {
    hide_ = sleigh_.bomb(c.registers, frame_), object = 16;
  } else if (sleigh_.ready() && sleigh_.raid(frame_) && draw.call) {
    // (D427: only a model's draw, by its vertex shader's world or bone registers.)
    const features::MatrixRegisters* const row = features::matrix_registers(draw.call->vertex_hash);
    if (row && (row->world != features::kNoRegister || row->bones != features::kNoRegister)) {
      hide_ = sleigh_.part(c.registers, frame_, row->world, row->bones), object = 16;
    }
  }
  if (hide_) {
    std::memcpy(view_projection_, c.registers + 12 * 4, sizeof(view_projection_));
    for (int i = 0; i < 3; ++i) place_[i] = c.registers[(object + i) * 4 + 3];
  }
  if (houses_.empty()) return;
  for (uint32_t first = 16; first + 3 <= 48 && !at_hut_; ++first) {
    const float* const w = c.registers + first * 4;
    bool rigid = true;
    for (int r = 0; r < 3 && rigid; ++r)
      for (int q = 0; q < 3 && rigid; ++q) {
        const float d = w[r * 4] * w[q * 4] + w[r * 4 + 1] * w[q * 4 + 1] + w[r * 4 + 2] * w[q * 4 + 2];
        rigid = std::abs(d - (r == q ? 1.0f : 0.0f)) < 0.02f;
      }
    if (!rigid) continue;
    for (size_t i = 0; i + 2 < houses_.size() && !at_hut_; i += 3) {
      const float dx = w[3] - houses_[i], dy = w[7] - houses_[i + 1], dz = w[11] - houses_[i + 2];
      at_hut_ = dx * dx + dy * dy + dz * dz < 0.75f * 0.75f;
      house_ = i / 3;
    }
    first += 2;  // (its three rows)
  }
  if (!at_hut_) return;
  ++counts_.at_huts;
  if (!far_house(draw) || draw.call->part.draw.initiator >> 16 != far_[house_]) return;
  // Far off there is no draw of the roof alone. The mesh has a number for each part of the house in c21 to c31, 1 while
  // the part stands. With a house blown up all of them are 0, and the mesh is drawn on, with nothing to see of it: the
  // original goes by the draw alone, and its sweets hang in the air there.
  const float* const parts = c.registers + 21 * 4;
  if (std::any_of(parts, parts + 11 * 4, [](float part) { return part != 0.0f; })) seen_[house_] = frame_;
}

// A soldier's head or kit drawn into the picture, with depth: where it is, from its own vertices.
void Recolour::head(const draw::DrawHookInfo& draw, const float* constants) {
  const draw::HostDraws::Last* const last = draw.last;
  if (!last || !draw.call || !draw.fetch || !draw.vertex_analysis || !draw.memory.data) return;
  if (!draw.call->surfaces[0].object || !last->fixed.state.depth_test || !last->fixed.state.depth_write) return;
  HeadDraw d;
  if (!HeadLayout(draw.call->vertex_hash, d)) return;
  // The shader's one vertex fetch constant.
  int constant = -1;
  for (int i = 95; i >= 0; --i)
    if (draw.vertex_analysis->vertex_fetch_bitmap[i / 32] >> (i % 32) & 1) constant = i;
  if (constant < 0) return;
  const uint32_t* const words = &draw.fetch[0][0] + constant * 2;
  const uint64_t address = words[0] & 0x1FFFFFFCu, size = uint64_t(words[1] >> 2 & 0xFFFFFF) * 4;
  if (!size || address + size > draw.memory.size) return;
  d.constants = constants;
  d.vertices = draw.memory.data + address;
  d.vertex_count = uint32_t(size / d.stride);
  const auto& guest = draw.call->part.draw;
  if (((guest.initiator >> 6) & 3) == 0) {  // indices in guest memory
    const uint64_t base = guest.dma_base & 0x1FFFFFFFu;
    d.index_count = guest.initiator >> 16;
    d.index_32 = (guest.initiator >> 11 & 1) != 0;
    if (base + uint64_t(d.index_count) * (d.index_32 ? 4 : 2) > draw.memory.size) return;
    d.indices = draw.memory.data + base;
    d.index_offset = draw.call->part.index_offset;
  }
  const VkViewport& v = last->host_viewport;
  gfx::Viewport viewport;
  viewport.TopLeftX = v.x, viewport.TopLeftY = v.height < 0.0f ? v.y + v.height : v.y;
  viewport.Width = v.width, viewport.Height = std::abs(v.height);
  viewport.MinDepth = v.minDepth, viewport.MaxDepth = v.maxDepth;
  const VkRect2D& s = last->host_scissor;
  gfx::Rect scissor;
  scissor.left = s.offset.x, scissor.top = s.offset.y;
  scissor.right = s.offset.x + int32_t(s.extent.width), scissor.bottom = s.offset.y + int32_t(s.extent.height);
  d.viewport = &viewport, d.scissor = &scissor;
  d.ndc_scale = last->viewport.ndc_scale, d.ndc_offset = last->viewport.ndc_offset;
  d.depth_func = uint8_t(last->fixed.state.depth_compare);
  ChristmasHatOnHead(d, head_draw_, frame_);
}

bool Recolour::edits(const draw::DrawHookInfo& draw) {
  const draw::ShaderInfo* const pixel = draw.stages[1];
  return hide_ || (pixel && draw.fetch && !known_.empty() && knows(*pixel, draw.fetch));
}

void Recolour::before(const draw::DrawHookInfo& draw, draw::DrawEdit& edit) {
  if (hide_) {  // left out: nothing of it passes a scissor of no size
    const draw::HostDraws::Last* const last = draw.last;
    if (last && draw.call && draw.call->surfaces[0].object && last->fixed.state.depth_test) {
      const VkViewport& v = last->host_viewport;
      gfx::Viewport viewport;
      viewport.TopLeftX = v.x, viewport.TopLeftY = v.height < 0.0f ? v.y + v.height : v.y;
      viewport.Width = v.width, viewport.Height = std::abs(v.height);
      viewport.MinDepth = v.minDepth, viewport.MaxDepth = v.maxDepth;
      const VkRect2D& s = last->host_scissor;
      gfx::Rect scissor;
      scissor.left = s.offset.x, scissor.top = s.offset.y;
      scissor.right = s.offset.x + int32_t(s.extent.width), scissor.bottom = s.offset.y + int32_t(s.extent.height);
      sleigh_.camera(view_projection_, place_, viewport, scissor, last->viewport.ndc_scale, last->viewport.ndc_offset,
                     uint8_t(last->fixed.state.depth_compare), frame_);
    }
    edit.scissor.extent = {0, 0};
    return;
  }
  draw::StageObjects* const objects = edit.objects[1];
  const draw::ShaderInfo* const stage = draw.stages[1];
  if (!objects || !stage || !draw.fetch) return;
  const size_t count = std::min({stage->textures.size(), objects->views.size(), objects->kinds.size()});
  for (size_t i = 0; i < count; ++i) {
    if (objects->kinds[i] != draw::ViewKind::kGuest) continue;
    Known* const k = find(draw.fetch[stage->textures[i].fetch_constant & 31]);
    if (!k) continue;
    uint8_t kind = k->kind;
    if (kind == kPalmBark || kind == kPalmTop) {
      palm_ = kind == kPalmBark ? Palms::kTrunk : Palms::kCrown;
      continue;
    }
    int which = 0;
    if (kind == kHutGrey) {  // the roof's under its tiles, the frames' under their wood, else nothing
      kind = kNone;
      for (const draw::TextureBinding& b : stage->textures) {
        const Known* const detail = find(draw.fetch[b.fetch_constant & 31]);
        if (detail && detail->kind == kHutRoofDf) kind = kHutRoof, which = 1;
        if (detail && detail->kind == kHutWoodDf) kind = kHutTrim;
      }
    }
    if (kind == kNone || kind > kHutWoodDf || (hut_kind(kind) && !at_hut_)) continue;
    if (kind == kHutRoof && house_ < seen_.size()) seen_[house_] = frame_;
    Known::Copy& c = k->copies[which];
    k->asked = frame_;
    c.kind = kind, c.wanted = true;
    // A copy of an earlier load is not drawn with: the game may have loaded the texture before all of it was there.
    const VkImageView view = c.made_from == k->loads ? c.texture.view() : VK_NULL_HANDLE;
    if (view) {
      objects->views[i] = view, c.plain = 0;
      ++counts_.given;
    } else if (c.plain_at != frame_) {
      c.plain_at = frame_;
      ++counts_.plain;
      counts_.plain_most = std::max(counts_.plain_most, ++c.plain);
    }
  }
}

bool Recolour::due() const {
  for (const Known& k : known_)
    for (const Known::Copy& c : k.copies)
      if (c.wanted && c.made_from != k.loads) return true;
  return false;
}

void Recolour::describe(IRenderDevice& device, bool srgb, const Described& use) {
  if (!vs_) vs_ = weather::MakeShader(&device, "xmas_recolour_vs");
  if (!ps_) ps_ = weather::MakeShader(&device, "xmas_recolour_ps");
  if (!vs_ || !ps_) return;
  SamplerDesc linear;
  linear.MinFilter = linear.MagFilter = linear.MipFilter = FILTER_TYPE_LINEAR;
  linear.AddressU = linear.AddressV = linear.AddressW = TEXTURE_ADDRESS_WRAP;
  const ImmutableSamplerDesc sampler{SHADER_TYPE_PIXEL, "srcTex", linear};
  GraphicsPipelineStateCreateInfo info;
  info.PSODesc.Name = "Christmas recolour";
  info.GraphicsPipeline.NumRenderTargets = 1;
  info.GraphicsPipeline.RTVFormats[0] = srgb ? TEX_FORMAT_RGBA8_UNORM_SRGB : TEX_FORMAT_RGBA8_UNORM;
  info.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;
  info.GraphicsPipeline.DepthStencilDesc.DepthEnable = False;
  info.pVS = vs_;
  info.pPS = ps_;
  info.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC;
  info.PSODesc.ResourceLayout.ImmutableSamplers = &sampler;
  info.PSODesc.ResourceLayout.NumImmutableSamplers = 1;
  use(info);
}

void Recolour::ahead(IRenderDevice& device, Recipes& recipes) {
  for (const bool srgb : {false, true})
    describe(device, srgb, [&](const GraphicsPipelineStateCreateInfo& info) { recipes.push_back(IRenderDevice::recipe(info)); });
}

bool Recolour::prepare(IRenderDevice& device) {
  if (state_) return state_ > 0;
  state_ = -1;
  BufferDesc buffer;
  buffer.Name = "Christmas recolour constants";
  buffer.Size = 16;
  buffer.Usage = USAGE_DYNAMIC;
  buffer.BindFlags = BIND_UNIFORM_BUFFER;
  buffer.CPUAccessFlags = CPU_ACCESS_WRITE;
  device.CreateBuffer(buffer, nullptr, &constants_);
  for (int i = 0; i < 2; ++i) {
    describe(device, i != 0, [&](const GraphicsPipelineStateCreateInfo& info) { device.CreateGraphicsPipelineState(info, &pipelines_[i]); });
    if (pipelines_[i]) pipelines_[i]->CreateShaderResourceBinding(&bindings_[i], true);
    if (!bindings_[i]) return false;
  }
  if (!constants_) return false;
  state_ = 1;
  return true;
}

bool Recolour::paint(IRenderDevice& device, IDeviceContext& context, Known& k, Known::Copy& c) {
  ITextureView* const from = c.texture.source(device, *k.texture);
  if (!from) return false;
  uint32_t width = k.texture->desc.extent.width, height = k.texture->desc.extent.height;
  while (width > 1024 || height > 1024) width = std::max(1u, width / 2), height = std::max(1u, height / 2);
  const bool srgb = is_srgb(k.texture->desc.view_format);
  ITexture* const to = c.texture.target(device, width, height, srgb ? TEX_FORMAT_RGBA8_UNORM_SRGB : TEX_FORMAT_RGBA8_UNORM,
                                        "a Christmas recolour");
  if (!to) return false;
  const float values[4] = {float(width), float(height), float(c.kind + (srgb ? 0 : 256)), 0.0f};
  void* data = nullptr;
  context.MapBuffer(constants_, MAP_WRITE, MAP_FLAG_DISCARD, data);
  if (!data) return false;
  std::memcpy(data, values, sizeof(values));
  context.UnmapBuffer(constants_, MAP_WRITE);
  const int i = srgb ? 1 : 0;
  if (auto* v = bindings_[i]->GetVariableByName(SHADER_TYPE_PIXEL, "RecolourConstants")) v->Set(constants_);
  if (auto* v = bindings_[i]->GetVariableByName(SHADER_TYPE_PIXEL, "srcTex")) v->Set(from);
  TextureViewDesc first;
  first.ViewType = TEXTURE_VIEW_RENDER_TARGET;
  first.TextureDim = RESOURCE_DIM_TEX_2D_ARRAY;
  first.MostDetailedMip = 0, first.NumMipLevels = 1;
  first.FirstArraySlice = 0, first.NumArraySlices = 1;
  RefCntAutoPtr<ITextureView> target_view;
  to->CreateView(first, &target_view);
  if (!target_view) return false;
  ITextureView* target = target_view;
  context.SetRenderTargets(1, &target, nullptr, RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  Viewport viewport(0.0f, 0.0f, float(width), float(height));
  context.SetViewports(1, &viewport, 0, 0);
  context.SetPipelineState(pipelines_[i]);
  context.CommitShaderResources(bindings_[i], RESOURCE_STATE_TRANSITION_MODE_TRANSITION);
  context.Draw(DrawAttribs(3, DRAW_FLAG_NONE));
  context.SetRenderTargets(0, nullptr, nullptr, RESOURCE_STATE_TRANSITION_MODE_NONE);
  context.GenerateMips(to->GetDefaultView(TEXTURE_VIEW_SHADER_RESOURCE));
  c.texture.finish(context);
  return true;
}

void Recolour::make(IRenderDevice& device, IDeviceContext& context) {
  const bool can = prepare(device);
  int made = 0;
  for (Known& k : known_) {
    for (Known::Copy& c : k.copies) {
      if (!c.wanted || c.made_from == k.loads) continue;
      if (made++ == 2) return;  // at most two a frame
      c.made_from = k.loads;    // (a failed one is tried again at the next load)
      if (!can || !paint(device, context, k, c)) continue;
      ++counts_.copies;
      if (const char* const name = name_of(c.kind); name && told_ < kTold) {
        ++told_;
        weather::say("event: the {} has the event's colours, made from load {}", name, k.loads);
      }
    }
  }
}

void Recolour::release() {
  known_.clear();
  known_changed();
  for (int i = 0; i < 2; ++i) bindings_[i].Release(), pipelines_[i].Release();
  constants_.Release();
  state_ = 0;
}

}  // namespace bf::render::event
