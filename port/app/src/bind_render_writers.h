// Who writes the memory that a draw reads, when nobody told us of it (bind_render_writers.cpp). For a search alone.
#pragma once

#include <cstdint>

namespace bf::app::render
{

// From now on the writes into [address, address + bytes) of the graphics card's memory are noted, with the calls that
// lead to them. Under the session's lock.
void watch_writes(std::uint32_t address, std::uint32_t bytes);
// Once a frame, under the lock: new writers go to the log, and the memory is watched again.
void watch_writes_frame(std::uint64_t frame);

} // namespace bf::app::render
