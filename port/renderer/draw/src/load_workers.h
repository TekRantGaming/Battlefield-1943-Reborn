// Threads that read textures out of the game's memory into upload memory (HostTextures::update), while the thread that
// draws goes on. In the first frames that show a map 50 to 160 textures are drawn for the first time, 25 MB of them,
// and one thread needs 30 to 50 ms for that alone.
//
// The copy from the upload memory into the image is recorded at once, so two things must wait for the texels: the
// submit that holds the copy, and the game, which may write that memory again as soon as it was told that the draw is
// done. Whoever does either calls `finish` first.
#pragma once
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include <xmmintrin.h>

#include "../../resources/src/load.h"
#include "../../sync/src/thread_name.h"

namespace bf::render::draw {

class LoadWorkers {
 public:
  LoadWorkers() = default;
  LoadWorkers(const LoadWorkers&) = delete;
  LoadWorkers& operator=(const LoadWorkers&) = delete;
  ~LoadWorkers() { stop(); }

  void start(uint32_t threads) {
    stop();
    for (uint32_t i = 0; i < threads; ++i) threads_.emplace_back([this] { work(); });
  }
  void stop() {
    if (threads_.empty()) return;
    finish();
    {
      std::lock_guard<std::mutex> hold(mutex_);
      end_ = true;
    }
    wake_.notify_all();
    for (std::thread& t : threads_) t.join();
    threads_.clear();
    end_ = false;
  }
  bool running() const { return !threads_.empty(); }

  // Every level of the plan, which lies in guest memory (LoadPlan::inside), to its place in `to`. From one thread, the
  // one that calls `finish`.
  void add(resources::LoadPlan&& plan, const resources::PhysicalMemory& memory, uint8_t* to) {
    jobs_.push_back({std::move(plan), memory, to});
    const Job& job = jobs_.back();
    const uint32_t levels = uint32_t(job.plan.levels.size());
    uint32_t tasks = 0;
    {
      std::lock_guard<std::mutex> hold(mutex_);
      for (uint32_t first = 0; first < levels; ++tasks) {
        uint32_t last = first;
        uint64_t bytes = 0;
        while (last < levels && bytes < kTaskBytes) bytes += job.plan.levels[last++].size;
        tasks_.push_back({&job, first, last});
        first = last;
      }
    }
    for (uint32_t i = 0; i < tasks && i < threads_.size(); ++i) wake_.notify_one();
  }
  // Returns when all that was added is read. The calling thread helps.
  void finish() {
    if (jobs_.empty()) return;
    std::unique_lock<std::mutex> hold(mutex_);
    while (!tasks_.empty()) {
      const Task task = tasks_.front();
      tasks_.pop_front();
      hold.unlock();
      run(task);
      hold.lock();
    }
    done_.wait(hold, [this] { return !busy_; });
    jobs_.clear();
  }

 private:
  static constexpr uint64_t kTaskBytes = 128 * 1024;
  struct Job {
    resources::LoadPlan plan;
    resources::PhysicalMemory memory;
    uint8_t* to;
  };
  struct Task {
    const Job* job;
    uint32_t first, last;  // levels
  };

  static void run(const Task& task) {
    const Job& job = *task.job;
    for (uint32_t i = task.first; i < task.last; ++i) {
      const resources::PlannedLevel& level = job.plan.levels[i];
      resources::load_level(job.plan, level, job.memory, job.to + level.offset);
    }
    _mm_sfence();  // upload memory is write combined
  }
  void work() {
    name_this_thread("BF Textures");
    std::unique_lock<std::mutex> hold(mutex_);
    for (;;) {
      wake_.wait(hold, [this] { return end_ || !tasks_.empty(); });
      if (end_) return;
      const Task task = tasks_.front();
      tasks_.pop_front();
      ++busy_;
      hold.unlock();
      run(task);
      hold.lock();
      if (!--busy_ && tasks_.empty()) done_.notify_one();
    }
  }

  std::vector<std::thread> threads_;
  std::deque<Job> jobs_;  // of the calling thread; a deque, so that its jobs stay where they are
  std::mutex mutex_;
  std::condition_variable wake_, done_;
  std::deque<Task> tasks_;
  uint32_t busy_ = 0;
  bool end_ = false;
};

}  // namespace bf::render::draw
