// What a ClearF does on the host (task T-0041, point 3). clear.h has the rules; the original is
// src/d3d/c1094/clear.cpp (8217F260, 8217EBB0, 8217E648).
#include "clear.h"

#include <bit>
#include <cstring>

#include "../../device/src/state.h"

namespace bf::render::draw {

namespace {

namespace dev = bf::device;

// The device places ClearF reads, as the native state keeps them (T-0040).
static_assert(decltype(dev::View::viewport)::kOffset == 12656, "the viewport floats are at +12656");
static_assert(decltype(dev::View::scissor_enable)::kOffset == 11864, "the scissor enable is at +11864");
static_assert(decltype(dev::View::scissor)::kOffset == 12684, "the scissor as given is at +12684");
static_assert(decltype(dev::Targets::surface)::kOffset == 12448, "the surfaces are at +12448");

// Wrapping addition, as the original's add.
int32_t add(int32_t a, int32_t b) { return int32_t(uint32_t(a) + uint32_t(b)); }

// The test of 8217F260 and 8217E648: the tiling path applies when bit 0x10 of +10940 is set, or bit 0x20 is set
// and every bound surface is the one BeginTiling was given.
bool surfaces_match_tiling(const ClearDevice& device) {
  const TilingWords& t = device.tiling;
  if (t.flags_10940 & 0x10) return true;
  if (!(t.flags_10940 & 0x20)) return false;
  for (uint32_t i = 0; i < 5; ++i) {
    if (t.surfaces[i] != device.surfaces[i].address && device.surfaces[i].bound()) return false;
  }
  return true;
}

// 8217E648 for one surface, without its packets: the ops it clears.
void clear_surface(const ClearDevice& device, uint32_t flags, int32_t index, const ClearRect& r, ClearPlan& plan) {
  ClearOp op;
  op.target = index;
  op.color = index != -1;
  op.depth = (flags & 0x10) != 0;
  op.stencil = (flags & 0x20) != 0;
  const bool depth = (flags & 0x30) != 0;
  if (!surfaces_match_tiling(device)) {
    op.rect = r;
    // Only the depth surface, with neither depth nor stencil asked: the original draws and nothing is written.
    if (op.color || depth) plan.ops.push_back(op);
    return;
  }
  const TilingWords& t = device.tiling;
  uint32_t mask = t.mask;
  if ((t.flags_10943 & 0x20) && (t.flags_10940 & 0x40)) {
    const uint32_t first = mask & 0x15555555u;
    if (first != 0) {
      if (depth) {
        // The whole rectangle once, at the first tile's offset, depth and stencil only (its EDRAM mode is 5).
        ClearOp pass = op;
        pass.color = false;
        pass.rect = r;
        pass.predicated = true;
        pass.predication = first;
        pass.offset[0] = t.offsets[0][0];
        pass.offset[1] = t.offsets[0][1];
        plan.ops.push_back(pass);
      }
      mask &= 0xEAAAAAAAu;
    }
  }
  const uint32_t count = t.count < kMaxTiles ? t.count : kMaxTiles;
  for (uint32_t i = 0; i < count; ++i) {
    const ClearRect& tile = t.rects[i];
    ClearRect c;
    c.x1 = r.x1 > tile.x1 ? r.x1 : tile.x1;
    c.y1 = r.y1 > tile.y1 ? r.y1 : tile.y1;
    c.x2 = r.x2 < tile.x2 ? r.x2 : tile.x2;
    c.y2 = r.y2 >= tile.y2 ? tile.y2 : r.y2;
    if (c.x1 >= c.x2 || c.y1 >= c.y2) continue;
    const uint32_t bits = (3u << (2 * i)) & mask;
    if (bits == 0) continue;
    // Only the depth surface, with neither depth nor stencil asked: nothing is written, as above.
    if (!op.color && !depth) continue;
    ClearOp part = op;
    part.rect = c;
    part.predicated = true;
    part.predication = bits;
    part.offset[0] = t.offsets[i][0];
    part.offset[1] = t.offsets[i][1];
    plan.ops.push_back(part);
  }
}

}  // namespace

ClearDevice clear_device(const dev::State& state, const SurfaceWords (&surfaces)[5], const TilingWords& tiling) {
  ClearDevice d;
  for (uint32_t i = 0; i < 4; ++i) {
    d.viewport[i] = state.view.viewport.value[i];
    d.scissor[i] = int32_t(state.view.scissor.value[i]);
  }
  d.scissor_enable = state.view.scissor_enable.value;
  for (uint32_t i = 0; i < 5; ++i) {
    d.surfaces[i] = surfaces[i];
    d.surfaces[i].address = state.targets.surface.value[i];
  }
  d.tiling = tiling;
  return d;
}

int32_t ppc_float_to_int(uint32_t bits) {
  const float f = std::bit_cast<float>(bits);
  if (f != f) return INT32_MIN;
  if (f >= 2147483648.0f) return INT32_MAX;
  if (f < -2147483648.0f) return INT32_MIN;
  return int32_t(f);
}

ClearPlan plan_clear(const ClearDevice& device, const ClearCall& call) {
  ClearPlan plan;
  if (call.has_color) std::memcpy(plan.color, call.color, sizeof(plan.color));
  plan.z = call.z;
  plan.stencil = uint8_t(call.stencil);

  // 8217F260: the rectangle when none is given.
  ClearRect rect = call.rect;
  if (!call.has_rect) {
    const SurfaceWords* surface = device.surfaces[0].bound() ? &device.surfaces[0] : &device.surfaces[4];
    if (!surface->bound()) return plan;  // the original reads through a null pointer here
    rect.x1 = 0;
    rect.y1 = 0;
    rect.x2 = int32_t(((surface->size >> 18) & 0x3FFF) + 1);
    rect.y2 = int32_t(((surface->size >> 3) & 0x7FFF) + 1);
    if (surfaces_match_tiling(device)) {
      rect.x2 = device.tiling.width;
      rect.y2 = device.tiling.height;
    }
  }

  // 8217EBB0: the flags, then the rectangle clipped to the viewport and the scissor.
  uint32_t flags = call.flags;
  if (!device.surfaces[4].bound()) {
    flags &= ~0xF0u;
    if (flags == 0) return plan;
  }
  const int32_t vx = ppc_float_to_int(device.viewport[0]);
  const int32_t vy = ppc_float_to_int(device.viewport[1]);
  const int32_t vw = ppc_float_to_int(device.viewport[2]);
  const int32_t vh = ppc_float_to_int(device.viewport[3]);
  ClearRect r;
  r.x1 = rect.x1 > vx ? rect.x1 : vx;
  r.y1 = rect.y1 > vy ? rect.y1 : vy;
  const int32_t right = add(vw, vx);
  r.x2 = rect.x2 < right ? rect.x2 : right;
  const int32_t bottom = add(vh, vy);
  r.y2 = rect.y2 < bottom ? rect.y2 : bottom;
  if (device.scissor_enable != 0) {
    r.x1 = r.x1 > device.scissor[0] ? r.x1 : device.scissor[0];
    r.y1 = r.y1 > device.scissor[1] ? r.y1 : device.scissor[1];
    r.x2 = r.x2 < device.scissor[2] ? r.x2 : device.scissor[2];
    r.y2 = r.y2 < device.scissor[3] ? r.y2 : device.scissor[3];
  }
  if (r.x2 <= r.x1 || r.y2 <= r.y1) return plan;

  if ((flags & 0xF) == 0) {
    clear_surface(device, flags, -1, r, plan);
    return plan;
  }
  for (uint32_t i = 0; i < 4; ++i) {
    if (!((1u << i) & flags) || !device.surfaces[i].bound()) continue;
    clear_surface(device, flags, int32_t(i), r, plan);
    flags &= ~0xF0u;  // depth and stencil go with the first target only
  }
  return plan;
}

}  // namespace bf::render::draw
