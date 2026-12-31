// The refresh of the screen and the game's frame limit (refresh.h). The rule was read in src/d3d/c1079/swap.cpp.
#include "refresh.h"

#include <algorithm>

namespace bf::sync {

uint32_t swap_interval(uint32_t setting) {
  switch (setting) {
    case 0:
    case 1: return 1;
    case 2: return 2;
    case 4: return 3;
    default: return 0;  // 80000000: at once
  }
}

uint32_t swap_threshold(uint32_t packed) { return (packed >> 23) & 0x7F; }

void Refresh::rate(uint64_t period, uint64_t now) {
  period = std::max<uint64_t>(period, 1);
  if (period == period_) return;
  if (period_) {
    const uint64_t count = at(now).count;
    begun_ = time_of(count);
    before_ = count;
  } else {
    begun_ = now;
  }
  period_ = period;
}

Refresh::Now Refresh::at(uint64_t now) const {
  const uint64_t since = now > begun_ ? now - begun_ : 0;
  const uint64_t percent = (since % period_) * 100 / period_ + 1;
  return {before_ + since / period_, uint32_t(std::min<uint64_t>(percent, 100))};
}

uint64_t Refresh::time_of(uint64_t count) const {
  return begun_ + (count > before_ ? (count - before_) * period_ : 0);
}

uint64_t Pace::target(Refresh::Now now, uint32_t interval, uint32_t threshold) {
  uint64_t target = last_ + interval;
  if (target <= now.count) {
    target = now.count;
    if (interval && now.percent > threshold) ++target;
  }
  last_ = target;
  // The first frame of all does not wait.
  at_once_ = target == now.count || first_;
  first_ = false;
  return target;
}

}  // namespace bf::sync
