// The resolve registry (task T-0041). See resolved_textures.h. Written from reading NativeXRenderer's
// ResolvedTextures (targets.cpp of its tree) and DiligentCore's texture creation; no code of either is used.
#include "resolved_textures.h"

#include <algorithm>
#include <cstdio>
#include <utility>

#include "../../resources/src/formats.h"
#include "../../resources/src/layout.h"
#include "../../resources/src/ranges.h"

namespace bf::render::draw {

namespace {
// The guest texture formats NativeXRenderer's HostTextureFormat names (the SDK's TextureFormat values).
enum : uint32_t {
  k_1_5_5_5 = 3,
  k_5_6_5 = 4,
  k_8_8_8_8 = 6,
  k_2_10_10_10 = 7,
  k_8 = 2,
  k_8_8 = 10,
  k_4_4_4_4 = 15,
  k_10_11_11 = 16,
  k_11_11_10 = 17,
  k_24_8 = 22,
  k_24_8_FLOAT = 23,
  k_16 = 24,
  k_16_16 = 25,
  k_16_16_16_16 = 26,
  k_16_EXPAND = 27,
  k_16_16_EXPAND = 28,
  k_16_16_16_16_EXPAND = 29,
  k_16_FLOAT = 30,
  k_16_16_FLOAT = 31,
  k_16_16_16_16_FLOAT = 32,
  k_32_FLOAT = 36,
  k_32_32_FLOAT = 37,
  k_32_32_32_32_FLOAT = 38,
  k_8_8_8_8_AS_16_16_16_16 = 50,
  k_2_10_10_10_AS_16_16_16_16 = 54,
};

constexpr uint32_t kFreePeriod = 600;  // frames between two freeings (D52)
}  // namespace

VkFormat resolve_host_format(uint32_t format) {
  switch (format) {
    case k_8:
      return VK_FORMAT_R8_UNORM;
    case k_8_8:
      return VK_FORMAT_R8G8_UNORM;
    case k_8_8_8_8:
    case k_8_8_8_8_AS_16_16_16_16:
    case k_5_6_5:
    case k_1_5_5_5:
    case k_4_4_4_4:
      return VK_FORMAT_R8G8B8A8_UNORM;
    case k_2_10_10_10:
    case k_2_10_10_10_AS_16_16_16_16:
      return VK_FORMAT_A2R10G10B10_UNORM_PACK32;  // DiligentCore's RGB10A2_UNORM
    case k_10_11_11:
    case k_11_11_10:
      return VK_FORMAT_B10G11R11_UFLOAT_PACK32;  // DiligentCore's R11G11B10_FLOAT
    case k_16:
      return VK_FORMAT_R16_UNORM;
    case k_16_16:
      return VK_FORMAT_R16G16_UNORM;
    case k_16_16_16_16:
      return VK_FORMAT_R16G16B16A16_UNORM;
    case k_16_FLOAT:
    case k_16_EXPAND:
      return VK_FORMAT_R16_SFLOAT;
    case k_16_16_FLOAT:
    case k_16_16_EXPAND:
      return VK_FORMAT_R16G16_SFLOAT;
    case k_16_16_16_16_FLOAT:
    case k_16_16_16_16_EXPAND:
      return VK_FORMAT_R16G16B16A16_SFLOAT;
    case k_32_FLOAT:
    case k_24_8:
    case k_24_8_FLOAT:
      return VK_FORMAT_R32_SFLOAT;
    case k_32_32_FLOAT:
      return VK_FORMAT_R32G32_SFLOAT;
    case k_32_32_32_32_FLOAT:
      return VK_FORMAT_R32G32B32A32_SFLOAT;
    default:
      return VK_FORMAT_UNDEFINED;
  }
}

uint32_t resolve_texel_bytes(VkFormat format) {
  switch (format) {
    case VK_FORMAT_R8_UNORM:
      return 1;
    case VK_FORMAT_R8G8_UNORM:
    case VK_FORMAT_R16_UNORM:
    case VK_FORMAT_R16_SFLOAT:
      return 2;
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32:
    case VK_FORMAT_R16G16_UNORM:
    case VK_FORMAT_R16G16_SFLOAT:
    case VK_FORMAT_R32_SFLOAT:
      return 4;
    case VK_FORMAT_R16G16B16A16_UNORM:
    case VK_FORMAT_R16G16B16A16_SFLOAT:
    case VK_FORMAT_R32G32_SFLOAT:
      return 8;
    case VK_FORMAT_R32G32B32A32_SFLOAT:
      return 16;
    default:
      return 0;
  }
}

bool resolvable_format(uint32_t format) {
  if (format > 63) return false;
  return resources::format_info(resources::Format(format)).block_height == 1;
}

uint32_t resolve_guest_bytes(uint32_t fetch0, uint32_t fetch5, uint32_t format, uint32_t width, uint32_t height,
                             uint32_t slices, bool cube) {
  const resources::GuestLayout layout = resources::guest_layout(
      cube ? resources::Dimension::kCube : resources::Dimension::k2DOrStacked, (fetch0 >> 22) & 0x1FF, width, height,
      cube ? 6 : slices, (fetch0 >> 31) != 0, resources::Format(format & 63), ((fetch5 >> 11) & 1) != 0, true, 0);
  return layout.base.level_data_extent_bytes;
}

uint64_t ResolvedTexture::bytes() const {
  if (!made) return 0;
  uint64_t total = image_gone ? 0 : uint64_t(width) * height * resolve_texel_bytes(format) * slices;
  if (packed_made) total += uint64_t(width) * height * 4 * slices;
  if (rows) total += rows->bytes();
  for (const std::shared_ptr<TargetPicture>& picture : pictures) total += picture ? picture->bytes : 0;
  return total;
}

ResolvedTexture& as_read(ResolvedTexture& t, const uint32_t (&words)[6]) {
  if (!t.rows || t.rows->last_resolve != t.last_resolve) return t;
  const bool tiled = (words[0] >> 31) != 0;
  const uint32_t pitch = ((words[0] >> 22) & 0x1FF) << 5, width = (words[2] & 0x1FFF) + 1;
  const uint32_t height = ((words[2] >> 13) & 0x1FFF) + 1;
  const bool same = pitch == t.rows->width && width == t.rows->width && height == t.rows->height;
  return !tiled && same && (words[1] & 0x3F) == t.guest_format ? *t.rows : t;
}

void ResolvedTextures::create(backend::Device* device, backend::Allocator* allocator, const RenderScale& scale) {
  destroy();
  device_ = device;
  allocator_ = device ? allocator : nullptr;
  scale_ = scale;
  shadow_scale_ = full_scale_ = scale;
}

void ResolvedTextures::destroy() {
  retire(true);
  for (auto& [key, texture] : textures_) free_images(texture, nullptr, 0);
  retire(true);
  if (!textures_.empty()) ++generation_;
  textures_.clear();
  index_.clear();
  index_dirty_ = true;
  device_ = nullptr;
  allocator_ = nullptr;
}

void ResolvedTextures::watch(const uint8_t* memory, uint64_t size, Allocated allocated) {
  memory_ = memory;
  memory_size_ = memory ? size : 0;
  allocated_ = std::move(allocated);
}

void ResolvedTextures::note_range(uint32_t first_byte, uint32_t size, bool cpu_write) {
  if (!size) return;
  const uint32_t first = first_byte, last = first_byte + (size - 1);
  // Nearly every note is of vertices or textures the game writes, in memory no resolve ever went to. No texture there
  // could hear of it, now or when the notes are applied: each of the textures' bytes were added to these pages when it
  // got them, and a texture that gets them later applies the notes before.
  if (first <= last && !covered_.has(first, last)) return;
  std::lock_guard lock(pending_mutex_);
  // Joined with the last range when they touch and are of one kind: the same bytes, fewer ranges.
  if (!pending_.empty() && pending_.back().cpu_write == cpu_write && uint64_t(first) <= uint64_t(pending_.back().last) + 1 &&
      uint64_t(last) + 1 >= pending_.back().first) {
    pending_.back() = {std::min(first, pending_.back().first), std::max(last, pending_.back().last), cpu_write};
  } else {
    pending_.push_back({first, last, cpu_write});
  }
  has_pending_.store(true, std::memory_order_release);
}

uint64_t ResolvedTextures::hash_guest(const ResolvedTexture& texture) const {
  if (!memory_ || !texture.guest_bytes || texture.address >= memory_size_) return 0;
  const uint64_t size = std::min<uint64_t>(texture.guest_bytes, memory_size_ - texture.address);
  return resources::hash_bytes(memory_ + texture.address, size_t(size));
}

void ResolvedTextures::apply_pending() {
  {
    std::lock_guard lock(pending_mutex_);
    applying_.swap(pending_);
    has_pending_.store(false, std::memory_order_relaxed);
  }
  for (auto& [key, texture] : textures_) {
    if (!texture.made || texture.invalidated || !texture.guest_bytes) continue;
    // In 32 bits: a texture that runs past the top of the address space overlaps nothing past it, as in
    // NativeXRenderer.
    const uint32_t first = texture.address, last = texture.address + (texture.guest_bytes - 1);
    bool cpu_write = false, other = false;
    for (const Range& range : applying_) {
      if (range.first > last || range.last < first) continue;
      (range.cpu_write ? cpu_write : other) = true;
      if (cpu_write) break;
    }
    if (!cpu_write && !other) continue;
    if (!cpu_write && hash_guest(texture) == texture.guest_hash) {
      // The data is unchanged so far, but a file read reports its range before it writes it: no longer counted as
      // the resolve's until it is hashed again two frames on (D127).
      texture.watched = false;
      texture.recheck_frame = frame_ + 2;
      recheck_pending_ = true;
      continue;
    }
    invalidate(texture);
  }
  applying_.clear();
}

void ResolvedTextures::invalidate(ResolvedTexture& texture) {
  texture.invalidated = true;
  texture.watched = false;
  texture.recheck_frame = 0;
  ++generation_;
  ++stats_.invalidated;
}

void ResolvedTextures::recheck_kept() {
  if (!recheck_pending_) return;
  apply_invalidations();
  recheck_pending_ = false;
  for (auto& [key, texture] : textures_) {
    if (!texture.recheck_frame) continue;
    if (texture.invalidated) {
      texture.recheck_frame = 0;
      continue;
    }
    if (frame_ < texture.recheck_frame) {
      recheck_pending_ = true;
      continue;
    }
    texture.recheck_frame = 0;
    const uint32_t first = texture.address, last = texture.address + (texture.guest_bytes - 1);
    // Released, or changed: the memory no longer holds the resolve. Guest physical memory ends at 512 MiB.
    const bool allocated = last < 0x20000000u && (!allocated_ || allocated_(first, last));
    if (!allocated || hash_guest(texture) != texture.guest_hash) {
      invalidate(texture);
      continue;
    }
    ++stats_.kept;
    texture.watched = true;
  }
}

void ResolvedTextures::touch(ResolvedTexture* texture, uint32_t guest_bytes) {
  apply_invalidations();  // what happened before this resolve
  if (!texture->last_resolve_frame || texture->guest_bytes != guest_bytes) index_dirty_ = true;
  texture->last_resolve = ++counter_;
  ++generation_;
  texture->last_used = frame_;
  texture->last_resolve_frame = frame_;
  texture->invalidated = false;
  texture->recheck_frame = 0;
  if (guest_bytes) {
    const uint32_t first = texture->address, last = first + (guest_bytes - 1);
    if (first <= last) {
      covered_.add(first, last);
    } else {  // past the top of the address space: every note may be its
      covered_.add(0, UINT32_MAX);
    }
  }
  if (texture->watched && texture->guest_bytes == guest_bytes) return;
  texture->guest_bytes = guest_bytes;
  texture->watched = memory_ && guest_bytes;
  if (texture->watched) texture->guest_hash = hash_guest(*texture);
}

bool ResolvedTextures::make(ResolvedTexture& t, bool storage) {
  if (!device_) return true;
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.flags = t.cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = t.format;
  info.extent = {t.width, t.height, 1};
  info.mipLevels = 1;
  info.arrayLayers = t.slices;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
               VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  if (storage) info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (!allocator_->make_image(info, backend::MemoryUse::kDevice, t.image)) return false;
  const auto& fn = device_->fn;
  VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  v.image = t.image.handle;
  v.viewType = t.cube ? VK_IMAGE_VIEW_TYPE_CUBE : VK_IMAGE_VIEW_TYPE_2D_ARRAY;
  v.format = t.format;
  v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, t.slices};
  bool ok = fn.vkCreateImageView(device_->handle, &v, nullptr, &t.array_view) == VK_SUCCESS;
  if (ok && !t.cube) {
    v.viewType = VK_IMAGE_VIEW_TYPE_2D;
    v.subresourceRange.layerCount = 1;
    ok = fn.vkCreateImageView(device_->handle, &v, nullptr, &t.slice0) == VK_SUCCESS;
  }
  if (!ok) {  // nothing has used it yet
    if (t.array_view) fn.vkDestroyImageView(device_->handle, t.array_view, nullptr);
    allocator_->destroy(t.image);
    t.image = {};
    t.array_view = VK_NULL_HANDLE;
    return false;
  }
  char name[96];
  std::snprintf(name, sizeof(name), "bf resolve %s%ux%ux%u at %08X format %u%s", t.cube ? "cube " : "",
                t.guest_width, t.guest_height, t.slices, t.address, t.guest_format, t.shadow ? " shadow" : "");
  device_->name(VK_OBJECT_TYPE_IMAGE, uint64_t(t.image.handle), name);
  return true;
}

