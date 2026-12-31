// Which controller the player holds, for the pictures of its buttons (patch 0098).
#pragma once

namespace bf::reborn
{

// The controller that is touched now, or the only one: 1 a PlayStation's, 2 the Steam Deck's, 0 every other. `before` when
// that cannot be said. For any thread.
int pad_in_hand(int before);

// Whether a program made this device of Linux (/dev/input/event19, /dev/hidraw4) and no socket has it. The built in controls of a
// handheld are made so. A controller over Bluetooth can be too. True as well for a name that the system does not know.
bool made_by_a_program(const char *device);

} // namespace bf::reborn
