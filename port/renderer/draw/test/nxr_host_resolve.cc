// NativeXRenderer's ExecuteResolve and ResolveClears (its renderer.cpp in local/reborn, taken by run.py into the
// build folder, never committed), with stand ins for what they call, for test_host_resolve.cpp.
//
// run.py writes nxr_host_resolve.inc: GpuAddress (internal.h), HostRect and ResolveClears (renderer.cpp), and the
// body of ExecuteResolve from the rectangle the copy reads to the copy, then its packed words (D64), the registry's
// touch and D155's layout. Left out between them: NativeXRenderer's own passes at certain resolves (the upscaler,
// ambient occlusion, the night, the lens, the scope's research, frame generation, antialiasing), which change no
// rectangle and no copy. The stand ins are written from reading: the targets and textures hold only what the text
// reads, the copies and clears are noted, there is no MSAA alias (FindMsaaAlias gives none) and CarryColorIntoDepth
// does nothing (our targets have neither, host_resolve.h). The SDK's xenos.h is the SDK's own.
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "rex/graphics/xenos.h"
#include "reference_host_resolve.h"
#include "scale.h"

#define REXLOG_INFO(...) ((void)0)
#define REXLOG_WARN(...) ((void)0)

namespace native_x_renderer {

struct IDeviceContext;
struct IRenderDevice;
struct ITextureView {
  int id;
};

struct GuestSurface {
  uint32_t object = 0;
  uint32_t surface_info = 0;
  uint32_t info = 0;
  uint32_t width = 0, height = 0;
  bool depth = false;
  uint32_t msaa() const { return (surface_info >> 16) & 3; }
  uint32_t samples() const { return 1u << msaa(); }
  uint32_t edram_base() const { return info & 0xFFF; }
  uint32_t format() const { return (info >> 16) & 0xF; }
  explicit operator bool() const { return object != 0; }
};

struct HostTarget {
  ITextureView* view = nullptr;
  ITextureView* srv = nullptr;
  ITextureView* stencil_srv = nullptr;
  uint32_t width = 0, height = 0, samples = 1;
  uint32_t guest_width = 0, guest_height = 0;
  bool depth = false, depth_float24 = false, reduced = false, shadow = false;
  RenderScale scale;
  uint64_t written = 0;
};

struct Command {
  std::array<uint32_t, 11> r{};
  double f1 = 0.0;
  GuestSurface surfaces[5];
  bool has_color = false;
  std::array<float, 4> color{};
  bool has_texture = false, has_source_rect = false, has_dest_point = false;
  std::array<uint32_t, 6> fetch{};
  std::array<int32_t, 4> source_rect{};
  std::array<int32_t, 2> dest_point{};
  uint32_t dest_info = 0;
  uint32_t clear_stencil = 0;
};

class Blitter {
 public:
  struct Rect {
    int32_t x = 0, y = 0;
    uint32_t width = 0, height = 0;
  };
  struct Options {
    uint32_t samples = 1;
    int32_t sample = -1;
    bool swap_red_blue = false;
    float scale = 1.0f;
    bool float_7e3 = false;
    bool fixed16 = false;
    uint32_t swizzle = 0 | 1 << 3 | 2 << 6 | 3 << 9;
    ITextureView* stencil = nullptr;
    bool depth_float24 = false;
  };
  enum class Source : uint8_t {
    kColor,
    kColorMsaa,
    kDepth,
    kDepthMsaa,
    kColorScaled,
    kColorGamma,
    kDepthScaled,
    kDepthToDepth,
    kColorDelta,
    kDepthMsaaToDepth,
    kDepthStencilPacked,
  };
  void Copy(IDeviceContext*, ITextureView* source, Source kind, const Rect& from, ITextureView* target, const Rect& to,
            const Options& options);
};

struct ResolvedTexture {
  uint32_t guest_width = 0, guest_height = 0, width = 0, height = 0;
  RenderScale scale;
  bool read_packed = false, packed_written = false, vertex_data = false;
  bool view = false, packed_view = false;
  struct GuestLayout {
    uint32_t address = 0, width = 0, height = 0, pitch = 0, guest_format = 0, endian = 0, slice = 0;
    bool tiled = false, valid = false;
    float scale_x = 1.0f, scale_y = 1.0f;
  } last_layout;
  ITextureView* SliceView(uint32_t slice);
  ITextureView* PackedSliceView(IRenderDevice*, uint32_t slice);
};

namespace {

ITextureView g_source_view{1}, g_stencil_view{2}, g_slice_view{3}, g_packed_view{4};
reference::ResolveOut* g_out = nullptr;
const reference::ResolveIn* g_in = nullptr;
HostTarget g_source_target, g_depth_target;
ResolvedTexture g_texture;

struct {
  uint64_t skipped_resolves = 0;
} g_stats;

struct Recorder {
  template <typename F>
  void Do(F f) {
    f(nullptr);
  }
};
struct DeviceStub {
  Recorder recorder_;
  Recorder& recorder() { return recorder_; }
  IDeviceContext* context() { return nullptr; }
  IRenderDevice* device() { return nullptr; }
} g_device_stub;
DeviceStub* g_device = &g_device_stub;

struct ResolvedStub {
  ResolvedTexture* GetOrCreate(uint32_t address, uint32_t format, uint32_t width, uint32_t height, uint32_t slices,
                               bool cube, bool shadow) {
    g_out->asked = true;
    g_out->address = address, g_out->format = format, g_out->width = width, g_out->height = height;
    g_out->slices = slices, g_out->cube = cube, g_out->shadow = shadow;
    return &g_texture;
  }
  void Touch(ResolvedTexture*, uint32_t) { g_out->touched = true; }
} g_resolved;

struct TargetsStub {
  HostTarget* FindMsaaAlias(const GuestSurface&, uint32_t&, uint32_t&) { return nullptr; }
} g_targets;

Blitter g_blit;

bool Fixed16Range() { return g_in->fixed16; }
void MsaaRead(HostTarget*) {}
void CarryColorIntoDepth(const GuestSurface&, HostTarget*) {}
GuestSurface Tiled(GuestSurface s) { return s; }
HostTarget* TargetFor(const GuestSurface& surface) {
  if (!surface) return nullptr;
  if (surface.object == 1) return g_in->has_source ? &g_source_target : nullptr;
  return g_in->has_depth ? &g_depth_target : nullptr;
}
uint32_t ResolveGuestBytes(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, bool) { return 0; }

void NoteClear(HostTarget* target, Blitter::Rect r, bool color) {
  reference::Clear& c = g_out->clear[g_out->clears++];
  c.color = color;
  c.source = target == &g_source_target;
  c.rect = {r.x, r.y, r.width, r.height};
}
void ClearColorRect(HostTarget* target, Blitter::Rect r, const float*) { NoteClear(target, r, true); }
void ClearDepthStencilRect(HostTarget* target, Blitter::Rect r, bool, float, bool, uint8_t) {
  NoteClear(target, r, false);
}

#include "nxr_host_resolve.inc"

}  // namespace

ITextureView* ResolvedTexture::SliceView(uint32_t) { return view ? &g_slice_view : nullptr; }
ITextureView* ResolvedTexture::PackedSliceView(IRenderDevice*, uint32_t) {
  return packed_view ? &g_packed_view : nullptr;
}

void Blitter::Copy(IDeviceContext*, ITextureView* source, Source kind, const Rect& from, ITextureView* target,
                   const Rect& to, const Options& options) {
  (void)source;
  reference::Copy& c = g_out->copy[g_out->copies++];
  c.kind = int(kind);
  c.packed = target == &g_packed_view;
  c.from = {from.x, from.y, from.width, from.height};
  c.to = {to.x, to.y, to.width, to.height};
  c.swap = options.swap_red_blue;
  c.float_7e3 = options.float_7e3;
  c.fixed16 = options.fixed16;
  c.float24 = options.depth_float24;
  c.scale = options.scale;
}

}  // namespace native_x_renderer

