// The reference side of the test of the vertex ranges (task T-0041). Built only by run.py, with the SDK's headers in
// local/, which the compile check cannot reach; so a .cc file and not a .cpp.
//
// The fetch words go into the SDK's own RegisterFile and are read back with its GetVertexFetch, as the SDK's
// xe_gpu_vertex_fetch_t. The loops are NativeXRenderer's DrawInternal ("Vertex data: every vertex fetch constant the
// vertex shader uses", draw.cpp), written again here from reading, with `fetch.address << 2` and `fetch.size << 2`
// as it writes them. Each range then goes through the bound rule of the SDK's SharedMemory::RequestRanges
// (shared_memory.cpp: a range of size 0 is no range; a start after kBufferSize, or a length past it, refuses it),
// with the SDK's own kBufferSize.
#include "reference_vertex_ranges.h"

#include <cstring>

#include <rex/graphics/register_file.h>
#include <rex/graphics/registers.h>
#include <rex/graphics/shared_memory.h>
#include <rex/graphics/xenos.h>

namespace rex::graphics {
RegisterFile::RegisterFile() { std::memset(values, 0, sizeof(values)); }
}  // namespace rex::graphics

namespace ref {

namespace rg = rex::graphics;
namespace xenos = rex::graphics::xenos;

namespace {

bool bit_scan_forward(uint32_t v, uint32_t* out) {
  if (!v) return false;
  *out = uint32_t(__builtin_ctz(v));
  return true;
}

// SharedMemory::RequestRanges for one range: false when it refuses it.
bool request_range(uint32_t start, uint32_t length, VertexRanges& out) {
  if (!length) return true;
  if (start > rg::SharedMemory::kBufferSize || (rg::SharedMemory::kBufferSize - start) < length) {
    ++out.refused;
    return false;
  }
  out.ranges.push_back(start);
  out.ranges.push_back(length);
  return true;
}

rg::RegisterFile* registers(const uint32_t* fetch) {
  static rg::RegisterFile* regs = new rg::RegisterFile();
  std::memcpy(&regs->values[rg::XE_GPU_REG_SHADER_CONSTANT_FETCH_00_0], fetch, 192 * sizeof(uint32_t));
  return regs;
}

}  // namespace

bool vertex_ranges(const uint32_t bitmap[3], const uint32_t* fetch, bool allow_invalid, VertexRanges& out) {
  out = VertexRanges();
  const rg::RegisterFile& regs = *registers(fetch);
  for (uint32_t i = 0; !allow_invalid && i < 3; ++i) {
    uint32_t bits = bitmap[i];
    uint32_t bit;
    while (bit_scan_forward(bits, &bit)) {
      bits &= ~(1u << bit);
      if (regs.GetVertexFetch(i * 32 + bit).type != xenos::FetchConstantType::kVertex) {
        out.dropped = true;
        out.invalid_constant = i * 32 + bit;
        return false;
      }
    }
  }
  for (uint32_t i = 0; i < 3; ++i) {
    uint32_t bits = bitmap[i];
    uint32_t bit;
    while (bit_scan_forward(bits, &bit)) {
      bits &= ~(1u << bit);
      xenos::xe_gpu_vertex_fetch_t fetch = regs.GetVertexFetch(i * 32 + bit);
      if (fetch.type != xenos::FetchConstantType::kVertex) continue;
      request_range(fetch.address << 2, fetch.size << 2, out);
    }
  }
  return true;
}

void vertex_fetch(const uint32_t* fetch, uint32_t index, uint32_t words[2], uint32_t& type, uint32_t& address,
                  uint32_t& size) {
  const rg::RegisterFile& regs = *registers(fetch);
  const xenos::xe_gpu_vertex_fetch_t f = regs.GetVertexFetch(index);
  words[0] = f.dword_0;
  words[1] = f.dword_1;
  type = uint32_t(f.type);
  address = f.address;
  size = f.size;
}

}  // namespace ref
