// The weapons of vehicles, for the bots and for the picture (docs/r2d/bots.md, docs/r2d/large-map.md).
#pragma once

#include <cstdint>
#include <vector>

namespace bf::reborn
{

// Where a gun of a vehicle stands, where its barrel points and how long ago it fired last. The server's own.
struct Barrel
{
    float at[3] = {}, to[3] = {}; // the muzzle, and a direction of length one
    float rate = 0;               // shots a minute
    std::uint32_t who = 0;        // the soldier or player that holds it, 0 for nobody
    double fired = -1e9, seen = -1e9; // when, in seconds of the clock below
};
double guns_clock();
void keep_barrels();                              // from now on they are looked at
bool barrel_of(std::uint32_t soldier, std::uint32_t player, Barrel &out); // the gun that this one holds
std::vector<Barrel> shots_since_last();           // each shot of a vehicle's gun since the last call

// The bombs of the bomber that the player of this program flies.
struct Bombs
{
    int loaded = 0, all = 0;        // of one of the two racks
    float left = 0, whole = 0;      // seconds until they are back, 0 when they are there
};
bool bombs_of_player(Bombs &out);

} // namespace bf::reborn
