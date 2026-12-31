// The clock NativeXRenderer's motion.cpp is given in the test (run.py puts this file before it): each look at it is
// `bf_test_step` nanoseconds after the last, so a match costs exactly that much of the frame's time and the path taken
// past two milliseconds is taken when the test says so.
#pragma once
#include <chrono>
#include <cstdint>

inline int64_t bf_test_time = 0, bf_test_step = 0;

namespace std::chrono {
struct bf_test_clock {
  using duration = nanoseconds;
  using rep = duration::rep;
  using period = duration::period;
  using time_point = chrono::time_point<bf_test_clock>;
  static constexpr bool is_steady = true;
  static time_point now() noexcept { return time_point(nanoseconds(bf_test_time += bf_test_step)); }
};
}  // namespace std::chrono

#define steady_clock bf_test_clock
