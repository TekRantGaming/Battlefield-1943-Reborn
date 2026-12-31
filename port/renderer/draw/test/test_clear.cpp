// The differential test of the host clear (task T-0041, point 3): our plan_clear (../src/clear.cpp) against the
// decompiled library's ClearF (src/d3d/c1094/clear.cpp, which passes Level 1), on random devices and calls.
//
// The decompiled ClearF is built for the PC with stand ins for its callees: the vertex allocator 82164B58 notes
// where each draw packet begins, 82178668 notes where the clear of each surface begins, and the others do nothing
// that the clear's own words depend on. From the command buffer and the vertices the test reads back what the
// original clears: each rectangle drawn (the aligned inner part brought back from the tile's scale), which surface
// (by the EDRAM base of its format word), what is written (the EDRAM mode and RB_DEPTHCONTROL of the packet), the
// predication it runs under, the color and z of the vertices and the stencil reference. Consecutive packets alike
// make one clear. Each must be one op of the plan, in order, and its rectangles must tile exactly the op's
// rectangle (inside it, not overlapping, the same area), in EDRAM pixels from 0 on: what the original draws left
// or above of 0 falls outside every surface.
//
// Usage: test_clear --seed N --rounds N
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "../src/clear.h"

#include "d3d/c1094/callees.h"
#include "d3d/c1094/views.h"

// The library's own ClearF and its data, as the decompiled source declares them.
void D3DDevice_ClearF(D3DDevice_view_c1094 *dev, u32 flags, const ClearRect_c1094 *rect, const v128 *color, f32 z,
                      u32 stencil) BF_AT(0x8217F260);
extern const v128 g_820B6700 BF_DATA(0x820B6700);
extern const u32 g_82107DF4[9] BF_DATA(0x82107DF4);
extern const u32 g_82107E18[27] BF_DATA(0x82107E18);
const v128 g_820B6700 = {};  // all zero in the image
const u32 g_82107DF4[9] = {};
const u32 g_82107E18[27] = {};

namespace {

constexpr uint32_t kBufferWords = 1 << 16;
std::vector<u32> g_buffer(kBufferWords);
std::vector<f32> g_arena(1 << 20);
size_t g_arena_used = 0;

struct Event {
  enum Kind { kSurface, kPacket } kind;
  u32 *cursor;
  f32 *vertices;
  u32 words;
};
std::vector<Event> g_events;

}  // namespace

// The stand ins.
u32 *fn_821658B0(D3DDevice_view_c1094 *) {
  std::fprintf(stderr, "the command buffer ran out\n");
  std::abort();
}
void *fn_82164B58(D3DDevice_view_c1094 *dev, u32 words, u32) {
  if (g_arena_used + words > g_arena.size()) {
    std::fprintf(stderr, "the vertex arena ran out\n");
    std::abort();
  }
  f32 *data = g_arena.data() + g_arena_used;
  g_arena_used += words;
  g_events.push_back({Event::kPacket, dev->cursor, data, words});
  return data;
}
u64 fn_82178668(D3DDevice_view_c1094 *dev, u64 dirty, u32) {
  g_events.push_back({Event::kSurface, dev->cursor, nullptr, 0});
  return dirty;
}
void fn_82178A00(D3DDevice_view_c1094 *, u64, u32, void *) {}
u32 fn_821680E8(u32, u32, u32 *packed, u32 *packed2, v128) {
  *packed = 0x00123456u;
  *packed2 = 0;
  return 0;
}
void fn_821611B0(D3DDevice_view_c1094 *, s32, s32, s32, s32) {}
void *fn_827BE2D0(void *dst, const void *src, u32 size) { return std::memcpy(dst, src, size); }

