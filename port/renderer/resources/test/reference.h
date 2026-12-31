// The reference side of the differential test (task T-0042): the SDK's texture_util and NativeXRenderer's load,
// behind plain functions so that the SDK's headers and ours never meet. sdk_reference.cpp is built from the SDK
// in local/ (never committed) by run.py.
#pragma once
#include <cstdint>
#include <vector>

namespace ref {

struct Subresources {
  uint32_t width_minus_1, height_minus_1, depth_or_array_size_minus_1;
  uint32_t base_page, mip_page, mip_min_level, mip_max_level;
};
void format(uint32_t format, uint32_t& block_width, uint32_t& block_height, uint32_t& bits);
void subresources(const uint32_t dwords[6], Subresources& out);

// The SDK texture cache's key of a fetch constant (BindingInfoFromFetchConstant, with the cvar off).
struct Key {
  bool valid;
  uint32_t base_page, mip_page, dimension, width, height, depth_or_array_size, pitch, mip_max_level;
  bool tiled, packed_mips;
  uint32_t format, endian;
};
void key(const uint32_t dwords[6], Key& out);

struct Level {
  uint32_t row_pitch_bytes, z_slice_stride_block_rows, array_slice_stride_bytes;
  uint32_t x_extent_blocks, y_extent_blocks, z_extent;
  uint32_t array_slice_data_extent_bytes, level_data_extent_bytes;
};
struct Layout {
  Level base;
  Level mips[14];
  uint32_t mip_offsets_bytes[14];
  uint32_t mips_total_extent_bytes, max_level, packed_level, array_size;
};
void layout(uint32_t dimension, uint32_t pitch, uint32_t width, uint32_t height, uint32_t depth_or_array_size,
            bool tiled, uint32_t format, bool packed, bool has_base, uint32_t max_level, Layout& out);

int32_t tiled_2d(int32_t x, int32_t y, uint32_t pitch, uint32_t log2_bpb);
int32_t tiled_3d(int32_t x, int32_t y, int32_t z, uint32_t pitch, uint32_t height, uint32_t log2_bpb);
uint32_t upper_2d(uint32_t right, uint32_t bottom, uint32_t pitch, uint32_t log2_bpb);
uint32_t upper_3d(uint32_t right, uint32_t bottom, uint32_t back, uint32_t pitch, uint32_t height,
                  uint32_t log2_bpb);
bool packed_offset(uint32_t width, uint32_t height, uint32_t depth, uint32_t format, uint32_t mip, uint32_t& x,
                   uint32_t& y, uint32_t& z);

// One host level as NativeXRenderer's LoadFromMemory leaves it in the texture: the copy of its region out of
// the load scratch, tight rows, [slice][z][y][row].
struct LoadedLevel {
  uint32_t level, width_blocks, height_blocks, depth, slices, row_bytes;
  std::vector<uint8_t> data;
};
// A model of LoadFromMemory for the plain copy loads: the scratch pass (one thread's run of blocks read as
// aligned 32 bit words and swapped) and the copy pass, with the SDK's layout. False when it would not load.
bool load(const Key& key, const uint8_t* memory, uint64_t memory_size, bool load_base, bool load_mips,
          std::vector<LoadedLevel>& out);

}  // namespace ref
