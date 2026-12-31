// Host tests of the threads group (task T-0037): a thread runtime without ReXGlue. Real host threads run "guest
// code" (host functions registered by start address), each with a processor control region and a thread block
// in fake guest memory laid out as ReXGlue's XThread::Create does. Handles come from the threads group's block
// 0xF5000000 to 0xF5FFFFFC (port/platform/core/README.md, "The handle range") and follow ReXGlue's
// ObjectTable: a count per handle, RetainHandle and ReleaseHandle on an object's first handle.
//
// Every call is written to a log, so a test can check what the entry asked the runtime to do.

#pragma once

#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../threads_entries.h"

namespace bf::platform::threads::test {

constexpr u32 kHandleBase = 0xF5000000;
constexpr u32 kHandleLimit = 0xF6000000;

struct HostObject {
    ObjectType type = ObjectType::kOther;
    u32 raw_type = 0;
    u32 guest = 0;
    std::vector<u32> handles;
    int refs = 0;  // pointer references (XObject::Retain)
    virtual ~HostObject() = default;
};

struct HostThread final : HostObject {
    u32 pcr = 0;
    u32 kthread = 0;
    u32 id = 0;
    i32 host_class = 0;   // QueryPriority's value
    i32 increment = 0;    // XThread::priority_
    int affinity_calls = 0;
    u32 last_affinity_cpu = 0xFF;
    bool started = false;
    std::thread host;
};

struct HostExit {
    u32 code;
};

class HostRuntime final : public Runtime {
public:
    explicit HostRuntime(Guest g) : g_(g) {}
    ~HostRuntime() override { join_all(); }

    // Setup for the tests.
    u32 title = 0x1000, system = 0x1100, stack_default = 0x40000;
    u32 next_create_status = kStatusSuccess;  // a failure status makes create_thread fail once
    bool next_alerted = false;
    i32 below_normal = -1;  // Windows' value; Linux's is 8
    bool pending_apcs = false;   // has_pending_user_apcs (T-0251)
    i64 scale_num = 1, scale_den = 1;  // scale_relative_ticks multiplies by num / den
    bool defaults = false;  // the four SDK 0.12 delay calls take Runtime's defaults, as a runtime without them
    u32 globals = 0x3000;
    std::vector<std::string> log;
    std::vector<std::string> warnings;
    std::vector<std::string> infos;
    bool trace = false;
    std::map<u32, std::function<void(const Caller &, u32)>> code;  // start address -> host function

    Caller caller_for(const HostThread *t)
    {
        Caller c;
        c.g = g_;
        c.pcr = t->pcr;
        c.rt = this;
        return c;
    }

    // Makes the calling host thread a guest thread (the test's main thread).
    HostThread *adopt_current(u32 process = 0)
    {
        HostThread *t = new_thread(process ? process : title, 0, 0, 0);
        current_ = t;
        return t;
    }

    // An object of another kind in the table, for the handle tests.
    u32 add_object(ObjectType type, u32 raw_type, u32 guest)
    {
        std::lock_guard<std::mutex> l(lock_);
        auto *o = new HostObject;
        o->type = type;
        o->raw_type = raw_type;
        o->guest = guest;
        objects_.emplace_back(o);
        if (guest)
            by_guest_[guest] = o;
        return add_handle_locked(o);
    }

    HostThread *thread_of_handle(u32 handle)
    {
        std::lock_guard<std::mutex> l(lock_);
        HostObject *o = lookup_locked(handle);
        return o && o->type == ObjectType::kThread ? static_cast<HostThread *>(o) : nullptr;
    }
    HostObject *object_of_handle(u32 handle)
    {
        std::lock_guard<std::mutex> l(lock_);
        return lookup_locked(handle);
    }
    int handle_count(u32 handle)
    {
        std::lock_guard<std::mutex> l(lock_);
        const u32 slot = (handle - kHandleBase) >> 2;
        return slot < table_.size() && table_[slot].object ? table_[slot].count : 0;
    }
    // Lets a test move an object's first handle to another object (the stale handle case of Reborn's fix).
    void set_first_handle(HostObject *o, u32 handle)
    {
        std::lock_guard<std::mutex> l(lock_);
        o->handles.insert(o->handles.begin(), handle);
    }
    void set_guest(HostObject *o, u32 guest_key, u32 reported)
    {
        std::lock_guard<std::mutex> l(lock_);
        by_guest_[guest_key] = o;
        o->guest = reported;
    }

