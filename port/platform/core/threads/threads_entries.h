// Platform core, threads group (task T-0037): the kernel entries for thread creation, exit, resume, priority,
// affinity, delay and yield, the process type, and the object reference and handle calls, with the results
// ReXGlue gives today (xboxkrnl_threading.cpp, xboxkrnl_ob.cpp, xthread.cpp, object_table.cpp of the SDK in
// local/reborn) and with Reborn's stale handle fix of ObDereferenceObject (bf/src/kernel_fixes.cpp).
//
// Nothing here depends on ReXGlue. What needs a thread runtime (a host thread that runs guest code, its handle
// table) goes through Runtime: port/app/src/bind_threads.cpp gives one on the kernel state's threads, the host
// tests give their own. Guest memory is the sync group's Guest (Xbox byte order). README.md has the design.

#pragma once

#include <bit>

#include "../sync/sync_core.h"

namespace bf::platform::threads {

using sync::Guest;
using sync::i32;
using sync::i64;
using sync::u16;
using sync::u32;
using sync::u64;
using sync::u8;

// Status codes, the values of ReXGlue's xtypes.h.
constexpr u32 kStatusSuccess = 0x00000000;
constexpr u32 kStatusUserApc = 0x000000C0;
constexpr u32 kStatusUnsuccessful = 0xC0000001;
constexpr u32 kStatusInvalidHandle = 0xC0000008;
constexpr u32 kStatusInvalidParameter = 0xC000000D;
constexpr u32 kStatusNoMemory = 0xC0000017;
constexpr u32 kStatusObjectTypeMismatch = 0xC0000024;

constexpr u32 kInvalidHandleValue = 0xFFFFFFFF;  // X_INVALID_HANDLE_VALUE, also the current process
constexpr u32 kCurrentThreadHandle = 0xFFFFFFFE; // the pseudo handle of the current thread
constexpr u32 kDummyObject = 0xDEADF00D;         // ReXGlue's dummy object pointer, ignored by ObDereferenceObject

// ExCreateThread's creation flags, as ReXGlue reads them.
constexpr u32 kCreateSuspended = 0x00000001;
constexpr u32 kCreateSystemThread = 0x00000002;
constexpr u32 kCreateReturnObject = 0x00000080;  // the handle out gets the KTHREAD address, not a handle

// The processor control region at r13 (X_KPCR of ReXGlue's xthread.h, 0x2D8 bytes). The game reads 0x0,
// 0x100, 0x10C and 0x150 itself (README.md, "What the game reads itself").
namespace pcr {
constexpr u32 kTlsPtr = 0x000;           // be32, the thread's static TLS block
constexpr u32 kProcessTypeInDpc = 0x00C; // u8
constexpr u32 kCurrentIrql = 0x018;      // u8
constexpr u32 kPcrPtr = 0x030;           // be64, its own address
constexpr u32 kStackBase = 0x070;        // be32
constexpr u32 kStackEnd = 0x074;         // be32
constexpr u32 kPrcb = 0x100;             // X_KPRCB prcb_data
constexpr u32 kCurrentThread = 0x100;    // be32, prcb_data.current_thread
constexpr u32 kCurrentCpu = 0x10C;       // u8, prcb_data.current_cpu
constexpr u32 kDpcActive = 0x150;        // be32, prcb_data.dpc_active
constexpr u32 kPrcbPtr = 0x2A8;          // be32
constexpr u32 kSize = 0x2D8;
}  // namespace pcr

// The thread block (X_KTHREAD of ReXGlue's xthread.h, 0xAB0 bytes): the fields read or written here.
namespace kthread {
constexpr u32 kType = 0x000;           // u8, 6 for a thread
constexpr u32 kSignalState = 0x004;    // be32, 1 once it exited
constexpr u32 kStackBase = 0x05C;      // be32
constexpr u32 kStackLimit = 0x060;     // be32
constexpr u32 kStackKernel = 0x064;    // be32
constexpr u32 kTlsAddress = 0x068;     // be32
constexpr u32 kPriority = 0x070;       // u8
constexpr u32 kProcessTypeDup = 0x072; // u8
constexpr u32 kProcessType = 0x073;    // u8
constexpr u32 kProcess = 0x084;        // be32
constexpr u32 kSuspendCount = 0x0BC;   // u8
constexpr u32 kTerminated = 0x0BE;     // u8
constexpr u32 kCurrentCpu = 0x0BF;     // u8
constexpr u32 kExitStatus = 0x140;     // be32
constexpr u32 kThreadId = 0x14C;       // be32
constexpr u32 kStartAddress = 0x150;   // be32
constexpr u32 kLastError = 0x160;      // be32
constexpr u32 kCreationFlags = 0x16C;  // be32
constexpr u32 kSize = 0xAB0;
}  // namespace kthread

constexpr u8 kThreadObjectType = 6;  // the dispatcher header type of a thread

// The kinds of object ReXGlue's ObReferenceObjectByHandle checks against a type object.
enum class ObjectType : u8 { kOther, kThread, kEvent, kMutant, kSemaphore, kTimer };

// The host priority classes of ReXGlue's XThread::SetPriority.
enum class HostPriority : u8 { kLowest, kBelowNormal, kNormal, kAboveNormal, kHighest };

struct CreateParams {
    u32 stack_size = 0;  // already rounded
    u32 xapi_startup = 0;
    u32 start_address = 0;
    u32 start_context = 0;
    u32 creation_flags = 0;
    u32 process = 0;     // the guest KPROCESS
};

// An object the runtime found. It holds a reference until Runtime::drop.
struct Found {
    void *token = nullptr;
    ObjectType type = ObjectType::kOther;
    u32 guest = 0;  // the object's guest address (XObject::guest_object), 0 when it has none
    u32 raw_type = 0;  // the runtime's own number of the type (XObject::Type), for the logs
};

// What a thread runtime gives. The ReXGlue binding implements it on XThread and ReXGlue's object table; the
// host tests implement it on their own threads and handles.
class Runtime {
public:
    virtual ~Runtime() = default;

