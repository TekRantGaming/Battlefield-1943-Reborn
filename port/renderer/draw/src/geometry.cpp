// The geometry buffers of the host draws (task T-0041). See geometry.h.
#include "geometry.h"

#include <cstring>

namespace bf::render::draw {

namespace {

constexpr VkDeviceSize kStagingAlignment = 16;

uint32_t index_size(IndexFormat format) { return format == IndexFormat::k16 ? 2 : 4; }

void set_error(std::string* error, const char* text) {
  if (error) *error = text;
}

}  // namespace

const char* index_problem_name(IndexProblem problem) {
  switch (problem) {
    case IndexProblem::kNone: return "none";
    case IndexProblem::kNoBuiltin: return "no built in index buffer, or the draw is past its end";
    case IndexProblem::kConvertedOverflow: return "the converted indices do not fit in the converted buffer";
    case IndexProblem::kConvertedNotCopied: return "the converted indices were not copied";
    case IndexProblem::kGuestRange: return "the guest index range is past the end of the guest buffer";
    case IndexProblem::kUnknownSource: return "unknown index source";
  }
  return "?";
}

namespace {
constexpr VkBufferUsageFlags kGuestUsage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                           VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
}

bool Geometry::make_guest(VkDeviceSize size) {
  if (size % kPage) return false;
  VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  info.flags = VK_BUFFER_CREATE_SPARSE_BINDING_BIT | VK_BUFFER_CREATE_SPARSE_RESIDENCY_BIT;
  info.size = size;
  info.usage = kGuestUsage;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  backend::Buffer made;
  if (device_->fn.vkCreateBuffer(device_->handle, &info, nullptr, &made.handle) != VK_SUCCESS) return false;
  VkMemoryRequirements needs{};
  device_->fn.vkGetBufferMemoryRequirements(device_->handle, made.handle, &needs);
  if (!needs.alignment || kPage % needs.alignment || needs.size > size) {
    device_->fn.vkDestroyBuffer(device_->handle, made.handle, nullptr);
    return false;
  }
  made.size = size;
  guest_ = made;
  pages_.assign(size_t(size / kPage), backend::Allocation{});
  there_.assign(pages_.size(), false);
  // Each page at a multiple of its size in the card's memory too, so that the card may map it as one.
  page_needs_ = {kPage, kPage, needs.memoryTypeBits};
  return true;
}

bool Geometry::reach(VkCommandBuffer cmd, VkDeviceSize begin, VkDeviceSize end) {
  if (pages_.empty() || begin >= end) return true;
  end = std::min(end, guest_.size);
  bool all = true;
  VkCommandBuffer fills = VK_NULL_HANDLE;
  backend::MemoryPiece holds;
  holds.usage = kGuestUsage;
  for (size_t p = size_t(begin / kPage); p * kPage < end; ++p) {
    if (there_[p]) continue;
    if (!pages_[p].memory) {
      if (!allocator_->allocate(page_needs_, backend::MemoryUse::kDevice, true, pages_[p], holds)) {
        all = false;
        continue;
      }
      ++bound_;
    }
    there_[p] = true;
    VkSparseMemoryBind bind{};
    bind.resourceOffset = p * kPage;
    bind.size = kPage;
    bind.memory = pages_[p].memory;
    bind.memoryOffset = pages_[p].offset;
    queue_->bind(guest_.handle, bind);
    // In front of the submit when copies go there: one of them may write into this page, though the write that is
    // recorded now stands among the draws.
    if (!fills) {
      fills = open_front();
      if (!fills) fills = cmd;
    }
    device_->fn.vkCmdFillBuffer(fills, guest_.handle, bind.resourceOffset, kPage, 0);
  }
  if (!fills) return all;
  device_->binder.give();  // it comes while the rest of the submit is recorded
  VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  device_->fn.vkCmdPipelineBarrier(fills, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                   VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &b, 0,
                                   nullptr, 0, nullptr);
  ++stats_.barriers;
  return all;
}

void Geometry::take_lost(const std::function<void(uint32_t begin, uint32_t size)>& lost) {
  std::vector<backend::Binder::Part> parts;
  if (pages_.empty() || !device_->binder.lost(parts)) return;
  for (const auto& [buffer, part] : parts) {
    if (buffer != guest_.handle) continue;
    there_[size_t(part.resourceOffset / kPage)] = false;
    lost(uint32_t(part.resourceOffset), uint32_t(part.size));
  }
}

bool Geometry::create(backend::Device& device, backend::Allocator& allocator, backend::Queue& queue,
                      const Primitives& primitives, const GeometryConfig& config, std::string* error) {
  destroy();
  device_ = &device;
  allocator_ = &allocator;
  queue_ = &queue;
  stats_ = Stats{};

  // N07: one storage buffer, or 2 or 4 equal parts (memory_parts).
  parts_ = memory_parts(device.properties.limits.maxStorageBufferRange);
  if (device.properties.limits.maxStorageBufferRange < config.guest_bytes / parts_ || config.guest_bytes % parts_) {
    set_error(error, "the device cannot bind guest memory as 4 storage buffers (maxStorageBufferRange)");
    destroy();
    return false;
  }
  // The guest buffer: read by the vertex shaders (vertex fetch) and as the index buffer of guest indices, written
  // by copies, and read by copies (resolves read back to the CPU, T-0042's readback list).
  if (!(config.sparse && device.features.sparse_buffers && make_guest(config.guest_bytes)) &&
      !allocator.make_buffer(config.guest_bytes, kGuestUsage, backend::MemoryUse::kDevice, guest_)) {
    set_error(error, "no device memory for the guest buffer");
    destroy();
    return false;
  }
  device.name(VK_OBJECT_TYPE_BUFFER, uint64_t(guest_.handle), "bf guest memory");
  const std::vector<uint8_t>& builtin = primitives.builtin();
  if (!builtin.empty()) {
    // Read by copies too: the test compares what the card holds with the host's table.
    if (!allocator.make_buffer(builtin.size(),
                               VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                   VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                               backend::MemoryUse::kDevice, builtin_)) {
      set_error(error, "no device memory for the built in index buffer");
      destroy();
      return false;
    }
    device.name(VK_OBJECT_TYPE_BUFFER, uint64_t(builtin_.handle), "bf built in indices");
  }
  if (!allocator.make_buffer(config.converted_bytes,
                             VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                 VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                             backend::MemoryUse::kDevice, converted_)) {
    set_error(error, "no device memory for the converted index buffer");
    destroy();
    return false;
  }
  device.name(VK_OBJECT_TYPE_BUFFER, uint64_t(converted_.handle), "bf converted indices");
  if (!staging_.create(allocator, queue, config.staging_bytes)) {
    set_error(error, "no memory for the staging ring");
    destroy();
    return false;
  }

  // Guest memory starts as zeros, so a draw that reads a range nothing uploaded reads the same every time. The
  // built in indices are copied once.
  backend::CommandPool pool;
  if (!pool.create(device, queue)) {
    set_error(error, "no command pool for the first copies");
    destroy();
    return false;
  }
  VkCommandBuffer cmd = pool.begin();
  if (!cmd) {
    set_error(error, "no command buffer for the first copies");
    destroy();
    return false;
  }
  if (pages_.empty()) device.fn.vkCmdFillBuffer(cmd, guest_.handle, 0, VK_WHOLE_SIZE, 0);
  pending_ = true;
  bool ok = true;
  if (!builtin.empty()) ok = copy(cmd, builtin_.handle, 0, builtin.data(), builtin.size());
  before_draws(cmd);
  read_ = false;  // nothing has drawn yet
  const uint64_t point = pool.submit(cmd);
  if (!point || !ok) {
    set_error(error, ok ? "the first copies were not submitted" : "no upload memory for the built in indices");
    destroy();
    return false;
  }
  submitted(point);
  if (!queue.wait(point)) {
    set_error(error, "the first copies did not finish");
    destroy();
    return false;
  }
  retire(false);
  stats_ = Stats{};
  return true;
}

void Geometry::destroy() {
  if (!allocator_) return;
  staging_.destroy();  // waits for its last closed point
  retire(true);
  if (!pages_.empty()) device_->binder.leave();
  if (guest_.handle) allocator_->destroy(guest_);  // a sparse one has no memory of its own
  for (backend::Allocation& page : pages_) allocator_->free(page);
  pages_.clear();
  there_.clear();
  bound_ = 0;
  if (builtin_.handle) allocator_->destroy(builtin_);
  if (converted_.handle) allocator_->destroy(converted_);
  guest_ = backend::Buffer{};
  builtin_ = backend::Buffer{};
  converted_ = backend::Buffer{};
  converted_copied_ = 0;
  read_ = pending_ = front_open_ = false;
  together_.clear();
  front_ = nullptr;
  device_ = nullptr;
  allocator_ = nullptr;
  queue_ = nullptr;
}

void Geometry::retire(bool wait_all) {
  size_t kept = 0;
  for (size_t i = 0; i < own_.size(); ++i) {
    Own& own = own_[i];
    bool done = own.point != 0 && queue_->passed(own.point);
    if (!done && wait_all) {
      // A buffer never submitted is not read by the GPU; a submitted one is waited for.
      done = own.point == 0 || queue_->wait(own.point);
    }
    if (done) {
      allocator_->destroy(own.buffer);
    } else {
      if (kept != i) own_[kept] = own;
      ++kept;
    }
  }
  own_.resize(kept);
}

resources::Range Geometry::index_range(const HostDraw& draw) {
  if (draw.source != IndexSource::kGuest && draw.source != IndexSource::kBuiltinForGuest) return {0, 0};
  return {draw.guest_base, draw.guest_base + draw.guest_bytes};
}

void Geometry::before_copies(VkCommandBuffer cmd) {
  before_writes(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT);
}

void Geometry::before_gpu_write(VkCommandBuffer cmd, VkDeviceSize begin, VkDeviceSize end) {
  reach(cmd, begin, end);
  before_writes(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT);
}

void Geometry::before_writes(VkCommandBuffer cmd, VkPipelineStageFlags stage, VkAccessFlags access) {
  // With copies in front, nobody notes the draws that read (`before_draws` is not asked for them).
  if (!read_ && !pending_ && !front_) return;
  // After draws that read the buffers (a write after a read) and after copies or GPU writes not yet behind a
  // barrier (a write after a write).
  VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  b.dstAccessMask = access;
  device_->fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, stage, 0, 1, &b, 0, nullptr, 0, nullptr);
  ++stats_.barriers;
  read_ = false;
  pending_ = false;
}

