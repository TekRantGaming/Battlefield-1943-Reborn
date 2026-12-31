// What a draw takes from the native state (task T-0040). The rules are those of the library's draw
// (src/d3d/c1095/draw.cpp, c1093/update_state.cpp, c1092/depth_state.cpp), with no packet.
//
// Nothing here stores into guest memory, also not for the bridge. The library's draw works the same words out
// itself, and it loads the vertex program again only when it finds the mode word not changed yet.
#include "draw_state.h"

#include <algorithm>
#include <bit>

namespace bf::device {
namespace {

constexpr uint32_t kMustAgree = 0x000603FF;  // the program bits that make the library link the two programs

// The float constants that a shader keeps in its own memory.
void apply_literals(Context& c, uint32_t header, uint32_t entry, uint32_t base) {
  Guest& g = c.guest;
  const uint32_t offset = g.load32(header + 20 + 8 * entry);
  if (!offset) return;
  const uint32_t list = header + offset;
  uint32_t at = list + 20;
  const uint32_t end = at + g.load32(list + 16);
  auto& to = c.state.sent.constants;
  while (at < end) {
    const uint32_t count = g.load16(at + 2);
    if (!count) return;
    const uint32_t first = 4 * uint32_t(g.load16(at));
    // The GPU reads physical memory.
    const uint32_t from = 0xA0000000u | (gpu_address(g.load32(at + 4) + base) & 0x1FFFFFFF);
    const uint32_t words = first >= to.size() ? 0 : std::min<uint32_t>(count, uint32_t(to.size()) - first);
    g.load_words(from, to.data() + first, words);
    c.state.written.constants(first, words);
    at += 8;
  }
}

// A word that the library's draw changes in the device. In kMirror nothing of the library runs at a draw.
template <uint32_t O>
void keep(Context& c, const Word<O>& field) {
  if (c.mode == Mode::kMirror) c.guest.store32(c.device() + O, field.value);
}

void apply_ownership(Context& c) {
  State& s = c.state;
  for (const OwnershipEvent& event : s.ownership) {
    if (event.kind == OwnershipEvent::kConstants) {
      auto& to = s.sent.constants;
      const uint32_t first = 4 * event.first;
      const uint32_t words = first >= to.size() ? 0 : std::min<uint32_t>(4 * event.count, uint32_t(to.size()) - first);
      c.guest.load_words(event.address, to.data() + first, words);
      s.written.constants(first, words);
      continue;
    }
    const uint32_t vs = event.vertex_shader, ps = event.pixel_shader;
    const uint32_t variant = ps ? 0 : (c.guest.load32(vs + 872) >> 5) & 1;
    s.sent.vertex_shader = vs;
    s.sent.pixel_shader = ps;
    s.sent.vertex_variant = variant;
    s.sent.mode = ps ? 4 : 5;
    apply_literals(c, vs + 872, variant, c.guest.load32(vs + 32));
    if (ps) apply_literals(c, ps + 40, 0, c.guest.load32(ps + 24));
    if (event.has_bool_loop) {
      s.sent.bool_loop = event.bool_loop;
      s.written.bool_loop = true;
    }
  }
  s.ownership.clear();
  s.scratch_used = 0;
}

void early_depth(Context& c) {
  State& s = c.state;
  uint32_t forbids = 0;
  if (const uint32_t ps = s.programs.pixel_shader.value) {
    const uint32_t data = ps + c.guest.load32(ps + 64);
    forbids = (c.guest.load32(data + 48) >> 27) & 1;
  }
  const uint32_t depth = s.depth.control.value;
  const uint32_t depth_on = (depth >> 1) & 1;
  const uint32_t allowed = (s.early_depth_allowed ? 1u : 0u) & depth_on;
  const uint32_t word = insert(s.depth.early.value, allowed, 1);
  const uint32_t forced = s.options.packed.value >> 20;
  const uint32_t compare = (depth >> 4) & 7;
  uint32_t enabled;
  if (!(forced & 2)) {
    enabled = forced & 1;
  } else {
    const bool reversed = word & 0x10;
    const bool fits = reversed ? (compare == 4 || compare == 6 || compare == 2)
                               : (compare == 1 || compare == 3 || compare == 2);
    enabled = word & ~forbids & depth_on & (fits ? 1u : 0u);
    if (depth & 1) {
      enabled &= (!(depth & 0x3800) && !(depth & 0x000E0000)) ? 1u : 0u;
      if (depth & 0x80) enabled &= (!(depth & 0xE0000000u) && !(depth & 0x03800000)) ? 1u : 0u;
    }
  }
  s.depth.early.value = insert(word, enabled << 1, 2);
  keep(c, s.depth.early);
}

void update_programs(Context& c, uint64_t masks) {
  State& s = c.state;
  Guest& g = c.guest;
  if (masks & dirty::kEarlyDepth) early_depth(c);
  const uint32_t vs = s.programs.vertex_shader.value, ps = s.programs.pixel_shader.value;
  if (!vs) return;

  uint32_t variant = 0;
  uint64_t changed = masks;
  bool linked;
  const uint32_t mode = s.programs.mode.value;
  if (!ps) {
    if (g.load32(vs + 872) & 0x20) variant = 1;
    if ((mode & 7) != 5) {
      changed |= dirty::kVertexProgram;
      s.programs.mode.value = (mode & ~7u) | 5;
      if (s.color_format_off_for_depth_only) s.targets.info.value[0] &= ~0x000F0000u;
    }
    const uint32_t program = vs + g.load32(vs + 896 + 8 * variant) + 872;
    linked = g.load32(program + 20) & 0x1F;
  } else {
    if (masks & dirty::kPixelProgram) {
      apply_literals(c, ps + 40, 0, g.load32(ps + 24));
      if ((mode & 7) != 4) {
        changed |= dirty::kVertexProgram;
        s.programs.mode.value = (mode & ~7u) | 4;
        if (s.color_format_off_for_depth_only) {
          s.targets.info.value[0] = g.load32(s.targets.surface.value[0] + 28);
        }
      }
    }
    const uint32_t vertex_word = g.load32(vs + g.load32(vs + 896) + 872 + 20);
    const uint32_t pixel_word = g.load32(ps + g.load32(ps + 64) + 40 + 20);
    linked = (vertex_word & kMustAgree) != (pixel_word & kMustAgree);
  }
  if (c.mode == Mode::kMirror) {
    keep(c, s.programs.mode);
    g.store32(c.device() + s.targets.info.kOffset, s.targets.info.value[0]);
  }
  if (g.load8(c.device() + at::kFlags2) & 0x80) linked = true;  // the patcher's word (T-0043)
  // The vertex program is loaded again when it changed, or, for linked programs, the pixel program.
  const uint64_t reload = linked ? dirty::kVertexProgram | dirty::kPixelProgram : dirty::kVertexProgram;
  if (changed & reload) apply_literals(c, vs + 872, 0, g.load32(vs + 32));
  s.sent.vertex_shader = vs;
  s.sent.pixel_shader = ps;
  s.sent.vertex_variant = variant;
  s.sent.mode = s.programs.mode.value;
}

}  // namespace

void take_ownership(Context& c) { apply_ownership(c); }

void start_recording(Sent& sent) {
  auto forget = [](auto& list) { list.fill(kUnsent); };
  forget(sent.fetch), forget(sent.constants), forget(sent.bool_loop), forget(sent.clip_plane);
}

void apply_recording(Sent& sent, const Sent& recorded) {
  auto merge = [](auto& to, const auto& from) {
    for (uint32_t i = 0; i < to.size(); ++i) {
      if (from[i] != kUnsent) to[i] = from[i];
    }
  };
  merge(sent.fetch, recorded.fetch);
  merge(sent.constants, recorded.constants);
  merge(sent.bool_loop, recorded.bool_loop);
  merge(sent.clip_plane, recorded.clip_plane);
}

void send_kept(Context& c, const Masks& masks) {
  Sent& sent = c.state.sent;
  Written& written = c.state.written;
  auto copy = [&](uint32_t* to, uint32_t from, uint32_t count) { c.guest.load_words(c.device() + from, to, count); };
  // The groups of a mask, the first group in the top bit.
  auto constants = [&](uint64_t mask, uint32_t first, uint32_t from, uint64_t& changed, uint64_t& same) {
    while (mask) {
      const uint32_t group = uint32_t(std::countl_zero(mask));
      const uint64_t bit = (uint64_t(1) << 63) >> group;
      (c.guest.load_group(c.device() + from + 64 * group, &sent.constants[first + 16 * group]) ? changed : same) |= bit;
      mask &= ~bit;
    }
  };
  constants(masks.vertex, 0, at::kVertexConstants, written.vertex, written.same_vertex);
  constants(masks.pixel, 1024, at::kPixelConstants, written.pixel, written.same_pixel);
  for (uint32_t left = uint32_t(masks.fetch); left;) {
    const uint32_t slot = uint32_t(std::countl_zero(left));
    const uint32_t count = uint32_t(std::countl_one(left << slot));
    copy(&sent.fetch[6 * slot], at::kFetchConstants + 24 * slot, 6 * count);
    left &= count >= 32 ? 0 : ~(((1u << count) - 1) << (32 - slot - count));
  }
  written.fetch |= uint32_t(masks.fetch);
  if (masks.misc & dirty::kBoolLoop) {
    copy(sent.bool_loop.data(), at::kBoolLoopConstants, kBoolLoopWords);
    written.bool_loop = true;
  }
  for (uint32_t plane = 0; plane < kClipPlanes; ++plane) {
    if (!(masks.misc & dirty::from_top(plane + 9))) continue;
    for (uint32_t i = 4 * plane; i < 4 * plane + 4; ++i) sent.clip_plane[i] = c.state.raster.clip_plane.value[i];
    written.clip_plane = true;
  }
}

void prepare_draw(Context& c, const Masks& masks) {
  apply_ownership(c);
  send_kept(c, masks);
  if (masks.state & dirty::kProgramWork) update_programs(c, masks.state);
}

}  // namespace bf::device
