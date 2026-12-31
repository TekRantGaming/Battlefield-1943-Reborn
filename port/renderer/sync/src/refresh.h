// The refresh of the screen as the game's own frame limit counts it, from the PC's clock alone.
//
// On the console the video part of the chip told each refresh. The game's library counted them and showed a frame at the
// one its limit named: with a limit of 2 every second refresh, which is the lock at 30 frames a second. Here the count
// follows from the time, so nothing runs when no limit is on.
#pragma once
#include <cstdint>

namespace bf::sync {

// How many refreshes a frame stays, from the setting D3DRS_PRESENTINTERVAL of the device (+13596): 0 shows it at once.
uint32_t swap_interval(uint32_t setting);
// A frame that is later than so many percent of a refresh waits for the next one (bits 23 to 29 of +11860).
uint32_t swap_threshold(uint32_t packed);

// The refreshes since the clock was made. Times are nanoseconds of any clock that only goes forward.
class Refresh {
 public:
  struct Now {
    uint64_t count;
    uint32_t percent;  // of the refresh that goes on: 1 to 100
  };
  // Call it before the others, and again whenever the rate may have changed.
  void rate(uint64_t period, uint64_t now);
  Now at(uint64_t now) const;
  uint64_t time_of(uint64_t count) const;  // when this refresh begins

 private:
  uint64_t period_ = 0, begun_ = 0, before_ = 0;  // the count and its time at the last change of the rate
};

// The rule of the library's swap (82160160): the refresh at which a frame that is ready now is shown.
class Pace {
 public:
  uint64_t target(Refresh::Now now, uint32_t interval, uint32_t threshold);
  bool at_once() const { return at_once_; }  // the last one asked for is shown without a wait

 private:
  uint64_t last_ = 0;
  bool first_ = true, at_once_ = true;
};

}  // namespace bf::sync
