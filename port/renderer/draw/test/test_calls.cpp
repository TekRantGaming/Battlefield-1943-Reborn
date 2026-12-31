// The test of the call glue (task T-0041, item 5): our reading of ClearF's and Resolve's calls (../src/calls.cpp)
// against the places the decompiled library's own views give (src/d3d/c1094/views.h and src/d3d/c1086/views.h, whose
// functions pass Level 1), on random guest memory.
//
// A 32 bit program built with BF_CHECK_LAYOUT, so the views have the guest's layout (pointers of 4 bytes) and their
// offsets are checked against the binary's as they compile. Each round puts a device, five surfaces, a texture, the
// rectangles, points, colors and a caller's stack at random places of a guest memory of random bytes, then reads the
// call with ours and checks every value against the big endian word at the view's place. The register places and
// Resolve's stack places are those of the instructions (calls.h). The registry's notes are checked against the 4 KiB
// pages around a CPU write.
//
// Usage: test_calls --seed N --rounds N
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#include "d3d/c1086/views.h"
#include "d3d/c1094/views.h"

#include "../../device/src/context.h"
#include "../src/calls.h"

// run.py builds it for 32 bit with BF_TEST_CALLS. The host syntax check of the repository compiles it for 64 bit.
#if defined(BF_TEST_CALLS)
static_assert(sizeof(void *) == 4, "the views need the guest's pointer size: build for 32 bit");
#endif

