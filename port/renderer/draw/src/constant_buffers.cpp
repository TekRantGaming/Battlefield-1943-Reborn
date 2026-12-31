// The constant buffers of the host draws (task T-0041). constant_buffers.h says what they are.
#include "constant_buffers.h"

#include <cstring>

namespace bf::render::draw {

namespace {

// AMD's driver for Windows lets a shader read 64 KiB from a dynamic buffer's offset on, whatever its range is, where it does
// not check buffers (DeviceConfig::robust_any).
constexpr uint32_t kPast = 65536;

}  // namespace

bool ConstantBuffers::create(backend::Device& device, backend::Allocator& allocator, backend::Queue& queue,
                             VkDescriptorSetLayout layout, VkDeviceSize capacity, std::string* error) {
  destroy();
  auto failed = [&](const char* what, VkResult result) {
    if (error) *error = std::string(what) + ": " + backend::result_name(result);
    destroy();
    return false;
  };
  const VkPhysicalDeviceLimits& limits = device.properties.limits;
  for (uint32_t range : kRange) {
    if (range > limits.maxUniformBufferRange) return failed("a constant buffer is over maxUniformBufferRange",
                                                            VK_ERROR_FEATURE_NOT_PRESENT);
  }
  if (limits.maxDescriptorSetUniformBuffersDynamic < kConstantsBindings) {
    return failed("maxDescriptorSetUniformBuffersDynamic", VK_ERROR_FEATURE_NOT_PRESENT);
  }
  device_ = &device;
  allocator_ = &allocator;
  queue_ = &queue;
  alignment_ = uint32_t(limits.minUniformBufferOffsetAlignment > 16 ? limits.minUniformBufferOffsetAlignment : 16);
  capacity_ = capacity / alignment_ * alignment_;
  // A draw writes at most about 15 KiB (its pieces with their alignment). A place in the ring has 32 bits.
  if (capacity_ < 65536) return failed("the ring is under 64 KiB", VK_ERROR_INITIALIZATION_FAILED);
  if (capacity_ > (VkDeviceSize(1) << 31)) return failed("the ring is over 2 GiB", VK_ERROR_INITIALIZATION_FAILED);
  // Room past the ring's end, so that a buffer at any offset of the ring is bound whole (kPast).
  if (!allocator.make_buffer(capacity_ + kPast, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                             backend::MemoryUse::kUpload, buffer_) ||
      !buffer_.data()) {
    return failed("the constant ring", VK_ERROR_OUT_OF_DEVICE_MEMORY);
  }
  std::memset(buffer_.data(), 0, size_t(capacity_ + kPast));
  allocator.flush(buffer_.memory);

  const backend::Functions& fn = device.fn;
  VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, kConstantsBindings};
  VkDescriptorPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool_info.maxSets = 1;
  pool_info.poolSizeCount = 1;
  pool_info.pPoolSizes = &size;
  VkResult result = fn.vkCreateDescriptorPool(device.handle, &pool_info, nullptr, &pool_);
  if (result != VK_SUCCESS) return failed("vkCreateDescriptorPool", result);
  VkDescriptorSetAllocateInfo set_info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  set_info.descriptorPool = pool_;
  set_info.descriptorSetCount = 1;
  set_info.pSetLayouts = &layout;
  result = fn.vkAllocateDescriptorSets(device.handle, &set_info, &set_);
  if (result != VK_SUCCESS) return failed("vkAllocateDescriptorSets", result);
  VkDescriptorBufferInfo infos[kConstantsBindings];
  VkWriteDescriptorSet writes[kConstantsBindings];
  for (uint32_t i = 0; i < kConstantsBindings; ++i) {
    infos[i] = {buffer_.handle, 0, kRange[i]};
    writes[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    writes[i].dstSet = set_;
    writes[i].dstBinding = i;
    writes[i].descriptorCount = 1;
    writes[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    writes[i].pBufferInfo = &infos[i];
  }
  fn.vkUpdateDescriptorSets(device.handle, kConstantsBindings, writes, 0, nullptr);
  head_ = tail_ = open_begin_ = 0;
  place_ = 0;
  kept_from_ = UINT64_MAX;
  closed_.clear();
  stats_ = Stats();
  for (Last& last : last_) last = Last();
  return true;
}

void ConstantBuffers::destroy() {
  if (device_) {
    if (pool_) device_->fn.vkDestroyDescriptorPool(device_->handle, pool_, nullptr);
    if (allocator_) allocator_->destroy(buffer_);
  }
  pool_ = VK_NULL_HANDLE;
  set_ = VK_NULL_HANDLE;
  buffer_ = backend::Buffer();
  device_ = nullptr;
  allocator_ = nullptr;
  queue_ = nullptr;
  closed_.clear();
  capacity_ = 0;
  for (Last& last : last_) last = Last();
}

bool ConstantBuffers::wait_oldest() {
  if (closed_.empty()) return false;
  const Segment s = closed_.front();
  // Read by commands that are not submitted yet: a piece bound again (keep) may lie in a segment whose own submit has
  // passed, and `change` must not write over it.
  if (s.point == kPending || s.end > kept_from_) return false;
  if (!queue_->passed(s.point)) {
    ++stats_.waits;
    if (!queue_->wait(s.point)) return false;
  }
  closed_.pop_front();
  tail_ = s.end;
  return true;
}

bool ConstantBuffers::reserve(const uint32_t (&bytes)[kConstantsBindings]) {
  uint32_t room = 0;
  for (uint32_t i = 0; i < kConstantsBindings; ++i) {
    if (bytes[i] > kRange[i]) return false;
    room += aligned(bytes[i]);
  }
  if (!device_ || room > capacity_) return false;  // it would never fit
  // In one run, not across the end of the ring: the rest of the ring is skipped then.
  const bool wrap = place_ + room > capacity_;
  const uint64_t skip = wrap ? capacity_ - place_ : 0;
  while (head_ + skip + room - tail_ > capacity_) {
    if (!wait_oldest()) return false;
  }
  if (wrap) place_ = 0;
  head_ += skip;
  return true;
}

bool ConstantBuffers::place(const uint32_t (&bytes)[kConstantsBindings], uint8_t* (&to)[kConstantsBindings]) {
  if (!reserve(bytes)) return false;
  for (uint32_t i = 0; i < kConstantsBindings; ++i) {
    if (!bytes[i]) continue;
    last_[i] = {true, place_, head_};
    to[i] = buffer_.data() + place_;
    const uint32_t size = aligned(bytes[i]);
    head_ += size;
    place_ += size;
    ++stats_.written[i];
    stats_.written_bytes += bytes[i];
  }
  return true;
}

void ConstantBuffers::bind(uint32_t read, Bound& out) {
  out.set = set_;
  out.oldest = head_;
  for (uint32_t i = 0; i < kConstantsBindings; ++i) {
    const Last& last = last_[i];
    out.offsets[i] = last.place;
    if (((read >> i) & 1) && last.at < out.oldest) out.oldest = last.at;
  }
  ++stats_.draws;
}

bool ConstantBuffers::keep(const Bound& bound) {
  if (!device_ || !bound.set || head_ - bound.oldest > capacity_) return false;  // written over
  if (bound.oldest < tail_) {
    // Its submit has passed and its room was given back: taken again, until the next close says which submit reads it.
    closed_.push_front({tail_, kPending});
    tail_ = bound.oldest;
  }
  if (bound.oldest < kept_from_) kept_from_ = bound.oldest;
  return true;
}

bool ConstantBuffers::change(const Bound& from, const uint32_t (&bytes)[kConstantsBindings],
                             const void* const (&data)[kConstantsBindings], Bound& out) {
  if (!reserve(bytes)) return false;
  out = from;
  for (uint32_t i = 0; i < kConstantsBindings; ++i) {
    if (!bytes[i]) continue;
    std::memcpy(buffer_.data() + place_, data[i], bytes[i]);
    out.offsets[i] = place_;
    const uint32_t size = aligned(bytes[i]);
    head_ += size;
    place_ += size;
    stats_.written_bytes += bytes[i];
  }
  return true;
}

void ConstantBuffers::close(uint64_t point) {
  if (!device_) return;
  if (kept_from_ != UINT64_MAX) {
    // What was bound again stays until this submit has passed.
    for (Segment& s : closed_) {
      if (s.point == kPending || s.end > kept_from_) s.point = point;
    }
    kept_from_ = UINT64_MAX;
  }
  if (head_ == open_begin_) return;
  // The pieces since the last close, flushed when the memory is not coherent.
  const uint64_t begin = open_begin_ % capacity_, end = head_ % capacity_;
  if (head_ - open_begin_ >= capacity_ || end <= begin) {
    allocator_->flush(buffer_.memory, 0, capacity_);
  } else {
    allocator_->flush(buffer_.memory, begin, end - begin);
  }
  closed_.push_back({head_, point});
  open_begin_ = head_;
  for (Last& last : last_) last.held = false;
}

}  // namespace bf::render::draw
