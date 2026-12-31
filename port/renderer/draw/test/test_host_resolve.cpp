// The test of Resolve on the host (task T-0041, item 5): our plan of a resolve (src/host_resolve.cpp) against
// NativeXRenderer's own ExecuteResolve and ResolveClears (nxr_host_resolve.cc, taken from local/reborn by run.py).
//
// Random calls (every source, sample bits, the two clear flags, levels and slices, rectangles and points partly or
// wholly outside, every fetch dimension and format, random RB_COPY_DEST_INFO words with the 16 bit copy formats
// often), random source surfaces and their host targets (every scale of the registry's test, reduced and shadow
// targets, depth with and without a stencil view, D24FS8), a depth target or none, and what the registry gives for
// the destination (a view or none, cubes square, a packed view or none), with the D139 switch on and off. Ours runs
// in the order record_resolve runs it, without a device: plan_host_resolve, the registry's texture,
// plan_host_resolve_copy, resolve_writes_packed, note_resolve_layout and resolve_clears. Then every result must be
// NativeXRenderer's: whether the copy is skipped, the texture key asked for, each copy (kind, both host rectangles,
// swap, factor, 7e3 and 16 bit ranges, the packed words' float24), the touch, the packed flag, D155's layout, and each
// clear (color or depth, which target, the rectangle).
//
// Then with --gpu N, N resolves end to end on the GPU, and N new pictures (below).
//
// Usage: test_host_resolve [--rounds N] [--seed N] [--gpu N]. Exit code 0 when every check passed.
#include "other_card.h"
#include "../src/host_resolve.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "reference_host_resolve.h"

using namespace bf::render;
using namespace bf::render::draw;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

std::mt19937 g_rng;
uint32_t rnd(uint32_t n) { return n ? uint32_t(g_rng() % n) : 0; }
int32_t rnd_range(int32_t lo, int32_t hi) { return lo + int32_t(rnd(uint32_t(hi - lo + 1))); }

void check(bool ok, uint32_t round, const char* what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 30) std::printf("FAIL round %u: %s\n", round, what);
  }
}

