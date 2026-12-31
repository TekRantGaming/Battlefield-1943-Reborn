// See snow_grass.h. The rules are NativeXRenderer 0.4.8.14's (MIT, Copyright (c) 2026 Gustavo Garcia).
#define XXH_INLINE_ALL  // the header alone, no library to link
#include "snow_grass.h"

#include <xxhash.h>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "../../../draw/src/session.h"
#include "../../../shaders/variants.h"
#include "../../game/frame.h"
#include "../common.h"

namespace bf::render::weather {

using namespace gfx;

namespace {

constexpr uint64_t kKeepFrames = 1800;  // a copy nobody drew with for so long goes

// The grass's textures by their content: the XXH3 of the first 64 KB of the first level as guest memory has it, with the
// guest format and the size in it.
struct Listed {
  uint64_t content;
  uint16_t width, height;
  uint8_t format;
  uint8_t kind;
};
constexpr uint8_t kDxt1 = 18, kDxt5 = 20;
constexpr Listed kListed[] = {
    {0x3204281b5a4e6dcbull, 512, 512, kDxt1, 1},   // Terrains/<level>/Textures: grass_leaf_01_C, Coral Sea's grass_01_C
    {0x3518fc1cb5c71373ull, 512, 512, kDxt1, 1},   // Guadalcanal's GC_sand_grass_01_C
    {0x25065caff441128dull, 512, 512, kDxt1, 1},   // Iwo Jima's IJ_sand_grass_01_C
    {0x2c86450cf7f11c49ull, 1024, 512, kDxt5, 2},  // Objects/Beach_Objects/Vegetation/Textures/Beach_Grass_01_C
    {0x5dd3181572893d94ull, 256, 1024, kDxt5, 3},  // Textures/Trees/MEBushLeaves_01
    {0xdc962679db15e48cull, 256, 256, kDxt5, 4},   // Textures/Undergrowth/UG_Set_01
};

// The pixel shaders of the plants that lay the island's colour over them, and the fetch constant of that colour: the
// game's four, two of them with a point light.
constexpr struct {
  uint64_t pixel_shader;
  uint32_t fetch;
} kTinted[] = {{0xFCA2AAACEE8BA471ull, 2}, {0xCE3B31894DF18360ull, 1}, {0x09205C8411A3A138ull, 2}, {0x5EF04B9976C9F523ull, 1}};

constexpr float kTint[3] = {0.38f, 0.395f, 0.42f};  // what the tint goes to

bool is_srgb(VkFormat format) {
  return format == VK_FORMAT_BC1_RGBA_SRGB_BLOCK || format == VK_FORMAT_BC1_RGB_SRGB_BLOCK ||
         format == VK_FORMAT_BC2_SRGB_BLOCK || format == VK_FORMAT_BC3_SRGB_BLOCK || format == VK_FORMAT_R8G8B8A8_SRGB;
}

uint32_t page_of(const uint32_t (&fetch)[6]) { return fetch[1] >> 12 & 0x1FFFF; }

}  // namespace

SnowGrass::Kind SnowGrass::kind_of(const resources::TextureKey& key, const uint8_t* guest, uint64_t bytes) {
  bool candidate = false;
  for (const Listed& e : kListed) {
    candidate |= uint32_t(key.format) == e.format && key.width == e.width && key.height == e.height;
  }
  if (!candidate || !guest || !bytes) return kNone;
  const uint64_t texels = uint64_t(key.width) * key.height;
  const uint64_t level = uint32_t(key.format) == kDxt1 ? texels / 2 : texels;
  const uint64_t content = XXH3_64bits(guest, size_t(std::min<uint64_t>({level, bytes, 65536}))) ^
                           uint64_t(key.format) << 56 ^ uint64_t(key.width) << 32 ^ uint64_t(key.height) << 16;
  for (const Listed& e : kListed) {
    if (e.content == content) return Kind(e.kind);
  }
  return kNone;
}

void SnowGrass::load(draw::GuestTextureLoad& load) {
  if (!load.texture) return;
  for (Known& k : known_) k.copy.forget(load.texture->image.handle);
  const resources::TextureKey& key = load.texture->key;
  const auto known = std::find_if(known_.begin(), known_.end(),
                                  [&](const Known& k) { return k.key.base_page == key.base_page; });
  // Its other levels alone: the picture is still the one it was.
  if (!load.base) {
    if (known != known_.end() && known->texture == load.texture) ++known->loads;
    return;
  }
  const Kind kind = kind_of(key, load.guest_base, load.guest_base_size);
  if (kind == kNone) {
    if (known != known_.end()) known_.erase(known);  // something else is there now
    return;
  }
  Known& k = known != known_.end() ? *known : known_.emplace_back();
  if (k.kind == kNone) ++counts_.textures;
  k.key = key;
  k.texture = load.texture;
  k.kind = kind;
  ++k.loads;
}

SnowGrass::Known* SnowGrass::find(const uint32_t (&fetch)[6]) {
  const uint32_t page = page_of(fetch);
  for (Known& k : known_) {
    if (k.key.base_page == page) return &k;
  }
  return nullptr;
}

bool SnowGrass::takes_white(Kind kind) const {
  if (switches_.speckle && kind != kGround) return false;
  switch (kind) {
    case kGround: return switches_.ground_white;
    case kPlant: return true;
    case kFoliage: return !switches_.foliage_dust;
    case kUndergrowth: return switches_.undergrowth_white || !switches_.foliage_dust;
    default: return false;
  }
}

void SnowGrass::present(float snowing, const Switches& switches) {
  const auto now = Clock::now();
  const float dt = std::clamp(std::chrono::duration<float>(now - last_).count(), 0.0f, 0.25f), step = dt / 4.0f;
  last_ = now;
  const float want = std::isfinite(snowing) ? std::clamp(snowing, 0.0f, 1.0f) : 0.0f;
  white_ = want > white_ ? std::min(want, white_ + step) : std::max(want, white_ - step);
  const int level = int(std::ceil(white_ * float(kLevels) - 0.001f));
  if ((level > 0) != (level_ > 0)) {
    say("snow: the grass {} (snowing on the map {:.2f})", level ? "turns white" : "has its own colour again", want);
  }
  level_ = level;
  switches_ = switches;
  ++frame_;
  if (frame_ % 600 == 0) {
    for (Known& k : known_) {
      if (k.asked + kKeepFrames < frame_) k.copy.release(), k.level = 0;
    }
  }
}

uint32_t SnowGrass::calls() const {
  if (level_ <= 0 || (switches_.speckle && !switches_.ground_white)) return 0;  // nothing here takes the white
  const bool tint = switches_.tint && !switches_.speckle;
  return uint32_t(draw::kHookBefore) | (tint ? uint32_t(draw::kHookChoose) | uint32_t(draw::kHookConstants) : 0u);
}

void SnowGrass::before(const draw::DrawHookInfo& draw, draw::DrawEdit& edit) {
  draw::StageObjects* const objects = edit.objects[1];
  const draw::ShaderInfo* const stage = draw.stages[1];
  if (!objects || !stage || !draw.fetch || known_.empty()) return;
  const size_t count = std::min({stage->textures.size(), objects->views.size(), objects->kinds.size()});
  for (size_t i = 0; i < count; ++i) {
    if (objects->kinds[i] != draw::ViewKind::kGuest) continue;
    Known* const k = find(draw.fetch[stage->textures[i].fetch_constant & 31]);
    if (!k || !takes_white(k->kind)) continue;
    Picture picture;
    if (!picture_drawn(*k->texture, objects->views[i], pictures_, picture)) continue;
    if (!k->picture.same(picture)) k->picture = picture, k->other = true;
    k->asked = frame_;
    // A copy of an earlier load is not drawn with: the game may have loaded the texture before all of it was there.
    const VkImageView copy = k->made_from == k->loads ? k->copy.view() : VK_NULL_HANDLE;
    if (copy) objects->views[i] = copy, ++counts_.given;
  }
}

void SnowGrass::choose(const draw::DrawHookInfo& draw, draw::DrawChoice& choice) {
  tinted_ = false;
  const draw::ShaderInfo* const stage = draw.stages[1];
  if (!choice.pixel || !stage || !draw.call || !draw.fetch || (draw.classes & features::kClassWeapon)) return;
  uint32_t fetch = ~0u;
  for (const auto& t : kTinted) {
    if (t.pixel_shader == draw.call->pixel_hash) fetch = t.fetch;
  }
  if (fetch == ~0u) return;
  bool grass = false;
  for (const draw::TextureBinding& b : stage->textures) {
    const Known* const k = find(draw.fetch[b.fetch_constant & 31]);
    if (!k || k->kind == kGround || !takes_white(k->kind)) continue;
    if (b.fetch_constant == fetch) return;  // the grass's own picture and no tint
    grass = true;
  }
  if (!grass) return;
  draw::HostDraws& draws = session_.draws();
  draw::Pipelines* const pipelines = draws.pipelines();
  const uint32_t id = draw::kVariantTint + fetch;
  bool known = false;
  const draw::Pipelines::Shader* tinted = pipelines->variant(*choice.pixel, id, &known);
  if (!known) {
    const std::vector<uint32_t> words = draws.words(*choice.pixel);
    const std::vector<uint32_t> made = bf_shaders::MakeTintPixelShader(words.data(), words.size(), fetch);
    std::string error;
    tinted = pipelines->add_variant(*choice.pixel, id, made.data(), made.size(), &error);
    if (!tinted) warn("snow: the tint of pixel shader {:016X} stays the game's: {}", draw.call->pixel_hash, error);
  }
  if (!tinted) return;
  choice.pixel = tinted;
  tinted_ = true;
  // A tint kept gamma encoded goes to the encoded colour.
  const bool gamma = (draw.fetch[fetch][0] >> 2 & 3) == 3;
  for (int i = 0; i < 3; ++i) tint_[i] = gamma ? std::pow(kTint[i], 1.0f / 2.2f) : kTint[i];
  tint_[3] = white();
}

void SnowGrass::constants(const draw::DrawHookInfo& draw, draw::DrawConstants& c) {
  if (!tinted_ || !c.system || !draw.last) return;
  if (!draw.last->chosen) {  // its pipeline is still being made: the game's own tint until then
    tinted_ = false;
    ++counts_.tints_waiting;
    return;
  }
  std::memcpy(c.system->soft_shadow[3], tint_, sizeof(tint_));
  ++counts_.tinted;
}

// Whether a draw of the frame that ended (`asked`, its number was one less) wants another copy than there is.
bool SnowGrass::wants(const Known& k) const {
  if (k.asked + 1 != frame_) return false;
  if (k.made_from != k.loads || k.other) return true;
  return !k.failed && k.level != level_;
}

bool SnowGrass::due() const {
  return level_ > 0 && std::any_of(known_.begin(), known_.end(), [&](const Known& k) { return wants(k); });
}

void SnowGrass::make(IRenderDevice& device, IDeviceContext& context) {
  int made = 0;
  for (Known& k : known_) {
    if (!wants(k)) continue;
    // A feature's picture can have gone since the draw.
    Picture now_there;
    if (k.picture.number && (!pictures_(k.picture.view, now_there) || !now_there.same(k.picture))) continue;
    if (made++ == 2) break;
    k.made_from = k.loads, k.level = level_, k.other = false, k.failed = true;
    ITextureView* const from = k.copy.source(device, k.picture);
    if (!from) continue;
    uint32_t width = k.picture.width, height = k.picture.height;
    while (width > 1024 || height > 1024) width = std::max(1u, width / 2), height = std::max(1u, height / 2);
    const int srgb = is_srgb(k.picture.format) ? 1 : 0;
    ITexture* const to = k.copy.target(device, width, height, srgb ? TEX_FORMAT_RGBA8_UNORM_SRGB : TEX_FORMAT_RGBA8_UNORM,
                                       "the grass with snow");
    if (!pass_.draw(device, context, from, to, white())) continue;
    k.copy.finish(context);
    k.failed = false;
    ++counts_.copies;
  }
}

void SnowGrass::release() {
  known_.clear();
  pass_.release();
}

}  // namespace bf::render::weather
