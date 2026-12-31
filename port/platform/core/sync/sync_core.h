// Platform core, sync group (task T-0036). The object model of the guest dispatcher objects: events,
// semaphores, mutants and the critical section's own wait object, with waits on one or many of them.
//
// Nothing here depends on ReXGlue. Guest memory is a block in the Xbox byte order (host address = base + guest
// address, plus one page from 0xE0000000 where Windows maps the physical heap one page higher). Blocking goes through a
// Parker, one per guest thread (HostParker). See README.md for the design and the choices made.

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "../../../renderer/sync/src/stood.h"

namespace bf::platform::sync {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i32 = std::int32_t;
using i64 = std::int64_t;

// Status codes, the values of ReXGlue's xtypes.h.
constexpr u32 kStatusSuccess = 0x00000000;
constexpr u32 kStatusAbandonedWait0 = 0x00000080;
constexpr u32 kStatusUserApc = 0x000000C0;
constexpr u32 kStatusTimeout = 0x00000102;
constexpr u32 kStatusObjectNameExists = 0x40000000;
constexpr u32 kStatusUnsuccessful = 0xC0000001;
constexpr u32 kStatusInvalidHandle = 0xC0000008;
constexpr u32 kStatusInvalidParameter = 0xC000000D;
constexpr u32 kStatusObjectTypeMismatch = 0xC0000024;
constexpr u32 kStatusObjectNameCollision = 0xC0000035;
constexpr u32 kStatusMutantNotOwned = 0xC0000046;
constexpr u32 kStatusSemaphoreLimitExceeded = 0xC000012B;

// X_OBJECT_ATTRIBUTES.attributes, at +8: a create call may open the object that has the name (OBJ_OPENIF).
constexpr u32 kObjectOpenIf = 0x80;

constexpr u32 kTlsOutOfIndexes = 0xFFFFFFFF;
constexpr u8 kIrqlDispatch = 2;

// Our handles: 0xF4000000 + slot * 4, the sync group's block 0xF4000000 to 0xF4FFFFFC of the range task T-0034
// picked (port/platform/core/README.md, "The handle range"), below ReXGlue's first handle 0xF8000000
// (XObject::kHandleBase; its table only grows upward from there).
constexpr u32 kHandleBase = 0xF4000000;
constexpr u32 kHandleLimit = 0xF5000000;
constexpr bool is_our_handle(u32 handle) { return handle >= kHandleBase && handle < kHandleLimit && !(handle & 3); }

// The dispatcher header that starts every guest wait object (X_DISPATCH_HEADER, 16 bytes).
namespace header {
constexpr u32 kType = 0x0;          // u8
constexpr u32 kAbsolute = 0x1;      // u8, the critical section's spin count / 256
constexpr u32 kSignalState = 0x4;   // be32
constexpr u32 kWaitListFlink = 0x8; // be32, a signature once a runtime made an object for it
constexpr u32 kWaitListBlink = 0xC; // be32, that runtime's id of the object
constexpr u32 kSize = 0x10;
}  // namespace header

// Dispatcher object types of the header's first byte.
constexpr u8 kTypeEventNotification = 0;   // manual reset
constexpr u8 kTypeEventSynchronization = 1; // auto reset
constexpr u8 kTypeMutant = 2;
constexpr u8 kTypeSemaphore = 5;

// A guest object that we made an object for has 'BFS\0' in wait_list_flink, where ReXGlue writes 'REX\0'.
constexpr u32 kOurSignature = 0x42465300;

// Other guest layouts read here (ReXGlue's xthread.h and kernel_state.h, which follow the kernel).
constexpr u32 kSemaphoreLimit = 0x10;          // X_KSEMAPHORE.limit, be32
constexpr u32 kPcrCurrentIrql = 0x18;          // X_KPCR.current_irql, u8
constexpr u32 kPcrCurrentThread = 0x100;       // X_KPCR.prcb_data.current_thread, be32
constexpr u32 kThreadTlsAddress = 0x68;        // X_KTHREAD.tls_address, be32
constexpr u32 kThreadProcess = 0x84;           // X_KTHREAD.process, be32
constexpr u32 kThreadApcDisableCount = 0xB0;   // X_KTHREAD.apc_disable_count, int32 in host order (ReXGlue)
constexpr u32 kProcessTlsSlotBitmap = 0x30;    // X_KPROCESS.tls_slot_bitmap[8], be32

constexpr u32 kForever = 0xFFFFFFFF;           // a wait timeout in milliseconds: no timeout

inline u32 byte_swap(u32 v)
{
    return (v >> 24) | ((v >> 8) & 0x0000FF00u) | ((v << 8) & 0x00FF0000u) | (v << 24);
}

// Guest memory in the Xbox byte order.
struct Guest {
    u8 *base = nullptr;

