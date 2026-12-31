// The graphics card's speed: the time of a fixed piece of work, for the settings that Reborn picks at a new install's
// first start (NativeXRenderer's D150; Reborn asks with GpuBenchmarkStart and waits for GpuBenchmarkResult). Without an
// answer such an install would stay with the settings of a slow PC.
//
// The work is NativeXRenderer's: a compute pass of 1920 x 1088 threads, each with 256 multiply adds that depend on one
// another and 32 texel reads, four times between two timestamps. An RTX 4070 Ti takes 5.58 ms. Before them the same pass
// untimed, about 40 ms of it, so that the card is busy and its clock at the top. Once a frame for 3 s and at least 16
// times; the shortest counts. Each run is timed in two ways, and the longer time is the run's (see run).
//
// Nothing is made before Reborn asks, and nothing is left after the answer. On the thread that uses the session.
#pragma once
#include <chrono>
#include <cstdint>

#include "../../backend/pool.h"
#include "../../draw/src/session.h"

namespace bf::render::features {

class GpuBenchmark {
 public:
  GpuBenchmark() = default;
  GpuBenchmark(const GpuBenchmark&) = delete;
  GpuBenchmark& operator=(const GpuBenchmark&) = delete;

  // At each Present, before the frame's last submit. Asks the API whether Reborn asked, and gives it the answer.
  void frame(draw::HostSession& session);

 private:
  enum class State : uint8_t { kIdle, kAsked, kRunning, kDone };
  bool start(draw::HostSession& session);
  bool make_pass(backend::Device& device);
  void destroy_pass();
  void run(VkCommandBuffer cmd);
  void finish(draw::HostSession& session, double ms);

  State state_ = State::kIdle;
  std::chrono::steady_clock::time_point began_;
  uint64_t point_ = 0;  // the submit behind the last run's commands, 0 until the next frame knows it
  int frames_ = 0;      // waited for the last run
  int runs_ = 0;
  int burst_ = 10;      // passes a run: four timed, the others before them
  double best_ms_ = -1.0;
  double best_end_ms_ = -1.0, best_start_ms_ = -1.0;  // the shortest of each way, for the log

  VkShaderModule module_ = VK_NULL_HANDLE;
  VkSampler sampler_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
  VkPipelineLayout layout_ = VK_NULL_HANDLE;
  VkPipeline pipeline_ = VK_NULL_HANDLE;
  VkDescriptorPool sets_ = VK_NULL_HANDLE;
  VkDescriptorSet set_ = VK_NULL_HANDLE;
  VkQueryPool queries_ = VK_NULL_HANDLE;
  backend::Buffer noise_;
  backend::Image source_, target_;
  VkImageView source_view_ = VK_NULL_HANDLE, target_view_ = VK_NULL_HANDLE;
  backend::Device* device_ = nullptr;
  backend::Ahead ahead_;  // of the pass
};

}  // namespace bf::render::features