namespace {

using namespace bf::render::draw;
namespace dev = bf::device;

constexpr uint32_t kMemory = 1u << 22;
std::vector<uint8_t> g_memory(kMemory);
std::mt19937 g_random;
uint64_t g_checks = 0, g_failures = 0, g_round = 0;

uint32_t next() { return uint32_t(g_random()); }
uint32_t below(uint32_t n) { return next() % n; }
bool chance(uint32_t percent) { return below(100) < percent; }

uint32_t be32(uint32_t a) {
  return uint32_t(g_memory[a]) << 24 | uint32_t(g_memory[a + 1]) << 16 | uint32_t(g_memory[a + 2]) << 8 |
         g_memory[a + 3];
}
uint32_t be16(uint32_t a) { return uint32_t(g_memory[a]) << 8 | g_memory[a + 1]; }
uint32_t float_bits(float f) {
  uint32_t v;
  std::memcpy(&v, &f, 4);
  return v;
}

void randomize(uint32_t at, uint32_t size) {
  for (uint32_t i = 0; i < size; i += 4) {
    const uint32_t v = next();
    for (uint32_t k = 0; k < 4 && i + k < size; ++k) g_memory[at + i + k] = uint8_t(v >> (8 * k));
  }
}

void check(bool ok, const char *what, uint32_t index = 0) {
  ++g_checks;
  if (ok) return;
  if (++g_failures <= 20) std::printf("round %llu: %s (%u)\n", (unsigned long long)g_round, what, index);
}

// A place for an object of `size` bytes, aligned to `align`, in the part of memory above the device.
uint32_t place(uint32_t size, uint32_t align) {
  const uint32_t low = 0x100000, high = kMemory - size - 64;
  return (low + below(high - low)) & ~(align - 1);
}

// A float of the call: an integer, a fraction, NaN or any bits.
float random_float() {
  uint32_t bits;
  switch (below(4)) {
    case 0: bits = 0x7FC00000u | (next() & 0x3FFFFFu); break;
    case 1: bits = next(); break;
    default: {
      const float f = float(int32_t(below(2000)) - 1000) / 8.0f;
      std::memcpy(&bits, &f, 4);
    }
  }
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}

struct World {
  dev::State state;
  uint32_t device = 0;
};

World random_world() {
  World w;
  w.device = (0x1000 + below(0x80000)) & ~0xFFu;
  randomize(w.device, sizeof(D3DDevice_view_c1094) + 64);
  w.state.device = w.device;
  for (uint32_t i = 0; i < 5; ++i) {
    const uint32_t surface = chance(30) ? 0 : place(64, 4);
    if (surface) randomize(surface, 64);
    w.state.targets.surface.value[i] = surface;
  }
  for (uint32_t i = 0; i < 4; ++i) {
    w.state.view.viewport.value[i] = next();
    w.state.view.scissor.value[i] = next();
  }
  w.state.view.scissor_enable.value = next() & 1;
  return w;
}

// A pointer argument: none, or a place with random bytes; `align` 0 any multiple of 4.
uint32_t pointer(uint32_t size, uint32_t align, uint32_t none_percent) {
  if (chance(none_percent)) return 0;
  const uint32_t a = place(size + 16, align ? align : 4);
  randomize(a & ~15u, size + 32);
  return a;
}

dev::Args random_registers() {
  dev::Args r;
  for (auto &v : r.r) v = uint64_t(next()) << 32 | next();
  return r;
}

void clear_round(const dev::Guest &guest) {
  World w = random_world();
  dev::Args registers = random_registers();
  const uint32_t rect = pointer(16, 0, 30);
  const uint32_t color = pointer(16, chance(70) ? 16 : 0, 20);
  registers.r[0] = (uint64_t(next()) << 32) | w.device;
  registers.r[2] = (uint64_t(next()) << 32) | rect;
  registers.r[3] = (uint64_t(next()) << 32) | color;
  const float z = random_float();

  const ClearArgs args = clear_args(registers, dev::widen(float_bits(z)));
  check(args.device == w.device && args.flags == uint32_t(registers.r[1]) && args.rect == rect && args.color == color,
        "ClearF's pointer registers");
  check(args.stencil == uint32_t(registers.r[5]), "ClearF's stencil is not r8");
  check(float_bits(args.z) == float_bits(z), "ClearF's z");

  const ClearRead read = read_clear(guest, w.state, args);
  const ClearDevice &d = read.device;
  for (uint32_t i = 0; i < 5; ++i) {
    const uint32_t s = w.state.targets.surface.value[i];
    check(d.surfaces[i].address == s, "a surface's address", i);
    if (!s) continue;
    check(d.surfaces[i].format == be32(s + offsetof(D3DSurface_view_c1094, format)), "a surface's format word", i);
    check(d.surfaces[i].size == be32(s + offsetof(D3DSurface_view_c1094, size)), "a surface's size word", i);
  }
  for (uint32_t i = 0; i < 4; ++i) {
    check(d.viewport[i] == w.state.view.viewport.value[i], "the viewport", i);
    check(uint32_t(d.scissor[i]) == w.state.view.scissor.value[i], "the scissor", i);
  }
  check(d.scissor_enable == w.state.view.scissor_enable.value, "the scissor switch");

  const uint32_t at = w.device;
  const TilingWords &t = d.tiling;
  check(t.flags_10940 == g_memory[at + offsetof(D3DDevice_view_c1094, flags10940)], "flags 10940");
  check(t.flags_10943 == g_memory[at + offsetof(D3DDevice_view_c1094, flags10943)], "flags 10943");
  check(t.mask == be32(at + offsetof(D3DDevice_view_c1094, tileMask)), "the tile mask");
  check(t.count == be32(at + offsetof(D3DDevice_view_c1094, tileCount)), "the tile count");
  check(uint32_t(t.width) == be32(at + offsetof(D3DDevice_view_c1094, tilingWidth)), "the tiling width");
  check(uint32_t(t.height) == be32(at + offsetof(D3DDevice_view_c1094, tilingHeight)), "the tiling height");
  for (uint32_t i = 0; i < 5; ++i) {
    check(t.surfaces[i] == be32(at + offsetof(D3DDevice_view_c1094, tilingSurfaces) + 4 * i), "a tiling surface", i);
  }
  for (uint32_t i = 0; i < kMaxTiles; ++i) {
    const uint32_t r = at + offsetof(D3DDevice_view_c1094, tileRects) + i * sizeof(ClearRect_c1094);
    check(uint32_t(t.rects[i].x1) == be32(r + offsetof(ClearRect_c1094, x1)) &&
              uint32_t(t.rects[i].y1) == be32(r + offsetof(ClearRect_c1094, y1)) &&
              uint32_t(t.rects[i].x2) == be32(r + offsetof(ClearRect_c1094, x2)) &&
              uint32_t(t.rects[i].y2) == be32(r + offsetof(ClearRect_c1094, y2)),
          "a tile's rectangle", i);
    const uint32_t o = at + offsetof(D3DDevice_view_c1094, tileOffsets) + i * sizeof(TileOffset_c1094);
    check(uint32_t(t.offsets[i][0]) == be32(o + offsetof(TileOffset_c1094, x)) &&
              uint32_t(t.offsets[i][1]) == be32(o + offsetof(TileOffset_c1094, y)),
          "a tile's offset", i);
  }

  const ClearCall &c = read.call;
  check(c.flags == args.flags && c.stencil == args.stencil && float_bits(c.z) == float_bits(z), "the call's values");
  check(c.has_rect == (rect != 0), "whether a rectangle is given");
  if (rect) {
    check(uint32_t(c.rect.x1) == be32(rect + offsetof(ClearRect_c1094, x1)) &&
              uint32_t(c.rect.y1) == be32(rect + offsetof(ClearRect_c1094, y1)) &&
              uint32_t(c.rect.x2) == be32(rect + offsetof(ClearRect_c1094, x2)) &&
              uint32_t(c.rect.y2) == be32(rect + offsetof(ClearRect_c1094, y2)),
          "the rectangle");
  }
  check(c.has_color == (color != 0), "whether a color is given");
  check(read.color_unaligned == (color != 0 && (color & 15) != 0), "the unaligned color");
  if (color) {
    // 8217E0D0 loads the four floats with lfs at 0, 4, 8 and 12 of the pointer.
    for (uint32_t i = 0; i < 4; ++i) check(float_bits(c.color[i]) == be32(color + 4 * i), "the color", i);
  }
}

void resolve_round(const dev::Guest &guest) {
  World w = random_world();
  dev::Args registers = random_registers();
  const uint32_t rect = pointer(16, 0, 30);
  const uint32_t texture = pointer(64, 4, 5);
  const uint32_t point = pointer(8, 0, 40);
  const uint32_t color = pointer(16, chance(70) ? 16 : 0, 20);
  uint32_t flags = next();
  if (chance(50)) flags |= 0x100;
  const uint32_t stack = place(512, 8);
  randomize(stack, 512);
  registers.r[0] = w.device;
  registers.r[1] = (uint64_t(next()) << 32) | flags;
  registers.r[2] = rect;
  registers.r[3] = (uint64_t(next()) << 32) | texture;
  registers.r[4] = point;
  registers.r[7] = (uint64_t(next()) << 32) | color;
  const float z = random_float();

  const ResolveArgs args = resolve_args(registers, dev::widen(float_bits(z)), stack, guest);
  check(args.device == w.device && args.flags == flags && args.rect == rect && args.texture == texture &&
            args.point == point && args.color == color,
        "Resolve's pointer registers");
  check(args.level == uint32_t(registers.r[5]) && args.slice == uint32_t(registers.r[6]), "Resolve's level and slice");
  check(float_bits(args.z) == float_bits(z), "Resolve's z");
  // Resolve's frame is 368 bytes; it reads the stencil at 460 and the parameters at 468 of it.
  constexpr uint32_t kFrame = 368;
  check(args.stencil == be32(stack + 460 - kFrame), "Resolve's stencil on the caller's stack");
  check(args.parameters == be32(stack + 468 - kFrame), "Resolve's parameters on the caller's stack");

  const ResolveRead read = read_resolve(guest, w.state, args);
  for (uint32_t i = 0; i < 5; ++i) {
    const uint32_t s = w.state.targets.surface.value[i];
    check(read.device.surfaces[i].address == s, "a surface's address", i);
    if (s) {
      check(read.device.surfaces[i].multisample == be16(s + offsetof(RenderTarget_view_c1086, info)),
            "a surface's multisample word", i);
    }
    check(read.device.tiling_surfaces[i] == be32(w.device + offsetof(D3DDevice_view_c1086, tilingSurfaces) + 4 * i),
          "a tiling surface", i);
  }
  check(read.device.flags_10940 == g_memory[w.device + offsetof(D3DDevice_view_c1086, flags10940)], "flags 10940");

  const ResolveCall &c = read.call;
  check(c.flags == flags && c.level == args.level && c.slice == args.slice && c.stencil == args.stencil &&
            float_bits(c.z) == float_bits(z),
        "the call's values");
  check(read.texture_missing == (texture == 0), "the missing texture");
  check(read.parameters == (args.parameters != 0), "the parameters");
  if (texture) {
    const uint32_t places[6] = {offsetof(Texture_view_c1086, fetchWord0), offsetof(Texture_view_c1086, fetchWord1),
                                offsetof(Texture_view_c1086, fetchWord2), offsetof(Texture_view_c1086, fetchWord3),
                                offsetof(Texture_view_c1086, fetchWord4), offsetof(Texture_view_c1086, fetchWord5)};
    for (uint32_t i = 0; i < 6; ++i) check(c.destination.fetch[i] == be32(texture + places[i]), "a fetch word", i);
  }
  check(c.has_rect == (rect != 0), "whether a rectangle is given");
  if (rect) {
    check(uint32_t(c.rect.x1) == be32(rect + offsetof(Rect_view_c1086, x1)) &&
              uint32_t(c.rect.y1) == be32(rect + offsetof(Rect_view_c1086, y1)) &&
              uint32_t(c.rect.x2) == be32(rect + offsetof(Rect_view_c1086, x2)) &&
              uint32_t(c.rect.y2) == be32(rect + offsetof(Rect_view_c1086, y2)),
          "the rectangle");
  }
  check(c.has_point == (point != 0), "whether a point is given");
  if (point) {
    check(uint32_t(c.point[0]) == be32(point + offsetof(Point_view_c1086, x)) &&
              uint32_t(c.point[1]) == be32(point + offsetof(Point_view_c1086, y)),
          "the point");
  }
  check(c.has_color == (color != 0), "whether a color is given");
  for (uint32_t i = 0; i < 4; ++i) {
    // The lvx of Resolve: the color's address with its low four bits cleared, read only for the clear.
    const uint32_t want = color && (flags & 0x100) ? be32((color & ~15u) + 4 * i) : 0u;
    check(float_bits(c.color[i]) == want, "the color", i);
  }
}

void note_round() {
  const uint32_t address = chance(10) ? 0xFFFFF000u + below(0x1000) : next();
  const uint32_t size = chance(10) ? 0 : (chance(10) ? next() : below(0x5000));
  const auto source = bf::resources::Source(below(uint32_t(bf::resources::Source::kCount)));
  const RangeNote n = announcement_note(address, size, source);
  if (!size || source == bf::resources::Source::kResolve) {
    check(!n.note, "a note without a CPU write");
  } else if (source == bf::resources::Source::kNewMemory) {
    check(n.note && n.cpu_write && n.first == address && n.size == size, "the bytes of new memory");
  } else {
    const uint64_t begin = address / 4096 * 4096;
    const uint64_t end = (uint64_t(address) + size + 4095) / 4096 * 4096;
    const uint64_t length = end - begin > 0xFFFFFFFFull ? 0xFFFFFFFFull : end - begin;
    check(n.note && n.cpu_write && n.first == begin && n.size == length, "the pages of a CPU write");
  }
}

}  // namespace

int main(int argc, char **argv) {
  uint32_t seed = 1, rounds = 10000;
  for (int i = 1; i + 1 < argc; i += 2) {
    if (!std::strcmp(argv[i], "--seed")) seed = uint32_t(std::atoi(argv[i + 1]));
    if (!std::strcmp(argv[i], "--rounds")) rounds = uint32_t(std::atoi(argv[i + 1]));
  }
  g_random.seed(seed);
  for (auto &b : g_memory) b = uint8_t(next());
  dev::Guest guest(g_memory.data(), 0);
  for (g_round = 0; g_round < rounds; ++g_round) {
    clear_round(guest);
    resolve_round(guest);
    note_round();
  }
  std::printf("test_calls: seed %u, %u rounds, %llu checks, %llu failures\n", seed, rounds,
              (unsigned long long)g_checks, (unsigned long long)g_failures);
  return g_failures ? 1 : 0;
}