    u8 *at(u32 addr) const { return base + addr; }
    u8 *ptr(u32 addr) const { return at(addr); }
    u8 load8(u32 addr) const { return *at(addr); }
    void store8(u32 addr, u8 v) const { *at(addr) = v; }
    u16 load16(u32 addr) const
    {
        const u8 *p = at(addr);
        return u16((p[0] << 8) | p[1]);
    }
    u32 load32(u32 addr) const
    {
        const u8 *p = at(addr);
        return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | u32(p[3]);
    }
    void store32(u32 addr, u32 v) const
    {
        u8 *p = at(addr);
        p[0] = u8(v >> 24);
        p[1] = u8(v >> 16);
        p[2] = u8(v >> 8);
        p[3] = u8(v);
    }
    // The word as it lies in memory, for atomics: compare and store byte swapped values.
    u32 *raw32(u32 addr) const { return reinterpret_cast<u32 *>(at(addr)); }
};

// Atomic operations on a big endian guest word, the same steps as ReXGlue's rex::thread atomics but on the
// Xbox byte order. Each returns what the ReXGlue helper of the same name returns.
i32 atomic_inc_be(const Guest &g, u32 addr);                 // the new value
i32 atomic_dec_be(const Guest &g, u32 addr);                 // the new value
bool atomic_cas_be(const Guest &g, u32 addr, u32 expected, u32 desired);
bool atomic_cas_raw(u32 *word, u32 expected_raw, u32 desired_raw);
void atomic_store_raw_release(u32 *word, u32 value_raw);
u32 atomic_load_raw(u32 *word);

// Converts a kernel timeout (100 ns ticks) to milliseconds as SDK 0.12 does: a negative one is a length, a positive one
// the time of day it ends (100 ns since 1601). Rounded up, so a wait never ends early, and at most 0xFFFFFFFE.
u32 timeout_ticks_to_ms(i64 ticks);
u32 timeout_ticks_to_ms(i64 ticks, u64 now);

// How a thread blocks. One parker per guest thread. unpark leaves a token, so a wake that comes before park is
// kept; park takes the token. A wake may still be on its way when the wait has ended for another reason, so a parker
// outlives its thread (host_parker).
enum class ParkResult { kWoken, kTimeout, kAlerted };

class Parker {
public:
    virtual ~Parker() = default;
    virtual ParkResult park(u32 timeout_ms, bool alertable) = 0;
    virtual void unpark() = 0;
};

// The host parker for tests and for code without ReXGlue. alert() stands for a queued user APC.
class HostParker final : public Parker {
public:
    ParkResult park(u32 timeout_ms, bool alertable) override;
    void unpark() override;
    void alert();

private:
    std::mutex lock_;
    std::condition_variable cv_;
    bool token_ = false;
    bool alert_ = false;
};

// The calling thread's own parker. Another thread gets it when this one has ended; it is never freed.
HostParker &host_parker();

enum class Kind : u8 { kEvent, kSemaphore, kMutant };

struct Object {
    Kind kind = Kind::kEvent;
    bool manual_reset = false;  // events
    bool abandoned = false;     // mutants
    std::atomic<i32> state{0};  // event: 0 or 1; semaphore: the count. Written under the dispatcher's lock alone
    i32 limit = 0;              // semaphore
    u32 owner = 0;              // mutant: the owning thread (guest KTHREAD address)
    u32 recursion = 0;          // mutant
    u32 guest = 0;              // guest address of a guest object, else 0
    u32 id = 0;                 // index in the dispatcher's table, kept in wait_list_blink of a guest object. Used again
    u64 serial = 0;             // never given twice: tells an object from a later one with the same handle or id
    u32 handles = 0;            // open handles in our range
    u32 waiters = 0;            // waits in progress that hold this object
    bool retired = false;       // no handle and no guest header has it any more
    std::string name;
};

// The dispatcher: every object, every handle in our range and every wait, under one lock, as the kernel's
// dispatcher lock. Two questions need no lock, because the game asks them over 100,000 times a second: which object a
// handle names, and the set of an event that is set already. Nobody is woken while the lock is held.
class Dispatcher {
public:
    // Guest objects. find_guest gives the object for a guest header we marked, or null. adopt_guest makes one
    // for an unmarked header from its type and state and marks the header, as XObject::GetNativeObject does.
    // A header whose type is no longer the object's has a new object (SDK 0.12): the game put something else there.
    Object *find_guest(const Guest &g, u32 addr);
    Object *adopt_guest(const Guest &g, u32 addr, u8 type);
    // The object at this address is no longer the header's. Who waits on it goes on waiting, as in SDK 0.12.
    void forget_guest(u32 addr);

