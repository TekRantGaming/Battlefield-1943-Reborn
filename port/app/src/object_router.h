// One threads::Runtime for Reborn's layer over the two tables of objects this program has (task T-0166): the
// kernel state's (threads and modules, handles from 0xF8000004 up, task T-0165) and the sync group's (events,
// semaphores and mutants, handles 0xF4000000 to 0xF4FFFFFC, task T-0036). Thread calls go to the kernel
// state's runtime. The token of a Found says which table its object is in, and every Found of one object has the same
// one (object_router.cpp).
#pragma once

#include <bf/loader/start/kernel_state.h>

#include "platform/core/sync/sync_core.h"
#include "platform/core/threads/threads_entries.h"

namespace bf::app
{

namespace th = bf::platform::threads;
using th::i32;
using th::u32;

class ObjectRouter final : public th::Runtime
{
public:
    explicit ObjectRouter(bf::loader::start::KernelState &kernel) : inner_(kernel.runtime()) {}

    // The numbers of XObject::Type in port/reborn/include/bf/reborn/kernel.h (docs/reborn-on-runtime.md, point 7).
    static constexpr u32 kTypeEvent = 2;
    static constexpr u32 kTypeModule = 5;
    static constexpr u32 kTypeMutant = 6;
    static constexpr u32 kTypeSemaphore = 8;
    static constexpr u32 kTypeThread = 12;

    u32 title_process() override { return inner_.title_process(); }
    u32 system_process() override { return inner_.system_process(); }
    u32 default_stack_size() override { return inner_.default_stack_size(); }
    u32 create_thread(const th::CreateParams &p, u32 *handle, u32 *kthread, u32 *thread_id) override
    {
        return inner_.create_thread(p, handle, kthread, thread_id);
    }
    u32 exit_current_thread(u32 exit_code) override { return inner_.exit_current_thread(exit_code); }
    bool find_thread_by_handle(u32 handle, th::Found *out) override;
    u32 resume_thread(const th::Found &thread, u32 *previous) override;
    u32 thread_pcr(const th::Found &thread) override;
    i32 host_priority(const th::Found &thread) override;
    void set_priority(const th::Found &thread, i32 increment, th::HostPriority level) override;
    void set_host_affinity(const th::Found &thread, u32 cpu) override;
    i32 current_priority_increment() override { return inner_.current_priority_increment(); }
    i32 below_normal_value() override { return inner_.below_normal_value(); }
    u32 scale_ms(u32 ms) override { return inner_.scale_ms(ms); }
    void check_title_termination() override { inner_.check_title_termination(); }
    void deliver_apcs() override { inner_.deliver_apcs(); }
    bool alertable_sleep_ms(u32 ms) override { return inner_.alertable_sleep_ms(ms); }
    void sleep_us(u32 us) override { inner_.sleep_us(us); }
    void sleep_ms(u32 ms) override { inner_.sleep_ms(ms); }
    void yield() override { inner_.yield(); }
    // SDK 0.12's delay (tasks T-0251, T-0254): the kernel state's runtime gives it.
    bool has_pending_user_apcs() override { return inner_.has_pending_user_apcs(); }
    th::i64 scale_relative_ticks(th::i64 ticks) override { return inner_.scale_relative_ticks(ticks); }
    bool alertable_sleep_for_us(th::u64 us) override { return inner_.alertable_sleep_for_us(us); }
    void sleep_for_us(th::u64 us) override { inner_.sleep_for_us(us); }

    bool find(u32 handle, th::Found *out) override;
    bool find_by_guest(u32 guest, th::Found *out) override;
    u32 first_handle(const th::Found &object) override;
    void retain_handle(const th::Found &object) override;
    void release_handle_of(const th::Found &object) override;
    void drop(const th::Found &object) override;
    u32 type_object(th::ObjectType type) override { return inner_.type_object(type); }
    u32 duplicate_handle(u32 handle, u32 *new_handle) override { return inner_.duplicate_handle(handle, new_handle); }
    u32 remove_handle(u32 handle) override { return inner_.remove_handle(handle); }
    u32 release_handle(u32 handle) override { return inner_.release_handle(handle); }

    // To the program's log. The kernel state's runtime writes them to the error output only.
    void warn(const char *text) override;
    void info(const char *text) override;
    bool handle_trace() override { return inner_.handle_trace(); }

    // The kernel state's own Found inside one of ours.
    static th::Found inner_of(const th::Found &found);

private:
    bool wrap_kernel(const th::Found &inner, th::Found *out);

    th::Runtime &inner_;
};

} // namespace bf::app
