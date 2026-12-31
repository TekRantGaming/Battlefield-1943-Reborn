#include "frame_times.h"

#include <algorithm>

namespace bf::render::present {
namespace {

FrameTimes g_last;

}  // namespace

bool last_frame(FrameTimes& out) {
  out = g_last;
  return out.frame != 0;
}

void set_last_frame(const FrameTimes& times) { g_last = times; }

bool CardTimer::create(backend::Device& device) {
  destroy();
  if (!device.features.timestamps || device.graphics.timestamp_bits == 0) return false;
  VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  info.queryType = VK_QUERY_TYPE_TIMESTAMP;
  info.queryCount = kPieces * 2;
  if (device.fn.vkCreateQueryPool(device.handle, &info, nullptr, &pool_) != VK_SUCCESS) {
    pool_ = VK_NULL_HANDLE;
    return false;
  }
  device_ = &device;
  ticks_.resize(kPieces * 2);
  return true;
}

void CardTimer::destroy() {
  if (pool_ != VK_NULL_HANDLE) device_->fn.vkDestroyQueryPool(device_->handle, pool_, nullptr);
  pool_ = VK_NULL_HANDLE;
  device_ = nullptr;
  pieces_ = sent_ = read_ = frames_ = taken_ = first_ = point_ = 0;
  whole_ = true, ended_ = false;
  for (Open& open : open_) open = {};
}

void CardTimer::begin(VkCommandBuffer cmd) {
  if (pool_ == VK_NULL_HANDLE || cmd == VK_NULL_HANDLE) return;
  if (ended_) whole_ = false, ended_ = false, sent_ = pieces_;  // the driver refused their submit: no time comes
  Open* const open = !open_[0].cmd ? &open_[0] : !open_[1].cmd ? &open_[1] : nullptr;
  if (!open || pieces_ - read_ >= kPieces) {
    whole_ = false;
    return;
  }
  *open = {cmd, uint32_t(pieces_++ % kPieces) * 2};
  // The place's last use was read, so the card is through with it.
  if (device_->fn.vkResetQueryPool) {
    device_->fn.vkResetQueryPool(device_->handle, pool_, open->query, 2);
  } else {
    device_->fn.vkCmdResetQueryPool(cmd, pool_, open->query, 2);
  }
  // Behind all commands before it, so that what the card still does of an earlier submit does not count here.
  device_->fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool_, open->query);
}

void CardTimer::end(VkCommandBuffer cmd) {
  if (cmd == VK_NULL_HANDLE) return;
  for (Open& open : open_) {
    if (open.cmd != cmd) continue;
    device_->fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool_, open.query + 1);
    open = {};
    ended_ = true;
  }
}

void CardTimer::submitted(uint64_t point) {
  if (!ended_) return;
  ended_ = false;
  sent_ = pieces_;
  point_ = point;
}

void CardTimer::frame(uint64_t number) {
  if (pool_ == VK_NULL_HANDLE) return;
  if (ended_) whole_ = false, ended_ = false, sent_ = pieces_;
  if (frames_ - taken_ >= kFrames) {  // it goes with the next one, and both are left out
    whole_ = false;
    return;
  }
  kept_[frames_++ % kFrames] = {number, point_, first_, sent_, whole_};
  first_ = sent_;
  whole_ = true;
}

bool CardTimer::take(uint64_t& frame, double& ms) {
  while (taken_ != frames_) {
    // A place holds the times of an older frame until the card has written the new ones, so the submit is asked first.
    const Frame f = kept_[taken_ % kFrames];
    if (!device_->graphics.passed(f.point)) return false;
    ++taken_;
    read_ = f.last;
    bool there = f.whole && f.first != f.last;
    for (uint64_t i = f.first; there && i < f.last;) {
      const uint32_t at = uint32_t(i % kPieces);
      const uint32_t count = uint32_t(std::min<uint64_t>(f.last - i, kPieces - at));
      uint64_t* const to = ticks_.data() + 2 * (i - f.first);
      there = device_->fn.vkGetQueryPoolResults(device_->handle, pool_, at * 2, count * 2, count * 2 * sizeof(*to), to,
                                                sizeof(*to), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS;
      i += count;
    }
    if (!there) continue;
    const uint32_t bits = device_->graphics.timestamp_bits;
    const uint64_t mask = bits >= 64 ? ~uint64_t(0) : (uint64_t(1) << bits) - 1;
    uint64_t worked = 0;
    for (uint64_t i = 0; i < f.last - f.first; ++i) worked += (ticks_[2 * i + 1] - ticks_[2 * i]) & mask;
    frame = f.number;
    ms = double(worked) * double(device_->properties.limits.timestampPeriod) * 1e-6;
    return true;
  }
  return false;
}

}  // namespace bf::render::present
