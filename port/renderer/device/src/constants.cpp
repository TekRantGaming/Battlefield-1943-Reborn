// Shader constants and the GPU ownership path (docs/renderer-native.md, 4.1; task T-0040). The original bodies
// are src/d3d/c1093, c1095, and 0x8217AF10 to 0x8217B068.
#include "constants.h"

namespace bf::device {
namespace {

constexpr uint32_t kLoadShaders = 0x821802A8;
constexpr uint32_t kBeginConstants = 0x82180220;
constexpr uint32_t kScratchBytes = 1u << 16;  // the first block for the engine's own writes, 4096 vectors
constexpr uint32_t kPhysicalAttributes = 0xB5800000u;
constexpr uint32_t kBoolLoopBytes = 4 * kBoolLoopWords;
constexpr uint32_t kShadowBase = 8960;  // bool and loop constants, counted from the fetch constants

// The fixups of a program, done on the 160 bytes of bool and loop constants that come with the load.
void apply_fixups(Context& c, uint32_t program, uint32_t variant, uint8_t* buffer) {
  Guest& g = c.guest;
  const uint32_t offset = g.load32(program + 20 + 8 * variant);
  if (!offset) return;
  const uint32_t list = program + offset;
  uint32_t at = list + 20;
  const uint32_t end = at + g.load32(list + 16);
  if (at >= end) return;
  auto put = [&](uint32_t to, uint32_t value) {
    if (to > kBoolLoopBytes - 4) return c.host.fault(to);  // the original writes past its 160 bytes here
    value = Guest::swap(value);
    std::memcpy(buffer + to, &value, 4);
  };
  auto get = [&](uint32_t from) {
    uint32_t value = 0;
    if (from <= kBoolLoopBytes - 4) std::memcpy(&value, buffer + from, 4);
    return Guest::swap(value);
  };
  for (;;) {
    const uint32_t count = g.load16(at + 2);
    at += 4;
    if (!count) break;
    at += 4;  // literals: the draw reads them
    if (at >= end) return;
  }
  for (;;) {
    if (at >= end) return;
    const uint32_t count = g.load16(at + 2), reg = g.load16(at);
    at += 4;
    if (!count) break;
    for (uint32_t i = 0; i < count; ++i) put(reg - kShadowBase + 4 * i, g.load32(at + 4 * i));
    at += 4 * count;
  }
  while (at < end) {
    uint32_t count = g.load16(at + 2);
    uint32_t to = g.load16(at) - kShadowBase;
    at += 4;
    if (!count) return;
    do {
      const uint32_t keep = g.load32(at);
      count -= 2;
      put(to, (get(to) & keep) | g.load32(at + 4));
      at += 8;
      to += 4;
    } while (count);
  }
}

}  // namespace

void set_float_constants(Context& c, uint32_t area, uint32_t mask, uint32_t start, uint32_t data, uint32_t count,
                         uint64_t dirty_bits) {
  uint32_t to = c.device() + ((start + (area >> 4)) << 4);
  uint8_t bytes[64];
  if (count > 3) {
    for (uint32_t groups = ((count - 4) >> 2) + 1; groups; --groups) {
      // All four are read before any is stored, which matters when the two ranges overlap.
      c.guest.read(data, bytes, sizeof(bytes));
      c.guest.write(to, bytes, sizeof(bytes));
      count -= 4;
      data += 64;
      to += 64;
    }
  }
  for (; count; --count) {
    c.guest.read(data, bytes, 16);
    c.guest.write(to, bytes, 16);
    data += 16;
    to += 16;
  }
  c.guest.or64(c.device() + mask, dirty_bits);
}

// Like the original it runs once for a count of 0 and then 2 to the power of 32 times.
void set_bool_constants(Context& c, uint32_t area, uint32_t start, uint32_t data, uint32_t count) {
  do {
    const uint32_t address = c.device() + area + 4 * (start >> 5);
    const uint32_t shift = start & 31;
    const uint32_t value = (c.guest.load32(data) & 1) << shift;
    c.guest.store32(address, (c.guest.load32(address) & ~(1u << shift)) | value);
    data += 4;
    ++start;
  } while (--count);
  c.mark_misc(dirty::kBoolLoop);
}

void set_loop_constants(Context& c, uint32_t area, uint32_t start, uint32_t data, uint32_t count) {
  uint32_t to = c.device() + area + 4 * start;
  do {
    const uint32_t low = c.guest.load8(data + 3);
    const uint32_t middle = c.guest.load8(data + 7);
    const uint32_t high = c.guest.load8(data + 11);
    c.guest.store32(to, (high << 16) | (middle << 8) | low);
    data += 16;
    to += 4;
  } while (--count);
  c.mark_misc(dirty::kBoolLoop);
}

void set_clip_plane(Context& c, uint32_t plane, uint32_t data) {
  auto& planes = c.state.raster.clip_plane;
  for (uint32_t i = 0; i < 4; ++i) c.put(planes, 4 * plane + i, c.guest.load32(data + 4 * i));
  c.mark_misc(dirty::from_top(plane + 9));
}

void disown_all(Context& c) {
  for (uint32_t i = 0; i < 5; ++i) c.guest.store64(c.device() + 8 * i, ~uint64_t(0));
}

void note_constant_write(State& s, uint32_t type, uint32_t first, uint32_t count, uint32_t address) {
  if (!address) return;
  OwnershipEvent event;
  event.kind = OwnershipEvent::kConstants;
  event.first = (first - (type << 8)) & 0x1FF;  // as the packet's index holds it
  event.count = count;
  event.address = address;
  s.ownership.push_back(event);
}

uint32_t begin_constant_write(Context& c, uint32_t type, uint32_t first, uint32_t count) {
  if (c.mode == Mode::kPredict) return 0;  // the observer notes the original's answer
  State& s = c.state;
  uint32_t address = 0;
  if (c.mode == Mode::kBridge) {
    address = uint32_t(c.call(kBeginConstants, c.device(), type, first, count));
  } else {
    uint32_t start = (s.scratch + s.scratch_used + 15) & ~15u;
    const uint32_t bytes = 16 * count;
    if (!s.scratch || uint64_t(start - s.scratch) + bytes > s.scratch_bytes) {
      // A larger block. The engine may still write behind its pointers into the old one, so that one stays. All old
      // ones together are smaller than the new one.
      uint32_t size = s.scratch ? 2 * s.scratch_bytes : kScratchBytes;
      while (size < bytes) size *= 2;
      const uint32_t block = uint32_t(c.call(game::kAllocate, size, kPhysicalAttributes));
      if (!block) return 0;
      s.scratch = block;
      s.scratch_bytes = size;
      s.scratch_used = 0;
      start = (block + 15) & ~15u;
    }
    s.scratch_used = start - s.scratch + bytes;
    address = start;
    // The write pointer holds the last word written, as after the original. Over the library's own ring (kMirror) it
    // stays: only the library reads it.
    if (c.mode == Mode::kNative) c.guest.store32(c.device() + at::kWritePointer, start + bytes - 4);
  }
  note_constant_write(s, type, first, count, address);
  return address;
}

void load_shaders(Context& c, uint32_t vertex_shader, uint32_t pixel_shader, uint32_t constants) {
  Guest& g = c.guest;
  const uint32_t vertex_program = vertex_shader + 872, pixel_program = pixel_shader + 40;
  if (!g.load32(c.device() + at::kPredicatedBuffer)) {
    if ((g.load32(vertex_program) & 0x10) || (pixel_shader && (g.load32(pixel_program) & 0x10))) c.host.fault(245);
  }
  const uint32_t variant = pixel_shader ? 0 : (g.load32(vertex_program) >> 5) & 1;

  OwnershipEvent event;
  event.kind = OwnershipEvent::kShaders;
  event.vertex_shader = vertex_shader;
  event.pixel_shader = pixel_shader;
  uint32_t used = g.load32(vertex_shader + g.load32(vertex_program + 24 + 8 * variant) + 872 + 16);
  if (pixel_shader) used |= g.load32(pixel_shader + g.load32(pixel_program + 24) + 40 + 16);
  event.has_bool_loop = used != 0;
  uint8_t buffer[kBoolLoopBytes] = {};
  if (event.has_bool_loop && constants) g.read(constants, buffer, sizeof(buffer));
  apply_fixups(c, vertex_program, variant, buffer);
  if (pixel_shader) apply_fixups(c, pixel_program, 0, buffer);
  for (uint32_t i = 0; i < kBoolLoopWords; ++i) {
    uint32_t word;
    std::memcpy(&word, buffer + 4 * i, 4);
    event.bool_loop[i] = Guest::swap(word);
  }

  if (c.mode == Mode::kBridge) {
    // The library's draws need its packets. It also gives both shaders their fences.
    c.call(kLoadShaders, c.device(), vertex_shader, pixel_shader, constants);
  } else {
    release_resource(c, vertex_shader);
    release_resource(c, pixel_shader);
  }
  c.state.ownership.push_back(event);
}

}  // namespace bf::device
