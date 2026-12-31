// The sync group's imports (task T-0036) on the host (task T-0166). Events, semaphores and mutants made by
// handle are the sync group's own (0xF4000000 up).
//
// What the sync group forwards had ReXGlue's answer. Here: a wait on a thread (by handle, or on its guest block,
// which T-0165 marks as ReXGlue does) waits for the thread's end; a wait on a file handle is the files group's;
// anything else is not answered and logged (not_answered). A wait that mixes a thread or a file with other
// objects is not answered either. docs/app.md lists these.
#include <bf/app/app_host.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

#include <bf/reborn/settings.h>
#include <bf/runtime/dispatch.h>
#include <bf/runtime/log.h>

#include "bind_common.h"
#include "bind_render_load.h"
#include "platform/core/files/files.h"
#include "platform/core/sync/sync_entries.h"
#include "platform/core/threads/threads_entries.h"

REXCVAR_DECLARE(std::uint32_t, job_wait_floor_ms);

namespace
{

namespace sync = bf::platform::sync;
namespace th = bf::platform::threads;
namespace files = bf::platform::files;
namespace start = bf::loader::start;
using bf::app::AppHost;
using bf::runtime::LogLevel;
using sync::i64;
using sync::u32;
using sync::u64;
using sync::u8;

sync::Guest guest(std::uint8_t *base)
{
    sync::Guest g;
    g.base = base;
    return g;
}

sync::Caller caller(PPCContext &ctx, std::uint8_t *base)
{
    sync::Caller c;
    c.g = guest(base);
    c.pcr = ctx.r13.u32;
    c.parker = &sync::host_parker();
    return c;
}

void put(PPCContext &ctx, u32 value)
{
    ctx.r3.u64 = value;
}

void for_each_thread(void (*fn)(u32 kthread, void *ctx), void *context)
{
    AppHost *host = AppHost::current();
    if (!host || !host->kernel())
        return;
    for (start::Object *object : host->kernel()->all_objects())
    {
        if (object->kind() == start::Object::Kind::Thread && static_cast<start::Thread *>(object)->is_guest())
            fn(object->guest_object(), context);
        object->release();
    }
}

void warn(const char *text)
{
    bf::runtime::log_message(LogLevel::warn, "[platform core sync] {}", {text});
}

// The guest's timeout, with SDK 0.12's runtime.job_wait_floor_ms (Reborn's own patch of that SDK). Frostbite's idle
// job threads, "JobManager1" and so on, wait a millisecond at a time and so wake up thousands of times a second for
// nothing. A job that comes wakes them at once whatever the timeout, so a shorter timeout of theirs becomes the floor.
u32 guest_timeout_ms(i64 ticks)
{
    constexpr int kNamedAfter = 16; // short waits
    const u32 ms = sync::timeout_ticks_to_ms(ticks);
    const u32 floor_ms = REXCVAR_GET(job_wait_floor_ms);
    if (ms == 0 || ms >= floor_ms)
        return ms;
    // The game names a thread after it has started it, from another thread. A few waits later the name is there.
    thread_local int short_waits = 0;
    thread_local bool job_thread = false;
    if (!job_thread && ++short_waits > kNamedAfter)
    {
        short_waits = kNamedAfter;
        const start::Thread *thread = start::Thread::current();
        job_thread = thread && thread->name().starts_with("JobManager");
        if (job_thread)
        {
            bf::runtime::write_log(LogLevel::info, "Job thread {:08X}'s waits at least {} ms (runtime.job_wait_floor_ms)",
                                   thread->handle(), floor_ms);
            bf::app::render::add_game_thread(thread->name());
        }
    }
    return job_thread ? floor_ms : ms;
}

// The milliseconds of a guest timeout pointer: 0 is no timeout.
u32 timeout_of(const sync::Guest &g, u32 timeout_ptr)
{
    if (!timeout_ptr)
        return sync::kForever;
    const u64 high = g.load32(timeout_ptr), low = g.load32(timeout_ptr + 4);
    return sync::hooks().timeout_ms(static_cast<i64>(high << 32 | low));
}

// A thread's end: T-0165's Thread::exit signals its block (+4 becomes 1). The wait looks every millisecond,
// where ReXGlue's waits on the host thread's handle. An alertable wait is not ended by an APC (none yet).
u32 wait_thread_block(const sync::Guest &g, u32 kthread, u32 timeout_ms)
{
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    for (;;)
    {
        if (g.load32(kthread + th::kthread::kSignalState) != 0)
            return sync::kStatusSuccess;
        if (timeout_ms != sync::kForever && std::chrono::steady_clock::now() >= until)
            return sync::kStatusTimeout;
        if (timeout_ms == 0)
            return sync::kStatusTimeout;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

// The thread of a handle, held so that its guest block stays while somebody waits on it.
class HeldThread
{
public:
    explicit HeldThread(u32 handle) : found_(AppHost::current()->objects().find(handle, &object_)) {}
    ~HeldThread()
    {
        if (found_)
            AppHost::current()->objects().drop(object_);
    }
    HeldThread(const HeldThread &) = delete;
    HeldThread &operator=(const HeldThread &) = delete;

    // Its guest block, or 0 when the handle names no thread.
    u32 block() const { return found_ && object_.type == th::ObjectType::kThread ? object_.guest : 0; }

private:
    th::Found object_;
    bool found_;
};

// A guest object the sync group forwarded: a thread's block (T-0165 marks it 'REX\0' at +8, and its type is 6).
bool is_thread_block(const sync::Guest &g, u32 object)
{
    return object && g.load8(object) == th::kThreadObjectType;
}

std::atomic<u64> g_thread_waits{0};

void count_thread_wait()
{
    if (g_thread_waits.fetch_add(1) == 0)
        bf::runtime::log_message(LogLevel::info, "[platform core sync] waits on threads are answered by the host", {});
}

} // namespace

namespace bf::app
{

namespace sync = bf::platform::sync; // not bf::sync, the renderer's

void bind_sync(AppHost &host)
{
    sync::Hooks &h = sync::hooks();
    h.timeout_ms = guest_timeout_ms;          // no guest time scale in this layer
    h.wait_enter = nullptr;                   // no title termination yet (docs/loader-start.md)
    h.wait_leave = nullptr;
    h.yield = [] { std::this_thread::yield(); };
    h.deliver_apcs = nullptr; // no APCs yet
    h.warn = warn;
    h.for_each_thread = for_each_thread;
    h.tls_lock = host.kernel()->globals() + start::globals::kTlsLock;
}

void bind_sync_loaded(AppHost &host)
{
    // The executable's TLS header says how many, 1024 without one.
    const bf::loader::LoadedModule *loaded = host.loaded();
    if (loaded && loaded->header.has_tls && loaded->header.tls.slot_count)
        sync::hooks().tls_slot_count = loaded->header.tls.slot_count;
}

} // namespace bf::app

// Critical sections.
BF_APP_IMPORT(RtlInitializeCriticalSection)
{
    sync::rtl_initialize_critical_section(caller(ctx, base), ctx.r3.u32);
}

BF_APP_IMPORT(RtlInitializeCriticalSectionAndSpinCount)
{
    put(ctx, sync::rtl_initialize_critical_section_and_spin_count(caller(ctx, base), ctx.r3.u32, ctx.r4.u32));
}

BF_APP_IMPORT(RtlEnterCriticalSection)
{
    sync::rtl_enter_critical_section(caller(ctx, base), ctx.r3.u32);
}

BF_APP_IMPORT(RtlTryEnterCriticalSection)
{
    put(ctx, sync::rtl_try_enter_critical_section(caller(ctx, base), ctx.r3.u32));
}

BF_APP_IMPORT(RtlLeaveCriticalSection)
{
    sync::rtl_leave_critical_section(caller(ctx, base), ctx.r3.u32);
}

// Spin locks and IRQL.
BF_APP_IMPORT(KfAcquireSpinLock)
{
    put(ctx, sync::kf_acquire_spin_lock(caller(ctx, base), ctx.r3.u32));
}

BF_APP_IMPORT(KfReleaseSpinLock)
{
    sync::kf_release_spin_lock(caller(ctx, base), ctx.r3.u32, ctx.r4.u32);
}

BF_APP_IMPORT(KeAcquireSpinLockAtRaisedIrql)
{
    sync::ke_acquire_spin_lock_at_raised_irql(caller(ctx, base), ctx.r3.u32);
}

BF_APP_IMPORT(KeReleaseSpinLockFromRaisedIrql)
{
    sync::ke_release_spin_lock_from_raised_irql(caller(ctx, base), ctx.r3.u32);
}

BF_APP_IMPORT(KeRaiseIrqlToDpcLevel)
{
    put(ctx, sync::ke_raise_irql_to_dpc_level(caller(ctx, base)));
}

BF_APP_IMPORT(KfLowerIrql)
{
    sync::kf_lower_irql(caller(ctx, base), ctx.r3.u32);
}

BF_APP_IMPORT(KeEnterCriticalRegion)
{
    sync::ke_enter_critical_region(caller(ctx, base));
}

BF_APP_IMPORT(KeLeaveCriticalRegion)
{
    sync::ke_leave_critical_region(caller(ctx, base));
}

// Thread local storage.
BF_APP_IMPORT(KeTlsAlloc)
{
    put(ctx, sync::ke_tls_alloc(caller(ctx, base)));
}

BF_APP_IMPORT(KeTlsFree)
{
    put(ctx, sync::ke_tls_free(caller(ctx, base), ctx.r3.u32));
}

BF_APP_IMPORT(KeTlsGetValue)
{
    put(ctx, sync::ke_tls_get_value(caller(ctx, base), ctx.r3.u32));
}

BF_APP_IMPORT(KeTlsSetValue)
{
    put(ctx, sync::ke_tls_set_value(caller(ctx, base), ctx.r3.u32, ctx.r4.u32));
}

// Guest objects by address.
BF_APP_IMPORT(KeSetEvent)
{
    const sync::Answer a = sync::ke_set_event(caller(ctx, base), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
    if (a.forward)
        bf::app::not_answered("KeSetEvent", ctx, 0, ctx.r3.u32);
    else
        put(ctx, a.value);
}

BF_APP_IMPORT(KeResetEvent)
{
    const sync::Answer a = sync::ke_reset_event(caller(ctx, base), ctx.r3.u32);
    if (a.forward)
        bf::app::not_answered("KeResetEvent", ctx, 0, ctx.r3.u32);
    else
        put(ctx, a.value);
}

BF_APP_IMPORT(KeInitializeSemaphore)
{
    sync::ke_initialize_semaphore(caller(ctx, base), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

BF_APP_IMPORT(KeReleaseSemaphore)
{
    const sync::Answer a =
        sync::ke_release_semaphore(caller(ctx, base), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
    if (a.forward)
        bf::app::not_answered("KeReleaseSemaphore", ctx, 0, ctx.r3.u32);
    else
        put(ctx, a.value);
}

BF_APP_IMPORT(KeWaitForSingleObject)
{
    const sync::Caller c = caller(ctx, base);
    const u32 object = ctx.r3.u32, timeout_ptr = ctx.r7.u32;
    const sync::Answer a = sync::ke_wait_for_single_object(c, object, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                                           timeout_ptr);
    if (!a.forward)
    {
        put(ctx, a.value);
        return;
    }
    if (is_thread_block(c.g, object))
    {
        count_thread_wait();
        put(ctx, wait_thread_block(c.g, object, timeout_of(c.g, timeout_ptr)));
        return;
    }
    bf::app::not_answered("KeWaitForSingleObject", ctx, bf::app::kStatusAbandonedWait0, object);
}

BF_APP_IMPORT(KeWaitForMultipleObjects)
{
    const sync::Answer a = sync::ke_wait_for_multiple_objects(caller(ctx, base), ctx.r3.u32, ctx.r4.u32,
                                                              ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32,
                                                              ctx.r9.u32, ctx.r10.u32);
    if (a.forward)
        bf::app::not_answered("KeWaitForMultipleObjects", ctx, bf::app::kStatusInvalidParameter, ctx.r3.u32);
    else
        put(ctx, a.value);
}

// Objects by handle.
BF_APP_IMPORT(NtCreateEvent)
{
    put(ctx, sync::nt_create_event(caller(ctx, base), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32));
}

BF_APP_IMPORT(NtSetEvent)
{
    const sync::Answer a = sync::nt_set_event(caller(ctx, base), ctx.r3.u32, ctx.r4.u32);
    if (a.forward)
        bf::app::not_answered("NtSetEvent", ctx, bf::app::kStatusInvalidHandle, ctx.r3.u32);
    else
        put(ctx, a.value);
}

BF_APP_IMPORT(NtClearEvent)
{
    const sync::Answer a = sync::nt_clear_event(caller(ctx, base), ctx.r3.u32);
    if (a.forward)
        bf::app::not_answered("NtClearEvent", ctx, bf::app::kStatusInvalidHandle, ctx.r3.u32);
    else
        put(ctx, a.value);
}

BF_APP_IMPORT(NtCreateSemaphore)
{
    put(ctx, sync::nt_create_semaphore(caller(ctx, base), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32));
}

BF_APP_IMPORT(NtReleaseSemaphore)
{
    const sync::Answer a = sync::nt_release_semaphore(caller(ctx, base), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
    if (a.forward)
        bf::app::not_answered("NtReleaseSemaphore", ctx, bf::app::kStatusInvalidHandle, ctx.r3.u32);
    else
        put(ctx, a.value);
}

BF_APP_IMPORT(NtCreateMutant)
{
    put(ctx, sync::nt_create_mutant(caller(ctx, base), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32));
}

BF_APP_IMPORT(NtReleaseMutant)
{
    const sync::Answer a = sync::nt_release_mutant(caller(ctx, base), ctx.r3.u32, ctx.r4.u32);
    if (a.forward)
        bf::app::not_answered("NtReleaseMutant", ctx, bf::app::kStatusInvalidHandle, ctx.r3.u32);
    else
        put(ctx, a.value);
}

BF_APP_IMPORT(NtWaitForSingleObjectEx)
{
    const sync::Caller c = caller(ctx, base);
    const u32 handle = ctx.r3.u32, timeout_ptr = ctx.r6.u32;
    if (files::is_our_handle(handle))
    {
        // The files group's wait: a file's event, set by every read and write.
        i64 timeout = 0;
        const i64 *pointer = nullptr;
        if (timeout_ptr)
        {
            timeout = static_cast<i64>(u64(c.g.load32(timeout_ptr)) << 32 | c.g.load32(timeout_ptr + 4));
            pointer = &timeout;
        }
        put(ctx, files::file_system().wait(handle, pointer));
        return;
    }
    const sync::Answer a = sync::nt_wait_for_single_object_ex(c, handle, ctx.r4.u32, ctx.r5.u32, timeout_ptr);
    if (!a.forward)
    {
        put(ctx, a.value);
        return;
    }
    if (const HeldThread thread(handle); thread.block())
    {
        count_thread_wait();
        put(ctx, wait_thread_block(c.g, thread.block(), timeout_of(c.g, timeout_ptr)));
        return;
    }
    bf::app::not_answered("NtWaitForSingleObjectEx", ctx, bf::app::kStatusInvalidHandle, handle);
}

BF_APP_IMPORT(NtWaitForMultipleObjectsEx)
{
    const sync::Answer a = sync::nt_wait_for_multiple_objects_ex(caller(ctx, base), ctx.r3.u32, ctx.r4.u32,
                                                                 ctx.r5.u32, ctx.r6.u32, ctx.r7.u32, ctx.r8.u32);
    if (a.forward)
        bf::app::not_answered("NtWaitForMultipleObjectsEx", ctx, bf::app::kStatusInvalidParameter, ctx.r3.u32);
    else
        put(ctx, a.value);
}
