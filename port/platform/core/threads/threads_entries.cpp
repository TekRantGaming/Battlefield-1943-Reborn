// Platform core, threads group (task T-0037): the entries. Each one gives what ReXGlue's entry of the same name
// gives today; where it differs, the comment says so. README.md lists the oddities kept on purpose.

#include "threads_entries.h"

#include <cstdio>

#include "../../../renderer/sync/src/stood.h"
#include "../../../renderer/sync/src/timeline.h"

namespace bf::platform::threads {

namespace {

u64 load64(const Guest &g, u32 addr) { return (u64(g.load32(addr)) << 32) | g.load32(addr + 4); }

// A Found that is dropped when it leaves the scope.
struct Held {
    Runtime *rt;
    Found f;
    bool ok = false;
    explicit Held(Runtime *r) : rt(r) {}
    ~Held()
    {
        if (ok)
            rt->drop(f);
    }
    Held(const Held &) = delete;
    Held &operator=(const Held &) = delete;
};

template <typename... A>
void say(Runtime *rt, bool warning, const char *format, A... args)
{
    char text[256];
    std::snprintf(text, sizeof(text), format, args...);
    if (warning)
        rt->warn(text);
    else
        rt->info(text);
}

}  // namespace

SyncHooks &sync_hooks()
{
    static SyncHooks h;
    return h;
}

HostPriority priority_level(i32 increment)
{
    if (increment > 0x22)
        return HostPriority::kHighest;
    if (increment > 0x11)
        return HostPriority::kAboveNormal;
    if (increment < -0x22)
        return HostPriority::kLowest;
    if (increment < -0x11)
        return HostPriority::kBelowNormal;
    return HostPriority::kNormal;
}

u32 ex_create_thread(const Caller &c, u32 handle_ptr, u32 stack_size, u32 thread_id_ptr, u32 xapi_startup,
                     u32 start_address, u32 start_context, u32 creation_flags)
{
    Runtime *rt = c.rt;
    CreateParams p;
    p.process = rt->title_process();
    if (creation_flags & kCreateSystemThread) {
        rt->warn("[ExCreateThread] Guest is creating a system thread!");
        p.process = rt->system_process();
    }
    u32 actual = stack_size;
    if (actual == 0)
        actual = rt->default_stack_size();
    // ReXGlue's comment says 16 KB pages; the code rounds up to 4 KB with 16 KB at least. Kept.
    actual = (actual + 0xFFF) & 0xFFFFF000u;
    if (actual < 0x4000)
        actual = 0x4000;
    p.stack_size = actual;
    p.xapi_startup = xapi_startup;
    p.start_address = start_address;
    p.start_context = start_context;
    p.creation_flags = creation_flags;

    u32 handle = 0, object = 0, id = 0;
    const u32 result = rt->create_thread(p, &handle, &object, &id);
    if (result & 0x80000000u)
        return result;  // nothing written, as ReXGlue
    if (handle_ptr)
        c.g.store32(handle_ptr, (creation_flags & kCreateReturnObject) ? object : handle);
    if (thread_id_ptr)
        c.g.store32(thread_id_ptr, id);
    return result;
}

u32 ex_terminate_thread(const Caller &c, u32 exit_code) { return c.rt->exit_current_thread(exit_code); }

u32 nt_resume_thread(const Caller &c, u32 handle, u32 suspend_count_ptr)
{
    u32 result = kStatusInvalidHandle;
    u32 count = 0;
    Held t(c.rt);
    t.ok = c.rt->find_thread_by_handle(handle, &t.f);
    if (t.ok)
        result = c.rt->resume_thread(t.f, &count);
    else
        say(c.rt, true, "[NtResumeThread] handle=%08X NOT FOUND", handle);
    if (suspend_count_ptr)
        c.g.store32(suspend_count_ptr, count);
    return result;
}

namespace {

// XObject::GetNativeObject<XThread>: ReXGlue casts whatever it finds; we take threads only.
bool find_thread(const Caller &c, u32 thread, Held &out)
{
    out.ok = c.rt->find_by_guest(thread, &out.f);
    if (out.ok && out.f.type != ObjectType::kThread) {
        c.rt->drop(out.f);
        out.ok = false;
    }
    return out.ok;
}

}  // namespace

u32 ke_resume_thread(const Caller &c, u32 thread)
{
    Held t(c.rt);
    if (!find_thread(c, thread, t)) {
        say(c.rt, true, "[KeResumeThread] ptr=%08X NOT FOUND", thread);
        return kStatusInvalidHandle;
    }
    return c.rt->resume_thread(t.f, nullptr);
}

u32 ke_set_base_priority_thread(const Caller &c, u32 thread, u32 increment)
{
    i32 previous = 0;
    Held t(c.rt);
    if (find_thread(c, thread, t)) {
        // The previous value is the host thread's priority class, not the guest increment (QueryPriority).
        previous = c.rt->host_priority(t.f);
        const i32 inc = i32(increment);
        c.g.store8(t.f.guest + kthread::kPriority, u8(inc < 0 ? 0 : inc > 31 ? 31 : inc));
        c.rt->set_priority(t.f, inc, priority_level(inc));
    }
    return u32(previous);
}

u32 ke_set_affinity_thread(const Caller &c, u32 thread, u32 affinity, u32 previous_affinity_ptr)
{
    // The previous affinity goes out through the pointer, and only when the new one is taken.
    if (!affinity)
        return kStatusInvalidParameter;
    Held t(c.rt);
    if (!find_thread(c, thread, t)) {
        say(c.rt, true, "KeSetAffinityThread: invalid thread handle ptr=%#x", thread);
        return kStatusInvalidHandle;
    }
    const u8 cpu = cpu_of_affinity(affinity);
    if (cpu == kNoCpu)
        return kStatusInvalidParameter;
    const u8 previous = c.g.load8(t.f.guest + kthread::kCurrentCpu);
    c.g.store8(t.f.guest + kthread::kCurrentCpu, cpu);
    if (const u32 thread_pcr = c.rt->thread_pcr(t.f))
        c.g.store8(thread_pcr + pcr::kCurrentCpu, cpu);
    c.rt->set_host_affinity(t.f, cpu);
    if (previous_affinity_ptr)
        c.g.store32(previous_affinity_ptr, u32(1) << (previous & 31));
    return kStatusSuccess;
}

u64 delay_us_from_ticks(Runtime *rt, i64 ticks)
{
    constexpr u64 kLongestUs = 0xFFFFFFFEull * 1000;
    constexpr u64 kLargest = 0x7FFFFFFFFFFFFFFFull;
    // Relative time: the negated count, at most the largest signed value, so the smallest one no longer wraps.
    // An absolute (positive) time waits until that guest time in SDK 0.12. The game never passes one (its only
    // caller, SleepEx at 0x827E43E8, passes 0, a negative count or 0x8000000000000000), so it stays 0 here.
    u64 remaining = ticks < 0 ? u64(0) - u64(ticks) : 0;
    if (remaining > kLargest)
        remaining = kLargest;
    // Scaled as a negative file time, then microseconds rounded up.
    const u64 scaled = u64(0) - u64(rt->scale_relative_ticks(-i64(remaining)));
    const u64 us = scaled / 10 + (scaled % 10 != 0 ? 1 : 0);
    return us < kLongestUs ? us : kLongestUs;
}

u32 ke_delay_execution_thread(const Caller &c, u32 processor_mode, u32 alertable, u32 interval_ptr)
{
    (void)processor_mode;
    Runtime *rt = c.rt;
    // SDK 0.12: a user APC already queued ends an alertable delay at once, delivered first, with no sleep.
    if (alertable && rt->has_pending_user_apcs()) {
        rt->deliver_apcs();
        return kStatusUserApc;
    }
    // The interval is read without a check of the pointer, as ReXGlue does.
    const u64 us = delay_us_from_ticks(rt, i64(load64(c.g, interval_ptr)));
    rt->check_title_termination();
    const bf::sync::TimelineSpan told{bf::sync::Moment::kSleep};
    const bf::sync::StandsFor stands{bf::sync::StoodFor::kSleep};
    u32 result = kStatusSuccess;
    if (alertable) {
        const bool alerted = rt->alertable_sleep_for_us(us);
        rt->check_title_termination();
        result = alerted ? kStatusUserApc : kStatusSuccess;
    } else {
        if (us == 0) {
            // The guest increment against the host class constant, as KernelThread::Delay compares them.
            if (rt->current_priority_increment() <= rt->below_normal_value())
                rt->sleep_us(100);
            else
                rt->yield();
        } else {
            // SDK 0.12 yields once before it sleeps.
            rt->yield();
            rt->sleep_for_us(us);
        }
        rt->check_title_termination();
    }
    if (alertable && result == kStatusUserApc)
        rt->deliver_apcs();
    return result;
}

u32 nt_yield_execution(const Caller &c)
{
    c.rt->yield();
    return kStatusSuccess;
}

u32 ke_get_current_process_type(const Caller &c)
{
    if (c.g.load32(c.pcr + pcr::kDpcActive))
        return c.g.load8(c.pcr + pcr::kProcessTypeInDpc);
    const u32 thread = c.g.load32(c.pcr + pcr::kCurrentThread);
    return c.g.load8(thread + kthread::kProcessType);
}

u32 ob_reference_object_by_handle(const Caller &c, u32 handle, u32 object_type_ptr, u32 out_object_ptr)
{
    // A handle of the sync group is not in the runtime's table, so it is not found: ReXGlue's answer today.
    Held o(c.rt);
    o.ok = c.rt->find(handle, &o.f);
    if (!o.ok)
        return kStatusInvalidHandle;
    if (object_type_ptr) {
        const u32 expected = c.rt->type_object(o.f.type);
        if (expected && object_type_ptr != expected)
            return kStatusObjectTypeMismatch;
    }
    // The caller takes the reference; ObDereferenceObject gives it back.
    c.rt->retain_handle(o.f);
    if (out_object_ptr)
        c.g.store32(out_object_ptr, o.f.guest);
    return kStatusSuccess;
}

u32 ob_dereference_object(const Caller &c, u32 object)
{
    // Reborn's version (bf/src/kernel_fixes.cpp): the release happens only when the object found owns that
    // guest pointer and its first handle still names it.
    if (object == kDummyObject || !object)
        return 0;
    // A guest object of the sync group (its mark in wait_list_flink) is ours and holds no reference. ReXGlue's
    // GetNativeObject would make a native object for it and mark the header as its own.
    if (c.g.load32(object + sync::header::kWaitListFlink) == sync::kOurSignature)
        return 0;
    Held o(c.rt);
    o.ok = c.rt->find_by_guest(object, &o.f);
    if (!o.ok)
        return 0;
    const u32 handle = c.rt->first_handle(o.f);
    if (c.rt->handle_trace())
        say(c.rt, false, "BF HANDLE ObDereferenceObject %08X type %u handle %08X (lr %08X)", object,
            unsigned(o.f.raw_type), handle, c.lr);
    if (o.f.guest != object) {
        static int stale = 0;
        if (stale++ < 20)
            say(c.rt, true,
                "BF kernel: ObDereferenceObject(%08X) skipped, the struct's handle %08X now names an object "
                "of type %u", object, handle, unsigned(o.f.raw_type));
        return 0;
    }
    if (!handle)
        return 0;
    bool same = false;
    {
        Held current(c.rt);
        current.ok = c.rt->find(handle, &current.f);
        same = current.ok && current.f.token == o.f.token;
        if (!same) {
            static int logged = 0;
            if (logged++ < 20)
                say(c.rt, true, "BF kernel: ObDereferenceObject(%08X) skipped, its handle %08X now names %s",
                    object, handle, current.ok ? "another object" : "nothing");
        }
    }
    if (same)
        c.rt->release_handle_of(o.f);
    return 0;
}

u32 nt_duplicate_object(const Caller &c, u32 handle, u32 new_handle_ptr, u32 options)
{
    // new_handle_ptr may be 0 to only close the handle. options 1 is DUPLICATE_CLOSE_SOURCE, which closes the
    // source whatever the result.
    if (is_sync_handle(handle) && sync_hooks().close) {
        // Without a place for the new handle nobody could close it, so none is made.
        const bool known = sync::dispatcher().lookup_handle(handle) != nullptr;
        const u32 copy = known && new_handle_ptr ? sync::dispatcher().duplicate_handle(handle) : 0;
        if (new_handle_ptr)
            c.g.store32(new_handle_ptr, copy ? copy : kInvalidHandleValue);
        if (options == 1)
            sync_hooks().close(handle);
        return known && (copy || !new_handle_ptr) ? kStatusSuccess : kStatusInvalidHandle;
    }
    u32 new_handle = kInvalidHandleValue;
    const u32 result = c.rt->duplicate_handle(handle, &new_handle);
    if (new_handle_ptr)
        c.g.store32(new_handle_ptr, new_handle);
    if (options == 1)
        c.rt->remove_handle(handle);
    return result;
}

u32 nt_close(const Caller &c, u32 handle)
{
    if (is_sync_handle(handle) && sync_hooks().close)
        return sync_hooks().close(handle);
    return c.rt->release_handle(handle);
}

u32 ob_reference_object(const Caller &c, u32 r3)
{
    c.rt->warn("__imp__ObReferenceObject STUB");
    return r3;
}

u32 ob_is_title_object(const Caller &c, u32 r3)
{
    c.rt->warn("__imp__ObIsTitleObject STUB");
    return r3;
}

}  // namespace bf::platform::threads
