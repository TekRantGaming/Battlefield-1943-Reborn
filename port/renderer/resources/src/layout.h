// Where a texture's texels lie in guest memory (task T-0042). Nothing from the game is in this file.
//
// The rules are the hardware's, as the XDK's texture functions and Xenia's texture_util (BSD licence, the
// reference the differential test compares with) describe them:
// - The base level is at the base page, every mip from 1 on at the mip page.
// - Both are stored as tiles of 32x32 blocks (32x32x4 for 3D) for the strides: the base row pitch is the fetch
//   constant's pitch, a mip's is next_pow2(width) >> level, both aligned to 32 blocks. Linear mips align their
//   rows to 256 bytes. Each array slice and each level starts on 4 KB.
// - With packed mips, every level whose width or height is 16 texels or less sits inside the last level that is
//   larger (the packed level), at an offset of its own.
// - A tiled block's address within a slice is the hardware's tiled address function (tiled_offset_2d, _3d).
#pragma once
#include <cstdint>

#include "fetch.h"
#include "formats.h"

namespace bf::resources {

constexpr uint32_t kMaxMips = 14;
constexpr uint32_t kTileSize = 32;           // blocks, along X and Y
constexpr uint32_t kTileDepth = 4;           // slices of a 3D tile
constexpr uint32_t kSubresourceAlign = 4096;  // bytes, each array slice and level
constexpr uint32_t kLinearRowAlign = 256;     // bytes, the rows of linear mips

// The byte offset of block (x, y) in a tiled 2D slice. `pitch` is in blocks (aligned to 32 here). The function
// is also right for negative and out of range coordinates, as the hardware's.
int32_t tiled_offset_2d(int32_t x, int32_t y, uint32_t pitch, uint32_t bytes_per_block_log2);
// The same for block (x, y, z) of a tiled 3D level. `height` is the slice height in blocks (aligned to 32 here).
int32_t tiled_offset_3d(int32_t x, int32_t y, int32_t z, uint32_t pitch, uint32_t height,
                        uint32_t bytes_per_block_log2);
// The end of the memory the blocks [0, right) x [0, bottom) (x [0, back)) of a tiled slice can touch.
uint32_t tiled_upper_bound_2d(uint32_t right, uint32_t bottom, uint32_t pitch, uint32_t bytes_per_block_log2);
uint32_t tiled_upper_bound_3d(uint32_t right, uint32_t bottom, uint32_t back, uint32_t pitch, uint32_t height,
                              uint32_t bytes_per_block_log2);

// The level that holds the packed mips of a texture of this size.
uint32_t packed_mip_level(uint32_t width, uint32_t height);
// The offset of `mip` inside the packed level, in blocks (x, y) and slices (z). False and zeros when that mip is
// not packed.
bool packed_mip_offset(uint32_t width, uint32_t height, uint32_t depth, Format format, uint32_t mip,
                       uint32_t& x_blocks, uint32_t& y_blocks, uint32_t& z_blocks);

struct LevelLayout {
  uint32_t row_pitch_bytes;
  uint32_t z_slice_stride_block_rows;
  uint32_t array_slice_stride_bytes;
  // The blocks the level holds (with the packed level: every level stored in it).
  uint32_t x_extent_blocks, y_extent_blocks, z_extent;
  // The bytes one array slice and the whole level can touch, from the slice's or level's start.
  uint32_t array_slice_data_extent_bytes;
  uint32_t level_data_extent_bytes;
};

struct GuestLayout {
  LevelLayout base;
  LevelLayout mips[kMaxMips];  // index by level; with packed level 0 the mips' tail is mips[0]
  uint32_t mip_offsets_bytes[kMaxMips];  // from the mip page
  uint32_t mips_total_extent_bytes;
  uint32_t max_level;
  uint32_t packed_level;  // 0xFFFFFFFF when there are no packed mips
  uint32_t array_size;
};

GuestLayout guest_layout(Dimension dimension, uint32_t base_pitch_div_32, uint32_t width, uint32_t height,
                         uint32_t depth_or_array_size, bool tiled, Format format, bool packed_mips, bool has_base,
                         uint32_t max_level);

inline GuestLayout guest_layout(const TextureKey& key) {
  return guest_layout(key.dimension, key.pitch_div_32, key.width, key.height, key.depth_or_array_size, key.tiled,
                      key.format, key.packed_mips, key.base_page != 0, key.mip_max_level);
}

}  // namespace bf::resources
