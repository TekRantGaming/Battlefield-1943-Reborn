// The reference side of the frame points' test (task T-0046). Built only by run.py: it includes files run.py takes
// from local/reborn into the ignored build folder (never committed):
//   nxr_capture_resolve.inc      CaptureResolve (renderer.cpp), as it is
//   nxr_resolve_guest_bytes.inc  ResolveGuestBytes (renderer.cpp), as it is
//   nxr_resolve_tests.inc        the tests of ExecuteResolve (renderer.cpp), each as the body of a function
// The stand ins below give what they call: the profile, the command, the guest memory, the bound surfaces. A .cc file
// and not a .cpp, because the compile check cannot reach the SDK's headers it needs.
#include "reference_frame_points.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

#include <rex/graphics/pipeline/texture/util.h>
#include <rex/graphics/xenos.h>

#define REXLOG_INFO(...) ((void)0)

namespace nxr_ref {

struct ObjectLayout {
  uint32_t texture_fetch = 28;
};

struct Profile {
  uint32_t output_width = 1280, output_height = 720;
  uint32_t scene_resolve_caller = 0, scene_resolve_outer_caller = 0;
  uint32_t upscale_resolve_caller = 0, ao_resolve_caller = 0;
  struct ZeroedResolve {
    uint32_t caller = 0, outer_caller = 0, width = 0, height = 0;
    int32_t format = -1;
  };
  ZeroedResolve zeroed_resolves[4];
  ObjectLayout objects;
};
Profile g_profile_value;
const Profile* g_profile = &g_profile_value;

struct GuestSurface {
  uint32_t object = 0;
  bool depth = false;
  uint32_t width = 0, height = 0;
  explicit operator bool() const { return object != 0; }
};

struct Command {
  enum class Type { kResolve };
  std::array<uint32_t, 8> r{};
  double f1 = 0.0;
  GuestSurface surfaces[5];
  bool has_texture = false, has_source_rect = false, has_dest_point = false, scene_caller = false, has_color = false;
  std::array<uint32_t, 6> fetch{};
  std::array<int32_t, 4> source_rect{};
  std::array<int32_t, 2> dest_point{};
  uint32_t dest_info = 0, clear_stencil = 0;
  std::array<float, 4> color{};
  uint32_t caller = 0;
};
Command g_captured;

struct Capture {
  Command command;
  explicit Capture(Command::Type) {}
  ~Capture() { g_captured = command; }
};

struct Arguments {
  std::array<uint32_t, 8> r{};
  double f1 = 0.0;
  uint32_t lr = 0, outer_lr = 0;
};

struct PacketScan {
  std::vector<std::pair<uint32_t, uint32_t>> writes;
};
constexpr uint32_t kRbCopyDestInfo = 0x2319, kRbDepthClear = 0x231D;  // stand ins: the scan below writes neither

const uint8_t* g_virt = nullptr;
uint32_t g_virt_origin = 0, g_virt_size = 0;
uint8_t* g_phys = nullptr;
uint64_t g_phys_size = 0;
GuestSurface g_bound[5];

uint32_t Load32(const uint8_t*, uint32_t address) {
  const uint32_t a = address - g_virt_origin;
  if (a > g_virt_size - 4) return 0;
  const uint8_t* p = g_virt + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
float GuestFloat(const uint8_t* base, uint32_t address) {
  const uint32_t bits = Load32(base, address);
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}
GuestSurface ReadBoundSurface(const uint8_t*, uint32_t, uint32_t index) { return g_bound[index]; }
// internal.h
inline uint32_t GpuAddress(uint32_t address) { return (address & 0x1FFFFFFF) + (((address >> 20) + 0x200) & 0x1000); }

struct PhysicalView {
  template <typename T>
  T TranslatePhysical(uint32_t address) {
    return reinterpret_cast<T>(g_phys + address);
  }
};
struct GuestMemory {
  PhysicalView view;
  PhysicalView& memory() { return view; }
};
GuestMemory g_guest_memory;
struct Resolved {
  GuestMemory* memory() { return g_phys ? &g_guest_memory : nullptr; }
} g_resolved;

#include "nxr_resolve_guest_bytes.inc"
#include "nxr_capture_resolve.inc"

struct Target {
  uint32_t guest_width = 0, guest_height = 0;
};
#include "nxr_resolve_tests.inc"

}  // namespace nxr_ref

namespace ref_frame {

void set_profile(const Profile& profile) {
  nxr_ref::Profile& p = nxr_ref::g_profile_value;
  p.output_width = profile.output_width;
  p.output_height = profile.output_height;
  p.scene_resolve_caller = profile.scene_resolve_caller;
  p.scene_resolve_outer_caller = profile.scene_resolve_outer_caller;
  p.upscale_resolve_caller = profile.upscale_resolve_caller;
  p.ao_resolve_caller = profile.ao_resolve_caller;
  for (int i = 0; i < 4; ++i) {
    const Zeroed& z = profile.zeroed[i];
    p.zeroed_resolves[i] = {z.caller, z.outer_caller, z.width, z.height, z.format};
  }
}

void set_memory(const uint8_t* virt, uint32_t virt_origin, uint32_t virt_size, uint8_t* phys, uint64_t phys_size) {
  nxr_ref::g_virt = virt;
  nxr_ref::g_virt_origin = virt_origin;
  nxr_ref::g_virt_size = virt_size;
  nxr_ref::g_phys = phys;
  nxr_ref::g_phys_size = phys_size;
}

namespace {
nxr_ref::GuestSurface surface_of(const Surface& s) { return {s.object, s.depth, s.width, s.height}; }
}  // namespace

void set_bound(const Surface (&bound)[5]) {
  for (int i = 0; i < 5; ++i) nxr_ref::g_bound[i] = surface_of(bound[i]);
}

Captured capture_resolve(const uint32_t (&r)[8], uint32_t lr, uint32_t outer_lr) {
  nxr_ref::Arguments a;
  for (int i = 0; i < 8; ++i) a.r[size_t(i)] = r[i];
  a.lr = lr;
  a.outer_lr = outer_lr;
  nxr_ref::PacketScan scan;
  nxr_ref::g_captured = nxr_ref::Command{};
  nxr_ref::CaptureResolve(nxr_ref::g_virt, a, scan);
  Captured out;
  out.scene_caller = nxr_ref::g_captured.scene_caller;
  out.has_texture = nxr_ref::g_captured.has_texture;
  for (int i = 0; i < 6; ++i) out.fetch[i] = nxr_ref::g_captured.fetch[size_t(i)];
  out.caller = nxr_ref::g_captured.caller;
  return out;
}

uint32_t resolve_guest_bytes(uint32_t fetch0, uint32_t fetch5, uint32_t format, uint32_t width, uint32_t height,
                             uint32_t slices, bool cube) {
  return nxr_ref::ResolveGuestBytes(fetch0, fetch5, format, width, height, slices, cube);
}

bool upscale_point(uint32_t caller, const Surface& s) {
  nxr_ref::Command c;
  c.caller = caller;
  return nxr_ref::NxrUpscalePoint(c, surface_of(s));
}

bool ao_point(uint32_t caller, const Surface& s) {
  nxr_ref::Command c;
  c.caller = caller;
  return nxr_ref::NxrAoPoint(c, surface_of(s));
}

bool ao_caller_depth(uint32_t caller, const Surface& s) {
  nxr_ref::Command c;
  c.caller = caller;
  return nxr_ref::NxrAoCallerDepth(c, surface_of(s));
}

bool scene_copy(bool scene_caller, bool has_texture, const uint32_t (&fetch)[6], uint32_t level, uint32_t slice) {
  // ExecuteResolve's returns before the scene copy's test that depend on the call alone: no texture or a level other
  // than 0 (`if (!source || !c.has_texture || level)`), a destination neither 2D nor a cube. The others depend on the
  // host (a source target, the destination's view).
  if (!has_texture || level) return false;
  const uint32_t dimension = (fetch[5] >> 9) & 3;
  const bool cube = dimension == uint32_t(rex::graphics::xenos::DataDimension::kCube);
  if (dimension != uint32_t(rex::graphics::xenos::DataDimension::k2DOrStacked) && !cube) return false;
  nxr_ref::Command c;
  c.scene_caller = scene_caller;
  nxr_ref::Target t;
  t.guest_width = (fetch[2] & 0x1FFF) + 1;  // GetOrCreate(address, format, width, height, ...)
  t.guest_height = ((fetch[2] >> 13) & 0x1FFF) + 1;
  return nxr_ref::NxrSceneCopy(c, &t, slice);
}

}  // namespace ref_frame