namespace reference {

void nxr_execute_resolve(const ResolveIn& in, ResolveOut& out) {
  using namespace native_x_renderer;
  out = ResolveOut();
  g_out = &out;
  g_in = &in;
  g_stats.skipped_resolves = 0;
  HostTarget& s = g_source_target;
  s = HostTarget();
  s.srv = &g_source_view;
  s.stencil_srv = in.source_stencil ? &g_stencil_view : nullptr;
  s.width = in.source_width, s.height = in.source_height;
  s.guest_width = in.source_guest_width, s.guest_height = in.source_guest_height;
  s.depth = in.source_depth, s.depth_float24 = in.source_float24, s.reduced = in.source_reduced;
  s.shadow = in.source_shadow;
  s.scale = {in.source_scale_x, in.source_scale_y};
  g_depth_target = HostTarget();
  g_depth_target.depth = in.depth_is_depth;
  g_texture = ResolvedTexture();
  g_texture.guest_width = in.texture_guest_width, g_texture.guest_height = in.texture_guest_height;
  g_texture.width = in.texture_width, g_texture.height = in.texture_height;
  g_texture.scale = {in.texture_scale_x, in.texture_scale_y};
  g_texture.read_packed = in.texture_read_packed;
  g_texture.view = in.texture_view;
  g_texture.packed_view = in.texture_packed_view;

  Command c;
  c.r[1] = in.flags, c.r[5] = in.level, c.r[6] = in.slice;
  c.surfaces[0].object = 1;
  c.surfaces[0].width = in.surface_width, c.surfaces[0].height = in.surface_height;
  c.surfaces[0].depth = in.surface_depth;
  c.surfaces[0].info = in.surface_format << 16;
  if (in.flags & 0x200) c.surfaces[4].object = 2;
  c.has_color = in.has_color;
  c.has_texture = in.has_texture, c.has_source_rect = in.has_source_rect, c.has_dest_point = in.has_dest_point;
  for (int i = 0; i < 6; ++i) c.fetch[i] = in.fetch[i];
  for (int i = 0; i < 4; ++i) c.source_rect[i] = in.source_rect[i];
  c.dest_point = {in.dest_point[0], in.dest_point[1]};
  c.dest_info = in.dest_info;
  execute_resolve(c);
  out.skipped = g_stats.skipped_resolves != 0;
  out.packed_written = g_texture.packed_written;
  const ResolvedTexture::GuestLayout& l = g_texture.last_layout;
  out.layout = l.valid;
  out.layout_address = l.address, out.layout_width = l.width, out.layout_height = l.height;
  out.layout_pitch = l.pitch, out.layout_format = l.guest_format, out.layout_endian = l.endian;
  out.layout_slice = l.slice, out.layout_tiled = l.tiled;
  out.layout_scale_x = l.scale_x, out.layout_scale_y = l.scale_y;
}

}  // namespace reference
