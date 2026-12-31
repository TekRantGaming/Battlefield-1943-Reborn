// For Reborn's own code on our layer (T-0100): its calls `native_x_renderer::X` reach bf::render::api::X with no change
// beyond this include in place of <native_x_renderer/native_x_renderer.h> (or include/ of this folder in place of
// NativeXRenderer's include folder). Never in a build that also has NativeXRenderer: the two namespaces would clash.
//
// A namespace of its own with a using directive, not a namespace alias: Reborn opens the namespace itself to
// declare a variable of NativeXRenderer's (look.cpp, report.cpp), which an alias does not allow.
#pragma once
#include <atomic>

#include "api.h"

namespace native_x_renderer {
using namespace ::bf::render::api;

// NativeXRenderer's frame dump start (device.cpp, NXR_FRAME_DUMP): Reborn's developer build sets it (look.cpp, with
// BF_DEV_TOOLS). Our layer has no frame dump, so nothing reads it. Defined in compat.cpp.
extern std::atomic<bool> g_frame_dump_now;
}  // namespace native_x_renderer
