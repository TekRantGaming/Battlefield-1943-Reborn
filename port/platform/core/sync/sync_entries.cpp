// Platform core, sync group (task T-0036): the kernel entries. See sync_entries.h and README.md.

#include "sync_entries.h"

#include <bit>
#include <chrono>
#include <cstring>
#include <thread>

namespace bf::platform::sync {

Hooks &hooks()
{
    static Hooks h;
    return h;
}

namespace {

void warn(const char *text)
{
    if (hooks().warn)
        hooks().warn(text);
}

void yield_now()
{
    if (hooks().yield)
        hooks().yield();
    else
        std::this_thread::yield();
}

constexpr unsigned kEvents = 1u << kTypeEventNotification | 1u << kTypeEventSynchronization;
constexpr unsigned kSemaphores = 1u << kTypeSemaphore;
constexpr unsigned kWaitable = kEvents | kSemaphores;

// The object of a guest header, as XObject::GetNativeObject finds or makes it. Sets foreign and returns null
// when it is unmarked and its type is not in allowed.
Object *resolve(const Caller &c, u32 addr, unsigned allowed, bool *foreign)
{
    *foreign = false;
    if (c.g.load32(addr + header::kWaitListFlink) == kOurSignature) {
        if (Object *o = dispatcher().find_guest(c.g, addr))
            return o;
    }
    const u8 type = c.g.load8(addr + header::kType);
    if (type >= 32 || !(allowed & (1u << type))) {
        *foreign = true;
        return nullptr;
    }
    return dispatcher().adopt_guest(c.g, addr, type);
}

u32 read_timeout(const Caller &c, u32 timeout_ptr)
{
    if (!timeout_ptr)
        return kForever;
    const u64 ticks = (u64(c.g.load32(timeout_ptr)) << 32) | c.g.load32(timeout_ptr + 4);
    return hooks().timeout_ms(i64(ticks));
}

// The steps of XObject::Wait and XObject::WaitMultiple around the host wait, and of the entries after it.
u32 do_wait(const Caller &c, Object *const *objects, u32 count, bool wait_all, u32 timeout_ms, bool alertable)
{
    if (hooks().wait_enter)
        hooks().wait_enter();
    const u32 status = dispatcher().wait(c.thread(), c.parker, objects, count, wait_all, timeout_ms, alertable);
    if (hooks().wait_leave)
        hooks().wait_leave();
    if (status == kStatusTimeout)
        yield_now();
    if (alertable && status == kStatusUserApc && hooks().deliver_apcs)
        hooks().deliver_apcs();
    return status;
}

std::string read_name(const Guest &g, u32 attributes)
{
    // X_OBJECT_ATTRIBUTES.name_ptr at 4 points to an X_ANSI_STRING: u16 length, u16 maximum, be32 buffer.
    if (!attributes)
        return {};
    const u32 name_ptr = g.load32(attributes + 4);
    if (!name_ptr)
        return {};
    const u16 length = g.load16(name_ptr);
    if (!length)
        return {};
    return std::string(reinterpret_cast<const char *>(g.ptr(g.load32(name_ptr + 4))), length);
}

// What a create call answers when an object has the name already (SDK 0.12): with OBJ_OPENIF a new handle to it, when it
// is of the same kind; else no handle and an error. False when no object has the name.
bool open_existing(const Caller &c, u32 handle_ptr, u32 attributes, const std::string &name, Kind kind, u32 *status)
{
    if (name.empty())
        return false;
    Kind found = kind;
    const u32 h = dispatcher().open_named(name, &found);
    if (!h)
        return false;
    const bool open_if = (c.g.load32(attributes + 8) & kObjectOpenIf) != 0;
    const bool opened = open_if && found == kind;
    if (!opened || !handle_ptr)
        dispatcher().close_handle(h);
    if (handle_ptr)
        c.g.store32(handle_ptr, opened ? h : 0);
    *status = opened ? kStatusObjectNameExists : open_if ? kStatusObjectTypeMismatch : kStatusObjectNameCollision;
    return true;
}

i32 load_host_i32(const Guest &g, u32 addr)
{
    i32 v;
    std::memcpy(&v, g.ptr(addr), 4);
    return v;
}

void store_host_i32(const Guest &g, u32 addr, i32 v) { std::memcpy(g.ptr(addr), &v, 4); }

// A thread that waits for a section first looks for the permit about as long as going to sleep and waking up costs. SDK
// 0.12 measures that at its start and finds 3 to 4 microseconds on this project's PC.
std::chrono::nanoseconds section_spin()
{
    static const std::chrono::nanoseconds spin{std::thread::hardware_concurrency() > 1 ? 4000 : 0};
    return spin;
}

// The owner that leaves a section with waiters puts a permit into its signal state. Who takes it is the next owner.
bool take_permit(const Guest &g, u32 cs)
{
    u32 *const word = g.raw32(cs + header::kSignalState);
    const u32 permit = byte_swap(1);
    return atomic_load_raw(word) == permit && atomic_cas_raw(word, permit, 0);
}

// For a thread the lock count already names as a waiter. The section's event only wakes: somebody who still looks may
// have taken the permit first, and then the sleeper goes back to sleep.
void wait_for_permit(const Caller &c, u32 cs)
{
    const bf::sync::StandsFor stands{bf::sync::StoodFor::kSection};
    using clock = std::chrono::steady_clock;
    for (;;) {
        const auto end = clock::now() + section_spin();
        do {
            if (take_permit(c.g, cs))
                return;
        } while (clock::now() < end);
        bool foreign = false;
        if (Object *o = resolve(c, cs, kWaitable, &foreign)) {
            do_wait(c, &o, 1, false, kForever, false);
        } else {
            warn("RtlEnterCriticalSection: the critical section header has no wait object type");
            yield_now();
        }
    }
}

bool tls_set(const Guest &g, u32 kthread, u32 slot, u32 value)
{
    if (slot >= hooks().tls_slot_count)
        return false;
    g.store32(g.load32(kthread + kThreadTlsAddress) + slot * 4, value);
    return true;
}

}  // namespace

// Critical sections.

void rtl_initialize_critical_section(const Caller &c, u32 cs)
{
    c.g.store8(cs + header::kType, kTypeEventSynchronization);
    c.g.store8(cs + header::kAbsolute, 0);
    c.g.store32(cs + header::kSignalState, 0);
    c.g.store32(cs + cs::kLockCount, 0xFFFFFFFF);
    c.g.store32(cs + cs::kRecursionCount, 0);
    c.g.store32(cs + cs::kOwningThread, 0);
}

u32 rtl_initialize_critical_section_and_spin_count(const Caller &c, u32 cs, u32 spin_count)
{
    u32 spin_count_div_256 = (spin_count + 255) >> 8;
    if (spin_count_div_256 > 255)
        spin_count_div_256 = 255;
    c.g.store8(cs + header::kType, kTypeEventSynchronization);
    c.g.store8(cs + header::kAbsolute, u8(spin_count_div_256));
    c.g.store32(cs + header::kSignalState, 0);
    c.g.store32(cs + cs::kLockCount, 0xFFFFFFFF);
    c.g.store32(cs + cs::kRecursionCount, 0);
    c.g.store32(cs + cs::kOwningThread, 0);
    return kStatusSuccess;
}

void rtl_enter_critical_section(const Caller &c, u32 cs)
{
    const u32 cur_thread = c.thread();
    u32 spin_count = u32(c.g.load8(cs + header::kAbsolute)) * 256;

    if (c.g.load32(cs + cs::kOwningThread) == cur_thread) {
        atomic_inc_be(c.g, cs + cs::kLockCount);
        c.g.store32(cs + cs::kRecursionCount, c.g.load32(cs + cs::kRecursionCount) + 1);
        return;
    }

    // Only while the section has an owner and no waiter: once threads wait, this one waits too.
    bool spinning = spin_count != 0;
    while (spinning) {
        if (atomic_cas_be(c.g, cs + cs::kLockCount, 0xFFFFFFFF, 0)) {
            c.g.store32(cs + cs::kOwningThread, cur_thread);
            c.g.store32(cs + cs::kRecursionCount, 1);
            return;
        }
        for (;;) {
            const i32 count = i32(byte_swap(atomic_load_raw(c.g.raw32(cs + cs::kLockCount))));
            if (count == -1) {
                spinning = --spin_count != 0;
                break;
            }
            if (count > 0 || --spin_count == 0) {
                spinning = false;
                break;
            }
        }
    }

    if (atomic_inc_be(c.g, cs + cs::kLockCount) != 0)
        wait_for_permit(c, cs);

    c.g.store32(cs + cs::kOwningThread, cur_thread);
    c.g.store32(cs + cs::kRecursionCount, 1);
}

u32 rtl_try_enter_critical_section(const Caller &c, u32 cs)
{
    const u32 thread = c.thread();
    if (atomic_cas_be(c.g, cs + cs::kLockCount, 0xFFFFFFFF, 0)) {
        c.g.store32(cs + cs::kOwningThread, thread);
        c.g.store32(cs + cs::kRecursionCount, 1);
        return 1;
    }
    if (c.g.load32(cs + cs::kOwningThread) == thread) {
        atomic_inc_be(c.g, cs + cs::kLockCount);
        c.g.store32(cs + cs::kRecursionCount, c.g.load32(cs + cs::kRecursionCount) + 1);
        return 1;
    }
    return 0;
}

void rtl_leave_critical_section(const Caller &c, u32 cs)
{
    const u32 recursion = c.g.load32(cs + cs::kRecursionCount) - 1;
    c.g.store32(cs + cs::kRecursionCount, recursion);
    if (recursion != 0) {
        atomic_dec_be(c.g, cs + cs::kLockCount);
        return;
    }

    c.g.store32(cs + cs::kOwningThread, 0);
    if (atomic_dec_be(c.g, cs + cs::kLockCount) != -1) {
        // Waiters: a permit for one, and a wake for who sleeps.
        atomic_store_raw_release(c.g.raw32(cs + header::kSignalState), byte_swap(1));
        bool foreign = false;
        Object *o = resolve(c, cs, kEvents, &foreign);
        if (o)
            dispatcher().event_set(o);
        else
            warn("RtlLeaveCriticalSection: the critical section header is not an event");
    }
}

// Spin locks and IRQL.

u32 ke_raise_irql_to_dpc_level(const Caller &c)
{
    const u8 old_irql = c.g.load8(c.pcr + kPcrCurrentIrql);
    c.g.store8(c.pcr + kPcrCurrentIrql, kIrqlDispatch);
    return old_irql;
}

void kf_lower_irql(const Caller &c, u32 irql) { c.g.store8(c.pcr + kPcrCurrentIrql, u8(irql)); }

namespace {

u32 acquire_spin_lock(const Caller &c, u32 lock, bool change_irql)
{
    const u32 old_irql = change_irql ? ke_raise_irql_to_dpc_level(c) : 0;
    while (!atomic_cas_be(c.g, lock, 0, c.pcr))
        yield_now();
    return old_irql;
}

void release_spin_lock(const Caller &c, u32 lock, u32 old_irql, bool change_irql)
{
    atomic_store_raw_release(c.g.raw32(lock), 0);
    if (change_irql && old_irql < kIrqlDispatch)
        kf_lower_irql(c, old_irql);
}

}  // namespace

u32 kf_acquire_spin_lock(const Caller &c, u32 lock) { return acquire_spin_lock(c, lock, true); }

void kf_release_spin_lock(const Caller &c, u32 lock, u32 old_irql) { release_spin_lock(c, lock, old_irql, true); }

void ke_acquire_spin_lock_at_raised_irql(const Caller &c, u32 lock) { acquire_spin_lock(c, lock, false); }

void ke_release_spin_lock_from_raised_irql(const Caller &c, u32 lock) { release_spin_lock(c, lock, 0, false); }

void ke_enter_critical_region(const Caller &c)
{
    const u32 kthread = c.thread();
    store_host_i32(c.g, kthread + kThreadApcDisableCount, load_host_i32(c.g, kthread + kThreadApcDisableCount) - 1);
}

void ke_leave_critical_region(const Caller &c)
{
    // ReXGlue does not deliver APCs here when the count comes back to 0, on purpose (xthread.cpp).
    const u32 kthread = c.thread();
    store_host_i32(c.g, kthread + kThreadApcDisableCount, load_host_i32(c.g, kthread + kThreadApcDisableCount) + 1);
}

// Thread local storage (KernelState::AllocateTLS and FreeTLS, XThread::GetTLSValue and SetTLSValue).

u32 ke_tls_alloc(const Caller &c)
{
    const u32 lock = hooks().tls_lock;
    const u32 old_irql = kf_acquire_spin_lock(c, lock);
    const u32 thread = c.thread();
    const u32 process = thread ? c.g.load32(thread + kThreadProcess) : 0;
    u32 result = kTlsOutOfIndexes;
    if (process) {
        for (u32 index = 0; index < 8; ++index) {
            const u32 addr = process + kProcessTlsSlotBitmap + index * 4;
            const u32 bitmap = c.g.load32(addr);
            const u32 leading_zeros = u32(std::countl_zero(bitmap));
            if (leading_zeros == 32)
                continue;
            const u32 slot = index * 32 + leading_zeros;
            c.g.store32(addr, bitmap & ~(1u << (31 - leading_zeros)));
            result = slot;
            break;
        }
    }
    kf_release_spin_lock(c, lock, old_irql);
    if (result != kTlsOutOfIndexes)
        tls_set(c.g, thread, result, 0);
    return result;
}

u32 ke_tls_free(const Caller &c, u32 slot)
{
    if (slot == kTlsOutOfIndexes)
        return 0;
    if (slot >= 256) {
        warn("KeTlsFree: invalid TLS slot");
        return 1;
    }
    const u32 thread = c.thread();
    const u32 process = thread ? c.g.load32(thread + kThreadProcess) : 0;
    if (!process)
        return 1;

    const u32 lock = hooks().tls_lock;
    const u32 old_irql = kf_acquire_spin_lock(c, lock);
    const u32 addr = process + kProcessTlsSlotBitmap + (slot / 32) * 4;
    const u32 mask = 1u << (31 - slot % 32);
    const u32 bitmap = c.g.load32(addr);
    if (bitmap & mask) {
        warn("KeTlsFree: TLS slot already free");
        kf_release_spin_lock(c, lock, old_irql);
        return 1;
    }
    // Clear the slot in every guest thread of the same process.
    struct Ctx {
        const Guest *g;
        u32 process;
        u32 slot;
    } ctx{&c.g, process, slot};
    if (hooks().for_each_thread) {
        hooks().for_each_thread(
            [](u32 kthread, void *p) {
                auto *x = static_cast<Ctx *>(p);
                if (kthread && x->g->load32(kthread + kThreadProcess) == x->process)
                    tls_set(*x->g, kthread, x->slot, 0);
            },
            &ctx);
    }
    c.g.store32(addr, bitmap | mask);
    kf_release_spin_lock(c, lock, old_irql);
    return 1;
}

u32 ke_tls_get_value(const Caller &c, u32 slot)
{
    if (slot >= hooks().tls_slot_count)
        return 0;
    const u32 kthread = c.thread();
    return c.g.load32(c.g.load32(kthread + kThreadTlsAddress) + slot * 4);
}

u32 ke_tls_set_value(const Caller &c, u32 slot, u32 value) { return tls_set(c.g, c.thread(), slot, value) ? 1 : 0; }

// Guest objects by address.

Answer ke_set_event(const Caller &c, u32 event, u32, u32)
{
    bool foreign = false;
    Object *o = resolve(c, event, kEvents, &foreign);
    if (foreign)
        return {0, true};
    if (!o || o->kind != Kind::kEvent) {
        warn("KeSetEvent: the object is not an event");
        return {0, false};
    }
    return {u32(dispatcher().event_set(o)), false};
}

Answer ke_reset_event(const Caller &c, u32 event)
{
    bool foreign = false;
    Object *o = resolve(c, event, kEvents, &foreign);
    if (foreign)
        return {0, true};
    if (!o || o->kind != Kind::kEvent) {
        warn("KeResetEvent: the object is not an event");
        return {0, false};
    }
    return {u32(dispatcher().event_reset(o)), false};
}

void ke_initialize_semaphore(const Caller &c, u32 sem, u32 count, u32 limit)
{
    // A semaphore that was here before is over: the new one starts with its own count.
    dispatcher().forget_guest(sem);
    c.g.store8(sem + header::kType, kTypeSemaphore);
    c.g.store32(sem + header::kWaitListFlink, sem + header::kWaitListFlink);
    c.g.store32(sem + header::kWaitListBlink, sem + header::kWaitListFlink);
    c.g.store32(sem + header::kSignalState, count);
    c.g.store32(sem + kSemaphoreLimit, limit);
    bool foreign = false;
    if (!resolve(c, sem, kSemaphores, &foreign))
        warn("KeInitializeSemaphore: no object");
}

Answer ke_release_semaphore(const Caller &c, u32 sem, u32, u32 adjustment, u32)
{
    bool foreign = false;
    Object *o = resolve(c, sem, kSemaphores, &foreign);
    if (foreign)
        return {0, true};
    if (!o || o->kind != Kind::kSemaphore) {
        warn("KeReleaseSemaphore: the object is not a semaphore");
        return {0, false};
    }
    i32 previous = 0;
    dispatcher().semaphore_release(o, i32(adjustment), &previous);
    return {u32(previous), false};
}

Answer ke_wait_for_single_object(const Caller &c, u32 object, u32, u32, u32 alertable, u32 timeout_ptr)
{
    bool foreign = false;
    Object *o = resolve(c, object, kWaitable, &foreign);
    if (foreign || !o)
        return {0, true};
    return {do_wait(c, &o, 1, false, read_timeout(c, timeout_ptr), alertable != 0), false};
}

Answer ke_wait_for_multiple_objects(const Caller &c, u32 count, u32 objects_ptr, u32 wait_type, u32, u32,
                                    u32 alertable, u32 timeout_ptr, u32)
{
    std::vector<Object *> objects;
    objects.reserve(count);
    u32 foreign_count = 0;
    for (u32 n = 0; n < count; ++n) {
        bool foreign = false;
        Object *o = resolve(c, c.g.load32(objects_ptr + n * 4), kWaitable, &foreign);
        if (foreign || !o)
            ++foreign_count;
        objects.push_back(o);
    }
    if (foreign_count) {
        // A wait that holds a thread or a timer is not this group's. Nobody answers one that holds an event or a
        // semaphore too (a known gap; the game has not been seen to do it).
        if (foreign_count < count)
            warn("KeWaitForMultipleObjects: a wait on events or semaphores and other objects together");
        return {0, true};
    }
    return {do_wait(c, objects.data(), count, wait_type == 0, read_timeout(c, timeout_ptr), alertable != 0), false};
}

// Objects by handle.

u32 nt_create_event(const Caller &c, u32 handle_ptr, u32 attributes, u32 event_type, u32 initial_state)
{
    const std::string name = read_name(c.g, attributes);
    u32 status = kStatusSuccess;
    if (open_existing(c, handle_ptr, attributes, name, Kind::kEvent, &status))
        return status;
    // Event type 0 is a notification (manual reset) event, as XEvent::Initialize(!event_type, ...).
    const u32 h = dispatcher().create_event(event_type == 0, initial_state != 0, name);
    if (handle_ptr)
        c.g.store32(handle_ptr, h);
    return kStatusSuccess;
}

Answer nt_set_event(const Caller &c, u32 handle, u32 previous_state_ptr)
{
    if (!is_our_handle(handle))
        return {0, true};
    Object *o = dispatcher().lookup_handle(handle);
    if (!o || o->kind != Kind::kEvent)
        return {kStatusInvalidHandle, false};
    const i32 was_signalled = dispatcher().event_set(o);
    if (previous_state_ptr)
        c.g.store32(previous_state_ptr, u32(was_signalled));
    return {kStatusSuccess, false};
}

Answer nt_clear_event(const Caller &, u32 handle)
{
    if (!is_our_handle(handle))
        return {0, true};
    Object *o = dispatcher().lookup_handle(handle);
    if (!o || o->kind != Kind::kEvent)
        return {kStatusInvalidHandle, false};
    dispatcher().event_reset(o);
    return {kStatusSuccess, false};
}

u32 nt_create_semaphore(const Caller &c, u32 handle_ptr, u32 attributes, u32 count, u32 limit)
{
    const std::string name = read_name(c.g, attributes);
    u32 status = kStatusSuccess;
    if (open_existing(c, handle_ptr, attributes, name, Kind::kSemaphore, &status))
        return status;
    // The host semaphore of ReXGlue (CreateSemaphore on Windows) refuses these.
    if (i32(count) < 0 || i32(limit) <= 0 || i32(count) > i32(limit)) {
        if (handle_ptr)
            c.g.store32(handle_ptr, 0);
        return kStatusInvalidParameter;
    }
    const u32 h = dispatcher().create_semaphore(i32(count), i32(limit), name);
    if (handle_ptr)
        c.g.store32(handle_ptr, h);
    return kStatusSuccess;
}

Answer nt_release_semaphore(const Caller &c, u32 handle, u32 release_count, u32 previous_count_ptr)
{
    if (!is_our_handle(handle))
        return {0, true};
    u32 result = kStatusSuccess;
    i32 previous = 0;
    Object *o = dispatcher().lookup_handle(handle);
    if (o && o->kind == Kind::kSemaphore) {
        if (!dispatcher().semaphore_release(o, i32(release_count), &previous))
            result = kStatusSemaphoreLimitExceeded;
    } else {
        result = kStatusInvalidHandle;
    }
    // Written in every case, as ReXGlue does.
    if (previous_count_ptr)
        c.g.store32(previous_count_ptr, u32(previous));
    return {result, false};
}

u32 nt_create_mutant(const Caller &c, u32 handle_ptr, u32 attributes, u32 initial_owner)
{
    const std::string name = read_name(c.g, attributes);
    u32 status = kStatusSuccess;
    if (open_existing(c, handle_ptr, attributes, name, Kind::kMutant, &status))
        return status;
    const u32 h = dispatcher().create_mutant(initial_owner ? c.thread() : 0, name);
    if (handle_ptr)
        c.g.store32(handle_ptr, h);
    return kStatusSuccess;
}

Answer nt_release_mutant(const Caller &c, u32 handle, u32)
{
    if (!is_our_handle(handle))
        return {0, true};
    Object *o = dispatcher().lookup_handle(handle);
    if (!o || o->kind != Kind::kMutant)
        return {kStatusInvalidHandle, false};
    return {dispatcher().mutant_release(o, c.thread()) ? kStatusSuccess : kStatusMutantNotOwned, false};
}

Answer nt_wait_for_single_object_ex(const Caller &c, u32 handle, u32, u32 alertable, u32 timeout_ptr)
{
    if (!is_our_handle(handle))
        return {0, true};
    Object *o = dispatcher().lookup_handle(handle);
    if (!o)
        return {kStatusInvalidHandle, false};
    return {do_wait(c, &o, 1, false, read_timeout(c, timeout_ptr), alertable != 0), false};
}

Answer nt_wait_for_multiple_objects_ex(const Caller &c, u32 count, u32 handles_ptr, u32 wait_type, u32,
                                       u32 alertable, u32 timeout_ptr)
{
    u32 ours = 0;
    for (u32 n = 0; n < count; ++n)
        ours += is_our_handle(c.g.load32(handles_ptr + n * 4)) ? 1 : 0;
    if (ours < count) {
        if (ours)
            warn("NtWaitForMultipleObjectsEx: a wait on handles of this group and others together");
        return {0, true};
    }
    std::vector<Object *> objects;
    objects.reserve(count);
    for (u32 n = 0; n < count; ++n) {
        Object *o = dispatcher().lookup_handle(c.g.load32(handles_ptr + n * 4));
        if (!o)
            return {kStatusInvalidParameter, false};
        objects.push_back(o);
    }
    return {do_wait(c, objects.data(), count, wait_type == 0, read_timeout(c, timeout_ptr), alertable != 0), false};
}

Answer nt_close(u32 handle)
{
    if (!is_our_handle(handle))
        return {0, true};
    return {dispatcher().close_handle(handle), false};
}

}  // namespace bf::platform::sync
