// Targets, the depth surface, the viewport and the scissor (task T-0040). The original bodies are src/d3d/c1079,
// c1084 and c1085.
#include "context.h"

namespace bf::device {
namespace {

// Tiling is T-0041's. The native device reads what it set.
bool surfaces_tiled(const Context& c, uint8_t flags) {
  if (flags & 0x10) return true;
  if (!(flags & 0x20)) return false;
  for (uint32_t i = 0; i < 5; ++i) {
    const uint32_t now = c.state.targets.surface.value[i];
    if (now && c.guest.load32(c.device() + at::kTiledSurfaces + 4 * i) != now) return false;
  }
  return true;
}

// Bit 0 of +10940: the library's draws go out once for each tile. Only the bridge needs it.
void update_per_tile(Context& c) {
  if (!c.mirrors()) return;
  bool on = false;
  if (!c.guest.load32(c.device() + at::kPredicatedPackets)) {
    const uint8_t flags = c.guest.load8(c.device() + at::kFlags0);
    on = !(flags & 8) && !(flags & 4) && !c.guest.load8(c.device() + at::kDrawFlagsIndex) &&
         surfaces_tiled(c, flags);
  }
  c.put_flag(at::kFlags0, 1, on);
}

void apply_color_mask(Context& c, uint32_t target) {
  auto& t = c.state.targets;
  const uint32_t shift = 4 * target;
  const uint32_t given = t.color_write.value[target];
  const uint32_t used = t.surface.value[target] ? given : 0u;
  c.put(t.color_write, target, given);
  c.put(t.color_mask, insert(t.color_mask.value, used << shift, 0xFu << shift));
  c.mark(dirty::bit(37));
}

uint32_t scissor_word(uint32_t word, uint32_t x, uint32_t y) {
  return insert(insert(word, y << 16, 0x7FFF0000), x, 0x7FFF);
}

// 0x821614A0: the viewport cut to the target, the scissor again, and the transform.
void apply_viewport(Context& c, double x, double y, double width, double height, double near_z, double far_z) {
  auto& t = c.state.targets;
  uint32_t surface = t.surface.value[0];
  if (!surface) {
    surface = t.surface.value[kDepthSurface];
    if (!surface) return;
  }
  int32_t limit_x, limit_y;
  if (surfaces_tiled(c, c.guest.load8(c.device() + at::kFlags0))) {
    limit_x = int32_t(c.guest.load32(c.device() + at::kTiledWidth));
    limit_y = int32_t(c.guest.load32(c.device() + at::kTiledHeight));
  } else {
    const uint32_t size = c.guest.load32(surface + 36);
    limit_x = int32_t(((size >> 18) & 0x3FFF) + 1);
    limit_y = int32_t(((size >> 3) & 0x7FFF) + 1);
  }
  const uint32_t ix = uint32_t(truncate32(x)), iy = uint32_t(truncate32(y));
  int32_t end_x = int32_t(uint32_t(truncate32(width)) + ix);
  int32_t end_y = int32_t(uint32_t(truncate32(height)) + iy);
  if (end_x >= limit_x) end_x = limit_x;
  if (end_y >= limit_y) end_y = limit_y;
  int32_t cut_width = int32_t(uint32_t(end_x) - ix), cut_height = int32_t(uint32_t(end_y) - iy);
  if (cut_width < 0 || cut_height < 0) cut_width = cut_height = 0;

  auto& v = c.state.view;
  const double fw = double(float(double(int64_t(cut_width))));
  const double fh = double(float(double(int64_t(cut_height))));
  c.put(v.viewport, 0, narrow(x));
  c.put(v.viewport, 1, narrow(y));
  c.put(v.viewport, 2, narrow(fw));
  c.put(v.viewport, 3, narrow(fh));
  c.put(v.viewport, 4, narrow(near_z));
  c.put(v.viewport, 5, narrow(far_z));
  c.put(v.viewport_flag, 0);
  set_scissor(c, v.scissor.value[0], v.scissor.value[1], v.scissor.value[2], v.scissor.value[3]);

  const double half_width = fmuls(fw, 0.5), half_height = fmuls(fh, 0.5);
  c.put(v.transform, 0, narrow(half_width));
  c.put(v.transform, 1, narrow(fadds(half_width, x)));
  c.put(v.transform, 2, narrow(-half_height));
  c.put(v.transform, 3, narrow(fadds(half_height, y)));
  c.put(v.transform, 4, narrow(fsubs(far_z, near_z)));
  c.put(v.transform, 5, narrow(near_z));
  c.mark(0x07E00000);
}

// 0x82161120: the surface that gives the size.
void size_from(Context& c, uint32_t surface) {
  auto& t = c.state.targets;
  const uint32_t format = c.guest.load32(surface + 24);
  const uint32_t samples = (format >> 16) & 3;
  c.put(t.multisample, samples == 0 ? 0u : samples == 1 ? 0x8001u : 0xC003u);
  c.put(t.surface_info, format);
  c.mark(dirty::bit(57));
  c.mark_misc(dirty::bit(36));
  for (uint32_t i = 0; i < 4; ++i) c.put(c.state.view.scissor, i, c.guest.load32(game::kScissorAll + 4 * i));
  set_viewport(c, game::kViewportAll);
}

}  // namespace

void set_scissor(Context& c, uint32_t left, uint32_t top, uint32_t right, uint32_t bottom) {
  auto& v = c.state.view;
  int32_t x0 = truncate32(widen(v.viewport.value[0]));
  int32_t y0 = truncate32(widen(v.viewport.value[1]));
  int32_t x1 = int32_t(uint32_t(truncate32(widen(v.viewport.value[2]))) + uint32_t(x0));
  int32_t y1 = int32_t(uint32_t(truncate32(widen(v.viewport.value[3]))) + uint32_t(y0));
  c.put(v.scissor, 0, left);
  c.put(v.scissor, 1, top);
  c.put(v.scissor, 2, right);
  c.put(v.scissor, 3, bottom);
  if (v.scissor_enable.value) {
    if (x0 <= int32_t(left)) x0 = int32_t(left);
    if (y0 <= int32_t(top)) y0 = int32_t(top);
    if (x1 >= int32_t(right)) x1 = int32_t(right);
    if (y1 >= int32_t(bottom)) y1 = int32_t(bottom);
  }
  c.put(v.window_scissor, 0, scissor_word(v.window_scissor.value[0], uint32_t(x0), uint32_t(y0)));
  c.put(v.window_scissor, 1, scissor_word(v.window_scissor.value[1], uint32_t(x1), uint32_t(y1)));
  // The scissor has no dirty bit, the library sends it at once. For the library's draws the bridge asks it to.
  if (c.mode == Mode::kBridge) c.call(game::kWindowScissorPackets, c.device(), x0, y0, x1, y1);
}

void set_viewport(Context& c, uint32_t viewport) {
  auto whole = [&](uint32_t at) { return double(float(double(c.guest.load32(viewport + at)))); };
  const double near_z = widen(c.guest.load32(viewport + 16)), far_z = widen(c.guest.load32(viewport + 20));
  apply_viewport(c, whole(0), whole(4), whole(8), whole(12), near_z, far_z);
}

void set_render_target(Context& c, uint32_t index, uint32_t surface) {
  auto& t = c.state.targets;
  c.put(t.surface, index, surface);
  if (surface) {
    const uint32_t reg = index ? index + 1 : 0;
    uint32_t info = c.guest.load32(surface + 28);
    c.put(t.info, reg, info);
    const uint32_t tag = reg + 0x00020107u;
    const uint32_t mask = c.device() + 8 * uint32_t(int32_t(tag) >> 16);
    c.guest.or64(mask, dirty::from_top(tag & 0xFF));
    const uint32_t choice = c.get(t.format_choice, index);
    c.put(t.format_choice, index, choice);
    if (c.get(t.surface, index)) {
      info = c.get(t.info, reg);
      const uint32_t format = (info >> 16) & 0xF;
      if ((format == 2 || format == 3 || format == 10 || format == 12) && ((info >> 19) & 1) != choice) {
        const uint32_t below = choice - 1;
        const uint32_t when_clear = (((format >> 1) - 3) & below) << 16;
        const uint32_t when_set = ((format + 3) << 17) & (~below << 16);
        c.put(t.info, reg, insert(info, when_set | when_clear, 0x000F0000));
        c.guest.or64(mask, dirty::from_top(tag & 0xFF));
      }
    }
  }
  if (index == 0) {
    c.state.color_format_off_for_depth_only = false;
    c.put_flag(at::kFlags3, 8, false);
    if (surface) {
      const uint32_t format = (c.guest.load32(surface + 28) >> 16) & 0xF;
      if (format == 5 || format == 7 || format == 15) {
        c.state.color_format_off_for_depth_only = true;
        c.put_flag(at::kFlags3, 8, true);
        c.mark(dirty::kPixelProgram);
      }
      size_from(c, surface);
    } else if (const uint32_t depth = t.surface.value[kDepthSurface]) {
      size_from(c, depth);
    }
    update_per_tile(c);
    apply_color_mask(c, 0);
  } else if (index < kRenderTargets) {
    apply_color_mask(c, index);
  }
}

void set_depth_surface(Context& c, uint32_t surface) {
  auto& t = c.state.targets;
  auto& d = c.state.depth;
  c.put(t.surface, kDepthSurface, surface);
  if (surface) {
    if (!t.surface.value[0]) size_from(c, surface);
    c.put(t.info, 1, c.guest.load32(surface + 28));
    const uint32_t early = c.guest.load32(surface + 32);
    c.put(d.early, early);
    c.state.early_depth_allowed = early & 1;
    c.put_flag(at::kFlags2, 0x20, early & 1);
    if ((c.guest.load8(c.device() + at::kFlags3) & 0x20) &&
        surfaces_tiled(c, c.guest.load8(c.device() + at::kFlags0))) {
      const uint32_t pitch = c.guest.load32(c.device() + at::kTiledPitch);
      c.put(t.surface_info, insert(t.surface_info.value, pitch << 18, 0xFFFC0000u));
    }
    c.mark(dirty::bit(55) | dirty::kHiz | dirty::kEarlyDepth);
  } else {
    c.put(d.early, d.early.value & ~0xFu);
    c.state.early_depth_allowed = false;
    c.put_flag(at::kFlags2, 0x20, false);
    c.mark(dirty::kHiz);
  }
  update_per_tile(c);

  c.put(d.depth_enable, d.depth_enable.value);
  c.put(d.stencil_enable, d.stencil_enable.value);
  uint32_t control = insert(d.control.value, (surface ? d.depth_enable.value : 0u) << 1, 2);
  control = insert(control, surface ? d.stencil_enable.value : 0u, 1);
  c.put(d.control, control);
  c.mark(dirty::kDepthControl | dirty::kEarlyDepth);
}

}  // namespace bf::device
