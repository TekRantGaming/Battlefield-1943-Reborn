// The sampler state setters and SetTexture (task T-0040). A fetch constant stays in guest memory in the XDK
// layout, since the engine patches it there (docs/renderer-device.md). It is the texture header's format.
//
// The original bodies are src/d3d/c1083, c1084 and c1090.
#include "samplers.h"

namespace bf::device {
namespace {

uint32_t fetch_word(const Context& c, uint32_t sampler, uint32_t word) {
  return c.device() + at::kFetchConstants + 24 * sampler + 4 * word;
}

}  // namespace

void set_texture(Context& c, uint32_t sampler, uint32_t texture, uint64_t mask) {
  auto& s = c.state.samplers;
  const uint32_t old = c.get(s.texture, sampler);
  if (texture) {
    uint32_t in[6], was[6], out[6];
    c.guest.load_words(texture + 28, in, 6);
    c.guest.load_words(fetch_word(c, sampler, 0), was, 6);
    out[0] = insert(in[0], was[0], 0x003FFC00);  // the sampler's bits stay
    out[1] = insert(gpu_page_bit(in[1]) + (in[1] & 0x1FFFFFFF), was[1], 0x00000800);
    out[2] = in[2];
    out[3] = insert(in[3], was[3], 0x7FF80000);
    out[5] = insert(gpu_page_bit(in[5]) + (in[5] & 0x1FFFFE00), was[5], 0x000001FF);
    uint32_t word4 = insert(was[4], in[4], 0x000003FC);
    uint32_t first = c.get(s.most_detailed, sampler);
    const uint32_t texture_first = (in[4] >> 2) & 0xF;
    if (texture_first > first) first = texture_first;
    for (uint32_t i : {0u, 1u, 2u, 3u, 5u}) c.guest.store32(fetch_word(c, sampler, i), out[i]);
    // The original reads the texture's word 4 again after those stores.
    const uint32_t texture_last = (c.guest.load32(texture + 44) >> 6) & 0xF;
    uint32_t last = c.get(s.least_detailed, sampler);
    if (texture_last < last) last = texture_last;
    word4 = insert(word4, first << 2, 0x3C);
    word4 = insert(word4, last << 6, 0x3C0);
    c.guest.store32(fetch_word(c, sampler, 4), word4);
    c.mark_fetch(mask);
  }
  c.put(s.texture, sampler, texture);
  release_resource(c, old);
}

namespace sampler {
namespace {

void patch(Context& c, uint32_t sampler, uint32_t word, uint32_t value, uint32_t mask) {
  const uint32_t address = fetch_word(c, sampler, word);
  c.guest.store32(address, insert(c.guest.load32(address), value, mask));
  c.mark_fetch(dirty::from_top(sampler + 32));
}

uint32_t anisotropy_code(const Context& c, uint32_t value) {
  return c.guest.load32(game::kAnisotropyCodes + 4 * value);
}

// Word 4 bits 0 and 1 from the filter mode and the filters of word 3.
uint32_t filter_word4(uint32_t word4, uint32_t word3, uint32_t mode) {
  const uint32_t field = ((word3 >> 19) & 1) | ((word3 >> 20) & 0xFFE);
  const uint32_t below = (mode >> 2) - 1;
  return insert(word4, (field & below) + (mode & ~below), 3);
}

struct Filter {
  uint32_t own, other, place, code_shift, fields;
};
constexpr Filter kMinified{11, 10, 21, 4, 0x0E600000};
constexpr Filter kMagnified{10, 11, 19, 6, 0x0E180000};

void set_filter(Context& c, uint32_t sampler, uint32_t value, const Filter& f) {
  auto& s = c.state.samplers;
  const uint32_t level = value >> 2;
  uint32_t word4 = c.guest.load32(fetch_word(c, sampler, 4));
  const uint32_t other = (word4 >> f.other) & 1;
  const uint32_t code = anisotropy_code(c, c.get(s.anisotropy, sampler));
  word4 = insert(word4, level << f.own, 1u << f.own);
  const uint32_t anisotropic = code & ~((other | level) - 1);
  const uint32_t bits = (anisotropic << f.code_shift) | level | value;
  uint32_t word3 = c.guest.load32(fetch_word(c, sampler, 3));
  word3 = insert(word3, bits << f.place, f.fields);
  c.guest.store32(fetch_word(c, sampler, 3), word3);
  c.guest.store32(fetch_word(c, sampler, 4), filter_word4(word4, word3, c.get(s.filter_mode, sampler)));
  c.mark_fetch(dirty::from_top(sampler + 32));
}

void set_filter_mode(Context& c, uint32_t sampler, uint32_t keep, uint32_t bits) {
  auto& s = c.state.samplers;
  const uint32_t mode = (c.get(s.filter_mode, sampler) & keep) | bits;  // worked out before it is cut to a byte
  const uint32_t address = fetch_word(c, sampler, 4);
  const uint32_t word3 = c.guest.load32(fetch_word(c, sampler, 3));
  c.guest.store32(address, filter_word4(c.guest.load32(address), word3, mode));
  c.put(s.filter_mode, sampler, uint8_t(mode));
  c.mark_fetch(dirty::from_top(sampler + 32));
}

}  // namespace

#define BF_SET(name, ...) \
  uint64_t name(Context& c, const Args& a) { \
    const uint32_t slot = a.w(1), v = a.w(2); \
    __VA_ARGS__; \
    return 0; \
  }

BF_SET(MinFilter, set_filter(c, slot, v, kMinified))
BF_SET(MagFilter, set_filter(c, slot, v, kMagnified))
BF_SET(MinFilterMode, set_filter_mode(c, slot, ~2u, v << 1))
BF_SET(MagFilterMode, set_filter_mode(c, slot, 0xFE, v))
BF_SET(ForcedFilterMode, set_filter_mode(c, slot, ~4u, v << 2))
BF_SET(MipFilter, patch(c, slot, 3, v << 23, 0x01800000))
BF_SET(BorderColor, patch(c, slot, 5, v ? 1u : 0u, 3))
BF_SET(AddressU, patch(c, slot, 0, v << 10, 0x00001C00))
BF_SET(AddressV, patch(c, slot, 0, v << 13, 0x0000E000))
BF_SET(AddressW, patch(c, slot, 0, v << 16, 0x00070000))
BF_SET(TrilinearThreshold, patch(c, slot, 5, v << 3, 0x18))
BF_SET(GradientBiasH, patch(c, slot, 4, v << 22, 0x07C00000))
BF_SET(GradientBiasV, patch(c, slot, 4, v << 27, 0xF8000000u))
BF_SET(WhiteBorderW, patch(c, slot, 5, v << 2, 4))
BF_SET(ClampPolicy, patch(c, slot, 1, v ? 0u : 0x800u, 0x800))

BF_SET(AnisotropyBias, {
  patch(c, slot, 5, uint32_t(truncate64(fmuls(widen(v), -8.0))) << 5, 0x000001E0);
})

BF_SET(MipMapLodBias, {
  patch(c, slot, 4, uint32_t(truncate64(fmuls(widen(v), 32.0))) << 12, 0x003FF000);
})

BF_SET(MaxAnisotropy, {
  if (c.guest.load32(fetch_word(c, slot, 4)) & 0xC00) {
    patch(c, slot, 3, anisotropy_code(c, v) << 25, 0x0E000000);
  }
  c.put(c.state.samplers.anisotropy, slot, uint8_t(v));
})

BF_SET(MaxMipLevel, {
  if (const uint32_t texture = c.get(c.state.samplers.texture, slot)) {
    const uint32_t own = (c.guest.load32(texture + 44) >> 2) & 0xF;
    patch(c, slot, 4, (own > v ? own : v) << 2, 0x3C);
  }
  c.put(c.state.samplers.most_detailed, slot, uint8_t(v));
})

BF_SET(MinMipLevel, {
  if (const uint32_t texture = c.get(c.state.samplers.texture, slot)) {
    const uint32_t own = (c.guest.load32(texture + 44) >> 6) & 0xF;
    patch(c, slot, 4, (own < v ? own : v) << 6, 0x3C0);
  }
  c.put(c.state.samplers.least_detailed, slot, uint8_t(v));
})

#undef BF_SET

}  // namespace sampler
}  // namespace bf::device