    // Processes and the executable.
    virtual u32 title_process() = 0;
    virtual u32 system_process() = 0;
    virtual u32 default_stack_size() = 0;  // the executable's stack size

    // Threads. create_thread makes the thread (suspended when the flags say so) and gives its handle, KTHREAD
    // and id; it returns a status. exit_current_thread does not return in a real runtime.
    virtual u32 create_thread(const CreateParams &p, u32 *handle, u32 *kthread, u32 *thread_id) = 0;
    virtual u32 exit_current_thread(u32 exit_code) = 0;
    virtual bool find_thread_by_handle(u32 handle, Found *out) = 0;  // threads only
    virtual u32 resume_thread(const Found &thread, u32 *previous_suspend_count) = 0;
    virtual u32 thread_pcr(const Found &thread) = 0;
    virtual i32 host_priority(const Found &thread) = 0;  // XThread::QueryPriority: the host thread's class value
    // XThread::SetPriority's own part: keep the increment, and set the host class unless the runtime ignores
    // priorities. The guest byte is written by the entry.
    virtual void set_priority(const Found &thread, i32 increment, HostPriority level) = 0;
    // XThread::SetActiveCpu's host part: the affinity mask, unless the runtime ignores affinities or has fewer
    // than 6 processors (it warns then).
    virtual void set_host_affinity(const Found &thread, u32 cpu) = 0;
    virtual i32 current_priority_increment() = 0;  // XThread::priority_ of the calling thread
    virtual i32 below_normal_value() = 0;          // rex::thread::ThreadPriority::kBelowNormal of the platform

    // Delays.
    virtual u32 scale_ms(u32 ms) = 0;  // Clock::ScaleGuestDurationMillis (SDK 0.10's delay; no entry uses it now)
    virtual void check_title_termination() = 0;
    virtual void deliver_apcs() = 0;
    virtual bool alertable_sleep_ms(u32 ms) = 0;  // true when an APC ended it
    virtual void sleep_us(u32 us) = 0;
    virtual void sleep_ms(u32 ms) = 0;
    virtual void yield() = 0;  // rex::thread::MaybeYield

    // SDK 0.12's delay (task T-0251). Each has a default made of the calls above, so a runtime that does not
    // give them still builds and works as before; README.md ("SDK 0.12's delay") says what each default lacks.
    // KernelThread::HasPendingAPCs: a user APC is queued to the calling thread and APCs are not disabled.
    virtual bool has_pending_user_apcs() { return false; }
    // Clock::ScaleGuestDurationFileTime of a relative time (a negative tick count, or 0).
    virtual i64 scale_relative_ticks(i64 ticks) { return ticks; }
    // rex::platform::AlertableSleep: true when an APC ended it. SDK 0.12 waits on a high resolution timer.
    virtual bool alertable_sleep_for_us(u64 us) { return alertable_sleep_ms(whole_ms_up(us)); }
    // KernelThread::SleepFor: a sleep on a high resolution timer that ends early only to stop the thread.
    virtual void sleep_for_us(u64 us)
    {
        if (us <= 0xFFFFFFFFull)
            sleep_us(u32(us));
        else
            sleep_ms(whole_ms_up(us));
    }

