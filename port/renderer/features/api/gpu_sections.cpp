#include "gpu_sections.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <rex/cvar.h>

#include "api.h"

REXCVAR_DECLARE(bool, native_x_renderer_gpu_sections);
REXCVAR_DECLARE(int32_t, native_x_renderer_gpu_sections_every);

namespace bf::render::features {
namespace {

bool timed(uint64_t number) {
  if (!REXCVAR_GET(native_x_renderer_gpu_sections)) return false;
  return number % uint64_t(std::clamp(REXCVAR_GET(native_x_renderer_gpu_sections_every), 1, 64)) == 0;
}

// BF_RENDER_PARTS_TRACE=<path> (for tests): each timed frame's parts, one a line: the frame, the part, and when it began
// and ended, in ms since the frame's first. What lies between two parts shows as well.
FILE* trace() {
  static FILE* const file = [] {
    const char* path = std::getenv("BF_RENDER_PARTS_TRACE");
    return path ? std::fopen(path, "w") : nullptr;
  }();
  return file;
}

}  // namespace

void GpuSections::attach(draw::HostSession& session) {
  detach();
  session_ = &session;
  session.add_submit_listener(this);
}

void GpuSections::detach() {
  if (!session_) return;
  session_->remove_submit_listener(this);
  pool_ = VK_NULL_HANDLE;
  session_ = nullptr;
  now_ = nullptr;
  failed_ = false;
  for (Frame& f : frames_) f = Frame();
  std::memset(open_, 0, sizeof(open_));
  std::memset(cut_, 0, sizeof(cut_));
}

bool GpuSections::make_pool() {
  if (pool_ != VK_NULL_HANDLE) return true;
  backend::Device& device = session_->device();
  if (failed_ || !device.features.timestamps || device.graphics.timestamp_bits == 0) return false;
  VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  info.queryType = VK_QUERY_TYPE_TIMESTAMP;
  info.queryCount = kFrames * kUses * 2;
  if (device.fn.vkCreateQueryPool(device.handle, &info, nullptr, &pool_) == VK_SUCCESS) return true;
  pool_ = VK_NULL_HANDLE;
  failed_ = true;
  return false;
}

void GpuSections::end_frame(uint64_t number) {
  if (!session_) return;
  if (now_) {
    now_->number = number;
    now_->state = now_->uses ? State::kEnded : State::kFree;
    now_ = nullptr;
    std::memset(open_, 0, sizeof(open_));
    std::memset(cut_, 0, sizeof(cut_));
  }
  for (uint32_t i = 0; i < kFrames; ++i) {
    if (frames_[i].state == State::kSubmitted && session_->device().graphics.passed(frames_[i].point)) read(i);
  }
  if (!timed(number + 1) || !make_pool()) return;
  for (uint32_t i = 0; i < kFrames && !now_; ++i) {
    if (frames_[i].state == State::kFree) now_ = &frames_[i];
  }
  if (!now_) {
    ++left_out_;
    return;
  }
  // The next frame's times are cleared behind all of this one's work, outside any render pass.
  const VkCommandBuffer cmd = session_->frame_commands();
  if (cmd == VK_NULL_HANDLE) {
    now_ = nullptr;
    return;
  }
  session_->device().fn.vkCmdResetQueryPool(cmd, pool_, uint32_t(now_ - frames_) * kUses * 2, kUses * 2);
  *now_ = Frame();
  now_->state = State::kOpen;
}

void GpuSections::whole_frame(uint64_t number, double ms) {
  if (timed(number)) api::note_gpu_section(number, int(GpuPart::kWholeFrame), gpu_part_name(GpuPart::kWholeFrame), ms);
}

// Both timestamps are written when all work before them is done, so a part holds its own work alone.
void GpuSections::begin(VkCommandBuffer cmd, GpuPart part) {
  if (!now_ || cmd == VK_NULL_HANDLE || part >= GpuPart::kCount || open_[size_t(part)] || now_->uses == kUses) return;
  const uint32_t use = now_->uses++;
  now_->part[use] = part;
  open_[size_t(part)] = uint8_t(use + 1);
  session_->device().fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool_,
                                            (uint32_t(now_ - frames_) * kUses + use) * 2);
}

void GpuSections::end(VkCommandBuffer cmd, GpuPart part) {
  if (!now_ || cmd == VK_NULL_HANDLE || part >= GpuPart::kCount || !open_[size_t(part)]) return;
  const uint32_t use = open_[size_t(part)] - 1u;
  open_[size_t(part)] = 0;
  session_->device().fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool_,
                                            (uint32_t(now_ - frames_) * kUses + use) * 2 + 1);
}

void GpuSections::ending(VkCommandBuffer cmd, bool in_front) {
  if (!now_ || in_front) return;
  for (size_t part = 0; part < size_t(GpuPart::kCount); ++part) {
    if (!open_[part]) continue;
    end(cmd, GpuPart(part));
    cut_[part] = true;
  }
}

void GpuSections::begun(VkCommandBuffer cmd, bool in_front) {
  if (!now_ || in_front) return;
  for (size_t part = 0; part < size_t(GpuPart::kCount); ++part) {
    if (cut_[part]) begin(cmd, GpuPart(part));
    cut_[part] = false;
  }
}

void GpuSections::submitted(uint64_t point) {
  for (Frame& f : frames_) {
    if (f.state == State::kEnded) f.state = State::kSubmitted, f.point = point;
  }
}

void GpuSections::read(uint32_t place) {
  Frame& f = frames_[place];
  const backend::Device& device = session_->device();
  struct Time {
    uint64_t ticks, there;
  } times[kUses * 2] = {};
  // A part that was begun and never ended has no second time: not there, and left out.
  device.fn.vkGetQueryPoolResults(device.handle, pool_, place * kUses * 2, f.uses * 2, sizeof(times), times,
                                  sizeof(Time), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT);
  const uint32_t bits = device.graphics.timestamp_bits;
  const uint64_t mask = bits >= 64 ? ~uint64_t(0) : (uint64_t(1) << bits) - 1;
  const double tick_ms = double(device.properties.limits.timestampPeriod) * 1e-6;
  FILE* const lines = trace();
  for (uint32_t i = 0; i < f.uses; ++i) {
    const Time &from = times[i * 2], &to = times[i * 2 + 1];
    if (!from.there || !to.there) continue;
    if (lines) {
      std::fprintf(lines, "%llu\t%s\t%.4f\t%.4f\n", static_cast<unsigned long long>(f.number), gpu_part_name(f.part[i]),
                   double((from.ticks - times[0].ticks) & mask) * tick_ms,
                   double((to.ticks - times[0].ticks) & mask) * tick_ms);
    }
    api::note_gpu_section(f.number, int(f.part[i]), gpu_part_name(f.part[i]),
                          double((to.ticks - from.ticks) & mask) * tick_ms);
  }
  f = Frame();
}

}  // namespace bf::render::features