bool same(const BlitRect& a, const reference::Rect& b) {
  return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

// NativeXRenderer's Blitter::Source of each of our kinds.
int nxr_kind(BlitSource kind) {
  switch (kind) {
    case BlitSource::kColor: return 0;
    case BlitSource::kDepth: return 2;
    case BlitSource::kColorScaled: return 4;
    case BlitSource::kDepthScaled: return 6;
    case BlitSource::kDepthStencilPacked: return 10;
    default: return -1;
  }
}

const RenderScale kScales[] = {{1.0f, 1.0f}, {1.5f, 1.5f}, {2.0f, 1.25f}, {0.75f, 1.0f}, {1.3333f, 1.3333f}};

struct Totals {
  uint64_t copies = 0, scaled = 0, packed = 0, skipped = 0, clears = 0, layouts = 0;
};

void round_once(uint32_t round, Totals& totals) {
  reference::ResolveIn in;
  // The call.
  in.flags = rnd(5) | rnd(16) << 4 | (rnd(2) ? 0x100u : 0u) | (rnd(2) ? 0x200u : 0u) | (!rnd(20) ? 0x2000u : 0u);
  in.level = rnd(6) ? 0 : 1 + rnd(3);
  in.slice = rnd(3) ? 0 : rnd(7);
  in.has_texture = rnd(20) != 0;
  in.has_source_rect = rnd(5) < 3;
  in.has_dest_point = rnd(5) < 2;
  in.has_color = rnd(4) != 0;
  const bool big = rnd(3) == 0;
  const int32_t span = big ? 1400 : 80;
  for (int i = 0; i < 2; ++i) in.source_rect[i] = rnd(6) ? rnd_range(0, span) : rnd_range(-40, span + 40);
  for (int i = 2; i < 4; ++i) {
    in.source_rect[i] = rnd(6) ? in.source_rect[i - 2] + rnd_range(0, span) : rnd_range(-40, span + 40);
  }
  for (int i = 0; i < 2; ++i) in.dest_point[i] = rnd(6) ? rnd_range(0, span / 2) : rnd_range(-40, span + 40);
  for (uint32_t& w : in.fetch) w = uint32_t(g_rng());
  // Mostly 2D or cubes (the dimensions copied to), sizes near the surface's.
  const uint32_t dimension = rnd(6) ? (rnd(3) ? 1u : 3u) : rnd(4);
  in.fetch[5] = (in.fetch[5] & ~(3u << 9)) | dimension << 9;
  const uint32_t tw = 1 + rnd(uint32_t(span)), th = 1 + rnd(uint32_t(span));
  in.fetch[2] = (in.fetch[2] & ~0x3FFFFFFu & ~(0x3Fu << 26)) | (tw - 1) | (th - 1) << 13 | rnd(4) << 26;
  in.dest_info = uint32_t(g_rng());
  if (rnd(2)) in.dest_info = (in.dest_info & ~(0x3Fu << 7)) | (25u + rnd(2)) << 7;
  if (rnd(2)) in.dest_info &= ~(0x3Fu << 16);  // no exponent bias
  // The source surface and its host target.
  in.surface_depth = (in.flags & 7) == 4;
  in.surface_width = 1 + rnd(uint32_t(span));
  in.surface_height = 1 + rnd(uint32_t(span));
  in.surface_format = rnd(16);
  in.has_source = rnd(10) != 0;
  const RenderScale source_scale = kScales[rnd(5)];
  in.source_shadow = rnd(6) == 0;
  in.source_guest_width = rnd(5) ? in.surface_width : 1 + rnd(uint32_t(span));
  in.source_guest_height = rnd(5) ? in.surface_height : 1 + rnd(uint32_t(span));
  in.source_width = source_scale.host_width(in.source_guest_width);
  in.source_height = source_scale.host_height(in.source_guest_height);
  in.source_scale_x = source_scale.x, in.source_scale_y = source_scale.y;
  in.source_depth = in.surface_depth;
  in.source_float24 = in.source_depth && rnd(2);
  in.source_stencil = in.source_depth && rnd(5) != 0;
  in.has_depth = rnd(10) < 7;
  in.depth_is_depth = rnd(10) != 0;
  // What the registry gives: a texture of the fetch's size at its scale (the smaller axis for both in a cube).
  RenderScale texture_scale = kScales[rnd(5)];
  if (dimension == 3) {
    const float s = texture_scale.x < texture_scale.y ? texture_scale.x : texture_scale.y;
    texture_scale = {s, s};
  }
  in.texture_view = rnd(20) != 0;
  in.texture_guest_width = tw, in.texture_guest_height = th;
  in.texture_width = texture_scale.host_width(tw), in.texture_height = texture_scale.host_height(th);
  in.texture_scale_x = texture_scale.x, in.texture_scale_y = texture_scale.y;
  in.texture_read_packed = rnd(3) == 0;
  in.texture_packed_view = rnd(5) != 0;  // also for a cube, where both sides must not use it
  in.fixed16 = rnd(4) != 0;

  reference::ResolveOut want;
  reference::nxr_execute_resolve(in, want);

  // Ours, in record_resolve's order.
  HostResolveCall c;
  c.flags = in.flags, c.level = in.level, c.slice = in.slice;
  c.has_rect = in.has_source_rect;
  for (int i = 0; i < 4; ++i) c.rect[i] = in.source_rect[i];
  c.has_point = in.has_dest_point;
  c.point[0] = in.dest_point[0], c.point[1] = in.dest_point[1];
  c.has_texture = in.has_texture;
  for (int i = 0; i < 6; ++i) c.fetch[i] = in.fetch[i];
  c.dest_info = in.dest_info;
  c.has_color = in.has_color;
  GuestSurface surface;
  surface.object = 1;
  surface.width = in.surface_width, surface.height = in.surface_height;
  surface.depth = in.surface_depth;
  surface.info = in.surface_format << 16;
  Target source;
  source.guest_width = in.source_guest_width, source.guest_height = in.source_guest_height;
  source.width = in.source_width, source.height = in.source_height;
  source.scale = source_scale;
  source.depth = in.source_depth;
  source.depth_float24 = in.source_float24;
  source.kind = in.source_shadow ? TargetKind::kShadow : TargetKind::kRender;
  source.stencil = in.source_stencil ? reinterpret_cast<VkImageView>(uintptr_t(0x10)) : VK_NULL_HANDLE;
  Target depth;
  depth.depth = in.depth_is_depth;
  Target* source_ptr = in.has_source ? &source : nullptr;
  Target* depth_ptr = in.has_depth ? &depth : nullptr;

  HostResolve r = plan_host_resolve(c, surface, source_ptr);
  const bool asked = r.skip == HostResolveSkip::kNone;
  ResolvedTexture texture;
  texture.guest_width = tw, texture.guest_height = th;
  texture.width = in.texture_width, texture.height = in.texture_height;
  texture.scale = texture_scale;
  texture.read_packed = in.texture_read_packed;
  if (asked && !in.texture_view) r.skip = HostResolveSkip::kNoImage;
  int copies = 0;
  bool packed_written = false;
  if (r.skip == HostResolveSkip::kNone) {
    plan_host_resolve_copy(r, c, surface, source, texture, in.fixed16);
    copies = 1;
    if (resolve_writes_packed(r, source, texture) && in.texture_packed_view) {
      copies = 2;
      packed_written = true;
    }
    note_resolve_layout(r, c, texture);
  }

  check((r.skip != HostResolveSkip::kNone) == want.skipped, round, "skipped as NativeXRenderer");
  check(asked == want.asked, round, "the registry asked as NativeXRenderer");
  if (asked && want.asked) {
    check(r.address == want.address && r.format == want.format && r.width == want.width &&
              r.height == want.height && r.slices == want.slices && r.cube == want.cube,
          round, "the texture key");
    check((source.kind == TargetKind::kShadow) == want.shadow, round, "the shadow scale");
  }
  check(copies == want.copies, round, "the copies");
  if (copies && copies == want.copies) {
    const reference::Copy& w = want.copy[0];
    check(!w.packed && nxr_kind(r.kind) == w.kind, round, "the copy's kind");
    check(same(r.from, w.from) && same(r.to, w.to), round, "the copy's rectangles");
    check(r.options.swap_red_blue == w.swap && r.options.scale == w.scale && r.options.float_7e3 == w.float_7e3 &&
              r.options.fixed16 == w.fixed16,
          round, "the copy's options");
    if (copies == 2) {
      const reference::Copy& p = want.copy[1];
      check(p.packed && p.kind == nxr_kind(BlitSource::kDepthStencilPacked), round, "the packed copy");
      check(same(r.from, p.from) && same(r.to, p.to), round, "the packed copy's rectangles");
      check(p.float24 == source.depth_float24 && !p.swap && p.scale == 1.0f && !p.float_7e3 && !p.fixed16, round,
            "the packed copy's options");
    }
    totals.copies += copies;
    totals.scaled += r.scaled;
    totals.packed += copies == 2;
  }
  check((r.skip == HostResolveSkip::kNone) == want.touched, round, "the touch");
  check(packed_written == want.packed_written, round, "the packed flag");
  const ResolvedTexture::GuestLayout& l = texture.last_layout;
  check(l.valid == want.layout, round, "D155's layout set");
  if (l.valid && want.layout) {
    check(l.address == want.layout_address && l.width == want.layout_width && l.height == want.layout_height &&
              l.pitch == want.layout_pitch && l.guest_format == want.layout_format &&
              l.endian == want.layout_endian && l.slice == want.layout_slice && l.tiled == want.layout_tiled &&
              l.scale_x == want.layout_scale_x && l.scale_y == want.layout_scale_y,
          round, "D155's layout");
    ++totals.layouts;
  }
  totals.skipped += r.skip != HostResolveSkip::kNone;

  // The clears.
  ClearPlan plan;
  ClearTargets bound;
  resolve_clears(c, source_ptr, depth_ptr, r.copied, plan, bound);
  check(int(plan.ops.size()) == want.clears, round, "the clears");
  if (int(plan.ops.size()) == want.clears) {
    for (size_t i = 0; i < plan.ops.size(); ++i) {
      const ClearOp& op = plan.ops[i];
      const reference::Clear& w = want.clear[i];
      const Target* target = op.color ? bound.colors[op.target] : bound.depth;
      check(op.color == w.color && (target == source_ptr) == w.source, round, "a clear's target");
      // NativeXRenderer's clears get the rectangle as x, y and a size; ours as edges.
      const bool rect = op.rect.x1 == w.rect.x && op.rect.y1 == w.rect.y &&
                        op.rect.x2 == int32_t(int64_t(w.rect.x) + w.rect.width) &&
                        op.rect.y2 == int32_t(int64_t(w.rect.y) + w.rect.height);
      check(rect, round, "a clear's rectangle");
      check(op.color ? (!op.depth && !op.stencil) : (op.depth && op.stencil), round, "what a clear writes");
    }
    totals.clears += plan.ops.size();
  }
}

// The GPU part: record_resolve end to end. A color target (RGBA8 or RGBA16F) is cleared to one color, resolved into
// the registry's texture (k_8_8_8_8 or k_16_16_16_16_FLOAT) with a random rectangle, point, slice, swap and exponent
// bias, and with flag 0x100 its copied part is cleared to another color after the copy. Read back: every texel of the
// texture inside the copy's host rectangle must hold the first color as the copy converts it, and every texel of the
// target the second color inside the clear's host rectangle and the first outside. The values are exact in both
// formats. In half of the rounds the copy may go into another image (ResolveInto): it must have it exactly when it fills
// the whole texture of one slice, and then the texture's own image is not touched.
uint16_t to_half_exact(float v) {
  // v is a multiple of 1/256 within 0 to 4 here.
  if (v == 0.0f) return 0;
  int e;
  const float m = std::frexp(v, &e);
  return uint16_t((e - 1 + 15) << 10 | uint32_t((m * 2.0f - 1.0f) * 1024.0f));
}

void to_transfer(const backend::Device& device, VkCommandBuffer cmd, VkImage image, uint32_t layer,
                 VkImageLayout from, VkPipelineStageFlags stages, VkAccessFlags access) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = access;
  b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  b.oldLayout = from;
  b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1};
  device.fn.vkCmdPipelineBarrier(cmd, stages, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
}