void Geometry::before_draws(VkCommandBuffer cmd) {
  if (pending_) {
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_SHADER_READ_BIT |
                      VK_ACCESS_TRANSFER_READ_BIT;
    device_->fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                     VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                                     0, 1, &b, 0, nullptr, 0, nullptr);
    ++stats_.barriers;
    pending_ = false;
  }
  read_ = true;
}

bool Geometry::copy(VkCommandBuffer cmd, VkBuffer to, VkDeviceSize offset, const uint8_t* data, VkDeviceSize size,
                    bool together) {
  if (!size) return true;
  VkBufferCopy region{};
  region.dstOffset = offset;
  region.size = size;
  backend::Staging::Slice slice;
  if (size <= staging_.capacity() / 2 && staging_.reserve(size, kStagingAlignment, slice)) {
    std::memcpy(slice.data, data, size_t(size));
    region.srcOffset = slice.offset;
    if (together) {
      together_from_ = slice.buffer;  // the ring's, always the same
      VkBufferCopy* const last = together_.empty() ? nullptr : &together_.back();
      if (last && last->dstOffset + last->size == offset && last->srcOffset + last->size == slice.offset) {
        last->size += size;
      } else {
        together_.push_back(region);
      }
    } else {
      device_->fn.vkCmdCopyBuffer(cmd, slice.buffer, to, 1, &region);
    }
    return true;
  }
  // Too large for the ring, or the ring is full of copies not submitted yet: a buffer of its own.
  Own own{};
  if (!allocator_->make_buffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, backend::MemoryUse::kUpload, own.buffer)) {
    return false;
  }
  std::memcpy(own.buffer.data(), data, size_t(size));
  allocator_->flush(own.buffer.memory);
  region.srcOffset = 0;
  device_->fn.vkCmdCopyBuffer(cmd, own.buffer.handle, to, 1, &region);
  own.point = 0;
  own_.push_back(own);
  ++stats_.own_buffers;
  return true;
}

