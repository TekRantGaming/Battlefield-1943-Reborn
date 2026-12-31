// What compat.h declares outside bf::render::api. Only in a build with no NativeXRenderer (compat.h).
#include "compat.h"

namespace native_x_renderer {
std::atomic<bool> g_frame_dump_now{false};
}  // namespace native_x_renderer
