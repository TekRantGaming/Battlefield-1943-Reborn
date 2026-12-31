// Platform core, sync group (task T-0036): the dispatcher. See sync_core.h and README.md.

#include "sync_core.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <limits>

#include "../../../renderer/sync/src/timeline.h"

namespace bf::platform::sync {

namespace {

std::atomic_ref<u32> word(u32 *p) { return std::atomic_ref<u32>(*p); }

// For a test: a wait for this object may end now.
void tell_set(const Object *o)
{
    if (bf::sync::timeline_on())
        bf::sync::timeline_add(bf::sync::Moment::kSet | (o->id & bf::sync::Moment::kNumber), bf::sync::timeline_now(), 0);
}

}  // namespace

u32 atomic_load_raw(u32 *w) { return word(w).load(std::memory_order_acquire); }

void atomic_store_raw_release(u32 *w, u32 value_raw) { word(w).store(value_raw, std::memory_order_release); }

bool atomic_cas_raw(u32 *w, u32 expected_raw, u32 desired_raw)
{
    return word(w).compare_exchange_strong(expected_raw, desired_raw, std::memory_order_acq_rel);
}

bool atomic_cas_be(const Guest &g, u32 addr, u32 expected, u32 desired)
{
    return atomic_cas_raw(g.raw32(addr), byte_swap(expected), byte_swap(desired));
}

namespace {

i32 atomic_add_be(const Guest &g, u32 addr, i32 delta)
{
    auto w = word(g.raw32(addr));
    u32 old_raw = w.load(std::memory_order_relaxed);
    for (;;) {
        u32 next = u32(i32(byte_swap(old_raw)) + delta);
        if (w.compare_exchange_weak(old_raw, byte_swap(next), std::memory_order_acq_rel))
            return i32(next);
    }
}

}  // namespace

i32 atomic_inc_be(const Guest &g, u32 addr) { return atomic_add_be(g, addr, 1); }

i32 atomic_dec_be(const Guest &g, u32 addr) { return atomic_add_be(g, addr, -1); }

u32 timeout_ticks_to_ms(i64 ticks, u64 now)
{
    constexpr u64 kTicksPerMs = 10000, kLongest = 0xFFFFFFFE;
    u64 left = 0;
    if (ticks < 0)
        left = 0 - u64(ticks);
    else if (u64(ticks) > now)
        left = u64(ticks) - now;
    return u32(std::min(left / kTicksPerMs + (left % kTicksPerMs != 0), kLongest));
}

u32 timeout_ticks_to_ms(i64 ticks)
{
    if (ticks <= 0)
        return timeout_ticks_to_ms(ticks, 0);
    using std::chrono::system_clock;
    using Ticks = std::chrono::duration<i64, std::ratio<1, 10000000>>;
    constexpr u64 k1601To1970 = 116444736000000000;
    const auto now = std::chrono::duration_cast<Ticks>(system_clock::now().time_since_epoch()).count();
    return timeout_ticks_to_ms(ticks, u64(now) + k1601To1970);
}

ParkResult HostParker::park(u32 timeout_ms, bool alertable)
{
    std::unique_lock<std::mutex> l(lock_);
    auto ready = [&] { return token_ || (alertable && alert_); };
    if (timeout_ms == kForever) {
        cv_.wait(l, ready);
    } else if (!cv_.wait_for(l, std::chrono::milliseconds(timeout_ms), ready)) {
        return ParkResult::kTimeout;
    }
    if (token_) {
        token_ = false;
        return ParkResult::kWoken;
    }
    alert_ = false;
    return ParkResult::kAlerted;
}

void HostParker::unpark()
{
    {
        std::lock_guard<std::mutex> l(lock_);
        token_ = true;
    }
    cv_.notify_all();
}

void HostParker::alert()
{
    {
        std::lock_guard<std::mutex> l(lock_);
        alert_ = true;
    }
    cv_.notify_all();
}

HostParker &host_parker()
{
    struct Pool {
        std::mutex lock;
        std::vector<HostParker *> free;
    };
    static Pool &pool = *new Pool;  // threads may still end after main
    struct Lent {
        HostParker *parker = nullptr;
        Lent()
        {
            std::lock_guard<std::mutex> l(pool.lock);
            if (pool.free.empty()) {
                parker = new HostParker;
            } else {
                parker = pool.free.back();
                pool.free.pop_back();
            }
        }
        ~Lent()
        {
            std::lock_guard<std::mutex> l(pool.lock);
            pool.free.push_back(parker);
        }
    };
    thread_local Lent lent;
    return *lent.parker;
}

Dispatcher &dispatcher()
{
    static Dispatcher d;
    return d;
}

std::string name_key(const std::string &name)
{
    std::string key = name;
    for (char &ch : key) {
        if (ch >= 'A' && ch <= 'Z')
            ch = char(ch - 'A' + 'a');
    }
    return key;
}

Object *Dispatcher::new_object(Kind kind)
{
    auto *o = new Object();
    o->kind = kind;
    o->serial = next_serial_++;
    if (free_ids_.empty()) {
        o->id = u32(objects_.size());
        objects_.push_back(o);
    } else {
        o->id = free_ids_.back();
        free_ids_.pop_back();
        objects_[o->id] = o;
    }
    return o;
}

std::atomic<Object *> *Dispatcher::place(u32 handle) const
{
    if (!is_our_handle(handle))
        return nullptr;
    const u32 slot = (handle - kHandleBase) >> 2;
    Part *const part = parts_[slot / kPart].load(std::memory_order_acquire);
    return part ? &(*part)[slot % kPart] : nullptr;
}

u32 Dispatcher::new_handle(Object *o)
{
    u32 slot;
    if (!free_handles_.empty()) {
        slot = free_handles_.back();
        free_handles_.pop_back();
    } else {
        if (next_slot_ == kSlots)
            return 0;  // four million open at once
        slot = next_slot_++;
        if (slot % kPart == 0)
            parts_[slot / kPart].store(new Part{}, std::memory_order_release);
    }
    const u32 handle = kHandleBase + (slot << 2);
    o->handles++;
    place(handle)->store(o, std::memory_order_release);
    return handle;
}

u32 Dispatcher::new_named_handle(Object *o, const std::string &name)
{
    if (!name.empty()) {
        o->name = name_key(name);
        names_[o->name] = o;
    }
    return new_handle(o);
}

Object *Dispatcher::marked(const Guest &g, u32 addr) const
{
    if (g.load32(addr + header::kWaitListFlink) != kOurSignature)
        return nullptr;
    const u32 id = g.load32(addr + header::kWaitListBlink);
    Object *o = id < objects_.size() ? objects_[id] : nullptr;
    if (!o || o->guest != addr)
        return nullptr;
    const u8 type = o->kind == Kind::kSemaphore ? kTypeSemaphore
                    : o->manual_reset           ? kTypeEventNotification
                                                : kTypeEventSynchronization;
    return g.load8(addr + header::kType) == type ? o : nullptr;
}

Object *Dispatcher::find_guest(const Guest &g, u32 addr)
{
    std::lock_guard<std::mutex> l(lock_);
    return marked(g, addr);
}

void Dispatcher::detach(Object *o)
{
    guests_.erase(o->guest);
    o->guest = 0;
    release_object_if_unused(o);
}

void Dispatcher::forget_guest(u32 addr)
{
    std::lock_guard<std::mutex> l(lock_);
    if (auto it = guests_.find(addr); it != guests_.end())
        detach(it->second);
}

Object *Dispatcher::adopt_guest(const Guest &g, u32 addr, u8 type)
{
    std::lock_guard<std::mutex> l(lock_);
    // A second thread may have adopted it while we waited for the lock.
    if (Object *o = marked(g, addr))
        return o;
    if (auto it = guests_.find(addr); it != guests_.end())
        detach(it->second);
    Object *o;
    if (type == kTypeEventNotification || type == kTypeEventSynchronization) {
        o = new_object(Kind::kEvent);
        o->manual_reset = type == kTypeEventNotification;
        o->state = g.load32(addr + header::kSignalState) ? 1 : 0;
    } else if (type == kTypeSemaphore) {
        o = new_object(Kind::kSemaphore);
        o->limit = i32(std::clamp(g.load32(addr + kSemaphoreLimit), 1u, u32(std::numeric_limits<i32>::max())));
        o->state = i32(std::min(g.load32(addr + header::kSignalState), u32(o->limit)));
    } else {
        return nullptr;
    }
    o->guest = addr;
    guests_[addr] = o;
    g.store32(addr + header::kWaitListFlink, kOurSignature);
    g.store32(addr + header::kWaitListBlink, o->id);
    return o;
}

u32 Dispatcher::create_event(bool manual_reset, bool initial_state, const std::string &name)
{
    std::lock_guard<std::mutex> l(lock_);
    Object *o = new_object(Kind::kEvent);
    o->manual_reset = manual_reset;
    o->state = initial_state ? 1 : 0;
    return new_named_handle(o, name);
}

u32 Dispatcher::create_semaphore(i32 count, i32 limit, const std::string &name)
{
    std::lock_guard<std::mutex> l(lock_);
    Object *o = new_object(Kind::kSemaphore);
    o->state = count;
    o->limit = limit;
    return new_named_handle(o, name);
}

u32 Dispatcher::create_mutant(u32 owner_thread, const std::string &name)
{
    std::lock_guard<std::mutex> l(lock_);
    Object *o = new_object(Kind::kMutant);
    if (owner_thread) {
        o->owner = owner_thread;
        o->recursion = 1;
    }
    return new_named_handle(o, name);
}

Object *Dispatcher::lookup_handle(u32 handle)
{
    const std::atomic<Object *> *const at = place(handle);
    return at ? at->load(std::memory_order_acquire) : nullptr;
}

u32 Dispatcher::open_named(const std::string &name, Kind *kind)
{
    std::lock_guard<std::mutex> l(lock_);
    auto it = names_.find(name_key(name));
    if (it == names_.end())
        return 0;
    *kind = it->second->kind;
    return new_handle(it->second);
}

u32 Dispatcher::duplicate_handle(u32 handle)
{
    std::lock_guard<std::mutex> l(lock_);
    Object *const o = lookup_handle(handle);
    return o ? new_handle(o) : 0;
}

void Dispatcher::release_object_if_unused(Object *o)
{
    if (o->handles || o->waiters || o->guest || o->retired)
        return;
    objects_[o->id] = nullptr;
    free_ids_.push_back(o->id);
    o->retired = true;
    retired_.push_back(o);
    if (retired_.size() > kRetired) {
        Object *oldest = retired_.front();
        retired_.pop_front();
        if (oldest->waiters)
            retired_.push_back(oldest);
        else
            delete oldest;
    }
}

u32 Dispatcher::open_handle(Object *o)
{
    std::lock_guard<std::mutex> l(lock_);
    return new_handle(o);
}

u32 Dispatcher::close_handle(u32 handle, const Object **ended)
{
    std::lock_guard<std::mutex> l(lock_);
    if (ended)
        *ended = nullptr;
    Object *const o = lookup_handle(handle);
    if (!o)
        return kStatusInvalidHandle;
    place(handle)->store(nullptr, std::memory_order_release);
    free_handles_.push_back((handle - kHandleBase) >> 2);
    if (--o->handles == 0) {
        if (ended)
            *ended = o;
        // The name goes with the last handle, also when a thread still waits for the object.
        if (!o->name.empty())
            names_.erase(o->name);
        o->name.clear();
        release_object_if_unused(o);
    }
    return kStatusSuccess;
}

bool Dispatcher::available(const Object *o, u32 thread) const
{
    switch (o->kind) {
    case Kind::kEvent:
        return o->state != 0;
    case Kind::kSemaphore:
        return o->state > 0;
    case Kind::kMutant:
        return o->owner == 0 || o->owner == thread;
    }
    return false;
}

bool Dispatcher::acquire(Object *o, u32 thread)
{
    switch (o->kind) {
    case Kind::kEvent:
        if (!o->manual_reset)
            o->state = 0;
        return false;
    case Kind::kSemaphore:
        o->state--;
        return false;
    case Kind::kMutant: {
        o->owner = thread;
        o->recursion++;
        bool was = o->abandoned;
        o->abandoned = false;
        return was;
    }
    }
    return false;
}

bool Dispatcher::try_satisfy(Waiter &w)
{
    if (w.wait_all) {
        for (u32 i = 0; i < w.count; ++i) {
            if (!available(w.objects[i], w.thread))
                return false;
        }
        bool abandoned = false;
        for (u32 i = 0; i < w.count; ++i)
            abandoned |= acquire(w.objects[i], w.thread);
        w.status = abandoned ? kStatusAbandonedWait0 : kStatusSuccess;
        return true;
    }
    for (u32 i = 0; i < w.count; ++i) {
        if (available(w.objects[i], w.thread)) {
            bool abandoned = acquire(w.objects[i], w.thread);
            w.status = (abandoned ? kStatusAbandonedWait0 : kStatusSuccess) + i;
            return true;
        }
    }
    return false;
}

void Dispatcher::let_go(const Waiter &w)
{
    for (u32 i = 0; i < w.count; ++i)
        w.objects[i]->waiters--;
    // A handle closed during the wait leaves its object to the last waiter. An object listed twice is released once.
    for (u32 i = 0; i < w.count; ++i) {
        bool seen = false;
        for (u32 j = 0; j < i; ++j)
            seen |= w.objects[j] == w.objects[i];
        if (!seen)
            release_object_if_unused(w.objects[i]);
    }
}

Dispatcher::Waiter *Dispatcher::take_waiters(const Object *changed)
{
    Waiter *first = nullptr, **last = &first;
    if (!changed->waiters)
        return first;
    // First come, first served, as the kernel's wait lists.
    std::size_t kept = 0;
    for (Waiter *const w : waiters_) {
        bool ended = false;
        for (u32 i = 0; i < w->count && !ended; ++i)
            ended = w->objects[i] == changed;
        ended = ended && try_satisfy(*w);
        if (!ended) {
            waiters_[kept++] = w;
            continue;
        }
        w->taken = true;
        *last = w;
        last = &w->next;
    }
    waiters_.resize(kept);
    // Only now: the last wait on an object without a handle ends the object, and the loop above compares with it.
    for (const Waiter *w = first; w; w = w->next)
        let_go(*w);
    return first;
}

void Dispatcher::wake(Waiter *taken)
{
    while (taken) {
        Waiter *const next = taken->next;
        Parker *const parker = taken->parker;
        if (taken->end)
            taken->end->ended(bf::sync::system_thread_number(), bf::sync::timeline_now());
        taken->done.store(true, std::memory_order_release);  // the thread may return from here on
        parker->unpark();
        taken = next;
    }
}

i32 Dispatcher::event_set(Object *ev)
{
    // An event that is set has nobody it could wake: who waits for it would have taken it.
    std::atomic_thread_fence(std::memory_order_seq_cst);
    if (ev->state.load(std::memory_order_acquire) != 0)
        return 1;
    Waiter *taken;
    tell_set(ev);
    {
        std::lock_guard<std::mutex> l(lock_);
        ev->state = 1;
        taken = take_waiters(ev);
    }
    wake(taken);
    return 1;
}

i32 Dispatcher::event_pulse(Object *ev)
{
    Waiter *taken;
    tell_set(ev);
    {
        std::lock_guard<std::mutex> l(lock_);
        ev->state = 1;
        taken = take_waiters(ev);
        ev->state = 0;
    }
    wake(taken);
    return 1;
}

i32 Dispatcher::event_reset(Object *ev)
{
    std::lock_guard<std::mutex> l(lock_);
    ev->state = 0;
    // The other half of event_set's fence: whoever set this event without the lock before now has stored what the caller
    // looks at next.
    std::atomic_thread_fence(std::memory_order_seq_cst);
    return 1;
}

bool Dispatcher::semaphore_release(Object *sem, i32 count, i32 *previous)
{
    std::unique_lock<std::mutex> l(lock_);
    // As the host's ReleaseSemaphore: a count that is not positive, or one that passes the limit, fails and
    // changes nothing, and the previous count is not written.
    if (count <= 0 || sem->state > sem->limit - count)
        return false;
    if (previous)
        *previous = sem->state;
    tell_set(sem);
    sem->state += count;
    Waiter *const taken = take_waiters(sem);
    l.unlock();
    wake(taken);
    return true;
}

bool Dispatcher::mutant_release(Object *mutant, u32 thread)
{
    std::unique_lock<std::mutex> l(lock_);
    if (mutant->owner != thread || mutant->recursion == 0)
        return false;
    if (--mutant->recursion == 0) {
        tell_set(mutant);
        mutant->owner = 0;
        Waiter *const taken = take_waiters(mutant);
        l.unlock();
        wake(taken);
    }
    return true;
}

i32 Dispatcher::state_of(Object *o)
{
    std::lock_guard<std::mutex> l(lock_);
    return o->kind == Kind::kMutant ? i32(o->recursion) : o->state.load();
}

u32 Dispatcher::wait(u32 thread, Parker *parker, Object *const *objects, u32 count, bool wait_all,
                     u32 timeout_ms, bool alertable)
{
    using clock = std::chrono::steady_clock;
    const bool timed = timeout_ms != kForever && timeout_ms != 0;
    const auto start = timed ? clock::now() : clock::time_point{};
    Waiter w{thread, parker, objects, count, wait_all};
    w.end = bf::sync::t_standing;
    if (w.end)
        w.end->begin_wait();
    const auto ended = [&w] {
        // The other half of event_set's fence: whoever set an event of this wait without the lock while it was still set
        // has stored what the caller looks at next.
        std::atomic_thread_fence(std::memory_order_seq_cst);
        return w.status;
    };
    {
        std::lock_guard<std::mutex> l(lock_);
        if (try_satisfy(w))
            return ended();
        // A look without a wait does not go to the host, where a busy PC would keep the thread for a whole time slice.
        if (timeout_ms == 0 && !alertable)
            return kStatusTimeout;
        for (u32 i = 0; i < count; ++i)
            objects[i]->waiters++;
        waiters_.push_back(&w);
    }

    const bf::sync::TimelineSpan told{bf::sync::Moment::kWait | (objects[0]->id & bf::sync::Moment::kNumber)};
    const bf::sync::StandsFor stands{bf::sync::StoodFor::kObject};
    for (;;) {
        u32 remaining = timeout_ms;
        if (timed) {
            auto spent = std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - start).count();
            remaining = spent >= i64(timeout_ms) ? 0 : u32(timeout_ms - u32(spent));
        }
        // An alertable wait parks once even without time, so it sees an APC that is already queued.
        const ParkResult r = parker->park(remaining, alertable);
        if (w.done.load(std::memory_order_acquire))
            return ended();
        if (r == ParkResult::kWoken && remaining != 0)
            continue;  // woken by a token left from an earlier wait: look again

        std::unique_lock<std::mutex> l(lock_);
        if (w.taken) {
            // The wait was satisfied meanwhile. Who did that still has it in hand and is about to wake this thread.
            l.unlock();
            while (!w.done.load(std::memory_order_acquire))
                parker->park(kForever, false);
            return ended();
        }
        std::erase(waiters_, &w);
        let_go(w);
        return r == ParkResult::kAlerted ? kStatusUserApc : kStatusTimeout;
    }
}

}  // namespace bf::platform::sync
