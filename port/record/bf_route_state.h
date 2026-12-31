// What the fixed route of Level 3 hashes (task T-0011). Filled by bf_route_state.inc, read by bf_route.cpp.
// Plain words only: no guest address is in it, since an address is not game state.
#pragma once

#include <cstdint>

namespace bf_route {

// 64 bit FNV-1a over 32 bit words.
struct Hash {
    uint64_t value = 0xCBF29CE484222325ull;
    void word(uint32_t w)
    {
        for (int i = 0; i < 4; ++i, w >>= 8)
            value = (value ^ (w & 0xFF)) * 0x100000001B3ull;
    }
    void wide(uint64_t w)
    {
        word(uint32_t(w));
        word(uint32_t(w >> 32));
    }
};

struct State {
    Hash players;  // team, seat, where the soldier and what the player controls stand
    Hash vehicles; // where each vehicle stands, in no order
    Hash flags;    // who takes each flag and how far
    Hash bots;     // the orders of each bot
    uint32_t humans = 0, bot_count = 0, soldiers = 0, vehicle_count = 0, flag_count = 0;
};

} // namespace bf_route
