// Memory that the program has freed goes back to the system (Linux with glibc; elsewhere these do nothing).
#pragma once

namespace bf::app
{

enum class Where
{
    kMenu,
    kLoading,
    kPlay,
};

// At each present. `made`: how many parts of the pipelines that the start asked for are made. There are two, and the second
// one waits for as long as a match is played. The memory goes back on a thread of its own when a loading screen ends, and
// in the menu 15 seconds after a part is made, never while somebody plays: with the 578 MB of a first start one picture came
// 22 ms late. The log says how much it was, how long it took and how long the pictures were. BF_GIVE_BACK=0: never.
void give_back_step(unsigned made, Where where);

// A server has begun to load a map. 20 seconds later, when its players still choose or load, the memory goes back on a thread of
// its own, once for each map. BF_GIVE_BACK=0: never.
void give_back_after_level();

// The program ends: waits for that thread.
void give_back_end();

} // namespace bf::app
