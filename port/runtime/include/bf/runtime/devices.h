// The registers of the Xbox 360's chips, 7F000000 to 7FFFFFFF. This program has none of those chips and plays the part
// of none, so nobody answers: a load gives zero and a store does nothing.
//
// 14 functions of the game name such a register. The eight of its Direct3D library are gone
// (port/app/src/bind_library_gone.cpp). Of the six in its sound library one ran, at each start, and asked where the
// sound chip keeps its contexts: it is ours (port/app/src/bind_sound.cpp). The other five drive that chip's decoder,
// and nothing in the game makes one.
#pragma once

#include "platform.h"

namespace bf::runtime
{

// The older form of the game's code asks it by these names, the newer one through the slots of calls.h.
class DeviceBus
{
public:
    static DeviceBus *global_handler();

    // Whether anybody answered. Only a test does (set_device_fallback in host.h).
    bool CheckLoad(u32 address, u32 *value);
    bool CheckStore(u32 address, u32 value);
};

} // namespace bf::runtime
