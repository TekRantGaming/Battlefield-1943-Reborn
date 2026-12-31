// Resolve on the host (task T-0041). host_resolve.h says what is done and where the rules come from.
#include "host_resolve.h"

#include <algorithm>
#include <cmath>

namespace bf::render::draw {

namespace {

// The fetch constant's dimension (dword 5 bits 9 and 10).
constexpr uint32_t kDimension2D = 1, kDimensionCube = 3;
// The copy formats of RB_COPY_DEST_INFO bits 7 to 12 that are 16 bit fixed point (the SDK's ColorFormat).
constexpr uint32_t kCopy1616 = 25, kCopy16161616 = 26;

// The GPU address of an address in a fetch constant (NativeXRenderer's GpuAddress).
uint32_t gpu_address(uint32_t address) { return (address & 0x1FFFFFFF) + (((address >> 20) + 0x200) & 0x1000); }

// A rectangle from its edges, its size at least 0 (the subtraction wraps at 32 bits, as there).
BlitRect from_edges(const int32_t (&r)[4]) {
  const int32_t w = int32_t(uint32_t(r[2]) - uint32_t(r[0])), h = int32_t(uint32_t(r[3]) - uint32_t(r[1]));
  return {r[0], r[1], uint32_t(std::max(0, w)), uint32_t(std::max(0, h))};
}

// NativeXRenderer's HostRect: each edge at the scale.
BlitRect host_rect(const RenderScale& scale, const BlitRect& r) {
  const int32_t x0 = scale.host_x(r.x), y0 = scale.host_y(r.y);
  return {x0, y0, uint32_t(scale.host_x(int64_t(r.x) + r.width) - x0),
          uint32_t(scale.host_y(int64_t(r.y) + r.height) - y0)};
}

// What is left of `size` from `at`: 0 when `at` is past it (or negative, read as unsigned).
uint32_t left_of(uint32_t size, int32_t at) { return size - std::min(size, uint32_t(at)); }

bool fixed16_format(uint32_t storage) {
  return storage == uint32_t(ColorFormat::k1616) || storage == uint32_t(ColorFormat::k16161616);
}

}  // namespace

uint32_t resolve_dest_info(const ResolvePlan& plan) {
  return plan.endian | uint32_t(plan.array) << 3 | plan.array_slice << 4 | plan.copy_format << 7 |
         plan.number << 13 | (uint32_t(plan.exp_bias) & 0x3F) << 16 | uint32_t(plan.swap) << 24;
}

HostResolveCall host_resolve_call(const ResolveCall& call, const ResolvePlan& plan) {
  HostResolveCall c;
  c.flags = call.flags;
  c.level = call.level;
  c.slice = call.slice;
  c.has_rect = call.has_rect;
  c.rect[0] = call.rect.x1;
  c.rect[1] = call.rect.y1;
  c.rect[2] = call.rect.x2;
  c.rect[3] = call.rect.y2;
  c.has_point = call.has_point;
  c.point[0] = call.point[0];
  c.point[1] = call.point[1];
  c.has_texture = true;  // Resolve reads the destination's fetch constant: it is always given
  for (int i = 0; i < 6; ++i) c.fetch[i] = call.destination.fetch[i];
  c.dest_info = resolve_dest_info(plan);
  c.has_color = call.has_color;
  for (int i = 0; i < 4; ++i) c.color[i] = call.color[i];
  c.z = call.z;
  c.stencil = plan.stencil & 0xFF;
  return c;
}

HostResolve plan_host_resolve(const HostResolveCall& c, const GuestSurface& surface, const Target* source) {
  HostResolve r;
  r.copied = {0, 0, surface.width, surface.height};
  if (c.has_rect) r.copied = from_edges(c.rect);
  if (!source || !c.has_texture) {
    r.skip = HostResolveSkip::kNoSource;
    return r;
  }
  if (c.level) {
    r.skip = HostResolveSkip::kLevel;
    return r;
  }
  const uint32_t fetch1 = c.fetch[1], fetch2 = c.fetch[2];
  const uint32_t dimension = (c.fetch[5] >> 9) & 3;
  r.cube = dimension == kDimensionCube;
  if (dimension != kDimension2D && !r.cube) {
    r.skip = HostResolveSkip::kDimension;
    return r;
  }
  r.address = gpu_address(fetch1 & 0xFFFFF000u);
  r.format = fetch1 & 0x3F;
  r.width = (fetch2 & 0x1FFF) + 1;
  r.height = ((fetch2 >> 13) & 0x1FFF) + 1;
  r.slices = (fetch2 >> 26) + 1;
  return r;
}

void plan_host_resolve_copy(HostResolve& r, const HostResolveCall& c, const GuestSurface& surface,
                            const Target& source, const ResolvedTexture& texture, bool fixed16) {
  BlitRect from{0, 0, surface.width, surface.height};
  if (c.has_rect) from = from_edges(c.rect);
  BlitRect to{0, 0, from.width, from.height};
  if (c.has_point) {
    to.x = c.point[0];
    to.y = c.point[1];
  }
  // Clipped to both textures, in guest pixels.
  from.width = std::min({from.width, left_of(source.guest_width, from.x), left_of(texture.guest_width, to.x)});
  from.height = std::min({from.height, left_of(source.guest_height, from.y), left_of(texture.guest_height, to.y)});
  to.width = from.width;
  to.height = from.height;
  r.copied = from;
  // On the host, each at its own scale. Into a cube's square face at another scale, the
  // copy scales; else the two take the smaller size, since a fractional scale can round them a pixel apart.
  from = host_rect(source.scale, from);
  to = host_rect(texture.scale, to);
  r.scaled = false;
  const bool apart = source.scale.x != texture.scale.x || source.scale.y != texture.scale.y;
  if (apart && (r.cube || texture.data || source.kind == TargetKind::kData)) r.scaled = true;
  from.width = std::min(from.width, left_of(source.width, from.x));
  from.height = std::min(from.height, left_of(source.height, from.y));
  to.width = std::min(to.width, left_of(texture.width, to.x));
  to.height = std::min(to.height, left_of(texture.height, to.y));
  if (!r.scaled) {
    from.width = to.width = std::min(from.width, to.width);
    from.height = to.height = std::min(from.height, to.height);
  }
  r.from = from;
  r.to = to;

  // What the copy does, from RB_COPY_DEST_INFO.
  BlitOptions o;
  o.swap_red_blue = (c.dest_info >> 24) & 1;
  const uint32_t storage = storage_color_format(surface.format());
  o.float_7e3 = !source.depth && storage == uint32_t(ColorFormat::k2101010Float);
  int32_t exp_bias = int32_t(c.dest_info << 10) >> 26;  // bits 16 to 21, signed
  o.fixed16 = fixed16 && !source.depth && fixed16_format(storage);
  // A 16 bit fixed point source holds the guest's minus 32 to 32 (D130); a fetch of a 16 bit fixed point texture
  // reads minus 1 to 1 for the same bits, so the copy writes a 32nd of them.
  const uint32_t copy_format = (c.dest_info >> 7) & 0x3F;
  if (!source.depth && fixed16_format(storage) && (copy_format == kCopy1616 || copy_format == kCopy16161616)) {
    exp_bias -= 5;
  }
  o.scale = std::ldexp(1.0f, exp_bias);
  r.options = o;
  r.kind = source.depth ? (r.scaled ? BlitSource::kDepthScaled : BlitSource::kDepth)
                        : (r.scaled ? BlitSource::kColorScaled : BlitSource::kColor);
}

namespace {

// The barrier of resolved_use, for any image with such a use.
void image_use(VkCommandBuffer cmd, const backend::Device& device, VkImage image, ResolvedTexture::Use& u,
               TargetUse use, Barriers* together = nullptr, VkImageAspectFlags aspects = VK_IMAGE_ASPECT_COLOR_BIT) {
  const bool attachment = use == TargetUse::kAttachment;
  VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  VkPipelineStageFlags stages = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
  VkAccessFlags access = VK_ACCESS_SHADER_READ_BIT;
  if (attachment) {
    layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    access = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  } else if (use == TargetUse::kTransferSource) {
    layout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    stages = VK_PIPELINE_STAGE_TRANSFER_BIT;
    access = VK_ACCESS_TRANSFER_READ_BIT;
  } else if (use == TargetUse::kTransferDestination) {
    layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    stages = VK_PIPELINE_STAGE_TRANSFER_BIT;
    access = VK_ACCESS_TRANSFER_WRITE_BIT;
  } else if (use == TargetUse::kStorage) {
    layout = VK_IMAGE_LAYOUT_GENERAL;
    stages = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    access = VK_ACCESS_SHADER_WRITE_BIT;
  }
  constexpr VkAccessFlags kWrites =
      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  // Two reads in the same layout need nothing between them. Copies into an attachment are ordered by the blit's
  // render pass, so attachment after attachment needs nothing either.
  if (u.layout == layout && (attachment || (!(u.access & kWrites) && !(access & kWrites)))) {
    u.stages |= stages;
    u.access |= access;
    return;
  }
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = u.access & kWrites;
  b.dstAccessMask = access;
  b.oldLayout = u.layout;  // UNDEFINED the first time: a new image has nothing to keep
  b.newLayout = layout;
  b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {aspects, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
  if (together) {
    together->add(b, u.stages, stages);
  } else {
    device.fn.vkCmdPipelineBarrier(cmd, u.stages, stages, 0, 0, nullptr, 0, nullptr, 1, &b);
  }
  u.layout = layout;
  u.stages = stages;
  u.access = access;
}

}  // namespace

void resolved_use(VkCommandBuffer cmd, const backend::Device& device, ResolvedTexture& t, bool packed,
                  TargetUse use, Barriers* together) {
  if (t.shown && !packed && use == TargetUse::kSampled) {
    image_use(cmd, device, t.shown->image.handle, t.shown->use, use, together, t.shown->aspects);
    return;
  }
  image_use(cmd, device, packed ? t.packed.handle : t.image.handle, packed ? t.packed_use : t.use, use, together);
}

bool resolved_sample_needs_barrier(const ResolvedTexture& t, bool packed) {
  // The early return of resolved_use for kSampled, the other way round.
  const ResolvedTexture::Use& u = packed ? t.packed_use : t.shown ? t.shown->use : t.use;
  constexpr VkAccessFlags kWrites =
      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  return !(u.layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && !(u.access & kWrites));
}

void note_resolve_layout(const HostResolve& r, const HostResolveCall& c, ResolvedTexture& texture) {
  if (r.cube || c.slice != 0) return;
  ResolvedTexture::GuestLayout& l = texture.last_layout;
  l.address = r.address, l.width = r.width, l.height = r.height;
  l.pitch = ((c.fetch[0] >> 22) & 0x1FF) << 5;
  if (!l.pitch) l.pitch = r.width;
  l.guest_format = r.format, l.tiled = (c.fetch[0] >> 31) != 0, l.endian = (c.fetch[1] >> 6) & 3;
  l.scale_x = texture.scale.x, l.scale_y = texture.scale.y, l.slice = c.slice, l.valid = true;
}

bool resolve_writes_packed(const HostResolve& r, const Target& source, const ResolvedTexture& texture) {
  return source.depth && texture.read_packed && !r.scaled && !r.cube && source.stencil;
}

bool resolve_clears(const HostResolveCall& c, Target* source, Target* depth, const BlitRect& copied,
                    ClearPlan& plan, ClearTargets& bound) {
  plan = ClearPlan();
  bound = ClearTargets();
  if (!(c.flags & 0x300)) return false;
  for (int i = 0; i < 4; ++i) plan.color[i] = c.color[i];
  plan.z = c.z;
  plan.stencil = uint8_t(c.stencil);
  const ClearRect rect{copied.x, copied.y, int32_t(int64_t(copied.x) + copied.width),
                       int32_t(int64_t(copied.y) + copied.height)};
  // The color one only when the source is a color target, as the EDRAM copy does it.
  if ((c.flags & 0x100) && c.has_color && source && !source->depth && (c.flags & 7) < 4) {
    bound.colors[0] = source;
    ClearOp op;
    op.target = 0;
    op.color = true;
    op.rect = rect;
    plan.ops.push_back(op);
  }
  if (c.flags & 0x200) {
    Target* target = (c.flags & 7) == 4 ? source : depth;
    if (target && target->depth) {
      bound.depth = target;
      ClearOp op;
      op.depth = op.stencil = true;
      op.rect = rect;
      plan.ops.push_back(op);
    }
  }
  return !plan.ops.empty();
}

namespace {

// What the copy does to the texels, for Given::give.
Given::How copy_like(const HostResolve& r, const Target& source, const ResolvedTexture& texture) {
  Given::How c;
  const auto all = [](const BlitRect& rect, uint32_t width, uint32_t height) {
    return !rect.x && !rect.y && rect.width == width && rect.height == height;
  };
  c.whole = all(r.from, source.width, source.height) && all(r.to, texture.width, texture.height);
  const BlitOptions& o = r.options;
  c.same = r.kind == BlitSource::kDepth || (r.kind == BlitSource::kColor && o.scale == 1.0f);
  c.ranged = !source.depth && (o.float_7e3 || o.fixed16);
  c.swapped = !source.depth && o.swap_red_blue;
  return c;
}

// Whether the copy `r` fills the whole texture, and `into` can have it instead (ResolveInto).
bool may_go_into(const ResolveInto& into, const HostResolve& r, const Target& source, const ResolvedTexture& t) {
  return into.view && into.format == t.format && into.width == t.width && into.height == t.height && !t.cube &&
         t.slices == 1 && r.to.x == 0 && r.to.y == 0 && r.to.width == t.width && r.to.height == t.height &&
         !t.vertex_data && !resolve_writes_packed(r, source, t);
}

}  // namespace

void clear_new(VkCommandBuffer cmd, const backend::Device& device, ResolvedTexture& t, bool packed, const BlitRect& to) {
  if ((packed ? t.packed_use : t.use).layout != VK_IMAGE_LAYOUT_UNDEFINED) return;
  if (t.slices == 1 && !to.x && !to.y && to.width == t.width && to.height == t.height) return;
  resolved_use(cmd, device, t, packed, TargetUse::kTransferDestination);
  const VkClearColorValue none{};
  const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0,
                                    VK_REMAINING_ARRAY_LAYERS};
  device.fn.vkCmdClearColorImage(cmd, (packed ? t.packed : t.image).handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                 &none, 1, &all);
}

bool record_resolve_copy(VkCommandBuffer cmd, backend::Device& device, Targets& targets, ResolvedTextures& resolved,
                         Blitter& blitter, const ResolvePlan& plan, const HostResolveCall& c,
                         const GuestSurface& surface, Target* source, bool fixed16, HostResolveCounts& counts,
                         BlitRect& copied, ResolveInto* into, Given* given) {
  if (into) into->taken = nullptr;
  // Host MSAA (task T-0222): the copy reads the source's one sample image, brought up to date from its twin first, as
  // NativeXRenderer's ExecuteResolve does for every resolve (MsaaRead).
  targets.msaa_read(cmd, source);
  // After the original's trap, or reading through no surface, nothing more is done.
  if (plan.fault != ResolveFault::kNone) {
    ++counts.skipped;
    return false;
  }
  HostResolve r = plan_host_resolve(c, surface, source);
  ResolvedTexture* texture = nullptr;
  VkImageView view = VK_NULL_HANDLE;
  if (r.skip == HostResolveSkip::kNone) {
    texture = resolved.get_or_create(r.address, r.format, r.width, r.height, r.slices, r.cube,
                                     source->kind == TargetKind::kShadow, source->kind == TargetKind::kData,
                                     source->kind == TargetKind::kFull);
    if (texture && c.slice >= texture->slices) texture = nullptr;
    // Its own image may be gone while it shows a picture. Then it is only made again for a copy.
    if (!texture || !texture->image_gone) {
      view = texture ? resolved.slice_view(*texture, c.slice) : VK_NULL_HANDLE;
      if (!view) r.skip = HostResolveSkip::kNoImage;
    }
  }
  if (r.skip == HostResolveSkip::kNone) plan_host_resolve_copy(r, c, surface, *source, *texture, fixed16);
  // Flag 0x2000: the original copies nothing (RB_COPY_CONTROL command 3), only the clears, over the rectangle the
  // copy would have taken.
  const bool copies = r.skip == HostResolveSkip::kNone && plan.copy != ResolveCopy::kNone;
  bool taken = false;  // the texture shows the target's picture itself: nothing to copy
  if (copies && given) {
    const Given::How like = copy_like(r, *source, *texture);
    taken = !(into && may_go_into(*into, r, *source, *texture)) && given->give(cmd, *source, *texture, c.slice, like);
    counts.given += taken;
    if (!taken) {
      view = given->before_copy(cmd, *texture, c.slice, like.whole) ? resolved.slice_view(*texture, c.slice)
                                                                    : VK_NULL_HANDLE;
      if (!view) r.skip = HostResolveSkip::kNoImage;  // its own image was let go, and there is no memory for another
    }
  }
  if (copies && r.skip == HostResolveSkip::kNone) {
    if (into && !may_go_into(*into, r, *source, *texture)) into = nullptr;
    if (!into && !taken) clear_new(cmd, device, *texture, false, r.to);
    if (!taken) {
      Barriers together(device, cmd);
      targets.use(cmd, *source, TargetUse::kSampled, &together);
      if (into) {
        image_use(cmd, device, into->image, into->use, TargetUse::kAttachment, &together);
        view = into->view;
      } else {
        resolved_use(cmd, device, *texture, false, TargetUse::kAttachment, &together);
      }
    }
    if (!taken) {
      const BlitTarget target{view, texture->format, texture->width, texture->height};
      const bool done = blitter.copy(cmd, r.kind, source->sampled, source->stencil, r.from, target, r.to, r.options);
      counts.copies += done;
      if (into && done) into->taken = texture;
    }
    // D64: the depth and stencil words too, for a texture a fetch reads as k_8_8_8_8.
    if (resolve_writes_packed(r, *source, *texture)) {
      if (const VkImageView packed = resolved.packed_slice_view(*texture, c.slice)) {
        clear_new(cmd, device, *texture, true, r.to);
        resolved_use(cmd, device, *texture, true, TargetUse::kAttachment);
        const BlitTarget words{packed, VK_FORMAT_R8G8B8A8_UNORM, texture->width, texture->height};
        BlitOptions options;
        options.depth_float24 = source->depth_float24;
        if (blitter.copy(cmd, BlitSource::kDepthStencilPacked, source->sampled, source->stencil, r.from, words,
                         r.to, options)) {
          ++counts.packed;
        }
        texture->packed_written = true;
      }
    }
    resolved.touch(texture, resolve_guest_bytes(c.fetch[0], c.fetch[5], r.format, r.width, r.height, r.slices,
                                                r.cube));
    note_resolve_layout(r, c, *texture);
  } else {
    ++counts.skipped;
  }
  copied = r.copied;
  return true;
}

HostResolveCounts record_resolve(VkCommandBuffer cmd, backend::Device& device, Targets& targets,
                                 ResolvedTextures& resolved, Blitter& blitter, const ResolvePlan& plan,
                                 const HostResolveCall& c, const GuestSurface& surface, Target* source,
                                 Target* depth, bool fixed16, ResolveInto* into) {
  HostResolveCounts counts;
  BlitRect copied;
  if (!record_resolve_copy(cmd, device, targets, resolved, blitter, plan, c, surface, source, fixed16, counts, copied,
                           into)) {
    return counts;
  }
  // The clears, over the rectangle copied (D80), as ResolveClears does them.
  ClearPlan clears;
  ClearTargets bound;
  if (resolve_clears(c, source, depth, copied, clears, bound)) {
    counts.clears = record_clear(cmd, device, targets, clears, bound);
  }
  return counts;
}

}  // namespace bf::render::draw
