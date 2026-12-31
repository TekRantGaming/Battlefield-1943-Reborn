// The barriers of several images at one place in one call of the driver. A call for each costs our thread a microsecond
// and a half, and the graphics card may stop once for each of them; Guadalcanal has 150 a frame, of which more than a
// third stood right behind another one.
#pragma once
#include <cstdint>

#include "../../backend/backend.h"

namespace bf::render::draw {

class Barriers {
 public:
  Barriers(const backend::Device& device, VkCommandBuffer cmd) : device_(device), cmd_(cmd) {}
  Barriers(const Barriers&) = delete;
  Barriers& operator=(const Barriers&) = delete;
  ~Barriers() { record(); }

  // No image twice between two records: what stands in one call has no order. Recorded at once when there is no room.
  void add(const VkImageMemoryBarrier& barrier, VkPipelineStageFlags from, VkPipelineStageFlags to) {
    if (count_ == kMost) record();
    images_[count_++] = barrier;
    from_ |= from;
    to_ |= to;
  }
  // What was added so far, in front of whatever is recorded next. The end of this object does it too.
  void record() {
    if (!count_) return;
    device_.fn.vkCmdPipelineBarrier(cmd_, from_, to_, 0, 0, nullptr, 0, nullptr, count_, images_);
    count_ = 0;
    from_ = to_ = 0;
  }

 private:
  static constexpr uint32_t kMost = 8;
  const backend::Device& device_;
  VkCommandBuffer cmd_;
  VkImageMemoryBarrier images_[kMost];
  uint32_t count_ = 0;
  VkPipelineStageFlags from_ = 0, to_ = 0;
};

}  // namespace bf::render::draw