    void join_all()
    {
        for (;;) {
            std::thread t;
            {
                std::lock_guard<std::mutex> l(lock_);
                for (auto &o : objects_) {
                    if (o->type == ObjectType::kThread) {
                        auto *h = static_cast<HostThread *>(o.get());
                        if (h->host.joinable()) {
                            t = std::move(h->host);
                            break;
                        }
                    }
                }
            }
            if (!t.joinable())
                return;
            wake_.notify_all();
            t.join();
        }
    }

    // Runtime.
    u32 title_process() override { return title; }
    u32 system_process() override { return system; }
    u32 default_stack_size() override { return stack_default; }

    u32 create_thread(const CreateParams &p, u32 *handle, u32 *kthread_out, u32 *thread_id) override
    {
        char text[160];
        std::snprintf(text, sizeof(text), "create stack %X start %X context %X flags %X process %X", p.stack_size,
                      p.start_address, p.start_context, p.creation_flags, p.process);
        {
            std::lock_guard<std::mutex> l(log_lock_);
            log.push_back(text);
        }
        if (next_create_status != kStatusSuccess) {
            const u32 s = next_create_status;
            next_create_status = kStatusSuccess;
            return s;
        }
        HostThread *t = new_thread(p.process, p.creation_flags, p.start_address, p.stack_size);
        {
            std::lock_guard<std::mutex> l(lock_);
            // The thread owns itself until it exits (XThread::Create's RetainHandle).
            table_[(t->handles[0] - kHandleBase) >> 2].count++;
        }
        *handle = t->handles[0];
        *kthread_out = t->kthread;
        *thread_id = t->id;
        const u32 start = p.start_address, context = p.start_context;
        t->host = std::thread([this, t, start, context] { run(t, start, context); });
        return kStatusSuccess;
    }

    u32 exit_current_thread(u32 exit_code) override { throw HostExit{exit_code}; }

    bool find_thread_by_handle(u32 handle, Found *out) override
    {
        std::lock_guard<std::mutex> l(lock_);
        HostObject *o = lookup_locked(handle);
        if (!o || o->type != ObjectType::kThread)
            return false;
        return give_locked(o, out);
    }

    u32 resume_thread(const Found &f, u32 *previous) override
    {
        auto *t = static_cast<HostThread *>(static_cast<HostObject *>(f.token));
        std::lock_guard<std::mutex> l(lock_);
        const u8 count = g_.load8(t->kthread + kthread::kSuspendCount);
        if (count)
            g_.store8(t->kthread + kthread::kSuspendCount, u8(count - 1));
        if (previous)
            *previous = count;
        wake_.notify_all();
        return kStatusSuccess;
    }

    u32 thread_pcr(const Found &f) override { return static_cast<HostThread *>(static_cast<HostObject *>(f.token))->pcr; }
    i32 host_priority(const Found &f) override
    {
        return static_cast<HostThread *>(static_cast<HostObject *>(f.token))->host_class;
    }
    void set_priority(const Found &f, i32 increment, HostPriority level) override
    {
        auto *t = static_cast<HostThread *>(static_cast<HostObject *>(f.token));
        t->increment = increment;
        t->host_class = i32(level) - 2;  // Windows' classes: -2 to 2
    }
    void set_host_affinity(const Found &f, u32 cpu) override
    {
        auto *t = static_cast<HostThread *>(static_cast<HostObject *>(f.token));
        t->affinity_calls++;
        t->last_affinity_cpu = cpu;
    }
    i32 current_priority_increment() override { return current_ ? current_->increment : 0; }
    i32 below_normal_value() override { return below_normal; }

    u32 scale_ms(u32 ms) override
    {
        log.push_back("scale " + std::to_string(ms));
        return ms;
    }
    void check_title_termination() override { log.push_back("term"); }
    void deliver_apcs() override { log.push_back("apcs"); }
    bool alertable_sleep_ms(u32 ms) override
    {
        log.push_back("alertable " + std::to_string(ms));
        const bool a = next_alerted;
        next_alerted = false;
        return a;
    }
    void sleep_us(u32 us) override { log.push_back("sleep_us " + std::to_string(us)); }
    bool has_pending_user_apcs() override
    {
        if (defaults)
            return Runtime::has_pending_user_apcs();
        log.push_back(std::string("pending ") + (pending_apcs ? "1" : "0"));
        return pending_apcs;
    }
    i64 scale_relative_ticks(i64 ticks) override
    {
        if (defaults)
            return Runtime::scale_relative_ticks(ticks);
        log.push_back("scale_ticks " + std::to_string(ticks));
        return ticks * scale_num / scale_den;
    }
    bool alertable_sleep_for_us(u64 us) override
    {
        if (defaults)
            return Runtime::alertable_sleep_for_us(us);
        log.push_back("alertable_us " + std::to_string(us));
        const bool a = next_alerted;
        next_alerted = false;
        return a;
    }
    void sleep_for_us(u64 us) override
    {
        if (defaults)
            return Runtime::sleep_for_us(us);
        log.push_back("sleep_for_us " + std::to_string(us));
    }
    void sleep_ms(u32 ms) override { log.push_back("sleep_ms " + std::to_string(ms)); }
    void yield() override { log.push_back("yield"); }

