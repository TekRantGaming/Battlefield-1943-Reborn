#include "texture_sets.h"

#include <bit>

namespace bf::render::draw {

namespace {

// Descriptors of each type a pool holds for each of its sets.
constexpr uint32_t kDescriptorsPerSet = 8;

// The guest texture of a fetch constant when a draw that samples it has to load it now, or null.
HostTexture* to_load(TextureViews& views, uint32_t index, const uint32_t (&fetch)[32][6],
                     const resources::DirtyRanges& dirty) {
  const FetchBinding* binding = views.bindings()->valid(index);
  if (!binding || !binding->texture || !HostTextures::needs_update(*binding->texture, dirty)) return nullptr;
  return views.takes_resolve(fetch[index], binding->texture->desc.dimension) ? nullptr : binding->texture;
}

}  // namespace

uint32_t used_texture_mask(const ShaderInfo& vertex, const ShaderInfo* pixel) {
  uint32_t mask = 0;
  for (const TextureBinding& t : vertex.textures) mask |= 1u << (t.fetch_constant & 31);
  if (pixel) {
    for (const TextureBinding& t : pixel->textures) mask |= 1u << (t.fetch_constant & 31);
  }
  return mask;
}

ViewDimension view_dimension(TextureDimension dimension) {
  switch (dimension) {
    case TextureDimension::k3D:
      return ViewDimension::k3D;
    case TextureDimension::kCube:
      return ViewDimension::kCube;
    default:
      return ViewDimension::k2DArray;
  }
}

uint32_t update_textures(VkCommandBuffer cmd, TextureViews& views, HostTextures& textures, uint32_t used_mask,
                         const uint32_t (&fetch)[32][6], const resources::DirtyRanges& dirty,
                         const resources::PhysicalMemory& memory) {
  uint32_t failed = 0;
  for (uint32_t left = used_mask; left; left &= left - 1) {
    HostTexture* texture = to_load(views, uint32_t(std::countr_zero(left)), fetch, dirty);
    if (texture && !textures.update(cmd, *texture, dirty, memory)) ++failed;
  }
  return failed;
}

bool textures_need_update(TextureViews& views, uint32_t used_mask, const uint32_t (&fetch)[32][6],
                          const resources::DirtyRanges& dirty) {
  for (uint32_t left = used_mask; left; left &= left - 1) {
    if (to_load(views, uint32_t(std::countr_zero(left)), fetch, dirty)) return true;
  }
  return false;
}

uint32_t packed_sampler_mask(TextureViews& views, const ShaderInfo& info, const uint32_t (&fetch)[32][6]) {
  uint32_t mask = 0;
  for (const SamplerBinding& s : info.samplers) {
    const uint32_t constant = s.fetch_constant & 31;
    if (views.reads_packed(fetch[constant])) mask |= 1u << constant;
  }
  return mask;
}

bool stage_objects(const ShaderInfo& info, TextureViews& views, Samplers& samplers, const uint32_t (&fetch)[32][6],
                   float lod_bias, uint32_t packed_mask, uint64_t frame, StageObjects& out) {
  out.views.clear();
  out.samplers.clear();
  out.kinds.clear();
  bool complete = true;
  const TextureBindings* bindings = views.bindings();
  for (const TextureBinding& t : info.textures) {
    const uint32_t constant = t.fetch_constant & 31;
    const ViewDimension dimension = view_dimension(t.dimension);
    ViewKind kind = ViewKind::kPlaceholder;
    VkImageView view = views.view(constant, fetch[constant], dimension, t.is_signed, frame, &kind);
    if (kind == ViewKind::kGuest && bindings) {
      // A texture that was never loaded has no data and no shader layout yet: it reads as the placeholder.
      const FetchBinding* binding = bindings->valid(constant);
      if (binding && binding->texture && !binding->texture->loaded) {
        view = bindings->placeholder(dimension);
        kind = ViewKind::kPlaceholder;
      }
    }
    if (!view) complete = false;
    out.views.push_back(view);
    out.kinds.push_back(kind);
  }
  for (const SamplerBinding& s : info.samplers) {
    const uint32_t constant = s.fetch_constant & 31;
    VkSampler sampler = samplers.get(fetch[constant], s, lod_bias, (packed_mask >> constant) & 1);
    if (!sampler) sampler = samplers.fallback();  // N06
    if (!sampler) complete = false;
    out.samplers.push_back(sampler);
  }
  return complete;
}

size_t TextureSets::KeyHash::operator()(const std::vector<uint64_t>& key) const {
  uint64_t hash = 0xCBF29CE484222325ull;
  for (uint64_t word : key) {
    hash ^= word;
    hash *= 0x100000001B3ull;
    hash ^= hash >> 29;
  }
  return size_t(hash);
}

bool TextureSets::create(backend::Device& device, backend::Queue& queue, std::string* error, uint32_t sets_per_pool) {
  destroy();
  device_ = &device;
  queue_ = &queue;
  sets_per_pool_ = sets_per_pool ? sets_per_pool : 1;
  if (!next_pool(current_, error)) {
    destroy();
    return false;
  }
  return true;
}

void TextureSets::destroy() {
  if (device_) {
    for (Pool& p : pools_) {
      if (p.pool) device_->fn.vkDestroyDescriptorPool(device_->handle, p.pool, nullptr);
    }
  }
  pools_.clear();
  open_sets_.clear();
  current_ = current_kept_ = SIZE_MAX;
  device_ = nullptr;
  queue_ = nullptr;
  stats_ = Stats();
}

bool TextureSets::next_pool(size_t& current, std::string* error) {
  if (current != SIZE_MAX) pools_[current].full = true;
  current = SIZE_MAX;
  // A full pool whose sets the queue has read: reset, and used again.
  for (size_t i = 0; i < pools_.size(); ++i) {
    Pool& p = pools_[i];
    if (!p.full || p.kept || p.open || !queue_->passed(p.point)) continue;
    VkResult result = device_->fn.vkResetDescriptorPool(device_->handle, p.pool, 0);
    if (result != VK_SUCCESS) {
      if (error) *error = "vkResetDescriptorPool failed: " + std::to_string(int(result));
      return false;
    }
    p.full = false;
    ++p.resets;
    ++stats_.resets;
    current = i;
    return true;
  }
  VkDescriptorPoolSize sizes[2] = {{VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, sets_per_pool_ * kDescriptorsPerSet},
                                   {VK_DESCRIPTOR_TYPE_SAMPLER, sets_per_pool_ * kDescriptorsPerSet}};
  VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  info.maxSets = sets_per_pool_;
  info.poolSizeCount = 2;
  info.pPoolSizes = sizes;
  Pool p;
  VkResult result = device_->fn.vkCreateDescriptorPool(device_->handle, &info, nullptr, &p.pool);
  if (result != VK_SUCCESS) {
    if (error) *error = "vkCreateDescriptorPool failed: " + std::to_string(int(result));
    return false;
  }
  pools_.push_back(p);
  ++stats_.pools;
  current = pools_.size() - 1;
  return true;
}

VkDescriptorSet TextureSets::allocate(size_t& current, bool kept, VkDescriptorSetLayout layout) {
  VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  info.descriptorSetCount = 1;
  info.pSetLayouts = &layout;
  for (uint32_t attempt = 0; attempt < 2; ++attempt) {
    if (current == SIZE_MAX && !next_pool(current, nullptr)) return VK_NULL_HANDLE;
    Pool& p = pools_[current];
    p.kept = kept;
    info.descriptorPool = p.pool;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkResult result = device_->fn.vkAllocateDescriptorSets(device_->handle, &info, &set);
    if (result == VK_SUCCESS) {
      p.open = true;
      return set;
    }
    if (result != VK_ERROR_OUT_OF_POOL_MEMORY && result != VK_ERROR_FRAGMENTED_POOL) return VK_NULL_HANDLE;
    // The pool is full: set it aside and take another.
    if (!next_pool(current, nullptr)) return VK_NULL_HANDLE;
  }
  return VK_NULL_HANDLE;
}

void TextureSets::write(VkDescriptorSet set, const StageObjects& objects) {
  const size_t textures = objects.views.size(), samplers = objects.samplers.size();
  infos_.assign(textures + samplers, VkDescriptorImageInfo{});
  writes_.assign(textures + samplers, VkWriteDescriptorSet{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET});
  for (size_t i = 0; i < textures + samplers; ++i) {
    VkDescriptorImageInfo& image = infos_[i];
    VkWriteDescriptorSet& write = writes_[i];
    if (i < textures) {
      image.imageView = objects.views[i];
      image.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    } else {
      image.sampler = objects.samplers[i - textures];
      write.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    }
    write.dstSet = set;
    write.dstBinding = uint32_t(i);
    write.descriptorCount = 1;
    write.pImageInfo = &image;
  }
  if (!writes_.empty()) {
    device_->fn.vkUpdateDescriptorSets(device_->handle, uint32_t(writes_.size()), writes_.data(), 0, nullptr);
  }
}

TextureSets::Given TextureSets::make_kept(VkDescriptorSetLayout layout, const StageObjects& objects) {
  if (!device_ || objects.views.size() + objects.samplers.size() > 2 * size_t(kDescriptorsPerSet) * sets_per_pool_) {
    return {};
  }
  VkDescriptorSet set = allocate(current_kept_, true, layout);
  if (!set) return {};
  write(set, objects);
  ++stats_.kept;
  return {set, uint32_t(current_kept_), pools_[current_kept_].resets};
}

void TextureSets::drop_kept() {
  for (Pool& p : pools_) {
    if (!p.kept) continue;
    p.kept = false;
    p.full = p.open = true;  // a set of it may be bound in what is recorded and not submitted yet
  }
  current_kept_ = SIZE_MAX;
}

VkDescriptorSet TextureSets::get(VkDescriptorSetLayout layout, const StageObjects& objects, Given* given) {
  if (!device_) return VK_NULL_HANDLE;
  ++stats_.gets;
  const size_t textures = objects.views.size(), samplers = objects.samplers.size();
  key_.clear();
  key_.reserve(textures + samplers + 2);
  key_.push_back(uint64_t(layout));
  key_.push_back(uint64_t(textures) << 32 | samplers);
  for (VkImageView view : objects.views) key_.push_back(uint64_t(view));
  for (VkSampler sampler : objects.samplers) key_.push_back(uint64_t(sampler));
  auto found = open_sets_.find(key_);
  if (found != open_sets_.end()) {
    ++stats_.reused;
    if (given) *given = found->second;
    return found->second.set;
  }
  if (textures + samplers > 2 * size_t(kDescriptorsPerSet) * sets_per_pool_) return VK_NULL_HANDLE;
  VkDescriptorSet set = allocate(current_, false, layout);
  if (!set) return VK_NULL_HANDLE;
  write(set, objects);
  ++stats_.written;
  const Given out{set, uint32_t(current_), pools_[current_].resets};
  open_sets_.emplace(key_, out);
  if (given) *given = out;
  return set;
}

bool TextureSets::keep(const Given& given) {
  if (!device_ || !given.set || given.pool >= pools_.size()) return false;
  Pool& p = pools_[given.pool];
  if (p.resets != given.resets) return false;
  p.open = true;
  return true;
}

void TextureSets::close(uint64_t point) {
  for (Pool& p : pools_) {
    if (!p.open) continue;
    p.point = point;
    p.open = false;
  }
  // A set is given again only within the submit that reads it: a view in it may be destroyed (HostTextures::evict)
  // once the queue passed that submit.
  open_sets_.clear();
}

}  // namespace bf::render::draw
