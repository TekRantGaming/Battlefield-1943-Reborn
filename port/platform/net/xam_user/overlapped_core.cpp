// Platform net, XAM users group (task T-0102): the completion of an overlapped call. overlapped_core.h.
#include "overlapped_core.h"

#include "common/guest.h"

namespace bf::net::xam_user {

namespace {

namespace ol = overlapped_layout;

void store(const CompletionMemory &m, uint32_t address, uint32_t value)
{
    bf::net::store_be32(m.at(address), 0, value);
}

uint32_t load(const CompletionMemory &m, uint32_t address)
{
    return bf::net::load_be32(m.at(address), 0);
}

}  // namespace

void complete_overlapped_now(const CompletionMemory &m, CompletionRuntime &rt, const Completion &c)
{
    if (!c.overlapped)
        return;  // the binding's own test, as before: ReXGlue is never called without one
    const uint32_t o = c.overlapped;
    // CompleteOverlappedImmediateEx.
    store(m, o + ol::context, rt.current_thread_handle());
    // CompleteOverlappedEx: the result last, as SDK 0.12 has it, so a thread that polls it never reads an old length.
    store(m, o + ol::extended_error, c.extended_error);
    store(m, o + ol::length, c.length);
    bf::net::publish_be32(m.at(o + ol::result), 0, c.result);
    if (const uint32_t event = load(m, o + ol::event))
        rt.set_event(event);
    if (const uint32_t routine = load(m, o + ol::completion_routine))
        rt.queue_apc(load(m, o + ol::context), routine, c.result, c.length, o);
}

}  // namespace bf::net::xam_user
