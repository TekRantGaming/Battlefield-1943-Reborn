// Reading a texture fetch constant (task T-0042). See fetch.h.
#include "fetch.h"

namespace bf::resources {

namespace {

constexpr uint32_t bits(uint32_t word, uint32_t low, uint32_t count) { return (word >> low) & ((1u << count) - 1); }

uint32_t max_u32(uint32_t a, uint32_t b) { return a > b ? a : b; }
uint32_t min_u32(uint32_t a, uint32_t b) { return a < b ? a : b; }

}  // namespace

FetchFields read_fetch(const FetchWords& w) {
  FetchFields f;
  f.type = bits(w.dword[0], 0, 2);
  f.pitch_div_32 = bits(w.dword[0], 22, 9);
  f.tiled = bits(w.dword[0], 31, 1) != 0;
  f.format = Format(bits(w.dword[1], 0, 6));
  f.endian = Endian(bits(w.dword[1], 6, 2));
  f.stacked = bits(w.dword[1], 10, 1) != 0;
  f.base_address = bits(w.dword[1], 12, 20);
  f.size = w.dword[2];
  f.mip_min_level = bits(w.dword[4], 2, 4);
  f.mip_max_level = bits(w.dword[4], 6, 4);
  f.dimension = Dimension(bits(w.dword[5], 9, 2));
  f.packed_mips = bits(w.dword[5], 11, 1) != 0;
  f.mip_address = bits(w.dword[5], 12, 20);
  return f;
}

Subresources subresources(const FetchFields& f) {
  Subresources s{};
  switch (f.dimension) {
    case Dimension::k1D:
      s.width_minus_1 = bits(f.size, 0, 24);
      break;
    case Dimension::k2DOrStacked:
      s.width_minus_1 = bits(f.size, 0, 13);
      s.height_minus_1 = bits(f.size, 13, 13);
      s.depth_or_array_size_minus_1 = f.stacked ? bits(f.size, 26, 6) : 0;
      break;
    case Dimension::k3D:
      s.width_minus_1 = bits(f.size, 0, 11);
      s.height_minus_1 = bits(f.size, 11, 11);
      s.depth_or_array_size_minus_1 = bits(f.size, 22, 10);
      break;
    case Dimension::kCube:
      // Always six faces, whatever the stack depth field says.
      s.width_minus_1 = bits(f.size, 0, 13);
      s.height_minus_1 = bits(f.size, 13, 13);
      s.depth_or_array_size_minus_1 = 5;
      break;
  }

  uint32_t longest_minus_1 = max_u32(s.width_minus_1, s.height_minus_1);
  if (f.dimension == Dimension::k3D) longest_minus_1 = max_u32(longest_minus_1, s.depth_or_array_size_minus_1);
  const uint32_t size_max_level = log2_floor(longest_minus_1 + 1);

  uint32_t base_page = f.base_address & 0x1FFFF;
  uint32_t mip_page = f.mip_address & 0x1FFFF;
  uint32_t mip_min_level = 0, mip_max_level = 0;
  if (mip_page != 0) {
    mip_min_level = min_u32(f.mip_min_level, size_max_level);
    mip_max_level = max_u32(min_u32(f.mip_max_level, size_max_level), mip_min_level);
  }
  if (mip_max_level != 0) {
    // No base page: the texture starts at mip 1. A texture that starts above the base does not use the base.
    if (base_page == 0) mip_min_level = max_u32(mip_min_level, 1);
    if (mip_min_level != 0) base_page = 0;
  } else {
    mip_page = 0;
  }
  s.base_page = base_page;
  s.mip_page = mip_page;
  s.mip_min_level = mip_min_level;
  s.mip_max_level = mip_max_level;
  return s;
}

TextureKey texture_key(const FetchWords& words, bool type_invalid_allowed) {
  TextureKey key{};
  const FetchFields f = read_fetch(words);
  if (f.type != 2 && !(f.type == 0 && type_invalid_allowed)) return key;
  const Subresources s = subresources(f);
  if (s.base_page == 0 && s.mip_page == 0) return key;
  if (f.dimension == Dimension::k1D) {
    // The SDK refuses these: too wide for its 1D textures, or flags that a 1D texture cannot have.
    if (s.width_minus_1 >= 8192 || f.tiled || f.packed_mips) return key;
  }
  key.valid = true;
  key.base_page = s.base_page;
  key.mip_page = s.mip_page;
  key.dimension = f.dimension;
  key.width = s.width_minus_1 + 1;
  key.height = s.height_minus_1 + 1;
  key.depth_or_array_size = s.depth_or_array_size_minus_1 + 1;
  key.pitch_div_32 = f.pitch_div_32;
  key.mip_max_level = s.mip_max_level;
  key.tiled = f.tiled;
  key.packed_mips = f.packed_mips;
  key.format = base_format(f.format);
  key.endian = f.endian;
  return key;
}

}  // namespace bf::resources
