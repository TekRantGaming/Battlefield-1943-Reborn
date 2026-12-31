// Platform core, time group (task T-0085): the timers on the sync group's object model. See timer_core.h and
// README.md, "The timers".
//
// One host thread runs every armed timer, as ReXGlue's TimerQueue does on Linux (timer_queue.cpp): it sleeps until
// the earliest due time, signals the timer's dispatcher object, queues the APC when the timer has a routine, and
// moves a periodic timer on by its period. Everything runs under one lock, so a cancel or a new set waits for a
// firing that is under way, as TimerQueueWaitItem::Disarm does.

#include "timer_core.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <thread>
#include <unordered_map>

#include "../sync/sync_entries.h"
#include "../thread_name.h"

namespace bf::platform::time {

namespace sync = bf::platform::sync;

namespace {

using steady = std::chrono::steady_clock;
using ticks100 = std::chrono::duration<s64, std::ratio<1, 10000000>>;

// A due time further away than this never comes; it is held here so the steady clock arithmetic cannot overflow.
constexpr s64 kMaxDelay = s64(100) * 365 * 24 * 3600 * 10000000;  // 100 years in 100 ns units

struct Timer {
    sync::Object *object = nullptr;  // the signal: a manual reset event (notification) or an auto reset one
    std::string key;                 // the name as the table of names keeps it, or empty
    bool armed = false;
    steady::time_point due;
    u32 period_ms = 0;
    u32 routine = 0;
    u32 routine_arg = 0;
    u64 thread = 0;  // the thread that set the timer, which gets the APC
};

// X_OBJECT_ATTRIBUTES.name_ptr at +4 points to an X_ANSI_STRING: be16 length, be16 maximum, be32 buffer. The name
// is length bytes from the buffer, as TranslateAnsiString takes it.
std::string read_name(const GuestMemory &mem, u32 attributes_ptr)
{
    if (!attributes_ptr)
        return {};
    const u32 name_ptr = mem.load32(attributes_ptr + 4);
    if (!name_ptr)
        return {};
    const u16 length = mem.load16(name_ptr);
    if (!length)
        return {};
    const u32 buffer = mem.load32(name_ptr + 4);
    return std::string(reinterpret_cast<const char *>(mem.translate(buffer)), length);
}

u64 system_time()
{
    if (timer_hooks().system_time)
        return timer_hooks().system_time();
    static NativeClock clock;
    return clock.guest_system_time();
}

class TimerService;
TimerService &service();

class TimerService {
public:
    TimerAnswer create(const GuestMemory &mem, u32 handle_ptr, u32 attributes_ptr, const std::string &name,
                       u32 timer_type)
    {
        std::lock_guard<std::mutex> l(lock_);
        const std::string key = sync::name_key(name);
        if (auto it = names_.find(key); it != names_.end()) {
            // The name is taken: with OBJ_OPENIF the timer that has it, else no handle and an error.
            const bool open_if = (mem.load32(attributes_ptr + 8) & sync::kObjectOpenIf) != 0;
            if (handle_ptr)
                mem.store32(handle_ptr, open_if ? sync::dispatcher().open_handle(it->second->object) : 0);
            return {open_if ? kStatusObjectNameExists : kStatusObjectNameCollision, false};
        }
        if (timer_type != kTimerNotification && timer_type != kTimerSynchronization)
            return {kStatusInvalidParameter, false};
        auto *t = new Timer();
        const u32 handle = sync::dispatcher().create_event(timer_type == kTimerNotification, false, std::string());
        t->object = sync::dispatcher().lookup_handle(handle);
        t->key = key;
        timers_[t->object] = t;
        if (!key.empty())
            names_[key] = t;
        created_++;
        if (handle_ptr)
            mem.store32(handle_ptr, handle);
        return {kStatusSuccess, false};
    }

    TimerAnswer set(u32 handle, u64 due_time, u32 routine, u32 routine_arg, u32 resume, u32 period_ms)
    {
        std::lock_guard<std::mutex> l(lock_);
        Timer *t = find(handle);
        if (!t)
            return {kStatusInvalidHandle, false};
        // XTimer::SetTimer: the caller checks for STATUS_TIMER_RESUME_IGNORED; nothing changes.
        if (resume)
            return {kStatusTimerResumeIgnored, false};
        const TimerHooks &h = timer_hooks();
        // The routine and the thread are taken before the host timer is set, as XTimer::SetTimer does.
        t->thread = h.current_thread ? h.current_thread() : 0;
        t->routine = routine;
        t->routine_arg = routine_arg;

        // A negative due time is a delay, any other one an absolute time of the guest clock. Both become a
        // delay from now: the delay negated with wrap, as hundrednanoseconds(-due_time), or the absolute time
        // less the guest system time now.
        const s64 due = s64(due_time);
        s64 delay = due < 0 ? s64(u64(0) - due_time) : due - s64(system_time());
        delay = std::clamp<s64>(delay, 0, kMaxDelay);

        // A due time in the past fires at once, and a periodic timer then fires a period later.
        const steady::time_point at =
            steady::now() + std::chrono::duration_cast<steady::duration>(ticks100(delay));

        // Setting a timer clears its signal.
        sync::dispatcher().event_reset(t->object);
        t->armed = true;
        t->due = at;
        t->period_ms = period_ms;
        start_locked();
        cv_.notify_all();
        return {kStatusSuccess, false};
    }

