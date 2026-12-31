// The threads group's fifteen imports (task T-0037) on the host's objects (task T-0166): the kernel state's
// threads of T-0165 and the sync group's handles, through the router of object_router.h.
//
// NtClose and NtDuplicateObject take any handle. Each block of handles goes to its owner: the XAM groups'
// enumerators (0xF2800000 up, NtClose only) to them, the files group's (0xF6000000 up) to the files group, the
// sync group's (timers included) to the sync and time groups, every other one to the kernel state's table.
#include <bf/app/app_host.h>

#include "bind_common.h"
#include "bind_render_load.h"
#include "bind_xam.h"
#include "platform/core/files/files.h"
#include "platform/core/threads/sync_handle_close.h"
#include "platform/core/threads/threads_entries.h"

namespace
{

namespace th = bf::platform::threads;
namespace files = bf::platform::files;
using bf::app::AppHost;

th::Caller caller(PPCContext &ctx, std::uint8_t *base)
{
    th::Caller c;
    c.g.base = base;
    c.pcr = ctx.r13.u32;
    c.lr = static_cast<th::u32>(ctx.lr);
    c.rt = &AppHost::current()->objects();
    return c;
}

void put(PPCContext &ctx, th::u32 value)
{
    ctx.r3.u64 = value;
}

} // namespace

namespace bf::app
{

void bind_threads()
{
    th::sync_hooks().close = th::close_sync_group_handle;
}

} // namespace bf::app

BF_APP_IMPORT(ExCreateThread)
{
    // The first thread that the game makes is made by its main thread.
    static const bool first = [] {
        if (const auto *const thread = bf::loader::start::Thread::current())
            bf::app::render::add_game_thread(thread->name());
        return true;
    }();
    (void)first;
    put(ctx, th::ex_create_thread(caller(ctx, base), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32, ctx.r7.u32,
                                  ctx.r8.u32, ctx.r9.u32));
}

BF_APP_IMPORT(ExTerminateThread)
{
    put(ctx, th::ex_terminate_thread(caller(ctx, base), ctx.r3.u32));
}

BF_APP_IMPORT(NtResumeThread)
{
    put(ctx, th::nt_resume_thread(caller(ctx, base), ctx.r3.u32, ctx.r4.u32));
}

BF_APP_IMPORT(KeResumeThread)
{
    put(ctx, th::ke_resume_thread(caller(ctx, base), ctx.r3.u32));
}

BF_APP_IMPORT(KeSetBasePriorityThread)
{
    put(ctx, th::ke_set_base_priority_thread(caller(ctx, base), ctx.r3.u32, ctx.r4.u32));
}

BF_APP_IMPORT(KeSetAffinityThread)
{
    put(ctx, th::ke_set_affinity_thread(caller(ctx, base), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32));
}

BF_APP_IMPORT(KeDelayExecutionThread)
{
    put(ctx, th::ke_delay_execution_thread(caller(ctx, base), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32));
}

BF_APP_IMPORT(NtYieldExecution)
{
    put(ctx, th::nt_yield_execution(caller(ctx, base)));
}

BF_APP_IMPORT(KeGetCurrentProcessType)
{
    put(ctx, th::ke_get_current_process_type(caller(ctx, base)));
}

BF_APP_IMPORT(ObReferenceObjectByHandle)
{
    put(ctx, th::ob_reference_object_by_handle(caller(ctx, base), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32));
}

BF_APP_IMPORT(ObDereferenceObject)
{
    put(ctx, th::ob_dereference_object(caller(ctx, base), ctx.r3.u32));
}

BF_APP_IMPORT(NtDuplicateObject)
{
    const th::u32 handle = ctx.r3.u32;
    if (files::is_our_handle(handle))
    {
        // The files group's NtDuplicateObject: r4's word gets the new handle, 0xFFFFFFFF on failure.
        th::u32 new_handle = 0;
        const th::u32 status = files::file_system().duplicate(handle, &new_handle, ctx.r5.u32);
        if (ctx.r4.u32)
            caller(ctx, base).g.store32(ctx.r4.u32, new_handle);
        put(ctx, status);
        return;
    }
    put(ctx, th::nt_duplicate_object(caller(ctx, base), handle, ctx.r4.u32, ctx.r5.u32));
}

BF_APP_IMPORT(NtClose)
{
    const th::u32 handle = ctx.r3.u32;
    th::u32 status = 0;
    if (bf::app::close_xam_handle(handle, &status))
    {
        put(ctx, status);
        return;
    }
    if (files::is_our_handle(handle))
    {
        put(ctx, files::file_system().close(handle));
        return;
    }
    put(ctx, th::nt_close(caller(ctx, base), handle));
}

// ReXGlue's stubs: r3 stays as it was, with the same warning.
BF_APP_IMPORT(ObReferenceObject)
{
    (void)th::ob_reference_object(caller(ctx, base), ctx.r3.u32);
}

BF_APP_IMPORT(ObIsTitleObject)
{
    (void)th::ob_is_title_object(caller(ctx, base), ctx.r3.u32);
}
