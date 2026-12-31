// What the graphics card spends on each submit of the bench: every vkQueueSubmit gets a time stamp in front of its
// command buffers and one behind them. Both are taken when all the commands before them are done, so a submit's time is
// what it adds, without the wait for the ones before and without what the processor lets the card wait between two.
// Other programs share the card: only the medians of many rounds say something.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <utility>
#include <vector>

#include "../../backend/backend.h"

namespace bf::render::draw {

class GpuTimes {
 public:
  static constexpr uint32_t kStamps = 512;  // submits between two calls of `read`

  bool create(backend::Device& device, uint32_t family) {
    device_ = &device;
    const auto& fn = device.fn;
    period_ = double(device.properties.limits.timestampPeriod);
    VkQueryPoolCreateInfo pool{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    pool.queryType = VK_QUERY_TYPE_TIMESTAMP;
    pool.queryCount = 2 * kStamps;
    VkCommandPoolCreateInfo commands{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    commands.queueFamilyIndex = family;
    if (fn.vkCreateQueryPool(device.handle, &pool, nullptr, &pool_) != VK_SUCCESS ||
        fn.vkCreateCommandPool(device.handle, &commands, nullptr, &commands_) != VK_SUCCESS) {
      return false;
    }
    stamps_.resize(2 * kStamps);
    VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocate.commandPool = commands_;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = uint32_t(stamps_.size());
    if (fn.vkAllocateCommandBuffers(device.handle, &allocate, stamps_.data()) != VK_SUCCESS) return false;
    for (uint32_t i = 0; i < stamps_.size(); ++i) {
      VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
      if (fn.vkBeginCommandBuffer(stamps_[i], &begin) != VK_SUCCESS) return false;
      if (!(i & 1)) fn.vkCmdResetQueryPool(stamps_[i], pool_, i, 2);
      fn.vkCmdWriteTimestamp(stamps_[i], VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool_, i);
      if (fn.vkEndCommandBuffer(stamps_[i]) != VK_SUCCESS) return false;
    }
    real_ = fn.vkQueueSubmit;
    device.fn.vkQueueSubmit = &GpuTimes::submit;
    self_ = this;
    return true;
  }

  // The times of the submits since the last call, in milliseconds. The card must be done with them.
  void read(std::vector<double>& out) {
    out.clear();
    for (uint32_t i = 0; i < used_; ++i) {
      uint64_t t[2] = {};
      device_->fn.vkGetQueryPoolResults(device_->handle, pool_, 2 * i, 2, sizeof(t), t, sizeof(t[0]),
                                        VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
      out.push_back(double(t[1] - t[0]) * period_ / 1e6);
    }
    used_ = 0;
  }
  uint32_t submits() const { return used_; }

  void destroy() {
    if (!device_) return;
    device_->fn.vkQueueSubmit = real_;
    if (pool_) device_->fn.vkDestroyQueryPool(device_->handle, pool_, nullptr);
    if (commands_) device_->fn.vkDestroyCommandPool(device_->handle, commands_, nullptr);
    device_ = nullptr;
  }

 private:
  static VKAPI_ATTR VkResult VKAPI_CALL submit(VkQueue queue, uint32_t count, const VkSubmitInfo* infos, VkFence fence) {
    GpuTimes& t = *self_;
    if (count != 1 || !infos->commandBufferCount || t.used_ >= kStamps) return t.real_(queue, count, infos, fence);
    std::vector<VkCommandBuffer> buffers;
    buffers.push_back(t.stamps_[2 * t.used_]);
    buffers.insert(buffers.end(), infos->pCommandBuffers, infos->pCommandBuffers + infos->commandBufferCount);
    buffers.push_back(t.stamps_[2 * t.used_ + 1]);
    ++t.used_;
    VkSubmitInfo info = *infos;
    info.commandBufferCount = uint32_t(buffers.size());
    info.pCommandBuffers = buffers.data();
    return t.real_(queue, 1, &info, fence);
  }

  static inline GpuTimes* self_ = nullptr;
  backend::Device* device_ = nullptr;
  PFN_vkQueueSubmit real_ = nullptr;
  VkQueryPool pool_ = VK_NULL_HANDLE;
  VkCommandPool commands_ = VK_NULL_HANDLE;
  std::vector<VkCommandBuffer> stamps_;
  double period_ = 1.0;
  uint32_t used_ = 0;
};

// The same for each render pass of a frame and for what stands between two of them: a time stamp before each pass begins
// and one behind its end, each taken when all before it is done, so the parts add up to the frame. One pass can be
// looked at closer (`watch`): then there is a stamp behind each of its draws too, and the first rounds count the pixels
// of each that passed the depth test.
class PassTimes {
 public:
  static constexpr uint32_t kStamps = 16384;  // of a round
  static constexpr uint32_t kDraws = 2048;    // of the watched pass
  static constexpr uint32_t kPixelRounds = 3;
  struct Part {
    VkExtent2D area{};      // of the pass; nothing between two
    uint32_t draws = 0;     // in the pass, or 0
    uint32_t others = 0;    // copies, clears and barriers between two passes, or clears in the pass
    bool pass = false;
    bool joined = true;     // follows the part before in the same command buffer
    bool draw = false;      // one draw of the watched pass; the part of its pass is then the rest
    uint32_t count = 0;     // of a draw: its indices, what it is drawn with, and its pixels
    VkPipeline pipeline = VK_NULL_HANDLE;
    uint64_t pixels = 0;
    std::vector<double> ms;  // a value a round
  };

  bool create(backend::Device& device) {
    device_ = &device;
    auto& fn = device.fn;
    period_ = double(device.properties.limits.timestampPeriod);
    VkQueryPoolCreateInfo pool{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    pool.queryType = VK_QUERY_TYPE_TIMESTAMP;
    pool.queryCount = kStamps;
    if (fn.vkCreateQueryPool(device.handle, &pool, nullptr, &pool_) != VK_SUCCESS) return false;
    pool.queryType = VK_QUERY_TYPE_OCCLUSION;
    pool.queryCount = kDraws;
    if (fn.vkCreateQueryPool(device.handle, &pool, nullptr, &pixels_) != VK_SUCCESS) return false;
    self_ = this;
    real_begin_ = std::exchange(fn.vkCmdBeginRenderPass, &PassTimes::begin);
    real_end_ = std::exchange(fn.vkCmdEndRenderPass, &PassTimes::end);
    real_draw_ = std::exchange(fn.vkCmdDraw, &PassTimes::draw);
    real_indexed_ = std::exchange(fn.vkCmdDrawIndexed, &PassTimes::draw_indexed);
    real_barrier_ = std::exchange(fn.vkCmdPipelineBarrier, &PassTimes::barrier);
    real_bind_ = std::exchange(fn.vkCmdBindPipeline, &PassTimes::bind);
    return true;
  }
  void destroy() {
    if (!device_) return;
    auto& fn = device_->fn;
    fn.vkCmdBeginRenderPass = real_begin_;
    fn.vkCmdEndRenderPass = real_end_;
    fn.vkCmdDraw = real_draw_;
    fn.vkCmdDrawIndexed = real_indexed_;
    fn.vkCmdPipelineBarrier = real_barrier_;
    fn.vkCmdBindPipeline = real_bind_;
    fn.vkDestroyQueryPool(device_->handle, pool_, nullptr);
    fn.vkDestroyQueryPool(device_->handle, pixels_, nullptr);
    device_ = nullptr;
  }

  // Before a round, outside any submit: the stamps are free again. `commands` runs before the round.
  void reset(VkCommandBuffer commands) {
    device_->fn.vkCmdResetQueryPool(commands, pool_, 0, kStamps);
    device_->fn.vkCmdResetQueryPool(commands, pixels_, 0, kDraws);
    round_.clear();
    used_ = 0;
    others_ = 0;
    last_ = VK_NULL_HANDLE;
  }
  // Where the round is, for the parts of a frame.
  size_t place() const { return round_.size(); }
  // The pass `number` of the frame that begins now, -1 for none (also behind that frame).
  void watch(int number) { to_watch_ = number, watched_ = false; }
  // After it, with the card done: the times go to the parts. False when this round had other parts than the first.
  bool take() {
    if (parts_.empty()) parts_ = round_;
    if (parts_.size() != round_.size()) return false;
    std::vector<uint64_t> stamps(used_);
    device_->fn.vkGetQueryPoolResults(device_->handle, pool_, 0, used_, used_ * sizeof(uint64_t), stamps.data(),
                                      sizeof(uint64_t), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
    for (size_t i = 0; i < round_.size() && i + 1 < stamps.size() + 1; ++i) {
      const double ms = i ? double(stamps[i] - stamps[i - 1]) * period_ / 1e6 : 0.0;
      parts_[i].ms.push_back(round_[i].joined ? ms : 0.0);
    }
    uint32_t number = 0;
    for (size_t i = 0; rounds_ < kPixelRounds && i < parts_.size(); ++i) {
      if (!parts_[i].draw || number >= kDraws) continue;
      device_->fn.vkGetQueryPoolResults(device_->handle, pixels_, number++, 1, sizeof(uint64_t), &parts_[i].pixels,
                                        sizeof(uint64_t), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
    }
    if (rounds_++ < kPixelRounds) {
      for (Part& part : parts_) part.ms.clear();  // counting may cost time
    }
    return true;
  }
  const std::vector<Part>& parts() const { return parts_; }

 private:
  void stamp(VkCommandBuffer cmd, Part part) {
    if (used_ >= kStamps) return;
    device_->fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool_, used_++);
    part.joined = last_ == cmd;
    last_ = cmd;
    round_.push_back(part);
  }
  static VKAPI_ATTR void VKAPI_CALL begin(VkCommandBuffer cmd, const VkRenderPassBeginInfo* info, VkSubpassContents c) {
    PassTimes& t = *self_;
    Part between;
    between.others = t.others_;
    t.stamp(cmd, between);
    t.watched_ = t.to_watch_ >= 0 && t.to_watch_-- == 0;
    t.drawn_ = 0;
    t.now_ = Part();
    t.now_.pass = true;
    t.now_.area = info->renderArea.extent;
    t.others_ = 0;
    t.real_begin_(cmd, info, c);
  }
  static VKAPI_ATTR void VKAPI_CALL end(VkCommandBuffer cmd) {
    PassTimes& t = *self_;
    t.real_end_(cmd);
    t.now_.others = t.others_;
    t.others_ = 0;
    t.watched_ = false;
    t.stamp(cmd, t.now_);
  }
  template <typename Call>
  void one(VkCommandBuffer cmd, uint32_t count, Call&& call) {
    ++now_.draws;
    const bool counts = watched_ && rounds_ < kPixelRounds && drawn_ < kDraws;
    if (counts) {
      const bool precise = device_->features.occlusion_query_precise;
      device_->fn.vkCmdBeginQuery(cmd, pixels_, drawn_, precise ? VK_QUERY_CONTROL_PRECISE_BIT : 0);
    }
    call();
    if (counts) device_->fn.vkCmdEndQuery(cmd, pixels_, drawn_);
    if (!watched_) return;
    ++drawn_;
    Part part;
    part.draw = true;
    part.count = count;
    part.pipeline = pipeline_;
    stamp(cmd, part);
  }
  static VKAPI_ATTR void VKAPI_CALL draw(VkCommandBuffer cmd, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    self_->one(cmd, a, [&] { self_->real_draw_(cmd, a, b, c, d); });
  }
  static VKAPI_ATTR void VKAPI_CALL draw_indexed(VkCommandBuffer cmd, uint32_t a, uint32_t b, uint32_t c, int32_t d,
                                                 uint32_t e) {
    self_->one(cmd, a, [&] { self_->real_indexed_(cmd, a, b, c, d, e); });
  }
  static VKAPI_ATTR void VKAPI_CALL bind(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipeline pipeline) {
    if (point == VK_PIPELINE_BIND_POINT_GRAPHICS) self_->pipeline_ = pipeline;
    self_->real_bind_(cmd, point, pipeline);
  }
  static VKAPI_ATTR void VKAPI_CALL barrier(VkCommandBuffer cmd, VkPipelineStageFlags a, VkPipelineStageFlags b,
                                            VkDependencyFlags c, uint32_t d, const VkMemoryBarrier* e, uint32_t f,
                                            const VkBufferMemoryBarrier* g, uint32_t h, const VkImageMemoryBarrier* i) {
    ++self_->others_;
    self_->real_barrier_(cmd, a, b, c, d, e, f, g, h, i);
  }

  static inline PassTimes* self_ = nullptr;
  backend::Device* device_ = nullptr;
  PFN_vkCmdBeginRenderPass real_begin_ = nullptr;
  PFN_vkCmdEndRenderPass real_end_ = nullptr;
  PFN_vkCmdDraw real_draw_ = nullptr;
  PFN_vkCmdDrawIndexed real_indexed_ = nullptr;
  PFN_vkCmdPipelineBarrier real_barrier_ = nullptr;
  PFN_vkCmdBindPipeline real_bind_ = nullptr;
  VkQueryPool pool_ = VK_NULL_HANDLE, pixels_ = VK_NULL_HANDLE;
  VkPipeline pipeline_ = VK_NULL_HANDLE;
  VkCommandBuffer last_ = VK_NULL_HANDLE;
  double period_ = 1.0;
  uint32_t used_ = 0, others_ = 0, drawn_ = 0, rounds_ = 0;
  int to_watch_ = -1;
  bool watched_ = false;
  Part now_;
  std::vector<Part> round_, parts_;
};

}  // namespace bf::render::draw
