// What another feature draws into the snow's blocker map after the world's draws: the Christmas event's patches that
// shells cleared (D318) and the frozen lagoon's cover (D602, both features/event), as NativeXRenderer 0.4.8.14's
// renderer.cpp does. The map keeps the highest (depth test GREATER). `terrain` and `height` are the fog's: the last ground
// seen, null once its level is gone.
//
// One thread, the one that draws.
#pragma once

#include <cstdint>
#include <functional>

#include "../gfx/gfx.h"
#include "scene_view.h"

namespace bf::render::weather {

using ExtraBlockers = std::function<void(gfx::IDeviceContext* context, gfx::ITextureView* color, gfx::ITextureView* depth, const double to_map[16],
                                         uint32_t size, const SceneTerrain* terrain, gfx::ITextureView* height)>;

inline ExtraBlockers& extra_blockers() {
  static ExtraBlockers draw;
  return draw;
}

}  // namespace bf::render::weather
