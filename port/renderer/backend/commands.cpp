// Command pools, the frames in flight and their submission (task T-0153).
#include "backend.h"
#include "calls.h"

namespace bf::render::backend {

namespace {

VkCommandPool make_pool(Device& device, uint32_t family, VkCommandPoolCreateFlags flags) {
  VkCommandPoolCreateInfo info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
  info.flags = flags;
  info.queueFamilyIndex = family;
  VkCommandPool pool = VK_NULL_HANDLE;
  if (device.fn.vkCreateCommandPool(device.handle, &info, nullptr, &pool) != VK_SUCCESS) return VK_NULL_HANDLE;
  return pool;
}

VkCommandBuffer allocate_buffer(Device& device, VkCommandPool pool) {
  VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  info.commandPool = pool;
  info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  info.commandBufferCount = 1;
  VkCommandBuffer buffer = VK_NULL_HANDLE;
  if (device.fn.vkAllocateCommandBuffers(device.handle, &info, &buffer) != VK_SUCCESS) return VK_NULL_HANDLE;
  return buffer;
}

bool begin_buffer(Device& device, VkCommandBuffer buffer) {
  VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  info.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  return device.fn.vkBeginCommandBuffer(buffer, &info) == VK_SUCCESS;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// CommandPool

bool CommandPool::create(Device& device, Queue& queue) {
  destroy();
  device_ = &device;
  queue_ = &queue;
  pool_ = make_pool(device, queue.family,
                    VK_COMMAND_POOL_CREATE_TRANSIENT_BIT | VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT);
  return pool_ != VK_NULL_HANDLE;
}

void CommandPool::through(CallThread* calls) {
  if (calls_) calls_->forget();
  calls_ = calls && calls->running() ? calls : nullptr;
}

void CommandPool::destroy() {
  if (!device_) return;
  through(nullptr);
  if (!used_.empty()) queue_->wait(used_.back().point);
  if (pool_) device_->fn.vkDestroyCommandPool(device_->handle, pool_, nullptr);  // frees its buffers
  pool_ = VK_NULL_HANDLE;
  used_.clear();
  free_.clear();
  device_ = nullptr;
  queue_ = nullptr;
}

VkCommandBuffer CommandPool::begin() {
  if (!pool_) return VK_NULL_HANDLE;
  // Buffers whose submit has passed come back, in order.
  while (!used_.empty() && queue_->passed(used_.front().point)) {
    free_.push_back(used_.front().buffer);
    used_.pop_front();
  }
  VkCommandBuffer buffer = VK_NULL_HANDLE;
  const bool used = !free_.empty();
  if (used) {
    buffer = free_.back();
    free_.pop_back();
    if (!calls_) device_->fn.vkResetCommandBuffer(buffer, 0);
  } else {
    if (calls_) calls_->finish();  // the pool is the thread's while there are calls
    buffer = allocate_buffer(*device_, pool_);
    if (!buffer) return VK_NULL_HANDLE;
  }
  if (!(calls_ ? calls_->begin(buffer, used) : begin_buffer(*device_, buffer))) {
    free_.push_back(buffer);
    return VK_NULL_HANDLE;
  }
  return buffer;
}

uint64_t CommandPool::submit(VkCommandBuffer buffer, const Queue::Wait* waits, uint32_t wait_count,
                             const VkSemaphore* signals, uint32_t signal_count, VkCommandBuffer front) {
  const VkCommandBuffer both[2] = {front, buffer};
  const uint32_t first = front ? 0 : 1;
  bool ended = true;
  for (uint32_t i = first; i < 2; ++i) {
    if (calls_) {
      calls_->end(both[i]);
    } else {
      ended &= device_->fn.vkEndCommandBuffer(both[i]) == VK_SUCCESS;
    }
  }
  if (!ended) {
    free_.insert(free_.end(), both + first, both + 2);
    return 0;
  }
  Queue::Submit s;
  s.buffers = both + first;
  s.buffer_count = 2 - first;
  s.waits = waits;
  s.wait_count = wait_count;
  s.signals = signals;
  s.signal_count = signal_count;
  s.calls = calls_;
  const uint64_t point = queue_->submit(s);
  if (!point) {
    free_.insert(free_.end(), both + first, both + 2);
    return 0;
  }
  for (uint32_t i = first; i < 2; ++i) used_.push_back({both[i], point});
  return point;
}

// ---------------------------------------------------------------------------------------------------------------
// FrameRing

bool FrameRing::create(Device& device, Queue& queue, uint32_t frames) {
  destroy();
  device_ = &device;
  queue_ = &queue;
  slots_.resize(frames ? frames : 1);
  for (Slot& slot : slots_) {
    slot.pool = make_pool(device, queue.family, VK_COMMAND_POOL_CREATE_TRANSIENT_BIT);
    if (!slot.pool) {
      destroy();
      return false;
    }
  }
  slot_ = 0;
  frame_ = 0;
  recording_ = false;
  waits_ = 0;
  return true;
}

void FrameRing::destroy() {
  if (!device_) return;
  for (Slot& slot : slots_) {
    if (slot.point) queue_->wait(slot.point);
    if (slot.pool) device_->fn.vkDestroyCommandPool(device_->handle, slot.pool, nullptr);
  }
  slots_.clear();
  device_ = nullptr;
  queue_ = nullptr;
}

VkCommandBuffer FrameRing::next_buffer(Slot& slot) {
  if (slot.used == slot.buffers.size()) {
    VkCommandBuffer buffer = allocate_buffer(*device_, slot.pool);
    if (!buffer) return VK_NULL_HANDLE;
    slot.buffers.push_back(buffer);
  }
  VkCommandBuffer buffer = slot.buffers[slot.used];
  if (!begin_buffer(*device_, buffer)) return VK_NULL_HANDLE;
  ++slot.used;
  return buffer;
}

VkCommandBuffer FrameRing::begin() {
  if (slots_.empty() || recording_) return VK_NULL_HANDLE;
  Slot& slot = slots_[slot_];
  if (slot.point && !queue_->passed(slot.point)) {
    ++waits_;
    if (!queue_->wait(slot.point)) return VK_NULL_HANDLE;
  }
  device_->fn.vkResetCommandPool(device_->handle, slot.pool, 0);
  slot.used = 0;
  VkCommandBuffer buffer = next_buffer(slot);
  if (!buffer) return VK_NULL_HANDLE;
  recording_ = true;
  ++frame_;
  return buffer;
}

VkCommandBuffer FrameRing::extra() {
  if (!recording_) return VK_NULL_HANDLE;
  return next_buffer(slots_[slot_]);
}

uint64_t FrameRing::submit(const Queue::Wait* waits, uint32_t wait_count, const VkSemaphore* signals,
                           uint32_t signal_count) {
  if (!recording_) return 0;
  Slot& slot = slots_[slot_];
  recording_ = false;
  slot_ = (slot_ + 1) % uint32_t(slots_.size());
  for (uint32_t i = 0; i < slot.used; ++i)
    if (device_->fn.vkEndCommandBuffer(slot.buffers[i]) != VK_SUCCESS) return 0;
  Queue::Submit s;
  s.buffers = slot.buffers.data();
  s.buffer_count = slot.used;
  s.waits = waits;
  s.wait_count = wait_count;
  s.signals = signals;
  s.signal_count = signal_count;
  const uint64_t point = queue_->submit(s);
  if (point) slot.point = point;
  return point;
}

}  // namespace bf::render::backend
