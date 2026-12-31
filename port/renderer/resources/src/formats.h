// The Xenos texture formats as the native resources see them (task T-0042). Nothing from the game is in this
// file. The block sizes are those of the hardware. The load kind of each format is the one NativeXRenderer
// chooses (its kHostFormats table), so that a texture loaded here can be compared with its load.
#pragma once
#include <cstdint>

namespace bf::resources {

// The 6 bit format of a texture fetch constant (dword 1, bits 0 to 5).
enum class Format : uint32_t {
  k_1_REVERSE = 0,
  k_1 = 1,
  k_8 = 2,
  k_1_5_5_5 = 3,
  k_5_6_5 = 4,
  k_6_5_5 = 5,
  k_8_8_8_8 = 6,
  k_2_10_10_10 = 7,
  k_8_A = 8,
  k_8_B = 9,
  k_8_8 = 10,
  k_Cr_Y1_Cb_Y0_REP = 11,
  k_Y1_Cr_Y0_Cb_REP = 12,
  k_16_16_EDRAM = 13,
  k_8_8_8_8_A = 14,
  k_4_4_4_4 = 15,
  k_10_11_11 = 16,
  k_11_11_10 = 17,
  k_DXT1 = 18,
  k_DXT2_3 = 19,
  k_DXT4_5 = 20,
  k_16_16_16_16_EDRAM = 21,
  k_24_8 = 22,
  k_24_8_FLOAT = 23,
  k_16 = 24,
  k_16_16 = 25,
  k_16_16_16_16 = 26,
  k_16_EXPAND = 27,
  k_16_16_EXPAND = 28,
  k_16_16_16_16_EXPAND = 29,
  k_16_FLOAT = 30,
  k_16_16_FLOAT = 31,
  k_16_16_16_16_FLOAT = 32,
  k_32 = 33,
  k_32_32 = 34,
  k_32_32_32_32 = 35,
  k_32_FLOAT = 36,
  k_32_32_FLOAT = 37,
  k_32_32_32_32_FLOAT = 38,
  k_32_AS_8 = 39,
  k_32_AS_8_8 = 40,
  k_16_MPEG = 41,
  k_16_16_MPEG = 42,
  k_8_INTERLACED = 43,
  k_32_AS_8_INTERLACED = 44,
  k_32_AS_8_8_INTERLACED = 45,
  k_16_INTERLACED = 46,
  k_16_MPEG_INTERLACED = 47,
  k_16_16_MPEG_INTERLACED = 48,
  k_DXN = 49,
  k_8_8_8_8_AS_16_16_16_16 = 50,
  k_DXT1_AS_16_16_16_16 = 51,
  k_DXT2_3_AS_16_16_16_16 = 52,
  k_DXT4_5_AS_16_16_16_16 = 53,
  k_2_10_10_10_AS_16_16_16_16 = 54,
  k_10_11_11_AS_16_16_16_16 = 55,
  k_11_11_10_AS_16_16_16_16 = 56,
  k_32_32_32_FLOAT = 57,
  k_DXT3A = 58,
  k_DXT5A = 59,
  k_CTX1 = 60,
  k_DXT3A_AS_1_1_1_1 = 61,
  k_8_8_8_8_GAMMA_EDRAM = 62,
  k_2_10_10_10_FLOAT_EDRAM = 63,
};

// How the host gets the texels of a format.
enum class LoadKind : uint8_t {
  kNone,     // no host format: the texture is not made
  kCopy,     // the guest blocks as they are, in host byte order: the 8, 16, 32, 64 and 128 bit loads
  kConvert,  // a conversion to another host format (R5G6B5 to RGBA8, CTX1 to RG8, depth, DXT3A and so on)
};

struct FormatInfo {
  uint8_t block_width;   // texels
  uint8_t block_height;  // texels
  uint8_t bits_per_texel;
  LoadKind load;
  // Bytes of one block, as the layout rules count them: width * height * bits / 8, rounded down. 0 for k_1.
  uint32_t bytes_per_block() const { return uint32_t(block_width) * block_height * bits_per_texel / 8; }
};

const FormatInfo& format_info(Format format);

// The format the texture is stored in when the fetch constant names a view of another one (the EXPAND, AS and
// GAMMA formats). The texture cache keys and loads textures by this format.
Format base_format(Format format);

const char* format_name(Format format);

// floor(log2(v)) for v > 0, and 0 for 0 (the layout rules never pass 0 where it matters).
inline uint32_t log2_floor(uint32_t v) {
  uint32_t r = 0;
  while (v >>= 1) ++r;
  return r;
}
// ceil(log2(v)) for v > 0, and 0 for 0 and 1.
inline uint32_t log2_ceil(uint32_t v) { return v <= 1 ? 0 : log2_floor(v - 1) + 1; }
// The smallest power of two that is v or more, for v > 0.
inline uint32_t next_pow2(uint32_t v) { return v <= 1 ? 1 : 1u << log2_ceil(v); }
inline uint32_t align_up(uint32_t v, uint32_t a) { return (v + a - 1) / a * a; }

}  // namespace bf::resources