namespace {

using namespace bf::render::draw;

std::mt19937 g_random;
uint64_t g_failures = 0, g_calls = 0, g_ops = 0, g_packets = 0, g_tiled_ops = 0, g_fast = 0, g_inner = 0,
         g_depth_pass = 0, g_stray = 0, g_empty = 0, g_no_rect = 0;

uint32_t next() { return uint32_t(g_random()); }
uint32_t below(uint32_t n) { return next() % n; }
bool chance(uint32_t percent) { return below(100) < percent; }
int32_t between(int32_t low, int32_t high) { return low + int32_t(below(uint32_t(high - low + 1))); }
uint32_t float_bits(float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  return v;
}
float bits_float(uint32_t v) {
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}

// A coordinate of a rectangle, scissor or tile: mostly on a surface, sometimes far off it (floats hold them all).
int32_t coordinate() {
  switch (below(10)) {
    case 0: return between(-3000, -1);
    case 1: return between(-4000000, 4000000);
    case 2: return int32_t(below(64)) * 80;
    case 3: return int32_t(below(128)) * 40 + between(-1, 1);
    default: return between(0, 1400);
  }
}

// A viewport float: an integer, a fraction, negative, NaN or large (inside the range of an int32).
uint32_t viewport_float(bool size) {
  switch (below(12)) {
    case 0: return float_bits(NAN);
    case 1: return float_bits(-float(below(500)) - 0.25f);
    case 2: return float_bits(float(between(-2000000000, 2000000000)));
    case 3: return float_bits(float(below(3000)) + 0.75f);
    default: return float_bits(float(size ? between(0, 1400) : between(0, 400)));
  }
}

struct Device {
  D3DDevice_view_c1094 *view;
  D3DSurface_view_c1094 surfaces[8];  // five bound slots draw from these, the tiling surfaces too
};

struct Case {
  ClearDevice device;
  ClearCall call;
  u32 raster_flags = 0;
  u32 info = 0;
};

uint32_t surface_id(uint32_t k) { return 0x40000000u + k * 0x100u; }

// One random device and call, set the same way in the original's device and in ours.
Case make_case(Device &d) {
  Case c;
  D3DDevice_view_c1094 *v = d.view;
  std::memset(v, 0, sizeof(*v));
  v->cursor = g_buffer.data();
  v->limit = g_buffer.data() + kBufferWords - 4096;
  c.info = next();
  v->regs2000 = c.info;
  c.raster_flags = chance(50) ? 1u : 0u;
  v->rasterFlags10688 = c.raster_flags | (next() & ~1u);
  for (uint32_t k = 0; k < 8; ++k) {
    // The EDRAM base of each surface's format word is its own, and never 0, so a packet names its surface.
    d.surfaces[k].format = (next() & 0xFFFFF000u) | (k + 1) * 0x111u;
    if (chance(30)) d.surfaces[k].format = (d.surfaces[k].format & ~0x000F0000u) | (chance(50) ? 0xA0000u : 0xC0000u);
    const uint32_t w = chance(70) ? below(1400) : below(0x4000), h = chance(70) ? below(800) : below(0x8000);
    d.surfaces[k].size = (w << 18) | (h << 3) | (next() & 7);
  }
  D3DSurface_view_c1094 *bound[5] = {};
  for (uint32_t i = 0; i < 5; ++i) {
    if (chance(i == 0 || i == 4 ? 85 : 60)) {
      const uint32_t k = chance(80) ? i : below(8);
      bound[i] = &d.surfaces[k];
    }
    v->surfaces[i] = bound[i];
    c.device.surfaces[i].address = bound[i] ? surface_id(uint32_t(bound[i] - d.surfaces)) : 0;
    c.device.surfaces[i].format = bound[i] ? bound[i]->format : 0;
    c.device.surfaces[i].size = bound[i] ? bound[i]->size : 0;
  }
  for (uint32_t i = 0; i < 4; ++i) {
    v->viewport[i] = bits_float(viewport_float(i >= 2));
    c.device.viewport[i] = float_bits(v->viewport[i]);
  }
  if (chance(60)) {
    v->viewport[0] = chance(70) ? 0.0f : float(below(100));
    v->viewport[1] = chance(70) ? 0.0f : float(below(100));
    v->viewport[2] = chance(50) ? 1280.0f : float(below(1500));
    v->viewport[3] = chance(50) ? 720.0f : float(below(900));
    for (uint32_t i = 0; i < 4; ++i) c.device.viewport[i] = float_bits(v->viewport[i]);
  }
  v->scissorEnable = chance(50) ? 0u : (chance(80) ? 1u : next());
  c.device.scissor_enable = v->scissorEnable;
  for (uint32_t i = 0; i < 4; ++i) {
    v->scissor[i] = chance(20) ? coordinate() : (i < 2 ? between(0, 300) : between(200, 1500));
    c.device.scissor[i] = v->scissor[i];
  }
  // Tiling, in a third of the cases.
  TilingWords &t = c.device.tiling;
  if (chance(35)) {
    v->flags10940 = uint8_t(next());
    if (chance(60)) v->flags10940 = uint8_t((v->flags10940 & ~0x10) | 0x20);
    v->flags10943 = uint8_t(next());
    v->tileMask = chance(30) ? 0xFFFFFFFFu : next();
    for (uint32_t i = 0; i < 5; ++i) {
      D3DSurface_view_c1094 *s = chance(70) ? bound[i] : (chance(50) ? nullptr : &d.surfaces[below(8)]);
      v->tilingSurfaces[i] = s;
      t.surfaces[i] = s ? surface_id(uint32_t(s - d.surfaces)) : 0;
    }
    v->tileCount = below(kMaxTiles + 1);
    int32_t y = 0;
    for (uint32_t i = 0; i < v->tileCount; ++i) {
      ClearRect_c1094 &r = v->tileRects[i];
      if (chance(70)) {
        r.x1 = 0;
        r.x2 = between(0, 1400);
        r.y1 = y;
        y += between(0, 400);
        r.y2 = y;
      } else {
        r.x1 = coordinate();
        r.y1 = coordinate();
        r.x2 = coordinate();
        r.y2 = coordinate();
      }
      v->tileOffsets[i].x = chance(50) ? 0 : between(-1500, 1500);
      v->tileOffsets[i].y = chance(50) ? -r.y1 : between(-1500, 1500);
      t.rects[i] = {r.x1, r.y1, r.x2, r.y2};
      t.offsets[i][0] = v->tileOffsets[i].x;
      t.offsets[i][1] = v->tileOffsets[i].y;
    }
    v->tilingValue13180 = next();
    v->tilingValue13184 = next();
    v->tilingWidth = chance(80) ? between(0, 1400) : coordinate();
    v->tilingHeight = chance(80) ? between(0, 1400) : coordinate();
    t.flags_10940 = v->flags10940;
    t.flags_10943 = v->flags10943;
    t.mask = v->tileMask;
    t.count = v->tileCount;
    t.width = v->tilingWidth;
    t.height = v->tilingHeight;
  }
  // The call.
  ClearCall &call = c.call;
  static const uint32_t kCommon[] = {0x01, 0x31, 0x30, 0x10, 0x20, 0x11, 0x3F, 0x0F, 0x03, 0x21, 0x02, 0x12};
  call.flags = chance(50) ? kCommon[below(sizeof(kCommon) / sizeof(kCommon[0]))] : below(64);
  if (chance(15)) call.flags |= next() & 0xFFC0u;
  if (chance(5)) call.flags = next();
  call.has_rect = chance(75);
  if (!call.has_rect && !bound[0] && !bound[4]) call.has_rect = true;  // the original reads a null surface
  if (call.has_rect) {
    if (chance(60)) {
      call.rect = {between(0, 200), between(0, 200), between(0, 1500), between(0, 900)};
    } else {
      call.rect = {coordinate(), coordinate(), coordinate(), coordinate()};
    }
  }
  call.has_color = chance(80);
  for (uint32_t i = 0; i < 4; ++i) call.color[i] = bits_float(chance(80) ? float_bits(float(below(256)) / 255.0f) : next());
  call.z = bits_float(chance(70) ? float_bits(float(below(1000)) / 999.0f) : next());
  call.stencil = chance(70) ? below(256) : next();
  return c;
}

struct Decoded {
  int32_t surface;  // the ordinal of the surface clear it belongs to
  uint32_t targets;  // from the format word: bit i for each color target with that EDRAM base, bit 4 for none
  bool color, depth, stencil;
  uint32_t predication;
  bool predicated;
  std::vector<ClearRect> rects;  // EDRAM pixels
  bool fast = false;
};

bool fail(uint64_t round, const char *what) {
  if (g_failures < 20) std::printf("round %llu: %s\n", (unsigned long long)round, what);
  ++g_failures;
  return false;
}

// The rectangles must tile `want` exactly, all clipped to x and y from 0 on.
bool tiles_exactly(const std::vector<ClearRect> &rects, ClearRect want) {
  auto clip = [](ClearRect r) {
    r.x1 = r.x1 < 0 ? 0 : r.x1;
    r.y1 = r.y1 < 0 ? 0 : r.y1;
    r.x2 = r.x2 < 0 ? 0 : r.x2;
    r.y2 = r.y2 < 0 ? 0 : r.y2;
    return r;
  };
  want = clip(want);
  const int64_t want_area = want.x2 > want.x1 && want.y2 > want.y1 ? int64_t(want.x2 - want.x1) * (want.y2 - want.y1) : 0;
  std::vector<ClearRect> kept;
  int64_t area = 0;
  for (ClearRect r : rects) {
    r = clip(r);
    if (r.x2 <= r.x1 || r.y2 <= r.y1) continue;
    if (r.x1 < want.x1 || r.y1 < want.y1 || r.x2 > want.x2 || r.y2 > want.y2) return false;
    for (const ClearRect &k : kept) {
      if (r.x1 < k.x2 && k.x1 < r.x2 && r.y1 < k.y2 && k.y1 < r.y2) return false;
    }
    kept.push_back(r);
    area += int64_t(r.x2 - r.x1) * (r.y2 - r.y1);
  }
  return area == want_area;
}

void run_round(uint64_t round, Device &d) {
  Case c = make_case(d);
  ++g_calls;
  g_events.clear();
  g_arena_used = 0;
  const v128 *color = nullptr;
  alignas(16) v128 color_value;
  if (c.call.has_color) {
    for (uint32_t i = 0; i < 4; ++i) color_value.f[i] = c.call.color[i];
    color = &color_value;
  }
  ClearRect_c1094 rect = {c.call.rect.x1, c.call.rect.y1, c.call.rect.x2, c.call.rect.y2};
  D3DDevice_ClearF(d.view, c.call.flags, c.call.has_rect ? &rect : nullptr, color, c.call.z, c.call.stencil);
  const ClearPlan plan = plan_clear(c.device, c.call);

  // What the original drew. A surface clear's packets come after its kSurface event; a predication packet
  // (0xC0006000 and its bits) between them changes what the next ones run under.
  const uint32_t mode = (c.info >> 16) & 3;
  const uint32_t shift_x = mode == 2 || mode == 3 ? 0 : 1, shift_y = mode == 0 ? 1 : 0;
  const float half = (c.raster_flags & 1) ? 0.0f : 0.5f;
  const bool depth_bound = c.device.surfaces[4].bound();
  const uint32_t effective = depth_bound ? c.call.flags : c.call.flags & ~0xF0u;
  std::vector<Decoded> clears;
  int32_t surface = -1;
  u32 *scan = g_buffer.data() + 1;
  uint32_t predication = 0;
  bool predicated = false;
  bool stencil_seen = false;
  uint32_t stencil_word = 0;
  for (const Event &e : g_events) {
    // The words written before this event: predication packets, and the stencil reference of a surface clear.
    for (; scan <= e.cursor; ++scan) {
      if (surface >= 0 && scan[0] == 0xC0006000u && scan + 1 <= e.cursor) {
        predication = scan[1];
        predicated = true;
        ++scan;
      } else if (scan[0] == 0x210Du && scan + 1 <= e.cursor && !stencil_seen) {
        stencil_seen = true;
        stencil_word = scan[1];
        ++scan;
      }
    }
    if (e.kind == Event::kSurface) {
      ++surface;
      predication = 0;
      predicated = false;
      continue;
    }
    ++g_packets;
    const u32 *p = e.cursor;  // the packet's words are p[1] to p[22]
    scan = e.cursor + 23;
    const u32 info = p[13], format = p[14], control = p[18], extra = p[20];
    const uint32_t count = e.words / 21;
    if (p[1] != 0x00054800u || p[12] != 0x00012000u || p[22] != ((count * 0x30000u) | 0x88u) || e.words % 21) {
      fail(round, "a draw packet of the clear is not where the test expects it");
      return;
    }
    // Depth and stencil go with the first surface clear only.
    const uint32_t surface_flags = surface == 0 ? effective : effective & ~0xF0u;
    Decoded k;
    k.surface = surface;
    k.targets = format == 0 ? 0x10u : 0u;
    for (uint32_t i = 0; i < 4; ++i) {
      if (c.device.surfaces[i].bound() && (format & 0xFFF) == (c.device.surfaces[i].format & 0xFFF)) {
        k.targets |= 1u << i;
      }
    }
    if (extra == 4) {
      k.color = true;
      k.depth = (control & 4) != 0;
      k.stencil = (control & 1) != 0;
    } else if (extra == 5 && format != 0 && (surface_flags & 0x30) == 0) {
      k.color = true;  // the fast clear: the packed color written through the depth path
      k.depth = k.stencil = false;
      k.fast = true;
    } else {
      k.color = false;
      k.depth = (control & 4) != 0;
      k.stencil = (control & 1) != 0;
    }
    k.predication = predication;
    k.predicated = predicated;
    // A surface clear of the depth surface alone that writes nothing, or the stray fast clear at EDRAM base 0 that
    // the plan leaves out (docs/renderer-draw.md).
    if (k.targets == 0x10u && (surface_flags & 0x30) == 0) {
      ++g_stray;
      continue;
    }
    const bool inner = ((info >> 16) & 3) == 2 && mode < 2;
    g_inner += inner;
    g_fast += k.fast;
    for (uint32_t r = 0; r < count; ++r) {
      const f32 *v = e.vertices + 21 * r;
      const double x1 = double(v[0]) + half, y1 = double(v[1]) + half, x2 = double(v[7]) + half,
                   y2 = double(v[15]) + half;
      if (x1 != std::floor(x1) || y1 != std::floor(y1) || x2 != std::floor(x2) || y2 != std::floor(y2)) {
        fail(round, "a vertex is not on a pixel edge");
        return;
      }
      ClearRect cr{int32_t(x1), int32_t(y1), int32_t(x2), int32_t(y2)};
      if (inner) {
        cr.x1 = int32_t(uint32_t(cr.x1) << shift_x);
        cr.x2 = int32_t(uint32_t(cr.x2) << shift_x);
        cr.y1 = int32_t(uint32_t(cr.y1) << shift_y);
        cr.y2 = int32_t(uint32_t(cr.y2) << shift_y);
      }
      k.rects.push_back(cr);
      // The values the rectangle carries: the color always, and the call's z where depth is written. (A fast
      // clear draws its borders with the z of the packed color, which no target takes.)
      for (uint32_t i = 0; i < 4; ++i) {
        const float want = plan.color[i];
        for (uint32_t corner = 0; corner < 3; ++corner) {
          if (float_bits(v[3 + 7 * corner + i]) != float_bits(want)) {
            fail(round, "the color of a rectangle is not the plan's");
            return;
          }
        }
      }
      if (k.depth && float_bits(v[2]) != float_bits(plan.z)) {
        fail(round, "the z of a rectangle is not the plan's");
        return;
      }
    }
    if (!clears.empty()) {
      Decoded &last = clears.back();
      if (last.surface == k.surface && last.targets == k.targets && last.color == k.color && last.depth == k.depth &&
          last.stencil == k.stencil && last.predication == k.predication && last.predicated == k.predicated) {
        last.rects.insert(last.rects.end(), k.rects.begin(), k.rects.end());
        continue;
      }
    }
    clears.push_back(k);
  }

  if (plan.ops.empty()) ++g_empty;
  if (!c.call.has_rect) ++g_no_rect;
  if (clears.size() != plan.ops.size()) {
    char text[160];
    std::snprintf(text, sizeof(text), "the original cleared %zu times, the plan %zu", clears.size(), plan.ops.size());
    fail(round, text);
    return;
  }
  for (size_t i = 0; i < clears.size(); ++i) {
    const Decoded &k = clears[i];
    const ClearOp &op = plan.ops[i];
    ++g_ops;
    g_tiled_ops += op.predicated;
    g_depth_pass += op.predicated && !op.color && op.target != -1;
    if (!(k.targets & (op.target < 0 ? 0x10u : 1u << op.target)) || k.color != op.color || k.depth != op.depth || k.stencil != op.stencil) {
      fail(round, "a clear writes other targets than the plan's");
      return;
    }
    if (k.predicated != op.predicated || (op.predicated && k.predication != op.predication)) {
      fail(round, "a clear runs under other predication than the plan's");
      return;
    }
    ClearRect want = op.rect;
    want.x1 = int32_t(uint32_t(want.x1) - uint32_t(op.offset[0]));
    want.x2 = int32_t(uint32_t(want.x2) - uint32_t(op.offset[0]));
    want.y1 = int32_t(uint32_t(want.y1) - uint32_t(op.offset[1]));
    want.y2 = int32_t(uint32_t(want.y2) - uint32_t(op.offset[1]));
    if (!tiles_exactly(k.rects, want)) {
      fail(round, "the rectangles of a clear do not tile the plan's rectangle");
      return;
    }
  }
  // The stencil reference, when the stencil is cleared.
  bool stencil = false;
  for (const ClearOp &op : plan.ops) stencil |= op.stencil;
  if (stencil && (!stencil_seen || stencil_word != (uint32_t(plan.stencil) | 0x00FF0000u))) {
    fail(round, "the stencil reference is not the plan's");
  }
}

}  // namespace

