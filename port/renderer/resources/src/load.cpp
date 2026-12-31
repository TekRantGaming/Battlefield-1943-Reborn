// Loading a texture's texels on the CPU (task T-0042, point 1). See load.h.
#include "load.h"

#include <cstring>

namespace bf::resources {

namespace {

uint32_t max_u32(uint32_t a, uint32_t b) { return a > b ? a : b; }
uint32_t min_u32(uint32_t a, uint32_t b) { return a < b ? a : b; }

constexpr uint64_t kFnvBasis = 0xCBF29CE484222325ull;
constexpr uint64_t kFnvPrime = 0x100000001B3ull;

uint64_t fnv(uint64_t h, const void* data, size_t size) {
  const uint8_t* p = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < size; ++i) h = (h ^ p[i]) * kFnvPrime;
  return h;
}

// A load that converts each block, as the SDK's load shader of NativeXRenderer's host format does it
// (shaders/vulkan_spirv/texture_load_*_cs.h, read). `guest` holds the block after the endian swap.
struct Conversion {
  uint32_t host_bytes_per_block;
  void (*convert)(const uint8_t* guest, uint8_t* host);
};

// k_5_6_5 to RGBA8 (texture_load_r5g6b5_rgba8): each field widened by repeating its high bits, blue into alpha too.
void r5g6b5_to_rgba8(const uint8_t* guest, uint8_t* host) {
  const uint32_t v = uint32_t(guest[0]) | (uint32_t(guest[1]) << 8);
  const uint32_t r = v & 31, g = (v >> 5) & 63, b = v >> 11;
  host[0] = uint8_t((r << 3) | (r >> 2));
  host[1] = uint8_t((g << 2) | (g >> 4));
  host[2] = uint8_t((b << 3) | (b >> 2));
  host[3] = host[2];
}

const Conversion* conversion(Format format) {
  static const Conversion k565{4, r5g6b5_to_rgba8};
  switch (format) {
    case Format::k_5_6_5:
      return &k565;
    default:
      return nullptr;
  }
}

// No byte of the level's slice lies this far from its start or farther.
uint64_t reach(const BlockPlace& p, const PlannedLevel& level) {
  const uint32_t right = p.ox + level.width_blocks, bottom = p.oy + level.height_blocks, back = p.oz + level.depth;
  if (!p.tiled) return uint64_t(p.offset(level.width_blocks, level.height_blocks - 1, level.depth - 1));
  // A 3D address wraps past 28 bits: such a level is copied a block at a time.
  if (p.is_3d && uint64_t(p.pitch_blocks) * p.slice_rows * (back + 4) * p.bpb > 0x04000000) return ~uint64_t(0) >> 1;
  return p.is_3d ? tiled_upper_bound_3d(right, bottom, back, p.pitch_blocks, p.slice_rows, p.log2_bpb)
                 : tiled_upper_bound_2d(right, bottom, p.pitch_blocks, p.log2_bpb);
}

// Copies whole blocks with the endian swap. `Swap` is endian_xor's: 0, 1, 2 or 3; the source lies on a block.
template <uint32_t Swap>
inline void copy_swapped(uint8_t* to, const uint8_t* from, uint32_t bytes) {
  if (Swap == 0) {
    std::memcpy(to, from, bytes);
    return;
  }
  uint32_t i = 0;
  for (; i + 4 <= bytes; i += 4) {
    uint32_t v;
    std::memcpy(&v, from + i, 4);
    if (Swap == 1) v = ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
    if (Swap == 2) v = (v << 16) | (v >> 16);
    if (Swap == 3) v = (v << 24) | ((v & 0xFF00u) << 8) | ((v >> 8) & 0xFF00u) | (v >> 24);
    std::memcpy(to + i, &v, 4);
  }
  for (; i < bytes; ++i) to[i] = from[i ^ Swap];  // the last 16 bit block, whose swap is 1
}

void copy_swapped(uint32_t swap, uint8_t* to, const uint8_t* from, uint32_t bytes) {
  switch (swap) {
    case 0: copy_swapped<0>(to, from, bytes); break;
    case 1: copy_swapped<1>(to, from, bytes); break;
    case 2: copy_swapped<2>(to, from, bytes); break;
    default: copy_swapped<3>(to, from, bytes); break;
  }
}

// The tiled rows of a slice. Along X the tiled address repeats, plus a step, every `period` blocks: the parts of it
// that mix bits of X do so below 512 bytes of a tile's size, and 32 blocks are a tile (tiled_offset_2d and _3d). Inside,
// blocks lie together in runs of 8 blocks or 16 bytes, the smaller.
template <uint32_t Swap, uint32_t RunBytes>
void copy_tiled_row(const BlockPlace& p, uint32_t width, uint32_t y, uint32_t z, const uint8_t* from, uint8_t* to) {
  const uint32_t run = RunBytes / p.bpb;
  const uint32_t period = p.bpb == 1 ? 128 : p.bpb == 2 ? 64 : 32;
  int32_t inside[128];  // the offset of each run in a period
  const int64_t base = p.offset(0, y, z);
  const uint32_t runs = (width < period ? width : period) / run;
  for (uint32_t i = 0; i < runs; ++i) inside[i] = int32_t(p.offset(i * run, y, z) - base);
  uint32_t x = 0;
  for (; x + period <= width; x += period, to += period * p.bpb) {
    const uint8_t* const at = from + p.offset(x, y, z);
    for (uint32_t i = 0; i < period / run; ++i) copy_swapped<Swap>(to + i * RunBytes, at + inside[i], RunBytes);
  }
  if (x == width) return;
  const uint8_t* const at = from + p.offset(x, y, z);
  uint32_t i = 0;
  for (; x + run <= width; x += run, ++i, to += RunBytes) copy_swapped<Swap>(to, at + inside[i], RunBytes);
  for (; x < width; ++x, to += p.bpb) copy_swapped<Swap>(to, from + p.offset(x, y, z), p.bpb);
}

void tiled_row(const BlockPlace& p, uint32_t width, uint32_t y, uint32_t z, const uint8_t* from, uint8_t* to) {
  // A packed level may begin inside a run or a period.
  if (p.ox & 31) {
    for (uint32_t x = 0; x < width; ++x) copy_swapped(p.swap, to + x * p.bpb, from + p.offset(x, y, z), p.bpb);
    return;
  }
  if (p.bpb == 1) return copy_tiled_row<0, 8>(p, width, y, z, from, to);
  switch (p.swap) {
    case 0: return copy_tiled_row<0, 16>(p, width, y, z, from, to);
    case 1: return copy_tiled_row<1, 16>(p, width, y, z, from, to);
    case 2: return copy_tiled_row<2, 16>(p, width, y, z, from, to);
    default: return copy_tiled_row<3, 16>(p, width, y, z, from, to);
  }
}

// One array slice whose every block lies in guest memory.
void copy_slice(const BlockPlace& p, const PlannedLevel& level, const Conversion* convert, const uint8_t* from,
                uint8_t* to) {
  const uint32_t guest_row = level.width_blocks * p.bpb;
  std::vector<uint8_t> row(convert ? guest_row : 0);
  for (uint32_t z = 0; z < level.depth; ++z) {
    for (uint32_t y = 0; y < level.height_blocks; ++y, to += level.row_bytes) {
      uint8_t* const guest = convert ? row.data() : to;
      if (p.tiled) {
        tiled_row(p, level.width_blocks, y, z, from, guest);
      } else {
        copy_swapped(p.swap, guest, from + p.offset(0, y, z), guest_row);
      }
      if (!convert) continue;
      for (uint32_t x = 0; x < level.width_blocks; ++x) {
        convert->convert(guest + x * p.bpb, to + x * convert->host_bytes_per_block);
      }
    }
  }
}

// One array slice a block at a time. False at the first block that is not in guest memory.
bool copy_blocks(const BlockPlace& p, const PlannedLevel& level, const Conversion* convert, uint32_t host_bpb,
                 uint64_t slice_address, const PhysicalMemory& memory, uint8_t* to) {
  for (uint32_t z = 0; z < level.depth; ++z) {
    for (uint32_t y = 0; y < level.height_blocks; ++y) {
      for (uint32_t x = 0; x < level.width_blocks; ++x, to += host_bpb) {
        const int64_t address = int64_t(slice_address) + p.offset(x, y, z);
        if (address < 0 || uint64_t(address) + p.bpb + 3 > memory.size) return false;
        uint8_t guest[16];
        for (uint32_t i = 0; i < p.bpb; ++i) guest[i] = memory.data[(uint64_t(address) + i) ^ p.swap];
        if (convert) {
          convert->convert(guest, to);
        } else {
          std::memcpy(to, guest, p.bpb);
        }
      }
    }
  }
  return true;
}

}  // namespace