// The second GPU part: a picture that was just made is 0 wherever nothing was copied to yet, and a later copy takes
// nothing away. Pictures of the same size full of ones are made first and freed, so that the new ones get their memory.
// An array of colors, a cube, or a depth with its packed words; two copies into random slices and places, then every
// texel is read back.
bool same_value(uint32_t got, uint32_t want, bool depth) {
  if (!depth) return got == want;
  float a, b;  // the target may keep 24 bits of it
  std::memcpy(&a, &got, 4);
  std::memcpy(&b, &want, 4);
  return std::fabs(a - b) < 1e-6f;
}

void new_pictures(backend::Device& device, backend::Allocator& allocator, backend::CommandPool& pool, Blitter& blitter,
                  uint32_t rounds) {
  uint64_t empty = 0, written = 0, used_memory = 0;
  for (uint32_t round = 0; round < rounds; ++round) {
    const bool depth = !rnd(3), cube = !depth && rnd(2);
    const float s = rnd(2) ? 1.0f : 1.5f;
    const RenderScale scale{s, s};
    const uint32_t width = 1 + rnd(64), height = cube ? width : 1 + rnd(64), slices = cube ? 6 : 1 + rnd(3);
    std::string error;
    Targets targets;
    ResolvedTextures old, resolved;
    check(targets.create(device, allocator, scale, &error), round, "targets");
    old.create(&device, &allocator, scale);
    resolved.create(&device, &allocator, scale);
    const uint32_t size = (width - 1) << 18 | (height - 1) << 3;
    const GuestSurface surface = read_surface(0x100, depth, width, 0, size);
    Target* source = targets.get(surface);
    check(source != nullptr, round, "the source target");
    if (!source) continue;
    HostResolveCall c;
    c.flags = depth ? 4u : 0u;
    c.has_texture = true;
    const uint32_t format = depth ? 22u : 6u;  // k_24_8, k_8_8_8_8
    c.fetch[1] = (0x1F000000u + 0x1000u * (1 + rnd(64))) | format;
    c.fetch[2] = (width - 1) | (height - 1) << 13 | (slices - 1) << 26;
    c.fetch[5] = (cube ? 3u : 1u) << 9;
    c.dest_info = 6u << 7;
    const HostResolve key = plan_host_resolve(c, surface, source);

    // The memory: full of ones.
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    {
      ResolvedTexture* t = old.get_or_create(key.address, key.format, key.width, key.height, key.slices, key.cube);
      check(t && t->made && (!depth || old.packed_slice_view(*t, 0)), round, "the pictures before");
      if (!t || !t->made) continue;
      VkCommandBuffer cmd = pool.begin();
      const VkClearColorValue ones{{1.0f, 1.0f, 1.0f, 1.0f}};
      const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, slices};
      for (const bool packed : {false, true}) {
        if (packed && !depth) continue;
        resolved_use(cmd, device, *t, packed, TargetUse::kTransferDestination);
        device.fn.vkCmdClearColorImage(cmd, (packed ? t->packed : t->image).handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                       &ones, 1, &all);
      }
      const uint64_t point = pool.submit(cmd);
      check(point && device.graphics.wait(point), round, "submit and wait");
      memory = t->image.memory.memory, offset = t->image.memory.offset;
      old.destroy();
    }

    ResolvedTexture* t = resolved.get_or_create(key.address, key.format, key.width, key.height, key.slices, key.cube);
    check(t && t->made, round, "the new picture");
    if (!t || !t->made) continue;
    t->read_packed = depth;
    used_memory += t->image.memory.memory == memory && t->image.memory.offset == offset;
    const size_t texels = size_t(t->width) * t->height;
    std::vector<uint32_t> want(texels * slices, 0);
    VkCommandBuffer cmd = pool.begin();
    for (int copy = 0; copy < 2; ++copy) {
      ClearPlan reset;
      uint32_t value = 0;
      for (int k = 0; k < 4; ++k) {
        const uint32_t v = 1 + rnd(255);
        reset.color[k] = float(v) / 255.0f;
        value |= v << (8 * k);
      }
      reset.z = float(1 + rnd(255)) / 256.0f;
      reset.stencil = uint8_t(1 + rnd(255));
      if (depth) std::memcpy(&value, &reset.z, 4);
      ClearOp whole;
      whole.target = 0;
      whole.color = !depth, whole.depth = whole.stencil = depth;
      whole.rect = {0, 0, int32_t(width), int32_t(height)};
      reset.ops.push_back(whole);
      ClearTargets bound;
      (depth ? bound.depth : bound.colors[0]) = source;
      record_clear(cmd, device, targets, reset, bound);
      c.slice = rnd(slices);
      c.has_rect = rnd(3) != 0;
      c.rect[0] = rnd_range(0, int32_t(width) - 1), c.rect[1] = rnd_range(0, int32_t(height) - 1);
      c.rect[2] = c.rect[0] + rnd_range(0, 64), c.rect[3] = c.rect[1] + rnd_range(0, 64);
      c.has_point = rnd(2);
      c.point[0] = rnd_range(0, 16), c.point[1] = rnd_range(0, 16);
      const ResolvePlan plan;
      record_resolve(cmd, device, targets, resolved, blitter, plan, c, surface, source, depth ? source : nullptr);
      HostResolve r = plan_host_resolve(c, surface, source);
      plan_host_resolve_copy(r, c, surface, *source, *t);
      for (uint32_t y = 0; y < r.to.height; ++y) {
        for (uint32_t x = 0; x < r.to.width; ++x) {
          want[texels * c.slice + size_t(r.to.y + int32_t(y)) * t->width + size_t(r.to.x) + x] = value;
        }
      }
    }
    backend::Buffer back[2];
    for (const bool packed : {false, true}) {
      if (packed && !depth) continue;
      check(allocator.make_buffer(want.size() * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kReadback,
                                  back[packed]), round, "buffer");
      resolved_use(cmd, device, *t, packed, TargetUse::kTransferSource);
      VkBufferImageCopy region{};
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, slices};
      region.imageExtent = {t->width, t->height, 1};
      device.fn.vkCmdCopyImageToBuffer(cmd, (packed ? t->packed : t->image).handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       back[packed].handle, 1, &region);
    }
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    device.fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr,
                                   0, nullptr);
    const uint64_t point = pool.submit(cmd);
    blitter.close(point);
    check(point && device.graphics.wait(point), round, "submit and wait");
    uint32_t bad = 0, dirty = 0, bad_words = 0;
    for (const bool packed : {false, true}) {
      if (!back[packed].handle) continue;
      allocator.invalidate(back[packed].memory);
      const uint8_t* data = back[packed].data();
      for (size_t i = 0; i < want.size(); ++i) {
        uint32_t got;
        std::memcpy(&got, data + 4 * i, 4);
        if (!want[i]) dirty += got != 0, ++empty;
        else if (packed) bad_words += got == 0, ++written;  // which words, the blit's own test says
        else bad += !same_value(got, want[i], depth), ++written;
      }
      allocator.destroy(back[packed]);
    }
    check(!dirty, round, "a new picture is empty where nothing was copied to");
    check(!bad, round, "both copies are there");
    check(!bad_words, round, "both copies' packed words are there");
    device.graphics.wait_idle();
    resolved.destroy();
    targets.destroy();
  }
  check(!rounds || used_memory * 4 > rounds, 0, "new pictures get used memory");
  std::printf("new pictures: %u rounds, %llu in used memory, %llu texels empty, %llu copied to\n", rounds,
              (unsigned long long)used_memory, (unsigned long long)empty, (unsigned long long)written);
}

