// What covers the ground on the Isle of Arran (docs/r2d/arran.md): the game's own houses and trenches (large_places.h, kFloors) and our
// own houses, castle and bridges. Under them lies bare earth, nothing grows, no blast cuts a hole, and the ground is dark.
#pragma once

#include "large_level.h"

namespace bf::reborn::large::arran
{

// The feet of our own models, as make_models.py has them: middle and half size in metres.
inline constexpr std::array<Floor, 16> kOwnFloors{{
    {"cottage_a", .05, .02, 4.88, 3.46}, {"cottage_b", .03, -.97, 5.63, 5.04}, {"cottage_ruin", .31, -.01, 6.23, 4.12}, {"barn", -.42, .11, 7.47, 3.82},
    {"castle", -.71, .24, 15.57, 8.86}, {"church", .23, .02, 4.18, 11.4}, {"gatehouse", 0, 0, 7.13, 2.75}, {"lochranza", .09, -.29, 8.18, 7.13},
    {"bridge_stone", 0, 0, 16.6, 4.54}, {"coast_gun", 0, 0, 4.49, 4.5}, {"castle_wall_stair", 0, -1.57, 3.22, 1.99}, {"castle_wall_gap", 0, -.13, 3.22, 1.2}, {"castle_wall", 0, .03, 3.22, .6},
    {"tent_big", 0, 0, 2.45, 3.85}, {"tent_small", 0, 0, 1.45, 1.95}, {"culvert_head", 0, .2, .75, 1.6},
}};

// Goes through all that stands on the land and covers it: go(what stands there, the ground that it covers).
template <class Go> void each_floor(const Sea &sea, Go go)
{
    for (const Put &q : sea.places.puts)
    {
        for (const Floor &f : kFloors) if (q.what == f.kind) go(q, f);
        for (const Floor &f : kOwnFloors) if (q.what == f.kind) go(q, f);
    }
}

} // namespace bf::reborn::large::arran