GuestRanges guest_ranges(const TextureKey& key, const GuestLayout& layout) {
  GuestRanges r{};
  if (key.base_page) {
    r.base_address = key.base_page << 12;
    r.base_size = layout.base.level_data_extent_bytes;
  }
  if (key.mip_page) {
    r.mip_address = key.mip_page << 12;
    r.mip_size = layout.mips_total_extent_bytes;
  }
  return r;
}

int64_t BlockPlace::offset(uint32_t x, uint32_t y, uint32_t z) const {
  const uint32_t sx = ox + x, sy = oy + y, sz = oz + z;
  if (!tiled) return (int64_t(sz) * slice_rows + sy) * row_pitch_bytes + int64_t(sx) * bpb;
  return is_3d ? tiled_offset_3d(int32_t(sx), int32_t(sy), int32_t(sz), pitch_blocks, slice_rows, log2_bpb)
               : tiled_offset_2d(int32_t(sx), int32_t(sy), pitch_blocks, log2_bpb);
}

LoadPlan plan_load(const TextureKey& key, const PhysicalMemory& memory, bool load_base, bool load_mips) {
  LoadPlan plan;
  plan.format = key.format;
  if (!key.valid) {
    plan.reason = "no texture";
    return plan;
  }
  const FormatInfo& info = format_info(key.format);
  const Conversion* convert = info.load == LoadKind::kConvert ? conversion(key.format) : nullptr;
  if (info.load == LoadKind::kNone || (info.load == LoadKind::kConvert && !convert)) {
    plan.reason = info.load == LoadKind::kNone ? "format has no host format" : "format needs a conversion";
    return plan;
  }
  const GuestLayout layout = guest_layout(key);
  const uint32_t bpb = info.bytes_per_block();
  const uint32_t log2_bpb = log2_floor(bpb);
  const bool is_3d = key.dimension == Dimension::k3D;
  const uint32_t depth = is_3d ? key.depth_or_array_size : 1;
  const uint32_t swap = endian_xor(key.endian, bpb);
  const uint32_t host_bpb = convert ? convert->host_bytes_per_block : bpb;

  const uint32_t first = load_base && key.base_page ? 0 : 1;
  const uint32_t last = load_mips && key.mip_page ? key.mip_max_level : 0;
  if (last >= first) plan.levels.reserve(last - first + 1);
  for (uint32_t level = first; level <= last; ++level) {
    // Where the stored level (the base, or a mip, or a packed tail) starts.
    const uint32_t stored = min_u32(level, layout.packed_level);
    const LevelLayout& l = level ? layout.mips[stored] : layout.base;
    PlannedLevel out;
    out.level = level;
    out.address = level ? (key.mip_page << 12) + layout.mip_offsets_bytes[stored] : key.base_page << 12;
    out.slice_stride = l.array_slice_stride_bytes;
    out.width_blocks = (max_u32(key.width >> level, 1) + info.block_width - 1) / info.block_width;
    out.height_blocks = (max_u32(key.height >> level, 1) + info.block_height - 1) / info.block_height;
    out.depth = max_u32(depth >> level, 1);
    out.slices = layout.array_size;
    out.row_bytes = out.width_blocks * host_bpb;
    out.offset = plan.bytes;
    out.size = uint64_t(out.row_bytes) * out.height_blocks * out.depth * out.slices;
    plan.bytes = (out.offset + out.size + 15) & ~uint64_t(15);
    uint32_t ox = 0, oy = 0, oz = 0;
    if (level >= layout.packed_level) packed_mip_offset(key.width, key.height, depth, key.format, level, ox, oy, oz);
    out.place = {key.tiled, is_3d, bpb ? l.row_pitch_bytes / bpb : 0, l.z_slice_stride_block_rows, l.row_pitch_bytes,
                 bpb,       log2_bpb, swap, ox, oy, oz};
    if (out.slices) {
      const uint64_t farthest = uint64_t(out.address) + uint64_t(out.slices - 1) * out.slice_stride;
      if (farthest + reach(out.place, out) + 16 > memory.size) plan.inside = false;
    }
    plan.levels.push_back(out);
  }
  plan.ok = true;
  return plan;
}

