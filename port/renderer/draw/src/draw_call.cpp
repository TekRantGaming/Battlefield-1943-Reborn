// See draw_call.h. The rules are those of src/d3d/c1095/draw.cpp, without the packets and the predication records.
#include "draw_call.h"

namespace bf::render::draw {

// Read from the image at 820C3140, 8 bytes a type (VERIFIED, read with scripts/bflib.py Image on 23 Nov 2026).
const Split kSplitTable[kSplitTypes] = {
    {0, 0},  // 0 none
    {1, 0},  // 1 point list
    {2, 0},  // 2 line list
    {1, 1},  // 3 line strip
    {3, 0},  // 4 triangle list
    {1, 2},  // 5 triangle fan
    {1, 2},  // 6 triangle strip
    {0, 0},  // 7 triangle with w flags
    {3, 0},  // 8 rectangle list
    {0, 0},  // 9
    {0, 0},  // 10
    {0, 0},  // 11
    {0, 0},  // 12 line loop
    {4, 0},  // 13 quad list
};

namespace {

constexpr uint32_t kMaxPart = 65535;

// The size of the next part; false when the original would trap or never finish.
bool part_of(uint32_t type, uint32_t count, uint32_t& part, SplitFault& fault) {
  if (count <= kMaxPart) {
    part = count;
    return true;
  }
  if (type >= kSplitTypes) {  // the original reads past its table here
    fault = SplitFault::kPastTable;
    return false;
  }
  const uint32_t multiple = kSplitTable[type].multiple;
  if (multiple == 0) {
    fault = SplitFault::kTrap;
    return false;
  }
  part = ((kMaxPart / multiple) & ~1u) * multiple;
  return true;
}

template <class MakePart>
SplitFault split(uint32_t type, uint32_t first, uint32_t count, std::vector<DrawPart>& parts, MakePart make) {
  parts.clear();
  SplitFault fault = SplitFault::kNone;
  for (;;) {
    uint32_t part = 0;
    if (!part_of(type, count, part, fault)) {
      parts.clear();
      return fault;
    }
    parts.push_back(make(part, first));
    const uint32_t left = count - part;
    if (left == 0) return SplitFault::kNone;
    const uint32_t overlap = kSplitTable[type].overlap;
    count = overlap + left;
    first = (part - overlap) + first;
  }
}

}  // namespace

SplitFault split_vertices(uint32_t type, uint32_t start, uint32_t count, std::vector<DrawPart>& parts) {
  return split(type, start, count, parts, [&](uint32_t part, uint32_t first) {
    DrawPart p;
    p.index_offset = first;
    p.draw.initiator = (part << 16) | (type & 0x3F) | 0x80;  // auto index
    return p;
  });
}

SplitFault split_indexed(uint32_t type, uint32_t base_vertex, uint32_t start_index, uint32_t count,
                         const IndexBufferView& indices, std::vector<DrawPart>& parts) {
  return split(type, start_index, count, parts, [&](uint32_t part, uint32_t first) {
    DrawPart p;
    p.index_offset = base_vertex;
    const uint32_t swap = (indices.common << 1) & 0xC0000000u;
    p.draw.initiator = (part << 16) | (type & 0x3F);
    if (indices.common & 0x80000000u) {
      p.draw.initiator |= 0x800;
      p.draw.dma_base = gpu_address((first << 2) + indices.address);
      p.draw.dma_size = ((part << 1) & 0x00FFFFFEu) | swap;
    } else {
      p.draw.dma_base = gpu_address((first << 1) + indices.address);
      p.draw.dma_size = (part & 0x00FFFFFFu) | swap;
    }
    return p;
  });
}

}  // namespace bf::render::draw
