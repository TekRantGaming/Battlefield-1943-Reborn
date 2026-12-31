#pragma once

#include <bf/runtime/context.h>

// A flag that a team holds from the start (held_flag.cpp).
namespace bf::reborn::held_flag
{

// Right after a server made a flag from this data.
void made(u8 *base, u32 flag, u32 data);

} // namespace bf::reborn::held_flag
