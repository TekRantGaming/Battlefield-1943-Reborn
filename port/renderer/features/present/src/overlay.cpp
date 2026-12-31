// The SDK's ImGui overlays on our present (task T-0210). overlay.h says what is done and where the rules come from.
#include "overlay.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <utility>

namespace bf::render::present {

bool Overlay::create(backend::Device& device, backend::Allocator& allocator, Passes& passes, std::string* error) {
  destroy();
  device_ = &device;
  allocator_ = &allocator;
  passes_ = &passes;
  (void)error;
  return true;
}

void Overlay::destroy() {
  if (allocator_) {
    for (Retired& r : retired_) {
      if (r.view) device_->fn.vkDestroyImageView(device_->handle, r.view, nullptr);
      if (r.image.handle) allocator_->destroy(r.image);
      if (r.buffer.handle) allocator_->destroy(r.buffer);
    }
    auto free = [this](OverlayTexture& t) {
      if (t.view) device_->fn.vkDestroyImageView(device_->handle, t.view, nullptr);
      if (t.image.handle) allocator_->destroy(t.image);
      t = OverlayTexture();
    };
    for (auto& [key, texture] : textures_) free(*texture);
    if (white_) free(*white_);
    for (Slot& s : slots_) {
      if (s.vertices.handle) allocator_->destroy(s.vertices);
      if (s.indices.handle) allocator_->destroy(s.indices);
      s = Slot();
    }
  }
  retired_.clear();
  textures_.clear();
  white_.reset();
  last_ = Last();
  device_ = nullptr;
  allocator_ = nullptr;
  passes_ = nullptr;
  slot_ = 0;
  slot_open_ = false;
  stats_ = Stats();
}

std::unique_ptr<OverlayTexture> Overlay::make(VkCommandBuffer cmd, uint32_t width, uint32_t height,
                                              const uint8_t* rgba) {
  auto texture = std::make_unique<OverlayTexture>();
  const auto& fn = device_->fn;
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = VK_FORMAT_R8G8B8A8_UNORM;
  info.extent = {width, height, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  Retired staging;
  const VkDeviceSize bytes = VkDeviceSize(width) * height * 4;
  if (!allocator_->make_image(info, backend::MemoryUse::kDevice, texture->image) ||
      !allocator_->make_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, backend::MemoryUse::kUpload,
                               staging.buffer)) {
    if (texture->image.handle) allocator_->destroy(texture->image);
    ++stats_.texture_failures;
    return nullptr;
  }
  VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  vi.image = texture->image.handle;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = info.format;
  vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (fn.vkCreateImageView(device_->handle, &vi, nullptr, &texture->view) != VK_SUCCESS) {
    allocator_->destroy(texture->image);
    allocator_->destroy(staging.buffer);
    ++stats_.texture_failures;
    return nullptr;
  }
  std::memcpy(staging.buffer.data(), rgba, bytes);
  allocator_->flush(staging.buffer.memory);
  VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = texture->image.handle;
  barrier.subresourceRange = vi.subresourceRange;
  barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                          nullptr, 1, &barrier);
  VkBufferImageCopy copy{};
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = info.extent;
  fn.vkCmdCopyBufferToImage(cmd, staging.buffer.handle, texture->image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            1, &copy);
  barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
                          nullptr, 1, &barrier);
  retired_.push_back(staging);
  ++stats_.textures;
  return texture;
}

void Overlay::retire(std::unique_ptr<OverlayTexture> texture) {
  if (!texture) return;
  last_.held = false;  // its draws may name this one
  Retired r;
  r.image = texture->image;
  r.view = texture->view;
  retired_.push_back(r);
}

