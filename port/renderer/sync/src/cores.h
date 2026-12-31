// How many processor cores this process may run on, for a wait that spins before it sleeps: on a PC with few cores the
// core is worth more to the game's threads. NativeXRenderer has the same rule (native_x_renderer_spin_cores).
#pragma once
#include <cstdint>

namespace bf {

// Whole cores: two hardware threads of one core count as one. At least 1.
uint32_t processor_cores();

}  // namespace bf
