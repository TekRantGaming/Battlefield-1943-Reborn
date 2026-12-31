// The picture of a target given to the texture of its resolve (given.h).
#include "given.h"

#include <algorithm>
#include <cstdio>
#include <utility>

#include "host_resolve.h"

namespace bf::render::draw {

namespace {

constexpr uint32_t kSure = 2;  // so many times in a row the copy behind a clear was the same one

// Where Targets::use(kSampled) leaves a target: a given layer is always so.
constexpr ImageUse kRead{VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                         VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_ACCESS_SHADER_READ_BIT};

// Whether the texture could show what the target draws: the copy would take each texel as it is.
bool fits(const Target& t, const ResolvedTexture& x, uint32_t slice) {
  return x.made && !x.cube && x.format == (t.depth ? VK_FORMAT_R32_SFLOAT : t.format) && slice < x.slices &&
         x.width == t.width && x.height == t.height && !x.vertex_data;
}

uint32_t given_layers(const TargetPicture& p) {
  uint32_t count = 0;
  for (const TargetPicture::Layer& l : p.layers) count += l.given;
  return count;
}

void layer_barrier(const backend::Device& device, VkCommandBuffer cmd, const TargetPicture& p, uint32_t layer,
                   const ImageUse& from, const ImageUse& to) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = from.access & (VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                                   VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
  b.dstAccessMask = to.access;
  b.oldLayout = from.layout;
  b.newLayout = to.layout;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = p.image.handle;
  b.subresourceRange = {p.aspects, 0, 1, layer, 1};
  device.fn.vkCmdPipelineBarrier(cmd, from.stages, to.stages, 0, 0, nullptr, 0, nullptr, 1, &b);
}

}  // namespace

void Given::create(backend::Device& device, backend::Allocator& allocator, Targets& targets,
                   ResolvedTextures& resolved, Blitter& blitter, std::function<void(VkImageView)> view_gone) {
  destroy();
  device_ = &device;
  allocator_ = &allocator;
  targets_ = &targets;
  resolved_ = &resolved;
  blitter_ = &blitter;
  view_gone_ = std::move(view_gone);
  tight_ = 0;
  room_.set(&device, &allocator);
  stats_ = Stats();
}

void Given::destroy() {
  if (device_) {
    retire(true);
    for (const std::shared_ptr<TargetPicture>& p : pictures_) free_picture(*p);
  }
  pictures_.clear();
  device_ = nullptr;
  allocator_ = nullptr;
  targets_ = nullptr;
  resolved_ = nullptr;
  blitter_ = nullptr;
  which_ = kNone;
}

bool Given::eligible(const Target& t) const {
  if (t.msaa) return false;
  return t.depth ? !targets_->output_size(t) : which_ >= kSame;
}

std::shared_ptr<TargetPicture> Given::make(const Target& like, ResolvedTexture& x, bool swapped) {
  if (!x.pictures[0] && !x.pictures[1]) {
    // Room for both, or no beginning. Without the driver's word on what is used, only what is little for the card.
    const uint64_t texels = uint64_t(like.width) * like.height * x.slices;
    const uint64_t texel = !like.depth                                     ? resolve_texel_bytes(like.format)
                           : like.format == VK_FORMAT_D24_UNORM_S8_UINT ? 4
                                                                           : 8;
    const uint64_t both = 2 * texels * texel;
    const CardRoom::Word word = room_.room(both, limits.spare);
    if (word == CardRoom::Word::kLater) return nullptr;  // the next copy asks again
    if (word == CardRoom::Word::kNone) {
      tight_ = targets_->frame() + limits.tight;
      ++stats_.refused;
      return nullptr;
    }
    x.image_used = targets_->frame();
  }
  auto p = std::make_shared<TargetPicture>();
  p->format = like.format;
  p->aspects = like.aspects();
  p->swapped = swapped;
  p->width = like.width, p->height = like.height;
  p->texture = &x;
  p->serial = resolved_->next_serial();
  p->layers.resize(x.slices);
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = like.format;
  info.extent = {like.width, like.height, 1};
  info.mipLevels = 1;
  info.arrayLayers = x.slices;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
               (like.depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                           : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT);
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  bool ok = allocator_->make_image(info, backend::MemoryUse::kDevice, p->image);
  const auto& fn = device_->fn;
  const auto view = [&](VkImageViewType type, VkImageAspectFlags aspects, uint32_t first, uint32_t count,
                        VkImageView& out, bool swap = false) {
    if (!ok) return;
    VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    v.image = p->image.handle;
    v.viewType = type;
    v.format = p->format;
    v.subresourceRange = {aspects, 0, 1, first, count};
    if (swap) v.components.r = VK_COMPONENT_SWIZZLE_B, v.components.b = VK_COMPONENT_SWIZZLE_R;
    ok = fn.vkCreateImageView(device_->handle, &v, nullptr, &out) == VK_SUCCESS;
    if (!ok) out = VK_NULL_HANDLE;
  };
  const VkImageAspectFlags read = like.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
  view(VK_IMAGE_VIEW_TYPE_2D_ARRAY, read, 0, x.slices, p->array_view, swapped);
  if (!like.depth) view(VK_IMAGE_VIEW_TYPE_2D, read, 0, 1, p->first_view, swapped);
  for (uint32_t i = 0; i < x.slices; ++i) {
    view(VK_IMAGE_VIEW_TYPE_2D, p->aspects, i, 1, p->layers[i].attachment);
    view(VK_IMAGE_VIEW_TYPE_2D, read, i, 1, p->layers[i].sampled);
    if (like.depth) view(VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_STENCIL_BIT, i, 1, p->layers[i].stencil);
  }
  if (!ok) {
    free_picture(*p);
    tight_ = targets_->frame() + limits.tight;
    ++stats_.refused;
    return nullptr;
  }
  p->bytes = p->image.memory.size;
  char name[96];
  std::snprintf(name, sizeof(name), "bf %s %ux%ux%u drawn for the texture at %08X", like.depth ? "depth" : "color",
                x.guest_width, x.guest_height, x.slices, x.address);
  device_->name(VK_OBJECT_TYPE_IMAGE, uint64_t(p->image.handle), name);
  pictures_.push_back(p);
  ++stats_.made;
  return p;
}

void Given::free_picture(TargetPicture& p) {
  const auto& fn = device_->fn;
  const auto free = [&](VkImageView& v) {
    if (!v) return;
    if (view_gone_) view_gone_(v);
    fn.vkDestroyImageView(device_->handle, v, nullptr);
    v = VK_NULL_HANDLE;
  };
  free(p.array_view);
  free(p.first_view);
  for (TargetPicture::Layer& l : p.layers) {
    free(l.attachment);
    free(l.sampled);
    free(l.stencil);
  }
  if (p.image.handle) allocator_->destroy(p.image);
}

bool Given::go(Target& t, const GivenNotes::Copy& c) {
  ResolvedTexture* const x = resolved_->find(c.address, c.format, c.width, c.height, c.slices, false, c.shadow);
  if (!x || !fits(t, *x, c.slice)) return false;
  // A layer that nobody reads and no other target is in: of the picture that has the most of the newest slices already,
  // so that all of them come together in one.
  int32_t best = -1, room = -1;
  uint32_t most = 0;
  for (int32_t k = 0; k < 2; ++k) {
    TargetPicture* const p = x->pictures[k].get();
    if (p && (p->format != t.format || p->swapped != c.swapped)) {
      // Of another target or another copy. It goes when nobody needs it any more.
      if (std::any_of(p->layers.begin(), p->layers.end(), [](const auto& l) { return l.given || l.target; })) return false;
      if (x->shown == p) x->shown = nullptr, resolved_->shows_another();
      p->texture = nullptr;
      x->pictures[k].reset();
    }
    if (!x->pictures[k]) {
      if (room < 0) room = k;
      continue;
    }
    const TargetPicture::Layer& l = p->layers[c.slice];
    if (l.given || (l.target && l.target != &t)) continue;
    const uint32_t given = given_layers(*p);
    if (best < 0 || given > most) best = k, most = given;
  }
  if (best < 0) {
    if (room < 0) return false;
    x->pictures[room] = make(t, *x, c.swapped);
    if (!x->pictures[room]) return false;
    best = room;
  }
  const std::shared_ptr<TargetPicture>& p = x->pictures[best];
  if (x->shown == p.get()) {  // one that is no longer whole: whoever looked at it all the same looks elsewhere
    x->shown = nullptr;
    resolved_->shows_another();
  }
  if (p->layers[c.slice].target != &t) targets_->enter(t, p, c.slice);
  if (t.home.image.handle && targets_->frame() > t.home.used + limits.idle) {
    targets_->let_home_go(t, device_->graphics, device_->graphics.mark());
  }
  return true;
}

bool Given::clear(Target& t, bool by_draw) {
  if (!t.notes && !t.depth) return false;  // no copy of it could have been spared so far (`give`)
  const uint32_t moves = t.moves;
  if (on() && eligible(t)) {
    if (!t.notes) t.notes = std::make_shared<GivenNotes>();
    GivenNotes& n = *t.notes;
    if (n.at < GivenNotes::kPlaces) {  // what came behind the clear before this one
      GivenNotes::Place& p = n.places[n.at];
      if (!n.copies || n.drawn) {
        p.times = 0;
      } else if (p.copy == n.last) {
        p.times += p.times < kSure;
      } else {
        p.copy = n.last;
        p.times = 1;
      }
    }
    const uint64_t frame = targets_->frame();
    if (n.frame != frame) {
      n.frame = frame;
      n.clears = 0;
    }
    n.at = n.clears < GivenNotes::kPlaces ? n.clears++ : GivenNotes::kPlaces;
    n.copies = 0;
    n.drawn = false;
    if (n.at < GivenNotes::kPlaces) {
      const GivenNotes::Place& p = n.places[n.at];
      // The textures of a draw were looked up already: none of them may show something else now, as one of several slices
      // may that is no longer whole.
      const bool may = p.times >= kSure && frame >= p.wait && frame >= tight_ && !(by_draw && p.copy.slices > 1);
      if (may && go(t, p.copy)) return t.moves != moves;
    }
  }
  // No guess. But it may not draw over what a texture shows, nor stay in a picture that is to go.
  const bool leaves = t.away && targets_->frame() < tight_;
  if (!(needs_keep(t) || leaves) || targets_->come_home(t) || !needs_keep(t)) return t.moves != moves;
  // No memory for its own image. The other picture has a layer for it, when there is one.
  const ResolvedTexture* const x = t.away->texture;
  if (x && go(t, {x->address, x->guest_format, x->guest_width, x->guest_height, x->slices, x->shadow, t.away->swapped,
                  t.layer, 0})) {
    return t.moves != moves;
  }
  t.away->layers[t.layer].given = false;
  backend::log(1, "no memory for a target of %ux%u beside the picture a texture has of it", t.width, t.height);
  return t.moves != moves;
}

bool Given::carry_home(VkCommandBuffer cmd, Target& t) {
  const std::shared_ptr<TargetPicture> from = t.away;
  const uint32_t layer = t.layer;
  if (!targets_->come_home(t)) return false;
  TargetPicture::Layer& l = from->layers[layer];
  if (l.use.layout == VK_IMAGE_LAYOUT_UNDEFINED) return true;  // there was no picture yet
  const ImageUse source{VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                        VK_ACCESS_TRANSFER_READ_BIT};
  layer_barrier(*device_, cmd, *from, layer, l.use, source);
  targets_->use(cmd, t, TargetUse::kTransferDestination);
  VkImageCopy region{};
  region.srcSubresource = {from->aspects, 0, layer, 1};
  region.dstSubresource = {from->aspects, 0, 0, 1};
  region.extent = {t.width, t.height, 1};
  device_->fn.vkCmdCopyImage(cmd, from->image.handle, source.layout, t.image.handle,
                             VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  layer_barrier(*device_, cmd, *from, layer, source, kRead);
  l.use = kRead;
  return true;
}

bool Given::keep(VkCommandBuffer cmd, Target& t) {
  if (!t.notes) return false;
  GivenNotes& n = *t.notes;
  n.drawn |= n.copies != 0;
  if (!needs_keep(t)) return false;
  if (n.at < GivenNotes::kPlaces) n.places[n.at].wait = targets_->frame() + limits.wait;
  if (!carry_home(cmd, t)) {
    // No memory for its own image: then the texture gets its copy, and else it sees what is drawn now.
    if (t.away->texture && settle(cmd, *t.away->texture)) return false;
    t.away->layers[t.layer].given = false;
    backend::log(1, "no memory for a target of %ux%u beside the picture a texture has of it", t.width, t.height);
    return false;
  }
  ++stats_.kept;
  return true;
}

void Given::home(VkCommandBuffer cmd) {
  for (const std::shared_ptr<TargetPicture>& p : pictures_) {
    for (const TargetPicture::Layer& l : p->layers) {
      if (l.target) carry_home(cmd, *l.target);
    }
  }
}

void Given::show(ResolvedTexture& x) {
  TargetPicture* whole = nullptr;
  uint32_t given = 0;
  for (const std::shared_ptr<TargetPicture>& p : x.pictures) {
    const uint32_t count = p ? given_layers(*p) : 0;
    given += count;
    if (count == x.slices) whole = p.get();
  }
  const bool mixed = given && !whole;
  if (mixed != x.mixed) resolved_->shows_another();
  x.mixed = mixed;
  if (mixed) return;  // who does not ask sees the last whole one a little longer
  if (whole) {
    whole->use = kRead;
    if (!x.shown) x.image_used = targets_->frame();  // its readers had its own image until now, in this frame too
    if (!x.image_gone && targets_->frame() > x.image_used + limits.idle) {
      resolved_->let_image_go(x, device_->graphics, device_->graphics.mark());
    }
  }
  if (x.shown == whole) return;
  x.shown = whole;
  resolved_->shows_another();
}

bool Given::give(VkCommandBuffer cmd, Target& t, ResolvedTexture& x, uint32_t slice, const How& how) {
  if (!on() || !how.whole || !how.same || (how.ranged && which_ < kRanged) || !eligible(t) || !fits(t, x, slice)) {
    return false;
  }
  if (!t.notes) {
    if (t.depth) return false;
    t.notes = std::make_shared<GivenNotes>();  // from now on the draws that fill it are looked for
  }
  GivenNotes& n = *t.notes;
  n.last = {x.address, x.guest_format, x.guest_width, x.guest_height, x.slices, x.shadow, how.swapped, slice, n.copies};
  ++n.copies;
  n.drawn = false;
  const bool there = t.away && t.away->texture == &x && t.layer == slice && t.away->swapped == how.swapped;
  const GivenNotes::Place* const p = n.at < GivenNotes::kPlaces ? &n.places[n.at] : nullptr;
  // A second copy of the same picture into the same slice needs nothing either.
  if (!there || !(needs_keep(t) || (p && p->times >= kSure && p->copy == n.last))) {
    ++stats_.copied;
    return false;
  }
  targets_->use(cmd, t, TargetUse::kSampled);
  for (const std::shared_ptr<TargetPicture>& other : x.pictures) {
    if (other) other->layers[slice].given = other == t.away;
  }
  show(x);
  ++stats_.given;
  return true;
}

bool Given::before_copy(VkCommandBuffer cmd, ResolvedTexture& x, uint32_t slice, bool whole) {
  if (!x.pictures[0] && !x.pictures[1]) return true;
  x.image_used = targets_->frame();
  if (!resolved_->have_image(x)) return false;
  for (const std::shared_ptr<TargetPicture>& p : x.pictures) {
    if (!p || !p->layers[slice].given) continue;
    if (!whole && !settle(cmd, x)) return false;  // what the copy leaves of the slice is the picture's
    p->layers[slice].given = false;
  }
  show(x);
  return true;
}

bool Given::settle(VkCommandBuffer cmd, ResolvedTexture& x) {
  uint32_t given = 0;
  for (const std::shared_ptr<TargetPicture>& p : x.pictures) given += p ? given_layers(*p) : 0;
  if (!given) return true;
  if (!resolved_->have_image(x)) return false;
  x.image_used = targets_->frame();
  const BlitRect all{0, 0, x.width, x.height};
  bool ok = true;
  for (const std::shared_ptr<TargetPicture>& p : x.pictures) {
    BlitOptions options;
    options.swap_red_blue = p && p->swapped;
    for (uint32_t i = 0; ok && p && i < x.slices; ++i) {
      TargetPicture::Layer& l = p->layers[i];
      if (!l.given) continue;
      const VkImageView to = resolved_->slice_view(x, i);
      if (to) {
        clear_new(cmd, *device_, x, false, all);
        resolved_use(cmd, *device_, x, false, TargetUse::kAttachment);
      }
      const bool color = (p->aspects & VK_IMAGE_ASPECT_COLOR_BIT) != 0;
      ok = to && blitter_->copy(cmd, color ? BlitSource::kColor : BlitSource::kDepth, l.sampled, VK_NULL_HANDLE, all,
                                {to, x.format, x.width, x.height}, all, options);
      if (!ok) break;
      l.given = false;
      ++stats_.settled;
    }
  }
  show(x);
  return ok;
}

void Given::give_back() {
  if (!device_ || pictures_.empty()) return;
  if (targets_->frame() >= tight_) ++stats_.back;
  tight_ = targets_->frame() + limits.tight;
}

void Given::end_frame(backend::Queue& queue, uint64_t point) {
  if (!device_ || (pictures_.empty() && gone_.empty())) return;
  retire(false);
  const uint64_t frame = targets_->frame();
  if (room_.over(frame, limits.look)) {
    if (frame >= tight_ && !pictures_.empty())
      backend::log(0, "the card is full, %llu MB in use of the %llu the system lets us have: %zu pictures of targets go back (frame %llu)",
                   (unsigned long long)(room_.said().used >> 20), (unsigned long long)(room_.said().budget >> 20), pictures_.size(), (unsigned long long)frame);
    give_back();
  }
  for (const std::shared_ptr<TargetPicture>& p : pictures_) {
    ResolvedTexture* const x = p->texture;
    if (frame >= tight_ || !x || x->shown == p.get()) continue;
    if (std::any_of(p->layers.begin(), p->layers.end(), [](const auto& l) { return l.given || l.target; })) continue;
    for (std::shared_ptr<TargetPicture>& of_texture : x->pictures) {
      if (of_texture == p) of_texture.reset();
    }
    p->texture = nullptr;
  }
  // A picture that neither a texture nor a target has any more.
  for (size_t i = 0; i < pictures_.size();) {
    if (pictures_[i].use_count() > 1) {
      ++i;
      continue;
    }
    Gone g;
    g.picture = std::move(pictures_[i]);
    std::vector<VkImageView> views;
    for (const TargetPicture::Layer& l : g.picture->layers) views.push_back(l.attachment);
    targets_->take_framebuffers(views, g.framebuffers);
    g.queue = &queue;
    g.point = point;
    gone_.push_back(std::move(g));
    pictures_.erase(pictures_.begin() + ptrdiff_t(i));
    ++stats_.freed;
  }
}

void Given::retire(bool all) {
  std::erase_if(gone_, [&](Gone& g) {
    if (!all && !g.queue->passed(g.point)) return false;
    for (VkFramebuffer f : g.framebuffers) device_->fn.vkDestroyFramebuffer(device_->handle, f, nullptr);
    free_picture(*g.picture);
    return true;
  });
}

uint64_t Given::bytes() const {
  uint64_t total = 0;
  for (const std::shared_ptr<TargetPicture>& p : pictures_) total += p->bytes;
  for (const Gone& g : gone_) total += g.picture->bytes;
  return total;
}

}  // namespace bf::render::draw
