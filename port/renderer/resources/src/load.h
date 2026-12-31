// Loading a texture's texels from guest memory into host order on the CPU (task T-0042, point 1). Nothing from
// the game is in this file. It replaces the SDK's TextureCache and its load shaders: the untiling, the endian
// swap and the copy of each level are done here, from the fetch constant alone.
//
// What comes out is each host level as tight rows of blocks: for every array slice, every depth slice, every row.
// A level inside the packed level is cut out of it at its packed offset. That is exactly the region of each level
// that NativeXRenderer copies from its load scratch into the host texture, so the two can be compared by hash.
#pragma once
#include <cstdint>
#include <vector>

#include "fetch.h"
#include "layout.h"

namespace bf::resources {

// Guest physical memory, as the fetch constant's pages address it (page << 12).
struct PhysicalMemory {
  const uint8_t* data;
  uint64_t size;
};

struct LoadedLevel {
  uint32_t level;
  uint32_t width_blocks, height_blocks, depth;
  uint32_t slices;     // array slices (6 for a cube)
  uint32_t row_bytes;  // width_blocks * bytes per block
  std::vector<uint8_t> data;  // [slice][z][y][row_bytes]
};

struct LoadResult {
  bool ok = false;
  const char* reason = "";  // when not ok
  std::vector<LoadedLevel> levels;
};

// The guest bytes a texture's load reads: the base level from the base page, the mips from the mip page. A size
// of 0 when that part is not used.
struct GuestRanges {
  uint32_t base_address, base_size;
  uint32_t mip_address, mip_size;
};
GuestRanges guest_ranges(const TextureKey& key, const GuestLayout& layout);

// Loads levels 0 (when `load_base` and the key has a base) and 1 to mip_max_level (when `load_mips`).
// Only formats with LoadKind::kCopy are loaded; the others fail with a reason.
LoadResult load_texture(const TextureKey& key, const PhysicalMemory& memory, bool load_base, bool load_mips);

// The same load in two steps, for whoever has memory of its own for the texels: what will be read, and then the
// reading, a level at a time and on any thread.

// How the blocks of one stored level lie in guest memory, and where the level begins in it (a packed one).
struct BlockPlace {
  bool tiled, is_3d;
  uint32_t pitch_blocks, slice_rows, row_pitch_bytes;
  uint32_t bpb, log2_bpb, swap;  // the bytes of a block, and endian_xor
  uint32_t ox, oy, oz;
  int64_t offset(uint32_t x, uint32_t y, uint32_t z) const;
};
struct PlannedLevel {
  uint32_t level;
  uint32_t width_blocks, height_blocks, depth, slices, row_bytes;  // as LoadedLevel's
  uint64_t offset, size;  // the place of its texels in one piece of memory for all levels, at a multiple of 16
  uint32_t address, slice_stride;  // of the array slices in guest memory
  BlockPlace place;
};
struct LoadPlan {
  bool ok = false;
  const char* reason = "";  // when not ok
  bool inside = true;  // every level lies in guest memory, so its load cannot fail
  Format format{};
  std::vector<PlannedLevel> levels;
  uint64_t bytes = 0;  // of the piece of memory
};
LoadPlan plan_load(const TextureKey& key, const PhysicalMemory& memory, bool load_base, bool load_mips);
// The level's `size` bytes into `to`, written once each from front to back and never read (`to` may be memory of the
// graphics card's). False when a texel lies outside guest memory.
bool load_level(const LoadPlan& plan, const PlannedLevel& level, const PhysicalMemory& memory, uint8_t* to);
// Every level of the plan into memory of its own: load_texture's second half.
LoadResult load_levels(const LoadPlan& plan, const PhysicalMemory& memory);

// The hash both sides of a comparison use: FNV-1a 64 over the level, its size first.
uint64_t hash_level(const LoadedLevel& level);
// The levels' hashes in order of level, folded.
uint64_t hash_levels(const std::vector<LoadedLevel>& levels);

// The XOR on a guest byte address that the load shaders' endian swap amounts to, for blocks of `bytes_per_block`.
// Read in the SDK's load shaders (shaders/vulkan_spirv/texture_load_*_cs.h): the 8 bit loads never swap, the 16 bit
// loads swap only for k8in16, and the 32, 64 and 128 bit loads swap each aligned 32 bit word for every mode.
inline uint32_t endian_xor(Endian endian, uint32_t bytes_per_block) {
  if (bytes_per_block == 1) return 0;
  if (bytes_per_block == 2) return endian == Endian::k8in16 ? 1 : 0;
  switch (endian) {
    case Endian::k8in16:
      return 1;
    case Endian::k8in32:
      return 3;
    case Endian::k16in32:
      return 2;
    default:
      return 0;
  }
}

}  // namespace bf::resources
