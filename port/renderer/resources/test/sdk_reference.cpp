// The reference side of the differential test (task T-0042). Built only by run.py, against the SDK in local/.
// The load model follows NativeXRenderer's GuestTextures::LoadFromMemory step by step (read there, not copied):
// the scratch pass, then the copy of each host level's region.
#include "reference.h"

#include <algorithm>
#include <cstring>

#include <rex/graphics/pipeline/texture/info.h>
#include <rex/graphics/pipeline/texture/util.h>
#include <rex/graphics/xenos.h>

namespace rex {
// The SDK declares it in math.h and defines it in a file the test does not build.
uint8_t lzcnt(uint32_t v) { return v ? uint8_t(__builtin_clz(v)) : 32; }
}  // namespace rex

namespace ref {

namespace rg = rex::graphics;
namespace tu = rex::graphics::texture_util;
namespace xe = rex::graphics::xenos;

static xe::xe_gpu_texture_fetch_t fetch_of(const uint32_t d[6]) {
  xe::xe_gpu_texture_fetch_t f;
  std::memcpy(&f, d, sizeof(f));
  return f;
}

void format(uint32_t f, uint32_t& bw, uint32_t& bh, uint32_t& bits) {
  const rg::FormatInfo* fi = rg::FormatInfo::Get(f);
  bw = fi->block_width;
  bh = fi->block_height;
  bits = fi->bits_per_pixel;
}

void subresources(const uint32_t d[6], Subresources& o) {
  const auto f = fetch_of(d);
  tu::GetSubresourcesFromFetchConstant(f, &o.width_minus_1, &o.height_minus_1, &o.depth_or_array_size_minus_1,
                                       &o.base_page, &o.mip_page, &o.mip_min_level, &o.mip_max_level);
}

void key(const uint32_t d[6], Key& o) {
  o = Key{};
  const auto f = fetch_of(d);
  if (f.type != xe::FetchConstantType::kTexture) return;
  uint32_t w, h, z, base, mip, maxl;
  tu::GetSubresourcesFromFetchConstant(f, &w, &h, &z, &base, &mip, nullptr, &maxl);
  if (base == 0 && mip == 0) return;
  if (f.dimension == xe::DataDimension::k1D) {
    if (w >= xe::kTexture2DCubeMaxWidthHeight || f.tiled || f.packed_mips) return;
  }
  o.valid = true;
  o.base_page = base;
  o.mip_page = mip;
  o.dimension = uint32_t(f.dimension);
  o.width = w + 1;
  o.height = h + 1;
  o.depth_or_array_size = z + 1;
  o.pitch = f.pitch;
  o.mip_max_level = maxl;
  o.tiled = f.tiled;
  o.packed_mips = f.packed_mips;
  o.format = uint32_t(rg::GetBaseFormat(f.format));
  o.endian = uint32_t(f.endianness);
}

static void level_of(const tu::TextureGuestLayout::Level& l, Level& o) {
  o = {l.row_pitch_bytes,       l.z_slice_stride_block_rows,     l.array_slice_stride_bytes,
       l.x_extent_blocks,       l.y_extent_blocks,               l.z_extent,
       l.array_slice_data_extent_bytes, l.level_data_extent_bytes};
}

void layout(uint32_t dimension, uint32_t pitch, uint32_t width, uint32_t height, uint32_t depth, bool tiled,
            uint32_t format, bool packed, bool has_base, uint32_t max_level, Layout& o) {
  const tu::TextureGuestLayout l = tu::GetGuestTextureLayout(xe::DataDimension(dimension), pitch, width, height,
                                                             depth, tiled, xe::TextureFormat(format), packed,
                                                             has_base, max_level);
  level_of(l.base, o.base);
  for (int i = 0; i < 14; ++i) {
    level_of(l.mips[i], o.mips[i]);
    o.mip_offsets_bytes[i] = l.mip_offsets_bytes[i];
  }
  o.mips_total_extent_bytes = l.mips_total_extent_bytes;
  o.max_level = l.max_level;
  o.packed_level = l.packed_level;
  o.array_size = l.array_size;
}

int32_t tiled_2d(int32_t x, int32_t y, uint32_t p, uint32_t b) { return tu::GetTiledOffset2D(x, y, p, b); }
int32_t tiled_3d(int32_t x, int32_t y, int32_t z, uint32_t p, uint32_t h, uint32_t b) {
  return tu::GetTiledOffset3D(x, y, z, p, h, b);
}
uint32_t upper_2d(uint32_t r, uint32_t bo, uint32_t p, uint32_t b) {
  return tu::GetTiledAddressUpperBound2D(r, bo, p, b);
}
uint32_t upper_3d(uint32_t r, uint32_t bo, uint32_t ba, uint32_t p, uint32_t h, uint32_t b) {
  return tu::GetTiledAddressUpperBound3D(r, bo, ba, p, h, b);
}
bool packed_offset(uint32_t w, uint32_t h, uint32_t d, uint32_t f, uint32_t mip, uint32_t& x, uint32_t& y,
                   uint32_t& z) {
  return tu::GetPackedMipOffset(w, h, d, xe::TextureFormat(f), mip, x, y, z);
}

static uint32_t swap_word(uint32_t v, uint32_t endian) {
  switch (endian) {
    case 1:
      return ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
    case 2:
      return __builtin_bswap32(v);
    case 3:
      return (v >> 16) | (v << 16);
    default:
      return v;
  }
}

bool load(const Key& k, const uint8_t* mem, uint64_t mem_size, bool load_base, bool load_mips,
          std::vector<LoadedLevel>& out) {
  out.clear();
  if (!k.valid) return false;
  const xe::TextureFormat format = xe::TextureFormat(k.format);
  const rg::FormatInfo* fi = rg::FormatInfo::Get(k.format);
  const uint32_t bpb = fi->bytes_per_block();
  if (bpb != 1 && bpb != 2 && bpb != 4 && bpb != 8 && bpb != 16) return false;
  const tu::TextureGuestLayout gl =
      tu::GetGuestTextureLayout(xe::DataDimension(k.dimension), k.pitch, k.width, k.height, k.depth_or_array_size,
                                k.tiled, format, k.packed_mips, k.base_page != 0, k.mip_max_level);
  const bool is_3d = k.dimension == uint32_t(xe::DataDimension::k3D);
  const uint32_t depth = is_3d ? k.depth_or_array_size : 1;
  const uint32_t array_size = is_3d ? 1 : k.depth_or_array_size;
  const uint32_t bw = fi->block_width, bh = fi->block_height;
  const bool block_compressed = bw > 1 || bh > 1;  // the copy formats with blocks are kept as blocks on the host
  const uint32_t level_first = load_base ? 0 : 1;
  const uint32_t level_last = load_mips ? k.mip_max_level : 0;
  if (level_first > level_last) return true;
  const uint32_t packed = gl.packed_level;
  const uint32_t stored_first = std::min(level_first, packed), stored_last = std::min(level_last, packed);
  uint32_t loop_first, loop_last;
  if (packed == 0) {
    loop_first = uint32_t(level_first != 0);
    loop_last = uint32_t(level_last != 0);
  } else {
    loop_first = stored_first;
    loop_last = stored_last;
  }
  // A thread's run: 16 bytes of blocks, at least one block.
  const uint32_t per_thread = bpb >= 16 ? 1 : 16 / bpb;
  struct HostLayout {
    uint64_t offset, slice_size;
    uint32_t x_pitch, y_pitch;
  };
  HostLayout hl_base{}, hl_mips[14]{};
  uint64_t total = 0;
  for (uint32_t loop = loop_first; loop <= loop_last; ++loop) {
    const bool is_base = loop == 0;
    const uint32_t level = packed == 0 ? 0 : loop;
    HostLayout& h = is_base ? hl_base : hl_mips[level];
    h.offset = total;
    uint32_t xt, yt, zt;
    if (level == packed) {
      const auto& pl = is_base ? gl.base : gl.mips[level];
      xt = pl.x_extent_blocks * bw;
      yt = pl.y_extent_blocks * bh;
      zt = pl.z_extent;
    } else {
      xt = std::max(k.width >> level, 1u);
      yt = std::max(k.height >> level, 1u);
      zt = std::max(depth >> level, 1u);
    }
    const uint32_t hbw = block_compressed ? bw : 1, hbh = block_compressed ? bh : 1;
    h.x_pitch = (((xt + hbw - 1) / hbw) + per_thread - 1) / per_thread * per_thread;
    h.y_pitch = (yt + hbh - 1) / hbh;
    h.slice_size = uint64_t(bpb) * h.x_pitch * h.y_pitch * zt;
    total += h.slice_size * array_size;
  }
  if (!total) return true;
  std::vector<uint8_t> scratch(total, 0xCD);

  const uint32_t log2_bpb = rex::log2_floor(bpb);
  for (uint32_t loop = loop_first; loop <= loop_last; ++loop) {
    const bool is_base = loop == 0;
    const uint32_t level = packed == 0 ? 0 : loop;
    const uint64_t source = is_base ? uint64_t(k.base_page) << 12 : uint64_t(k.mip_page) << 12;
    uint64_t guest_offset = is_base ? 0 : gl.mip_offsets_bytes[level];
    const auto& lg = is_base ? gl.base : gl.mips[level];
    uint32_t guest_pitch = lg.row_pitch_bytes;
    if (k.tiled) guest_pitch /= bpb;
    uint32_t lw, lh, ld;
    if (level == packed) {
      lw = lg.x_extent_blocks * bw;
      lh = lg.y_extent_blocks * bh;
      ld = lg.z_extent;
    } else {
      lw = std::max(k.width >> level, 1u);
      lh = std::max(k.height >> level, 1u);
      ld = std::max(depth >> level, 1u);
    }
    const uint32_t sx = (lw + bw - 1) / bw, sy = (lh + bh - 1) / bh;
    const HostLayout& h = is_base ? hl_base : hl_mips[level];
    uint64_t host_offset = h.offset;
    const uint32_t host_pitch = bpb * h.x_pitch;
    const uint32_t word_blocks = bpb >= 4 ? 1 : 4 / bpb;
    for (uint32_t slice = 0; slice < array_size; ++slice) {
      for (uint32_t z = 0; z < ld; ++z) {
        for (uint32_t y = 0; y < sy; ++y) {
          for (uint32_t x = 0; x < sx; x += word_blocks) {
            int64_t a;
            if (k.tiled) {
              a = is_3d ? tu::GetTiledOffset3D(int32_t(x), int32_t(y), int32_t(z), guest_pitch,
                                               lg.z_slice_stride_block_rows, log2_bpb)
                        : tu::GetTiledOffset2D(int32_t(x), int32_t(y), guest_pitch, log2_bpb);
            } else {
              a = (int64_t(z) * lg.z_slice_stride_block_rows + y) * guest_pitch + int64_t(x) * bpb;
            }
            const uint64_t addr = source + guest_offset + uint64_t(a);
            const uint32_t bytes = bpb >= 4 ? bpb : 4;
            if (addr + bytes > mem_size) return false;
            const uint64_t dst = host_offset + (uint64_t(z) * h.y_pitch + y) * host_pitch + uint64_t(x) * bpb;
            for (uint32_t w = 0; w < bytes; w += 4) {
              uint32_t v;
              std::memcpy(&v, mem + addr + w, 4);
              // As the load shaders do: no swap for 8 bit blocks, only k8in16 for 16 bit blocks.
              v = swap_word(v, bpb == 1 ? 0 : bpb == 2 && k.endian != 1 ? 0 : k.endian);
              // A word can hold blocks past the row's end in the scratch pitch; the copy never reads them.
              if (dst + w + 4 <= scratch.size()) std::memcpy(&scratch[dst + w], &v, 4);
            }
          }
        }
      }
      guest_offset += lg.array_slice_stride_bytes;
      host_offset += h.slice_size;
    }
  }

  for (uint32_t level = level_first; level <= level_last; ++level) {
    const HostLayout& h = level != 0 ? hl_mips[std::min(level, packed)] : hl_base;
    uint64_t offset = h.offset;
    if (level >= packed) {
      uint32_t ox, oy, oz;
      tu::GetPackedMipOffset(k.width, k.height, depth, format, level, ox, oy, oz);
      offset += uint64_t(bpb) * (ox + uint64_t(h.x_pitch) * (oy + uint64_t(h.y_pitch) * oz));
    }
    const uint32_t row_pitch = bpb * h.x_pitch;
    const uint64_t depth_stride = uint64_t(row_pitch) * h.y_pitch;
    LoadedLevel o;
    o.level = level;
    o.width_blocks = (std::max(k.width >> level, 1u) + bw - 1) / bw;
    o.height_blocks = (std::max(k.height >> level, 1u) + bh - 1) / bh;
    o.depth = std::max(depth >> level, 1u);
    o.slices = array_size;
    o.row_bytes = o.width_blocks * bpb;
    for (uint32_t slice = 0; slice < array_size; ++slice) {
      for (uint32_t z = 0; z < o.depth; ++z) {
        for (uint32_t y = 0; y < o.height_blocks; ++y) {
          const uint64_t src = offset + h.slice_size * slice + depth_stride * z + uint64_t(row_pitch) * y;
          if (src + o.row_bytes > scratch.size()) return false;
          o.data.insert(o.data.end(), scratch.begin() + src, scratch.begin() + src + o.row_bytes);
        }
      }
    }
    out.push_back(std::move(o));
  }
  return true;
}

}  // namespace ref
