// What a Resolve does on the host (task T-0041, point 3).
//
// The library's Resolve 821685D0 (decompiled in src/d3d/c1086/resolve.cpp, passes Level 1) fills the copy
// registers (RB_COPY_CONTROL, RB_COPY_DEST_BASE, RB_COPY_DEST_PITCH, RB_COPY_DEST_INFO) and draws one rectangle
// that the EDRAM copies from. This file makes the same decisions without packets: the source surface and sample,
// the rectangles, where in which texture it goes and how the copy converts, and the clears after it. The host then
// copies from its own target into the host texture registered for the destination (the resolve registry, keyed by
// address, size and format as NativeXRenderer's). The rules are the original's:
//
// - The source is flags bits 0 to 2 (4 the depth surface). Without sample bits (4 to 6) they come from the
//   source surface's multisample type: one sample, both, or all four averaged.
// - Without a rectangle it is the whole destination level; without a point, 0 and 0 (the zero point at 8210DB40).
//   The rectangle drawn has its right and bottom edge rounded up to a multiple of 8.
// - Flag 0x2000: no copy, only the clears. Flags 0x100 and 0x200: the color and the depth surface are cleared.
// - With a level or a slice, a destination format under 8 bits a texel traps in the original (its twi): nothing
//   then.
//
// No ReXGlue, NativeXRenderer or DiligentCore code is used.
#pragma once
#include <cstdint>

#include "clear.h"

namespace bf::render::draw {

// The words Resolve reads of a bound surface besides those of SurfaceWords: the half word at +24 whose bits 0 and
// 1 are the multisample type.
struct ResolveSurface {
  uint32_t address = 0;  // 0: nothing is bound
  uint16_t multisample = 0;  // +24

  static constexpr uint32_t kMultisample = 24;
  bool bound() const { return address != 0; }
};

// The destination texture: its fetch constant's six words at +28, as the texture object keeps them.
struct ResolveTexture {
  uint32_t fetch[6] = {};

  static constexpr uint32_t kFetch = 28;
};

struct ResolveCall {
  uint32_t flags = 0;
  bool has_rect = false;
  ClearRect rect;  // the source rectangle as given
  ResolveTexture destination;
  bool has_point = false;
  int32_t point[2] = {};
  uint32_t level = 0, slice = 0;
  bool has_color = false;
  float color[4] = {};  // what the color pointer points at, read only with flag 0x100
  float z = 0.0f;
  uint32_t stencil = 0;
};

struct ResolveDevice {
  ResolveSurface surfaces[5];  // +12448: the four color targets, then the depth surface
  uint8_t flags_10940 = 0;     // tiling, as in TilingWords
  uint32_t tiling_surfaces[5] = {};
};

enum class ResolveCopy : uint8_t {
  kRaw,      // RB_COPY_CONTROL command 0: the depth surface's words as they are
  kConvert,  // command 1: color, converted to the destination's format
  kNone,     // command 3 (flag 0x2000): only the clears
};

enum class ResolveFault : uint8_t {
  kNone,
  kNoSurface,  // no sample bits and the source surface is not bound (or flags bits 0 to 2 are 5 to 7): the
               // original reads through it
  kTrap,       // a level or slice of a format under 8 bits a texel
};

struct ResolvePlan {
  ResolveFault fault = ResolveFault::kNone;
  uint32_t source = 0;  // 0 to 3 a color target, 4 the depth surface
  uint32_t sample_select = 0;  // RB_COPY_CONTROL bits 4 to 6: 0 to 3 that sample, 4 samples 0 and 1, 5 samples 2
                               // and 3, 6 all four
  ResolveCopy copy = ResolveCopy::kConvert;
  ClearRect rect;   // the source rectangle
  ClearRect drawn;  // the rectangle drawn: right and bottom rounded up to 8
  int32_t point[2] = {};  // where the rectangle's top left goes in the destination
  bool tiled = false;     // predicated tiling: the original copies each tile to its own place

  // The destination.
  uint32_t address = 0;    // the GPU address of the texture's base (fetch dword 1)
  uint32_t format = 0;     // the fetch format (dword 1 bits 0 to 5)
  uint32_t dimension = 0;  // fetch dword 5 bits 9 and 10: 0 1D, 1 2D, 2 3D, 3 cube
  uint32_t width = 0, height = 0;  // of the level (the rectangle when none is given)
  uint32_t level = 0, slice = 0;
  // RB_COPY_DEST_INFO, by field.
  uint32_t endian = 0;       // bits 0 to 2
  bool array = false;        // bit 3: a 3D destination
  uint32_t array_slice = 0;  // bits 4 to 6: the slice within its block of 8
  uint32_t copy_format = 0;  // bits 7 to 12
  uint32_t number = 0;       // bits 13 to 15: 0 unsigned, 1 signed, 2 unsigned integer, 3 signed integer, 7 float
  int32_t exp_bias = 0;      // bits 16 to 21: flags bits 26 to 31, signed
  bool swap = false;         // bit 24: the texture's swizzle is not the identity

  bool clear_color = false;
  float color[4] = {};
  bool clear_depth = false;  // depth and stencil
  float z = 0.0f;
  uint32_t stencil = 0;
};

// The format the copy writes for a texture format (the library's table, in Resolve).
uint32_t resolve_copy_format(uint32_t format);

ResolvePlan plan_resolve(const ResolveDevice& device, const ResolveCall& call);

}  // namespace bf::render::draw
