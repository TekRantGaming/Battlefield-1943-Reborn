#include "vertex_ranges.h"

#include <bit>

namespace bf::render::draw {

namespace {

constexpr uint32_t kTypeVertex = 3;  // xenos::FetchConstantType::kVertex

}  // namespace

bool vertex_ranges(const bf_shaders::ShaderAnalysis& vertex, const uint32_t (&fetch)[32][6], bool allow_invalid,
                   VertexRanges& out) {
  out.dropped = false;
  out.invalid_constant = 0;
  out.ranges.clear();
  out.refused = 0;
  // DrawInternal checks every used constant first and asks for the ranges then; a draw that is dropped has none.
  for (uint32_t block = 0; block < 3; ++block) {
    for (uint32_t left = vertex.vertex_fetch_bitmap[block]; left; left &= left - 1) {
      const uint32_t index = 32 * block + uint32_t(std::countr_zero(left));
      uint32_t word0, word1;
      vertex_fetch_words(fetch, index, word0, word1);
      if ((word0 & 3) != kTypeVertex) {
        if (allow_invalid) continue;
        out.dropped = true;
        out.invalid_constant = index;
        out.ranges.clear();
        out.refused = 0;
        return false;
      }
      // The address in dwords times 4, wrapped at 32 bits; the size in dwords (24 bits) times 4.
      const uint32_t start = word0 & ~3u;
      const uint32_t length = ((word1 >> 2) & 0xFFFFFFu) << 2;
      if (!length) continue;
      if (start > kGuestMemoryBytes || kGuestMemoryBytes - start < length) {
        ++out.refused;
        continue;
      }
      out.ranges.push_back({start, length});
    }
  }
  return true;
}

}  // namespace bf::render::draw
