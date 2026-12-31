// Where the blocks of an allocator lie just now. When all programs together want more than the card has, Windows moves
// whole blocks (one vkAllocateMemory each) into the PC's memory, and the card reads and writes them over the bus, ten
// times slower and worse. No call of Vulkan's says which ones. So each block is read: the card copies 2 MB of every 64
// out of it, with a time stamp before and behind each copy. For a developer: it waits for the card.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "backend.h"

namespace bf::render::backend {

class Places {
 public:
  struct Place {
    double speed = 0.0;    // GB a second, at the slowest part of the block; 0: a block that was not looked at
    bool outside = false;  // it lies in the PC's memory
  };

  bool create(Device& device, Queue& queue) {
    device_ = &device;
    VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = kStamps;
    return pool_.create(device, queue) &&
           device.fn.vkCreateQueryPool(device.handle, &info, nullptr, &stamps_) == VK_SUCCESS;
  }
  void destroy() {
    pool_.destroy();
    if (stamps_) device_->fn.vkDestroyQueryPool(device_->handle, stamps_, nullptr);
    stamps_ = VK_NULL_HANDLE;
  }

  // One place for each block of `blocks` (Allocator::list). `card` is the speed inside the card, for comparison.
  bool look(const std::vector<MemoryBlock>& blocks, std::vector<Place>& out, double* card = nullptr) {
    out.assign(blocks.size(), Place{});
    const Functions& fn = device_->fn;
    const VkDevice device = device_->handle;
    // What is copied into, new each time: the newest memory is in the card.
    VkBuffer into = VK_NULL_HANDLE;
    VkDeviceMemory into_memory = VK_NULL_HANDLE;
    uint32_t type = UINT32_MAX;
    for (uint32_t t = 0; t < device_->memory.memoryTypeCount && type == UINT32_MAX; ++t)
      if (looks_at(t)) type = t;
    constexpr VkBufferUsageFlags kBoth = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (type == UINT32_MAX || !make(2 * kPart, kBoth, into)) return false;
    VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    info.allocationSize = 2 * kPart;
    info.memoryTypeIndex = type;
    bool ok = fn.vkAllocateMemory(device, &info, nullptr, &into_memory) == VK_SUCCESS &&
              fn.vkBindBufferMemory(device, into, into_memory, 0) == VK_SUCCESS;

    struct Look {
      size_t block;  // blocks.size(): the card itself
      VkBuffer from;
      VkDeviceSize at;
    };
    std::vector<Look> looks{{blocks.size(), into, kPart}};
    std::vector<VkBuffer> buffers;
    for (size_t i = 0; ok && i < blocks.size(); ++i) {
      if (!looks_at(blocks[i].type) || blocks[i].size < kPart) continue;
      VkBuffer from = VK_NULL_HANDLE;
      if (!make(blocks[i].size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, from)) continue;
      buffers.push_back(from);
      VkMemoryRequirements needs{};
      fn.vkGetBufferMemoryRequirements(device, from, &needs);
      if (!(needs.memoryTypeBits >> blocks[i].type & 1) || needs.size > blocks[i].size ||
          fn.vkBindBufferMemory(device, from, blocks[i].memory, 0) != VK_SUCCESS)
        continue;
      for (VkDeviceSize at = 0; at + kPart <= blocks[i].size; at += VkDeviceSize(64) << 20)
        looks.push_back({i, from, at});
    }
    std::vector<double> best(looks.size(), 1e9);
    const double tick = double(device_->properties.limits.timestampPeriod) / 1e9;
    for (int round = 0; ok && round < 3; ++round) {
      for (size_t first = 0; ok && first < looks.size(); first += kStamps / 2) {
        const uint32_t count = uint32_t(std::min<size_t>(looks.size() - first, kStamps / 2));
        const VkCommandBuffer cmd = pool_.begin();
        if (!cmd) {
          ok = false;
          break;
        }
        fn.vkCmdResetQueryPool(cmd, stamps_, 0, 2 * count);
        for (uint32_t k = 0; k < count; ++k) {
          const Look& l = looks[first + k];
          VkMemoryBarrier all{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
          all.srcAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
          all.dstAccessMask = all.srcAccessMask;
          fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1,
                                  &all, 0, nullptr, 0, nullptr);
          fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, stamps_, 2 * k);
          const VkBufferCopy copy{l.at, 0, kPart};
          fn.vkCmdCopyBuffer(cmd, l.from, into, 1, &copy);
          fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1,
                                  &all, 0, nullptr, 0, nullptr);
          fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, stamps_, 2 * k + 1);
        }
        const uint64_t point = pool_.submit(cmd);
        ok = point && pool_.queue().wait(point);
        std::vector<uint64_t> times(2 * count);
        ok = ok && fn.vkGetQueryPoolResults(device, stamps_, 0, 2 * count, times.size() * 8, times.data(), 8,
                                            VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) == VK_SUCCESS;
        for (uint32_t k = 0; ok && k < count; ++k)
          best[first + k] = std::min(best[first + k], double(times[2 * k + 1] - times[2 * k]) * tick);
      }
    }
    if (ok) {
      const auto speed = [&](size_t i) { return double(kPart) / 1e9 / std::max(best[i], 1e-9); };
      const double inside = speed(0);
      if (card) *card = inside;
      for (size_t i = 1; i < looks.size(); ++i) {
        Place& p = out[looks[i].block];
        p.speed = p.speed > 0.0 ? std::min(p.speed, speed(i)) : speed(i);
        p.outside = p.speed < inside / 3.0;
      }
    }
    for (VkBuffer b : buffers) fn.vkDestroyBuffer(device, b, nullptr);
    if (into) fn.vkDestroyBuffer(device, into, nullptr);
    if (into_memory) fn.vkFreeMemory(device, into_memory, nullptr);
    return ok;
  }

 private:
  static constexpr VkDeviceSize kPart = VkDeviceSize(2) << 20;
  static constexpr uint32_t kStamps = 512;

  bool looks_at(uint32_t type) const {
    const VkMemoryPropertyFlags f = device_->memory.memoryTypes[type].propertyFlags;
    return (f & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) && !(f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
  }
  bool make(VkDeviceSize size, VkBufferUsageFlags usage, VkBuffer& out) const {
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size = size;
    info.usage = usage;
    return device_->fn.vkCreateBuffer(device_->handle, &info, nullptr, &out) == VK_SUCCESS;
  }

  Device* device_ = nullptr;
  CommandPool pool_;
  VkQueryPool stamps_ = VK_NULL_HANDLE;
};

