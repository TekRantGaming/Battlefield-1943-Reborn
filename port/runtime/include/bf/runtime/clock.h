// The guest time base.
#pragma once

#include "platform.h"

namespace bf::runtime
{

inline constexpr u64 kGuestTickFrequency = 50'000'000;

// ticks * numerator / denominator, rounded down, with no overflow over a long run.
constexpr u64 scale_ticks(u64 ticks, u64 numerator, u64 denominator)
{
    return ticks / denominator * numerator + ticks % denominator * numerator / denominator;
}

struct TimeBase
{
    static u64 QueryGuestTickCount();
};

} // namespace bf::runtime
