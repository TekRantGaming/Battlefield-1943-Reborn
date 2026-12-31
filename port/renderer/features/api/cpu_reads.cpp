// The Resolves whose texels the game's own code reads (cpu_reads.h).
#include "cpu_reads.h"

#include <algorithm>
#include <cstring>

#include "../../draw/src/host_resolve.h"
#include "../../resources/src/layout.h"

namespace bf::render::features {

namespace {

constexpr uint32_t k_8_8_8_8 = 6;

// The bytes of a word as the guest's endian orders them, for a host with the low byte first.
uint32_t swapped(uint32_t v, uint32_t endian) {
  switch (endian) {
    case 1: return (v & 0x00FF00FFu) << 8 | (v >> 8 & 0x00FF00FFu);
    case 2: return v << 24 | (v & 0xFF00u) << 8 | (v >> 8 & 0xFF00u) | v >> 24;
    case 3: return v << 16 | v >> 16;
    default: return v;
  }
}

}  // namespace

void CpuReads::start(draw::HostSession& session, uint8_t* physical, uint64_t size) {
  stop();
  session_ = &session;
  physical_ = physical;
  size_ = size;
}

void CpuReads::stop() {
  std::lock_guard<std::mutex> hold(mutex_);
  oldest_.store(kNothing, std::memory_order_release);
  copies_.clear();
  buffers_.clear();
  counts_.buffers = counts_.buffer_bytes = 0;
  session_ = nullptr;
}

bool CpuReads::record(uint32_t address) {
  if (!session_ || !physical_) return false;
  draw::ResolvedTexture* texture = session_->resolved().find_newest(address, false);
  const auto refuse = [&] {
    std::lock_guard<std::mutex> hold(mutex_);
    ++counts_.refused;
    return false;
  };
  if (!texture || !texture->made || !session_->settle(*texture) || texture->image.handle == VK_NULL_HANDLE) {
    return refuse();
  }
  const draw::ResolvedTexture::GuestLayout& to = texture->last_layout;
  if (!to.valid || to.slice != 0 || to.address != address || to.guest_format != k_8_8_8_8 ||
      texture->format != VK_FORMAT_R8G8B8A8_UNORM || !to.width || !to.height) {
    return refuse();
  }
  // The last word it writes.
  const uint64_t end = to.tiled ? resources::tiled_upper_bound_2d(to.width, to.height, to.pitch, 2)
                                : uint64_t(to.pitch) * (to.height - 1) * 4 + uint64_t(to.width) * 4;
  if (to.address + end > size_) return refuse();
  const VkDeviceSize bytes = VkDeviceSize(texture->width) * texture->height * 4;

  std::lock_guard<std::mutex> hold(mutex_);
  Copy copy;
  copy.width = texture->width, copy.height = texture->height;
  copy.to = to;
  copy.buffer = uint32_t(std::find_if(buffers_.begin(), buffers_.end(), [&](const Back& b) {
                           return !b.taken && b.memory.size >= bytes;
                         }) - buffers_.begin());
  if (copy.buffer == buffers_.size()) {
    Back made;
    if (counts_.buffer_bytes + bytes > kMostBytes ||
        !session_->allocator().make_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kReadback,
                                           made.memory)) {
      ++counts_.refused;
      return false;
    }
    buffers_.push_back(made);
    ++counts_.buffers;
    counts_.buffer_bytes += made.memory.size;
  }
  const VkCommandBuffer cmd = session_->frame_commands();
  if (cmd == VK_NULL_HANDLE) {
    ++counts_.refused;
    return false;
  }
  const backend::Device& device = session_->device();
  Back& back = buffers_[copy.buffer];
  draw::resolved_use(cmd, device, *texture, false, draw::TargetUse::kTransferSource);
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {texture->width, texture->height, 1};
  device.fn.vkCmdCopyImageToBuffer(cmd, texture->image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   back.memory.handle, 1, &region);
  VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  host.buffer = back.memory.handle;
  host.size = VK_WHOLE_SIZE;
  device.fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1,
                                 &host, 0, nullptr);
  back.taken = true;
  // After frame_commands, which may have made a submit.
  copy.after = session_->last_submit();
  if (copies_.empty()) oldest_.store(copy.after, std::memory_order_release);
  copies_.push_back(copy);
  ++counts_.recorded;
  return true;
}

void CpuReads::finish(uint64_t point) {
  if (oldest_.load(std::memory_order_acquire) >= point) return;
  std::lock_guard<std::mutex> hold(mutex_);
  while (!copies_.empty() && copies_.front().after < point) {
    write(copies_.front());
    buffers_[copies_.front().buffer].taken = false;
    copies_.pop_front();
  }
  oldest_.store(copies_.empty() ? kNothing : copies_.front().after, std::memory_order_release);
}

// Each guest texel takes the host texel at its middle, as NativeXRenderer's pass does.
void CpuReads::write(const Copy& copy) {
  const Back& back = buffers_[copy.buffer];
  session_->allocator().invalidate(back.memory.memory);
  const uint8_t* const from = back.memory.data();
  const draw::ResolvedTexture::GuestLayout& to = copy.to;
  uint8_t* const guest = physical_ + to.address;
  uint32_t any = 0, other = 0;
  for (uint32_t y = 0; y < to.height; ++y) {
    const uint32_t row = std::min(uint32_t((float(y) + 0.5f) * to.scale_y), copy.height - 1);
    for (uint32_t x = 0; x < to.width; ++x) {
      const uint32_t column = std::min(uint32_t((float(x) + 0.5f) * to.scale_x), copy.width - 1);
      uint32_t texel;  // red in the low byte
      std::memcpy(&texel, from + (size_t(row) * copy.width + column) * 4, 4);
      const uint32_t word = swapped(texel, to.endian);
      uint8_t* const at = guest + (to.tiled ? uint32_t(resources::tiled_offset_2d(int32_t(x), int32_t(y), to.pitch, 2))
                                            : (y * to.pitch + x) * 4);
      uint32_t before;
      std::memcpy(&before, at, 4);
      std::memcpy(at, &word, 4);
      any |= word;
      other |= word ^ before;
    }
  }
  ++counts_.written;
  counts_.changed += other != 0;
  counts_.held += any != 0;
}

CpuReads::Counts CpuReads::counts() const {
  std::lock_guard<std::mutex> hold(mutex_);
  return counts_;
}

}  // namespace bf::render::features
