// An include name of Reborn's code, on our layer (SDK 0.12's name, Reborn 0.4.8.7). No ReXGlue header is behind it.
//
// SDK 0.12 stops the guest's threads one by one at a quit: a thread sees the request in a kernel call, or where
// Reborn asks (frame_rate.cpp), and CheckStop unwinds it. Our runtime has no such request: the game's threads run
// until Reborn's main ends the process, after OnShutdown. So no stop is ever pending here.
#pragma once

namespace rex::kernel
{

class KernelThread
{
public:
    static bool IsStopPending() { return false; }
    static void CheckStop() {}
};

} // namespace rex::kernel