    // Handle objects.
    u32 create_event(bool manual_reset, bool initial_state, const std::string &name);
    u32 create_semaphore(i32 count, i32 limit, const std::string &name);
    u32 create_mutant(u32 owner_thread, const std::string &name);
    Object *lookup_handle(u32 handle);
    // A new handle to the object with this name, 0 when no object has it. Names are compared without case. *kind is the
    // object's.
    u32 open_named(const std::string &name, Kind *kind);
    // A second handle to the object of this one, 0 for a handle that names nothing.
    u32 duplicate_handle(u32 handle);
    // One more handle to an object that has one.
    u32 open_handle(Object *o);
    // *ended is the object this was the last handle of, else null. It may only be compared, not used.
    u32 close_handle(u32 handle, const Object **ended = nullptr);

    // Operations. Each returns what the ReXGlue entry returns.
    // Setting an event that is set changes nothing. What the caller stored before is seen by whoever takes the event
    // after that, as with the lock: both sides have a full fence.
    i32 event_set(Object *ev);    // 1, as XEvent::Set
    i32 event_pulse(Object *ev);  // 1, as XEvent::Pulse
    i32 event_reset(Object *ev);  // 1, as XEvent::Reset
    bool semaphore_release(Object *sem, i32 count, i32 *previous);
    bool mutant_release(Object *mutant, u32 thread);

    // A wait on count objects for thread. wait_all false waits for any. The result is kStatusSuccess, the
    // index for a wait for any, kStatusTimeout, kStatusUserApc (alertable and alerted) or an abandoned code.
    u32 wait(u32 thread, Parker *parker, Object *const *objects, u32 count, bool wait_all, u32 timeout_ms,
             bool alertable);

    // For tests: the current state of an object.
    i32 state_of(Object *o);

private:
    // A wait in progress. Who satisfies it takes it out of the list, lets go of its objects and marks it taken, all under
    // the lock. With the lock free again it sets done and wakes the thread. From done on the wait may be gone.
    struct Waiter {
        u32 thread;
        Parker *parker;
        Object *const *objects;
        u32 count;
        bool wait_all;
        u32 status = kStatusSuccess;
        bool taken = false;
        Waiter *next = nullptr;  // of those taken together
        bf::sync::Standing *end = nullptr;  // for a thread whose waits are timed
        std::atomic<bool> done{false};
    };

    // The objects of the handles, in parts that stay where they are, so that a handle is looked up without the lock.
    static constexpr u32 kPart = 4096;
    using Part = std::array<std::atomic<Object *>, kPart>;
    static constexpr u32 kSlots = (kHandleLimit - kHandleBase) / 4;

    Object *new_object(Kind kind);
    u32 new_handle(Object *o);
    u32 new_named_handle(Object *o, const std::string &name);
    Object *marked(const Guest &g, u32 addr) const;
    void detach(Object *o);
    bool available(const Object *o, u32 thread) const;
    bool acquire(Object *o, u32 thread);  // true when an abandoned mutant was taken
    bool try_satisfy(Waiter &w);
    Waiter *take_waiters(const Object *changed);  // the waits that this object's new state ends
    static void wake(Waiter *taken);              // without the lock
    void let_go(const Waiter &w);
    void release_object_if_unused(Object *o);
    std::atomic<Object *> *place(u32 handle) const;  // null for a handle nobody was ever given

    // Objects that ended lately. A caller may still hold the pointer of a handle that another thread closes meanwhile,
    // so the memory stays for a while.
    static constexpr std::size_t kRetired = 4096;

    std::mutex lock_;
    std::vector<Object *> objects_;
    u64 next_serial_ = 1;
    std::vector<u32> free_ids_;
    std::unordered_map<u32, Object *> guests_;
    std::deque<Object *> retired_;
    std::array<std::atomic<Part *>, kSlots / kPart> parts_{};
    u32 next_slot_ = 0;
    std::vector<u32> free_handles_;
    std::unordered_map<std::string, Object *> names_;  // by the name in lower case
    std::vector<Waiter *> waiters_;
};

Dispatcher &dispatcher();

// A name as the tables of names keep it: they compare without case. ASCII only.
std::string name_key(const std::string &name);

}  // namespace bf::platform::sync