bool ResolvedTextures::make_packed(ResolvedTexture& t) {
  if (!device_) return true;
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = VK_FORMAT_R8G8B8A8_UNORM;
  info.extent = {t.width, t.height, 1};
  info.mipLevels = 1;
  info.arrayLayers = t.slices;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
               VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (!allocator_->make_image(info, backend::MemoryUse::kDevice, t.packed)) return false;
  VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  v.image = t.packed.handle;
  v.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
  v.format = VK_FORMAT_R8G8B8A8_UNORM;
  v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, t.slices};
  if (device_->fn.vkCreateImageView(device_->handle, &v, nullptr, &t.packed_array_view) != VK_SUCCESS) {
    allocator_->destroy(t.packed);
    t.packed = {};
    return false;
  }
  return true;
}

ResolvedTexture* ResolvedTextures::rows_of(ResolvedTexture& t) {
  const ResolvedTexture::GuestLayout& l = t.last_layout;
  const uint32_t texel = resolve_texel_bytes(t.format);
  // k_32_32_32_32_FLOAT alone: the one format the writer has (vertex_writer.h).
  if (!t.made || t.cube || !l.valid || !l.tiled || texel != 16 || !l.pitch || l.pitch != l.width) return nullptr;
  if (t.rows && (t.rows->width != l.width || t.rows->height != l.height)) return nullptr;
  if (!t.rows) {
    auto rows = std::make_unique<ResolvedTexture>();
    rows->serial = ++serials_;
    rows->width = rows->guest_width = l.width;
    rows->height = rows->guest_height = l.height;
    rows->guest_format = t.guest_format, rows->format = t.format, rows->address = t.address;
    rows->data = true;
    if (!make(*rows, true)) return nullptr;
    rows->made = true;
    t.rows = std::move(rows);
    ++generation_;  // a fetch may read them from now on
  }
  return t.rows.get();
}