// When to look. For seconds the card takes some times as long as it should for all of a frame but the 3D view: then a
// part of what we hold may lie in the PC's memory (docs/r2d/api.md, "A card that is slow for a while"). Such a time
// passes by itself and cannot be asked for, so a developer's program looks while it lasts and once more behind it.
class SlowCard {
 public:
  enum class Look { kNone, kSlow, kOver };
  // The means of the last seconds, in milliseconds a frame: the whole frame, and its 3D view.
  Look take(double whole, double view) {
    const double rest = whole - view;
    if (view < kView) return Look::kNone;  // a menu
    const bool slow = rest >= kRest && (rest >= 2.0 * view || rest >= 4.0 * usual_);
    if (slow_ > 0.0) {
      if (slow || rest > slow_ / 2.0) return Look::kNone;  // it lasts
      slow_ = 0.0;
      return Look::kOver;
    }
    if (!slow) {
      usual_ = std::min(usual_, rest);
      return Look::kNone;
    }
    if (looks_ == kLooks) return Look::kNone;
    ++looks_;
    slow_ = rest;
    return Look::kSlow;
  }

 private:
  static constexpr double kView = 0.2, kRest = 8.0;
  static constexpr uint32_t kLooks = 4;  // in a run
  double usual_ = 1e9;  // the least rest so far
  double slow_ = 0.0;   // the rest as such a time began; 0: none now
  uint32_t looks_ = 0;
};

