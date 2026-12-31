// What a ClearF does on the host (task T-0041, point 3).
//
// The library's ClearF 8217F260 and its body 8217EBB0 (decompiled in src/d3d/c1094/clear.cpp, all five functions
// pass Level 1) clear by drawing rectangles. This file makes the same decisions without packets: which targets,
// which rectangle in screen pixels, which values, and under predicated tiling which tile bits and offset. The host
// then clears those rectangles of its own targets. The rules are the original's:
//
// - Without a rectangle: the size of the first color target, else of the depth surface, or the tiling size when
//   the tiling surfaces are bound.
// - The rectangle is clipped to the viewport (its floats cut to integers as the PowerPC does) and, when the
//   scissor is on, to the scissor as given. Nothing is cleared when it comes out empty.
// - Without a depth surface the depth and stencil flags go. Depth and stencil are cleared with the first color
//   target that is set and bound, or alone when no color flag is set. So with color flags set but none of their
//   targets bound, depth and stencil are not cleared at all (an oddity of the original, kept).
// - With predicated tiling each tile the rectangle meets is cleared under its two predication bits, in that tile's
//   EDRAM place. A depth clear with bit 0x20 of +10943 and bit 0x40 of +10940 first clears the whole rectangle once
//   under the low bit of every tile, at the first tile's offset.
//
// No ReXGlue, NativeXRenderer or DiligentCore code is used.
#pragma once
#include <cstdint>
#include <vector>

namespace bf::device {
struct State;
}

namespace bf::render::draw {

// Left, top, right, bottom, in pixels. Right and bottom are not part of it.
struct ClearRect {
  int32_t x1 = 0, y1 = 0, x2 = 0, y2 = 0;
};

// The words of a bound surface (a D3DSurface in guest memory) that a clear or a resolve reads.
struct SurfaceWords {
  uint32_t address = 0;  // 0: nothing is bound
  uint32_t format = 0;   // +28: the color or depth info (EDRAM base in bits 0 to 11, the format kind from bit 16)
  uint32_t size = 0;     // +36: width minus 1 from bit 18, height minus 1 in bits 3 to 17

  static constexpr uint32_t kFormat = 28, kSize = 36;
  bool bound() const { return address != 0; }
};

// Predicated tiling as BeginTiling and SetPredication leave it in the device. The native state of T-0040 has none
// of it yet (BeginTiling never ran in the recorded routes): point 6 fills it.
constexpr uint32_t kMaxTiles = 15;
struct TilingWords {
  uint8_t flags_10940 = 0;  // +10940: 0x10 the tiling surfaces count as bound, 0x20 tiling is on, 0x40 see above
  uint8_t flags_10943 = 0;  // +10943: 0x20 see above
  uint32_t mask = 0;        // +12716: the predication, two bits a tile
  uint32_t surfaces[5] = {};  // +12736: the surfaces BeginTiling was given
  uint32_t count = 0;       // +12756
  ClearRect rects[kMaxTiles];  // +12760: each tile in screen pixels
  int32_t offsets[kMaxTiles][2] = {};  // +13000: each tile's screen offset
  int32_t width = 0, height = 0;  // +13188, +13192: the size of the whole tiled area
};

// What ClearF reads of the device.
struct ClearDevice {
  uint32_t viewport[4] = {};  // +12656: x, y, width, height as float bits
  uint32_t scissor_enable = 0;  // +11864
  int32_t scissor[4] = {};      // +12684: left, top, right, bottom as given
  SurfaceWords surfaces[5];     // +12448: the four color targets, then the depth surface
  TilingWords tiling;
};

// The device's words from the native state. The surfaces' words come from guest memory, and the tiling words are
// not in the native state yet: both are given.
ClearDevice clear_device(const bf::device::State& state, const SurfaceWords (&surfaces)[5], const TilingWords& tiling);

// The arguments of ClearF.
struct ClearCall {
  uint32_t flags = 0;  // bits 0 to 3 the color targets, 0x10 depth, 0x20 stencil
  bool has_rect = false;
  ClearRect rect;
  bool has_color = false;
  float color[4] = {};  // what the color pointer points at
  float z = 0.0f;
  uint32_t stencil = 0;
};

// One clear of one target. Under tiling the original clears in EDRAM places: `rect` is in screen pixels all the
// same, and `offset` is what the original took away from it.
struct ClearOp {
  int32_t target = -1;  // 0 to 3: that color target; -1: only the depth surface
  bool color = false, depth = false, stencil = false;  // what is written
  ClearRect rect;
  bool predicated = false;
  uint32_t predication = 0;  // the tile bits it runs under
  int32_t offset[2] = {};
};

struct ClearPlan {
  std::vector<ClearOp> ops;  // in the original's order
  float color[4] = {};       // zero when ClearF got no color
  float z = 0.0f;
  uint8_t stencil = 0;
};

// The PowerPC's conversion of a float to an integer toward zero (fctiwz): NaN and values below the range give
// INT32_MIN, values above it INT32_MAX.
int32_t ppc_float_to_int(uint32_t bits);

// What ClearF does. The original reads a null surface when it gets no rectangle and neither the first color target
// nor the depth surface is bound: then nothing is cleared here.
ClearPlan plan_clear(const ClearDevice& device, const ClearCall& call);

}  // namespace bf::render::draw
