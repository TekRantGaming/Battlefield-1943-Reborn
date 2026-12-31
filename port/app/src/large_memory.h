// The console's memory in large pages, on Linux (large_memory.cpp, docs/r2d/linux-speed.md).
#pragma once

#if defined(__linux__)

#include <cstdint>

namespace bf::app
{

// Starts a thread that does it while the game runs. `physical`: where the 512 MB of the console's memory begin
// (AppHost::physical_base), `base`: guest address 0. BF_LARGE_MEMORY=0 starts none.
void large_memory_start(std::uint8_t *base, std::uint8_t *physical);

// Before the memory goes.
void large_memory_stop();

} // namespace bf::app

#endif
