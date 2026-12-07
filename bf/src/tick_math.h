// The two rules that keep a tick-counted number the same in seconds at any tick rate (2 Dec 2026). The game's numbers
// were made for the Xbox 360's 30 ticks a second; each place that counts ticks is marked `Tick-rate sensitive:`
// (grep -rn "Tick-rate sensitive" bf/src lists them). Header only, no game or SDK (bf/tests/tick_math_tests.cpp).
#pragma once

#include <cmath>
#include <cstdint>

namespace bf1943::tickmath {
// The rates a developer build takes (release builds take only the listed ones, tick_rate.cpp ValidTickRate).
constexpr int kMinRate = 20, kMaxRate = 240;
inline bool RateOk(long rate) { return rate >= kMinRate && rate <= kMaxRate; }
// A share taken every tick at 30 (velocity += g * (target - velocity)) as the share at `rate` that takes as much in a
// second: 1 - (1 - g)^(30 / rate). 0, 1 and anything outside are unchanged.
inline float Gain(float gain30, int rate) {
  if (!(gain30 > 0.0f && gain30 < 1.0f) || rate == 30 || rate <= 0) return gain30;
  return float(1.0 - std::pow(1.0 - double(gain30), 30.0 / rate));
}
// A count of ticks at 30 as the count at `rate` lasting as long, to the nearest tick and never 0 when it was not.
inline uint32_t Count(uint32_t count30, int rate) {
  if (!count30 || rate == 30 || rate <= 0) return count30;
  const long n = std::lround(double(count30) * rate / 30.0);
  return uint32_t(n < 1 ? 1 : n);
}
inline double Seconds(uint32_t count30) { return count30 / 30.0; }
}  // namespace bf1943::tickmath
