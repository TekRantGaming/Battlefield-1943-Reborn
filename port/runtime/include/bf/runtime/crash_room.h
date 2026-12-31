// Room for the crash report of a thread whose stack ran over.
#pragma once

namespace bf::runtime
{

// A thread calls it once at its start, as SDK 0.12's threads call their PrepareThreadForCrash. On Windows 64 KB of its
// stack stay free for the handlers of that fault. Elsewhere its signal handlers get 128 KB of their own until it ends.
void keep_crash_room();

} // namespace bf::runtime
