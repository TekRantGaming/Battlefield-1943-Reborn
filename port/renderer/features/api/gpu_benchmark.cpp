#include "gpu_benchmark.h"

#include <algorithm>
#include <atomic>

#include "api.h"

namespace bf::render::features {
namespace {

#include "gpu_benchmark_spirv.inc"

constexpr uint32_t kWidth = 1920, kHeight = 1088, kNoise = 512;
constexpr int kTimed = 4;
constexpr uint32_t kTimes = 4;  // in each run

// The answer, for any thread: below 0 when the card could not be timed.
std::atomic<bool> g_known{false};
std::atomic<double> g_ms{-1.0};

bool answer(double* ms) {
  if (!g_known.load(std::memory_order_acquire)) return false;
  if (ms) *ms = g_ms.load(std::memory_order_relaxed);
  return true;
}

}  // namespace

void GpuBenchmark::frame(draw::HostSession& session) {
  if (state_ == State::kDone) return;
  if (state_ == State::kIdle) {
    if (!api::benchmark_requested()) return;
    api::set_benchmark_provider(answer);
    state_ = State::kAsked;
  }
  if (state_ == State::kAsked) {
    backend::Device& device = session.device();
    const auto make = [&device] {
      GpuBenchmark trial;
      trial.make_pass(device);
      trial.destroy_pass();
    };
    if (!ahead_.ready(device, "the card's benchmark", make)) return;
    began_ = std::chrono::steady_clock::now();
    if (!start(session)) finish(session, -1.0);
    return;
  }
  // Every frame ends with a submit, so the last run's commands were submitted by now.
  if (!point_) point_ = session.last_submit();
  if (!device_->graphics.passed(point_)) {
    if (++frames_ > 300) finish(session, best_ms_);
    return;
  }
  uint64_t ticks[kTimes] = {};  // the ends of the pipe in front and behind, then the starts
  if (device_->fn.vkGetQueryPoolResults(device_->handle, queries_, 0, kTimes, sizeof(ticks), ticks, sizeof(ticks[0]),
                                        VK_QUERY_RESULT_64_BIT) != VK_SUCCESS) {
    return finish(session, best_ms_);
  }
  const uint32_t bits = device_->graphics.timestamp_bits;
  const uint64_t mask = bits >= 64 ? ~uint64_t(0) : (uint64_t(1) << bits) - 1;
  const auto length = [&](uint32_t first) {
    return double((ticks[first + 1] - ticks[first]) & mask) * double(device_->properties.limits.timestampPeriod) * 1e-6;
  };
  const auto shorter = [](double best, double ms) { return best < 0 ? ms : std::min(best, ms); };
  const double by_end = length(0), by_start = length(2), ms = std::max(by_end, by_start);
  best_end_ms_ = shorter(best_end_ms_, by_end);
  best_start_ms_ = shorter(best_start_ms_, by_start);
  if (ms > 0) best_ms_ = shorter(best_ms_, ms);  // a run without any length says nothing
  // About 40 ms of this card's work in the next run: enough to keep any card busy between two frames, and never a long
  // wait in one frame on a slow one.
  if (ms > 0) burst_ = std::clamp(int(40.0 / std::max(ms / kTimed, 0.05)), kTimed, 64);
  const double ran = std::chrono::duration<double>(std::chrono::steady_clock::now() - began_).count();
  if ((++runs_ >= 16 && ran >= 3.0) || runs_ >= 900) return finish(session, best_ms_);
  const VkCommandBuffer cmd = session.frame_commands();
  if (cmd == VK_NULL_HANDLE) return finish(session, best_ms_);
  run(cmd);
}

constexpr VkDescriptorType kBound[2] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE};

