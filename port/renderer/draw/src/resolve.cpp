// What a Resolve does on the host (task T-0041, point 3). resolve.h has the rules; the original is
// src/d3d/c1086/resolve.cpp (821685D0), and the size of a level is that of src/d3d/c1089 (82170CD0, 82171530).
#include "resolve.h"

#include <cstring>

#include "draw_call.h"

namespace bf::render::draw {

namespace {

constexpr uint32_t kSourceDepth = 4;

// srw as the original's helpers write it: a shift by 32 or more (bit 5 of the amount) gives 0, the other bits of
// the amount above 31 are dropped.
uint32_t shift_right(uint32_t value, uint32_t amount) { return (amount & 0x20) ? 0u : value >> (amount & 31); }

// The side of a mip level, never under 1.
uint32_t level_side(uint32_t size, uint32_t level) {
  const uint32_t side = shift_right(size, level);
  return side > 1 ? side : 1;
}

// The formats under 8 bits a texel, whose bytes a texel are 0 in the library's format table at 820C3260 (the 1 bit
// formats, DXT1, DXT3A, DXT5A and CTX1, and their AS_ forms). Hardware facts; the test checks them against the
// table in the image.
bool under_a_byte(uint32_t format) {
  switch (format) {
    case 0:   // 1_REVERSE
    case 1:   // 1
    case 18:  // DXT1
    case 51:  // DXT1_AS_16_16_16_16
    case 58:  // DXT3A
    case 59:  // DXT5A
    case 60:  // CTX1
    case 61:  // DXT3A_AS_1_1_1_1
      return true;
    default:
      return false;
  }
}

// The formats the copy writes as floats (number type 7).
bool copy_is_float(uint32_t format) {
  return format == 30 || format == 31 || format == 32 || format == 36 || format == 37 || format == 38 ||
         format == 57 || format == 63;
}

bool tiling_active(const ResolveDevice& device) {
  if (device.flags_10940 & 0x10) return true;
  if (!(device.flags_10940 & 0x20)) return false;
  for (uint32_t i = 0; i < 5; ++i) {
    if (device.tiling_surfaces[i] != device.surfaces[i].address && device.surfaces[i].bound()) return false;
  }
  return true;
}

}  // namespace

uint32_t resolve_copy_format(uint32_t format) {
  switch (format) {
    case 54: return 7;
    case 55: return 16;
    case 56: return 17;
    case 27: return 30;
    case 28: return 31;
    case 29: return 32;
    case 22:
    case 23: return 6;
    default: return format;
  }
}

ResolvePlan plan_resolve(const ResolveDevice& device, const ResolveCall& call) {
  ResolvePlan plan;
  uint32_t flags = call.flags;
  const uint32_t source = flags & 7;
  plan.source = source;

  // The sample bits, from the source surface's multisample type when none are given.
  if ((flags & 0x70) == 0) {
    if (source > kSourceDepth || !device.surfaces[source].bound()) {
      plan.fault = ResolveFault::kNoSurface;
      return plan;
    }
    const uint32_t multisample = device.surfaces[source].multisample & 3u;
    flags |= multisample == 0 ? 0x10u : (multisample == 1 ? 0x50u : 0x70u);
  }

  // The destination's size, and the level's when a level or slice is given.
  const uint32_t* fetch = call.destination.fetch;
  const uint32_t word0 = fetch[0], word1 = fetch[1], size = fetch[2], word3 = fetch[3], word5 = fetch[5];
  const uint32_t dimension = (word5 >> 9) & 3;
  const uint32_t extra = ((word3 >> 30) & 2) + 1;
  uint32_t width, height;
  if (dimension != 2) {
    width = (size & 0x1FFF) + extra;
    height = ((size >> 13) & 0x1FFF) + extra;
  } else {
    width = (size & 0x7FF) + extra;
    height = ((size >> 11) & 0x7FF) + extra;
  }
  const uint32_t format = word1 & 0x3F;
  if (call.level != 0 || call.slice != 0) {
    if (under_a_byte(format)) {
      plan.fault = ResolveFault::kTrap;
      return plan;
    }
    // 82170CD0 then 82171530: level 0 keeps the whole size, a smaller level halves the size inside the border.
    if (dimension == 0) {
      width = (size & 0xFFFFFF) + extra;
      height = 1;
    }
    if (call.level != 0) {
      const uint32_t borders = (word3 >> 31) << 1;
      width = level_side(width - borders, call.level) + borders;
      height = level_side(height - borders, call.level) + borders;
    }
  }
  plan.width = width;
  plan.height = height;
  plan.level = call.level;
  plan.slice = call.slice;
  plan.dimension = dimension;
  plan.format = format;
  plan.address = gpu_address(word1 & 0xFFFFF000u);

  plan.rect = call.has_rect ? call.rect : ClearRect{0, 0, int32_t(width), int32_t(height)};
  if (call.has_point) {
    plan.point[0] = call.point[0];
    plan.point[1] = call.point[1];
  }
  plan.drawn.x1 = plan.rect.x1;
  plan.drawn.y1 = plan.rect.y1;
  plan.drawn.x2 = int32_t((uint32_t(plan.rect.x2) + 7) & ~7u);
  plan.drawn.y2 = int32_t((uint32_t(plan.rect.y2) + 7) & ~7u);

  // RB_COPY_DEST_INFO.
  const uint32_t sign = (word0 >> 2) & 3;
  plan.copy_format = resolve_copy_format(format);
  plan.number = sign == 1 ? 1u : 0u;
  if (word3 & 1) plan.number += 2;
  if (copy_is_float(plan.copy_format)) plan.number = 7;
  plan.exp_bias = int32_t(flags) >> 26;
  plan.swap = (word3 & 0xE) != 0;
  plan.endian = (word1 >> 6) & 3;
  plan.array = dimension == 2;
  plan.array_slice = plan.array ? call.slice & 7 : 0;

  // RB_COPY_CONTROL.
  plan.sample_select = (((flags & 0x377) - 16) >> 4) & 7;
  if (flags & 0x2000) {
    plan.copy = ResolveCopy::kNone;
  } else {
    plan.copy = source == kSourceDepth ? ResolveCopy::kRaw : ResolveCopy::kConvert;
  }
  plan.tiled = tiling_active(device);

  // The clears after the copy.
  plan.clear_depth = (flags & 0x200) != 0;
  if (plan.clear_depth) {
    plan.z = call.z;
    plan.stencil = call.stencil;
  }
  plan.clear_color = (flags & 0x100) != 0;
  if (plan.clear_color && call.has_color) std::memcpy(plan.color, call.color, sizeof(plan.color));
  return plan;
}

}  // namespace bf::render::draw
