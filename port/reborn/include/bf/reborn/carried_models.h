#pragma once

#include <bf/runtime/context.h>

// The models that Large Conquest's boats carry (carried_models.cpp).
namespace bf::reborn::carried_models
{

// Once a frame on the game's thread, when the vehicles have their places for it.
void update(PPCContext &ctx, u8 *base);

} // namespace bf::reborn::carried_models
