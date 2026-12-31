// Shaders, the declaration, streams, indices and resources (task T-0040). The original bodies are src/d3d/c1084,
// c1085 and c1093, and 0x821763C8.
#include "context.h"

namespace bf::device {
namespace {

// The second and third runs of a shader's table: words copied, and words changed under a mask.
void apply_defaults(Context& c, uint32_t table) {
  Guest& g = c.guest;
  uint32_t at = table + 20;
  const uint32_t end = at + g.load32(table + 16);
  const uint32_t constants = c.device() + at::kFetchConstants;
  if (at >= end) return;
  do {
    const uint16_t count = g.load16(at + 2);
    at += 4;
    if (!count) break;
    at += 4;  // the literals: draw_state.cpp
  } while (at < end);
  if (at >= end) return;
  do {
    const uint32_t count = g.load16(at + 2), offset = g.load16(at);
    at += 4;
    if (!count) break;
    for (uint32_t i = 0; i < count; ++i) g.store32(constants + offset + 4 * i, g.load32(at + 4 * i));
    at += 4 * count;
  } while (at < end);
  while (at < end) {
    uint16_t left = g.load16(at + 2);
    uint32_t to = constants + g.load16(at);
    at += 4;
    if (!left) return;
    do {
      const uint32_t keep = g.load32(at), set = g.load32(at + 4);
      left = uint16_t(left - 2);  // an odd count never reaches 0, as in the original
      at += 8;
      g.store32(to, (g.load32(to) & keep) | set);
      to += 4;
    } while (left);
  }
}

void apply_table(Context& c, uint32_t header, uint32_t mask_offset) {
  const uint32_t offset = c.guest.load32(header + 20);
  if (!offset) return;
  const uint32_t table = header + offset;
  const uint32_t mask = c.device() + mask_offset;
  c.guest.store64(mask, c.guest.load64(mask) & ~c.guest.load64(table));
  if (c.guest.load64(table + 8)) c.mark_misc(dirty::kBoolLoop);
  apply_defaults(c, table);
}

}  // namespace

// A resource that leaves the device gets the fence, or a record in the command buffer's list (T-0044, T-0045).
void release_resource(Context& c, uint32_t resource) {
  if (!resource) return;
  Guest& g = c.guest;
  if (const uint32_t fence = g.load32(c.device() + at::kFence)) {
    g.store32(resource + 8, fence);
    return;
  }
  if (!(g.load32(c.device() + at::kPendingMask) & g.load32(resource))) return;
  if (c.host.keeps_resource(c.device(), resource)) return;
  uint32_t cursor = g.load32(c.device() + at::kRecordCursor);
  if (cursor >= g.load32(c.device() + at::kRecordLimit)) {
    if (!c.calls_out()) {
      c.unpredicted = true;
      return;
    }
    cursor = uint32_t(c.call(game::kRecordBlock, c.device()));
  }
  g.store32(cursor, resource >> 2);
  g.store32(cursor + 4, 0xFFFFFFFFu);
  g.store32(c.device() + at::kRecordCursor, cursor + 8);
}

uint32_t add_reference(Context& c, uint32_t resource) {
  const uint32_t count = c.guest.atomic_add32(resource + 4, 1);
  if (count == 1) {
    // The first reference of a texture that lives in another one holds that one too.
    const uint32_t common = c.guest.load32(resource);
    if ((common & 0xF) == 4 && (common & 0x40000000u)) add_reference(c, c.guest.load32(resource + 24));
  }
  return count;
}

void set_indices(Context& c, uint32_t buffer) {
  release_resource(c, c.state.geometry.indices.value);
  c.put(c.state.geometry.indices, buffer);
}

void set_pixel_shader(Context& c, uint32_t shader) {
  release_resource(c, c.state.programs.pixel_shader.value);
  c.put(c.state.programs.pixel_shader, shader);
  c.mark(dirty::kPixelProgram | dirty::kEarlyDepth);
  if (shader) apply_table(c, shader + 40, at::kPixelConstantsDirty);
}

void set_vertex_shader(Context& c, uint32_t shader) {
  if (shader) c.mark(dirty::kVertexProgram);
  release_resource(c, c.state.programs.vertex_shader.value);
  c.put(c.state.programs.vertex_shader, shader);
  c.put_flag(at::kFlags2, 0x80, false);
  if (shader && shader + 872) apply_table(c, shader + 872, at::kVertexConstantsDirty);
}

void set_declaration(Context& c, uint32_t declaration) {
  c.put(c.state.programs.declaration, declaration);
  c.mark(dirty::kVertexProgram);
}

void set_stream(Context& c, uint32_t stream, uint32_t buffer, uint32_t offset) {
  Guest& g = c.guest;
  const uint32_t index = 95 - stream;
  const uint32_t group = index / 3, slot = index - group * 3;
  const uint32_t fetch = c.device() + at::kFetchConstants + 24 * group;
  const uint32_t word = g.load32(fetch), kind = word & 3;
  if (!kCompared && kind == 1 && slot && !c.state.every_stream) {
    // Most draws have a stream of the one before. A fetch constant that stays as it is needs not be sent again.
    const uint32_t start = g.load32(buffer + 24) + offset, bytes = g.load32(buffer + 28) - offset;
    if (g.load32(fetch + 8 * slot) == gpu_address(start) &&
        g.load32(fetch + 8 * slot + 4) == insert(bytes, 0x10000000, 0x30000000)) {
      c.state.written.same_fetch |= 0x80000000u >> group;
      return;
    }
  }
  if (kind == 0 || kind == 2) {
    static constexpr uint8_t kZero[24] = {};
    g.write(fetch, kZero, sizeof(kZero));
  }
  g.store32(fetch, (g.load32(fetch) & ~3u) | 1);  // vertex data
  const uint32_t address = g.load32(buffer + 24) + offset;
  const uint32_t size = g.load32(buffer + 28) - offset;
  g.store32(fetch + 8 * slot + 4, insert(size, 0x10000000, 0x30000000));
  g.store32(fetch + 8 * slot, gpu_address(address));
  c.mark_fetch(dirty::from_top(group + 32));
}

}  // namespace bf::device
