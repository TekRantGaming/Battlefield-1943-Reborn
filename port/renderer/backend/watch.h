// Two threads that look after a card that stands and a driver that does not come back (docs/r2d/platform.md, "A stop for
// good"). Whoever waits for the card looks at nothing but its own point, and may stand itself: for a lock that another
// thread holds within the driver, or within the driver. So nobody who draws, shows or plays has a part in this.
//
// "BF Card Hands" asks the card's own counter ten times a second while a submit is out, and tells the card what it may
// have missed (Queue::look_for_stop). Its questions go into the driver, so it can stand there too.
// "BF Card Eyes" calls no driver and takes no lock of the renderer. It counts how long each call into the driver has been
// under way, those of the hands too, and ends it after Device::kStandsForGood (Device::mark_stuck).
#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace bf::render::backend {

class Device;

class Watch {
 public:
  // A call into the driver that is under way.
  struct Call {
    std::atomic<bool> taken{false};
    std::atomic<const char*> what{nullptr};  // null: nothing is under way
    std::atomic<uint64_t> number{0};         // another one for each call
    std::atomic<int64_t> from{0}, allowed{0};
    std::atomic<void*> window{nullptr};
    std::atomic<bool> only_told{false};
  };

  explicit Watch(Device& device) : device_(device) {}
  ~Watch() { stop(); }
  // Its two threads. Not in the constructor: they ask the device for its watch, which it has only after that.
  void start();
  // Ends them. What is under way in the driver is still written down: the threads that call it may end later.
  void stop();
  // Runs `job` on the hands and waits so long for its end at most. False when it is not over by then.
  bool run(std::function<void()> job, std::chrono::milliseconds most);
  // Whether a call into the driver has been under way for Device::kStands beyond its own time.
  bool stands() const { return stands_.load(std::memory_order_acquire); }
  // Whether a stop may be a wait for a screen that nobody sees: the screen is off, or a call that needs the window does
  // not come back while nobody can see it. It may hold the lock that every other call and the card itself wait for.
  bool unseen() const { return unseen_.load(std::memory_order_acquire); }
  // Whether the calling thread is the hands.
  static bool on_hands();

 private:
  friend class InDriver;
  struct Job {
    std::function<void()> work;
    std::shared_ptr<bool> done;
  };
  void hands();
  void eyes();

  Device& device_;
  std::array<Call, 24> calls_;
  std::atomic<uint64_t> numbers_{0};
  std::atomic<bool> stands_{false}, unseen_{false};
  std::mutex lock_;  // for what follows, and never held during a job
  std::condition_variable wake_, done_;
  std::vector<Job> jobs_;
  bool ends_ = false;
  std::thread hands_, eyes_;
};

// A call into the driver, from here to the end of the block. One that takes half a second is told in the log.
class InDriver {
 public:
  // `allowed`: the call's own timeout. `window`: the call may wait for the screen, so the time in which nobody can see this
  // window (a HWND, or null) does not count, for any call. `only_told`: it may wait for the screen for as long as it likes, so it never
  // ends the game.
  InDriver(const Device& device, const char* what, uint64_t allowed_ns = 0, void* window = nullptr, bool only_told = false);
  ~InDriver();
  InDriver(const InDriver&) = delete;
  InDriver& operator=(const InDriver&) = delete;

 private:
  Watch::Call* call_ = nullptr;
};

}  // namespace bf::render::backend
