// The gamma table of the console's display as the game leaves it.
//
// The game never sets a gamma ramp of its own. The start of its device loads a straight one, which the library turns
// from sRGB into the curve of a television (BT.709). So the table is fixed. A word holds red, green and blue with 10 bits
// each: red from bit 20 on, green from bit 10 on.
#pragma once
#include <cstdint>

namespace bf::sync {

void game_gamma(uint32_t (&table)[256]);

}  // namespace bf::sync