// NativeXRenderer's Upload: a texture made (or made again: an update replaces it whole) from Dear ImGui's pixels, an
// Alpha8 texture as white with its alpha.
bool Overlay::upload(VkCommandBuffer cmd, OverlayTextureRequest& request) {
  const uint32_t width = uint32_t(request.width), height = uint32_t(request.height);
  if (!request.pixels || !width || !height) return false;
  const uint8_t* pixels = request.pixels;
  std::vector<uint8_t> expanded;
  if (request.alpha8) {
    expanded.resize(size_t(width) * height * 4);
    for (size_t i = 0; i < size_t(width) * height; ++i) {
      expanded[i * 4 + 0] = expanded[i * 4 + 1] = expanded[i * 4 + 2] = 0xFF;
      expanded[i * 4 + 3] = pixels[i];
    }
    pixels = expanded.data();
  }
  std::unique_ptr<OverlayTexture> made = make(cmd, width, height, pixels);
  if (!made) return false;
  std::unique_ptr<OverlayTexture>& slot = textures_[request.key];
  retire(std::move(slot));
  slot = std::move(made);
  request.made = true;
  request.id = uint64_t(reinterpret_cast<uintptr_t>(slot.get()));
  return true;
}

void Overlay::update_textures(VkCommandBuffer cmd, std::vector<OverlayTextureRequest>& textures) {
  if (!device_) return;
  ++stats_.frames;
  for (OverlayTextureRequest& request : textures) {
    switch (request.want) {
      case OverlayWant::kCreate:
      case OverlayWant::kUpdate:
        upload(cmd, request);
        break;
      case OverlayWant::kDestroy:
        if (auto found = textures_.find(request.key); found != textures_.end()) {
          retire(std::move(found->second));
          textures_.erase(found);
        }
        request.destroyed = true;
        break;
      default:
        break;
    }
  }
}

std::vector<const void*> Overlay::release_textures() {
  forget();
  std::vector<const void*> keys;
  for (auto& [key, texture] : textures_) {
    keys.push_back(key);
    retire(std::move(texture));
  }
  textures_.clear();
  return keys;
}

bool Overlay::reserve(backend::Buffer& buffer, VkDeviceSize bytes, VkBufferUsageFlags usage) {
  if (buffer.handle && buffer.size >= bytes) return true;
  const VkDeviceSize capacity = std::max<VkDeviceSize>(bytes, std::max<VkDeviceSize>(buffer.size * 2, 64 * 1024));
  if (buffer.handle) {
    Retired r;
    r.buffer = buffer;
    retired_.push_back(r);
    buffer = backend::Buffer();
  }
  return allocator_->make_buffer(capacity, usage, backend::MemoryUse::kUpload, buffer);
}