ResolvedTexture* ResolvedTextures::get_or_create(uint32_t address, uint32_t guest_format, uint32_t width,
                                                 uint32_t height, uint32_t slices, bool cube, bool shadow, bool data,
                                                 bool full) {
  apply_invalidations();
  if (cube) slices = 6;
  const Key key{address, guest_format, width, height, slices, cube, uint8_t(shadow ? 1 : full ? 2 : 0)};
  auto it = textures_.find(key);
  if (it != textures_.end()) return it->second.made ? &it->second : nullptr;
  ResolvedTexture& t = textures_[key];
  ++generation_;
  t.serial = ++serials_;
  addresses_.add(address, address);
  t.last_used = frame_;
  const VkFormat format = resolve_host_format(guest_format);
  if (format == VK_FORMAT_UNDEFINED) {
    ++stats_.refused;
    return nullptr;
  }
  t.slices = slices;
  t.guest_width = width;
  t.guest_height = height;
  t.guest_format = guest_format;
  t.format = format;
  t.cube = cube;
  t.address = address;
  t.shadow = shadow;
  t.full = full;
  t.data = data;
  size(t);
  if (!make(t)) {
    ++stats_.refused;
    return nullptr;
  }
  t.made = true;
  ++stats_.made;
  return &t;
}

ResolvedTexture* ResolvedTextures::find(uint32_t address, uint32_t guest_format, uint32_t width, uint32_t height,
                                        uint32_t slices, bool cube, bool shadow) {
  apply_invalidations();
  auto it = textures_.find(Key{address, guest_format, width, height, cube ? 6 : slices, cube, uint8_t(shadow)});
  return it != textures_.end() && it->second.made ? &it->second : nullptr;
}

