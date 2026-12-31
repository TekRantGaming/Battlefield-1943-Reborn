// Platform core, threads group (task T-0109): what SyncHooks::close is.
//
// The timers of the time group (T-0085) have handles in the sync group's block. A timer closes in the time
// group first: that stops it, then gives the sync object back. Closed only in the sync group, an armed timer
// keeps its pointer to the freed object and writes to it when it fires.
//
// port/app/src/bind_threads.cpp sets the hook to this function, and the host tests test the same function.

#pragma once

#include "threads_entries.h"

#include "../sync/sync_entries.h"
#include "../time/timer_core.h"

namespace bf::platform::threads {

// NtClose of a handle of the sync group's block. The status.
inline u32 close_sync_group_handle(u32 handle)
{
    // The close itself says whether the handle is a timer. Asking is_timer first would leave a gap in which
    // another thread could close it.
    const time::TimerAnswer timer = time::nt_close_timer(handle);
    if (!timer.forward)
        return timer.status;
    return sync::nt_close(handle).value;
}

}  // namespace bf::platform::threads
