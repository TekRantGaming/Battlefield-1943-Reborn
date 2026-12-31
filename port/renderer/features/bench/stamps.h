// What each piece of a frame takes on the graphics card (card_bench.cpp): a time stamp in front of a command buffer and
// behind each render pass, each dispatch, each copy or clear of an image, and what stands between two of them (barriers
// and copies of buffers). Each is taken when all before it is done, so the pieces add up to the frame, and a piece that
// runs beside the one before it shows what it adds alone.
//
// It stands between the renderer and the driver: the device's own table of functions (port/renderer/backend/vk.h) calls
// it, so nothing of the renderer knows. A piece is named by the program it uses, when the renderer names it
// (Device::name), and else by what the player of the tape says it does (say).
#pragma once
#include <algorithm>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../../backend/backend.h"

namespace bf::render::features {

class Stamps {
 public:
  static constexpr uint32_t kStamps = 32768;  // between two calls of `reset`
  enum class Kind : char { kPass = 'p', kDispatch = 'd', kCopy = 'c', kBetween = 'b', kStart = 's' };
  struct Piece {
    Kind kind = Kind::kBetween;
    std::string what;    // the program, or the player's words
    std::string stage;   // where the frame is, by the player
    uint32_t width = 0, height = 0;
    uint32_t draws = 0, barriers = 0, copies = 0;  // copies: of buffers
    bool operator==(const Piece& o) const {
      return kind == o.kind && what == o.what && width == o.width && height == o.height && draws == o.draws;
    }
  };

