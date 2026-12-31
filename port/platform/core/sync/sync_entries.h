// Platform core, sync group (task T-0036): the kernel entries, on guest memory, with the results of SDK 0.12
// (xboxkrnl_rtl.cpp, xboxkrnl_threading.cpp, object.cpp, thread_registry.cpp of the SDK of Reborn 0.4.8.12). Each
// entry says where it differs. Nothing here depends on ReXGlue. port/app/src/bind_sync.cpp maps the guest registers to
// these functions.

#pragma once

#include "sync_core.h"

namespace bf::platform::sync {

// The calling guest thread: guest memory, its processor control region (r13) and its parker.
struct Caller {
    Guest g;
    u32 pcr = 0;
    Parker *parker = nullptr;

    u32 thread() const { return g.load32(pcr + kPcrCurrentThread); }
};

// What the runtime around us gives. Every member has a default that the host tests use.
struct Hooks {
    // Kernel ticks to milliseconds. ReXGlue also scales by its guest clock and applies its job thread floor.
    u32 (*timeout_ms)(i64 ticks) = static_cast<u32 (*)(i64)>(timeout_ticks_to_ms);
    // Around every blocking wait (ReXGlue: XThread::CheckTitleTermination).
    void (*wait_enter)() = nullptr;
    void (*wait_leave)() = nullptr;
    // After a wait times out, and in a spin lock loop (ReXGlue: rex::thread::MaybeYield).
    void (*yield)() = nullptr;
    // After an alertable wait returned kStatusUserApc (ReXGlue: XThread::DeliverAPCs).
    void (*deliver_apcs)() = nullptr;
    void (*warn)(const char *text) = nullptr;
    // Calls fn for the guest KTHREAD of every guest thread (for KeTlsFree).
    void (*for_each_thread)(void (*fn)(u32 kthread, void *ctx), void *ctx) = nullptr;
    // How many slots of its own storage a thread has. An index behind them has no value and takes none.
    u32 tls_slot_count = 1024;
    // Guest address of KernelGuestGlobals::tls_lock.
    u32 tls_lock = 0;
};

Hooks &hooks();
// An entry that finds an object which is not ours (a type we do not own, a handle of another block) says so, and the
// binding asks the owner.
struct Answer {
    u32 value = 0;
    bool forward = false;
};

// Critical sections (X_RTL_CRITICAL_SECTION, 28 bytes: header, lock_count, recursion_count, owning_thread).
// lock_count is kept in the Xbox byte order here; ReXGlue keeps it in host order. Only these entries touch it.
namespace cs {
constexpr u32 kLockCount = 0x10;
constexpr u32 kRecursionCount = 0x14;
constexpr u32 kOwningThread = 0x18;
}  // namespace cs

void rtl_initialize_critical_section(const Caller &c, u32 cs);
u32 rtl_initialize_critical_section_and_spin_count(const Caller &c, u32 cs, u32 spin_count);
void rtl_enter_critical_section(const Caller &c, u32 cs);
u32 rtl_try_enter_critical_section(const Caller &c, u32 cs);
void rtl_leave_critical_section(const Caller &c, u32 cs);

// Spin locks and IRQL. The owner word holds the owner's processor control region address, as ReXGlue does.
u32 kf_acquire_spin_lock(const Caller &c, u32 lock);
void kf_release_spin_lock(const Caller &c, u32 lock, u32 old_irql);
void ke_acquire_spin_lock_at_raised_irql(const Caller &c, u32 lock);
void ke_release_spin_lock_from_raised_irql(const Caller &c, u32 lock);
u32 ke_raise_irql_to_dpc_level(const Caller &c);
void kf_lower_irql(const Caller &c, u32 irql);
void ke_enter_critical_region(const Caller &c);
void ke_leave_critical_region(const Caller &c);

// Thread local storage.
u32 ke_tls_alloc(const Caller &c);
u32 ke_tls_free(const Caller &c, u32 slot);
u32 ke_tls_get_value(const Caller &c, u32 slot);
u32 ke_tls_set_value(const Caller &c, u32 slot, u32 value);

// Guest objects by address. timeout_ptr is the guest address of a 64 bit tick count, or 0.
Answer ke_set_event(const Caller &c, u32 event, u32 increment, u32 wait);
Answer ke_reset_event(const Caller &c, u32 event);
void ke_initialize_semaphore(const Caller &c, u32 sem, u32 count, u32 limit);
Answer ke_release_semaphore(const Caller &c, u32 sem, u32 increment, u32 adjustment, u32 wait);
Answer ke_wait_for_single_object(const Caller &c, u32 object, u32 wait_reason, u32 processor_mode,
                                 u32 alertable, u32 timeout_ptr);
Answer ke_wait_for_multiple_objects(const Caller &c, u32 count, u32 objects_ptr, u32 wait_type,
                                    u32 wait_reason, u32 processor_mode, u32 alertable, u32 timeout_ptr,
                                    u32 wait_blocks);

// Objects by handle. The create entries make handles in our range; the others answer our handles and forward
// any other handle.
u32 nt_create_event(const Caller &c, u32 handle_ptr, u32 attributes, u32 event_type, u32 initial_state);
Answer nt_set_event(const Caller &c, u32 handle, u32 previous_state_ptr);
Answer nt_clear_event(const Caller &c, u32 handle);
u32 nt_create_semaphore(const Caller &c, u32 handle_ptr, u32 attributes, u32 count, u32 limit);
Answer nt_release_semaphore(const Caller &c, u32 handle, u32 release_count, u32 previous_count_ptr);
u32 nt_create_mutant(const Caller &c, u32 handle_ptr, u32 attributes, u32 initial_owner);
Answer nt_release_mutant(const Caller &c, u32 handle, u32 unknown);
Answer nt_wait_for_single_object_ex(const Caller &c, u32 handle, u32 wait_mode, u32 alertable,
                                    u32 timeout_ptr);
Answer nt_wait_for_multiple_objects_ex(const Caller &c, u32 count, u32 handles_ptr, u32 wait_type,
                                       u32 wait_mode, u32 alertable, u32 timeout_ptr);
// For the entry that closes handles (NtClose belongs to the threads group, T-0037).
Answer nt_close(u32 handle);

}  // namespace bf::platform::sync
