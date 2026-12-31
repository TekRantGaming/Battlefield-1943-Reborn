// A texture fetch constant read into the fields the native resources need (task T-0042). Nothing from the game
// is in this file. The six words are those of the device's fetch slot (`dev + 1152 + 24 * slot`), each read as
// a big endian word from guest memory. Bit numbers below count from the low bit of each word.
#pragma once
#include <cstdint>

#include "formats.h"

namespace bf::resources {

enum class Dimension : uint32_t { k1D = 0, k2DOrStacked = 1, k3D = 2, kCube = 3 };

// The 2 bit endian field of dword 1. How a load applies it depends on the block size (endian_xor in load.h).
enum class Endian : uint32_t { kNone = 0, k8in16 = 1, k8in32 = 2, k16in32 = 3 };

struct FetchWords {
  uint32_t dword[6];
};

// The raw fields, as the hardware packs them.
struct FetchFields {
  uint32_t type;           // dword 0 bits 0..1: 2 is a texture, 0 an invalid texture
  uint32_t pitch_div_32;   // dword 0 bits 22..30
  bool tiled;              // dword 0 bit 31
  Format format;           // dword 1 bits 0..5
  Endian endian;           // dword 1 bits 6..7
  bool stacked;            // dword 1 bit 10
  uint32_t base_address;   // dword 1 bits 12..31, in 4 KB pages
  uint32_t size;           // dword 2, read by the dimension
  uint32_t mip_min_level;  // dword 4 bits 2..5
  uint32_t mip_max_level;  // dword 4 bits 6..9
  Dimension dimension;     // dword 5 bits 9..10
  bool packed_mips;        // dword 5 bit 11
  uint32_t mip_address;    // dword 5 bits 12..31, in 4 KB pages
};

FetchFields read_fetch(const FetchWords& words);

// What the texture cache keys a texture by, from the fetch constant: the size and the pages with the mip range
// cleaned up by what is really there. `valid` is false when the constant names no texture (wrong type, no page,
// or a 1D texture with tiling or packed mips set).
struct TextureKey {
  bool valid;
  uint32_t base_page;  // 17 bits: 4 KB page of the base level, 0 when the base is not used
  uint32_t mip_page;   // 17 bits: 4 KB page of the mips, 0 when there are none
  Dimension dimension;
  uint32_t width;   // texels
  uint32_t height;  // texels, 1 for 1D
  uint32_t depth_or_array_size;  // slices for stacked, depth for 3D, 6 for cube, 1 otherwise
  uint32_t pitch_div_32;
  uint32_t mip_max_level;
  bool tiled;
  bool packed_mips;
  Format format;  // the base format (base_format)
  Endian endian;
};

// The size and page cleanup the SDK's texture_util does for a fetch constant, and the key of its texture cache.
// `width_minus_1` and the others are the raw values for the dimension. `type_invalid_allowed` takes type 0 as a
// texture too (the SDK's cvar gpu_allow_invalid_fetch_constants).
struct Subresources {
  uint32_t width_minus_1, height_minus_1, depth_or_array_size_minus_1;
  uint32_t base_page, mip_page, mip_min_level, mip_max_level;
};
Subresources subresources(const FetchFields& fetch);
TextureKey texture_key(const FetchWords& words, bool type_invalid_allowed);

}  // namespace bf::resources
