// The differential test of the host resolve (task T-0041, point 3): our plan_resolve (../src/resolve.cpp) against
// the decompiled library's Resolve (src/d3d/c1086/resolve.cpp, which passes Level 1), with the decompiled texture
// level code of src/d3d/c1089, on random devices and calls.
//
// It is built for 32 bit x86, since the decompiled code keeps guest pointers in 32 bit words. The vertex allocator
// 82164B58 takes the copy registers as Resolve set them (it resets them at its end) and the vertices of the
// rectangle it draws; the two clear setters 82167FA0 and 821684F8 take their arguments. From those the test checks
// every field of the plan: RB_COPY_CONTROL and RB_COPY_DEST_INFO rebuilt from the plan must be the original's
// words, the rectangle drawn the plan's, the height in RB_COPY_DEST_PITCH and the offset in RB_COPY_DEST_BASE
// those of the plan's rectangle, point and level size, the tiled destinations written exactly when the plan says
// tiled, the clears the plan's. A trap of the original (its twi, made a jump back here) must be the plan's.
//
// Usage: test_resolve --seed N --rounds N
#include <csetjmp>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "../src/resolve.h"

#include "bf/decl/c1086.h"
#include "bf/decl/c1089.h"
#include "bf/decl/provisional/xdk.h"
#include "d3d/c1086/callees.h"
#include "d3d/c1086/tables.h"
#include "d3d/c1086/views.h"
// run.py writes this header into the ignored build folder from the image; the syntax check has none.
#if __has_include("resolve_tables.h")
#include "resolve_tables.h"
#else
#define BF_TEST_FORMAT_TABLE {}
#endif

// The data Resolve reads, from the image (run.py writes the table; the point and the color are zero there).
const u16 g_820C3260[64] = BF_TEST_FORMAT_TABLE;
const v128 g_820B6700 = {};
const u32 g_8210DB40[2] = {0, 0};
const u32 g_8210C2AC[15] = {};

namespace {

std::jmp_buf g_trap;
std::vector<u32> g_ring(1 << 14);
std::vector<u32> g_commands(1 << 12);
alignas(16) f32 g_vertices[64];

struct Seen {
  bool drawn = false;
  u32 control = 0, base = 0, pitch = 0, info = 0, slice_word = 0;
  const f32 *vertices = nullptr;
  bool depth_clear = false, color_clear = false;
  u32 stencil = 0, clear_source = 0;
  f32 depth = 0;
  v128 color = {};
};
Seen g_seen;

}  // namespace

extern "C" [[noreturn]] void bf_test_trap() { std::longjmp(g_trap, 1); }

// The stand ins.
namespace prov {
void *fn_821658B0(void *) {
  std::fprintf(stderr, "the ring ran out\n");
  std::abort();
}
void *fn_82164B58(void *self, u32 words, u32) {
  D3DDevice_view_c1086 *device = static_cast<D3DDevice_view_c1086 *>(self);
  if (words > 64) std::abort();
  g_seen.drawn = true;
  g_seen.control = device->copyControl;
  g_seen.base = device->copyDestinationBase;
  g_seen.pitch = device->copyDestinationPitch;
  g_seen.info = device->copyDestinationInfo;
  g_seen.slice_word = device->copyDestinationSlice;
  g_seen.vertices = g_vertices;
  return g_vertices;
}
void fn_82178A00(void *, u64, u32, u32) {}
void fn_821611B0(void *, u32, u32, u32, u32) {}
u64 fn_827BE2D0(void *dst, void *src, u32 size) {
  std::memcpy(dst, src, size);
  return 0;
}
}  // namespace prov

