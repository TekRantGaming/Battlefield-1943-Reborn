// Vertices a resolve wrote (task T-0041): NativeXRenderer's D140 (vertex_resolves.h).
#include "vertex_resolves.h"

#include <algorithm>
#include <cstring>

namespace bf::render::draw {

uint32_t vertex_resolve_words(uint32_t guest_format) {
  switch (guest_format) {
    case 36: return 1;  // k_32_FLOAT
    case 37: return 2;  // k_32_32_FLOAT
    case 38: return 4;  // k_32_32_32_32_FLOAT
    default: return 0;
  }
}

int32_t tiled_offset_2d(int32_t x, int32_t y, uint32_t pitch, int32_t bpb_log2) {
  const int32_t p = int32_t((pitch + 31u) & ~31u);
  const int32_t macro = ((x >> 5) + (y >> 5) * (p >> 5)) << (bpb_log2 + 7);
  const int32_t micro = ((x & 7) + ((y & 0xE) << 2)) << bpb_log2;
  const int32_t offset = macro + ((micro & ~0xF) << 1) + (micro & 0xF) + ((y & 1) << 4);
  return ((offset & ~0x1FF) << 3) + ((y & 16) << 7) + ((offset & 0x1C0) << 2) +
         (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) + (offset & 0x3F);
}

namespace {

// kMirrorWriteShader's Swap: the endianness of the fetch constant (dword 1 bits 6 and 7).
uint32_t swap_word(uint32_t v, uint32_t endian) {
  if (endian == 1) return ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
  if (endian == 2) return (v << 24) | ((v & 0xFF00u) << 8) | ((v >> 8) & 0xFF00u) | (v >> 24);
  if (endian == 3) return (v << 16) | (v >> 16);
  return v;
}

}  // namespace

namespace {

uint64_t texel_offset(const ResolvedTexture::GuestLayout& l, uint32_t words, uint32_t x, uint32_t y) {
  const uint32_t pitch = l.pitch ? l.pitch : l.width;
  const int32_t bpb_log2 = words == 1 ? 2 : words == 2 ? 3 : 4;
  return l.tiled ? uint64_t(uint32_t(tiled_offset_2d(int32_t(x), int32_t(y), pitch, bpb_log2)))
                 : (uint64_t(y) * pitch + x) * words * 4u;
}

}  // namespace

uint32_t vertex_resolve_bytes(const ResolvedTexture::GuestLayout& l) {
  const uint32_t words = vertex_resolve_words(l.guest_format);
  if (!words || !l.valid || !l.width || !l.height) return 0;
  uint64_t reach = 0;
  for (uint32_t y = 0; y < l.height; ++y) {
    for (uint32_t x = 0; x < l.width; ++x) reach = std::max<uint64_t>(reach, texel_offset(l, words, x, y) + words * 4u);
  }
  return reach > (64u << 20) ? 0 : uint32_t(reach);  // no such vertex buffer: a layout read wrong
}

uint32_t lay_out_vertex_resolve(const ResolvedTexture::GuestLayout& l, const uint8_t* host, uint32_t host_width,
                                uint32_t host_height, std::vector<uint8_t>& out) {
  const uint32_t words = vertex_resolve_words(l.guest_format);
  if (!words || !l.valid || !l.width || !l.height || !host) return 0;
  const uint32_t reach = vertex_resolve_bytes(l);
  if (!reach) return 0;
  auto offset_of = [&](uint32_t x, uint32_t y) { return texel_offset(l, words, x, y); };
  if (out.size() < reach) out.resize(size_t(reach), 0);
  for (uint32_t y = 0; y < l.height; ++y) {
    // The middle of the guest texel's host texels, as the shader takes it: in floats, rounded toward zero.
    const int32_t hy = int32_t((float(y) + 0.5f) * l.scale_y);
    for (uint32_t x = 0; x < l.width; ++x) {
      const int32_t hx = int32_t((float(x) + 0.5f) * l.scale_x);
      uint32_t texel[4] = {};
      if (hx >= 0 && hy >= 0 && uint32_t(hx) < host_width && uint32_t(hy) < host_height) {
        std::memcpy(texel, host + (size_t(hy) * host_width + size_t(hx)) * words * 4u, words * 4u);
      }
      uint8_t* to = out.data() + offset_of(x, y);
      for (uint32_t w = 0; w < words; ++w) {
        const uint32_t v = swap_word(texel[w], l.endian);
        // Guest memory as the host holds it: the word's bytes in the order the host stores a uint32_t.
        std::memcpy(to + 4u * w, &v, 4);
      }
    }
  }
  return reach;
}

uint32_t VertexResolves::reach(const ResolvedTexture::GuestLayout& l) {
  if (!l.valid) return 0;
  for (const Reach& r : reaches_) {
    if (r.format == l.guest_format && r.width == l.width && r.height == l.height && r.pitch == l.pitch &&
        r.tiled == l.tiled) {
      return r.bytes;
    }
  }
  if (reaches_.size() >= 64) reaches_.clear();
  reaches_.push_back({l.guest_format, l.width, l.height, l.pitch, vertex_resolve_bytes(l), l.tiled});
  return reaches_.back().bytes;
}

void VertexResolves::note_ranges(ResolvedTextures& resolved, const std::vector<VertexRange>& ranges,
                                 std::vector<ResolvedTexture*>* first) {
  for (const VertexRange& range : ranges) {
    ResolvedTexture* t = resolved.vertex_source(range.start, range.length);
    if (t && !t->vertex_data) {
      t->vertex_data = true;
      ++stats_.marked;
      if (first) first->push_back(t);
    }
  }
}

void VertexResolves::wrote(const ResolvedTexture& texture, uint32_t begin, uint32_t end) {
  if (end <= begin) return;
  // A span of the same texture is replaced by the newer one.
  spans_.erase(std::remove_if(spans_.begin(), spans_.end(),
                              [&](const Span& s) { return s.address == texture.address; }),
               spans_.end());
  spans_.push_back({begin, end, texture.address, texture.last_resolve});
  ++stats_.written;
}

void VertexResolves::keep_written(ResolvedTextures& resolved, std::vector<resources::Range>& parts) {
  if (spans_.empty() || parts.empty()) return;
  // The spans whose texture is still the vertex source there, resolved by the write that made the span.
  spans_.erase(std::remove_if(spans_.begin(), spans_.end(),
                              [&](const Span& s) {
                                const ResolvedTexture* t = resolved.vertex_source(s.begin, s.end - s.begin);
                                return !t || t->address != s.address || t->last_resolve != s.last_resolve;
                              }),
               spans_.end());
  for (const Span& s : spans_) {
    std::vector<resources::Range> out;
    out.reserve(parts.size() + 1);
    for (const resources::Range& p : parts) {
      if (p.end <= s.begin || p.begin >= s.end) {
        out.push_back(p);
        continue;
      }
      ++stats_.kept;
      if (p.begin < s.begin) out.push_back({p.begin, s.begin});
      if (p.end > s.end) out.push_back({s.end, p.end});
    }
    parts.swap(out);
  }
}

}  // namespace bf::render::draw