ResolvedTexture* ResolvedTextures::newest(uint32_t address, uint32_t cube) {
  apply_invalidations();
  ResolvedTexture* found = nullptr;
  for (auto it = textures_.lower_bound(Key{address, 0, 0, 0, 0, false, 0});
       it != textures_.end() && std::get<0>(it->first) == address; ++it) {
    ResolvedTexture& t = it->second;
    if (t.made && (cube == 2 || t.cube == (cube == 1)) && (!found || t.last_resolve > found->last_resolve)) found = &t;
  }
  return found && !found->invalidated ? found : nullptr;
}

void ResolvedTextures::find_newest(uint32_t address, ResolvedTexture*& flat, ResolvedTexture*& cube) {
  apply_invalidations();
  flat = cube = nullptr;
  if (!addresses_.has(address, address)) return;
  for (auto it = textures_.lower_bound(Key{address, 0, 0, 0, 0, false, 0});
       it != textures_.end() && std::get<0>(it->first) == address; ++it) {
    ResolvedTexture& t = it->second;
    if (!t.made) continue;
    ResolvedTexture*& found = t.cube ? cube : flat;
    if (!found || t.last_resolve > found->last_resolve) found = &t;
  }
  if (flat && flat->invalidated) flat = nullptr;
  if (cube && cube->invalidated) cube = nullptr;
}

