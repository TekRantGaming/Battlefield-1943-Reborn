// What the game's threads stand for, and which thread ends their waits, for the log's line of a long frame
// (port/app/src/bind_render_load.h). Only threads that were added there are timed: the game's main thread and those of its
// job scheduler. For every other one each place here is one look at a word of its own.
//
// The platform's waits and the files' calls use it, so this file needs no other one of ours.
#pragma once
#include <atomic>
#include <cstdint>

#include "timeline.h"

#if defined(_WIN32)
// As windows.h declares it, without its macros.
extern "C" __declspec(dllimport) unsigned long __stdcall GetCurrentThreadId();
#elif defined(__linux__)
#include <unistd.h>
#endif

namespace bf::sync {

enum class StoodFor : uint32_t {
  kObject,   // an event, a semaphore or a mutant
  kSection,  // a critical section
  kSleep,    // a time that it named itself
  kFile,     // a file that it opened, read or wrote
  kJobs,     // the jobs of its scheduler: it looked, found none that it may run and rests until the next look
  kCount
};

// Of one thread, which alone writes it, but for `ended`. Times are in ticks of the processor.
struct alignas(64) Standing {
  std::atomic<uint64_t> since{0};  // it stands since then for `what`, or 0
  std::atomic<uint32_t> what{0};
  // Of all waits that ended, each up to the moment at which another thread ended it. From then until it ran again it was
  // ready and had no processor: `late`, of the longest wait that ended in this round.
  std::atomic<uint64_t> ticks[uint32_t(StoodFor::kCount)] = {};
  std::atomic<uint32_t> round{0}, longest_what{0}, by{0};
  std::atomic<uint64_t> longest{0}, late{0};
  // Of the wait that runs, or of the last one in this scope: when another thread ended it, 0 when none did, and the system's
  // number of that one. From `woken` on the thread is ready, so nobody counts what comes after it as a wait.
  std::atomic<uint64_t> woken{0};
  std::atomic<uint32_t> ender{0};

  void begin_wait() {
    ender.store(0, std::memory_order_relaxed);
    woken.store(0, std::memory_order_relaxed);
  }
  // Called by the thread that ends the wait, before it lets the other one go.
  void ended(uint32_t by, uint64_t now) {
    ender.store(by, std::memory_order_relaxed);
    woken.store(now, std::memory_order_release);
  }
};
inline constinit thread_local Standing* t_standing = nullptr;  // null: the thread is not timed
inline constinit std::atomic<uint32_t> g_stood_round{1};       // whoever reads the longest waits begins the next one

inline uint32_t system_thread_number() {
#if defined(_WIN32)
  return uint32_t(GetCurrentThreadId());
#elif defined(__linux__)
  thread_local const uint32_t number = uint32_t(gettid());
  return number;
#else
  return 0;
#endif
}

// The calling thread stands from here to the end of the scope. A wait inside another is part of that one: a critical section
// waits for an event of its own.
class StandsFor {
 public:
  explicit StandsFor(StoodFor what) : all_(t_standing) {
    if (!all_ || all_->since.load(kNoOrder)) return;
    all_->begin_wait();
    from_ = timeline_now();
    all_->what.store(uint32_t(what), kNoOrder);
    all_->since.store(from_, std::memory_order_release);
  }
  ~StandsFor() {
    if (!all_ || !from_) return;
    const uint64_t now = timeline_now(), ticks = now > from_ ? now - from_ : 0;
    const uint32_t what = all_->what.load(kNoOrder);
    const uint64_t woken = all_->woken.load(std::memory_order_acquire), late = woken && now > woken ? now - woken : 0;
    // First this: a reader looks at the sum before it looks here, so that no wait counts twice.
    all_->since.store(0, std::memory_order_release);
    all_->ticks[what].store(all_->ticks[what].load(kNoOrder) + ticks - (late < ticks ? late : ticks), std::memory_order_release);
    const uint32_t round = g_stood_round.load(kNoOrder);
    if (all_->round.load(kNoOrder) == round && ticks <= all_->longest.load(kNoOrder)) return;
    all_->longest.store(ticks, kNoOrder);
    all_->longest_what.store(what, kNoOrder);
    all_->by.store(all_->ender.load(kNoOrder), kNoOrder);
    all_->late.store(late, kNoOrder);
    all_->round.store(round, std::memory_order_release);
  }
  StandsFor(const StandsFor&) = delete;
  StandsFor& operator=(const StandsFor&) = delete;

 private:
  static constexpr auto kNoOrder = std::memory_order_relaxed;
  Standing* const all_;
  uint64_t from_ = 0;
};

}  // namespace bf::sync
