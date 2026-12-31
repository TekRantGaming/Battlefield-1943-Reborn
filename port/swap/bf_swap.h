// Swap harness (task T-0010): the switches and counters that the generated glue (build/swap/bf_swap_glue.cpp)
// defines and the runtime (bf_swap_runtime.cpp) reads and writes. Nothing from the game is in this file.
#pragma once
#include <cstdint>

extern "C" {
// The swapped functions, sorted by address, and their switches and counters (the glue defines them).
extern const int bf_swap_count;
extern const uint32_t bf_swap_addresses[];
extern unsigned char bf_swap_active[];
extern uint64_t bf_swap_ours[];            // calls of our version
extern uint64_t bf_swap_generated_on[];    // runs of the generated body while ours is switched on: should be 0
extern uint64_t bf_swap_generated_off[];   // runs of the generated body while ours is switched off
// Every function that has a tagged source under src/ when the glue was made, sorted.
extern const int bf_swap_source_count;
extern const uint32_t bf_swap_sources[];
}

