// The differential and model tests of the native resources (task T-0042). run.py builds and runs it.
//
// - formats, fetch constants, tiled addresses, packed mips and the guest layout against the SDK's texture_util;
// - the CPU texture load against a model of NativeXRenderer's load (its scratch pass and its copy), level by level,
//   byte by byte and by hash;
// - the dirty ranges, the uploads by range and the debug mode against a model that keeps a number per byte.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "../src/fetch.h"
#include "../src/formats.h"
#include "../src/layout.h"
#include "../src/load.h"
#include "../src/ranges.h"
#include "reference.h"

using namespace bf::resources;

namespace {

struct Rng {
  uint64_t s;
  uint64_t next() {
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  uint32_t below(uint32_t n) { return n ? uint32_t(next() % n) : 0; }
  bool coin() { return next() & 1; }
};

uint64_t g_compared = 0;
uint64_t g_failed = 0;
const char* g_test = "";

bool check(bool ok, const char* what, uint64_t case_number) {
  ++g_compared;
  if (!ok) {
    ++g_failed;
    if (g_failed <= 20) std::printf("FAIL %s: %s (case %llu)\n", g_test, what, (unsigned long long)case_number);
  }
  return ok;
}

bool same_level(const LevelLayout& a, const ref::Level& b) {
  return a.row_pitch_bytes == b.row_pitch_bytes && a.z_slice_stride_block_rows == b.z_slice_stride_block_rows &&
         a.array_slice_stride_bytes == b.array_slice_stride_bytes && a.x_extent_blocks == b.x_extent_blocks &&
         a.y_extent_blocks == b.y_extent_blocks && a.z_extent == b.z_extent &&
         a.array_slice_data_extent_bytes == b.array_slice_data_extent_bytes &&
         a.level_data_extent_bytes == b.level_data_extent_bytes;
}

void test_formats() {
  g_test = "formats";
  for (uint32_t f = 0; f < 64; ++f) {
    uint32_t bw, bh, bits;
    ref::format(f, bw, bh, bits);
    const FormatInfo& ours = format_info(Format(f));
    check(ours.block_width == bw && ours.block_height == bh && ours.bits_per_texel == bits, "block size", f);
  }
}

void test_fetch(Rng& rng, uint32_t rounds) {
  g_test = "fetch";
  for (uint32_t i = 0; i < rounds; ++i) {
    FetchWords w;
    for (uint32_t& d : w.dword) d = uint32_t(rng.next());
    if (rng.below(4) != 0) w.dword[0] = (w.dword[0] & ~3u) | 2;          // mostly textures
    if (rng.coin()) w.dword[1] = (w.dword[1] & 0xFFF) | (rng.below(4) << 12);  // small or no base pages
    if (rng.coin()) w.dword[5] = (w.dword[5] & 0xFFF) | (rng.below(4) << 12);  // small or no mip pages
    ref::Subresources rs;
    ref::subresources(w.dword, rs);
    const Subresources s = subresources(read_fetch(w));
    check(s.width_minus_1 == rs.width_minus_1 && s.height_minus_1 == rs.height_minus_1 &&
              s.depth_or_array_size_minus_1 == rs.depth_or_array_size_minus_1 && s.base_page == rs.base_page &&
              s.mip_page == rs.mip_page && s.mip_min_level == rs.mip_min_level && s.mip_max_level == rs.mip_max_level,
          "subresources", i);
    ref::Key rk;
    ref::key(w.dword, rk);
    const TextureKey k = texture_key(w, false);
    bool same = k.valid == rk.valid;
    if (same && k.valid) {
      same = k.base_page == rk.base_page && k.mip_page == rk.mip_page && uint32_t(k.dimension) == rk.dimension &&
             k.width == rk.width && k.height == rk.height && k.depth_or_array_size == rk.depth_or_array_size &&
             k.pitch_div_32 == rk.pitch && k.mip_max_level == rk.mip_max_level && k.tiled == rk.tiled &&
             k.packed_mips == rk.packed_mips && uint32_t(k.format) == rk.format && uint32_t(k.endian) == rk.endian;
    }
    check(same, "key", i);
  }
}

void test_tiling(Rng& rng, uint32_t rounds) {
  g_test = "tiling";
  for (uint32_t i = 0; i < rounds; ++i) {
    const int32_t x = int32_t(rng.below(4200)) - 100, y = int32_t(rng.below(4200)) - 100;
    const int32_t z = int32_t(rng.below(80)) - 8;
    const uint32_t pitch = rng.below(8193), height = rng.below(2049), log2 = rng.below(5);
    check(tiled_offset_2d(x, y, pitch, log2) == ref::tiled_2d(x, y, pitch, log2), "tiled 2d", i);
    check(tiled_offset_3d(x, y, z, pitch, height, log2) == ref::tiled_3d(x, y, z, pitch, height, log2), "tiled 3d", i);
    const uint32_t r = rng.below(4097), b = rng.below(4097), back = rng.below(65);
    check(tiled_upper_bound_2d(r, b, pitch, log2) == ref::upper_2d(r, b, pitch, log2), "upper 2d", i);
    check(tiled_upper_bound_3d(r, b, back, pitch, height, log2) == ref::upper_3d(r, b, back, pitch, height, log2),
          "upper 3d", i);
    const uint32_t w = 1 + rng.below(8192), h = 1 + rng.below(8192), d = 1 + rng.below(1024);
    const uint32_t f = rng.below(64), mip = rng.below(14);
    uint32_t ox, oy, oz, rx, ry, rz;
    const bool a = packed_mip_offset(w, h, d, Format(f), mip, ox, oy, oz);
    const bool c = ref::packed_offset(w, h, d, f, mip, rx, ry, rz);
    check(a == c && ox == rx && oy == ry && oz == rz, "packed offset", i);
  }
}

// A random texture of a size that ends up in the SDK's limits for its dimension.
struct Shape {
  Dimension dimension;
  uint32_t width, height, depth;
};
Shape random_shape(Rng& rng, uint32_t max_side) {
  Shape s;
  s.dimension = Dimension(rng.below(4));
  auto side = [&](uint32_t m) { return rng.coin() ? 1u << rng.below(log2_floor(m) + 1) : 1 + rng.below(m); };
  switch (s.dimension) {
    case Dimension::k1D:
      s.width = side(max_side * 4);
      s.height = 1;
      s.depth = 1;
      break;
    case Dimension::k2DOrStacked:
      s.width = side(max_side);
      s.height = side(max_side);
      s.depth = rng.coin() ? 1 : 1 + rng.below(6);
      break;
    case Dimension::k3D:
      s.width = side(max_side / 4);
      s.height = side(max_side / 4);
      s.depth = 1 + rng.below(16);
      break;
    case Dimension::kCube:
      s.width = s.height = side(max_side / 2);
      s.depth = 6;
      break;
  }
  return s;
}

void test_layout(Rng& rng, uint32_t rounds) {
  g_test = "layout";
  for (uint32_t i = 0; i < rounds; ++i) {
    const Shape s = random_shape(rng, 2048);
    const bool tiled = s.dimension != Dimension::k1D && rng.coin();
    const bool packed = s.dimension != Dimension::k1D && rng.coin();
    const bool has_base = rng.below(4) != 0;
    const uint32_t format = rng.below(64);
    const FormatInfo& fi = format_info(Format(format));
    if (fi.bytes_per_block() == 0) continue;  // k_1 formats: the SDK takes log2 of 0
    const uint32_t pitch = (align_up(s.width, 32) >> 5) + (rng.coin() ? 0 : rng.below(3));
    const uint32_t longest = s.width > s.height ? s.width : s.height;
    const uint32_t full = log2_floor(s.dimension == Dimension::k3D && s.depth > longest ? s.depth : longest);
    const uint32_t max_level = rng.below(full + 1);
    const GuestLayout ours = guest_layout(s.dimension, pitch, s.width, s.height, s.depth, tiled, Format(format),
                                          packed, has_base, max_level);
    ref::Layout r;
    ref::layout(uint32_t(s.dimension), pitch, s.width, s.height, s.depth, tiled, format, packed, has_base, max_level,
                r);
    bool same = ours.max_level == r.max_level && ours.packed_level == r.packed_level &&
                ours.array_size == r.array_size && ours.mips_total_extent_bytes == r.mips_total_extent_bytes;
    if (has_base) same = same && same_level(ours.base, r.base);
    // Only the levels the SDK fills: mips[0] is left as it was when the packed level is 0 and there are no mips.
    const uint32_t stored_last = ours.packed_level == 0 ? 0 : (ours.max_level < ours.packed_level ? ours.max_level
                                                                                                 : ours.packed_level);
    const bool any_mips = ours.packed_level == 0 ? ours.max_level != 0 : true;
    for (uint32_t level = ours.packed_level == 0 ? 0 : 1; any_mips && level <= stored_last; ++level) {
      same = same && same_level(ours.mips[level], r.mips[level]) &&
             ours.mip_offsets_bytes[level] == r.mip_offsets_bytes[level];
    }
    check(same, "layout", i);
  }
}

std::vector<Format> copy_formats() {
  std::vector<Format> out;
  for (uint32_t f = 0; f < 64; ++f) {
    if (format_info(Format(f)).load == LoadKind::kCopy && base_format(Format(f)) == Format(f)) out.push_back(Format(f));
  }
  return out;
}

void test_load(Rng& rng, uint32_t rounds) {
  g_test = "load";
  const uint64_t memory_size = 48ull << 20;
  std::vector<uint8_t> memory(memory_size);
  for (size_t i = 0; i < memory.size(); i += 8) {
    const uint64_t v = rng.next();
    std::memcpy(&memory[i], &v, 8);
  }
  const PhysicalMemory physical{memory.data(), memory.size()};
  const std::vector<Format> formats = copy_formats();
  uint64_t loaded = 0, skipped = 0;
  for (uint32_t i = 0; i < rounds; ++i) {
    const Shape s = random_shape(rng, 512);
    const Format format = formats[rng.below(uint32_t(formats.size()))];
    const bool tiled = s.dimension != Dimension::k1D && rng.coin();
    const bool packed = s.dimension != Dimension::k1D && rng.coin();
    FetchWords w{};
    const uint32_t pitch = (align_up(s.width, 32) >> 5) + (rng.coin() ? 0 : rng.below(2));
    w.dword[0] = 2u | (pitch << 22) | (uint32_t(tiled) << 31);
    const uint32_t base_page = rng.below(8) == 0 ? 0 : 1 + rng.below(4096);
    const uint32_t mip_page = rng.coin() ? 0 : 1 + rng.below(8192);
    const bool stacked = s.dimension == Dimension::k2DOrStacked && s.depth > 1;
    w.dword[1] = uint32_t(format) | (rng.below(4) << 6) | (uint32_t(stacked) << 10) | (base_page << 12);
    switch (s.dimension) {
      case Dimension::k1D:
        w.dword[2] = s.width - 1;
        break;
      case Dimension::k2DOrStacked:
      case Dimension::kCube:
        w.dword[2] = (s.width - 1) | ((s.height - 1) << 13) | ((s.depth - 1) << 26);
        break;
      case Dimension::k3D:
        w.dword[2] = (s.width - 1) | ((s.height - 1) << 11) | ((s.depth - 1) << 22);
        break;
    }
    w.dword[4] = (rng.below(3) << 2) | (rng.below(16) << 6);
    w.dword[5] = (uint32_t(s.dimension) << 9) | (uint32_t(packed) << 11) | (mip_page << 12);

    const TextureKey key = texture_key(w, false);
    ref::Key rk;
    ref::key(w.dword, rk);
    if (!check(key.valid == rk.valid, "load key", i) || !key.valid) {
      ++skipped;
      continue;
    }
    const GuestRanges ranges = guest_ranges(key, guest_layout(key));
    if (uint64_t(ranges.base_address) + ranges.base_size + 64 > memory_size ||
        uint64_t(ranges.mip_address) + ranges.mip_size + 64 > memory_size) {
      ++skipped;
      continue;
    }
    const bool load_base = key.base_page != 0, load_mips = rng.below(4) != 0;
    const LoadResult ours = load_texture(key, physical, load_base, load_mips);
    std::vector<ref::LoadedLevel> theirs;
    const bool ref_ok = ref::load(rk, memory.data(), memory.size(), load_base, load_mips, theirs);
    if (!check(ours.ok && ref_ok, "load ran", i)) {
      if (g_failed <= 20) std::printf("  ours %d (%s), reference %d\n", ours.ok, ours.reason, ref_ok);
      continue;
    }
    bool same = ours.levels.size() == theirs.size();
    for (size_t l = 0; same && l < theirs.size(); ++l) {
      const LoadedLevel& a = ours.levels[l];
      const ref::LoadedLevel& b = theirs[l];
      LoadedLevel b_as_ours{b.level, b.width_blocks, b.height_blocks, b.depth, b.slices, b.row_bytes, b.data};
      same = a.level == b.level && a.width_blocks == b.width_blocks && a.height_blocks == b.height_blocks &&
             a.depth == b.depth && a.slices == b.slices && a.row_bytes == b.row_bytes && a.data == b.data &&
             hash_level(a) == hash_level(b_as_ours);
    }
    // The load in two steps, all levels in one piece of memory.
    const LoadPlan plan = plan_load(key, physical, load_base, load_mips);
    bool planned = plan.ok && plan.levels.size() == theirs.size();
    std::vector<uint8_t> piece(size_t(plan.bytes) + 16, 0xA5);
    uint64_t end = 0;
    for (size_t l = 0; planned && l < theirs.size(); ++l) {
      const PlannedLevel& a = plan.levels[l];
      planned = a.level == theirs[l].level && a.row_bytes == theirs[l].row_bytes && a.size == theirs[l].data.size() &&
                a.offset >= end && !(a.offset & 15) && load_level(plan, a, physical, piece.data() + a.offset);
      end = a.offset + a.size;
    }
    planned = planned && end <= plan.bytes;
    for (size_t l = 0; planned && l < theirs.size(); ++l) {
      planned = !std::memcmp(piece.data() + plan.levels[l].offset, theirs[l].data.data(), theirs[l].data.size());
    }
    for (size_t at = size_t(plan.bytes); planned && at < piece.size(); ++at) planned = piece[at] == 0xA5;
    check(planned, "load in one piece", i);
    if (!check(same, "load data", i) && g_failed <= 20) {
      std::printf("  %s dim %u %ux%ux%u tiled %d packed %d endian %u levels %zu/%zu\n", format_name(key.format),
                  uint32_t(key.dimension), key.width, key.height, key.depth_or_array_size, key.tiled, key.packed_mips,
                  uint32_t(key.endian), ours.levels.size(), theirs.size());
    }
    ++loaded;
  }
  std::printf("load: %llu textures compared, %llu skipped (no texture or outside the test memory)\n",
              (unsigned long long)loaded, (unsigned long long)skipped);
}

void test_ranges(Rng& rng, uint32_t rounds) {
  g_test = "ranges";
  constexpr uint32_t kSpace = 4096, kBase = 0x10000;
  DirtyRanges dirty;
  BufferUploads uploads(dirty);
  std::vector<uint64_t> announced(kSpace, 0);
  std::vector<int64_t> uploaded(kSpace, -1);
  for (uint32_t i = 0; i < rounds; ++i) {
    const uint32_t b = rng.below(kSpace), e = b + rng.below(kSpace - b + 1);
    if (rng.coin()) {
      const uint64_t n = dirty.announce(kBase + b, e - b, Source(rng.below(uint32_t(Source::kCount))));
      for (uint32_t a = b; a < e; ++a) announced[a] = n;
      check(e == b || n == dirty.now(), "announce number", i);
    } else {
      uint64_t last = 0;
      for (uint32_t a = b; a < e; ++a) last = announced[a] > last ? announced[a] : last;
      check(dirty.last_change(kBase + b, kBase + e) == last, "last change", i);
      std::vector<Range> want;
      for (uint32_t a = b; a < e; ++a) {
        if (uploaded[a] < 0 || announced[a] > uint64_t(uploaded[a])) {
          if (!want.empty() && want.back().end == kBase + a) {
            ++want.back().end;
          } else {
            want.push_back({kBase + a, kBase + a + 1});
          }
        }
        uploaded[a] = int64_t(dirty.now());
      }
      const std::vector<Range> got = uploads.take(kBase + b, kBase + e);
      bool same = got.size() == want.size();
      for (size_t k = 0; same && k < got.size(); ++k) same = got[k].begin == want[k].begin && got[k].end == want[k].end;
      check(same, "upload parts", i);
    }
  }

  // What was recorded since the last submit: a part is `late` when any byte of it was in use before, and the parts are
  // those that are found without this question. The ranges come from a small pool, as the draws of a scene.
  g_test = "ranges in use";
  {
    DirtyRanges told;
    BufferUploads taken(told), plain(told);
    std::vector<bool> used(kSpace, false);
    std::vector<Range> pool;
    const auto any = [&] {
      const uint32_t b = rng.below(kSpace), most = rng.below(3) ? 64 : kSpace - b;
      return Range{kBase + b, kBase + b + rng.below(std::min(most, kSpace - b) + 1)};
    };
    for (int k = 0; k < 40; ++k) pool.push_back(any());
    const auto use = [&](const Range& r) {
      for (uint32_t a = r.begin; a < r.end; ++a) used[a - kBase] = true;
    };
    const auto touched = [&](const Range& r) {
      bool hit = false;
      for (uint32_t a = r.begin; a < r.end; ++a) hit = hit || used[a - kBase];
      return hit;
    };
    uint64_t early_parts = 0, late_parts = 0, own_again = 0;
    constexpr uint32_t kOwn = 100;
    std::vector<bool> own_used(kOwn, false);
    uint32_t own_at = 0;
    for (uint32_t i = 0; i < rounds; ++i) {
      if (rng.below(50) == 0) pool[rng.below(uint32_t(pool.size()))] = any();
      const Range r = pool[rng.below(uint32_t(pool.size()))];
      switch (rng.below(9)) {
        case 0: case 1: {
          const Range w = rng.coin() ? r : any();
          told.announce(w.begin, w.end - w.begin, Source::kOther);
          break;
        }
        case 8: {
          // Vertices of one draw alone: memory of their own, taken one after the other and from its start again.
          uint32_t size = 1 + rng.below(40);
          if (own_at + size > kOwn) own_at = 0;
          bool again = false;
          for (uint32_t a = own_at; a < own_at + size; ++a) {
            again = again || own_used[a];
            own_used[a] = true;
          }
          const uint32_t b = kBase + kSpace + own_at;
          own_at += size;
          check(taken.use_own(b, b + size) == again, "vertices of one draw where others are in use", i);
          check(taken.in_use(b, b + size) && taken.in_use(b + size - 1, b + size), "they are in use", i);
          own_again += again;
          break;
        }
        case 2:
          taken.use(r.begin, r.end);
          use(r);
          break;
        case 3:
          if (rng.below(4)) break;
          taken.submitted();
          std::fill(used.begin(), used.end(), false);
          std::fill(own_used.begin(), own_used.end(), false);
          break;
        default: {
          std::vector<Range> early, late, both;
          taken.take(r.begin, r.end, early, late);
          bool right = true;
          for (const Range& p : early) right = right && !touched(p);
          for (const Range& p : late) right = right && touched(p);
          check(right, "a part is late when something used it", i);
          both = early;
          both.insert(both.end(), late.begin(), late.end());
          std::sort(both.begin(), both.end(), [](const Range& a, const Range& b) { return a.begin < b.begin; });
          const std::vector<Range> want = plain.take(r.begin, r.end);
          bool same = both.size() == want.size();
          for (size_t k = 0; same && k < both.size(); ++k) {
            same = both[k].begin == want[k].begin && both[k].end == want[k].end;
          }
          check(same, "the parts, early and late", i);
          early_parts += early.size();
          late_parts += late.size();
          use(r);
          check(r.begin == r.end || taken.in_use(r.begin, r.end), "a taken range is in use", i);
        }
      }
    }
    check(early_parts > rounds / 50 && late_parts > rounds / 50, "both kinds of parts", rounds);
    check(own_again > rounds / 500, "vertices of one draw in the place of others", rounds);
  }

  // The quick questions (whole pages, ranges taken lately): the same model in units of 64 bytes over 2 MiB, the last
  // half of it past the end of guest physical memory, with ranges asked for again and again.
  g_test = "ranges asked again";
  {
    constexpr uint32_t kUnits = 32768, kUnit = 64, kStart = (512u << 20) - kUnits / 2 * kUnit;
    DirtyRanges far;
    BufferUploads taken(far);
    std::vector<uint64_t> told(kUnits, 0);
    std::vector<int64_t> got_at(kUnits, -1);
    struct Asked {
      uint32_t b, e;
    };
    auto any = [&] {
      const uint32_t b = rng.below(kUnits);
      const uint32_t most = rng.below(4) ? 200 : 20000;
      return Asked{b, std::min(kUnits, b + 1 + rng.below(most))};
    };
    std::vector<Asked> pool;
    for (int k = 0; k < 48; ++k) pool.push_back(any());
    uint32_t quiet = 0;
    for (uint32_t i = 0; i < rounds; ++i) {
      if (rng.below(3) == 0) {
        const Asked r = rng.below(4) ? Asked{rng.below(kUnits), 0} : any();
        const uint32_t e = r.e ? r.e : std::min(kUnits, r.b + 1 + rng.below(8));
        const uint64_t n = far.announce(kStart + r.b * kUnit, (e - r.b) * kUnit, Source::kOther);
        for (uint32_t a = r.b; a < e; ++a) told[a] = n;
        continue;
      }
      if (rng.below(200) == 0) pool[rng.below(uint32_t(pool.size()))] = any();
      const Asked r = pool[rng.below(uint32_t(pool.size()))];
      const uint32_t begin = kStart + r.b * kUnit, end = kStart + r.e * kUnit;
      uint64_t last = 0;
      for (uint32_t a = r.b; a < r.e; ++a) last = std::max(last, told[a]);
      const uint64_t since = far.now() - rng.below(uint32_t(std::min<uint64_t>(far.now() + 1, 40)));
      check(far.changed_since(begin, end, since) == (last > since), "changed since", i);
      check(far.maybe_changed(begin, end, since) || last <= since, "a certain no", i);
      std::vector<Range> want;
      for (uint32_t a = r.b; a < r.e; ++a) {
        if (got_at[a] < 0 || told[a] > uint64_t(got_at[a])) {
          if (!want.empty() && want.back().end == kStart + a * kUnit) {
            want.back().end += kUnit;
          } else {
            want.push_back({kStart + a * kUnit, kStart + (a + 1) * kUnit});
          }
        }
        got_at[a] = int64_t(far.now());
      }
      quiet += want.empty();
      std::vector<Range> got(rng.below(2) ? 1 : 0, Range{0, begin});  // what the list held stays, and is not merged
      const size_t held = got.size();
      taken.take(begin, end, got);
      bool same = got.size() == want.size() + held && (!held || (got[0].begin == 0 && got[0].end == begin));
      for (size_t k = 0; same && k < want.size(); ++k) {
        same = got[k + held].begin == want[k].begin && got[k + held].end == want[k].end;
      }
      check(same, "upload parts of a range asked again", i);
    }
    check(quiet > rounds / 20, "ranges with nothing to upload", quiet);
  }

  // The debug mode: writes with and without an announcement, then reads.
  g_test = "unannounced";
  DirtyRanges dirty2;
  UnannouncedChanges debug(dirty2);
  std::vector<uint8_t> memory(kSpace, 0);
  struct Read {
    uint32_t b, e;
  };
  std::vector<Read> reads;
  for (int k = 0; k < 24; ++k) {
    const uint32_t b = rng.below(kSpace - 64);
    reads.push_back({b, b + 1 + rng.below(64)});
  }
  std::vector<uint8_t> written_unannounced(kSpace, 0);
  for (uint32_t i = 0; i < rounds; ++i) {
    if (rng.coin()) {
      const uint32_t a = rng.below(kSpace);
      const uint8_t v = uint8_t(memory[a] + 1 + rng.below(255));
      memory[a] = v;
      if (rng.below(4) == 0) {
        written_unannounced[a] = 1;
      } else {
        dirty2.announce(kBase + a, 1, Source::kFlushCpuRange);
        written_unannounced[a] = 0;
      }
    } else {
      const Read& r = reads[rng.below(uint32_t(reads.size()))];
      bool want = false;
      for (uint32_t a = r.b; a < r.e; ++a) want = want || written_unannounced[a];
      // Only a range read before can be reported, and a change with any announcement over it is taken as announced.
      const size_t before = debug.reports().size();
      debug.read(kBase + r.b, r.e - r.b, memory.data() + r.b, UnannouncedChanges::Use::kVertices, i);
      const bool got = debug.reports().size() > before;
      if (got) check(want, "report without an unannounced write", i);
      // Every unannounced write is seen by the next read of each range over it.
      for (uint32_t a = r.b; a < r.e; ++a) {
        bool still_read_elsewhere = false;
        for (const Read& o : reads) still_read_elsewhere = still_read_elsewhere || (&o != &r && o.b <= a && a < o.e);
        if (!still_read_elsewhere) written_unannounced[a] = 0;
      }
    }
  }
  std::printf("unannounced: %llu reads, %llu changes, %zu reports\n", (unsigned long long)debug.reads(),
              (unsigned long long)debug.changes(), debug.reports().size());

  // A fixed case: a change with no announcement is reported once, an announced one never.
  g_test = "unannounced fixed";
  DirtyRanges d3;
  UnannouncedChanges u3(d3);
  uint8_t bytes[16] = {};
  check(!u3.read(0x1000, 16, bytes, UnannouncedChanges::Use::kTexture, 1), "first read", 0);
  bytes[3] = 7;
  check(u3.read(0x1000, 16, bytes, UnannouncedChanges::Use::kTexture, 2), "unannounced change", 1);
  check(!u3.read(0x1000, 16, bytes, UnannouncedChanges::Use::kTexture, 3), "no change", 2);
  bytes[4] = 9;
  d3.announce(0x1004, 1, Source::kTextureUnlock);
  check(!u3.read(0x1000, 16, bytes, UnannouncedChanges::Use::kTexture, 4), "announced change", 3);
  check(u3.reports().size() == 1, "one report", 4);

  // Sampled reads: inside the interval with no announcement, a change waits for a later read; an announcement
  // makes the next read hash at once.
  g_test = "unannounced sampled";
  DirtyRanges d4;
  UnannouncedChanges u4(d4);
  uint8_t more[64] = {};
  check(!u4.read_sampled(0x2000, 64, more, UnannouncedChanges::Use::kVertices, 1, 100, 10), "first read", 0);
  more[40] = 1;
  check(!u4.read_sampled(0x2000, 64, more, UnannouncedChanges::Use::kVertices, 2, 105, 10), "inside interval", 1);
  check(u4.skipped() == 1, "skipped once", 2);
  check(u4.read_sampled(0x2000, 64, more, UnannouncedChanges::Use::kVertices, 3, 110, 10), "found later", 3);
  more[41] = 2;
  d4.announce(0x2029, 1, Source::kEngineBufferFlush);
  check(!u4.read_sampled(0x2000, 64, more, UnannouncedChanges::Use::kVertices, 4, 111, 10), "announced", 4);
  check(u4.skipped() == 1 && u4.changes() == 2 && u4.reports().size() == 1, "counts", 5);

  // The readback list.
  g_test = "readbacks";
  Readbacks rb;
  rb.add(0x2000, 0x100, "mask");
  uint32_t copied = 0;
  check(rb.resolved(0x1F00, 0x180, [&](const Range& r) { copied += r.end - r.begin; }) == 1 && copied == 0x80,
        "overlap copied", 0);
  check(rb.resolved(0x3000, 0x100, [&](const Range&) {}) == 0, "no overlap", 1);
}

}  // namespace

int main(int argc, char** argv) {
  uint64_t seed = 1;
  uint32_t rounds = 20000;
  for (int i = 1; i + 1 < argc; i += 2) {
    if (!std::strcmp(argv[i], "--seed")) seed = std::strtoull(argv[i + 1], nullptr, 10);
    if (!std::strcmp(argv[i], "--rounds")) rounds = uint32_t(std::strtoul(argv[i + 1], nullptr, 10));
  }
  Rng rng{seed};
  test_formats();
  test_fetch(rng, rounds * 5);
  test_tiling(rng, rounds * 5);
  test_layout(rng, rounds * 2);
  test_load(rng, rounds / 4);
  test_ranges(rng, rounds);
  std::printf("seed %llu: %llu compared, %llu failed\n", (unsigned long long)seed, (unsigned long long)g_compared,
              (unsigned long long)g_failed);
  return g_failed ? 1 : 0;
}
