// What the threads do, and when, for a test: each job of the game, each part of the frames of our threads and of the game's
// main thread, the waits of the game's threads and what ends them, and the beginnings of the frames. With it one sees what
// a frame waits for when neither the graphics card nor one thread alone is the limit, from one thread to the next. Off in
// play, where each place that tells costs one look at a word.
//
// BF_RENDER_TIMELINE=<seconds after the first frame>,<seconds>: the program writes render-timeline.bin into the folder of
// its log (port/app/src/bind_render_timeline.cpp), and scripts/r2d/timeline.py shows the average frame and one frame.
//
// The job scheduler of the layer and the platform's waits use it too, so this file needs no other one of ours.
#pragma once
#include <atomic>
#include <cstdint>

namespace bf::sync {

// One line. `what`: the address of a function of the game, which ran from `from` to `to`, or one of these numbers.
struct Moment {
  static constexpr uint32_t kPart = 0x100;    // and the number of the part (bind_render_times.h, Phase)
  static constexpr uint32_t kFrame = 0x200;   // a frame of the game begins at `from`, its number is in `to`
  static constexpr uint32_t kPlayed = 0x201;  // our thread gave the last commands of this frame away
  static constexpr uint32_t kCard = 0x202;    // the graphics card is through with this frame
  static constexpr uint32_t kReady = 0x203;   // a job of the game is ready, or was done. `to` is 0
  static constexpr uint32_t kLook = 0x204;    // the thread looked for a job of the game and found none, again and again
  static constexpr uint32_t kPublished = 0x205;  // our thread may play the game's calls up to here. `to` is 0
  static constexpr uint32_t kCalls = 0x206;   // the thread for the driver's calls made those that were there
  static constexpr uint32_t kSleep = 0x207;   // a thread of the game slept for a time that it named
  static constexpr uint32_t kLate = 0x208;    // the game waited in front of a frame, for it to begin late
  static constexpr uint32_t kWait = 0x10000000;  // and the number of an event of the game or the like: the wait for it
  static constexpr uint32_t kSet = 0x20000000;   // and the same number: it was set or released. `to` is 0
  static constexpr uint32_t kNumber = 0x0FFFFFFF;
  uint64_t from = 0, to = 0;                  // ticks of the processor
  uint32_t what = 0, thread = 0;
};

struct Timeline {
  std::atomic<uint64_t> count{0};  // may be more than there is room for
  uint64_t most = 0;
  Moment* moments = nullptr;
  uint32_t (*thread)() = nullptr;  // the calling thread's number
};
// Null when nobody listens. Its memory is never given back.
inline constinit std::atomic<Timeline*> g_timeline{nullptr};

inline uint64_t timeline_now() {
#if defined(__x86_64__)
  return __builtin_ia32_rdtsc();
#else
  return 0;
#endif
}

inline bool timeline_on() { return g_timeline.load(std::memory_order_relaxed) != nullptr; }

inline void timeline_add(uint32_t what, uint64_t from, uint64_t to) {
  Timeline* const line = g_timeline.load(std::memory_order_acquire);
  if (!line) return;
  const uint64_t at = line->count.fetch_add(1, std::memory_order_relaxed);
  if (at < line->most) line->moments[at] = {from, to, what, line->thread()};
}

// From here to the end of the scope.
struct TimelineSpan {
  const uint32_t what;
  const uint64_t from = timeline_on() ? timeline_now() : 0;
  ~TimelineSpan() {
    if (from) timeline_add(what, from, timeline_now());
  }
};

}  // namespace bf::sync
