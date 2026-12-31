// Checks of the split of draws into parts (task T-0041). The expected values are worked out by hand from the
// decompiled library (src/d3d/c1095/draw.cpp) and the table at 820C3140. Usage: test_draw_call
#include <cstdio>
#include <vector>

#include "../src/draw_call.h"

using namespace bf::render::draw;

namespace {

int g_failures = 0, g_checks = 0;

void check(const char* what, uint64_t got, uint64_t want) {
  ++g_checks;
  if (got != want) {
    ++g_failures;
    std::printf("FAIL %s: got %llX want %llX\n", what, (unsigned long long)got, (unsigned long long)want);
  }
}

}  // namespace

int main() {
  std::vector<DrawPart> parts;

  // A short triangle list: one part, auto indexed, the start in VGT_INDX_OFFSET.
  check("short fault", uint32_t(split_vertices(4, 7, 300, parts)), 0);
  check("short parts", parts.size(), 1);
  check("short initiator", parts[0].draw.initiator, (300u << 16) | 0x84);
  check("short offset", parts[0].index_offset, 7);

  // 70000 vertices of a triangle list: (65535 / 3) & ~1 = 21844 triangles, 65532 vertices, then 4468 more.
  check("list fault", uint32_t(split_vertices(4, 10, 70000, parts)), 0);
  check("list parts", parts.size(), 2);
  check("list part 1", parts[0].draw.initiator >> 16, 65532);
  check("list part 2", parts[1].draw.initiator >> 16, 4468);
  check("list start 2", parts[1].index_offset, 10 + 65532);

  // A triangle strip of 70000: parts of 65534 sharing 2 vertices.
  split_vertices(6, 0, 70000, parts);
  check("strip parts", parts.size(), 2);
  check("strip part 1", parts[0].draw.initiator >> 16, 65534);
  check("strip part 2", parts[1].draw.initiator >> 16, 70000 - 65534 + 2);
  check("strip start 2", parts[1].index_offset, 65532);

  // A line loop of more than 65535 traps in the original; a short one does not read the table.
  check("loop trap", uint32_t(split_vertices(12, 0, 65536, parts)), uint32_t(SplitFault::kTrap));
  check("loop trap parts", parts.size(), 0);
  check("loop short", uint32_t(split_vertices(12, 0, 65535, parts)), 0);
  check("past the table", uint32_t(split_vertices(20, 0, 70000, parts)), uint32_t(SplitFault::kPastTable));

  // Indexed, 16 bit, swap mode 1 in bits 29 and 30 of the buffer's word: the packet's swap is bits 30 and 31.
  IndexBufferView ib;
  ib.common = 0x20000000;  // swap 1, 16 bit
  ib.address = 0x4A001000;
  split_indexed(4, 5, 3, 600, ib, parts);
  check("ib16 parts", parts.size(), 1);
  check("ib16 initiator", parts[0].draw.initiator, (600u << 16) | 4);
  check("ib16 base", parts[0].draw.dma_base, gpu_address(0x4A001000 + 6));
  check("ib16 size", parts[0].draw.dma_size, 600 | 0x40000000);
  check("ib16 offset", parts[0].index_offset, 5);

  // Indexed, 32 bit, swap 2: the size counts 16 bit words.
  ib.common = 0x80000000 | 0x40000000;
  ib.address = 0x0A000000;
  split_indexed(6, 0, 4, 70000, ib, parts);
  check("ib32 parts", parts.size(), 2);
  check("ib32 initiator", parts[0].draw.initiator, (65534u << 16) | 0x806);
  check("ib32 base", parts[0].draw.dma_base, gpu_address(0x0A000000 + 16));
  check("ib32 size", parts[0].draw.dma_size, (2u * 65534) | 0x80000000);
  check("ib32 base 2", parts[1].draw.dma_base, gpu_address(0x0A000000 + 4 * (4 + 65532)));

  // The GPU view: the low 29 bits, and 0x1000 more for addresses from 0xE0000000 on.
  check("gpu address low", gpu_address(0xA0001000), 0x00001000);
  check("gpu address below the top", gpu_address(0xDFF00000), 0x1FF00000);
  check("gpu address top", gpu_address(0xE0001000), 0x00002000);

  std::printf("draw call: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
