// NativeXRenderer's own ProcessMotion, TakeCameraVote and projection test, from its text (run.py).
#include <cmath>
#include <limits>
#include <utility>

#include <rex/logging.h>

#include "reference_draw_path.h"

namespace native_x_renderer {
namespace {
constexpr double kCameraMotionPx = 0.1;
constexpr uint32_t kLeaderVotes = 8;
}  // namespace
#include "nxr_gtao.inc"
#include "nxr_process.inc"
}  // namespace native_x_renderer
