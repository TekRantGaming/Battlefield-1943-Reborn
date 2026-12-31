// The driver's calls that record and submit, made by a thread of their own ("BF Calls").
//
// A third of what the drawing thread did for a frame was the driver's own work inside vkCmd* (docs/r2d/core.md). The
// calls for one command buffer must come one after the other, but they need not come from the thread that decides them.
// So the drawing thread writes every call with its arguments into a ring of memory, and this thread makes them, in the
// same order. It is for PCs with processors to spare: in all it is a little more work.
//
// - What goes this way: every vkCmd* of the device's table for a command buffer of a CommandPool that goes `through` this
//   thread, the buffer's begin and end, and the pool's submits with the memory bound in front of them. The table gets
//   functions that look whose buffer it is. For any other buffer they call the driver at once.
// - One thread at a time writes. Vulkan asks that of whoever uses a command pool, so nothing new is asked.
// - A submit has its point as soon as it is written, and the card passes no point before its submit is made: what may be
//   destroyed after a point still may. Who needs the driver to have the submit (a present, an idle device, a submit to
//   the same queue from elsewhere) waits for `given`.
// - It needs timeline semaphores, since a wait for a point may begin before its submit is made.
#pragma once

#include "vk.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <thread>

namespace bf::render::backend {

class Device;

class CallThread {
 public:
  // So often it looks for more before it sleeps. With 2,000 looks and 8 KB told at once the picture was no sooner there,
  // for 6 to 10% more processor time a frame (docs/r2d/core.md, "How long the calls' thread looks").
  static constexpr uint32_t kLooks = 200;

  CallThread() = default;
  CallThread(const CallThread&) = delete;
  CallThread& operator=(const CallThread&) = delete;
  ~CallThread() { stop(); }

  // Takes the recording functions of the device's table. False when the device has no timeline semaphores, when such a
  // thread runs for another device, or when no thread is to be had. `above_normal`: its priority, as the drawing
  // thread's. `spins`: so often it looks for more before it sleeps.
  bool start(Device& device, bool above_normal = false, uint32_t spins = kLooks);
  // Makes every call that was written, ends the thread and gives the table its functions back. No pool goes through it
  // any more by then.
  void stop();
  bool running() const { return thread_.joinable(); }
  // The thread sleeps and has nothing to do until it is wanted again: the table has the driver's own functions meanwhile.
  // Some microseconds, where a stop and a start make a thread and four megabytes of memory. No pool goes through it then.
  void rest(bool on);
  bool resting() const { return resting_; }
  // How often it looks for more before it sleeps, and how many bytes of calls are told at once. Any thread.
  void tune(uint32_t spins, uint64_t part) {
    spins_.store(spins, std::memory_order_relaxed);
    part_.store(part, std::memory_order_relaxed);
  }

  // For the thread that writes:
  // The buffer is recorded through this thread from now on, after a reset when it was used before.
  bool begin(VkCommandBuffer buffer, bool reset);
  // Ends it. The next submit may have it.
  void end(VkCommandBuffer buffer);
  // Anything else that must keep its place among the calls.
  void run(std::function<void()> what);
  // What was written goes to the thread now, and not when there is more of it.
  void publish();
  // Waits until everything written so far is made. Until the next call is written this thread touches no buffer and no
  // pool, so the writer may call the driver itself.
  void finish();
  // The same, and the buffers that are still open are none of its any more: their pool goes.
  void forget();

  // For any thread: `submitted` marks a place, right after a submit was written, and `given` waits until the driver has
  // every submit up to the last mark.
  void submitted();
  void given();

  struct Stats {
    uint64_t calls = 0, bytes = 0;     // written
    uint64_t rooms = 0;                // so often the ring was full
    uint64_t finishes = 0;             // so often the writer waited for all of it
    uint64_t slept = 0, wakes = 0;     // the thread's sleeps, and the writer's wakes
    double busy_ms = 0.0;              // the thread's time in the calls, when `timed`
  };
  Stats stats() const;
  static bool here();  // whether the calling thread is it
  void set_timed(bool on) { timed_.store(on, std::memory_order_relaxed); }

  // ---- for the functions that stand in the table (calls.cpp) ----

  // In front of each call in the ring. Its arguments lie behind it.
  struct Head {
    uint32_t bytes;  // with this
    uint16_t call;   // which one: 0 is a gap at the ring's end
    uint16_t buffer;
  };
  // Which of the open buffers it is, or -1.
  int find(VkCommandBuffer buffer) const {
    for (int i = 0; i < kBuffers; ++i) {
      if (open_[i].load(std::memory_order_relaxed) == buffer) return i;
    }
    return -1;
  }
  // The place for the arguments of a call. `bytes` of them, 8 bytes aligned. Null when they are too many for the ring:
  // the caller waits with `finish` and calls the driver itself.
  uint8_t* write(uint16_t call, int buffer, uint32_t bytes);
  // Behind each `write`, once the arguments are there.
  void wrote() {
    if (written_ - told_ >= part_.load(std::memory_order_relaxed)) publish();
  }

 private:
  static constexpr int kBuffers = 8;
  static constexpr uint64_t kRing = uint64_t(4) << 20;  // some frames
  static constexpr uint64_t kPart = uint64_t(32) << 10;  // so much is told at once, unless somebody waits

  void give_back();
  void work(bool above_normal);
  void play(uint64_t to);
  void wait_played(uint64_t place);

  Device* device_ = nullptr;
  std::unique_ptr<uint8_t[]> memory_;
  uint8_t* ring_ = nullptr;
  std::thread thread_;
  std::atomic<uint32_t> spins_{0};
  std::atomic<bool> timed_{false};

  // The writer's.
  alignas(64) uint64_t written_ = 0;
  uint64_t told_ = 0;       // published_
  std::atomic<uint64_t> part_{kPart};
  uint64_t seen_ = 0;       // played_, as it was last looked at
  std::atomic<VkCommandBuffer> open_[kBuffers];
  uint64_t calls_ = 0, rooms_ = 0, finishes_ = 0, wakes_ = 0;
  bool resting_ = false;

  // The writer writes them, the thread reads them.
  alignas(64) std::atomic<uint64_t> published_{0};
  std::atomic<uint64_t> submitted_{0};
  std::atomic<uint32_t> signal_{0};
  std::atomic<bool> stop_{false};

  // The thread's.
  alignas(64) std::atomic<uint64_t> played_{0};
  std::atomic<bool> sleeping_{false};
  std::atomic<uint32_t> played_signal_{0};
  std::atomic<uint64_t> slept_{0}, busy_ns_{0};
  VkCommandBuffer buffers_[kBuffers] = {};
  uint64_t read_ = 0;

  alignas(64) std::atomic<uint32_t> waiting_{0};  // threads in wait_played
};

}  // namespace bf::render::backend
