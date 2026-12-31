// The numbers that the game's Direct3D library gives to points in the work of the graphics card.
//
// The engine marks each resource with the number of its last use, and waits for a number before it writes into the
// resource again. On the console the graphics chip wrote the number once it had passed the point. Here a number names a
// place in the stream of our own calls (port/app/src/bind_stream.h), and it has passed once the stream is played that far:
// a draw reads all it needs of the game's memory when it is played.
//
// The numbers are odd: the first is 3, and each is 2 above the one before it. They are compared going round, as the
// library compared them, so 0 (a resource never used) has always passed.
//
// Nothing here waits. Any thread may call.
#pragma once
#include <array>
#include <cstdint>
#include <mutex>

namespace bf::sync {

constexpr uint32_t kFirstFence = 3, kFenceStep = 2;

class Fences {
 public:
  // So many numbers keep a place of their own. An older one that has not passed takes the place of the oldest kept,
  // which lies behind its own.
  static constexpr uint32_t kKept = 1024;

  enum class State {
    kPassed,
    kMade,  // it stands at `place`
    kNext,  // the number that the next point gets: nothing stands there yet
  };
  struct Look {
    State state;
    uint64_t place;
  };
  Look look(uint32_t fence) const;

  // The next number, which stands at `place` from now on. Places never go back.
  uint32_t make(uint64_t place);
  // Everything up to this number has passed.
  void reached(uint32_t fence);

  uint32_t next() const;  // what `make` gives
  uint32_t done() const;  // the last that has passed, 1 before the first

 private:
  mutable std::mutex mutex_;
  std::array<uint64_t, kKept> places_{};
  uint32_t next_ = kFirstFence, done_ = kFirstFence - kFenceStep;
};

}  // namespace bf::sync
