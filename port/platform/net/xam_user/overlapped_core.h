// Platform net, XAM users group (task T-0102): the completion of an overlapped call as our own code. No ReXGlue.
//
// ReXGlue's KernelState::CompleteOverlappedImmediateEx and CompleteOverlappedEx (src/system/kernel_state.cpp of
// the SDK copy), in its order: the calling thread's handle into the context word, the result, the extended error,
// the length, then the event of the overlapped is set, then the completion routine is queued as an APC to the
// thread of the context word. The words are those of ReXGlue's xio.h: result +0x0, length +0x4, context +0x8,
// event +0xC, completion routine +0x10, extended error +0x18.
//
// What stays with a runtime: the handle of the calling thread, the event behind a handle (the sync group's for a
// handle of its block, else ReXGlue's) and the APC queue of a thread (ReXGlue's XThread: no group of ours has one
// yet, docs/platform-net.md design rule 6).
#pragma once

#include <cstdint>

#include "xam_user_core.h"

namespace bf::net::xam_user {

namespace overlapped_layout {
constexpr uint32_t result = 0x0;
constexpr uint32_t length = 0x4;
constexpr uint32_t context = 0x8;
constexpr uint32_t event = 0xC;
constexpr uint32_t completion_routine = 0x10;
constexpr uint32_t extended_error = 0x18;
}  // namespace overlapped_layout

// Guest memory: the host address is base plus the address.
struct CompletionMemory {
    uint8_t *base = nullptr;
    uint8_t *at(uint32_t address) const { return base + address; }
};

struct CompletionRuntime {
    virtual ~CompletionRuntime() = default;
    virtual uint32_t current_thread_handle() = 0;  // XThread::GetCurrentThreadHandle
    // Sets the event behind `handle` when it names an event; nothing else.
    virtual void set_event(uint32_t handle) = 0;
    // Queues the routine as an APC to the thread behind `thread_handle` when it names a thread; nothing else.
    virtual void queue_apc(uint32_t thread_handle, uint32_t routine, uint32_t result, uint32_t length,
                           uint32_t overlapped) = 0;
};

// CompleteOverlappedImmediateEx(c.overlapped, c.result, c.extended_error, c.length). Nothing for overlapped 0.
void complete_overlapped_now(const CompletionMemory &m, CompletionRuntime &rt, const Completion &c);

}  // namespace bf::net::xam_user
