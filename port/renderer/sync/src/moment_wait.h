// A wait until a moment, as exact as the system can, which another thread can end before that. For the frames that begin
// late (port/app/src/bind_render_begin.cpp).
#pragma once
#include <chrono>

#if !defined(_WIN32)
#include <condition_variable>
#include <mutex>
#endif

namespace bf::sync {

class MomentWait {
 public:
  MomentWait();
  ~MomentWait();
  MomentWait(const MomentWait&) = delete;
  MomentWait& operator=(const MomentWait&) = delete;

  // One thread at a time. True when the moment came, false when `wake` ended the wait before. A `wake` that nobody waited
  // for ends the next wait at once.
  bool until(std::chrono::steady_clock::time_point moment);
  void wake();  // any thread

 private:
#if defined(_WIN32)
  void *timer_ = nullptr, *news_ = nullptr;
#else
  std::mutex lock_;
  std::condition_variable news_;
  bool woken_ = false;
#endif
};

}  // namespace bf::sync
