// The program's own file, read from the disk in one go at the start (src/read_ahead.cpp).
#pragma once

#include <cstddef>

namespace bf::reborn
{

// On a thread of its own: the start waits for nothing. A line of the log says how long the disk took.
void read_program_ahead();

// The work itself. Asks the system for all of a program's file and comes back when it is in the PC's memory. The bytes
// asked for, 0 when the system refused. `image`: where the program lies, the running one without it (Windows alone).
std::size_t read_program_pages(const void *image = nullptr);

} // namespace bf::reborn