VkImageView ResolvedTextures::slice_view(ResolvedTexture& t, uint32_t slice) {
  if (!device_ || !t.made || slice >= t.slices) return VK_NULL_HANDLE;
  if (t.slice_views.empty()) t.slice_views.resize(t.slices, VK_NULL_HANDLE);
  VkImageView& view = t.slice_views[slice];
  if (!view) {
    VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    v.image = t.image.handle;
    v.viewType = VK_IMAGE_VIEW_TYPE_2D;
    v.format = t.format;
    v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, slice, 1};
    if (device_->fn.vkCreateImageView(device_->handle, &v, nullptr, &view) != VK_SUCCESS) view = VK_NULL_HANDLE;
  }
  return view;
}

VkImageView ResolvedTextures::packed_slice_view(ResolvedTexture& t, uint32_t slice) {
  if (!t.made || t.cube || slice >= t.slices) return VK_NULL_HANDLE;
  if (!t.packed_made) {
    if (!make_packed(t)) return VK_NULL_HANDLE;
    t.packed_made = true;
    t.packed_slice_views.resize(t.slices, VK_NULL_HANDLE);
  }
  if (!device_) return VK_NULL_HANDLE;
  VkImageView& view = t.packed_slice_views[slice];
  if (!view) {
    VkImageViewCreateInfo v{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    v.image = t.packed.handle;
    v.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    v.format = VK_FORMAT_R8G8B8A8_UNORM;
    v.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, slice, 1};
    if (device_->fn.vkCreateImageView(device_->handle, &v, nullptr, &view) != VK_SUCCESS) view = VK_NULL_HANDLE;
  }
  return view;
}