bool load_level(const LoadPlan& plan, const PlannedLevel& level, const PhysicalMemory& memory, uint8_t* to) {
  const FormatInfo& info = format_info(plan.format);
  const Conversion* convert = info.load == LoadKind::kConvert ? conversion(plan.format) : nullptr;
  const uint32_t host_bpb = convert ? convert->host_bytes_per_block : level.place.bpb;
  const size_t slice_bytes = size_t(level.row_bytes) * level.height_blocks * level.depth;
  const uint64_t far = reach(level.place, level);
  for (uint32_t slice = 0; slice < level.slices; ++slice, to += slice_bytes) {
    const uint64_t slice_address = uint64_t(level.address) + uint64_t(slice) * level.slice_stride;
    // The whole slice lies in guest memory: rows at a time. Else a block at a time, to the first one outside.
    if (slice_address + far + 16 <= memory.size) {
      copy_slice(level.place, level, convert, memory.data + slice_address, to);
    } else if (!copy_blocks(level.place, level, convert, host_bpb, slice_address, memory, to)) {
      return false;
    }
  }
  return true;
}

LoadResult load_texture(const TextureKey& key, const PhysicalMemory& memory, bool load_base, bool load_mips) {
  return load_levels(plan_load(key, memory, load_base, load_mips), memory);
}

