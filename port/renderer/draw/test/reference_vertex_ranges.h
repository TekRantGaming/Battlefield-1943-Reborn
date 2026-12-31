// The interface between the test of the vertex ranges (test_vertex_ranges.cpp, our side) and its reference
// (nxr_vertex_ranges.cc, built with the SDK's headers). Plain types only, so neither side sees the other's headers.
#pragma once
#include <cstdint>
#include <vector>

namespace ref {

struct VertexRanges {
  bool dropped = false;
  uint32_t invalid_constant = 0;
  std::vector<uint32_t> ranges;  // start, length, start, length
  uint32_t refused = 0;
};

// The vertex part of NativeXRenderer's DrawPath::DrawInternal on the SDK's RegisterFile and xe_gpu_vertex_fetch_t,
// with the bound rule of the SDK's SharedMemory::RequestRanges. `fetch`: the 192 fetch words.
bool vertex_ranges(const uint32_t bitmap[3], const uint32_t* fetch, bool allow_invalid, VertexRanges& out);

// The two words of vertex fetch constant `index` as the SDK's RegisterFile::GetVertexFetch reads them, and its type,
// address and size fields.
void vertex_fetch(const uint32_t* fetch, uint32_t index, uint32_t words[2], uint32_t& type, uint32_t& address,
                  uint32_t& size);

}  // namespace ref