uint64_t Geometry::upload_guest(VkCommandBuffer cmd, resources::BufferUploads& uploads, uint32_t begin, uint32_t end,
                                const uint8_t* physical, bool* ok) {
  return upload_parts(cmd, take_guest(uploads, begin, end), physical, ok);
}

std::vector<resources::Range> Geometry::take_guest(resources::BufferUploads& uploads, uint32_t begin,
                                                   uint32_t end) const {
  const uint64_t limit = guest_.size;
  if (begin >= limit || end <= begin) return {};
  if (end > limit) end = uint32_t(limit);
  return uploads.take(begin, end);
}

void Geometry::take_guest(resources::BufferUploads& uploads, uint32_t begin, uint32_t end,
                          std::vector<resources::Range>& parts, std::vector<resources::Range>* late) const {
  const uint64_t limit = guest_.size;
  if (begin >= limit || end <= begin) return;
  if (end > limit) end = uint32_t(limit);
  if (late) {
    uploads.take(begin, end, parts, *late);
  } else {
    uploads.take(begin, end, parts);
  }
}

uint64_t Geometry::copy_parts(VkCommandBuffer cmd, const std::vector<resources::Range>& parts,
                              const uint8_t* physical, bool* ok, bool together) {
  uint64_t bytes = 0;
  for (const resources::Range& part : parts) {
    const VkDeviceSize size = part.end - part.begin;
    if (!reach(cmd, part.begin, part.end) ||
        !copy(cmd, guest_.handle, part.begin, physical + part.begin, size, together)) {
      if (ok) *ok = false;
      continue;
    }
    bytes += size;
    ++stats_.guest_copies;
  }
  stats_.guest_bytes += bytes;
  return bytes;
}

