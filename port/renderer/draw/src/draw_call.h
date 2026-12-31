// From a draw call of the game to the guest draws the host draws (task T-0041, point 1).
//
// The library's DrawVertices 8217F868 and DrawIndexedVertices 8217FC58 (decompiled and verified in
// src/d3d/c1095/draw.cpp) send one draw packet for each part of at most 65535 vertices or indices. A longer draw
// is split by the primitive table at 820C3140: each part is an even number of the type's step, and the next part
// starts `overlap` vertices back. The host draws the same parts, so that the frame log counts the same draws as
// NativeXRenderer and the same primitives come out, oddities included (a fan of more than 65535 vertices loses its
// centre after the first part; a line loop of more than 65535 traps, as the original's twllei).
#pragma once
#include <cstdint>
#include <vector>

#include "primitives.h"

namespace bf::render::draw {

// One part as the library sends it: the registers the packet carries.
struct DrawPart {
  GuestDraw draw;           // initiator, dma_base and dma_size are set; the caller adds the state registers
  uint32_t index_offset = 0;  // VGT_INDX_OFFSET: added to every index (the start vertex, or the base vertex)
};

// The primitive table at 820C3140, as the image holds it: for types 0 to 13, the step a part is made of and how
// many vertices two parts share.
struct Split {
  uint32_t multiple, overlap;
};
constexpr uint32_t kSplitTypes = 14;
extern const Split kSplitTable[kSplitTypes];

// Why the parts could not be made: the original traps (a step of 0, its twllei) or reads past its table (a type
// above 13). The host draws nothing then.
enum class SplitFault : uint32_t { kNone = 0, kTrap, kPastTable };

// The index buffer as a draw reads it from the bound IndexBuffer object.
struct IndexBufferView {
  uint32_t common = 0;   // +0: bit 31 means 32 bit indices; bits 29 and 30 are the swap mode
  uint32_t address = 0;  // +24: the indices' guest address

  static constexpr uint32_t kCommon = 0, kAddress = 24;
};

// The GPU's view of a physical address, as the library writes it into a packet.
constexpr uint32_t gpu_address(uint32_t address) {
  return ((((address >> 20) & 0xFFF) + 512) & 0x1000) + (address & 0x1FFFFFFF);
}

// DrawVertices: `count` vertices from `start`. `type` is the argument as given (its low 6 bits are the type).
SplitFault split_vertices(uint32_t type, uint32_t start, uint32_t count, std::vector<DrawPart>& parts);
// DrawIndexedVertices: `count` indices of `indices` from `start_index`, with `base_vertex` added.
SplitFault split_indexed(uint32_t type, uint32_t base_vertex, uint32_t start_index, uint32_t count,
                         const IndexBufferView& indices, std::vector<DrawPart>& parts);

}  // namespace bf::render::draw
