// See primitives.h. The rules are the SDK's PrimitiveProcessor::Process (read there, written here again without
// its cache, its SIMD paths and its memory watches).
#include "primitives.h"

#include <cstring>

namespace bf::render::draw {
namespace {

constexpr uint32_t kIndexMask = 0x00FFFFFFu;  // the GPU uses 24 bits of a vertex index

uint32_t swap(uint32_t v, Endian endian) {
  switch (endian) {
    case Endian::k8in16:
      return ((v << 8) & 0xFF00FF00u) | ((v >> 8) & 0x00FF00FFu);
    case Endian::k8in32:
      return __builtin_bswap32(v);
    case Endian::k16in32:
      return (v >> 16) | (v << 16);
    default:
      return v;
  }
}

template <class T>
T load(const uint8_t* p) {
  T v;
  std::memcpy(&v, p, sizeof(v));
  return v;
}

template <class T>
void put(uint8_t* p, T v) {
  std::memcpy(p, &v, sizeof(v));
}

// A run of guest indices between reset indices, and how many host indices it becomes.
struct Range {
  uint32_t first, count, host_count;
};

uint32_t host_count_of(Primitive type, uint32_t n) {
  switch (type) {
    case Primitive::kTriangleFan:
      return Primitives::fan_list_count(n);
    case Primitive::kLineLoop:
      return Primitives::loop_strip_count(n);
    default:
      return Primitives::quad_list_count(n);
  }
}

// Reads guest index i as the host reads guest memory: the raw word, still in guest byte order.
struct Source {
  const uint8_t* at;
  bool wide;
  uint32_t operator[](uint32_t i) const { return wide ? load<uint32_t>(at + 4 * i) : load<uint16_t>(at + 2 * i); }
};

// The runs between reset indices. Runs that give no host index are left out.
uint32_t split(const Source& in, uint32_t count, Primitive type, bool reset, uint32_t reset_value, uint32_t mask,
               std::vector<Range>& ranges) {
  ranges.clear();
  if (!reset) {
    const uint32_t host = host_count_of(type, count);
    ranges.push_back({0, count, host});
    return host;
  }
  bool used = false;
  for (uint32_t i = 0; i < count && !used; ++i) used = (in[i] & mask) == reset_value;
  if (!used) {
    const uint32_t host = host_count_of(type, count);
    ranges.push_back({0, count, host});
    return host;
  }
  uint32_t total = 0, at = 0;
  for (;;) {
    const uint32_t first = at;
    while (at < count && (in[at] & mask) != reset_value) ++at;
    const uint32_t host = host_count_of(type, at - first);
    if (host) {
      ranges.push_back({first, at - first, host});
      total += host;
    }
    if (at >= count) break;
    ++at;
  }
  return total;
}

// Writes the converted indices of every run. `transform` is applied to each guest index.
template <class Transform>
void convert(uint8_t* out, bool wide_out, const Source& in, Primitive type, const std::vector<Range>& ranges,
             Transform transform) {
  auto write = [&](uint32_t i, uint32_t v) {
    if (wide_out) {
      put<uint32_t>(out + 4 * i, v);
    } else {
      put<uint16_t>(out + 2 * i, uint16_t(v));
    }
  };
  uint32_t w = 0;
  for (const Range& r : ranges) {
    auto get = [&](uint32_t i) { return transform(in[r.first + i]); };
    switch (type) {
      case Primitive::kTriangleFan: {
        if (r.count <= 2) break;
        const uint32_t first = get(0);
        uint32_t previous = get(1);
        uint32_t o = w;
        for (uint32_t i = 2; i < r.count; ++i) {
          const uint32_t current = get(i);
          write(o++, previous);
          write(o++, current);
          write(o++, first);
          previous = current;
        }
        break;
      }
      case Primitive::kLineLoop: {
        if (r.count <= 1) break;
        const uint32_t first = get(0);
        write(w, first);
        for (uint32_t i = 1; i < r.count; ++i) write(w + i, get(i));
        write(w + r.count, first);
        break;
      }
      default: {  // quad list
        uint32_t o = w;
        for (uint32_t q = 0; q < r.count / 4; ++q) {
          const uint32_t a = get(4 * q), b = get(4 * q + 1), c = get(4 * q + 2), d = get(4 * q + 3);
          write(o++, a);
          write(o++, b);
          write(o++, c);
          write(o++, a);
          write(o++, c);
          write(o++, d);
        }
        break;
      }
    }
    w += r.host_count;
  }
}

bool refuse(Refusal* out, Refusal why) {
  if (out) *out = why;
  return false;
}

}  // namespace

const char* refusal_name(Refusal refusal) {
  switch (refusal) {
    case Refusal::kNone: return "none";
    case Refusal::kTessellationMode: return "tessellation mode";
    case Refusal::kPrimitiveType: return "primitive type";
    case Refusal::kIndexSource: return "index source";
    case Refusal::kOutOfMemory: return "index buffer outside physical memory";
    case Refusal::kAdaptiveNoIndices: return "adaptive tessellation without indices";
    case Refusal::kAdaptive16Bit: return "adaptive tessellation with 16 bit indices";
  }
  return "?";
}

Primitives::Primitives(const Capabilities& capabilities) : caps_(capabilities) {
  // The layout of the SDK's built in buffer: strips of two triangles (32 bit), then fans as lists and quads as
  // lists (16 bit), each part only when used.
  const bool points = !caps_.point_sprites, rects = !caps_.rectangle_lists;
  uint32_t strips = 0;
  if (points) strips = 0xFFFF;
  if (rects && strips < 0xFFFF / 3) strips = 0xFFFF / 3;
  uint32_t size = 0;
  if (strips) {
    strips_offset_ = size;
    size += 4 * two_triangle_strip_count(strips);
  }
  if (!caps_.triangle_fans) {
    fans_offset_ = size;
    size += 2 * fan_list_count(0xFFFF);
  }
  if (!caps_.quad_lists) {
    quads_offset_ = size;
    size += 2 * quad_list_count(0xFFFF);
  }
  builtin_.assign(size, 0);
  if (strips_offset_ != UINT32_MAX) {
    uint8_t* p = builtin_.data() + strips_offset_;
    for (uint32_t i = 0; i < strips; ++i) {
      if (i) put<uint32_t>(p, UINT32_MAX), p += 4;
      for (uint32_t j = 0; j < 4; ++j) put<uint32_t>(p, (i << 2) + j), p += 4;
    }
  }
  if (fans_offset_ != UINT32_MAX) {
    uint8_t* p = builtin_.data() + fans_offset_;
    for (uint32_t i = 2; i < 0xFFFF; ++i) {
      put<uint16_t>(p, uint16_t(i - 1)), p += 2;
      put<uint16_t>(p, uint16_t(i)), p += 2;
      put<uint16_t>(p, 0), p += 2;
    }
  }
  if (quads_offset_ != UINT32_MAX) {
    uint8_t* p = builtin_.data() + quads_offset_;
    for (uint32_t i = 0; i < 0xFFFF / 4; ++i) {
      const uint16_t q = uint16_t(i * 4);
      const uint16_t list[6] = {q, uint16_t(q + 1), uint16_t(q + 2), q, uint16_t(q + 2), uint16_t(q + 3)};
      for (uint16_t v : list) put<uint16_t>(p, v), p += 2;
    }
  }
}

uint8_t* Primitives::reserve(IndexFormat format, uint32_t count, uint32_t& offset) {
  const uint32_t size = (format == IndexFormat::k16 ? 2 : 4) * count;
  offset = (uint32_t(converted_.size()) + 3) & ~3u;
  converted_.resize(offset + size);
  return converted_.data() + offset;
}

namespace {

// Patches and tessellated types: the draw's major mode or type is explicit, and the output path tessellates.
bool tessellates(const GuestDraw& draw) {
  const uint32_t major_mode = (draw.initiator >> 8) & 3;
  const bool explicit_mode = major_mode != 0 || (draw.initiator & 0x3F) >= uint32_t(Primitive::kExplicitStart);
  return explicit_mode && (draw.output_path & 3) == 1;
}

}  // namespace

bool Primitives::host_kind(const GuestDraw& draw, Primitive& host_type, VertexShaderType& vs, Refusal* refusal) const {
  if (refusal) *refusal = Refusal::kNone;
  const Primitive guest_type = Primitive(draw.initiator & 0x3F);
  const Tessellation tessellation = Tessellation(draw.hos_control & 3);
  host_type = guest_type;
  vs = VertexShaderType::kVertex;
  if (tessellates(draw)) {
    bool found = true;
    const bool modes = tessellation == Tessellation::kDiscrete || tessellation == Tessellation::kContinuous;
    switch (guest_type) {
      case Primitive::kTriangleList:
        found = modes;
        vs = VertexShaderType::kTriangleDomainControlPointIndexed;
        break;
      case Primitive::kQuadList:
        found = modes;
        vs = VertexShaderType::kQuadDomainControlPointIndexed;
        break;
      case Primitive::kTrianglePatch:
        vs = VertexShaderType::kTriangleDomainPatchIndexed;
        break;
      case Primitive::kQuadPatch:
        vs = VertexShaderType::kQuadDomainPatchIndexed;
        break;
      default:
        found = false;
        break;
    }
    if (!found) return refuse(refusal, Refusal::kTessellationMode);
  } else {
    switch (guest_type) {
      case Primitive::kPointList:
        if (!caps_.point_sprites) {
          host_type = Primitive::kTriangleStrip;
          vs = VertexShaderType::kPointListAsTriangleStrip;
        }
        break;
      case Primitive::kLineList:
      case Primitive::kLineStrip:
      case Primitive::kTriangleList:
      case Primitive::kTriangleStrip:
        break;
      case Primitive::kRectangleList:
        if (!caps_.rectangle_lists) {
          host_type = Primitive::kTriangleStrip;
          vs = VertexShaderType::kRectangleListAsTriangleStrip;
        }
        break;
      case Primitive::kTriangleFan:
        if (!caps_.triangle_fans) host_type = Primitive::kTriangleList;
        break;
      case Primitive::kLineLoop:
        if (!caps_.line_loops) host_type = Primitive::kLineStrip;
        break;
      case Primitive::kQuadList:
        if (!caps_.quad_lists) host_type = Primitive::kTriangleList;
        break;
      default:
        return refuse(refusal, Refusal::kPrimitiveType);
    }
  }
  return true;
}

bool Primitives::process(const GuestDraw& draw, const uint8_t* physical, HostDraw& out, Refusal* refusal) {
  Primitive host_type;
  VertexShaderType vs;
  if (!host_kind(draw, host_type, vs, refusal)) return false;
  const Primitive guest_type = Primitive(draw.initiator & 0x3F);
  const uint32_t source_select = (draw.initiator >> 6) & 3;  // 0 DMA, 1 immediate, 2 auto
  const IndexFormat guest_format = IndexFormat((draw.initiator >> 11) & 1);
  uint32_t guest_count = draw.initiator >> 16;
  const bool tessellated = tessellates(draw);
  const Tessellation tessellation = Tessellation(draw.hos_control & 3);
  const bool is_dma = source_select == 0, is_auto = source_select == 2;

  const uint32_t dma_words = draw.dma_size & 0x00FFFFFF;
  if (is_dma && guest_count > dma_words) guest_count = dma_words;  // the SDK draws what the buffer holds

  // 32 bit swap modes on 16 bit indices: no swap, and 8 in 32 taken as 8 in 16 (the SDK's choice).
  Endian guest_endian = Endian(draw.dma_size >> 30);
  if (guest_format == IndexFormat::k16 && guest_endian != Endian::kNone && guest_endian != Endian::k8in16) {
    guest_endian = guest_endian == Endian::k8in32 ? Endian::k8in16 : Endian::kNone;
  }
  const uint32_t size_log2 = guest_format == IndexFormat::k16 ? 1 : 2;
  auto guest_range = [&](uint32_t& base, uint32_t& bytes) {
    base = draw.dma_base & ~((1u << size_log2) - 1);
    bytes = guest_count << size_log2;
    return !(base > kPhysicalBytes || kPhysicalBytes - base < bytes);
  };

  uint32_t line_loop_closing_index = 0, guest_base = 0, guest_bytes = 0;
  HostDraw r;
  r.host_count = guest_count;
  r.reset = false;
  r.offset = UINT32_MAX;

  if (vs == VertexShaderType::kPointListAsTriangleStrip || vs == VertexShaderType::kRectangleListAsTriangleStrip) {
    uint32_t primitives = guest_count;
    if (vs == VertexShaderType::kRectangleListAsTriangleStrip) primitives /= 3;
    r.host_count = two_triangle_strip_count(primitives);
    r.format = IndexFormat::k32;
    r.reset = true;
    r.offset = strips_offset_;
    if (is_auto) {
      r.source = IndexSource::kBuiltinForAuto;
      r.shader_endian = Endian::kNone;
    } else {
      if (!is_dma) return refuse(refusal, Refusal::kIndexSource);
      r.source = IndexSource::kBuiltinForGuest;
      r.shader_endian = guest_endian;
      if (!guest_range(guest_base, guest_bytes)) return refuse(refusal, Refusal::kOutOfMemory);
    }
  } else if (is_auto) {
    if (tessellated && tessellation == Tessellation::kAdaptive) return refuse(refusal, Refusal::kAdaptiveNoIndices);
    r.format = IndexFormat::k16;
    r.shader_endian = Endian::kNone;
    r.source = IndexSource::kNone;
    if (host_type != guest_type) {
      switch (guest_type) {
        case Primitive::kTriangleFan:
          r.host_count = fan_list_count(r.host_count);
          r.source = IndexSource::kBuiltinForAuto;
          r.offset = fans_offset_;
          break;
        case Primitive::kLineLoop:
          r.host_count = loop_strip_count(r.host_count);
          if (r.host_count) line_loop_closing_index = r.host_count - 1;
          break;
        case Primitive::kQuadList:
          r.host_count = quad_list_count(r.host_count);
          r.source = IndexSource::kBuiltinForAuto;
          r.offset = quads_offset_;
          break;
        default:
          return refuse(refusal, Refusal::kPrimitiveType);
      }
    }
  } else {
    if (!is_dma) return refuse(refusal, Refusal::kIndexSource);
    bool reset = false;
    uint32_t reset_value = 0;  // in guest byte order, as the raw words are read
    if (tessellated && tessellation == Tessellation::kAdaptive) {
      if (guest_format != IndexFormat::k32) return refuse(refusal, Refusal::kAdaptive16Bit);
    } else if (draw.mode_control & (1u << 21)) {
      switch (guest_type) {
        case Primitive::kLineStrip:
        case Primitive::kTriangleFan:
        case Primitive::kTriangleStrip:
        case Primitive::kLineLoop:
        case Primitive::kQuadStrip:
        case Primitive::kPolygon:
        case Primitive::k2DLineStrip:
        case Primitive::k2DTriStrip:
          reset_value = swap(draw.reset_index & 0x00FFFFFF, guest_endian);
          reset = guest_format == IndexFormat::k16 ? reset_value <= 0xFFFF : true;
          break;
        default:
          break;
      }
    }
    if (!guest_range(guest_base, guest_bytes)) return refuse(refusal, Refusal::kOutOfMemory);
    r.format = guest_format;
    r.shader_endian = guest_endian;
    const bool wide = guest_format == IndexFormat::k32;
    const uint32_t mask = wide ? swap(kIndexMask, guest_endian) : 0xFFFF;
    const Source in{physical + (guest_base & 0x1FFFFFFF), wide};

    if (host_type != guest_type) {
      // Fans, loops and quads: converted, reset runs split apart.
      r.source = IndexSource::kConverted;
      r.reset = false;
      std::vector<Range> ranges;
      r.host_count = split(in, guest_count, guest_type, reset, reset_value, mask, ranges);
      uint8_t* to = reserve(guest_format, r.host_count, r.offset);
      if (!wide || caps_.full_32bit_indices) {
        convert(to, wide, in, guest_type, ranges, [](uint32_t v) { return v; });
      } else {
        const Endian e = guest_endian;
        convert(to, true, in, guest_type, ranges, [e](uint32_t v) { return swap(v, e) & kIndexMask; });
        r.shader_endian = Endian::kNone;
      }
    } else {
      r.host_count = guest_count;
      r.source = IndexSource::kGuest;
      r.reset = reset;
      if (reset && !wide) {
        if (reset_value != 0xFFFF) {
          bool used = false, ffff = false;
          for (uint32_t i = 0; i < guest_count; ++i) {
            const uint32_t v = in[i];
            used |= v == reset_value;
            ffff |= v == 0xFFFF;
          }
          if (used) {
            // The host's reset value is all ones, so the guest's reset index is replaced. When 0xFFFF is a real
            // vertex there, the copy is 32 bit.
            r.source = IndexSource::kConverted;
            r.format = ffff ? IndexFormat::k32 : IndexFormat::k16;
            uint8_t* to = reserve(r.format, guest_count, r.offset);
            for (uint32_t i = 0; i < guest_count; ++i) {
              const uint32_t v = in[i];
              if (ffff) {
                put<uint32_t>(to + 4 * i, v != reset_value ? v : UINT32_MAX);
              } else {
                put<uint16_t>(to + 2 * i, uint16_t(v != reset_value ? v : 0xFFFF));
              }
            }
          }
        }
      } else if (reset) {
        bool used = false;
        for (uint32_t i = 0; i < guest_count && !used; ++i) used = (in[i] & mask) == reset_value;
        if (used) {
          r.source = IndexSource::kConverted;
          uint8_t* to = reserve(IndexFormat::k32, guest_count, r.offset);
          const Endian host_swap =
              caps_.full_32bit_indices || guest_endian == Endian::kNone ? Endian::kNone : guest_endian;
          for (uint32_t i = 0; i < guest_count; ++i) {
            const uint32_t v = in[i] & mask;
            put<uint32_t>(to + 4 * i, v != reset_value ? swap(v, host_swap) : UINT32_MAX);
          }
          r.shader_endian = caps_.full_32bit_indices ? guest_endian : Endian::kNone;
        }
      }
      if (r.source == IndexSource::kGuest && wide && !caps_.full_32bit_indices && vs != VertexShaderType::kVertex) {
        // Without full 32 bit indices, a domain shader cannot mask the guest's indices itself.
        uint8_t* to = reserve(IndexFormat::k32, guest_count, r.offset);
        for (uint32_t i = 0; i < guest_count; ++i) put<uint32_t>(to + 4 * i, swap(in[i], guest_endian) & kIndexMask);
        r.source = IndexSource::kConverted;
        r.shader_endian = Endian::kNone;
      }
    }
  }

  r.guest_type = guest_type;
  r.host_type = host_type;
  r.vertex_shader = vs;
  r.tessellation = tessellation;
  r.guest_count = guest_count;
  r.line_loop_closing_index = line_loop_closing_index;
  r.guest_base = guest_base;
  r.guest_bytes = guest_bytes;
  out = r;
  return true;
}

}  // namespace bf::render::draw
