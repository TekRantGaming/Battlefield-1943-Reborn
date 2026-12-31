// Platform core, time group (task T-0085): the kernel timers NtCreateTimer, NtSetTimerEx and NtCancelTimer on the
// sync group's object model (port/platform/core/sync). A timer's signal is a dispatcher object of the sync group,
// so a wait on a timer goes through the sync group's dispatcher with every other wait. Nothing here depends on
// ReXGlue. port/app/src/bind_time.cpp maps the guest registers to these functions.
//
// The results are those of SDK 0.12 (xboxkrnl_threading.cpp and timer_object.cpp). README.md, "The timers", says where
// they differ and why.
#pragma once

#include <cstdint>
#include <string>

#include "time_core.h"

namespace bf::platform::time {

using s32 = std::int32_t;

// Timer types of NtCreateTimer (KTIMER types 8 and 9 minus 8).
constexpr u32 kTimerNotification = 0;     // stays signalled until set again, as a manual reset event
constexpr u32 kTimerSynchronization = 1;  // one wait takes the signal, as an auto reset event

// Status codes, the values of ReXGlue's xtypes.h.
constexpr u32 kStatusSuccess = 0x00000000;
constexpr u32 kStatusObjectNameExists = 0x40000000;
constexpr u32 kStatusTimerResumeIgnored = 0x40000025;
constexpr u32 kStatusUnsuccessful = 0xC0000001;
constexpr u32 kStatusInvalidHandle = 0xC0000008;
constexpr u32 kStatusInvalidParameter = 0xC000000D;
constexpr u32 kStatusObjectNameCollision = 0xC0000035;

// What the runtime around us gives. Every member may stay null; the host tests set some of them.
struct TimerHooks {
    // The guest system time (FILETIME). Null: a NativeClock of time_core.
    u64 (*system_time)() = nullptr;
    // The calling guest thread, as a token queue_apc understands (ReXGlue: its XThread). Null: 0.
    u64 (*current_thread)() = nullptr;
    // Queues the user APC routine(arg, time_low, time_high) to thread (ReXGlue: XThread::EnqueueApc).
    void (*queue_apc)(u64 thread, u32 routine, u32 arg, u32 time_low, u32 time_high) = nullptr;
};

TimerHooks &timer_hooks();

// An entry's result. forward: the handle is not a timer's of ours.
struct TimerAnswer {
    u32 status = kStatusSuccess;
    bool forward = false;
};

// Our timers have handles of the sync group's block (0xF4000000 to 0xF4FFFFFC), the only block the sync group's
// wait entries answer. Any other handle is forwarded. README.md, "The handle", says why it is not 0xF7000000.
bool is_our_timer_block(u32 handle);

// NtCreateTimer(handle_ptr, obj_attributes_ptr, timer_type).
TimerAnswer nt_create_timer(const GuestMemory &mem, u32 handle_ptr, u32 attributes_ptr, u32 timer_type);

// NtSetTimerEx(handle, due_time_ptr, routine, mode, routine_arg, resume, period_ms, unknown). The due time is
// negative for a delay in 100 ns units, else an absolute FILETIME of the guest clock. mode (1) and unknown (0) are
// not read, as in ReXGlue.
TimerAnswer nt_set_timer_ex(const GuestMemory &mem, u32 handle, u32 due_time_ptr, u32 routine, u32 mode,
                            u32 routine_arg, u32 resume, u32 period_ms, u32 unknown);

// NtCancelTimer(handle, current_state_ptr). Writes 0 at current_state_ptr whatever the state was.
TimerAnswer nt_cancel_timer(const GuestMemory &mem, u32 handle, u32 current_state_ptr);

// For the entry that closes handles (NtClose belongs to the threads group, T-0037): a timer handle closes here
// first, which stops the timer and gives the sync object back when the last handle goes.
bool is_timer(u32 handle);
TimerAnswer nt_close_timer(u32 handle);

// Counts, for the log and the tests.
struct TimerStats {
    u64 created = 0;
    u64 fired = 0;
    u64 apcs = 0;
    u64 live = 0;
};
TimerStats timer_stats();

}  // namespace bf::platform::time
