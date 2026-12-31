// Host tests of the platform core threads group (task T-0037). They run without the game and without ReXGlue,
// on a block of fake guest memory, with real host threads (tests/host_runtime.h). Every expected value is what
// ReXGlue's entry, or Reborn's replacement, gives (see the comments in threads_entries.cpp). Build and run:
// tests/run.sh (Linux) or tests/run.ps1 (Windows).

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "host_runtime.h"

using namespace bf::platform::threads;
using bf::platform::threads::test::HostObject;
using bf::platform::threads::test::HostRuntime;
using bf::platform::threads::test::HostThread;

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        ++g_checks;                                                                    \
        if (!(cond)) {                                                                 \
            ++g_failures;                                                              \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                \
        }                                                                              \
    } while (0)

std::vector<u32> g_memory(2 * 1024 * 1024);  // 8 MB
Guest g_guest{reinterpret_cast<u8 *>(g_memory.data())};

constexpr u32 kOut = 0x100000;  // out values of the entries
constexpr u32 kStart = 0x82001000;

void store64(u32 addr, u64 v)
{
    g_guest.store32(addr, u32(v >> 32));
    g_guest.store32(addr + 4, u32(v));
}

bool wait_for(const std::function<bool()> &done)
{
    for (int i = 0; i < 2000; ++i) {
        if (done())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

bool has(const std::vector<std::string> &v, const std::string &s)
{
    for (const auto &x : v)
        if (x == s)
            return true;
    return false;
}

void test_cpu_of_affinity()
{
    CHECK(cpu_of_affinity(0x01) == 0);
    CHECK(cpu_of_affinity(0x04) == 2);
    CHECK(cpu_of_affinity(0x20) == 5);
    CHECK(cpu_of_affinity(0x06) == 2);  // the highest bit
    CHECK(cpu_of_affinity(0x3F) == 5);
    // No processor of the console.
    CHECK(cpu_of_affinity(0) == kNoCpu);
    CHECK(cpu_of_affinity(0x40) == kNoCpu);
    CHECK(cpu_of_affinity(0x41) == kNoCpu);
    CHECK(cpu_of_affinity(0x80000000) == kNoCpu);
}

void test_create(HostRuntime &rt, const Caller &c)
{
    std::atomic<u32> seen{0};
    rt.code[kStart] = [&](const Caller &, u32 context) { seen = context; };

    // Stack size: 0 takes the executable's, then rounded up to 4 KB with 16 KB at least.
    rt.log.clear();
    std::memset(g_guest.ptr(kOut), 0, 16);
    u32 r = ex_create_thread(c, kOut, 0, kOut + 4, 0, kStart, 0x1234, 0);
    CHECK(r == kStatusSuccess);
    CHECK(rt.log.size() == 1 && rt.log[0] == "create stack 40000 start 82001000 context 1234 flags 0 process 1000");
    const u32 handle = g_guest.load32(kOut);
    CHECK(handle >= test::kHandleBase && handle < test::kHandleLimit);
    HostThread *t = rt.thread_of_handle(handle);
    CHECK(t != nullptr);
    CHECK(t && g_guest.load32(kOut + 4) == t->id);
    CHECK(wait_for([&] { return seen.load() == 0x1234; }));
    CHECK(t && wait_for([&] { return g_guest.load32(t->kthread + kthread::kSignalState) == 1; }));
    // The thread's own handle reference is gone once it exited; the creator's stays until NtClose.
    CHECK(wait_for([&] { return rt.handle_count(handle) == 1; }));
    CHECK(nt_close(c, handle) == kStatusSuccess);
    CHECK(rt.handle_count(handle) == 0);
    CHECK(nt_close(c, handle) == kStatusInvalidHandle);

    rt.log.clear();
    ex_create_thread(c, 0, 0x1001, 0, 0, 0x82009999, 0, 0);
    CHECK(rt.log.size() == 1 && rt.log[0].rfind("create stack 4000 ", 0) == 0);
    rt.log.clear();
    ex_create_thread(c, 0, 0x5001, 0, 0, 0x82009999, 0, 0);
    CHECK(rt.log.size() == 1 && rt.log[0].rfind("create stack 6000 ", 0) == 0);
    rt.log.clear();
    ex_create_thread(c, 0, 0x10000, 0, 0, 0x82009999, 0, 0);
    CHECK(rt.log.size() == 1 && rt.log[0].rfind("create stack 10000 ", 0) == 0);

    // Flag 0x80: the handle out gets the KTHREAD. Flag 2: the system process, with ReXGlue's warning.
    rt.warnings.clear();
    rt.log.clear();
    std::memset(g_guest.ptr(kOut), 0, 16);
    r = ex_create_thread(c, kOut, 0x8000, kOut + 4, 0, 0x82009999, 0, kCreateReturnObject | kCreateSystemThread);
    CHECK(r == kStatusSuccess);
    CHECK(rt.log.size() == 1 && rt.log[0] == "create stack 8000 start 82009999 context 0 flags 82 process 1100");
    CHECK(has(rt.warnings, "[ExCreateThread] Guest is creating a system thread!"));
    const u32 object = g_guest.load32(kOut);
    CHECK(object >= 0x200000 && object < 0x800000);
    CHECK(g_guest.load8(object + kthread::kType) == kThreadObjectType);
    CHECK(g_guest.load32(kOut + 4) == g_guest.load32(object + kthread::kThreadId));

    // A failure is passed through and nothing is written.
    g_guest.store32(kOut, 0xAAAAAAAA);
    g_guest.store32(kOut + 4, 0xBBBBBBBB);
    rt.next_create_status = kStatusNoMemory;
    CHECK(ex_create_thread(c, kOut, 0, kOut + 4, 0, kStart, 0, 0) == kStatusNoMemory);
    CHECK(g_guest.load32(kOut) == 0xAAAAAAAA && g_guest.load32(kOut + 4) == 0xBBBBBBBB);
    rt.join_all();
}

void test_suspend_resume_exit(HostRuntime &rt, const Caller &c)
{
    std::atomic<int> ran{0};
    constexpr u32 kExiter = 0x82002000;
    rt.code[kExiter] = [&](const Caller &tc, u32 context) {
        ran++;
        ex_terminate_thread(tc, context);
        ran += 100;  // never reached
    };
    // Suspended: it waits until NtResumeThread, which gives the previous count 1.
    std::memset(g_guest.ptr(kOut), 0, 16);
    CHECK(ex_create_thread(c, kOut, 0, 0, 0, kExiter, 0x77, kCreateSuspended) == kStatusSuccess);
    const u32 handle = g_guest.load32(kOut);
    HostThread *t = rt.thread_of_handle(handle);
    CHECK(t && g_guest.load8(t->kthread + kthread::kSuspendCount) == 1);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK(ran.load() == 0);
    g_guest.store32(kOut + 8, 0xFFFFFFFF);
    CHECK(nt_resume_thread(c, handle, kOut + 8) == kStatusSuccess);
    CHECK(g_guest.load32(kOut + 8) == 1);
    CHECK(wait_for([&] { return ran.load() == 1 && g_guest.load32(t->kthread + kthread::kSignalState) == 1; }));
    CHECK(t && g_guest.load32(t->kthread + kthread::kExitStatus) == 0x77);
    CHECK(t && g_guest.load8(t->kthread + kthread::kTerminated) == 1);
    rt.join_all();
    CHECK(ran.load() == 1);
    // A second resume: the count stays 0 and 0 is given.
    g_guest.store32(kOut + 8, 0xFFFFFFFF);
    CHECK(nt_resume_thread(c, handle, kOut + 8) == kStatusSuccess);
    CHECK(g_guest.load32(kOut + 8) == 0);

    // Unknown handle: invalid, a warning, and 0 written to the count.
    rt.warnings.clear();
    g_guest.store32(kOut + 8, 0xFFFFFFFF);
    CHECK(nt_resume_thread(c, 0xF5FFFFF0, kOut + 8) == kStatusInvalidHandle);
    CHECK(g_guest.load32(kOut + 8) == 0);
    CHECK(has(rt.warnings, "[NtResumeThread] handle=F5FFFFF0 NOT FOUND"));
    CHECK(nt_resume_thread(c, 0xF5FFFFF0, 0) == kStatusInvalidHandle);
    // A handle of another kind is not a thread.
    const u32 ev = rt.add_object(ObjectType::kEvent, 2, 0x5000);
    CHECK(nt_resume_thread(c, ev, 0) == kStatusInvalidHandle);

    // KeResumeThread by the KTHREAD address.
    ran = 0;
    std::memset(g_guest.ptr(kOut), 0, 16);
    CHECK(ex_create_thread(c, kOut, 0, 0, 0, kExiter, 5, kCreateSuspended | kCreateReturnObject) == kStatusSuccess);
    const u32 object = g_guest.load32(kOut);
    CHECK(ke_resume_thread(c, object) == kStatusSuccess);
    CHECK(wait_for([&] { return ran.load() == 1; }));
    rt.join_all();
    CHECK(g_guest.load32(object + kthread::kExitStatus) == 5);
    rt.warnings.clear();
    CHECK(ke_resume_thread(c, 0x7F0000) == kStatusInvalidHandle);
    CHECK(has(rt.warnings, "[KeResumeThread] ptr=007F0000 NOT FOUND"));
    CHECK(ke_resume_thread(c, 0x5000) == kStatusInvalidHandle);  // an event's object is not a thread
}

void test_priority_affinity(HostRuntime &rt, const Caller &c, HostThread *self)
{
    const u32 k = self->kthread;
    self->host_class = 0;
    CHECK(ke_set_base_priority_thread(c, k, 0x23) == 0);
    CHECK(g_guest.load8(k + kthread::kPriority) == 31);
    CHECK(self->increment == 0x23 && self->host_class == 2);
    CHECK(ke_set_base_priority_thread(c, k, 0x12) == 2);  // the previous host class
    CHECK(g_guest.load8(k + kthread::kPriority) == 18);
    CHECK(self->host_class == 1);
    CHECK(ke_set_base_priority_thread(c, k, u32(-5)) == 1);
    CHECK(g_guest.load8(k + kthread::kPriority) == 0);
    CHECK(self->increment == -5 && self->host_class == 0);
    CHECK(ke_set_base_priority_thread(c, k, u32(-0x23)) == 0);
    CHECK(self->host_class == -2);
    CHECK(ke_set_base_priority_thread(c, k, 7) == u32(-2));
    CHECK(g_guest.load8(k + kthread::kPriority) == 7);
    // Not a thread: 0, nothing written.
    CHECK(ke_set_base_priority_thread(c, 0x7F0000, 3) == 0);
    CHECK(g_guest.load8(0x7F0000 + kthread::kPriority) == 0);

    // Affinity: 0 is refused before anything else.
    g_guest.store32(kOut, 0xCCCCCCCC);
    CHECK(ke_set_affinity_thread(c, k, 0, kOut) == kStatusInvalidParameter);
    CHECK(g_guest.load32(kOut) == 0xCCCCCCCC);
    rt.warnings.clear();
    CHECK(ke_set_affinity_thread(c, 0x7F0000, 1, kOut) == kStatusInvalidHandle);
    CHECK(g_guest.load32(kOut) == 0xCCCCCCCC);
    CHECK(rt.warnings.size() == 1);
    g_guest.store8(k + kthread::kCurrentCpu, 3);
    CHECK(ke_set_affinity_thread(c, k, 0x04, kOut) == kStatusSuccess);
    CHECK(g_guest.load32(kOut) == 0x08);  // 1 << the old cpu
    CHECK(g_guest.load8(k + kthread::kCurrentCpu) == 2);
    CHECK(g_guest.load8(self->pcr + pcr::kCurrentCpu) == 2);
    CHECK(self->last_affinity_cpu == 2 && self->affinity_calls == 1);
    CHECK(ke_set_affinity_thread(c, k, 0x30, 0) == kStatusSuccess);  // no pointer: nothing written
    CHECK(g_guest.load8(k + kthread::kCurrentCpu) == 5);
    // A bit past the six processors: refused, and nothing is written.
    const int calls = self->affinity_calls;
    g_guest.store32(kOut, 0xCCCCCCCC);
    CHECK(ke_set_affinity_thread(c, k, 0x100, kOut) == kStatusInvalidParameter);
    CHECK(ke_set_affinity_thread(c, k, 0x41, kOut) == kStatusInvalidParameter);
    CHECK(g_guest.load32(kOut) == 0xCCCCCCCC);
    CHECK(g_guest.load8(k + kthread::kCurrentCpu) == 5 && self->affinity_calls == calls);
    CHECK(ke_set_affinity_thread(c, k, 0x01, kOut) == kStatusSuccess);
    CHECK(g_guest.load32(kOut) == 0x20 && g_guest.load8(k + kthread::kCurrentCpu) == 0);
}

void test_delay(HostRuntime &rt, const Caller &c, HostThread *self)
{
    // SDK 0.12's rules (task T-0251): KeDelayExecutionThread_entry and KernelThread::Delay of Reborn 0.4.8.7.
    using V = std::vector<std::string>;
    constexpr u32 kInterval = kOut + 0x40;
    constexpr u64 kLongestUs = 0xFFFFFFFEull * 1000;
    // DelayFromTicks: microseconds rounded up (the values of SDK 0.12's own timeout_test.cpp).
    CHECK(delay_us_from_ticks(&rt, 0) == 0);
    CHECK(delay_us_from_ticks(&rt, -1) == 1);
    CHECK(delay_us_from_ticks(&rt, -10) == 1);
    CHECK(delay_us_from_ticks(&rt, -11) == 2);
    CHECK(delay_us_from_ticks(&rt, -5000) == 500);
    CHECK(delay_us_from_ticks(&rt, -15000) == 1500);
    CHECK(delay_us_from_ticks(&rt, -10000) == 1000);  // the game's Sleep(1)
    // The longest: the largest relative value, and the smallest one, which no longer wraps; both cut to
    // 0xFFFFFFFE ms. The game's Sleep(INFINITE) passes the smallest one.
    CHECK(delay_us_from_ticks(&rt, i64(0x8000000000000001ull)) == kLongestUs);
    CHECK(delay_us_from_ticks(&rt, i64(0x8000000000000000ull)) == kLongestUs);
    CHECK(delay_us_from_ticks(&rt, -i64(kLongestUs) * 10) == kLongestUs);
    CHECK(delay_us_from_ticks(&rt, -i64(kLongestUs) * 10 + 10) == kLongestUs - 1);
    // An absolute (positive) time: 0, SDK 0.10's rule, kept because the game never passes one.
    CHECK(delay_us_from_ticks(&rt, 132000000000000000ll) == 0);
    // The scale works on the ticks, and the rounding comes after it: 15 ticks at 1.5 are 22, so 3 us.
    rt.scale_num = 3;
    rt.scale_den = 2;
    CHECK(delay_us_from_ticks(&rt, -15) == 3);
    CHECK(delay_us_from_ticks(&rt, -20000) == 3000);
    rt.scale_num = rt.scale_den = 1;

    // Relative 5 ms, not alertable: a yield, then the sleep in microseconds.
    store64(kInterval, u64(-50000));
    rt.log.clear();
    CHECK(ke_delay_execution_thread(c, 1, 0, kInterval) == kStatusSuccess);
    CHECK((rt.log == V{"scale_ticks -50000", "term", "yield", "sleep_for_us 5000", "term"}));
    // Under a millisecond is no longer 0: 9999 ticks sleep 1000 us.
    store64(kInterval, u64(-9999));
    rt.log.clear();
    ke_delay_execution_thread(c, 1, 0, kInterval);
    CHECK((rt.log == V{"scale_ticks -9999", "term", "yield", "sleep_for_us 1000", "term"}));
    // 0 at normal priority (increment 0 > -1): a yield.
    self->increment = 0;
    store64(kInterval, 0);
    rt.log.clear();
    CHECK(ke_delay_execution_thread(c, 1, 0, kInterval) == kStatusSuccess);
    CHECK((rt.log == V{"scale_ticks 0", "term", "yield", "term"}));
    // An increment at or below the platform's below normal value: a 100 us sleep.
    self->increment = -1;
    rt.log.clear();
    ke_delay_execution_thread(c, 1, 0, kInterval);
    CHECK((rt.log == V{"scale_ticks 0", "term", "sleep_us 100", "term"}));
    // Linux's constant is 8, so increment 0 sleeps there too.
    self->increment = 0;
    rt.below_normal = 8;
    rt.log.clear();
    ke_delay_execution_thread(c, 1, 0, kInterval);
    CHECK((rt.log == V{"scale_ticks 0", "term", "sleep_us 100", "term"}));
    rt.below_normal = -1;
    // An absolute (positive) time is 0.
    store64(kInterval, 132000000000000000ull);
    rt.log.clear();
    ke_delay_execution_thread(c, 1, 0, kInterval);
    CHECK((rt.log == V{"scale_ticks 0", "term", "yield", "term"}));
    // Sleep(INFINITE): the smallest value, cut to the longest sleep.
    store64(kInterval, 0x8000000000000000ull);
    rt.log.clear();
    ke_delay_execution_thread(c, 1, 0, kInterval);
    CHECK((rt.log == V{"scale_ticks " + std::to_string(-i64(0x7FFFFFFFFFFFFFFFull)), "term", "yield",
                       "sleep_for_us " + std::to_string(kLongestUs), "term"}));

    // Alertable with no user APC queued: an alertable sleep, even for 0, and the result.
    store64(kInterval, u64(-20000));
    rt.log.clear();
    CHECK(ke_delay_execution_thread(c, 1, 1, kInterval) == kStatusSuccess);
    CHECK((rt.log == V{"pending 0", "scale_ticks -20000", "term", "alertable_us 2000", "term"}));
    rt.next_alerted = true;
    rt.log.clear();
    CHECK(ke_delay_execution_thread(c, 1, 1, kInterval) == kStatusUserApc);
    CHECK((rt.log == V{"pending 0", "scale_ticks -20000", "term", "alertable_us 2000", "term", "apcs"}));
    store64(kInterval, 0);
    rt.log.clear();
    CHECK(ke_delay_execution_thread(c, 1, 1, kInterval) == kStatusSuccess);
    CHECK((rt.log == V{"pending 0", "scale_ticks 0", "term", "alertable_us 0", "term"}));
    // A user APC already queued: delivered, and STATUS_USER_APC at once, with no sleep and no read of the
    // interval (its pointer may be anything).
    rt.pending_apcs = true;
    rt.log.clear();
    CHECK(ke_delay_execution_thread(c, 1, 1, 0xFFFFFFF8) == kStatusUserApc);
    CHECK((rt.log == V{"pending 1", "apcs"}));
    // Not alertable: a queued APC changes nothing, and nobody asks.
    store64(kInterval, u64(-10000));
    rt.log.clear();
    CHECK(ke_delay_execution_thread(c, 1, 0, kInterval) == kStatusSuccess);
    CHECK((rt.log == V{"scale_ticks -10000", "term", "yield", "sleep_for_us 1000", "term"}));
    rt.pending_apcs = false;

    rt.log.clear();
    CHECK(nt_yield_execution(c) == kStatusSuccess);
    CHECK((rt.log == std::vector<std::string>{"yield"}));
}

void test_process_type(const Caller &c, HostThread *self)
{
    g_guest.store8(self->kthread + kthread::kProcessType, 1);
    g_guest.store8(c.pcr + pcr::kProcessTypeInDpc, 2);
    g_guest.store32(c.pcr + pcr::kDpcActive, 0);
    CHECK(ke_get_current_process_type(c) == 1);
    g_guest.store32(c.pcr + pcr::kDpcActive, 1);
    CHECK(ke_get_current_process_type(c) == 2);
    g_guest.store32(c.pcr + pcr::kDpcActive, 0x100);  // any bit of the word
    CHECK(ke_get_current_process_type(c) == 2);
    g_guest.store32(c.pcr + pcr::kDpcActive, 0);
    g_guest.store8(self->kthread + kthread::kProcessType, 0);
    CHECK(ke_get_current_process_type(c) == 0);
}

void test_reference(HostRuntime &rt, const Caller &c, HostThread *self)
{
    const u32 self_handle = self->handles[0];
    // The current thread pseudo handle.
    g_guest.store32(kOut, 0);
    CHECK(ob_reference_object_by_handle(c, kCurrentThreadHandle, 0, kOut) == kStatusSuccess);
    CHECK(g_guest.load32(kOut) == self->kthread);
    CHECK(rt.handle_count(self_handle) == 2);
    // The right type object, then the wrong one (no reference taken), then none.
    CHECK(ob_reference_object_by_handle(c, self_handle, rt.globals + 0x00, kOut) == kStatusSuccess);
    CHECK(rt.handle_count(self_handle) == 3);
    g_guest.store32(kOut, 0x11111111);
    CHECK(ob_reference_object_by_handle(c, self_handle, rt.globals + 0x10, kOut) == kStatusObjectTypeMismatch);
    CHECK(g_guest.load32(kOut) == 0x11111111);
    CHECK(rt.handle_count(self_handle) == 3);
    CHECK(ob_reference_object_by_handle(c, self_handle, 0, 0) == kStatusSuccess);  // no out pointer
    CHECK(rt.handle_count(self_handle) == 4);
    // A kind with no type object passes any type pointer.
    const u32 file = rt.add_object(ObjectType::kOther, 3, 0x6000);
    CHECK(ob_reference_object_by_handle(c, file, 0x12345678, kOut) == kStatusSuccess);
    CHECK(g_guest.load32(kOut) == 0x6000);
    CHECK(ob_reference_object_by_handle(c, 0xF5FFFF00, 0, kOut) == kStatusInvalidHandle);
    CHECK(ob_reference_object_by_handle(c, 0xF4000010, 0, kOut) == kStatusInvalidHandle);  // a sync handle
    CHECK(ob_reference_object_by_handle(c, 0xF8000004, 0, kOut) == kStatusInvalidHandle);

    // ObDereferenceObject gives the references back, one each, and always returns 0.
    CHECK(ob_dereference_object(c, self->kthread) == 0);
    CHECK(rt.handle_count(self_handle) == 3);
    CHECK(ob_dereference_object(c, self->kthread) == 0);
    CHECK(ob_dereference_object(c, self->kthread) == 0);
    CHECK(rt.handle_count(self_handle) == 1);
    CHECK(ob_dereference_object(c, kDummyObject) == 0);
    CHECK(ob_dereference_object(c, 0) == 0);
    CHECK(ob_dereference_object(c, 0x7F0000) == 0);  // nothing there
    CHECK(rt.handle_count(self_handle) == 1);

    // Reborn's fix, case 1: the object found for the pointer has another guest address.
    const u32 ev = rt.add_object(ObjectType::kEvent, 2, 0x5100);
    HostObject *evo = rt.object_of_handle(ev);
    rt.set_guest(evo, 0x5200, 0x5100);
    rt.warnings.clear();
    CHECK(ob_dereference_object(c, 0x5200) == 0);
    CHECK(rt.handle_count(ev) == 1);
    CHECK(has(rt.warnings,
              "BF kernel: ObDereferenceObject(00005200) skipped, the struct's handle " + [&] {
                  char b[16];
                  std::snprintf(b, sizeof(b), "%08X", ev);
                  return std::string(b);
              }() + " now names an object of type 2"));
    // Case 2: its first handle now names another object.
    const u32 other = rt.add_object(ObjectType::kEvent, 2, 0x5300);
    const u32 ev2 = rt.add_object(ObjectType::kEvent, 2, 0x5400);
    rt.set_first_handle(rt.object_of_handle(ev2), other);
    rt.warnings.clear();
    CHECK(ob_dereference_object(c, 0x5400) == 0);
    CHECK(rt.handle_count(other) == 1 && rt.handle_count(ev2) == 1);
    CHECK(rt.warnings.size() == 1 && rt.warnings[0].find("now names another object") != std::string::npos);
    // The trace line of BF_HANDLE_TRACE=1.
    rt.trace = true;
    rt.infos.clear();
    ob_reference_object_by_handle(c, ev, 0, 0);
    Caller traced = c;
    traced.lr = 0x82123456;
    CHECK(ob_dereference_object(traced, 0x5100) == 0);
    CHECK(rt.infos.size() == 1 && rt.infos[0].find("BF HANDLE ObDereferenceObject 00005100 type 2 handle ") == 0 &&
          rt.infos[0].find("(lr 82123456)") != std::string::npos);
    rt.trace = false;
    // A guest object of the sync group (its mark at +8): left alone.
    g_guest.store32(0x5800 + 8, bf::platform::sync::kOurSignature);
    const u32 marked = rt.add_object(ObjectType::kEvent, 2, 0x5800);
    ob_reference_object_by_handle(c, marked, 0, 0);
    CHECK(rt.handle_count(marked) == 2);
    CHECK(ob_dereference_object(c, 0x5800) == 0);
    CHECK(rt.handle_count(marked) == 2);
}

std::vector<u32> g_sync_closed;

void test_handles(HostRuntime &rt, const Caller &c, HostThread *self)
{
    const u32 self_handle = self->handles[0];
    // Duplicate of the current thread: a new handle to the same thread.
    g_guest.store32(kOut, 0);
    CHECK(nt_duplicate_object(c, kCurrentThreadHandle, kOut, 0) == kStatusSuccess);
    const u32 dup = g_guest.load32(kOut);
    CHECK(dup != self_handle && rt.thread_of_handle(dup) == self);
    CHECK(nt_close(c, dup) == kStatusSuccess);
    CHECK(rt.thread_of_handle(dup) == nullptr);
    // Unknown handle: invalid, and the out value is X_INVALID_HANDLE_VALUE.
    CHECK(nt_duplicate_object(c, 0xF5FFFF00, kOut, 0) == kStatusInvalidHandle);
    CHECK(g_guest.load32(kOut) == kInvalidHandleValue);
    // DUPLICATE_CLOSE_SOURCE removes the source whatever its count.
    const u32 ev = rt.add_object(ObjectType::kEvent, 2, 0x5900);
    ob_reference_object_by_handle(c, ev, 0, 0);
    CHECK(rt.handle_count(ev) == 2);
    CHECK(nt_duplicate_object(c, ev, 0, 1) == kStatusSuccess);  // no out pointer
    CHECK(rt.handle_count(ev) == 0);
    CHECK(rt.object_of_handle(ev) == nullptr);
    // Close: a count per handle.
    const u32 ev2 = rt.add_object(ObjectType::kEvent, 2, 0x5A00);
    ob_reference_object_by_handle(c, ev2, 0, 0);
    CHECK(nt_close(c, ev2) == kStatusSuccess && rt.handle_count(ev2) == 1);
    CHECK(nt_close(c, ev2) == kStatusSuccess && rt.handle_count(ev2) == 0);
    CHECK(nt_close(c, ev2) == kStatusInvalidHandle);
    CHECK(nt_close(c, 0) == kStatusInvalidHandle);
    CHECK(nt_close(c, kCurrentThreadHandle) == kStatusInvalidHandle);  // ReleaseHandle does not translate

    // Sync handles: without the sync hook they go to the runtime, which does not know them.
    CHECK(nt_close(c, 0xF4000010) == kStatusInvalidHandle);
    sync_hooks().close = [](u32 h) {
        g_sync_closed.push_back(h);
        return kStatusSuccess;
    };
    CHECK(nt_close(c, 0xF4000010) == kStatusSuccess);
    CHECK(g_sync_closed.size() == 1 && g_sync_closed[0] == 0xF4000010);
    CHECK(nt_close(c, 0xF4000013) == kStatusInvalidHandle);  // not a multiple of 4: not a sync handle
    g_guest.store32(kOut, 0);
    CHECK(nt_duplicate_object(c, 0xF4000020, kOut, 0) == kStatusInvalidHandle);
    CHECK(g_guest.load32(kOut) == kInvalidHandleValue);
    CHECK(g_sync_closed.size() == 1);
    CHECK(nt_duplicate_object(c, 0xF4000020, kOut, 1) == kStatusInvalidHandle);
    CHECK(g_sync_closed.size() == 2 && g_sync_closed[1] == 0xF4000020);
    // A duplicate of an event's handle is a handle of its own to the same event.
    bf::platform::sync::Dispatcher &d = bf::platform::sync::dispatcher();
    const u32 event = d.create_event(true, false, "");
    CHECK(nt_duplicate_object(c, event, kOut, 0) == kStatusSuccess);
    const u32 copy = g_guest.load32(kOut);
    CHECK(copy != event && d.lookup_handle(copy) && d.lookup_handle(copy) == d.lookup_handle(event));
    CHECK(g_sync_closed.size() == 2);
    // With option 1 the source closes. Without a place for the new handle only that happens.
    CHECK(nt_duplicate_object(c, event, kOut, 1) == kStatusSuccess);
    CHECK(g_sync_closed.size() == 3 && g_sync_closed[2] == event);
    CHECK(nt_duplicate_object(c, copy, 0, 1) == kStatusSuccess);
    CHECK(g_sync_closed.size() == 4 && g_sync_closed[3] == copy);
    sync_hooks().close = nullptr;

    // The two stubs: r3 back and ReXGlue's warning.
    rt.warnings.clear();
    CHECK(ob_reference_object(c, 0x12345678) == 0x12345678);
    CHECK(ob_is_title_object(c, 0x9ABC) == 0x9ABC);
    CHECK((rt.warnings == std::vector<std::string>{"__imp__ObReferenceObject STUB", "__imp__ObIsTitleObject STUB"}));
}

// Many threads at once: create, resume, reference, dereference and close from several host threads.
void test_stress(HostRuntime &rt)
{
    constexpr u32 kWorker = 0x82003000;
    std::atomic<int> done{0};
    rt.code[kWorker] = [&](const Caller &tc, u32 context) {
        // Each worker references itself and gives it back, then exits with its context.
        for (int i = 0; i < 50; ++i) {
            ob_reference_object_by_handle(tc, kCurrentThreadHandle, 0, 0);
            const u32 self = tc.g.load32(tc.pcr + pcr::kCurrentThread);
            ob_dereference_object(tc, self);
        }
        done++;
        ex_terminate_thread(tc, context);
    };
    std::vector<std::thread> makers;
    std::atomic<int> bad{0};
    for (int m = 0; m < 4; ++m) {
        makers.emplace_back([&, m] {
            HostThread *me = rt.adopt_current();
            Caller c = rt.caller_for(me);
            const u32 out = kOut + 0x100 + u32(m) * 0x10;
            for (int i = 0; i < 25; ++i) {
                if (ex_create_thread(c, out, 0, 0, 0, kWorker, u32(m * 100 + i), kCreateSuspended) != kStatusSuccess)
                    bad++;
                const u32 h = c.g.load32(out);
                if (nt_resume_thread(c, h, 0) != kStatusSuccess)
                    bad++;
                if (nt_close(c, h) != kStatusSuccess)
                    bad++;
            }
        });
    }
    for (auto &t : makers)
        t.join();
    CHECK(wait_for([&] { return done.load() == 100; }));
    rt.join_all();
    CHECK(bad.load() == 0);
    CHECK(done.load() == 100);
}

void test_delay_defaults(const Caller &base, HostThread *self)
{
    using V = std::vector<std::string>;
    // A runtime that gives none of SDK 0.12's delay calls (the loader's, port/app's): the defaults of Runtime.
    HostRuntime rt(g_guest);
    rt.defaults = true;
    Caller c = base;
    c.rt = &rt;
    rt.pending_apcs = true;  // not asked: the default says no APC is queued
    self->increment = 0;
    constexpr u32 kInterval = kOut + 0x48;
    // The defaults: no scale, the sleep in microseconds while it fits sleep_us, then whole milliseconds rounded
    // up, and an alertable sleep in whole milliseconds rounded up.
    store64(kInterval, u64(-15000));
    CHECK(ke_delay_execution_thread(c, 1, 0, kInterval) == kStatusSuccess);
    CHECK((rt.log == V{"term", "yield", "sleep_us 1500", "term"}));
    rt.log.clear();
    CHECK(ke_delay_execution_thread(c, 1, 1, kInterval) == kStatusSuccess);
    CHECK((rt.log == V{"term", "alertable 2", "term"}));
    store64(kInterval, 0x8000000000000000ull);
    rt.log.clear();
    ke_delay_execution_thread(c, 1, 0, kInterval);
    CHECK((rt.log == V{"term", "yield", "sleep_ms 4294967294", "term"}));
    rt.log.clear();
    ke_delay_execution_thread(c, 1, 1, kInterval);
    CHECK((rt.log == V{"term", "alertable 4294967294", "term"}));
    CHECK(Runtime::whole_ms_up(0) == 0);
    CHECK(Runtime::whole_ms_up(1) == 1);
    CHECK(Runtime::whole_ms_up(1000) == 1);
    CHECK(Runtime::whole_ms_up(1001) == 2);
    CHECK(Runtime::whole_ms_up(0xFFFFFFFFull * 1000) == 0xFFFFFFFEu);
}

}  // namespace

int main()
{
    HostRuntime rt(g_guest);
    // The two processes and their type byte (KPROCESS, as the host runtime reads it).
    g_guest.store8(rt.title + 0x18, 1);
    g_guest.store8(rt.system + 0x18, 2);
    HostThread *self = rt.adopt_current();
    const Caller c = rt.caller_for(self);

    test_cpu_of_affinity();
    test_create(rt, c);
    test_suspend_resume_exit(rt, c);
    test_priority_affinity(rt, c, self);
    test_delay(rt, c, self);
    test_delay_defaults(c, self);
    test_process_type(c, self);
    test_reference(rt, c, self);
    test_handles(rt, c, self);
    test_stress(rt);

    std::printf("threads tests: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