LoadResult load_levels(const LoadPlan& plan, const PhysicalMemory& memory) {
  LoadResult result;
  if (!plan.ok) {
    result.reason = plan.reason;
    return result;
  }
  for (const PlannedLevel& level : plan.levels) {
    LoadedLevel out{level.level, level.width_blocks, level.height_blocks, level.depth, level.slices, level.row_bytes, {}};
    out.data.resize(size_t(level.size));
    if (!load_level(plan, level, memory, out.data.data())) {
      result.reason = "texel outside guest memory";
      result.levels.clear();
      return result;
    }
    result.levels.push_back(std::move(out));
  }
  result.ok = true;
  return result;
}

uint64_t hash_level(const LoadedLevel& level) {
  uint64_t h = kFnvBasis;
  const uint32_t head[6] = {level.level, level.width_blocks, level.height_blocks, level.depth, level.slices,
                            level.row_bytes};
  h = fnv(h, head, sizeof(head));
  return fnv(h, level.data.data(), level.data.size());
}

uint64_t hash_levels(const std::vector<LoadedLevel>& levels) {
  uint64_t h = kFnvBasis;
  for (const LoadedLevel& level : levels) {
    const uint64_t one = hash_level(level);
    h = fnv(h, &one, sizeof(one));
  }
  return h;
}

}  // namespace bf::resources
