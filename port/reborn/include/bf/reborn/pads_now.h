// The player's controller as it is now, for the picture in the making. The game's own reads give what the read before asked for.
#pragma once

#include <bf/reborn/stick_look.h>

#include <cstdint>

namespace bf::reborn
{

struct PadNow
{
    int sticks[4] = {}; // left to the right, left up, right to the right, right up: XInput's -32768 to 32767
    Turn moved;         // the gyro's turn since the last call
    bool has_gyro = false;
};

// Every controller of the player together, the furthest push of each axis. False without one. While somebody asks, a thread
// looks at the controllers every 2 ms, and with `gyro` their motion sensors run. For any thread.
bool pad_now(bool gyro, PadNow &out, std::uint32_t player = 0);

} // namespace bf::reborn
