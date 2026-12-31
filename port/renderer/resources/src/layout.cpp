// Where a texture's texels lie in guest memory (task T-0042). See layout.h.
#include "layout.h"

namespace bf::resources {

namespace {

uint32_t max_u32(uint32_t a, uint32_t b) { return a > b ? a : b; }
uint32_t min_u32(uint32_t a, uint32_t b) { return a < b ? a : b; }

// Texels to blocks, rounded up.
uint32_t blocks(uint32_t texels, uint32_t block) { return (texels + block - 1) / block; }

}  // namespace

int32_t tiled_offset_2d(int32_t x, int32_t y, uint32_t pitch, uint32_t log2_bpb) {
  pitch = align_up(pitch, kTileSize);
  // The 32x32 tile, in tile row major order: each tile is 128 << log2_bpb bytes before the bank swizzle below.
  const int32_t macro = ((x >> 5) + (y >> 5) * int32_t(pitch >> 5)) << (log2_bpb + 7);
  // Inside the tile: 8 blocks along X by rows in pairs.
  const int32_t micro = ((x & 7) + ((y & 0xE) << 2)) << log2_bpb;
  const int32_t offset = macro + ((micro & ~0xF) << 1) + (micro & 0xF) + ((y & 1) << 4);
  // The bank and pipe bits: Y bit 4 and a mix of Y bit 3 with X bits 3 and 4 go between the low and high bits.
  const int32_t bank_pipe = ((((y & 8) >> 2) + (x >> 3)) & 3) << 6;
  return ((offset & ~0x1FF) << 3) + ((y & 16) << 7) + ((offset & 0x1C0) << 2) + bank_pipe + (offset & 0x3F);
}

int32_t tiled_offset_3d(int32_t x, int32_t y, int32_t z, uint32_t pitch, uint32_t height, uint32_t log2_bpb) {
  pitch = align_up(pitch, kTileSize);
  height = align_up(height, kTileSize);
  const int32_t macro_outer = ((y >> 4) + (z >> 2) * int32_t(height >> 4)) * int32_t(pitch >> 5);
  const int32_t macro = ((((x >> 5) + macro_outer) << (log2_bpb + 6)) & 0xFFFFFFF) << 1;
  const int32_t micro = (((x & 7) + ((y & 6) << 2)) << (log2_bpb + 6)) >> 6;
  const int32_t outer = ((y >> 3) + (z >> 2)) & 1;
  const int32_t bank_pipe = outer + ((((x >> 3) + (outer << 1)) & 3) << 1);
  const int32_t inner = ((macro + (micro & ~15)) << 1) + (micro & 15) + ((z & 3) << (log2_bpb + 6)) + ((y & 1) << 4);
  int32_t address = (bank_pipe & 1) << 3;
  address += (inner >> 6) & 7;
  address <<= 3;
  address += bank_pipe & ~1;
  address <<= 2;
  address += inner & ~511;
  address <<= 3;
  address += inner & 63;
  return address;
}

uint32_t tiled_upper_bound_2d(uint32_t right, uint32_t bottom, uint32_t pitch, uint32_t log2_bpb) {
  if (!right || !bottom) return 0;
  // The last tile's origin, plus how far the addresses inside one tile reach.
  uint32_t bound = uint32_t(tiled_offset_2d(int32_t((right - 1) & ~(kTileSize - 1)),
                                            int32_t((bottom - 1) & ~(kTileSize - 1)), pitch, log2_bpb));
  if (log2_bpb == 0) {
    bound += 0xA00;
  } else if (log2_bpb == 1) {
    bound += 0xC00;
  } else {
    bound += 0x400u << log2_bpb;
  }
  return bound;
}

uint32_t tiled_upper_bound_3d(uint32_t right, uint32_t bottom, uint32_t back, uint32_t pitch, uint32_t height,
                              uint32_t log2_bpb) {
  if (!right || !bottom || !back) return 0;
  uint32_t bound = uint32_t(tiled_offset_3d(int32_t((right - 1) & ~(kTileSize - 1)),
                                            int32_t((bottom - 1) & ~(kTileSize - 1)),
                                            int32_t((back - 1) & ~(kTileDepth - 1)), pitch, height, log2_bpb));
  const uint32_t pitch_aligned = align_up(pitch, kTileSize);
  if (log2_bpb == 0) {
    bound += ((pitch_aligned >> 6) << 12) + 0xC00 + ((pitch_aligned & 32) << 5);
  } else {
    bound += ((pitch_aligned << 6) + 0x800) << log2_bpb;
  }
  return bound;
}

uint32_t packed_mip_level(uint32_t width, uint32_t height) {
  const uint32_t log2_size = log2_ceil(min_u32(width, height));
  return log2_size > 4 ? log2_size - 4 : 0;
}

bool packed_mip_offset(uint32_t width, uint32_t height, uint32_t depth, Format format, uint32_t mip,
                       uint32_t& x_blocks, uint32_t& y_blocks, uint32_t& z_blocks) {
  const uint32_t log2_width = log2_ceil(width);
  const uint32_t log2_height = log2_ceil(height);
  const uint32_t log2_size = min_u32(log2_width, log2_height);
  if (log2_size > 4 + mip) {
    x_blocks = y_blocks = z_blocks = 0;
    return false;
  }
  const uint32_t packed_base = log2_size > 4 ? log2_size - 4 : 0;
  const uint32_t packed = mip - packed_base;
  const bool wide = log2_width > log2_height;
  if (packed < 3) {
    // The first three packed levels sit at 16, 8 and 4 texels along the short axis.
    x_blocks = wide ? 0 : 16u >> packed;
    y_blocks = wide ? 16u >> packed : 0;
    z_blocks = 0;
  } else {
    // The smaller ones go along the long axis, halving each level.
    const uint32_t offset = (1u << ((wide ? log2_width : log2_height) - packed_base)) >> (packed - 2);
    x_blocks = wide ? offset : 0;
    y_blocks = wide ? 0 : offset;
    if (offset < 4) {
      // Too small to place along X or Y: the level moves along Z.
      const uint32_t log2_depth = log2_ceil(depth);
      z_blocks = log2_depth > 1 + packed ? (log2_depth - packed) * 4 : 4;
    } else {
      z_blocks = 0;
    }
  }
  const FormatInfo& info = format_info(format);
  x_blocks /= info.block_width;
  y_blocks /= info.block_height;
  return true;
}

GuestLayout guest_layout(Dimension dimension, uint32_t base_pitch_div_32, uint32_t width, uint32_t height,
                         uint32_t depth_or_array_size, bool tiled, Format format, bool packed_mips, bool has_base,
                         uint32_t max_level) {
  GuestLayout layout{};
  if (dimension == Dimension::k1D) height = 1;
  const uint32_t depth = dimension == Dimension::k3D ? depth_or_array_size : 1;
  layout.array_size = dimension == Dimension::k2DOrStacked ? depth_or_array_size
                      : dimension == Dimension::kCube      ? 6
                                                           : 1;
  if (!width || !height || !depth || !layout.array_size) return GuestLayout{};

  max_level = min_u32(max_level, log2_floor(max_u32(max_u32(width, height), depth)));
  layout.max_level = max_level;
  layout.packed_level = packed_mips ? packed_mip_level(width, height) : 0xFFFFFFFFu;
  const uint32_t max_stored_level = min_u32(max_level, layout.packed_level);

  const FormatInfo& info = format_info(format);
  const uint32_t bpb = info.bytes_per_block();

  // With packed level 0 there are at most two stored levels: the base tail and the mips' tail.
  const uint32_t loop_last = layout.packed_level == 0 ? uint32_t(max_level != 0) : max_stored_level;
  uint32_t mip_offset = 0;
  for (uint32_t loop = has_base ? 0 : 1; loop <= loop_last; ++loop) {
    const bool is_base = loop == 0;
    const uint32_t level = layout.packed_level == 0 ? 0 : loop;
    LevelLayout& out = is_base ? layout.base : layout.mips[level];

    uint32_t pitch_texels, slice_rows_texels;
    if (is_base) {
      pitch_texels = base_pitch_div_32 << 5;
      slice_rows_texels = height;
    } else {
      pitch_texels = max_u32(next_pow2(width) >> level, 1);
      slice_rows_texels = max_u32(next_pow2(height) >> level, 1);
    }
    const uint32_t pitch_blocks = align_up(blocks(pitch_texels, info.block_width), kTileSize);
    out.row_pitch_bytes = pitch_blocks * bpb;
    if (!tiled && !is_base) out.row_pitch_bytes = align_up(out.row_pitch_bytes, kLinearRowAlign);
    out.z_slice_stride_block_rows =
        dimension != Dimension::k1D ? align_up(blocks(slice_rows_texels, info.block_height), kTileSize) : 1;
    out.array_slice_stride_bytes = out.row_pitch_bytes * out.z_slice_stride_block_rows;
    const uint32_t z_stride_bytes = out.array_slice_stride_bytes;
    if (dimension == Dimension::k3D) out.array_slice_stride_bytes *= align_up(depth_or_array_size, kTileDepth);
    out.array_slice_stride_bytes = align_up(out.array_slice_stride_bytes, kSubresourceAlign);

    if (level == layout.packed_level) {
      // The extent covers every level stored in the packed one: only the base for the base's tail.
      out.x_extent_blocks = out.y_extent_blocks = out.z_extent = 0;
      const uint32_t last = is_base ? 0 : max_level;
      for (uint32_t sub = layout.packed_level; sub <= last; ++sub) {
        uint32_t ox, oy, oz;
        packed_mip_offset(width, height, depth, format, sub, ox, oy, oz);
        out.x_extent_blocks = max_u32(out.x_extent_blocks, ox + blocks(max_u32(width >> sub, 1), info.block_width));
        out.y_extent_blocks =
            max_u32(out.y_extent_blocks, oy + blocks(max_u32(height >> sub, 1), info.block_height));
        out.z_extent = max_u32(out.z_extent, oz + max_u32(depth >> sub, 1));
      }
    } else {
      out.x_extent_blocks = blocks(max_u32(width >> level, 1), info.block_width);
      out.y_extent_blocks = blocks(max_u32(height >> level, 1), info.block_height);
      out.z_extent = max_u32(depth >> level, 1);
    }

    if (tiled) {
      const uint32_t log2_bpb = log2_floor(bpb);
      out.array_slice_data_extent_bytes =
          dimension == Dimension::k3D
              ? tiled_upper_bound_3d(out.x_extent_blocks, out.y_extent_blocks, out.z_extent, pitch_blocks,
                                     out.y_extent_blocks, log2_bpb)
              : tiled_upper_bound_2d(out.x_extent_blocks, out.y_extent_blocks, pitch_blocks, log2_bpb);
    } else {
      out.array_slice_data_extent_bytes = z_stride_bytes * (out.z_extent - 1) +
                                          out.row_pitch_bytes * (out.y_extent_blocks - 1) +
                                          bpb * out.x_extent_blocks;
    }
    out.level_data_extent_bytes =
        out.array_slice_stride_bytes * (layout.array_size - 1) + out.array_slice_data_extent_bytes;

    if (!is_base) {
      layout.mip_offsets_bytes[level] = mip_offset;
      layout.mips_total_extent_bytes =
          max_u32(layout.mips_total_extent_bytes, mip_offset + out.level_data_extent_bytes);
      mip_offset += out.array_slice_stride_bytes * layout.array_size;
    }
  }
  return layout;
}

}  // namespace bf::resources