bool GpuBenchmark::make_pass(backend::Device& device) {
  device_ = &device;
  const auto& fn = device_->fn;
  VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  module.codeSize = sizeof(kSpv_gpu_benchmark);
  module.pCode = kSpv_gpu_benchmark;
  VkSamplerCreateInfo point{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  point.addressModeU = point.addressModeV = point.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  if (fn.vkCreateShaderModule(device_->handle, &module, nullptr, &module_) != VK_SUCCESS ||
      fn.vkCreateSampler(device_->handle, &point, nullptr, &sampler_) != VK_SUCCESS) {
    return false;
  }
  const VkDescriptorSetLayoutBinding bindings[2] = {{0, kBound[0], 1, VK_SHADER_STAGE_COMPUTE_BIT, &sampler_},
                                                    {1, kBound[1], 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
  VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  set.bindingCount = 2;
  set.pBindings = bindings;
  if (fn.vkCreateDescriptorSetLayout(device_->handle, &set, nullptr, &set_layout_) != VK_SUCCESS) return false;
  VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  layout.setLayoutCount = 1;
  layout.pSetLayouts = &set_layout_;
  if (fn.vkCreatePipelineLayout(device_->handle, &layout, nullptr, &layout_) != VK_SUCCESS) return false;
  VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
  pipeline.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
  pipeline.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
  pipeline.stage.module = module_;
  pipeline.stage.pName = "main";
  pipeline.layout = layout_;
  if (fn.vkCreateComputePipelines(device_->handle, VK_NULL_HANDLE, 1, &pipeline, nullptr, &pipeline_) != VK_SUCCESS) {
    return false;
  }
  device_->name(VK_OBJECT_TYPE_PIPELINE, uint64_t(pipeline_), "the card's benchmark");
  return true;
}

void GpuBenchmark::destroy_pass() {
  const auto& fn = device_->fn;
  fn.vkDestroyPipeline(device_->handle, pipeline_, nullptr);
  fn.vkDestroyPipelineLayout(device_->handle, layout_, nullptr);
  fn.vkDestroyDescriptorSetLayout(device_->handle, set_layout_, nullptr);
  fn.vkDestroySampler(device_->handle, sampler_, nullptr);
  fn.vkDestroyShaderModule(device_->handle, module_, nullptr);
}

bool GpuBenchmark::start(draw::HostSession& session) {
  device_ = &session.device();
  const auto& fn = device_->fn;
  if (!device_->features.timestamps || !device_->graphics.timestamp_bits || !make_pass(*device_)) return false;

  VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  image.imageType = VK_IMAGE_TYPE_2D;
  image.format = VK_FORMAT_R8G8B8A8_UNORM;
  image.extent = {kNoise, kNoise, 1};
  image.mipLevels = image.arrayLayers = 1;
  image.samples = VK_SAMPLE_COUNT_1_BIT;
  image.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  VkImageCreateInfo target = image;
  target.extent = {kWidth, kHeight, 1};
  target.usage = VK_IMAGE_USAGE_STORAGE_BIT;
  backend::Allocator& allocator = session.allocator();
  if (!allocator.make_image(image, backend::MemoryUse::kDevice, source_) ||
      !allocator.make_image(target, backend::MemoryUse::kDevice, target_) ||
      !allocator.make_buffer(kNoise * kNoise * 4, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, backend::MemoryUse::kUpload, noise_)) {
    return false;
  }
  uint32_t seed = 12345;
  for (uint32_t i = 0; i < kNoise * kNoise * 4; ++i) {
    seed = seed * 1664525u + 1013904223u;
    noise_.data()[i] = uint8_t(seed >> 24);
  }
  allocator.flush(noise_.memory);
  VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  view.viewType = VK_IMAGE_VIEW_TYPE_2D;
  view.format = VK_FORMAT_R8G8B8A8_UNORM;
  view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  view.image = source_.handle;
  if (fn.vkCreateImageView(device_->handle, &view, nullptr, &source_view_) != VK_SUCCESS) return false;
  view.image = target_.handle;
  if (fn.vkCreateImageView(device_->handle, &view, nullptr, &target_view_) != VK_SUCCESS) return false;

  const VkDescriptorPoolSize sizes[2] = {{kBound[0], 1}, {kBound[1], 1}};
  VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
  pool.maxSets = 1;
  pool.poolSizeCount = 2;
  pool.pPoolSizes = sizes;
  if (fn.vkCreateDescriptorPool(device_->handle, &pool, nullptr, &sets_) != VK_SUCCESS) return false;
  VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
  allocate.descriptorPool = sets_;
  allocate.descriptorSetCount = 1;
  allocate.pSetLayouts = &set_layout_;
  if (fn.vkAllocateDescriptorSets(device_->handle, &allocate, &set_) != VK_SUCCESS) return false;
  const VkDescriptorImageInfo read{VK_NULL_HANDLE, source_view_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  const VkDescriptorImageInfo write{VK_NULL_HANDLE, target_view_, VK_IMAGE_LAYOUT_GENERAL};
  VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}, {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
  for (uint32_t i = 0; i < 2; ++i) {
    writes[i].dstSet = set_;
    writes[i].dstBinding = i;
    writes[i].descriptorCount = 1;
    writes[i].descriptorType = kBound[i];
    writes[i].pImageInfo = i ? &write : &read;
  }
  fn.vkUpdateDescriptorSets(device_->handle, 2, writes, 0, nullptr);
  VkQueryPoolCreateInfo queries{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  queries.queryType = VK_QUERY_TYPE_TIMESTAMP;
  queries.queryCount = kTimes;
  if (fn.vkCreateQueryPool(device_->handle, &queries, nullptr, &queries_) != VK_SUCCESS) return false;

  const VkCommandBuffer cmd = session.frame_commands();
  if (cmd == VK_NULL_HANDLE) return false;
  VkImageMemoryBarrier to[2] = {{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}, {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER}};
  for (uint32_t i = 0; i < 2; ++i) {
    to[i].srcQueueFamilyIndex = to[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to[i].image = i ? target_.handle : source_.handle;
    to[i].subresourceRange = view.subresourceRange;
    to[i].newLayout = i ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to[i].dstAccessMask = i ? VK_ACCESS_SHADER_WRITE_BIT : VK_ACCESS_TRANSFER_WRITE_BIT;
  }
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                          VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 2,
                          to);
  VkBufferImageCopy copy{};
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = image.extent;
  fn.vkCmdCopyBufferToImage(cmd, noise_.handle, source_.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  to[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  to[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  to[0].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  to[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0,
                          nullptr, 1, to);
  state_ = State::kRunning;
  run(cmd);
  return true;
}

void GpuBenchmark::run(VkCommandBuffer cmd) {
  const auto& fn = device_->fn;
  fn.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline_);
  fn.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout_, 0, 1, &set_, 0, nullptr);
  fn.vkCmdResetQueryPool(cmd, queries_, 0, kTimes);
  // Each point is timed twice, since no driver has both right for sure. At the end of the pipe: AMD's cards write that when no
  // pass runs any more, also none that began behind it, so with Mesa's driver both ends fell together in a third of the
  // starts. And at once, behind a barrier that waits for the passes before it: a driver may give that barrier out only
  // with the next pass. The longer of the two lengths counts (frame).
  auto time = [&](uint32_t point) {
    fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, queries_, point);
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    fn.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &barrier, 0,
                            nullptr, 0, nullptr);
    fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, queries_, 2 + point);
  };
  // No barrier between two passes: each writes the same values.
  for (int i = kTimed; i < burst_; ++i) fn.vkCmdDispatch(cmd, kWidth / 8, kHeight / 8, 1);
  time(0);
  for (int i = 0; i < kTimed; ++i) fn.vkCmdDispatch(cmd, kWidth / 8, kHeight / 8, 1);
  time(1);
  point_ = 0;
  frames_ = 0;
}

void GpuBenchmark::finish(draw::HostSession& session, double ms) {
  state_ = State::kDone;
  // Only here does the thread wait, for a run that did not end in 300 frames; else its submit has passed.
  const auto& fn = device_->fn;
  if (point_) device_->graphics.wait(point_);
  fn.vkDestroyQueryPool(device_->handle, queries_, nullptr);
  fn.vkDestroyDescriptorPool(device_->handle, sets_, nullptr);
  destroy_pass();
  fn.vkDestroyImageView(device_->handle, source_view_, nullptr);
  fn.vkDestroyImageView(device_->handle, target_view_, nullptr);
  session.allocator().destroy(source_);
  session.allocator().destroy(target_);
  session.allocator().destroy(noise_);
  backend::log(0, "render: the graphics card's benchmark: %.3f ms (an RTX 4070 Ti takes about 5.580); the shortest by the end of "
                  "the pipe %.3f, by its start %.3f, %d runs", ms, best_end_ms_, best_start_ms_, runs_);
  g_ms.store(ms, std::memory_order_relaxed);
  g_known.store(true, std::memory_order_release);
}

}  // namespace bf::render::features
