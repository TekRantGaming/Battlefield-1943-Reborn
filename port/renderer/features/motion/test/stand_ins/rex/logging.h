// Stand in for ReXGlue's log, for NativeXRenderer's camera_vote.cpp and motion.cpp in the test (run.py): nothing is
// said. fmt's text is never read.
#pragma once
#include <string>

#define REXLOG_INFO(...) ((void)0)
#define REXLOG_WARN(...) ((void)0)
#define REXLOG_ERROR(...) ((void)0)

namespace fmt {
template <typename... Args>
std::string format(const char*, const Args&...) {
  return {};
}
}  // namespace fmt
