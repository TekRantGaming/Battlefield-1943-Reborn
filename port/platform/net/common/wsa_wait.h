// WSAWaitForMultipleEvents(count, events, wait_all, timeout ms, alertable): the arguments of the kernel wait it
// makes, and its result, as Reborn 0.4.8 answers it (`socket_fixes.cpp`).
//
// ReXGlue's own version hands wait_all to the kernel wait as its wait type, where 0 means "all", passes the
// millisecond timeout as kernel ticks, and always returns 0. DirtySock's socket thread waits for "any" of its
// events with no timeout while it holds a lock, so with "all" it never woke and the main thread blocked
// (Reborn runs qm3, stk1, ev1). Reborn's answer: wait type 1 ("any") unless wait_all, the timeout as relative
// 100 ns ticks, and the kernel's status as the WSA result. The wait itself is the sync group's
// NtWaitForMultipleObjectsEx; this file only computes what goes in and what comes out.
#pragma once

#include <cstdint>

namespace bf::net {

namespace wait_status {
constexpr uint32_t alerted = 0x101;  // X_STATUS_ALERTED
constexpr uint32_t timeout = 0x102;  // WSA_WAIT_TIMEOUT
constexpr uint32_t user_apc = 0xC0;  // WSA_WAIT_IO_COMPLETION
}  // namespace wait_status

constexpr uint32_t wsa_infinite = 0xFFFFFFFFu;
constexpr uint32_t wsa_maximum_wait_events = 64;

struct WsaWaitPlan {
    bool invalid = false;     // set last error 87 and return -1 without waiting
    uint32_t wait_type = 1;   // 0 all, 1 any, as NtWaitForMultipleObjectsEx takes it
    uint32_t wait_mode = 1;   // the processor mode argument Reborn passes (1, user mode)
    bool has_timeout = false; // false: wait with no timeout (a null timeout pointer)
    uint64_t ticks = 0;       // the timeout, negative 100 ns ticks (relative), as a 64 bit pattern
};

WsaWaitPlan plan_wsa_wait(uint32_t count, uint32_t events, uint32_t wait_all, uint32_t timeout_ms);

// Wait again after this status? Reborn repeats a wait that was alerted when the caller did not ask to be.
inline bool wsa_wait_again(uint32_t status, uint32_t alertable)
{
    return status == wait_status::alerted && !alertable;
}

struct WsaWaitResult {
    uint32_t r3 = 0;
    bool set_error = false;  // set the last error to the DOS error of `status` (RtlNtStatusToDosError)
};

// The import's result for the kernel's final status.
WsaWaitResult wsa_wait_result(uint32_t status, uint32_t count);

}  // namespace bf::net