int run_gpu(uint32_t rounds) {
  backend::Instance instance;
  backend::InstanceConfig ic;
  other_card(ic);
  ic.application = "bf host resolve test";
  ic.surfaces = false;
  std::string error;
  backend::Device device;
  backend::DeviceConfig dc;
  if (!instance.create(ic, &error) || !device.create(instance, dc, &error)) {
    std::printf("FAIL device: %s\n", error.c_str());
    return 2;
  }
  uint64_t texels = 0, copies = 0, clears = 0, others = 0;
  {
    backend::Allocator allocator;
    check(allocator.create(device), 0, "allocator");
    backend::CommandPool pool;
    check(pool.create(device, device.graphics), 0, "command pool");
    Blitter blitter;
    check(blitter.create(device, device.graphics, &error), 0, "blitter");
    for (uint32_t round = 0; round < rounds; ++round) {
      const float scale = rnd(2) ? 1.0f : 1.5f;
      Targets targets;
      ResolvedTextures resolved;
      check(targets.create(device, allocator, RenderScale{scale, scale}, &error), round, "targets");
      resolved.create(&device, &allocator, RenderScale{scale, scale});
      const bool half = rnd(2);
      const uint32_t width = 1 + rnd(64), height = 1 + rnd(64);
      const GuestSurface surface =
          read_surface(0x100, false, width, (half ? 7u : 0u) << 16, (width - 1) << 18 | (height - 1) << 3);
      Target* source = targets.get(surface);
      check(source != nullptr, round, "the source target");
      if (!source) continue;
      // Colors exact in both formats, and after the copy's factor (no bias into RGBA8).
      float first[4], second[4];
      for (int k = 0; k < 4; ++k) {
        first[k] = half ? float(rnd(65)) / 64.0f : float(rnd(256)) / 255.0f;
        second[k] = half ? float(rnd(65)) / 64.0f : float(rnd(256)) / 255.0f;
      }
      HostResolveCall c;
      c.flags = rnd(2) ? 0x100u : 0u;
      c.has_color = true;
      for (int k = 0; k < 4; ++k) c.color[k] = second[k];
      c.has_rect = rnd(2);
      c.rect[0] = rnd_range(0, int32_t(width) - 1), c.rect[1] = rnd_range(0, int32_t(height) - 1);
      c.rect[2] = c.rect[0] + rnd_range(0, 64), c.rect[3] = c.rect[1] + rnd_range(0, 64);
      c.has_point = rnd(2);
      c.point[0] = rnd_range(0, 16), c.point[1] = rnd_range(0, 16);
      c.has_texture = true;
      uint32_t tw = 1 + rnd(80), th = 1 + rnd(80), slices = 1 + rnd(3);
      if (!rnd(3)) tw = width, th = height, slices = 1, c.has_rect = c.has_point = false;  // all of it
      c.slice = rnd(slices);
      const uint32_t format = half ? 32u : 6u;  // k_16_16_16_16_FLOAT, k_8_8_8_8
      c.fetch[1] = (0x1F000000u + 0x1000u * (1 + rnd(64))) | format;
      c.fetch[2] = (tw - 1) | (th - 1) << 13 | (slices - 1) << 26;
      c.fetch[5] = 1u << 9;
      const int32_t bias = half ? rnd_range(-2, 2) : 0;
      const bool swap = rnd(2);
      c.dest_info = (uint32_t(bias) & 0x3F) << 16 | uint32_t(swap) << 24 | format << 7;
      const ResolvePlan plan;  // no fault, a converting copy

      VkCommandBuffer cmd = pool.begin();
      ClearPlan reset;
      for (int k = 0; k < 4; ++k) reset.color[k] = first[k];
      ClearOp whole;
      whole.target = 0;
      whole.color = true;
      whole.rect = {0, 0, int32_t(width), int32_t(height)};
      reset.ops.push_back(whole);
      ClearTargets bound;
      bound.colors[0] = source;
      record_clear(cmd, device, targets, reset, bound);
      // The other image, of the texture's size: the registry makes it as any texture, at an address of its own.
      ResolveInto into;
      ResolvedTexture* const other = rnd(2) ? resolved.get_or_create(0x1000, format, tw, th, 1) : nullptr;
      if (other) {
        into.image = other->image.handle, into.view = other->slice0, into.format = other->format;
        into.width = other->width, into.height = other->height;
      }
      const HostResolveCounts counts = record_resolve(cmd, device, targets, resolved, blitter, plan, c, surface, source,
                                                      nullptr, true, other ? &into : nullptr);
      // What it should have done, from the plan the part above proved.
      HostResolve r = plan_host_resolve(c, surface, source);
      ResolvedTexture* texture = resolved.find(r.address, r.format, r.width, r.height, r.slices);
      check(texture && texture->made, round, "the registry's texture");
      if (!texture) continue;
      plan_host_resolve_copy(r, c, surface, *source, *texture);
      const bool wrote = r.to.width && r.to.height;
      check(counts.copies == (wrote ? 1u : 0u), round, "one copy when it writes");
      check(resolved.find_newest(r.address) == texture, round, "the texture is the newest at its address");
      const bool full = slices == 1 && !r.to.x && !r.to.y && r.to.width == texture->width && r.to.height == texture->height;
      check(!into.taken || into.taken == texture, round, "the other image names the texture");
      check((into.taken != nullptr) == (other && wrote && full), round, "the other image has a whole copy alone");
      const ResolvedTexture* const holder = into.taken ? other : texture;
      const ResolvedTexture::Use& left = into.taken ? into.use : texture->use;
      if (into.taken) {
        ++others;
        check(texture->use.layout == VK_IMAGE_LAYOUT_UNDEFINED, round, "the texture's own image is not touched");
      }
      copies += counts.copies;
      clears += counts.clears.cleared;

      // Read back the slice and the source.
      const uint32_t bytes = half ? 8 : 4;
      backend::Buffer tex_back, src_back;
      check(allocator.make_buffer(VkDeviceSize(texture->width) * texture->height * bytes,
                                  VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kReadback, tex_back),
            round, "buffer");
      check(allocator.make_buffer(VkDeviceSize(source->width) * source->height * bytes,
                                  VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kReadback, src_back),
            round, "buffer");
      to_transfer(device, cmd, holder->image.handle, c.slice, left.layout, left.stages,
                  left.access & VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
      VkBufferImageCopy region{};
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, c.slice, 1};
      region.imageExtent = {texture->width, texture->height, 1};
      device.fn.vkCmdCopyImageToBuffer(cmd, holder->image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       tex_back.handle, 1, &region);
      targets.use(cmd, *source, TargetUse::kTransferSource);
      region.imageSubresource.baseArrayLayer = 0;
      region.imageExtent = {source->width, source->height, 1};
      device.fn.vkCmdCopyImageToBuffer(cmd, source->image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                       src_back.handle, 1, &region);
      VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
      host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
      device.fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0,
                                     nullptr, 0, nullptr);
      const uint64_t point = pool.submit(cmd);
      blitter.close(point);
      check(point && device.graphics.wait(point), round, "submit and wait");
      allocator.invalidate(tex_back.memory);
      allocator.invalidate(src_back.memory);

      auto encode = [&](float v, uint8_t* out, int k) {
        if (half) {
          const uint16_t h = to_half_exact(v);
          std::memcpy(out + 2 * k, &h, 2);
        } else {
          out[k] = uint8_t(std::lround(v * 255.0f));
        }
      };
      uint8_t want[8];
      for (int k = 0; k < 4; ++k) encode(std::ldexp(first[swap && k != 3 ? 2 - k : k], bias), want, k);
      uint32_t bad = 0;
      for (int32_t y = r.to.y; wrote && y < r.to.y + int32_t(r.to.height); ++y) {
        for (int32_t x = r.to.x; x < r.to.x + int32_t(r.to.width); ++x) {
          bad += std::memcmp(tex_back.data() + (size_t(y) * texture->width + x) * bytes, want, bytes) != 0;
          ++texels;
        }
      }
      check(!bad, round, "the copied texels");
      // The source: the second color inside the clear's host rectangle (flag 0x100), the first elsewhere.
      VkRect2D clear_rect{};
      const ClearRect guest{r.copied.x, r.copied.y, r.copied.x + int32_t(r.copied.width),
                            r.copied.y + int32_t(r.copied.height)};
      const bool cleared = (c.flags & 0x100) && host_clear_rect(*source, guest, clear_rect);
      uint8_t a[8], b[8];
      for (int k = 0; k < 4; ++k) {
        encode(first[k], a, k);
        encode(second[k], b, k);
      }
      bad = 0;
      for (uint32_t y = 0; y < source->height; ++y) {
        for (uint32_t x = 0; x < source->width; ++x) {
          const bool in = cleared && int32_t(x) >= clear_rect.offset.x && int32_t(y) >= clear_rect.offset.y &&
                          x < uint32_t(clear_rect.offset.x) + clear_rect.extent.width &&
                          y < uint32_t(clear_rect.offset.y) + clear_rect.extent.height;
          bad += std::memcmp(src_back.data() + (size_t(y) * source->width + x) * bytes, in ? b : a, bytes) != 0;
          ++texels;
        }
      }
      check(!bad, round, "the source after the clear");
      allocator.destroy(tex_back);
      allocator.destroy(src_back);
      device.graphics.wait_idle();
      resolved.destroy();
      targets.destroy();
    }
    new_pictures(device, allocator, pool, blitter, rounds);
    device.graphics.wait_idle();
    blitter.destroy();
    pool.destroy();
    allocator.destroy();
  }
  std::printf("host resolve on the GPU: %u resolves, %llu copies (%llu into another image), %llu clears, %llu texels "
              "compared\n", rounds, (unsigned long long)copies, (unsigned long long)others, (unsigned long long)clears,
              (unsigned long long)texels);
  device.destroy();
  instance.destroy();
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  uint32_t rounds = 100000, seed = 1, gpu = 0;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--rounds") && i + 1 < argc) rounds = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seed = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--gpu") && i + 1 < argc) gpu = uint32_t(std::atoi(argv[++i]));
  }
  g_rng.seed(seed);
  Totals totals;
  for (uint32_t round = 0; round < rounds; ++round) round_once(round, totals);
  if (gpu && run_gpu(gpu) == 2) return 2;
  std::printf("host resolve, seed %u: %u calls, %llu copies (%llu scaled, %llu with packed words), %llu without a "
              "copy, %llu clears, %llu layouts\n",
              seed, rounds, (unsigned long long)totals.copies, (unsigned long long)totals.scaled,
              (unsigned long long)totals.packed, (unsigned long long)totals.skipped,
              (unsigned long long)totals.clears, (unsigned long long)totals.layouts);
  std::printf("%s: %llu checks, %d failures\n", g_failures ? "FAIL" : "PASS", (unsigned long long)g_checks,
              g_failures);
  return g_failures ? 1 : 0;
}