void Overlay::draw(VkCommandBuffer cmd, const PassTarget& target, const OverlayFrame& frame) {
  last_.held = false;
  if (!device_ || !target.view) return;
  const float display_w = frame.display_w, display_h = frame.display_h;
  if (frame.list_count == 0 || !(display_w > 0.0f) || !(display_h > 0.0f)) return;
  if (frame.total_vertices <= 0 || frame.total_indices <= 0) return;
  if (!white_) {
    // NativeXRenderer's MakeWhite.
    const uint8_t rgba[4] = {255, 255, 255, 255};
    white_ = make(cmd, 1, 1, rgba);
    if (!white_) return;
  }
  // All the lists in one vertex and one index buffer, each list's draws offset by where its data starts.
  size_t vertex_count = 0, index_count = 0;
  for (const OverlayList& list : frame.lists) {
    vertex_count += size_t(std::max(list.vertex_count, 0));
    index_count += size_t(std::max(list.index_count, 0));
  }
  const VkDeviceSize vertex_bytes =
      std::max<VkDeviceSize>(VkDeviceSize(frame.total_vertices), vertex_count) * sizeof(OverlayVertex);
  const VkDeviceSize index_bytes =
      std::max<VkDeviceSize>(VkDeviceSize(frame.total_indices), index_count) * sizeof(uint16_t);
  // The slot's buffers, once the GPU is done with their last frame.
  Slot& slot = slots_[slot_];
  device_->graphics.wait(slot.point);
  if (!reserve(slot.vertices, vertex_bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) ||
      !reserve(slot.indices, index_bytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT)) {
    return;
  }
  auto* vertex_out = static_cast<uint8_t*>(slot.vertices.data());
  auto* index_out = static_cast<uint8_t*>(slot.indices.data());
  for (const OverlayList& list : frame.lists) {
    if (list.vertex_count > 0) {
      const size_t bytes = size_t(list.vertex_count) * sizeof(OverlayVertex);
      std::memcpy(vertex_out, list.vertices, bytes);
      vertex_out += bytes;
    }
    if (list.index_count > 0) {
      const size_t bytes = size_t(list.index_count) * sizeof(uint16_t);
      std::memcpy(index_out, list.indices, bytes);
      index_out += bytes;
    }
  }
  allocator_->flush(slot.vertices.memory);
  allocator_->flush(slot.indices.memory);
  slot_open_ = true;

  // Display coordinates (DisplayPos at the top left, y down) to clip space (y up, through DiligentCore's flipped
  // viewport). The same float steps as NativeXRenderer's.
  const float scale_offset[4] = {2.0f / display_w, -2.0f / display_h, -1.0f - frame.display_x * 2.0f / display_w,
                                 1.0f + frame.display_y * 2.0f / display_h};
  // The clip rectangles, from display coordinates to the target's pixels.
  const uint32_t width = target.width, height = target.height;
  const float scale_x = float(width) / display_w, scale_y = float(height) / display_h;
  auto clamp = [](float v, uint32_t limit) {
    return int32_t(std::clamp(std::isfinite(v) ? v : 0.0f, 0.0f, float(limit)));
  };
  std::vector<OverlayDraw> draws;
  uint32_t list_vertex_base = 0, list_index_base = 0;
  for (const OverlayList& list : frame.lists) {
    for (const OverlayCommand& command : list.commands) {
      if (command.callback || !command.element_count) continue;
      const OverlayTexture* texture =
          command.texture ? reinterpret_cast<const OverlayTexture*>(uintptr_t(command.texture)) : white_.get();
      const int32_t left = clamp(std::floor((command.clip[0] - frame.display_x) * scale_x), width);
      const int32_t top = clamp(std::floor((command.clip[1] - frame.display_y) * scale_y), height);
      const int32_t right = clamp(std::ceil((command.clip[2] - frame.display_x) * scale_x), width);
      const int32_t bottom = clamp(std::ceil((command.clip[3] - frame.display_y) * scale_y), height);
      if (right <= left || bottom <= top) continue;
      OverlayDraw draw;
      draw.first_index = list_index_base + command.index_offset;
      draw.index_count = command.element_count;
      draw.base_vertex = int32_t(list_vertex_base + command.vertex_offset);
      draw.texture = texture->view;
      draw.scissor = {{left, top}, {uint32_t(right - left), uint32_t(bottom - top)}};
      draws.push_back(draw);
    }
    list_vertex_base += uint32_t(list.vertex_count);
    list_index_base += uint32_t(list.index_count);
  }
  if (draws.empty()) return;
  passes_->overlay(cmd, target, slot.vertices.handle, 0, slot.indices.handle, 0, scale_offset, draws);
  ++stats_.rendered;
  stats_.draws += draws.size();
  last_.held = true;
  last_.slot = slot_;
  last_.width = width;
  last_.height = height;
  std::copy(std::begin(scale_offset), std::end(scale_offset), std::begin(last_.scale_offset));
  last_.draws = std::move(draws);
}

bool Overlay::draw_again(VkCommandBuffer cmd, const PassTarget& target) {
  if (!device_ || !target.view || !last_.held || slot_open_) return false;
  if (target.width != last_.width || target.height != last_.height) return false;
  const Slot& slot = slots_[last_.slot];
  passes_->overlay(cmd, target, slot.vertices.handle, 0, slot.indices.handle, 0, last_.scale_offset, last_.draws);
  last_.again = true;  // the buffers stay until the GPU is done with this frame too (close)
  ++stats_.again;
  return true;
}

void Overlay::close(uint64_t point) {
  if (!device_) return;
  if (slot_open_) {
    slots_[slot_].point = point;
    slot_ = (slot_ + 1) % (kMaxFramesInFlight + 1);
    slot_open_ = false;
  }
  if (last_.again) slots_[last_.slot].point = point;
  last_.again = false;
  size_t kept = 0;
  for (Retired& r : retired_) {
    if (r.point == UINT64_MAX) r.point = point;
    if (device_->graphics.passed(r.point)) {
      if (r.view) device_->fn.vkDestroyImageView(device_->handle, r.view, nullptr);
      if (r.image.handle) allocator_->destroy(r.image);
      if (r.buffer.handle) allocator_->destroy(r.buffer);
    } else {
      retired_[kept++] = r;
    }
  }
  retired_.resize(kept);
}

}  // namespace bf::render::present