uint64_t Geometry::upload_parts(VkCommandBuffer cmd, const std::vector<resources::Range>& parts,
                                const uint8_t* physical, bool* ok) {
  if (ok) *ok = true;
  if (parts.empty()) return 0;
  before_copies(cmd);
  const uint64_t bytes = copy_parts(cmd, parts, physical, ok);
  pending_ = true;
  return bytes;
}

VkCommandBuffer Geometry::open_front() {
  const VkCommandBuffer cmd = front_ ? front_() : VK_NULL_HANDLE;
  if (!cmd || front_open_) return cmd;
  // Everything submitted before may still read what is copied over here, or write there.
  VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
  b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT;
  device_->fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &b,
                                   0, nullptr, 0, nullptr);
  ++stats_.barriers;
  front_open_ = true;
  return cmd;
}

void Geometry::close_front(VkCommandBuffer cmd) {
  if (!cmd || !front_open_) return;
  // No two of them write the same bytes: what was copied once is in use until the submit (BufferUploads::take).
  if (!together_.empty()) {
    device_->fn.vkCmdCopyBuffer(cmd, together_from_, guest_.handle, uint32_t(together_.size()), together_.data());
    together_.clear();
  }
  VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  b.dstAccessMask = VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_SHADER_READ_BIT |
                    VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
  device_->fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                   VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT |
                                       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
                                       VK_PIPELINE_STAGE_TRANSFER_BIT,
                                   0, 1, &b, 0, nullptr, 0, nullptr);
  ++stats_.barriers;
  front_open_ = false;
}

bool Geometry::upload_in_front(const std::vector<resources::Range>& parts, const uint8_t* physical, bool* ok) {
  if (ok) *ok = true;
  if (parts.empty()) return true;
  const VkCommandBuffer cmd = open_front();
  if (!cmd) return false;
  copy_parts(cmd, parts, physical, ok, true);
  stats_.front_copies += parts.size();
  return true;
}

bool Geometry::upload_own_in_front(uint32_t begin, uint32_t end, const uint8_t* physical, bool* ok) {
  static_assert(kOwnStep == kStagingAlignment);
  if (ok) *ok = true;
  end = uint32_t(std::min<uint64_t>((uint64_t(end) + kOwnStep - 1) & ~uint64_t(kOwnStep - 1), guest_.size));
  if (begin >= end) return true;
  const VkCommandBuffer cmd = open_front();
  if (!cmd) return false;
  if (!reach(cmd, begin, end) || !copy(cmd, guest_.handle, begin, physical + begin, end - begin, true)) {
    if (ok) *ok = false;
    return true;
  }
  stats_.guest_bytes += end - begin;
  ++stats_.guest_copies;
  ++stats_.front_copies;
  return true;
}

