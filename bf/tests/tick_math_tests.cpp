// The tick-rate rules (tick_math.h): a per-tick share and a tick count kept the same in seconds at any rate.
// Build (no game, no SDK): clang++ -std=c++20 -I bf/src bf/tests/tick_math_tests.cpp -o tick_math_tests
#include "tick_math.h"

#include <cmath>
#include <cstdio>

using namespace bf1943::tickmath;

namespace {
int failures = 0, checks = 0;
void Check(bool ok, const char* what) {
  ++checks;
  if (!ok) {
    std::printf("FAIL %s\n", what);
    ++failures;
  }
}
}  // namespace

int main() {
  Check(RateOk(20) && RateOk(121) && RateOk(240) && !RateOk(19) && !RateOk(241), "RateOk 20..240");
  Check(Gain(0.1f, 30) == 0.1f, "Gain identity at 30");
  Check(std::fabs(Gain(0.1f, 60) - 0.05132f) < 1e-4f, "Gain(0.1, 60)");
  Check(Gain(0.0f, 90) == 0.0f && Gain(1.0f, 90) == 1.0f, "Gain 0 and 1 unchanged");
  Check(Gain(0.1f, 20) > 0.1f && Gain(0.1f, 20) < 1.0f, "Gain at 20 in (0.1, 1)");
  Check(Count(2, 30) == 2 && Count(2, 60) == 4 && Count(2, 121) == 8, "Count 2 at 30/60/121");
  Check(Count(1, 20) == 1 && Count(0, 120) == 0, "Count never 0 for nonzero, 0 stays 0");
  // The timer's most ticks a frame (+56, tick_rate.cpp SetMaxTicksAFrame): 1/15 s a frame at every rate.
  Check(Count(2, 75) == 5 && Count(2, 100) == 7 && Count(2, 20) == 1, "max ticks a frame at 75/100/20");
  Check(Seconds(15) == 0.5, "Seconds");
  std::printf("%d/%d checks passed\n", checks - failures, checks);
  return failures != 0;
}