    bool find(u32 handle, Found *out) override
    {
        std::lock_guard<std::mutex> l(lock_);
        HostObject *o = handle == kCurrentThreadHandle ? static_cast<HostObject *>(current_) : lookup_locked(handle);
        return o ? give_locked(o, out) : false;
    }
    bool find_by_guest(u32 guest, Found *out) override
    {
        std::lock_guard<std::mutex> l(lock_);
        auto it = by_guest_.find(guest);
        return it == by_guest_.end() ? false : give_locked(it->second, out);
    }
    u32 first_handle(const Found &f) override
    {
        std::lock_guard<std::mutex> l(lock_);
        auto *o = static_cast<HostObject *>(f.token);
        return o->handles.empty() ? 0 : o->handles[0];
    }
    void retain_handle(const Found &f) override
    {
        std::lock_guard<std::mutex> l(lock_);
        auto *o = static_cast<HostObject *>(f.token);
        const u32 slot = (o->handles[0] - kHandleBase) >> 2;
        if (slot < table_.size() && table_[slot].object)
            table_[slot].count++;
    }
    void release_handle_of(const Found &f) override
    {
        u32 h;
        {
            std::lock_guard<std::mutex> l(lock_);
            h = static_cast<HostObject *>(f.token)->handles[0];
        }
        release_handle(h);
    }
    void drop(const Found &f) override
    {
        std::lock_guard<std::mutex> l(lock_);
        static_cast<HostObject *>(f.token)->refs--;
    }
    u32 type_object(ObjectType type) override
    {
        switch (type) {
        case ObjectType::kThread:
            return globals + 0x00;
        case ObjectType::kEvent:
            return globals + 0x10;
        case ObjectType::kMutant:
            return globals + 0x20;
        case ObjectType::kSemaphore:
            return globals + 0x30;
        case ObjectType::kTimer:
            return globals + 0x40;
        default:
            return 0;
        }
    }
    u32 duplicate_handle(u32 handle, u32 *new_handle) override
    {
        std::lock_guard<std::mutex> l(lock_);
        HostObject *o = lookup_locked(translate_locked(handle));
        if (!o)
            return kStatusInvalidHandle;
        *new_handle = add_handle_locked(o);
        return kStatusSuccess;
    }
    u32 remove_handle(u32 handle) override
    {
        std::lock_guard<std::mutex> l(lock_);
        return remove_locked(translate_locked(handle));
    }
    u32 release_handle(u32 handle) override
    {
        std::lock_guard<std::mutex> l(lock_);
        const u32 slot = (handle - kHandleBase) >> 2;
        if (handle < kHandleBase || handle >= kHandleLimit || slot >= table_.size() || !table_[slot].object)
            return kStatusInvalidHandle;
        if (--table_[slot].count == 0)
            return remove_locked(handle);
        return kStatusSuccess;
    }

    void warn(const char *text) override
    {
        std::lock_guard<std::mutex> l(lock_);
        warnings.push_back(text);
    }
    void info(const char *text) override
    {
        std::lock_guard<std::mutex> l(lock_);
        infos.push_back(text);
    }
    bool handle_trace() override { return trace; }

    // The thread a test thread runs as (thread_local in a real runtime).
    static thread_local HostThread *current_;

private:
    struct Entry {
        HostObject *object = nullptr;
        int count = 0;
    };

    u32 alloc(u32 size)
    {
        std::lock_guard<std::mutex> l(lock_);
        const u32 a = next_;
        next_ += (size + 0xFF) & ~0xFFu;
        std::memset(g_.ptr(a), 0, size);
        return a;
    }