void fn_82167FA0(D3DDevice_view_c1086 *, const ResolveParameters_view_c1086 *, u32, u32 stencil, f32 depth) {
  g_seen.depth_clear = true;
  g_seen.stencil = stencil;
  g_seen.depth = depth;
}
void fn_821684F8(D3DDevice_view_c1086 *, const ResolveParameters_view_c1086 *, u32 source, v128 color) {
  g_seen.color_clear = true;
  g_seen.clear_source = source;
  g_seen.color = color;
}
u64 fn_82178668(D3DDevice_view_c1086 *, u64 mask, u32) { return mask; }
u32 *fn_82176E98(D3DDevice_view_c1086 *) {
  std::fprintf(stderr, "the command buffer ran out\n");
  std::abort();
}

namespace {

using namespace bf::render::draw;

std::mt19937 g_random;
uint64_t g_failures = 0, g_calls = 0, g_compared = 0, g_traps = 0, g_no_surface = 0, g_levels = 0, g_tiled = 0,
         g_clears = 0, g_default_rect = 0, g_no_copy = 0, g_volume = 0;

uint32_t next() { return uint32_t(g_random()); }
uint32_t below(uint32_t n) { return next() % n; }
bool chance(uint32_t percent) { return below(100) < percent; }
int32_t between(int32_t low, int32_t high) { return low + int32_t(below(uint32_t(high - low + 1))); }
uint32_t float_bits(float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  return v;
}

bool fail(uint64_t round, const char *what) {
  if (g_failures < 20) std::printf("round %llu: %s\n", (unsigned long long)round, what);
  ++g_failures;
  return false;
}

uint32_t surface_id(uint32_t k) { return 0x50000000u + k * 0x100u; }

int32_t coordinate() {
  switch (below(8)) {
    case 0: return between(-300, -1);
    case 1: return between(0, 3000000);
    default: return between(0, 1300);
  }
}

uint32_t gpu_page_bit(uint32_t a) { return (((a >> 20) & 0xFFF) + 512) & 0x1000; }

void run_round(uint64_t round, D3DDevice_view_c1086 *device, RenderTarget_view_c1086 *targets,
               Texture_view_c1086 *texture) {
  ++g_calls;
  std::memset(device, 0, sizeof(*device));
  device->ringCursor = g_ring.data();
  device->ringLimit = g_ring.data() + g_ring.size() - 512;
  device->commandCursor = g_commands.data();
  device->commandLimit = g_commands.data() + g_commands.size() - 16;
  device->registers2000[17] = next();
  device->registers2000[18] = next();
  device->registers2000[7] = next();
  device->registers2300[2] = next();
  device->registers2200[3] = next();
  device->flags10941 = uint8_t(next());
  device->flags10942 = uint8_t(next());
  device->flags10943 = uint8_t(next());
  device->fence = chance(50) ? 0 : next();
  device->pendingMask = chance(80) ? 0 : next();
  device->predicationTiles = next();
  device->state12720 = next();
  device->predicationOn = next() & 1;

  ResolveDevice ours;
  RenderTarget_view_c1086 *bound[5] = {};
  for (uint32_t i = 0; i < 5; ++i) {
    targets[i].info = uint16_t(next());
    if (chance(i == 0 || i == 4 ? 90 : 60)) bound[i] = &targets[i];
    device->surfaces[i] = bound[i];
    ours.surfaces[i].address = bound[i] ? surface_id(i) : 0;
    ours.surfaces[i].multisample = targets[i].info;
  }
  if (chance(30)) {
    device->flags10940 = uint8_t(next());
    if (chance(60)) device->flags10940 = uint8_t((device->flags10940 & ~0x10) | 0x20);
    for (uint32_t i = 0; i < 5; ++i) {
      RenderTarget_view_c1086 *s = chance(70) ? bound[i] : (chance(50) ? nullptr : &targets[below(8)]);
      device->tilingSurfaces[i] = s;
      ours.tiling_surfaces[i] = s ? surface_id(uint32_t(s - targets)) : 0;
    }
    device->tileCount = below(16);
    for (uint32_t i = 0; i < device->tileCount; ++i) {
      device->tileOrigins[i].x = below(1300);
      device->tileOrigins[i].y = below(800);
    }
  }
  ours.flags_10940 = device->flags10940;

  // The destination texture.
  texture->common = next();
  texture->fence = 0;
  const uint32_t dimension = chance(70) ? 1 : below(4);
  const uint32_t format = chance(50) ? (chance(50) ? 6 : below(64)) : below(64);
  texture->fetchWord0 = next();
  texture->fetchWord1 = (next() & 0x1FFFF000u) | (chance(50) ? 0 : 0xC0000000u) | (next() & 0xFC0u) | format;
  if (dimension == 2) {
    texture->fetchWord2 = (below(128) << 22) | (below(1024) << 11) | below(1024);
  } else {
    texture->fetchWord2 = (below(8) << 26) | (below(chance(70) ? 1024 : 8192) << 13) | below(chance(70) ? 1280 : 8192);
  }
  texture->fetchWord3 = next();
  texture->fetchWord4 = next();
  texture->fetchWord5 = (next() & ~0x600u) | (dimension << 9);

  ResolveCall call;
  call.flags = below(5) | (chance(50) ? 0 : (below(8) << 4));
  if (chance(5)) call.flags = (call.flags & ~7u) | (5 + below(3)) | ((1 + below(7)) << 4);
  if (chance(25)) call.flags |= 0x100;
  if (chance(25)) call.flags |= 0x200;
  if (chance(10)) call.flags |= 0x2000;
  if (chance(40)) call.flags |= next() & 0xFC000000u;
  if (chance(10)) call.flags |= next() & 0x03FFDC88u;
  call.destination.fetch[0] = texture->fetchWord0;
  call.destination.fetch[1] = texture->fetchWord1;
  call.destination.fetch[2] = texture->fetchWord2;
  call.destination.fetch[3] = texture->fetchWord3;
  call.destination.fetch[4] = texture->fetchWord4;
  call.destination.fetch[5] = texture->fetchWord5;
  call.level = chance(75) ? 0 : (chance(90) ? below(14) : 30 + below(11));
  call.slice = chance(75) ? 0 : below(16);
  call.has_rect = chance(70);
  Rect_view_c1086 rect = {};
  if (call.has_rect) {
    call.rect = {coordinate(), coordinate(), coordinate(), coordinate()};
    if (chance(60)) call.rect = {between(0, 200), between(0, 200), between(200, 1300), between(100, 800)};
    rect = {u32(call.rect.x1), u32(call.rect.y1), u32(call.rect.x2), u32(call.rect.y2)};
  }
  call.has_point = chance(50);
  Point_view_c1086 point = {};
  if (call.has_point) {
    call.point[0] = chance(80) ? between(0, 500) : coordinate();
    call.point[1] = chance(80) ? between(0, 500) : coordinate();
    point = {u32(call.point[0]), u32(call.point[1])};
  }
  // The color: the original reads the 16 bytes at the pointer with its low four bits cleared (lvx). The plan gets
  // those.
  alignas(16) static f32 colors[8];
  for (uint32_t i = 0; i < 8; ++i) colors[i] = chance(80) ? float(below(256)) / 255.0f : float(int32_t(next())) / 7.0f;
  call.has_color = chance(80);
  const v128 *color_pointer = nullptr;
  if (call.has_color) {
    const uint32_t skew = chance(70) ? 0 : below(16);
    color_pointer = reinterpret_cast<const v128 *>(reinterpret_cast<const uint8_t *>(colors) + skew);
    std::memcpy(call.color, colors, sizeof(call.color));
  }
  call.z = float(below(1000)) / 999.0f;
  call.stencil = chance(70) ? below(256) : next();
  const ResolveParameters_view_c1086 *parameters = reinterpret_cast<const ResolveParameters_view_c1086 *>(
      chance(50) ? nullptr : &g_commands[8]);

  const ResolvePlan plan = plan_resolve(ours, call);
  if (plan.fault == ResolveFault::kNoSurface) {
    ++g_no_surface;  // the original reads through a null or foreign pointer here: not run
    return;
  }
  g_seen = Seen{};
  bool trapped = false;
  if (setjmp(g_trap) == 0) {
    D3DDevice_Resolve(device, call.flags, call.has_rect ? &rect : nullptr, texture, call.has_point ? &point : nullptr,
                      call.level, call.slice, color_pointer, call.z, call.stencil, parameters);
  } else {
    trapped = true;
  }
  if (trapped != (plan.fault == ResolveFault::kTrap)) {
    fail(round, trapped ? "the original trapped, the plan did not" : "the plan trapped, the original did not");
    return;
  }
  if (trapped) {
    ++g_traps;
    return;
  }
  if (!g_seen.drawn) {
    fail(round, "the original drew no rectangle");
    return;
  }
  ++g_compared;
  g_levels += call.level != 0 || call.slice != 0;
  g_tiled += plan.tiled;
  g_clears += plan.clear_color || plan.clear_depth;
  g_default_rect += !call.has_rect;
  g_no_copy += plan.copy == ResolveCopy::kNone;
  g_volume += plan.array;

  // RB_COPY_CONTROL and RB_COPY_DEST_INFO, rebuilt from the plan.
  const uint32_t command = plan.copy == ResolveCopy::kRaw ? 0 : (plan.copy == ResolveCopy::kConvert ? 1 : 3);
  const uint32_t control = (command << 20) | (uint32_t(plan.clear_depth) << 9) | (uint32_t(plan.clear_color) << 8) |
                           (plan.sample_select << 4) | plan.source;
  if (control != g_seen.control) {
    fail(round, "RB_COPY_CONTROL is not the plan's");
    return;
  }
  const uint32_t info = plan.endian | (uint32_t(plan.array) << 3) | (plan.array_slice << 4) | (plan.copy_format << 7) |
                        (plan.number << 13) | ((uint32_t(plan.exp_bias) & 0x3F) << 16) | (uint32_t(plan.swap) << 24);
  if (info != g_seen.info) {
    fail(round, "RB_COPY_DEST_INFO is not the plan's");
    return;
  }
  // The exponent bias is a signed field (as NativeXRenderer and the SDK read it).
  if (plan.exp_bias != int32_t(g_seen.info << 10) >> 26) {
    fail(round, "the exponent bias is not the signed field of RB_COPY_DEST_INFO");
    return;
  }
  // The rectangle drawn: its vertices as the original makes them from the plan's integers, in floats (a huge
  // rectangle, from a level of a 1D texture with a border, is not exact in floats, on either side).
  const float half = (device->registers2300[2] & 1) ? 0.0f : 0.5f;
  const f32 *v = g_seen.vertices;
  const float left = float(double(int64_t(plan.drawn.x1))) - half;
  const float top = float(double(int64_t(plan.drawn.y1))) - half;
  const float right = float(double(int64_t(int32_t(uint32_t(plan.drawn.x2) - uint32_t(plan.drawn.x1))))) + left;
  const float bottom = float(double(int64_t(int32_t(uint32_t(plan.drawn.y2) - uint32_t(plan.drawn.y1))))) + top;
  const float want[6] = {left, top, right, top, right, bottom};
  for (uint32_t i = 0; i < 6; ++i) {
    if (float_bits(v[i]) != float_bits(want[i])) {
      fail(round, "the rectangle drawn is not the plan's");
      return;
    }
  }
  // The destination: the level's base and pitch as the original finds them, then the plan's rectangle, point and
  // level height in RB_COPY_DEST_BASE and RB_COPY_DEST_PITCH.
  const uint32_t block_bytes = (g_820C3260[plan.format] >> 3) & 0x1F;
  uint32_t level_base = texture->fetchWord1 & 0xFFFFF000u;
  uint32_t pitch = (texture->fetchWord0 >> 17) & 0x3FE0;
  if (call.level != 0 || call.slice != 0) {
    const uint32_t depth_block = plan.dimension == 2 ? 8 : 1;
    u32 row_pitch, slice_pitch, bytes, tail, width, height, depth, address;
    d3d_texture_locate_level(reinterpret_cast<const Texture_view_c1089 *>(texture), call.slice & ~(depth_block - 1),
                             call.level, &row_pitch, &slice_pitch, &bytes, &tail, &width, &height, &depth, &address);
    if (width != plan.width || height != plan.height) {
      fail(round, "the level's size is not the plan's");
      return;
    }
    pitch = row_pitch / block_bytes;
    level_base = address;
  }
  const uint32_t offset = ((uint32_t(plan.point[1]) - uint32_t(plan.rect.y1)) * pitch +
                           ((uint32_t(plan.point[0]) - uint32_t(plan.rect.x1)) << 5)) * block_bytes;
  if (g_seen.base != offset + gpu_page_bit(level_base) + (level_base & 0x1FFFFFFF)) {
    fail(round, "RB_COPY_DEST_BASE is not that of the plan's rectangle and point");
    return;
  }
  const uint32_t copy_height = uint32_t(plan.rect.y1) - uint32_t(plan.point[1]) + plan.height;
  if (g_seen.pitch != (((copy_height << 16) & 0x3FFF0000u) | (pitch & 0x3FFF))) {
    fail(round, "RB_COPY_DEST_PITCH is not that of the plan's rectangle, point and level");
    return;
  }
  if (plan.array && g_seen.slice_word != pitch * plan.height) {
    fail(round, "the slice size of a 3D destination is not that of the plan's level");
    return;
  }
  // Tiling: each tile's destination is written exactly when the plan says tiled.
  bool tile_packets = false;
  for (const u32 *p = g_ring.data(); p <= device->ringCursor; ++p) tile_packets |= *p == 0xC0006100u;
  if (tile_packets != plan.tiled) {
    fail(round, "the tiled destinations are not the plan's");
    return;
  }
  // The clears.
  if (g_seen.depth_clear != plan.clear_depth ||
      (plan.clear_depth && (g_seen.stencil != plan.stencil || float_bits(g_seen.depth) != float_bits(plan.z)))) {
    fail(round, "the depth clear is not the plan's");
    return;
  }
  if (g_seen.color_clear != plan.clear_color) {
    fail(round, "the color clear is not the plan's");
    return;
  }
  if (plan.clear_color) {
    for (uint32_t i = 0; i < 4; ++i) {
      if (float_bits(g_seen.color.f[i]) != float_bits(plan.color[i])) {
        fail(round, "the clear color is not the plan's");
        return;
      }
    }
    if (g_seen.clear_source != plan.source) fail(round, "the color clear's source is not the plan's");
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
  // The decompiled code keeps guest pointers in 32 bit words: this test is a 32 bit program.
  if (sizeof(void *) != 4) {
    std::printf("test_resolve: build it for 32 bit x86\n");
    return 2;
  }
  auto *device = static_cast<D3DDevice_view_c1086 *>(std::calloc(1, sizeof(D3DDevice_view_c1086)));
  static RenderTarget_view_c1086 targets[8];
  static Texture_view_c1086 texture;
  for (uint64_t r = 0; r < rounds; ++r) run_round(r, device, targets, &texture);
  std::printf("resolve seed %u: %llu calls, %llu compared, %llu traps, %llu not run (no surface), %llu with a level "
              "or slice, %llu tiled, %llu with clears, %llu without a rectangle, %llu without a copy, %llu into 3D, "
              "%llu failures\n",
              seed, (unsigned long long)g_calls, (unsigned long long)g_compared, (unsigned long long)g_traps,
              (unsigned long long)g_no_surface, (unsigned long long)g_levels, (unsigned long long)g_tiled,
              (unsigned long long)g_clears, (unsigned long long)g_default_rect, (unsigned long long)g_no_copy,
              (unsigned long long)g_volume, (unsigned long long)g_failures);
  std::free(device);
  return g_failures ? 1 : 0;
}