// What a piece of memory is, for the list below.
inline std::string piece_told(const MemoryPiece& p) {
  char name[96];
  const bool drawn = p.usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
  if (p.format == VK_FORMAT_UNDEFINED) {
    std::snprintf(name, sizeof(name), "buffer of %llu MB", (unsigned long long)(p.size >> 20));
  } else if (drawn || (p.usage & VK_IMAGE_USAGE_STORAGE_BIT)) {
    std::snprintf(name, sizeof(name), "%s %ux%u format %d, %u samples%s", drawn ? "drawn into" : "written", p.extent.width,
                  p.extent.height, int(p.format), p.samples, p.layers > 1 ? ", layers" : "");
  } else {
    return "textures";
  }
  return name;
}

// What the allocator holds in the card's memory, by kinds, and how much of it lies in the PC's memory instead. `every`:
// the small kinds too, and each block with its largest piece. The blocks stand in the order in which they were made: on a
// full card the last ones lie outside (docs/r2d/pc.md, "What does help there is the order").
inline std::string places_told(Device& device, const Allocator& allocator, bool every = false) {
  std::vector<MemoryBlock> blocks;
  allocator.list(blocks);
  Places places;
  std::vector<Places::Place> where;
  double card = 0.0;
  if (!places.create(device, device.graphics) || !places.look(blocks, where, &card)) {
    places.destroy();
    return "the places could not be looked at\n";
  }
  std::string told;
  const auto tell = [&told](const char* format, auto... values) {
    char line[256];
    std::snprintf(line, sizeof(line), format, values...);
    told += line;
  };
  struct Sum {
    uint64_t pieces = 0, bytes = 0, outside = 0;
  };
  std::map<std::string, Sum> sums;
  uint64_t held = 0, used = 0, out = 0, count = 0, out_count = 0;
  for (size_t i = 0; i < blocks.size(); ++i) {
    if (where[i].speed <= 0.0) continue;
    held += blocks[i].size;
    used += blocks[i].used;
    ++count;
    if (where[i].outside) out += blocks[i].size, ++out_count;
    for (const MemoryPiece& p : blocks[i].pieces) {
      Sum& s = sums[piece_told(p)];
      ++s.pieces;
      s.bytes += p.size;
      if (where[i].outside) s.outside += p.size;
    }
  }
  tell("%llu blocks hold %.0f MB of the card's memory, %.0f MB of it used; %llu blocks of %.0f MB lie outside "
       "(inside the card a copy runs at %.0f GB a second)\n",
       (unsigned long long)count, double(held) / 1048576.0, double(used) / 1048576.0, (unsigned long long)out_count,
       double(out) / 1048576.0, card);
  std::vector<std::pair<std::string, Sum>> sorted(sums.begin(), sums.end());
  std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.second.bytes > b.second.bytes; });
  for (const auto& [name, s] : sorted) {
    if (!every && s.bytes < (uint64_t(4) << 20) && !s.outside) continue;
    tell("  %8.1f MB  %5llu  %s", double(s.bytes) / 1048576.0, (unsigned long long)s.pieces, name.c_str());
    if (s.outside) tell(", %.1f MB outside", double(s.outside) / 1048576.0);
    told += '\n';
  }
  if (every)
    for (size_t i = 0; i < blocks.size(); ++i)
      if (where[i].speed > 0.0) {
        const auto largest = std::max_element(blocks[i].pieces.begin(), blocks[i].pieces.end(),
                                              [](const MemoryPiece& a, const MemoryPiece& b) { return a.size < b.size; });
        tell("  block of %4llu MB, %4llu used, %4zu pieces, %6.1f GB a second%s: %s\n",
             (unsigned long long)(blocks[i].size >> 20), (unsigned long long)(blocks[i].used >> 20),
             blocks[i].pieces.size(), where[i].speed, where[i].outside ? ", outside" : "",
             largest == blocks[i].pieces.end() ? "nothing" : piece_told(*largest).c_str());
      }
  places.destroy();
  return told;
}
inline void print_places(Device& device, const Allocator& allocator, bool every = false, std::FILE* to = stdout) {
  std::fputs(places_told(device, allocator, every).c_str(), to);
}

}  // namespace bf::render::backend