void ResolvedTextures::let_image_go(ResolvedTexture& t, backend::Queue& queue, uint64_t point) {
  if (!device_ || !t.image.handle) return;
  Dead d;
  d.image = std::exchange(t.image, backend::Image());
  for (VkImageView v : {t.array_view, t.slice0}) {
    if (v) d.views.push_back(v);
  }
  for (VkImageView v : t.slice_views) {
    if (v) d.views.push_back(v);
  }
  d.queue = &queue;
  d.point = point;
  dead_.push_back(std::move(d));
  t.array_view = t.slice0 = VK_NULL_HANDLE;
  t.slice_views.clear();
  t.use = ResolvedTexture::Use();
  t.image_gone = true;
}

bool ResolvedTextures::have_image(ResolvedTexture& t) {
  if (!t.image_gone) return t.made;
  if (!make(t)) return false;
  t.image_gone = false;
  t.serial = ++serials_;  // the views of the one before may stand in a set
  return true;
}

void ResolvedTextures::free_images(ResolvedTexture& t, backend::Queue* queue, uint64_t point) {
  // A target may still be in one of its pictures, and keeps that then.
  for (std::shared_ptr<TargetPicture>& picture : t.pictures) {
    if (!picture) continue;
    picture->texture = nullptr;
    for (TargetPicture::Layer& layer : picture->layers) layer.given = false;
    picture.reset();
  }
  t.shown = nullptr;
  t.mixed = false;
  if (t.rows) free_images(*t.rows, queue, point);
  t.rows.reset();
  if (!device_) return;
  Dead d;
  d.image = t.image;
  d.packed = t.packed;
  for (VkImageView v : {t.array_view, t.slice0, t.packed_array_view}) {
    if (v) d.views.push_back(v);
  }
  for (VkImageView v : t.slice_views) {
    if (v) d.views.push_back(v);
  }
  for (VkImageView v : t.packed_slice_views) {
    if (v) d.views.push_back(v);
  }
  d.queue = queue;
  d.point = point;
  t.image = {};
  t.packed = {};
  t.array_view = t.slice0 = t.packed_array_view = VK_NULL_HANDLE;
  t.slice_views.clear();
  t.packed_slice_views.clear();
  dead_.push_back(std::move(d));
}

void ResolvedTextures::retire(bool wait_all) {
  if (!device_) {
    dead_.clear();
    return;
  }
  size_t kept = 0;
  for (size_t i = 0; i < dead_.size(); ++i) {
    Dead& d = dead_[i];
    const bool done = !d.queue || d.queue->passed(d.point) || (wait_all && d.queue->wait(d.point));
    if (done || wait_all) {
      for (VkImageView v : d.views) device_->fn.vkDestroyImageView(device_->handle, v, nullptr);
      if (d.image.handle) allocator_->destroy(d.image);
      if (d.packed.handle) allocator_->destroy(d.packed);
    } else {
      if (kept != i) dead_[kept] = std::move(d);
      ++kept;
    }
  }
  dead_.resize(kept);
}

uint64_t ResolvedTextures::bytes() const {
  uint64_t total = 0;
  for (const auto& [key, texture] : textures_) total += texture.bytes();
  return total;
}

