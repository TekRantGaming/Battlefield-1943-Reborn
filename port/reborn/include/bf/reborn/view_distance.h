// How far the world keeps its detail: the menu's "Detail distance" (view_distance.cpp).
#pragma once

#include <bf/runtime/context.h>

namespace bf::reborn::view_distance
{

// From the menu's frame, with the setting as it stands: 1 is the game's own, 8 the most. fine_shadows: the shadow quality is
// Ultra, so the shadows of the sun may reach farther too.
void apply(u8 *base, double times, bool fine_shadows);

} // namespace bf::reborn::view_distance
