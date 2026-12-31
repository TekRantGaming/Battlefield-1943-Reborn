#include "host_textures.h"

#include <algorithm>
#include <chrono>
#include <cstring>

namespace bf::render::draw {

namespace {


bool is_bc(VkFormat format) { return format >= VK_FORMAT_BC1_RGB_UNORM_BLOCK && format <= VK_FORMAT_BC7_SRGB_BLOCK; }


VkImageSubresourceRange whole(const HostTexture& t) {
  return {VK_IMAGE_ASPECT_COLOR_BIT, 0, t.desc.mips, 0, t.desc.layers};
}

void barrier(backend::Device& device, VkCommandBuffer cmd, VkImage image, const VkImageSubresourceRange& range,
             VkImageLayout from, VkImageLayout to, VkAccessFlags src_access, VkAccessFlags dst_access,
             VkPipelineStageFlags src_stages, VkPipelineStageFlags dst_stages) {
  VkImageMemoryBarrier b{};
  b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  b.srcAccessMask = src_access;
  b.dstAccessMask = dst_access;
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = range;
  device.fn.vkCmdPipelineBarrier(cmd, src_stages, dst_stages, 0, 0, nullptr, 0, nullptr, 1, &b);
}

constexpr VkPipelineStageFlags kShaderStages =
    VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;

}  // namespace




size_t HostTextures::KeyHash::operator()(const resources::TextureKey& k) const {
  uint64_t h = 1469598103934665603ull;
  const uint32_t words[] = {k.valid,          k.base_page,           k.mip_page,       uint32_t(k.dimension),
                            k.width,          k.height,              k.depth_or_array_size, k.pitch_div_32,
                            k.mip_max_level,  k.tiled,               k.packed_mips,    uint32_t(k.format),
                            uint32_t(k.endian)};
  for (uint32_t w : words) h = (h ^ w) * 1099511628211ull;
  return size_t(h);
}

bool HostTextures::KeyEqual::operator()(const resources::TextureKey& a, const resources::TextureKey& b) const {
  return a.valid == b.valid && a.base_page == b.base_page && a.mip_page == b.mip_page && a.dimension == b.dimension &&
         a.width == b.width && a.height == b.height && a.depth_or_array_size == b.depth_or_array_size &&
         a.pitch_div_32 == b.pitch_div_32 && a.mip_max_level == b.mip_max_level && a.tiled == b.tiled &&
         a.packed_mips == b.packed_mips && a.format == b.format && a.endian == b.endian;
}

bool HostTextures::create(backend::Device& device, backend::Allocator& allocator, backend::Queue& queue,
                          const HostTexturesConfig& config, std::string* error) {
  device_ = &device;
  allocator_ = &allocator;
  queue_ = &queue;
  if (!staging_.create(allocator, queue, config.staging_bytes)) {
    if (error) *error = "the staging ring of the textures";
    return false;
  }
  workers_.start(config.load_workers);
  backend::CommandPool pool;
  if (!pool.create(device, queue)) {
    if (error) *error = "a command pool for the placeholders";
    return false;
  }
  VkCommandBuffer cmd = pool.begin();
  bool ok = cmd != VK_NULL_HANDLE;
  ok = ok && make_placeholder(cmd, ViewDimension::k2DArray, 1, placeholders_[0], placeholder_views_[0]);
  ok = ok && make_placeholder(cmd, ViewDimension::k3D, 1, placeholders_[1], placeholder_views_[1]);
  ok = ok && make_placeholder(cmd, ViewDimension::kCube, 1, placeholders_[2], placeholder_views_[2]);
  ok = ok && make_placeholder(cmd, ViewDimension::k2DArray, 0, placeholders_[3], packed_view_);
  if (!ok) {
    if (error) *error = "the placeholder textures";
    return false;
  }
  const uint64_t point = pool.submit(cmd);
  queue.wait(point);
  pool.destroy();
  return true;
}

bool HostTextures::make_placeholder(VkCommandBuffer cmd, ViewDimension dimension, uint32_t texel,
                                    backend::Image& image, VkImageView& view) {
  // NativeXRenderer's CreatePlaceholder: 1x1 RGBA8, opaque white (texel 1) or zero, 6 layers for the cube.
  VkImageCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  info.imageType = dimension == ViewDimension::k3D ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
  info.flags = dimension == ViewDimension::kCube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
  info.format = VK_FORMAT_R8G8B8A8_UNORM;
  info.extent = {1, 1, 1};
  info.mipLevels = 1;
  info.arrayLayers = dimension == ViewDimension::kCube ? 6 : 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (!allocator_->make_image(info, backend::MemoryUse::kDevice, image)) return false;
  const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, info.arrayLayers};
  barrier(*device_, cmd, image.handle, range, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
          VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
  VkClearColorValue color{};
  for (float& c : color.float32) c = float(texel);
  device_->fn.vkCmdClearColorImage(cmd, image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &color, 1, &range);
  barrier(*device_, cmd, image.handle, range, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
          VK_PIPELINE_STAGE_TRANSFER_BIT, kShaderStages);
  VkImageViewCreateInfo vi{};
  vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  vi.image = image.handle;
  vi.viewType = dimension == ViewDimension::k3D     ? VK_IMAGE_VIEW_TYPE_3D
                : dimension == ViewDimension::kCube ? VK_IMAGE_VIEW_TYPE_CUBE
                                                    : VK_IMAGE_VIEW_TYPE_2D_ARRAY;
  vi.format = info.format;
  vi.subresourceRange = range;
  return device_->fn.vkCreateImageView(device_->handle, &vi, nullptr, &view) == VK_SUCCESS;
}

void HostTextures::destroy() {
  workers_.stop();
  if (!device_) return;
  for (auto& entry : textures_) {
    if (entry.second) free(*entry.second);
  }
  textures_.clear();
  retire(true);
  // The GPU is idle: every view a hook gave and that is no longer drawn is done with now.
  for (const Released& r : released_) r.hook->released(r.key, r.view, 0);
  released_.clear();
  hooks_.clear();
  for (uint32_t i = 0; i < 3; ++i) {
    if (placeholder_views_[i]) device_->fn.vkDestroyImageView(device_->handle, placeholder_views_[i], nullptr);
    placeholder_views_[i] = VK_NULL_HANDLE;
  }
  if (packed_view_) device_->fn.vkDestroyImageView(device_->handle, packed_view_, nullptr);
  packed_view_ = VK_NULL_HANDLE;
  for (backend::Image& image : placeholders_) {
    if (image.handle) allocator_->destroy(image);
  }
  staging_.destroy();
  stats_ = {};
  device_ = nullptr;
}

void HostTextures::free(HostTexture& t) {
  if (!t.image.handle) return;
  ++generation_;
  t.serial = 0;
  stats_.textures -= 1;
  stats_.host_bytes -= t.bytes;
  if (!t.loaded && !t.failed) {
    // Never used by a submit: no wait.
    dead_.push_back({t.image, {t.own_view, t.own_signed_view}, 0});
  } else {
    dead_.push_back({t.image, {t.own_view, t.own_signed_view}, last_point_});
  }
  release(t);
  t.image = {};
  t.view = t.signed_view = t.own_view = t.own_signed_view = VK_NULL_HANDLE;
  t.replacement = VK_NULL_HANDLE;
  t.replaced_by = nullptr;
}

void HostTextures::add_load_hook(TextureLoadHook* hook) {
  if (!hook || std::find(hooks_.begin(), hooks_.end(), hook) != hooks_.end()) return;
  hooks_.push_back(hook);
}

void HostTextures::remove_load_hook(TextureLoadHook* hook) {
  hooks_.erase(std::remove(hooks_.begin(), hooks_.end(), hook), hooks_.end());
  // Its views are released at once by the textures: it is not told of them any more.
  for (auto& entry : textures_) {
    HostTexture* t = entry.second.get();
    if (t && t->replaced_by == hook) {
      t->replacement = VK_NULL_HANDLE;
      t->replaced_by = nullptr;
      t->view = t->own_view;
      t->signed_view = t->own_signed_view;
      t->serial = ++serials_;
      ++generation_;
    }
  }
  released_.erase(std::remove_if(released_.begin(), released_.end(),
                                 [hook](const Released& r) { return r.hook == hook; }),
                  released_.end());
}

void HostTextures::release(const HostTexture& t) {
  if (!t.replacement || !t.replaced_by) return;
  released_.push_back({t.replaced_by, t.key, t.replacement});
  ++stats_.released;
}

void HostTextures::set_replacement(HostTexture& t, VkImageView view, TextureLoadHook* by) {
  if (view == t.replacement) return;
  release(t);
  t.replacement = view;
  t.replaced_by = view ? by : nullptr;
  // NativeXRenderer's View: a signed binding reads the signed view when there is one, else the texture's own; the HD
  // view is for unsigned bindings only.
  t.view = view ? view : t.own_view;
  t.signed_view = view && !t.own_signed_view ? t.own_view : t.own_signed_view;
  t.serial = ++serials_;
  ++generation_;
  if (view) ++stats_.replaced;
}

bool HostTextures::tell_hooks(HostTexture& t, const resources::LoadPlan& plan,
                              std::vector<resources::LoadedLevel>& levels, bool base, bool mips, bool again,
                              const resources::PhysicalMemory& memory) {
  GuestTextureLoad load;
  load.texture = &t;
  load.base = base;
  load.mips = mips;
  load.again = again;
  if (base && t.ranges.base_size && t.ranges.base_address < memory.size) {
    load.guest_base = memory.data + t.ranges.base_address;
    load.guest_base_size = std::min<uint64_t>(t.ranges.base_size, memory.size - t.ranges.base_address);
  }
  if (levels.empty()) {
    load.levels = LoadTexels(plan, memory, &levels);
  } else {
    load.levels = LoadTexels(&levels);
    load.levels.note();
  }
  ++stats_.hooked_loads;
  for (TextureLoadHook* hook : hooks_) {
    load.view = t.replacement;
    hook->load(load);
    if (load.view != t.replacement) set_replacement(t, load.view, hook);
  }
  // A size changed is refused, a patch is counted.
  const auto& before = load.levels.before_;
  bool same_sizes = levels.size() == before.size();
  bool patched = false;
  for (size_t i = 0; same_sizes && i < levels.size(); ++i) {
    same_sizes = levels[i].data.size() == before[i].first;
    if (same_sizes && resources::hash_bytes(levels[i].data.data(), levels[i].data.size()) != before[i].second) {
      patched = true;
    }
  }
  if (patched) ++stats_.patched_loads;
  return same_sizes;
}

HostTexture* HostTextures::find_or_create(const resources::TextureKey& key) {
  auto found = textures_.find(key);
  if (found != textures_.end()) return found->second.get();
  auto texture = std::make_unique<HostTexture>();
  texture->key = key;
  texture->desc = texture_image_desc(key, device_->features.texture_compression_bc);
  HostTexture* result = nullptr;
  if (!texture->desc.ok) {
    ++stats_.refused;
    ++stats_.refused_formats[uint32_t(key.format) & 63];
  } else if (!make(*texture)) {
    ++stats_.failed_creates;
  } else {
    result = texture.get();
    texture->ranges = resources::guest_ranges(key, resources::guest_layout(key));
  }
  // A key without an image stays without one, as NativeXRenderer's cache keeps its null texture.
  textures_.emplace(key, result ? std::move(texture) : nullptr);
  return result;
}

bool HostTextures::make(HostTexture& t) {
  const VkImageCreateInfo info = texture_image_create_info(t.desc);
  if (!allocator_->make_image(info, backend::MemoryUse::kDevice, t.image)) return false;
  VkImageViewCreateInfo vi{};
  vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  vi.image = t.image.handle;
  vi.viewType = t.desc.view_type;
  vi.format = t.desc.view_format;
  vi.subresourceRange = whole(t);
  bool ok = device_->fn.vkCreateImageView(device_->handle, &vi, nullptr, &t.view) == VK_SUCCESS;
  if (ok && t.desc.signed_view_format != VK_FORMAT_UNDEFINED) {
    vi.format = t.desc.signed_view_format;
    ok = device_->fn.vkCreateImageView(device_->handle, &vi, nullptr, &t.signed_view) == VK_SUCCESS;
  }
  if (!ok) {
    if (t.view) device_->fn.vkDestroyImageView(device_->handle, t.view, nullptr);
    t.view = VK_NULL_HANDLE;
    allocator_->destroy(t.image);
    return false;
  }
  t.own_view = t.view;
  t.own_signed_view = t.signed_view;
  t.serial = ++serials_;
  const uint32_t block = is_bc(t.desc.host.format) ? 4 : 1;
  const uint64_t block_bytes = host_block_bytes(t.desc.host.format);
  uint64_t bytes = 0;
  for (uint32_t level = 0; level < t.desc.mips; ++level) {
    const uint64_t w = (std::max(t.desc.extent.width >> level, 1u) + block - 1) / block;
    const uint64_t h = (std::max(t.desc.extent.height >> level, 1u) + block - 1) / block;
    const uint64_t z = std::max(t.desc.extent.depth >> level, 1u);
    bytes += w * h * z * block_bytes;
  }
  t.bytes = bytes * t.desc.layers;
  stats_.textures += 1;
  stats_.host_bytes += t.bytes;
  stats_.made += 1;
  return true;
}

bool HostTextures::needs_update(const HostTexture& t, const resources::DirtyRanges& dirty) {
  // The first part of update: it records nothing exactly when this is false.
  if (!t.loaded && !t.failed) return true;
  if (t.reload_asked && (t.ranges.base_size || t.ranges.mip_size)) return true;
  const bool base = t.ranges.base_size &&
                    dirty.changed_since(t.ranges.base_address, t.ranges.base_address + t.ranges.base_size, t.loaded_at);
  const bool mips = t.ranges.mip_size &&
                    dirty.changed_since(t.ranges.mip_address, t.ranges.mip_address + t.ranges.mip_size, t.loaded_at);
  return base || mips;
}

bool HostTextures::update(VkCommandBuffer cmd, HostTexture& t, const resources::DirtyRanges& dirty,
                          const resources::PhysicalMemory& memory) {
  // Task T-0232: a reload asked for is taken now. The flag is cleared before the hooks are told, so a reload a hook
  // asks for during this load (of this texture) is one more load at the next update.
  const bool asked = t.reload_asked;
  t.reload_asked = false;
  bool load_base, load_mips, again = false;
  if (!t.loaded && !t.failed) {
    load_base = load_mips = true;
  } else {
    // The parts an announcement touched since the last load (or the last failed try), or every part when a reload
    // was asked for.
    const bool base_changed =
        t.ranges.base_size &&
        dirty.changed_since(t.ranges.base_address, t.ranges.base_address + t.ranges.base_size, t.loaded_at);
    const bool mips_changed =
        t.ranges.mip_size &&
        dirty.changed_since(t.ranges.mip_address, t.ranges.mip_address + t.ranges.mip_size, t.loaded_at);
    load_base = base_changed || (asked && t.ranges.base_size);
    load_mips = mips_changed || (asked && t.ranges.mip_size);
    again = asked && t.loaded && load_base && !base_changed;
    if (!t.loaded) load_base = load_mips = load_base || load_mips;
    if (!load_base && !load_mips) return !t.failed;
  }
  if (asked) ++stats_.reloads;
  struct LoadTime {
    double& ms;
    const std::chrono::steady_clock::time_point begun = std::chrono::steady_clock::now();
    ~LoadTime() { ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count(); }
  } const load_time{stats_.load_ms};
  const uint64_t made_at = dirty.now();
  // From this try on needs_update has to hear of a change of these bytes.
  dirty.watch(t.ranges.base_address, t.ranges.base_address + t.ranges.base_size);
  dirty.watch(t.ranges.mip_address, t.ranges.mip_address + t.ranges.mip_size);
  resources::LoadPlan plan = resources::plan_load(t.key, memory, load_base, load_mips);
  const uint32_t block_bytes = host_block_bytes(t.desc.host.format);
  const uint32_t block = is_bc(t.desc.host.format) ? 4 : 1;
  bool ok = plan.ok && !plan.levels.empty();
  for (const resources::PlannedLevel& level : plan.levels) {
    if (!ok) break;
    ok = level.level < t.desc.mips && level.width_blocks && level.row_bytes == level.width_blocks * block_bytes &&
         level.slices == t.desc.layers;
  }
  // The texels, when they are read here: a load that can fail, or one a hook looks into.
  std::vector<resources::LoadedLevel> levels;
  if (ok && !plan.inside) {
    levels = resources::load_levels(plan, memory).levels;
    ok = !levels.empty();
  }
  // Task T-0226: the load hooks may change the texels (not their sizes) and the view drawn.
  if (ok && !hooks_.empty()) ok = tell_hooks(t, plan, levels, load_base, load_mips, again, memory);
  if (!ok) {
    t.failed = true;
    t.loaded_at = made_at;
    ++stats_.failed_loads;
    return false;
  }
  barrier(*device_, cmd, t.image.handle, whole(t),
          t.loaded ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, t.loaded ? VK_ACCESS_SHADER_READ_BIT : 0, VK_ACCESS_TRANSFER_WRITE_BIT,
          t.loaded ? kShaderStages : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
  // One piece of upload memory for all levels.
  VkBuffer source = VK_NULL_HANDLE;
  VkDeviceSize offset = 0;
  uint8_t* to = nullptr;
  backend::Staging::Slice slice;
  if (plan.bytes <= staging_.capacity() / 2 && staging_.reserve(plan.bytes, 16, slice)) {
    source = slice.buffer;
    offset = slice.offset;
    to = slice.data;
  } else {
    Own own{};
    if (allocator_->make_buffer(plan.bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, backend::MemoryUse::kUpload, own.buffer)) {
      source = own.buffer.handle;
      to = own.buffer.data();
      own.point = 0;
      own_.push_back(own);
      ++stats_.own_buffers;
    } else {
      ok = false;
    }
  }
  if (ok) {
    regions_.clear();
    for (const resources::PlannedLevel& level : plan.levels) {
      VkBufferImageCopy region{};
      region.bufferOffset = offset + level.offset;
      region.bufferRowLength = level.width_blocks * block;
      region.bufferImageHeight = level.height_blocks * block;
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level.level, 0, level.slices};
      region.imageExtent = {std::max(t.desc.extent.width >> level.level, 1u),
                            std::max(t.desc.extent.height >> level.level, 1u), level.depth};
      regions_.push_back(region);
      stats_.loaded_bytes += level.size;
    }
    device_->fn.vkCmdCopyBufferToImage(cmd, source, t.image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                       uint32_t(regions_.size()), regions_.data());
    if (!levels.empty()) {
      for (size_t i = 0; i < levels.size(); ++i) {
        std::memcpy(to + plan.levels[i].offset, levels[i].data.data(), levels[i].data.size());
      }
    } else if (workers_.running()) {
      workers_.add(std::move(plan), memory, to);
    } else {
      for (const resources::PlannedLevel& level : plan.levels) {
        resources::load_level(plan, level, memory, to + level.offset);
      }
    }
  }
  barrier(*device_, cmd, t.image.handle, whole(t), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
          VK_PIPELINE_STAGE_TRANSFER_BIT, kShaderStages);
  // The image is in the shaders' layout from here on, whatever happened to the copies.
  if (hash_loads && load_base) t.base_hash = base_hash(t, memory);
  t.loaded = true;
  t.loaded_at = made_at;
  t.failed = !ok;
  if (!ok) {
    ++stats_.failed_loads;
    return false;
  }
  ++stats_.loads;
  return true;
}

bool HostTextures::reload(const resources::TextureKey& key) {
  auto found = textures_.find(key);
  if (found == textures_.end() || !found->second) return false;
  reload(*found->second);
  return true;
}

void HostTextures::reload(HostTexture& t) {
  // A texture never tried is loaded at its next update anyway: only the ask is counted.
  t.reload_asked = true;
  ++generation_;
  ++stats_.reloads_asked;
}

void HostTextures::submitted(uint64_t point) {
  staging_.close(point);
  last_point_ = point;
  // Every draw that sampled a view released since the last submit was in a submit up to this one.
  for (const Released& r : released_) r.hook->released(r.key, r.view, point);
  released_.clear();
  for (Own& own : own_) {
    if (!own.point) own.point = point;
  }
  retire(false);
}

uint64_t HostTextures::base_hash(const HostTexture& t, const resources::PhysicalMemory& memory) {
  if (!t.ranges.base_size || t.ranges.base_address >= memory.size) return 0;
  const uint64_t size = std::min<uint64_t>(t.ranges.base_size, memory.size - t.ranges.base_address);
  return resources::hash_bytes(memory.data + t.ranges.base_address, size_t(size));
}

uint32_t HostTextures::changed_since_load(uint64_t frame, const resources::PhysicalMemory& memory,
                                         std::vector<uint32_t>& addresses, uint32_t limit) const {
  uint32_t changed = 0;
  for (const auto& [key, t] : textures_) {
    if (!t || !t->loaded || t->used_frame != frame || !t->ranges.base_size) continue;
    if (base_hash(*t, memory) == t->base_hash) continue;
    ++changed;
    if (addresses.size() < limit) addresses.push_back(t->ranges.base_address);
  }
  return changed;
}

uint32_t HostTextures::evict(uint64_t frame, uint64_t keep_frames) {
  uint32_t evicted = 0;
  for (auto it = textures_.begin(); it != textures_.end();) {
    HostTexture* t = it->second.get();
    if (t && t->used_frame + keep_frames < frame) {
      free(*t);
      ++stats_.evicted;
      ++evicted;
      it = textures_.erase(it);
    } else {
      ++it;
    }
  }
  retire(false);
  return evicted;
}

void HostTextures::retire(bool wait_all) {
  if (wait_all && queue_) queue_->wait_idle();
  for (size_t i = 0; i < own_.size();) {
    if (own_[i].point && (wait_all || queue_->passed(own_[i].point))) {
      allocator_->destroy(own_[i].buffer);
      own_[i] = own_.back();
      own_.pop_back();
    } else if (!own_[i].point && wait_all) {
      allocator_->destroy(own_[i].buffer);
      own_[i] = own_.back();
      own_.pop_back();
    } else {
      ++i;
    }
  }
  for (size_t i = 0; i < dead_.size();) {
    if (wait_all || !dead_[i].point || queue_->passed(dead_[i].point)) {
      for (VkImageView view : dead_[i].views) {
        if (view) device_->fn.vkDestroyImageView(device_->handle, view, nullptr);
      }
      allocator_->destroy(dead_[i].image);
      dead_[i] = dead_.back();
      dead_.pop_back();
    } else {
      ++i;
    }
  }
}

}  // namespace bf::render::draw