    // Microseconds to whole milliseconds, rounded up, at most 0xFFFFFFFE (SDK 0.12's longest wait).
    static u32 whole_ms_up(u64 us)
    {
        const u64 ms = us / 1000 + (us % 1000 != 0 ? 1 : 0);
        return u32(ms > 0xFFFFFFFEull ? 0xFFFFFFFEull : ms);
    }

    // Objects and handles.
    virtual bool find(u32 handle, Found *out) = 0;  // any kind; kCurrentThreadHandle is the calling thread
    virtual bool find_by_guest(u32 guest, Found *out) = 0;  // XObject::GetNativeObject
    virtual u32 first_handle(const Found &object) = 0;      // 0 when it has none
    virtual void retain_handle(const Found &object) = 0;    // XObject::RetainHandle
    virtual void release_handle_of(const Found &object) = 0; // XObject::ReleaseHandle
    virtual void drop(const Found &object) = 0;
    virtual u32 type_object(ObjectType type) = 0;  // guest address of the Ex*ObjectType, 0 for none
    virtual u32 duplicate_handle(u32 handle, u32 *new_handle) = 0;  // ObjectTable::DuplicateHandle
    virtual u32 remove_handle(u32 handle) = 0;                       // ObjectTable::RemoveHandle
    virtual u32 release_handle(u32 handle) = 0;                      // ObjectTable::ReleaseHandle

    // Logs.
    virtual void warn(const char *text) = 0;
    virtual void info(const char *text) = 0;
    virtual bool handle_trace() = 0;  // Reborn's BF_HANDLE_TRACE=1
};

// The calling guest thread: guest memory, its processor control region (r13), its link register (for logs)
// and the runtime.
struct Caller {
    Guest g;
    u32 pcr = 0;
    u32 lr = 0;
    Runtime *rt = nullptr;
};

// Handles of the sync group (0xF4000000 to 0xF4FFFFFC). The binding sets this to
// close_sync_group_handle (sync_handle_close.h): a timer closes in the time group, every other one in the sync
// group. Else such a handle is not special.
struct SyncHooks {
    u32 (*close)(u32 handle) = nullptr;  // returns the status
};
SyncHooks &sync_hooks();
inline bool is_sync_handle(u32 handle) { return sync::is_our_handle(handle); }

// The processor of the console an affinity mask names: its highest bit. kNoCpu for no bit, or one past the six.
inline constexpr u8 kNoCpu = 0xFF;
constexpr u8 cpu_of_affinity(u32 affinity)
{
    return affinity == 0 || (affinity & ~0x3Fu) != 0 ? kNoCpu : u8(std::bit_width(affinity) - 1);
}

// The entries. Each returns the value ReXGlue puts in r3.
u32 ex_create_thread(const Caller &c, u32 handle_ptr, u32 stack_size, u32 thread_id_ptr, u32 xapi_startup,
                     u32 start_address, u32 start_context, u32 creation_flags);
u32 ex_terminate_thread(const Caller &c, u32 exit_code);
u32 nt_resume_thread(const Caller &c, u32 handle, u32 suspend_count_ptr);
u32 ke_resume_thread(const Caller &c, u32 thread);
u32 ke_set_base_priority_thread(const Caller &c, u32 thread, u32 increment);
u32 ke_set_affinity_thread(const Caller &c, u32 thread, u32 affinity, u32 previous_affinity_ptr);
u32 ke_delay_execution_thread(const Caller &c, u32 processor_mode, u32 alertable, u32 interval_ptr);
u32 nt_yield_execution(const Caller &c);
u32 ke_get_current_process_type(const Caller &c);
u32 ob_reference_object_by_handle(const Caller &c, u32 handle, u32 object_type_ptr, u32 out_object_ptr);
u32 ob_dereference_object(const Caller &c, u32 object);
u32 nt_duplicate_object(const Caller &c, u32 handle, u32 new_handle_ptr, u32 options);
u32 nt_close(const Caller &c, u32 handle);
// ReXGlue has only stubs for these two: a warning, and r3 left as it was. They give back r3 and warn.
u32 ob_reference_object(const Caller &c, u32 r3);
u32 ob_is_title_object(const Caller &c, u32 r3);

// The host priority class of an increment, as XThread::SetPriority picks it.
HostPriority priority_level(i32 increment);

// SDK 0.12's DelayFromTicks (task T-0251): the length of a delay interval in microseconds, scaled and rounded up,
// at most 0xFFFFFFFE ms. An absolute (positive) interval is 0 here, SDK 0.10's rule: the game never passes one
// (README.md, "SDK 0.12's delay").
u64 delay_us_from_ticks(Runtime *rt, i64 ticks);

}  // namespace bf::platform::threads