    // XThread::Create and InitializeGuestObject, the fields read in this group.
    HostThread *new_thread(u32 process, u32 flags, u32 start, u32 stack)
    {
        auto *t = new HostThread;
        t->type = ObjectType::kThread;
        t->raw_type = 12;  // XObject::Type::Thread
        t->pcr = alloc(pcr::kSize);
        t->kthread = alloc(kthread::kSize);
        t->guest = t->kthread;
        const u32 tls = alloc(0x100);
        g_.store8(t->kthread + kthread::kType, kThreadObjectType);
        g_.store8(t->kthread + kthread::kSuspendCount, (flags & kCreateSuspended) ? 1 : 0);
        g_.store32(t->kthread + kthread::kStackBase, 0x70000000 + stack);
        g_.store32(t->kthread + kthread::kTlsAddress, tls);
        g_.store32(t->kthread + kthread::kProcess, process);
        g_.store8(t->kthread + kthread::kProcessType, g_.load8(process + 0x18));
        g_.store8(t->kthread + kthread::kProcessTypeDup, g_.load8(process + 0x18));
        g_.store32(t->kthread + kthread::kStartAddress, start);
        g_.store32(t->kthread + kthread::kCreationFlags, flags);
        g_.store32(t->pcr + pcr::kTlsPtr, tls);
        g_.store32(t->pcr + pcr::kCurrentThread, t->kthread);
        std::lock_guard<std::mutex> l(lock_);
        t->id = ++next_id_;
        g_.store32(t->kthread + kthread::kThreadId, t->id);
        objects_.emplace_back(t);
        by_guest_[t->kthread] = t;
        add_handle_locked(t);
        return t;
    }

    void run(HostThread *t, u32 start, u32 context)
    {
        {
            std::unique_lock<std::mutex> l(lock_);
            wake_.wait(l, [&] { return g_.load8(t->kthread + kthread::kSuspendCount) == 0; });
            t->started = true;
        }
        current_ = t;
        u32 exit_code = 0;
        try {
            auto it = code.find(start);
            if (it != code.end())
                it->second(caller_for(t), context);
        } catch (const HostExit &e) {
            exit_code = e.code;
        }
        // XThread::Exit: terminated, signalled, the exit status.
        g_.store8(t->kthread + kthread::kTerminated, 1);
        g_.store32(t->kthread + kthread::kSignalState, 1);
        g_.store32(t->kthread + kthread::kExitStatus, exit_code);
        current_ = nullptr;
        u32 own;
        {
            std::lock_guard<std::mutex> l(lock_);
            own = t->handles.empty() ? 0 : t->handles[0];
        }
        release_handle(own);
    }

    u32 translate_locked(u32 handle)
    {
        if (handle == kCurrentThreadHandle)
            return current_ && !current_->handles.empty() ? current_->handles[0] : 0;
        return handle;
    }
    HostObject *lookup_locked(u32 handle)
    {
        handle = translate_locked(handle);
        if (handle < kHandleBase || handle >= kHandleLimit)
            return nullptr;
        const u32 slot = (handle - kHandleBase) >> 2;
        return slot < table_.size() ? table_[slot].object : nullptr;
    }
    bool give_locked(HostObject *o, Found *out)
    {
        o->refs++;
        out->token = o;
        out->type = o->type;
        out->raw_type = o->raw_type;
        out->guest = o->guest;
        return true;
    }
    u32 add_handle_locked(HostObject *o)
    {
        table_.push_back({o, 1});
        const u32 h = kHandleBase + u32(table_.size() - 1) * 4;
        o->handles.push_back(h);
        return h;
    }
    u32 remove_locked(u32 handle)
    {
        if (handle < kHandleBase || handle >= kHandleLimit)
            return kStatusInvalidHandle;
        const u32 slot = (handle - kHandleBase) >> 2;
        if (slot >= table_.size() || !table_[slot].object)
            return kStatusInvalidHandle;
        HostObject *o = table_[slot].object;
        table_[slot] = {};
        for (auto it = o->handles.begin(); it != o->handles.end(); ++it) {
            if (*it == handle) {
                o->handles.erase(it);
                break;
            }
        }
        return kStatusSuccess;
    }

    Guest g_;
    std::mutex log_lock_;  // create_thread is called from several threads at once
    std::mutex lock_;
    std::condition_variable wake_;
    std::vector<std::unique_ptr<HostObject>> objects_;
    std::vector<Entry> table_;
    std::map<u32, HostObject *> by_guest_;
    u32 next_ = 0x200000;
    u32 next_id_ = 0;
};

inline thread_local HostThread *HostRuntime::current_ = nullptr;

}  // namespace bf::platform::threads::test
