// The guest ranges of a draw's vertices (task T-0041, item 4 of docs/renderer-draw.md "What is left", the uploads of
// the vertex fetch ranges): what NativeXRenderer's DrawPath::DrawInternal (draw.cpp) asks its guest memory mirror for
// before a draw, and when it drops the draw.
//
// The vertex shader's analysis record (T-0169) names the vertex fetch constants it reads (vertex_fetch_bitmap,
// 96 bits). Vertex fetch constant k is words 2k and 2k + 1 of the fetch registers: texture fetch slot k / 3, words
// (k % 3) * 2 and the next (the SDK's RegisterFile::GetVertexFetch). Its first word holds the type (bits 0 and 1) and
// the address in dwords (bits 2 to 31); its second the endian (bits 0 and 1) and the size in dwords (bits 2 to 25).
//
// - A draw that reads a constant whose type is not kVertex (3) is dropped, as the SDK's command processors drop it,
//   unless the SDK's cvar gpu_allow_invalid_fetch_constants is on (NativeXRenderer runs with it off).
// - Each used constant of type kVertex, in order of its number, asks for the range at its address times 4, of its
//   size times 4 bytes. The address times 4 wraps at 32 bits, as the 30 bit field shifted in NativeXRenderer does.
// - The SDK's SharedMemory::RequestRanges takes a range only inside the 512 MiB of guest memory: a range of size 0 is
//   no range, and a range that starts after the end or runs past it is refused whole (DrawInternal asks for each
//   range alone and does not look at the answer, so only that range is lost).
//
// Not here: NativeXRenderer's D140, vertices read from memory a resolve wrote this frame (the resolve registry of
// item 5).
//
// Plain C++20 with the standard library. Nothing of ReXGlue, NativeXRenderer or DiligentCore.
#pragma once
#include <cstdint>
#include <vector>

#include "../../shaders/analysis.h"

namespace bf::render::draw {

constexpr uint32_t kGuestMemoryBytes = 512u << 20;  // the SDK's SharedMemory::kBufferSize

struct VertexRange {
  uint32_t start = 0;   // guest physical byte address
  uint32_t length = 0;  // bytes
  bool operator==(const VertexRange&) const = default;
};

struct VertexRanges {
  bool dropped = false;            // a used constant is not a vertex fetch: the draw is not drawn
  uint32_t invalid_constant = 0;   // when dropped: the first such constant (0 to 95)
  std::vector<VertexRange> ranges;  // in order of the constants, only the ones the guest memory takes
  uint32_t refused = 0;            // ranges of size other than 0 that lie outside the guest memory
};

// The vertex fetch constant `index` (0 to 95) of the 32 fetch slots, as two words.
inline void vertex_fetch_words(const uint32_t (&fetch)[32][6], uint32_t index, uint32_t& word0, uint32_t& word1) {
  const uint32_t slot = (index / 3) & 31, first = (index % 3) * 2;
  word0 = fetch[slot][first];
  word1 = fetch[slot][first + 1];
}

// The ranges of a draw whose vertex shader has the record `vertex`. False when the draw is dropped.
bool vertex_ranges(const bf_shaders::ShaderAnalysis& vertex, const uint32_t (&fetch)[32][6], bool allow_invalid,
                   VertexRanges& out);

}  // namespace bf::render::draw