ResolvedFreed ResolvedTextures::end_frame(uint64_t unused_frames, uint64_t keep_bytes, backend::Queue* queue,
                                          uint64_t point) {
  ResolvedFreed freed;
  retire(false);
  ++frame_;
  recheck_kept();
  if (frame_ % kFreePeriod != 0) return freed;
  return let_go(unused_frames, keep_bytes, queue, point);
}

ResolvedFreed ResolvedTextures::let_go(uint64_t unused_frames, uint64_t keep_bytes, backend::Queue* queue,
                                       uint64_t point) {
  ResolvedFreed freed;
  // Unused for `unused_frames`: an invalidated texture is freed, its memory holds newer data. One that still holds
  // its resolve is kept while all the resolved textures take at most `keep_bytes`, the least recently used freed
  // first above it (D96). Textures without an image stay, as NativeXRenderer keeps them.
  uint64_t total = 0;
  std::vector<decltype(textures_)::iterator> unused;
  for (auto it = textures_.begin(); it != textures_.end(); ++it) {
    if (!it->second.made) continue;
    total += it->second.bytes();
    if (it->second.last_used + unused_frames < frame_) unused.push_back(it);
  }
  std::sort(unused.begin(), unused.end(), [](const auto& a, const auto& b) {
    if (a->second.invalidated != b->second.invalidated) return a->second.invalidated;
    return a->second.last_used < b->second.last_used;
  });
  for (auto it : unused) {
    ResolvedTexture& t = it->second;
    if (!t.invalidated && total <= keep_bytes) break;
    ++freed.count;
    // The texture's own bytes, without its packed copy, as NativeXRenderer counts them.
    freed.bytes += uint64_t(t.width) * t.height * resolve_texel_bytes(t.format) * t.slices;
    total -= t.bytes();
    free_images(t, queue, point);
    textures_.erase(it);
  }
  if (freed.count) {
    ++generation_;
    index_dirty_ = true;
    stats_.freed += freed.count;
  }
  return freed;
}

void ResolvedTextures::size(ResolvedTexture& t) const {
  RenderScale scale = t.data ? RenderScale() : t.shadow ? shadow_scale_ : t.full ? full_scale_ : scale_;
  // A cube's faces are square: both axes take the smaller scale.
  if (t.cube && scale.x != scale.y) scale.x = scale.y = std::min(scale.x, scale.y);
  t.scale = scale;
  t.width = scale.host_width(t.guest_width);
  t.height = scale.host_height(t.guest_height);
}

uint32_t ResolvedTextures::rescale(const RenderScale& scale, const RenderScale& full, bool has_full,
                                   std::vector<ResolvedTexture>& left,
                                   const std::function<bool(ResolvedTexture&, ResolvedTexture&)>& carry) {
  apply_invalidations();
  scale_ = scale, full_scale_ = full;
  ++generation_;
  index_dirty_ = true;
  const auto part = [&](auto it) {
    if (it->second.made) left.push_back(std::move(it->second)), ++stats_.freed;
    return textures_.erase(it);
  };
  if (!has_full) {
    for (auto it = textures_.begin(); it != textures_.end();) {
      if (std::get<6>(it->first) != 2) {
        ++it;
        continue;
      }
      Key key = it->first;
      std::get<6>(key) = 0;
      const auto other = textures_.find(key);
      if (other != textures_.end() && other->second.last_resolve > it->second.last_resolve) {
        it = part(it);
        continue;
      }
      if (other != textures_.end()) part(other);
      auto node = textures_.extract(it++);
      node.key() = key;
      node.mapped().full = false;
      textures_.insert(std::move(node));
    }
  }
  uint32_t carried = 0;
  for (auto it = textures_.begin(); it != textures_.end();) {
    ResolvedTexture& t = it->second;
    if (std::get<6>(it->first) == 1 || t.data) {
      ++it;
      continue;
    }
    if (!t.made || t.invalidated) {
      it = part(it);
      continue;
    }
    ResolvedTexture now;
    now.slices = t.slices, now.guest_width = t.guest_width, now.guest_height = t.guest_height;
    now.guest_format = t.guest_format, now.format = t.format, now.cube = t.cube, now.full = t.full;
    now.address = t.address;
    size(now);
    if (now.width == t.width && now.height == t.height) {
      t.scale = now.scale;
      ++it;
      continue;
    }
    now.made = make(now);
    if (!now.made || !carry(t, now)) {
      if (now.made) left.push_back(std::move(now));
      it = part(it);
      continue;
    }
    now.guest_bytes = t.guest_bytes, now.watched = t.watched, now.last_resolve = t.last_resolve;
    now.last_used = t.last_used, now.last_resolve_frame = t.last_resolve_frame, now.guest_hash = t.guest_hash;
    now.recheck_frame = t.recheck_frame, now.read_packed = t.read_packed, now.vertex_data = t.vertex_data;
    now.last_layout = t.last_layout;
    now.last_layout.scale_x = now.scale.x, now.last_layout.scale_y = now.scale.y;
    now.serial = ++serials_;
    left.push_back(std::move(t));
    t = std::move(now);
    ++carried;
    ++it;
  }
  return carried;
}

