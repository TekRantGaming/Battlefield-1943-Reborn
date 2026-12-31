// The points of a frame that Reborn's renderer features run at, found from the game's Resolve calls (task T-0046,
// docs/renderer-parity.md section 3 and 4). NativeXRenderer finds them from Battlefield 1943's profile
// (bf/src/native_x_renderer_bf1943.cpp of Reborn 96ff0b1f): the return address of a Resolve, the surface it copies
// and its destination's fetch constant. The rules here are NativeXRenderer's, each with the place it follows in its
// renderer.cpp (CaptureResolve, ExecuteResolve). test/ checks them against that text.
//
// Also D165 of NativeXRenderer: a resolve destination the game reads on the CPU (the undergrowth masks) is set to zero
// in guest memory at the call, before the game can read it, since the copy itself stays on the host.
//
// Host C++20, no Vulkan and nothing of the game, ReXGlue, NativeXRenderer or DiligentCore.
#pragma once
#include <cstdint>

namespace bf::render::features {

// A resolve destination to set to zero (NativeXRenderer's Profile::ZeroedResolve): the return address of the Resolve
// call, its caller's too (0: any), the destination's size (0: any), its guest format (-1: any).
struct ZeroedResolve {
  uint32_t caller = 0, outer_caller = 0, width = 0, height = 0;
  int32_t format = -1;
};

// The fields of NativeXRenderer's Profile the points read.
struct FrameProfile {
  uint32_t output_width = 1280, output_height = 720;
  uint32_t scene_resolve_caller = 0;
  uint32_t scene_resolve_outer_caller = 0;  // 0: not checked
  uint32_t upscale_resolve_caller = 0;
  uint32_t ao_resolve_caller = 0;
  ZeroedResolve zeroed_resolves[4];
};

// Battlefield 1943's: the scene copy and the upscale point through 0x82586834, the AO point through 0x825868A4, the
// 64 x 64 masks of guest format 6 from 0x82586834 set to zero (VERIFIED: read in Reborn's profile).
const FrameProfile& bf1943_profile();

// Whether the outer return address (the return address in the caller's own frame) must be read at a Resolve: only
// when the profile names an outer caller somewhere (NativeXRenderer's OnEnter). Battlefield 1943's names none.
bool needs_outer_caller(const FrameProfile& profile);

// A Resolve call as the points need it. `surface_*` describe the surface the copy reads (the bound surface of index
// flags & 7, capped at 4, with a tiled pass's size: NativeXRenderer's Tiled(c.surfaces[0])), `fetch` the six words of
// the destination texture's fetch constant at texture + 28 when the call has a texture.
struct ResolveCall {
  uint32_t caller = 0, outer_caller = 0;
  bool surface_bound = false, surface_depth = false;
  uint32_t surface_width = 0, surface_height = 0;
  bool has_texture = false;
  uint32_t fetch[6] = {};
  uint32_t level = 0;  // r8 of the call (NativeXRenderer's c.r[5])
  uint32_t slice = 0;  // r9 of the call (NativeXRenderer's c.r[6])
};

// The destination of a Resolve as its fetch constant says.
struct ResolveDestination {
  uint32_t address = 0;  // GPU address of its base (NativeXRenderer's GpuAddress)
  uint32_t format = 0, width = 0, height = 0, slices = 0;
  uint32_t dimension = 0;  // 0 1D, 1 2D or stacked, 2 3D, 3 cube
  bool cube = false;
  bool flat = false;  // 2D, stacked or cube: the kinds whose guest bytes are known
};
ResolveDestination resolve_destination(const uint32_t (&fetch)[6]);

struct ResolvePoints {
  // CaptureResolve: c.scene_caller.
  bool scene_caller = false;
  // ExecuteResolve's uses of the scene copy: the scene caller, level 0 and slice 0, into a flat destination of the
  // output size (and a host source and destination, which the caller checks). The
  // antialiasing (D41), the 2D box (D43), the night (D162), the scope (D168), the grass's water picture.
  bool scene_copy = false;
  // ExecuteResolve, the first test: the upscale caller from a colour surface of the output size. The late sky, the
  // fog, the lens (D191, D195), and with views the temporal upscalers (D119).
  bool upscale_point = false;
  // ExecuteResolve: the AO caller from a depth surface of the output size. Ambient occlusion and GI (D132), the
  // night's world depth (D162), the grass. NativeXRenderer runs them once a frame, in the main view: the caller keeps
  // that state.
  bool ao_point = false;
  // ExecuteResolve: the AO caller from any depth surface (NoteNightCamera, D163).
  bool ao_caller_depth = false;
  // CaptureResolve, D165: the destination is one of the profile's zeroed resolves.
  bool zeroed = false;
  ResolveDestination destination;
};
ResolvePoints classify_resolve(const FrameProfile& profile, const ResolveCall& call);

// The bytes a flat destination covers in guest memory from its address: the base level with every slice or face, as
// its fetch constant lays it out (NativeXRenderer's ResolveGuestBytes; the resolve registry's resolve_guest_bytes in
// port/renderer/draw/src/resolved_textures.h is the same rule). 0 for a destination that is not flat.
uint32_t destination_guest_bytes(const ResolveDestination& destination, const uint32_t (&fetch)[6]);

// D165 on guest memory. When `points.zeroed` and the destination is flat, the guest bytes it covers are counted that
// are not zero, and when any is, all of them are set to zero. Not done for more than 1 MB, or a range outside
// `physical` (guest physical memory from GPU address 0, `size` bytes). Returns the bytes that were not zero (0:
// nothing changed).
uint32_t zero_resolve(const ResolvePoints& points, const uint32_t (&fetch)[6], uint8_t* physical, uint64_t size);

}  // namespace bf::render::features