bool Geometry::upload_converted_in_front(const Primitives& primitives, bool* ok) {
  if (ok) *ok = primitives.converted().size() <= converted_.size;
  if (!converted_pending(primitives)) return true;
  const VkCommandBuffer cmd = open_front();
  if (!cmd) return false;
  copy_converted(cmd, primitives, ok);
  ++stats_.front_copies;
  return true;
}

bool Geometry::write_guest(VkCommandBuffer cmd, uint32_t address, const uint8_t* data, uint32_t size) {
  if (!size || uint64_t(address) + size > guest_.size) return false;
  before_copies(cmd);
  const bool ok = reach(cmd, address, VkDeviceSize(address) + size) && copy(cmd, guest_.handle, address, data, size);
  if (ok) {
    stats_.guest_bytes += size;
    ++stats_.guest_copies;
  }
  pending_ = true;
  return ok;
}

uint64_t Geometry::upload_converted(VkCommandBuffer cmd, const Primitives& primitives, bool* ok) {
  if (ok) *ok = primitives.converted().size() <= converted_.size;
  if (!converted_pending(primitives)) return 0;
  before_copies(cmd);
  const uint64_t bytes = copy_converted(cmd, primitives, ok);
  if (bytes) pending_ = true;
  return bytes;
}

uint64_t Geometry::copy_converted(VkCommandBuffer cmd, const Primitives& primitives, bool* ok) {
  const std::vector<uint8_t>& converted = primitives.converted();
  VkDeviceSize end = converted.size();
  if (end > converted_.size) {
    // As NativeXRenderer: the draws whose indices do not fit are not drawn (index_binding says why).
    if (ok) *ok = false;
    end = converted_.size;
  }
  const VkDeviceSize begin = converted_copied_;
  if (!copy(cmd, converted_.handle, begin, converted.data() + begin, end - begin)) {
    if (ok) *ok = false;
    return 0;
  }
  converted_copied_ = end;
  stats_.converted_bytes += end - begin;
  return end - begin;
}

void Geometry::submitted(uint64_t point) {
  front_open_ = false;
  together_.clear();
  staging_.close(point);
  for (Own& own : own_) {
    if (!own.point) own.point = point;
  }
  retire(false);
}

bool Geometry::index_binding(const HostDraw& draw, IndexBinding& out, IndexProblem* problem) const {
  IndexProblem why = IndexProblem::kNone;
  IndexBinding b;
  b.count = draw.host_count;
  b.restart = draw.reset;
  b.type = draw.format == IndexFormat::k16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
  const uint64_t bytes = uint64_t(draw.host_count) * index_size(draw.format);
  switch (draw.source) {
    case IndexSource::kNone:
      b.indexed = false;
      b.restart = false;
      break;
    case IndexSource::kGuest:
      b.indexed = true;
      b.buffer = guest_.handle;
      b.offset = draw.guest_base;
      if (uint64_t(draw.guest_base) + bytes > guest_.size) why = IndexProblem::kGuestRange;
      break;
    case IndexSource::kConverted:
      b.indexed = true;
      b.buffer = converted_.handle;
      b.offset = draw.offset;
      if (uint64_t(draw.offset) + bytes > converted_.size) {
        why = IndexProblem::kConvertedOverflow;
      } else if (uint64_t(draw.offset) + bytes > converted_copied_) {
        why = IndexProblem::kConvertedNotCopied;
      }
      break;
    case IndexSource::kBuiltinForAuto:
    case IndexSource::kBuiltinForGuest:
      b.indexed = true;
      b.buffer = builtin_.handle;
      b.offset = draw.offset;
      if (!builtin_.handle || uint64_t(draw.offset) + bytes > builtin_.size) why = IndexProblem::kNoBuiltin;
      break;
    default:
      why = IndexProblem::kUnknownSource;
      break;
  }
  if (problem) *problem = why;
  if (why != IndexProblem::kNone) return false;
  out = b;
  return true;
}

void Geometry::bind(VkCommandBuffer cmd, const IndexBinding& binding) const {
  if (binding.indexed) device_->fn.vkCmdBindIndexBuffer(cmd, binding.buffer, binding.offset, binding.type);
}

}  // namespace bf::render::draw