  // Once the device is made, before anything has a name.
  bool create(backend::Device& device) {
    device_ = &device;
    auto& fn = device.fn;
    period_ = double(device.properties.limits.timestampPeriod) * 1e-6;
    VkQueryPoolCreateInfo pool{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    pool.queryType = VK_QUERY_TYPE_TIMESTAMP;
    pool.queryCount = kStamps;
    if (!device.features.timestamps || !device.graphics.timestamp_bits ||
        fn.vkCreateQueryPool(device.handle, &pool, nullptr, &pool_) != VK_SUCCESS) {
      return false;
    }
    self_ = this;
    real_ = fn;
    device.instance->debug_utils = true;  // so that the names come: the driver never gets them
    fn.vkSetDebugUtilsObjectNameEXT = &Stamps::name;
    fn.vkBeginCommandBuffer = &Stamps::begin_buffer;
    fn.vkEndCommandBuffer = &Stamps::end_buffer;
    fn.vkCmdBeginRenderPass = &Stamps::begin_pass;
    fn.vkCmdEndRenderPass = &Stamps::end_pass;
    fn.vkCmdBeginRendering = &Stamps::begin_rendering;
    fn.vkCmdEndRendering = &Stamps::end_rendering;
    fn.vkCmdBindPipeline = &Stamps::bind;
    fn.vkCmdDraw = &Stamps::draw;
    fn.vkCmdDrawIndexed = &Stamps::draw_indexed;
    fn.vkCmdDispatch = &Stamps::dispatch;
    fn.vkCmdPipelineBarrier = &Stamps::barrier;
    fn.vkCmdCopyBuffer = &Stamps::copy_buffer;
    fn.vkCmdCopyImage = &Stamps::copy_image;
    fn.vkCmdBlitImage = &Stamps::blit_image;
    fn.vkCmdResolveImage = &Stamps::resolve_image;
    fn.vkCmdClearColorImage = &Stamps::clear_color;
    fn.vkCmdClearDepthStencilImage = &Stamps::clear_depth;
    return true;
  }
  // The card must be done. What was made meanwhile keeps its names; nothing calls this any more.
  void destroy() {
    if (!device_) return;
    const VkQueryPool pool = std::exchange(pool_, VK_NULL_HANDLE);
    device_->fn = real_;
    device_->fn.vkDestroyQueryPool(device_->handle, pool, nullptr);
    device_ = nullptr;
  }

  // Whether pieces are stamped at all, from the next command buffer on: a warm up needs none.
  void set_on(bool on) { on_ = on; }

  // The stamps are free again. `commands` runs before all that is stamped from here on, and gets no stamp itself.
  void reset(backend::CommandPool& commands) {
    const bool on = std::exchange(on_, false);
    const VkCommandBuffer cmd = commands.begin();
    real_.vkCmdResetQueryPool(cmd, pool_, 0, std::max(used_, 1u));
    commands.submit(cmd);
    on_ = on;
    pieces_.clear();
    before_.clear();
    open_.clear();
    used_ = 0;
  }
  // After it, with the card done: the time of each piece since `reset`, in milliseconds.
  void read(std::vector<double>& ms) {
    std::vector<uint64_t> at(used_);
    ms.assign(pieces_.size(), 0.0);
    if (!used_) return;
    device_->fn.vkGetQueryPoolResults(device_->handle, pool_, 0, used_, used_ * sizeof(uint64_t), at.data(),
                                      sizeof(uint64_t), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
    for (size_t i = 0; i < pieces_.size(); ++i) {
      const uint32_t before = before_[i];
      if (before != kNone && at[i] > at[before]) ms[i] = double(at[i] - at[before]) * period_;
    }
  }
  const std::vector<Piece>& pieces() const { return pieces_; }
  size_t place() const { return pieces_.size(); }

  // What the player does now, for the pieces whose program has no name.
  void say(std::string what) { what_ = std::move(what); }
  // Where the frame is. A pass takes what was said last in it.
  void set_stage(const char* stage) { stage_ = stage; }

 private:
  static constexpr uint32_t kNone = UINT32_MAX;
  // Of a command buffer that is recorded. Two are at once: the copies that come before a frame's draws have their own.
  struct Open {
    uint32_t last = kNone;  // its last stamp
    uint32_t barriers = 0, copies = 0;
    std::string graphics, compute;  // the programs bound
    Piece now;                      // the render pass that is open
  };

  void stamp(VkCommandBuffer cmd, Piece piece) {
    if (!on_ || used_ >= kStamps) return;
    Open& open = open_[cmd];
    if (piece.kind != Kind::kStart && open.last == kNone) return;  // a command buffer from before the reset
    before_.push_back(piece.kind == Kind::kStart ? kNone : open.last);
    open.last = used_;
    real_.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool_, used_++);
    piece.stage = stage_;
    pieces_.push_back(std::move(piece));
  }
  // What stands before a pass, a dispatch or a copy.
  void between(VkCommandBuffer cmd) {
    Open& open = open_[cmd];
    if (!open.barriers && !open.copies) return;
    Piece p;
    p.what = what_;
    p.barriers = std::exchange(open.barriers, 0);
    p.copies = std::exchange(open.copies, 0);
    stamp(cmd, std::move(p));
  }
  void start_pass(VkCommandBuffer cmd, VkExtent2D area) {
    between(cmd);
    Piece& now = open_[cmd].now;
    now = Piece();
    now.kind = Kind::kPass;
    now.width = area.width, now.height = area.height;
  }
  void finish_pass(VkCommandBuffer cmd) {
    Open& open = open_[cmd];
    if (open.now.what.empty()) open.now.what = what_;
    open.now.barriers = std::exchange(open.barriers, 0);
    stamp(cmd, std::exchange(open.now, Piece()));
  }
  void drawn(VkCommandBuffer cmd) {
    Open& open = open_[cmd];
    ++open.now.draws;
    if (open.now.what.empty()) open.now.what = open.graphics.empty() ? what_ : open.graphics;
  }
  void one(VkCommandBuffer cmd, Kind kind, const std::string& what, uint32_t width, uint32_t height) {
    Piece p;
    p.kind = kind;
    p.what = what;
    p.width = width, p.height = height;
    stamp(cmd, std::move(p));
  }

  static VKAPI_ATTR VkResult VKAPI_CALL name(VkDevice, const VkDebugUtilsObjectNameInfoEXT* info) {
    if (info->objectType == VK_OBJECT_TYPE_PIPELINE && info->pObjectName) {
      const std::lock_guard<std::mutex> hold(self_->names_lock_);
      self_->names_[info->objectHandle] = info->pObjectName;
    }
    // Whoever stands in front of the driver may want them too (no_card.cpp).
    const auto next = self_->real_.vkSetDebugUtilsObjectNameEXT;
    return next ? next(self_->device_->handle, info) : VK_SUCCESS;
  }
  static VKAPI_ATTR VkResult VKAPI_CALL begin_buffer(VkCommandBuffer cmd, const VkCommandBufferBeginInfo* info) {
    const VkResult result = self_->real_.vkBeginCommandBuffer(cmd, info);
    if (result == VK_SUCCESS) {
      self_->open_[cmd] = Open();
      self_->one(cmd, Kind::kStart, "", 0, 0);
    }
    return result;
  }
  static VKAPI_ATTR VkResult VKAPI_CALL end_buffer(VkCommandBuffer cmd) {
    self_->between(cmd);
    return self_->real_.vkEndCommandBuffer(cmd);
  }
  static VKAPI_ATTR void VKAPI_CALL begin_pass(VkCommandBuffer cmd, const VkRenderPassBeginInfo* info,
                                               VkSubpassContents contents) {
    self_->start_pass(cmd, info->renderArea.extent);
    self_->real_.vkCmdBeginRenderPass(cmd, info, contents);
  }
  static VKAPI_ATTR void VKAPI_CALL end_pass(VkCommandBuffer cmd) {
    self_->real_.vkCmdEndRenderPass(cmd);
    self_->finish_pass(cmd);
  }
  static VKAPI_ATTR void VKAPI_CALL begin_rendering(VkCommandBuffer cmd, const VkRenderingInfo* info) {
    self_->start_pass(cmd, info->renderArea.extent);
    self_->real_.vkCmdBeginRendering(cmd, info);
  }
  static VKAPI_ATTR void VKAPI_CALL end_rendering(VkCommandBuffer cmd) {
    self_->real_.vkCmdEndRendering(cmd);
    self_->finish_pass(cmd);
  }
  static VKAPI_ATTR void VKAPI_CALL bind(VkCommandBuffer cmd, VkPipelineBindPoint point, VkPipeline pipeline) {
    Open& open = self_->open_[cmd];
    {
      const std::lock_guard<std::mutex> hold(self_->names_lock_);
      const auto at = self_->names_.find(uint64_t(pipeline));
      (point == VK_PIPELINE_BIND_POINT_COMPUTE ? open.compute : open.graphics) = at == self_->names_.end() ? "" : at->second;
    }
    self_->real_.vkCmdBindPipeline(cmd, point, pipeline);
  }
  static VKAPI_ATTR void VKAPI_CALL draw(VkCommandBuffer cmd, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    self_->drawn(cmd);
    self_->real_.vkCmdDraw(cmd, a, b, c, d);
  }
  static VKAPI_ATTR void VKAPI_CALL draw_indexed(VkCommandBuffer cmd, uint32_t a, uint32_t b, uint32_t c, int32_t d,
                                                 uint32_t e) {
    self_->drawn(cmd);
    self_->real_.vkCmdDrawIndexed(cmd, a, b, c, d, e);
  }
  static VKAPI_ATTR void VKAPI_CALL dispatch(VkCommandBuffer cmd, uint32_t x, uint32_t y, uint32_t z) {
    self_->between(cmd);
    self_->real_.vkCmdDispatch(cmd, x, y, z);
    const std::string& what = self_->open_[cmd].compute;
    self_->one(cmd, Kind::kDispatch, what.empty() ? self_->what_ : what, x, y);
  }
  static VKAPI_ATTR void VKAPI_CALL barrier(VkCommandBuffer cmd, VkPipelineStageFlags a, VkPipelineStageFlags b,
                                            VkDependencyFlags c, uint32_t d, const VkMemoryBarrier* e, uint32_t f,
                                            const VkBufferMemoryBarrier* g, uint32_t h, const VkImageMemoryBarrier* i) {
    ++self_->open_[cmd].barriers;
    self_->real_.vkCmdPipelineBarrier(cmd, a, b, c, d, e, f, g, h, i);
  }
  static VKAPI_ATTR void VKAPI_CALL copy_buffer(VkCommandBuffer cmd, VkBuffer from, VkBuffer to, uint32_t count,
                                                const VkBufferCopy* regions) {
    ++self_->open_[cmd].copies;
    self_->real_.vkCmdCopyBuffer(cmd, from, to, count, regions);
  }
  static VKAPI_ATTR void VKAPI_CALL copy_image(VkCommandBuffer cmd, VkImage from, VkImageLayout a, VkImage to,
                                               VkImageLayout b, uint32_t count, const VkImageCopy* regions) {
    self_->between(cmd);
    self_->real_.vkCmdCopyImage(cmd, from, a, to, b, count, regions);
    self_->one(cmd, Kind::kCopy, "copy: " + self_->what_, regions->extent.width, regions->extent.height);
  }
  static VKAPI_ATTR void VKAPI_CALL blit_image(VkCommandBuffer cmd, VkImage from, VkImageLayout a, VkImage to,
                                               VkImageLayout b, uint32_t count, const VkImageBlit* regions, VkFilter f) {
    self_->between(cmd);
    self_->real_.vkCmdBlitImage(cmd, from, a, to, b, count, regions, f);
    self_->one(cmd, Kind::kCopy, "blit: " + self_->what_, uint32_t(regions->dstOffsets[1].x),
               uint32_t(regions->dstOffsets[1].y));
  }
  static VKAPI_ATTR void VKAPI_CALL resolve_image(VkCommandBuffer cmd, VkImage from, VkImageLayout a, VkImage to,
                                                  VkImageLayout b, uint32_t count, const VkImageResolve* regions) {
    self_->between(cmd);
    self_->real_.vkCmdResolveImage(cmd, from, a, to, b, count, regions);
    self_->one(cmd, Kind::kCopy, "samples: " + self_->what_, regions->extent.width, regions->extent.height);
  }
  static VKAPI_ATTR void VKAPI_CALL clear_color(VkCommandBuffer cmd, VkImage image, VkImageLayout layout,
                                                const VkClearColorValue* value, uint32_t count,
                                                const VkImageSubresourceRange* ranges) {
    self_->between(cmd);
    self_->real_.vkCmdClearColorImage(cmd, image, layout, value, count, ranges);
    self_->one(cmd, Kind::kCopy, "clear: " + self_->what_, 0, 0);
  }
  static VKAPI_ATTR void VKAPI_CALL clear_depth(VkCommandBuffer cmd, VkImage image, VkImageLayout layout,
                                                const VkClearDepthStencilValue* value, uint32_t count,
                                                const VkImageSubresourceRange* ranges) {
    self_->between(cmd);
    self_->real_.vkCmdClearDepthStencilImage(cmd, image, layout, value, count, ranges);
    self_->one(cmd, Kind::kCopy, "clear: " + self_->what_, 0, 0);
  }

  static inline Stamps* self_ = nullptr;
  backend::Device* device_ = nullptr;
  backend::Functions real_;
  VkQueryPool pool_ = VK_NULL_HANDLE;
  double period_ = 0.0;
  bool on_ = false;
  uint32_t used_ = 0;
  std::mutex names_lock_;  // the workers make the effects' pipelines, and name them, while the first pictures are drawn
  std::unordered_map<uint64_t, std::string> names_;
  std::unordered_map<VkCommandBuffer, Open> open_;
  std::string what_, stage_;
  std::vector<Piece> pieces_;
  std::vector<uint32_t> before_;  // of each piece: the stamp that it is counted from
};

}  // namespace bf::render::features
