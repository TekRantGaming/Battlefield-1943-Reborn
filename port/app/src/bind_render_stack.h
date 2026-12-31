// The calls that led a thread to where it stands: for the watch over long stops, the profile and the search for writers.
//
// A walk goes by what the stack and the registers hold, and that may be anything. So it ends where the stack pointer
// leaves the thread's own stack, and when Windows' unwinder reads what is not there. It never brings the program down.
#pragma once

#if defined(_WIN32)

#include <windows.h>

namespace bf::app::render
{

// A thread of this program by its number, null for one of another program. Windows gives the number of a thread that has
// ended to the next one that begins, in whatever program that is. Close it.
HANDLE open_own_thread(DWORD id, DWORD access);

struct StackLimits
{
    DWORD64 low = 0, high = 0; // both 0: not known, and a walk tells no more than where the thread stands
};
// Where Windows keeps a thread's limits, null if it does not tell. Asked before the thread is stopped: the first call
// looks up a function, and the stopped thread may hold the lock for that.
const NT_TIB *thread_block(HANDLE thread);
// Of a thread that stands still, or of the calling one.
StackLimits stack_limits(const NT_TIB *block);

// The addresses from the innermost call outwards, `most` at most. Gives their count. Allocates nothing.
int walk_stack(CONTEXT context, const StackLimits &stack, DWORD64 *out, int most);

} // namespace bf::app::render

#endif
