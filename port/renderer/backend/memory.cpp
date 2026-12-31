// Memory, buffers, images and the upload staging ring (task T-0153). The allocator is our own: blocks for each
// memory type, cut by a first fit free list. No allocator library is vendored.
#include "backend.h"
#include "later.h"

#include <algorithm>
#include <atomic>
#include <string>

namespace bf::render::backend {

namespace {

VkDeviceSize align_up(VkDeviceSize value, VkDeviceSize alignment) {
  return alignment > 1 ? (value + alignment - 1) / alignment * alignment : value;
}

constexpr VkMemoryPropertyFlags kDeviceLocal = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
constexpr VkMemoryPropertyFlags kHostVisible = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
constexpr VkMemoryPropertyFlags kHostCoherent = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
constexpr VkMemoryPropertyFlags kHostCached = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
// Types we never take: lazily allocated (transient attachments), protected, and the AMD device coherent ones.
constexpr VkMemoryPropertyFlags kNever = VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT | VK_MEMORY_PROPERTY_PROTECTED_BIT |
                                         VK_MEMORY_PROPERTY_DEVICE_COHERENT_BIT_AMD |
                                         VK_MEMORY_PROPERTY_DEVICE_UNCACHED_BIT_AMD;

// The smallest block that is made for more than one piece: a page of the game's memory (../draw/src/geometry.cpp).
constexpr VkDeviceSize kLeastBlock = VkDeviceSize(2) << 20;

// A score for a memory type and a use; -1 when the type cannot serve it. Higher is tried first.
int score(VkMemoryPropertyFlags f, MemoryUse use) {
  if (f & kNever) return -1;
  switch (use) {
    case MemoryUse::kDevice:
      // The PC's memory last: slow for the card, but a card with too little of its own still draws everything.
      if (!(f & kDeviceLocal)) return 0;
      // Device memory the host cannot see first, so that the small host visible part (the BAR) stays free.
      return (f & kHostVisible) ? 1 : 2;
    case MemoryUse::kUpload:
      if (!(f & kHostVisible)) return -1;
      // Plain coherent system memory first; cached memory is slow to write combine; device local host visible
      // memory is scarce.
      return 1 + ((f & kHostCoherent) ? 4 : 0) + ((f & kDeviceLocal) ? 0 : 2) + ((f & kHostCached) ? 0 : 1);
    case MemoryUse::kReadback:
      if (!(f & kHostVisible)) return -1;
      return 1 + ((f & kHostCached) ? 4 : 0) + ((f & kHostCoherent) ? 2 : 0) + ((f & kDeviceLocal) ? 0 : 1);
  }
  return -1;
}

// What a block of the card's memory holds, by what a frame loses when Windows moves it into the PC's memory.
enum Kind : uint32_t {
  kDrawnInto,  // render targets and what a compute shader writes
  kBuffers,    // the game's memory, indices
  kRead,       // textures
  kAny,        // one kind for all: not told apart, or memory of the PC
};

constexpr VkImageUsageFlags kWritten = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                       VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_STORAGE_BIT;

Kind kind_of(const MemoryPiece& holds) {
  if (holds.format == VK_FORMAT_UNDEFINED) return kBuffers;
  return holds.usage & kWritten ? kDrawnInto : kRead;
}

}  // namespace

struct Allocator::Block {
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceSize size = 0;
  uint32_t type = 0;
  uint32_t kind = kAny;
  bool linear = true;
  bool dedicated = false;
  bool coherent = true;
  uint8_t* mapped = nullptr;
  VkDeviceSize used = 0;
  uint32_t count = 0;  // allocations in it
  struct Range {
    VkDeviceSize offset, size;
  };
  std::vector<Range> free;  // sorted by offset, never touching each other
  std::vector<MemoryPiece> pieces;  // sorted by offset
};

Allocator::Allocator() = default;
Allocator::~Allocator() { destroy(); }

bool Allocator::create(Device& device, VkDeviceSize block_size, const MemoryPlan& plan) {
  destroy();
  device_ = &device;
  block_size_ = block_size;
  plan_ = plan;
  return device.handle != VK_NULL_HANDLE;
}

void Allocator::destroy() {
  std::lock_guard<std::mutex> hold(lock_);
  if (device_) {
    for (std::unique_ptr<Block>& b : blocks_) {
      if (b->count) log(1, "a memory block freed with %u allocations still in it", b->count);
      if (b->mapped) device_->fn.vkUnmapMemory(device_->handle, b->memory);
      device_->fn.vkFreeMemory(device_->handle, b->memory, nullptr);
    }
  }
  blocks_.clear();
  used_ = 0;
  allocations_ = 0;
  off_card_ = off_card_told_ = 0;
  refusals_ = 0;
  for (Refused& refused : refused_) refused = {};
  device_ = nullptr;
}

std::vector<uint32_t> Allocator::types_for(uint32_t type_bits, MemoryUse use) const {
  std::vector<uint32_t> types;
  const VkPhysicalDeviceMemoryProperties& m = device_->memory;
  for (uint32_t t = 0; t < m.memoryTypeCount; ++t)
    if ((type_bits & (1u << t)) && score(m.memoryTypes[t].propertyFlags, use) >= 0) types.push_back(t);
  // Highest score first; for equal scores the order of the device's list.
  std::stable_sort(types.begin(), types.end(), [&](uint32_t a, uint32_t b) {
    return score(m.memoryTypes[a].propertyFlags, use) > score(m.memoryTypes[b].propertyFlags, use);
  });
  return types;
}

bool Allocator::new_block(uint32_t type, VkDeviceSize size, bool linear, uint32_t kind, bool dedicated, Block*& out) {
  Refused& refused = refused_[type];
  const auto now = std::chrono::steady_clock::now();
  if (refused.size && size >= refused.size && now - refused.at < std::chrono::seconds(1)) return false;
  const Functions& fn = device_->fn;
  VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  info.allocationSize = size;
  info.memoryTypeIndex = type;
  VkMemoryPriorityAllocateInfoEXT weight{VK_STRUCTURE_TYPE_MEMORY_PRIORITY_ALLOCATE_INFO_EXT};
  if (plan_.weights && device_->features.memory_priority && kind != kAny) {
    weight.priority = kind == kDrawnInto ? 1.0f : kind == kBuffers ? 0.9f : 0.5f;
    info.pNext = &weight;
  }
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkResult made = fn.vkAllocateMemory(device_->handle, &info, nullptr, &memory);
  // What was freed may still be on its way back to the driver (later.h).
  if (made != VK_SUCCESS && wait_for_freed_memory(device_->handle))
    made = fn.vkAllocateMemory(device_->handle, &info, nullptr, &memory);
  if (made != VK_SUCCESS) {
    refused = {size, now};
    return false;
  }
  auto block = std::make_unique<Block>();
  block->memory = memory;
  block->size = size;
  block->type = type;
  block->kind = kind;
  block->linear = linear;
  block->dedicated = dedicated;
  const VkMemoryPropertyFlags flags = device_->memory.memoryTypes[type].propertyFlags;
  block->coherent = (flags & kHostCoherent) != 0;
  if (flags & kHostVisible) {
    void* p = nullptr;
    if (fn.vkMapMemory(device_->handle, memory, 0, VK_WHOLE_SIZE, 0, &p) != VK_SUCCESS) {
      fn.vkFreeMemory(device_->handle, memory, nullptr);
      return false;
    }
    block->mapped = static_cast<uint8_t*>(p);
  }
  block->free.push_back({0, size});
  out = block.get();
  blocks_.push_back(std::move(block));
  return true;
}

bool Allocator::allocate_in(uint32_t type, const VkMemoryRequirements& r, bool linear, uint32_t kind,
                            const MemoryPiece& holds, Allocation& out) {
  const VkDeviceSize block_size = kind == kRead && plan_.texture_block ? plan_.texture_block : block_size_;
  const bool dedicated =
      r.size > block_size / 2 || (kind == kDrawnInto && plan_.own_target && r.size >= plan_.own_target);
  Block* block = nullptr;
  VkDeviceSize offset = 0;
  size_t range_index = 0;
  if (!dedicated) {
    for (std::unique_ptr<Block>& b : blocks_) {
      if (b->dedicated || b->type != type || b->linear != linear || b->kind != kind) continue;
      for (size_t i = 0; i < b->free.size(); ++i) {
        const Block::Range& f = b->free[i];
        const VkDeviceSize at = align_up(f.offset, r.alignment);
        if (at + r.size <= f.offset + f.size) {
          block = b.get();
          offset = at;
          range_index = i;
          break;
        }
      }
      if (block) break;
    }
  }
  if (!block) {
    // Where the card has no room for a whole block there may be some for a smaller one.
    VkDeviceSize size = dedicated ? r.size : block_size;
    while (!new_block(type, size, linear, kind, dedicated, block)) {
      size /= 2;
      if (dedicated || size < std::max(r.size, kLeastBlock)) return false;
    }
    offset = 0;
    range_index = 0;
  }
  // Cut [offset, offset + size) out of the free range, leaving what is before and after it.
  const Block::Range f = block->free[range_index];
  block->free.erase(block->free.begin() + std::ptrdiff_t(range_index));
  std::vector<Block::Range> rest;
  if (offset > f.offset) rest.push_back({f.offset, offset - f.offset});
  if (offset + r.size < f.offset + f.size) rest.push_back({offset + r.size, f.offset + f.size - (offset + r.size)});
  block->free.insert(block->free.begin() + std::ptrdiff_t(range_index), rest.begin(), rest.end());
  MemoryPiece piece = holds;
  piece.offset = offset;
  piece.size = r.size;
  block->pieces.insert(std::upper_bound(block->pieces.begin(), block->pieces.end(), offset,
                                        [](VkDeviceSize at, const MemoryPiece& p) { return at < p.offset; }),
                       piece);
  block->used += r.size;
  ++block->count;
  used_ += r.size;
  ++allocations_;

  out.memory = block->memory;
  out.offset = offset;
  out.size = r.size;
  out.mapped = block->mapped ? block->mapped + offset : nullptr;
  out.type = type;
  out.coherent = block->coherent;
  out.block = block;
  return true;
}

bool Allocator::allocate(const VkMemoryRequirements& requirements, MemoryUse use, bool linear, Allocation& out,
                         const MemoryPiece& holds) {
  out = Allocation{};
  if (!device_ || requirements.size == 0) return false;
  const uint32_t kind = plan_.apart && use == MemoryUse::kDevice ? kind_of(holds) : kAny;
  std::lock_guard<std::mutex> hold(lock_);
  // The best type first; when its heap is full, the next one.
  for (uint32_t type : types_for(requirements.memoryTypeBits, use)) {
    if (!allocate_in(type, requirements, linear, kind, holds, out)) continue;
    if (use == MemoryUse::kDevice && !(device_->memory.memoryTypes[type].propertyFlags & kDeviceLocal)) {
      ++refusals_;
      out.off_card = true;
      off_card_ += requirements.size;
      if (off_card_ >= off_card_told_) {
        // Where it lies is the driver's: NVIDIA's (621.47) keeps such memory on the card while there is room.
        log(1, "the graphics card gave no memory of its own: %llu MB are asked of the PC's, which the card reads slowly",
            (unsigned long long)(off_card_ >> 20));
        off_card_told_ = std::max<VkDeviceSize>(off_card_ * 2, VkDeviceSize(64) << 20);
      }
    }
    return true;
  }
  // Whoever asked asks again at the next frame, so the log gets the first and then ever fewer of them.
  if (++refusals_; (refusals_ & (refusals_ - 1)) == 0)
    log(2, "no memory for %llu bytes (use %d, types 0x%x), refusal %llu", (unsigned long long)requirements.size,
        int(use), requirements.memoryTypeBits, (unsigned long long)refusals_);
  return false;
}

void Allocator::free(Allocation& a) {
  if (!a.block || !device_) {
    a = Allocation{};
    return;
  }
  std::lock_guard<std::mutex> hold(lock_);
  Block* block = static_cast<Block*>(a.block);
  // Put the range back and join it with its neighbours.
  auto& list = block->free;
  auto at = std::lower_bound(list.begin(), list.end(), a.offset,
                             [](const Block::Range& r, VkDeviceSize offset) { return r.offset < offset; });
  at = list.insert(at, {a.offset, a.size});
  if (at + 1 != list.end() && at->offset + at->size == (at + 1)->offset) {
    at->size += (at + 1)->size;
    list.erase(at + 1);
  }
  if (at != list.begin() && (at - 1)->offset + (at - 1)->size == at->offset) {
    (at - 1)->size += at->size;
    list.erase(at);
  }
  const auto piece = std::lower_bound(block->pieces.begin(), block->pieces.end(), a.offset,
                                      [](const MemoryPiece& p, VkDeviceSize offset) { return p.offset < offset; });
  if (piece != block->pieces.end() && piece->offset == a.offset) block->pieces.erase(piece);
  if (a.off_card) off_card_ -= a.size;
  block->used -= a.size;
  --block->count;
  used_ -= a.size;
  --allocations_;
  // An empty block is freed, unless it is the last block of its kind (kept for the next request).
  if (block->count == 0) {
    bool other = false;
    for (const std::unique_ptr<Block>& b : blocks_)
      if (b.get() != block && !b->dedicated && b->type == block->type && b->linear == block->linear &&
          b->kind == block->kind)
        other = true;
    if (block->dedicated || other) {
      if (block->mapped) device_->fn.vkUnmapMemory(device_->handle, block->memory);
      device_->fn.vkFreeMemory(device_->handle, block->memory, nullptr);
      for (Refused& refused : refused_) refused = {};
      blocks_.erase(std::find_if(blocks_.begin(), blocks_.end(),
                                 [&](const std::unique_ptr<Block>& b) { return b.get() == block; }));
    }
  }
  a = Allocation{};
}

bool Allocator::make_buffer(VkDeviceSize size, VkBufferUsageFlags usage, MemoryUse use, Buffer& out) {
  out = Buffer{};
  const Functions& fn = device_->fn;
  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.size = size;
  info.usage = usage;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  if (fn.vkCreateBuffer(device_->handle, &info, nullptr, &out.handle) != VK_SUCCESS) {
    out.handle = VK_NULL_HANDLE;
    return false;
  }
  VkMemoryRequirements r{};
  fn.vkGetBufferMemoryRequirements(device_->handle, out.handle, &r);
  MemoryPiece holds;
  holds.usage = usage;
  if (!allocate(r, use, true, out.memory, holds) ||
      fn.vkBindBufferMemory(device_->handle, out.handle, out.memory.memory, out.memory.offset) != VK_SUCCESS) {
    destroy(out);
    return false;
  }
  out.size = size;
  return true;
}

bool Allocator::make_image(const VkImageCreateInfo& info, MemoryUse use, Image& out) {
  out = Image{};
  const Functions& fn = device_->fn;
  if (fn.vkCreateImage(device_->handle, &info, nullptr, &out.handle) != VK_SUCCESS) {
    out.handle = VK_NULL_HANDLE;
    return false;
  }
  VkMemoryRequirements r{};
  fn.vkGetImageMemoryRequirements(device_->handle, out.handle, &r);
  MemoryPiece holds;
  holds.usage = info.usage;
  holds.format = info.format;
  holds.extent = info.extent;
  holds.mips = info.mipLevels;
  holds.layers = info.arrayLayers;
  holds.samples = uint32_t(info.samples);
  if (!allocate(r, use, info.tiling == VK_IMAGE_TILING_LINEAR, out.memory, holds) ||
      fn.vkBindImageMemory(device_->handle, out.handle, out.memory.memory, out.memory.offset) != VK_SUCCESS) {
    destroy(out);
    return false;
  }
  static std::atomic<uint64_t> serials{0};
  out.serial = ++serials;
  out.format = info.format;
  out.extent = info.extent;
  out.mips = info.mipLevels;
  out.layers = info.arrayLayers;
  return true;
}

void Allocator::destroy(Buffer& buffer) {
  if (buffer.handle) device_->fn.vkDestroyBuffer(device_->handle, buffer.handle, nullptr);
  free(buffer.memory);
  buffer = Buffer{};
}

void Allocator::destroy(Image& image) {
  if (image.handle) device_->fn.vkDestroyImage(device_->handle, image.handle, nullptr);
  free(image.memory);
  image = Image{};
}

void Allocator::range(const Allocation& a, VkDeviceSize offset, VkDeviceSize size, VkMappedMemoryRange& out) const {
  const Block* block = static_cast<const Block*>(a.block);
  const VkDeviceSize atom = device_->properties.limits.nonCoherentAtomSize;
  const VkDeviceSize begin = a.offset + offset;
  const VkDeviceSize end = size == VK_WHOLE_SIZE ? a.offset + a.size : begin + size;
  const VkDeviceSize first = atom > 1 ? begin / atom * atom : begin;
  VkDeviceSize last = align_up(end, atom);
  if (last > block->size) last = block->size;
  out = VkMappedMemoryRange{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
  out.memory = a.memory;
  out.offset = first;
  out.size = last - first;
}

void Allocator::flush(const Allocation& a, VkDeviceSize offset, VkDeviceSize size) {
  if (a.coherent || !a.mapped || size == 0) return;
  VkMappedMemoryRange r;
  range(a, offset, size, r);
  device_->fn.vkFlushMappedMemoryRanges(device_->handle, 1, &r);
}

void Allocator::invalidate(const Allocation& a, VkDeviceSize offset, VkDeviceSize size) {
  if (a.coherent || !a.mapped || size == 0) return;
  VkMappedMemoryRange r;
  range(a, offset, size, r);
  device_->fn.vkInvalidateMappedMemoryRanges(device_->handle, 1, &r);
}

uint64_t Allocator::refusals() const {
  std::lock_guard<std::mutex> hold(lock_);
  return refusals_;
}

Allocator::Stats Allocator::stats() const {
  std::lock_guard<std::mutex> hold(lock_);
  Stats s;
  for (const std::unique_ptr<Block>& b : blocks_) {
    ++s.blocks;
    s.block_bytes += b->size;
    if (b->dedicated) ++s.dedicated;
  }
  s.used_bytes = used_;
  s.allocations = allocations_;
  return s;
}

void Allocator::list(std::vector<MemoryBlock>& out) const {
  std::lock_guard<std::mutex> hold(lock_);
  out.clear();
  for (const std::unique_ptr<Block>& b : blocks_)
    out.push_back({b->memory, b->size, b->used, b->type, b->dedicated, b->pieces});
}

// ---------------------------------------------------------------------------------------------------------------
// Staging

bool Staging::create(Allocator& allocator, Queue& queue, VkDeviceSize capacity) {
  destroy();
  allocator_ = &allocator;
  queue_ = &queue;
  if (!allocator.make_buffer(capacity, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, MemoryUse::kUpload, buffer_)) return false;
  allocator.device()->name(VK_OBJECT_TYPE_BUFFER, uint64_t(buffer_.handle), "bf staging ring");
  capacity_ = capacity;
  head_ = tail_ = open_begin_ = 0;
  open_ = live_ = false;
  segments_.clear();
  waits_ = 0;
  return true;
}

void Staging::destroy() {
  if (!allocator_) return;
  if (!segments_.empty()) queue_->wait(segments_.back().point);
  if (buffer_.handle) allocator_->destroy(buffer_);
  segments_.clear();
  allocator_ = nullptr;
  queue_ = nullptr;
  capacity_ = 0;
}

bool Staging::release_oldest() {
  if (segments_.empty()) return false;
  const Segment s = segments_.front();
  if (!queue_->passed(s.point)) {
    ++waits_;
    if (!queue_->wait(s.point)) return false;
  }
  segments_.pop_front();
  tail_ = s.end;
  if (segments_.empty() && !open_) {
    live_ = false;
    head_ = tail_ = 0;
  }
  return true;
}

bool Staging::reserve(VkDeviceSize size, VkDeviceSize alignment, Slice& out) {
  if (!allocator_ || size == 0 || size > capacity_) return false;
  // Pieces whose submit has passed are given back without waiting.
  while (!segments_.empty() && queue_->passed(segments_.front().point)) release_oldest();
  for (;;) {
    VkDeviceSize at = 0;
    bool fits = false;
    if (!live_) {
      head_ = tail_ = 0;
      fits = true;
    } else if (head_ > tail_) {
      at = align_up(head_, alignment);
      if (at + size <= capacity_) {
        fits = true;
      } else if (size <= tail_) {
        at = 0;  // the end of the ring is skipped; the segment's range covers it until it is passed
        fits = true;
      }
    } else if (head_ < tail_) {
      at = align_up(head_, alignment);
      fits = at + size <= tail_;
    }  // head_ == tail_ with pieces in use: full
    if (fits) {
      if (!open_) {
        open_begin_ = head_;
        open_ = true;
      }
      head_ = at + size;
      live_ = true;
      out.buffer = buffer_.handle;
      out.offset = at;
      out.size = size;
      out.data = buffer_.data() + at;
      return true;
    }
    if (!release_oldest()) return false;  // only open pieces left: they fill the ring
  }
}

void Staging::close(uint64_t point) {
  if (!open_) return;
  // Flush what was written since the open, in one or two ranges.
  if (head_ > open_begin_) {
    allocator_->flush(buffer_.memory, open_begin_, head_ - open_begin_);
  } else {
    allocator_->flush(buffer_.memory, open_begin_, capacity_ - open_begin_);
    allocator_->flush(buffer_.memory, 0, head_);
  }
  segments_.push_back({open_begin_, head_, point});
  open_ = false;
}

}  // namespace bf::render::backend