ResolvedFreed ResolvedTextures::drop_shadow(backend::Queue* queue, uint64_t point) {
  ResolvedFreed freed;
  for (auto it = textures_.begin(); it != textures_.end();) {
    if (std::get<6>(it->first) != 1) {  // the key's last: resolved from a shadow map
      ++it;
      continue;
    }
    ++freed.count;
    freed.bytes += it->second.bytes();
    free_images(it->second, queue, point);
    it = textures_.erase(it);
  }
  if (freed.count) {
    ++generation_;
    index_dirty_ = true;
    stats_.freed += freed.count;
  }
  return freed;
}

ResolvedTexture* ResolvedTextures::vertex_source(uint32_t begin, uint32_t size) {
  // Nearly every range of a draw lies where no resolve ever went.
  if (!size) return nullptr;
  const uint64_t bytes_end = uint64_t(begin) + size;
  if (!covered_.has(begin, bytes_end > UINT32_MAX ? UINT32_MAX : uint32_t(bytes_end - 1))) return nullptr;
  if (index_dirty_) {
    index_dirty_ = false;
    index_.clear();
    longest_ = 0;
    for (auto& [key, t] : textures_) {
      if (!t.made || !t.last_resolve_frame || !t.guest_bytes) continue;
      index_.push_back({t.address, uint64_t(t.address) + t.guest_bytes, &t});
      longest_ = std::max(longest_, t.guest_bytes);
    }
    std::sort(index_.begin(), index_.end(), [](const Span& a, const Span& b) { return a.address < b.address; });
  }
  if (index_.empty()) return nullptr;
  const uint64_t end = bytes_end;
  // The spans that start before the range's end, the nearest first, for as long as one may still reach into the range.
  // NativeXRenderer looks at the nearest four alone, since destinations do not overlap each other. Those of one time do
  // not. But the game gives memory away and takes it again: after a change of the map the light of the particles can lie
  // where the map before had many small textures, and these stay here for up to a minute after their last use. With four
  // of them in front the light was not found, the sprites read what the game's own memory held there, numbers up to 3e38,
  // and the mist, the thin clouds and the boats' wakes were bright blue (TekRantGaming, 27 December 2026).
  auto it = std::upper_bound(index_.begin(), index_.end(), end,
                             [](uint64_t value, const Span& s) { return value <= s.address; });
  while (it != index_.begin()) {
    --it;
    if (uint64_t(it->address) + longest_ <= begin) break;
    if (it->end <= begin) continue;
    ResolvedTexture* t = it->texture;
    if (!t->invalidated && frame_ - t->last_resolve_frame <= 1) return t;
  }
  return nullptr;
}

}  // namespace bf::render::draw
