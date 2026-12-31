// The reference side of the frame points' test (task T-0046): NativeXRenderer's own CaptureResolve, ResolveGuestBytes
// and the tests of ExecuteResolve, taken by run.py from local/reborn into the build folder (never committed) and
// built in nxr_frame_points.cc with stand ins for what they call. Plain types only, so that the test of our side needs
// no header of the SDK.
#pragma once
#include <cstdint>

namespace ref_frame {

struct Zeroed {
  uint32_t caller = 0, outer_caller = 0, width = 0, height = 0;
  int32_t format = -1;
};

struct Profile {
  uint32_t output_width = 1280, output_height = 720;
  uint32_t scene_resolve_caller = 0, scene_resolve_outer_caller = 0;
  uint32_t upscale_resolve_caller = 0, ao_resolve_caller = 0;
  Zeroed zeroed[4];
};
void set_profile(const Profile& profile);

// A surface as NativeXRenderer's GuestSurface holds it: bound when its object is not 0.
struct Surface {
  uint32_t object = 0;
  bool depth = false;
  uint32_t width = 0, height = 0;
};

// The guest memory the stand ins read and write: `virt` holds the virtual addresses from `virt_origin` on (Load32,
// GuestFloat: big endian), `phys` physical memory from 0 (TranslatePhysical), `phys_size` bytes.
void set_memory(const uint8_t* virt, uint32_t virt_origin, uint32_t virt_size, uint8_t* phys, uint64_t phys_size);
// The surfaces ReadBoundSurface returns, by index 0 to 4.
void set_bound(const Surface (&bound)[5]);

struct Captured {
  bool scene_caller = false;
  bool has_texture = false;
  uint32_t fetch[6] = {};
  uint32_t caller = 0;
};
// NativeXRenderer's CaptureResolve on a call with arguments r3 to r10 and its return addresses.
Captured capture_resolve(const uint32_t (&r)[8], uint32_t lr, uint32_t outer_lr);

// NativeXRenderer's ResolveGuestBytes.
uint32_t resolve_guest_bytes(uint32_t fetch0, uint32_t fetch5, uint32_t format, uint32_t width, uint32_t height,
                             uint32_t slices, bool cube);

// The tests of ExecuteResolve, with the call's caller and the surface it copies (after Tiled).
bool upscale_point(uint32_t caller, const Surface& surface);
bool ao_point(uint32_t caller, const Surface& surface);  // without the state: g_gtao_on and the others taken as true
bool ao_caller_depth(uint32_t caller, const Surface& surface);
// The scene copy's test in ExecuteResolve, with the early returns before it that depend on the call only.
bool scene_copy(bool scene_caller, bool has_texture, const uint32_t (&fetch)[6], uint32_t level, uint32_t slice);

}  // namespace ref_frame
