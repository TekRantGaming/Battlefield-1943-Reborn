// A search through the game's memory that reads the same on Windows and on Linux.
#pragma once

#include <algorithm>
#include <cstdint>

#include <bf/reborn/memory.h>
#include <rex/system/kernel_state.h>

#include "guest_resident.h"

namespace bf::reborn
{

// fn(start, end) for each run of memory that the game holds and may read, in guest addresses, between `from` and `to`.
// Linux leaves out the pages that were never touched: they hold zeros, and reading one gives it memory.
template <typename Fn>
void each_held_run(const std::uint8_t *base, std::uint64_t from, std::uint64_t to, Fn &&fn)
{
    auto *state = rex::system::kernel_state();
    if (!state || !state->memory())
        return;
    for (const GuestRange &range : held_memory(*state->memory()))
    {
        const std::uint64_t start = std::max(range.start, from), end = std::min(range.end, to);
        if (end <= start)
            continue;
#if defined(_WIN32)
        (void)base;
        fn(start, end);
#else
        bf1943::ForEachResidentRun(base, start, end, fn);
#endif
    }
}

// Where each_held_run gives a byte that the game names by `address`. The game sees its physical memory in three places
// (0xA0000000, 0xC0000000 and 0xE0000000), and the runs name each byte once, by the first of them (held_memory). So a search
// near something the game points to begins here: a level's data often lies at 0xC0000000 and up.
constexpr std::uint32_t held_address(std::uint32_t address)
{
    return address >= 0xE0000000u ? address - 0x3FFFF000u : address >= 0xC0000000u ? address - 0x20000000u : address;
}
static_assert(held_address(0xDC0B0B00u) == 0xBC0B0B00u && held_address(0xE0000000u) == 0xA0001000u && held_address(0x40001000u) == 0x40001000u);

} // namespace bf::reborn
