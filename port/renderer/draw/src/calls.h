// The calls of ClearF and Resolve read from guest memory (task T-0041, item 5 of docs/renderer-draw.md "What is
// left", the glue half): what the plans of clear.cpp and resolve.cpp take, read where the original reads it.
//
// Where the arguments are (read in the instructions of 8217F260 and 821685D0):
//
// - ClearF 8217F260: r3 the device, r4 the flags, r5 the rectangle, r6 the color, f1 z, r8 the stencil. The float
//   takes the place of r7, as every float argument takes the place of the next integer register.
// - Resolve 821685D0: r3 the device, r4 the flags, r5 the source rectangle, r6 the destination texture, r7 the
//   point, r8 the level, r9 the slice, r10 the color, f1 z. The stencil and the parameters are the eleventh and
//   twelfth places: on the caller's stack at +92 and +100 (Resolve reads them at 460 and 468 of its own frame of
//   368 bytes).
//
// What the original reads behind them:
//
// - A rectangle: four signed words, left, top, right, bottom. A point: two words, x and y.
// - ClearF's color: the four floats at the pointer as given (8217E0D0 loads them one by one with lfs). Its fast
//   path (8217E648, the packed color of 821680E8) loads the same color with lvx, which drops the low four bits of
//   the address. So with a pointer that is not on 16 bytes the two paths read different colors; the plan has one
//   color, the one at the pointer, and `color_unaligned` says when the other would differ in place.
// - Resolve's color: only with flag 0x100, with lvx: at the pointer with its low four bits cleared.
// - A bound surface: its format word at +28 and size word at +36 (ClearF), its multisample half word at +24
//   (Resolve). The surfaces bound are the native state's (Targets::surface).
// - The destination texture: the six words of its fetch constant at +28. The original reads them through a null
//   pointer when it gets none: then `texture_missing` and nothing is planned.
// - The tiling words: the device's own fields (+10940, +10943, +12716, +12736, +12756, +12760, +13000, +13188,
//   +13192). The native state does not hold them; the native device reads them in guest memory too
//   (port/renderer/device/src/targets.cpp).
//
// And the feed of the resolve registry (ResolvedTextures::note_range): T-0042's announcements are CPU writes, rounded
// to their pages as the SDK's page watch reports them, except those of a resolve (the host's data is the newer one
// there, and NativeXRenderer's page watch sees no CPU write). The runtime's allocations, releases, protection changes
// and file reads are the other kind, given as they are.
//
// No ReXGlue, NativeXRenderer or DiligentCore code is used.
#pragma once
#include <cstdint>

#include "../../resources/src/ranges.h"
#include "clear.h"
#include "resolve.h"

namespace bf::device {
class Guest;
struct State;
struct Args;
}  // namespace bf::device

namespace bf::render::draw {

struct ClearArgs {
  uint32_t device = 0, flags = 0, rect = 0, color = 0;
  float z = 0.0f;
  uint32_t stencil = 0;
};

struct ResolveArgs {
  uint32_t device = 0, flags = 0, rect = 0, texture = 0, point = 0, level = 0, slice = 0, color = 0;
  float z = 0.0f;
  uint32_t stencil = 0, parameters = 0;
};

// Where the caller's stack holds Resolve's stencil and parameters.
constexpr uint32_t kResolveStencilOnStack = 92, kResolveParametersOnStack = 100;

// The arguments from the registers of the call (r3 to r10, f1) and, for Resolve, the caller's stack pointer. z is f1
// narrowed as stfs does (bf::device::narrow): a NaN keeps its bits.
ClearArgs clear_args(const bf::device::Args& registers, double f1);
ResolveArgs resolve_args(const bf::device::Args& registers, double f1, uint32_t stack, const bf::device::Guest& guest);

// The device's words of a bound surface; nothing read when `surface` is 0.
SurfaceWords read_surface_words(const bf::device::Guest& guest, uint32_t surface);
ResolveSurface read_resolve_surface(const bf::device::Guest& guest, uint32_t surface);
// The tiling words of the device at `device`.
TilingWords read_tiling(const bf::device::Guest& guest, uint32_t device);

struct ClearRead {
  ClearDevice device;
  ClearCall call;
  bool color_unaligned = false;  // the color pointer is not on 16 bytes (see above)
};
ClearRead read_clear(const bf::device::Guest& guest, const bf::device::State& state, const ClearArgs& args);

struct ResolveRead {
  ResolveDevice device;
  ResolveCall call;
  bool texture_missing = false;  // no destination: the original reads through a null pointer
  bool parameters = false;       // a parameters block was given: the clears of 82167FA0 and 821684F8 read it, the
                                 // plan does not (neither ran on the recorded routes)
};
ResolveRead read_resolve(const bf::device::Guest& guest, const bf::device::State& state, const ResolveArgs& args);

// The registry's feed. The caller applies a note with ResolvedTextures::note_range(first, size, cpu_write) when
// `note` is set.
struct RangeNote {
  bool note = false;
  uint32_t first = 0, size = 0;
  bool cpu_write = false;
};
// An announcement of T-0042. Memory newly given out is noted with its own bytes, every other write with its pages.
RangeNote announcement_note(uint32_t address, uint32_t size, bf::resources::Source source);

}  // namespace bf::render::draw