int main(int argc, char **argv) {
  uint32_t seed = 1;
  uint64_t rounds = 100000;
  for (int i = 1; i + 1 < argc; i += 2) {
    if (!std::strcmp(argv[i], "--seed")) seed = uint32_t(std::strtoul(argv[i + 1], nullptr, 10));
    if (!std::strcmp(argv[i], "--rounds")) rounds = std::strtoull(argv[i + 1], nullptr, 10);
  }
  g_random.seed(seed);
  Device d;
  d.view = static_cast<D3DDevice_view_c1094 *>(std::calloc(1, sizeof(D3DDevice_view_c1094)));
  for (uint64_t r = 0; r < rounds; ++r) run_round(r, d);
  std::printf("clear seed %u: %llu calls, %llu clears compared (%llu tiled, %llu depth passes), %llu packets, "
              "%llu inner parts, %llu fast, %llu with nothing cleared, %llu without a rectangle, %llu left out, "
              "%llu failures\n",
              seed, (unsigned long long)g_calls, (unsigned long long)g_ops, (unsigned long long)g_tiled_ops,
              (unsigned long long)g_depth_pass, (unsigned long long)g_packets, (unsigned long long)g_inner,
              (unsigned long long)g_fast, (unsigned long long)g_empty, (unsigned long long)g_no_rect,
              (unsigned long long)g_stray, (unsigned long long)g_failures);
  std::free(d.view);
  return g_failures ? 1 : 0;
}
