// The calls of ClearF and Resolve read from guest memory (task T-0041). calls.h has the rules.
#include "calls.h"

#include <bit>

#include "../../device/src/context.h"
#include "resolved_textures.h"

namespace bf::render::draw {
namespace dev = bf::device;

namespace {

// The device's own fields that the plans read and the native state does not hold.
constexpr uint32_t kFlags10940 = 10940, kFlags10943 = 10943, kTileMask = 12716, kTilingSurfaces = 12736,
                   kTileCount = 12756, kTileRects = 12760, kTileOffsets = 13000, kTilingWidth = 13188,
                   kTilingHeight = 13192;

ClearRect read_rect(const dev::Guest& guest, uint32_t at) {
  ClearRect r;
  r.x1 = int32_t(guest.load32(at));
  r.y1 = int32_t(guest.load32(at + 4));
  r.x2 = int32_t(guest.load32(at + 8));
  r.y2 = int32_t(guest.load32(at + 12));
  return r;
}

void read_color(const dev::Guest& guest, uint32_t at, float (&out)[4]) {
  for (uint32_t i = 0; i < 4; ++i) out[i] = std::bit_cast<float>(guest.load32(at + 4 * i));
}

}  // namespace

ClearArgs clear_args(const dev::Args& registers, double f1) {
  ClearArgs a;
  a.device = registers.w(0);
  a.flags = registers.w(1);
  a.rect = registers.w(2);
  a.color = registers.w(3);
  a.z = std::bit_cast<float>(dev::narrow(f1));
  a.stencil = registers.w(5);  // r8: f1 took the place of r7
  return a;
}

ResolveArgs resolve_args(const dev::Args& registers, double f1, uint32_t stack, const dev::Guest& guest) {
  ResolveArgs a;
  a.device = registers.w(0);
  a.flags = registers.w(1);
  a.rect = registers.w(2);
  a.texture = registers.w(3);
  a.point = registers.w(4);
  a.level = registers.w(5);
  a.slice = registers.w(6);
  a.color = registers.w(7);
  a.z = std::bit_cast<float>(dev::narrow(f1));
  a.stencil = guest.load32(stack + kResolveStencilOnStack);
  a.parameters = guest.load32(stack + kResolveParametersOnStack);
  return a;
}

SurfaceWords read_surface_words(const dev::Guest& guest, uint32_t surface) {
  SurfaceWords s;
  s.address = surface;
  if (!surface) return s;
  s.format = guest.load32(surface + SurfaceWords::kFormat);
  s.size = guest.load32(surface + SurfaceWords::kSize);
  return s;
}

ResolveSurface read_resolve_surface(const dev::Guest& guest, uint32_t surface) {
  ResolveSurface s;
  s.address = surface;
  if (surface) s.multisample = guest.load16(surface + ResolveSurface::kMultisample);
  return s;
}

TilingWords read_tiling(const dev::Guest& guest, uint32_t device) {
  TilingWords t;
  t.flags_10940 = guest.load8(device + kFlags10940);
  t.flags_10943 = guest.load8(device + kFlags10943);
  t.mask = guest.load32(device + kTileMask);
  for (uint32_t i = 0; i < 5; ++i) t.surfaces[i] = guest.load32(device + kTilingSurfaces + 4 * i);
  t.count = guest.load32(device + kTileCount);
  for (uint32_t i = 0; i < kMaxTiles; ++i) {
    t.rects[i] = read_rect(guest, device + kTileRects + 16 * i);
    t.offsets[i][0] = int32_t(guest.load32(device + kTileOffsets + 8 * i));
    t.offsets[i][1] = int32_t(guest.load32(device + kTileOffsets + 8 * i + 4));
  }
  t.width = int32_t(guest.load32(device + kTilingWidth));
  t.height = int32_t(guest.load32(device + kTilingHeight));
  return t;
}

ClearRead read_clear(const dev::Guest& guest, const dev::State& state, const ClearArgs& args) {
  ClearRead r;
  SurfaceWords surfaces[5];
  for (uint32_t i = 0; i < 5; ++i) surfaces[i] = read_surface_words(guest, state.targets.surface.value[i]);
  r.device = clear_device(state, surfaces, read_tiling(guest, args.device));

  ClearCall& c = r.call;
  c.flags = args.flags;
  c.has_rect = args.rect != 0;
  if (c.has_rect) c.rect = read_rect(guest, args.rect);
  c.has_color = args.color != 0;
  if (c.has_color) {
    read_color(guest, args.color, c.color);
    r.color_unaligned = (args.color & 15u) != 0;
  }
  c.z = args.z;
  c.stencil = args.stencil;
  return r;
}

ResolveRead read_resolve(const dev::Guest& guest, const dev::State& state, const ResolveArgs& args) {
  ResolveRead r;
  for (uint32_t i = 0; i < 5; ++i) r.device.surfaces[i] = read_resolve_surface(guest, state.targets.surface.value[i]);
  r.device.flags_10940 = guest.load8(args.device + kFlags10940);
  for (uint32_t i = 0; i < 5; ++i) r.device.tiling_surfaces[i] = guest.load32(args.device + kTilingSurfaces + 4 * i);

  ResolveCall& c = r.call;
  c.flags = args.flags;
  c.has_rect = args.rect != 0;
  if (c.has_rect) c.rect = read_rect(guest, args.rect);
  r.texture_missing = args.texture == 0;
  if (!r.texture_missing) {
    for (uint32_t i = 0; i < 6; ++i) c.destination.fetch[i] = guest.load32(args.texture + ResolveTexture::kFetch + 4 * i);
  }
  c.has_point = args.point != 0;
  if (c.has_point) {
    c.point[0] = int32_t(guest.load32(args.point));
    c.point[1] = int32_t(guest.load32(args.point + 4));
  }
  c.level = args.level;
  c.slice = args.slice;
  // Resolve reads the color only for its clear (flag 0x100), with lvx. Without a pointer it is all zero.
  c.has_color = args.color != 0;
  if (c.has_color && (args.flags & 0x100u)) read_color(guest, args.color & ~15u, c.color);
  c.z = args.z;
  c.stencil = args.stencil;
  r.parameters = args.parameters != 0;
  return r;
}

RangeNote announcement_note(uint32_t address, uint32_t size, bf::resources::Source source) {
  RangeNote n;
  if (!size || source == bf::resources::Source::kResolve) return n;
  n.note = true;
  n.cpu_write = true;
  if (source == bf::resources::Source::kNewMemory) {
    // Its own bytes alone: the small blocks beside it in the page belong to others.
    n.first = address;
    n.size = size;
    return n;
  }
  resolve_page_range(address, size, n.first, n.size);
  return n;
}

}  // namespace bf::render::draw
