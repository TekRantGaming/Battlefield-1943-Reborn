// The points of a frame from the game's Resolve calls, and D165 (task T-0046). frame_points.h says what each is.
#include "frame_points.h"

#include <cstring>

#include "../../resources/src/layout.h"

namespace bf::render::features {

namespace {
constexpr uint32_t kDimension2DOrStacked = 1;
constexpr uint32_t kDimensionCube = 3;
constexpr uint32_t kMaxZeroedBytes = 1u << 20;  // CaptureResolve: bytes <= (1u << 20)

// NativeXRenderer's GpuAddress (internal.h): a CPU address of physical memory as the GPU sees it.
uint32_t gpu_address(uint32_t address) { return (address & 0x1FFFFFFF) + (((address >> 20) + 0x200) & 0x1000); }
}  // namespace

const FrameProfile& bf1943_profile() {
  static const FrameProfile profile = [] {
    FrameProfile p;
    p.output_width = 1280;
    p.output_height = 720;
    // The finished scene's copy through the engine's resolve function 0x82586834 (called from 0x825F00F8).
    p.scene_resolve_caller = 0x82586834;
    p.upscale_resolve_caller = 0x82586834;
    // The depth copy of the output size through 0x825868A4 (called from 0x825EF498), after the opaque draws.
    p.ao_resolve_caller = 0x825868A4;
    // The undergrowth masks: 64 x 64, guest format 6 (k_8_8_8_8), through the same resolve function.
    p.zeroed_resolves[0] = {0x82586834, 0, 64, 64, 6};
    return p;
  }();
  return profile;
}

bool needs_outer_caller(const FrameProfile& profile) {
  // OnEnter: outer = scene_resolve_outer_caller != 0, or any zeroed resolve with a caller and an outer caller. (Its
  // NXR_RESOLVE_LOG, a diagnosis aid, also asks for it; not kept.)
  bool outer = profile.scene_resolve_outer_caller != 0;
  for (const ZeroedResolve& z : profile.zeroed_resolves) outer |= z.caller && z.outer_caller;
  return outer;
}

ResolveDestination resolve_destination(const uint32_t (&fetch)[6]) {
  ResolveDestination d;
  // ExecuteResolve and CaptureResolve: dword 1 the base and format, dword 2 the size, dword 5 the dimension.
  d.address = gpu_address(fetch[1] & 0xFFFFF000u);
  d.format = fetch[1] & 0x3F;
  d.width = (fetch[2] & 0x1FFF) + 1;
  d.height = ((fetch[2] >> 13) & 0x1FFF) + 1;
  d.slices = (fetch[2] >> 26) + 1;
  d.dimension = (fetch[5] >> 9) & 3;
  d.cube = d.dimension == kDimensionCube;
  d.flat = d.dimension == kDimension2DOrStacked || d.cube;
  return d;
}

ResolvePoints classify_resolve(const FrameProfile& profile, const ResolveCall& call) {
  ResolvePoints p;
  // CaptureResolve: c.scene_caller = a.lr == scene_resolve_caller && (!outer || a.outer_lr == outer).
  p.scene_caller = call.caller == profile.scene_resolve_caller &&
                   (!profile.scene_resolve_outer_caller || call.outer_caller == profile.scene_resolve_outer_caller);
  const bool output_surface =
      call.surface_width == profile.output_width && call.surface_height == profile.output_height;
  // ExecuteResolve, its first test (the late sky, the fog, the lens): the surface is bound and not depth.
  p.upscale_point = call.caller == profile.upscale_resolve_caller && call.surface_bound && !call.surface_depth &&
                    output_surface;
  // ExecuteResolve, D132: c.caller == ao_resolve_caller && surface.depth && the output size.
  p.ao_point = call.caller == profile.ao_resolve_caller && call.surface_depth && output_surface;
  // ExecuteResolve, D163: c.caller == ao_resolve_caller && surface.depth.
  p.ao_caller_depth = call.caller == profile.ao_resolve_caller && call.surface_depth;
  if (!call.has_texture) return p;
  p.destination = resolve_destination(call.fetch);
  const ResolveDestination& d = p.destination;
  // ExecuteResolve, D41 and the others: c.scene_caller && slice == 0 && the resolved texture's guest size (the
  // destination's) the output's. ExecuteResolve returns before them for a level other than 0 and for a destination
  // that is neither 2D nor a cube.
  p.scene_copy = p.scene_caller && call.level == 0 && call.slice == 0 && d.flat && d.width == profile.output_width &&
                 d.height == profile.output_height;
  // CaptureResolve, D165.
  for (const ZeroedResolve& z : profile.zeroed_resolves) {
    p.zeroed |= z.caller && z.caller == call.caller && (!z.outer_caller || z.outer_caller == call.outer_caller) &&
                (!z.width || z.width == d.width) && (!z.height || z.height == d.height) &&
                (z.format < 0 || uint32_t(z.format) == d.format);
  }
  return p;
}

uint32_t destination_guest_bytes(const ResolveDestination& d, const uint32_t (&fetch)[6]) {
  if (!d.flat) return 0;
  // ResolveGuestBytes: the base level's extent with the pitch and tiling of dword 0 and the packed mips of dword 5.
  const resources::GuestLayout layout = resources::guest_layout(
      d.cube ? resources::Dimension::kCube : resources::Dimension::k2DOrStacked, (fetch[0] >> 22) & 0x1FF, d.width,
      d.height, d.cube ? 6 : d.slices, (fetch[0] >> 31) != 0, resources::Format(d.format & 63),
      ((fetch[5] >> 11) & 1) != 0, true, 0);
  return layout.base.level_data_extent_bytes;
}

uint32_t zero_resolve(const ResolvePoints& points, const uint32_t (&fetch)[6], uint8_t* physical, uint64_t size) {
  if (!points.zeroed || !physical) return 0;
  const ResolveDestination& d = points.destination;
  const uint32_t bytes = destination_guest_bytes(d, fetch);
  // NativeXRenderer reads the memory only for 1 to 1 MB. Its TranslatePhysical has no bound; here a range outside
  // guest memory is left alone (it cannot happen for a GPU address below 0x20001000 in 512 MB, GUESS).
  if (!bytes || bytes > kMaxZeroedBytes || uint64_t(d.address) + bytes > size) return 0;
  uint8_t* data = physical + d.address;
  uint32_t set = 0;
  for (uint32_t i = 0; i < bytes; ++i) set += data[i] != 0;
  if (set) std::memset(data, 0, bytes);
  return set;
}

}  // namespace bf::render::features