    TimerAnswer cancel(u32 handle)
    {
        std::lock_guard<std::mutex> l(lock_);
        Timer *t = find(handle);
        if (!t)
            return {kStatusInvalidHandle, false};
        // The signal stays as it is.
        t->armed = false;
        cv_.notify_all();
        return {kStatusSuccess, false};
    }

    bool owns(u32 handle)
    {
        std::lock_guard<std::mutex> l(lock_);
        return find(handle) != nullptr;
    }

    TimerAnswer close(u32 handle)
    {
        std::lock_guard<std::mutex> l(lock_);
        Timer *t = find(handle);
        if (!t)
            return {0, true};
        // The timer ends with its last handle, armed or not. The sync object goes when its last wait ends.
        const sync::Object *ended = nullptr;
        sync::dispatcher().close_handle(handle, &ended);
        if (ended == t->object) {
            timers_.erase(t->object);
            if (!t->key.empty())
                names_.erase(t->key);
            delete t;
            cv_.notify_all();
        }
        return {kStatusSuccess, false};
    }

    TimerStats stats()
    {
        std::lock_guard<std::mutex> l(lock_);
        TimerStats s;
        s.created = created_;
        s.fired = fired_;
        s.apcs = apcs_;
        s.live = timers_.size();
        return s;
    }

private:
    Timer *find(u32 handle)
    {
        auto it = timers_.find(sync::dispatcher().lookup_handle(handle));
        return it == timers_.end() ? nullptr : it->second;
    }

    void start_locked()
    {
        if (started_)
            return;
        started_ = true;
        // The sync group's dispatcher is a static of its own and goes when the process exits. This handler is
        // registered after it was made, so it runs first and no timer fires into a dispatcher that is gone.
        std::atexit([] { service().stop(); });
        std::thread([this] {
            name_this_thread("BF Timers");
            run();
        }).detach();
    }

    void stop()
    {
        std::lock_guard<std::mutex> l(lock_);
        stopping_ = true;
        cv_.notify_all();
    }

    void run()
    {
        std::unique_lock<std::mutex> l(lock_);
        while (!stopping_) {
            Timer *next = nullptr;
            for (auto &entry : timers_) {
                Timer *t = entry.second;
                if (t->armed && (!next || t->due < next->due))
                    next = t;
            }
            if (!next) {
                cv_.wait(l);
                continue;
            }
            const steady::time_point now = steady::now();
            if (next->due > now) {
                // A copy: the lock is free during the wait, so the timer may be closed or set again, and
                // wait_until reads the time it was given again when it wakes.
                const steady::time_point wake = std::min<steady::time_point>(next->due, now + std::chrono::hours(1));
                cv_.wait_until(l, wake);
                continue;
            }
            fire(*next);
        }
    }

    // The signal first, then the routine's APC.
    void fire(Timer &t)
    {
        sync::dispatcher().event_set(t.object);
        fired_++;
        const TimerHooks &h = timer_hooks();
        if (t.routine && h.queue_apc) {
            // The XTimer callback: (arg, time low, time high) with the guest system time when it fires.
            const u64 time = system_time();
            h.queue_apc(t.thread, t.routine, t.routine_arg, u32(time), u32(time >> 32));
            apcs_++;
        }
        if (t.period_ms)
            t.due += std::chrono::duration_cast<steady::duration>(std::chrono::milliseconds(t.period_ms));
        else
            t.armed = false;
    }

    std::mutex lock_;
    std::condition_variable cv_;
    bool started_ = false;
    bool stopping_ = false;
    std::unordered_map<const sync::Object *, Timer *> timers_;
    std::unordered_map<std::string, Timer *> names_;
    u64 created_ = 0;
    u64 fired_ = 0;
    u64 apcs_ = 0;
};

// Made once and never destroyed: its thread may still run while the process exits.
TimerService &service()
{
    static TimerService *s = new TimerService();
    return *s;
}

}  // namespace

TimerHooks &timer_hooks()
{
    static TimerHooks h;
    return h;
}

bool is_our_timer_block(u32 handle) { return sync::is_our_handle(handle); }

TimerAnswer nt_create_timer(const GuestMemory &mem, u32 handle_ptr, u32 attributes_ptr, u32 timer_type)
{
    const std::string name = read_name(mem, attributes_ptr);
    return service().create(mem, handle_ptr, attributes_ptr, name, timer_type);
}

TimerAnswer nt_set_timer_ex(const GuestMemory &mem, u32 handle, u32 due_time_ptr, u32 routine, u32,
                            u32 routine_arg, u32 resume, u32 period_ms, u32)
{
    // NtSetTimerEx_entry reads the due time first, without a check of the pointer.
    const u64 due_time = mem.load64(due_time_ptr);
    if (!is_our_timer_block(handle))
        return {0, true};
    return service().set(handle, due_time, routine, routine_arg, resume, period_ms);
}

TimerAnswer nt_cancel_timer(const GuestMemory &mem, u32 handle, u32 current_state_ptr)
{
    if (!is_our_timer_block(handle))
        return {0, true};
    const TimerAnswer a = service().cancel(handle);
    // NtCancelTimer_entry writes 0 whatever the state was, also for a wrong handle.
    if (current_state_ptr)
        mem.store32(current_state_ptr, 0);
    return a;
}

bool is_timer(u32 handle) { return is_our_timer_block(handle) && service().owns(handle); }

TimerAnswer nt_close_timer(u32 handle)
{
    if (!is_our_timer_block(handle))
        return {0, true};
    return service().close(handle);
}

TimerStats timer_stats() { return service().stats(); }

}  // namespace bf::platform::time
