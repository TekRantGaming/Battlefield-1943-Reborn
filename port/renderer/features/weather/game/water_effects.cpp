// See water_effects.h.
#define XXH_INLINE_ALL  // the header alone, no library to link
#include "water_effects.h"

#include <xxhash.h>

#include <algorithm>
#include <cstring>

namespace bf::render::weather {

namespace {

constexpr uint32_t kDxt5a = 59, kWidth = 1024, kHeight = 2048;
constexpr uint64_t kLevel = uint64_t(kWidth) * kHeight / 2;

// Levels/<map>/EmitterTextureAlpha. The places are those the map's own emitters have for the pictures WaterRipplesCircular_C_01,
// rotrodraft_2 and WaterWakes_01_C. No land picture of the same map comes nearer to one than 6 of 2048 parts.
constexpr WaterEffects::Picture kPictures[] = {
    {0x51299492a57d43bcull,  // iwo_jima_s
     {{0.0029296875f, 0.50146484375f, 0.244140625f, 0.1220703125f},
      {0.4326171875f, 0.72021484375f, 0.119140625f, 0.0595703125f},
      {0.0029296875f, 0.79052734375f, 0.119140625f, 0.0283203125f}}},
    {0x232e6cc737f149f2ull,  // wake_island_s
     {{0.25146484375f, 0.5029296875f, 0.1220703125f, 0.244140625f},
      {0.62646484375f, 0.3310546875f, 0.0595703125f, 0.119140625f},
      {0.56396484375f, 0.9404296875f, 0.0595703125f, 0.056640625f}}},
    {0xdc080eac1d5e50ddull,  // guadal_canal
     {{0.50146484375f, 0.5029296875f, 0.1220703125f, 0.244140625f}, {0.62646484375f, 0.4560546875f, 0.0595703125f, 0.119140625f}, {}}},
    {0x53c1c2cf25071a4cull,  // coral_sea
     {{0.50146484375f, 0.2529296875f, 0.1220703125f, 0.244140625f}, {0.62646484375f, 0.3779296875f, 0.0595703125f, 0.119140625f}, {}}},
    {0x8a79caa40be83dbdull,  // wake_island_tutorial
     {{0.50146484375f, 0.0029296875f, 0.1220703125f, 0.244140625f},
      {0.62646484375f, 0.5810546875f, 0.0595703125f, 0.119140625f},
      {0.68896484375f, 0.5810546875f, 0.0595703125f, 0.056640625f}}},
};

// As a WaterPlace holds them (shaders/variants.h): each begins at a whole 2048th, and is smaller than the picture.
constexpr bool fit() {
  for (const WaterEffects::Picture& p : kPictures) {
    for (const float(&place)[4] : p.places) {
      for (int i = 0; i < 2; ++i) {
        const float at = place[i] * 2048.0f;
        if (at != float(int(at)) || place[2 + i] < 0.0f || place[i] + place[2 + i] >= 1.0f) return false;
      }
    }
    if (!p.places[0][2]) return false;
  }
  return true;
}
static_assert(fit());

// NativeXRenderer's eight (D672). The place is in the second of the vertex shader's outputs, or in the fifth of those that
// light their bumps.
constexpr WaterEffects::Shader kShaders[] = {
    {0x0F79C07341B8A6DAull, 1, 4}, {0x2787E655836200FEull, 1, 1}, {0x56764E04420DC7EFull, 2, 1}, {0x66C95D39154FF344ull, 2, 4},
    {0x92E4718A17BA7DE8ull, 4, 4}, {0xCB44050787464809ull, 2, 4}, {0xDE60E17F72CE8181ull, 1, 1}, {0xE20CB2628975A77Dull, 0, 1}};

uint32_t page_of(const uint32_t (&fetch)[6]) { return fetch[1] >> 12 & 0x1FFFF; }

}  // namespace

const WaterEffects::Shader* WaterEffects::shader(uint64_t pixel_hash) {
  for (const Shader& s : kShaders) {
    if (s.hash == pixel_hash) return &s;
  }
  return nullptr;
}

const WaterEffects::Picture* WaterEffects::picture(const resources::TextureKey& key, const uint8_t* guest, uint64_t bytes) {
  if (uint32_t(key.format) != kDxt5a || key.width != kWidth || key.height != kHeight || !guest || bytes < kLevel) return nullptr;
  const uint64_t content = XXH3_64bits(guest, size_t(kLevel));
  for (const Picture& p : kPictures) {
    if (p.content == content) return &p;
  }
  return nullptr;
}

void WaterEffects::load(draw::GuestTextureLoad& load) {
  if (!load.texture || !load.base) return;  // (its other levels alone: the picture is still the one it was)
  const uint32_t page = load.texture->key.base_page;
  const Picture* const is = picture(load.texture->key, load.guest_base, load.guest_base_size);
  std::erase_if(known_, [page](const Known& k) { return k.page == page; });
  if (is) known_.push_back({page, is});
}

const WaterEffects::Picture* WaterEffects::picture_of(const Shader& shader, const uint32_t (*fetch)[6]) const {
  if (!fetch || known_.empty()) return nullptr;
  const uint32_t page = page_of(fetch[shader.picture]);
  for (const Known& k : known_) {
    if (k.page == page) return k.picture;
  }
  return nullptr;
}

bool WaterEffects::has_water(const Picture& picture, const float* emitters) {
  for (const float(&place)[4] : picture.places) {
    if (!place[2]) continue;
    for (uint32_t i = 0; i < kEmitterRegisters; ++i) {
      if (!std::memcmp(emitters + size_t(i) * 4, place, sizeof(place))) return true;
    }
  }
  return false;
}

}  // namespace bf::render::weather
