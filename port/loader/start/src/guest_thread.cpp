// Guest threads on real host threads, without ReXGlue (task T-0165): XThread::Create, Execute, Resume and Exit of
// ReXGlue's xthread.cpp, and the threads group's Runtime on them. None of ReXGlue's code is copied.
// docs/loader-start.md.
#include <bf/loader/start/kernel_state.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

#include <bf/runtime/crash_room.h>
#include <bf/runtime/dispatch.h>
#include <bf/runtime/log.h>

#include "platform/core/memory/native/mapped_space.h"
#include "platform/core/threads/host_sleep.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <pthread.h>
#include <sched.h>
#include <unistd.h>
#endif

namespace bf::loader::start {

namespace th = bf::platform::threads;

// The thread block (X_KTHREAD) fields written here, besides those of threads_entries.h.
namespace kt {
constexpr u32 kUnk10 = 0x010;
constexpr u32 kUnk14 = 0x014;
constexpr u32 kWaitBlock = 0x040;      // X_KWAIT_BLOCK wait_timeout_block
constexpr u32 kThreadState = 0x06C;
constexpr u32 kApcLists = 0x074;       // two list heads
constexpr u32 kMayQueueApcs = 0x08B;
constexpr u32 kMsrMask = 0x09C;
constexpr u32 kAPrcbPtr = 0x0C0;
constexpr u32 kAnotherPrcbPtr = 0x0C4;
constexpr u32 kStackAllocBase = 0x0D0;
constexpr u32 kProcessThreads = 0x110;
constexpr u32 kCreateTime = 0x130;
constexpr u32 kExitTime = 0x138;
constexpr u32 kTimerList = 0x144;
constexpr u32 kUnk154 = 0x154;
constexpr u32 kUnk17C = 0x17C;
}  // namespace kt

// The processor control region (X_KPCR) fields written here, besides those of threads_entries.h.
namespace pc {
constexpr u32 kHostStash = 0x038;  // u64 in host order: the host address of the context
}  // namespace pc

constexpr u8 kThreadStateTerminated = 4;

// The frame of a caller that is no guest code, as SDK 0.12 opens it: ten double words, the r1 before it at its foot.
constexpr u32 kLinkageSize = 0x50;
constexpr u32 kHostReturnAddress = 0xBCBCBCBC;

struct HostThreadData {
#if defined(_WIN32)
    HANDLE handle = nullptr;
    DWORD id = 0;
#else
    pthread_t thread{};
    bool made = false;
    bool released = false;  // create() has ended: the thread may run once its suspend count is 0
    std::condition_variable gate;
#endif
    bool joined = false;
};

namespace {

thread_local Thread *t_current = nullptr;

#if defined(_WIN32)
DWORD WINAPI host_entry(void *self)
{
    bf::runtime::keep_crash_room();
    static_cast<Thread *>(self)->run_on_host();
    return 0;
}
#else
void *host_entry(void *self)
{
    bf::runtime::keep_crash_room();
    static_cast<Thread *>(self)->run_on_host();
    return nullptr;
}
#endif

[[noreturn]] void host_exit(int code)
{
#if defined(_WIN32)
    ExitThread(static_cast<DWORD>(code));
#else
    (void)code;
    pthread_exit(nullptr);
#endif
}

unsigned logical_processors()
{
#if defined(_WIN32)
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    return info.dwNumberOfProcessors;
#else
    const long n = sysconf(_SC_NPROCESSORS_ONLN);
    return n > 0 ? static_cast<unsigned>(n) : 1;
#endif
}

using bf::runtime::LogLevel;
using bf::runtime::write_log;

// Names a thread of the PC.
#if defined(_WIN32)
void name_host_thread(HANDLE thread, const std::string &name)
{
    using Call = HRESULT(WINAPI *)(HANDLE, PCWSTR);
    static const Call call = [] {
        HMODULE kernel = GetModuleHandleW(L"kernel32.dll");  // Windows 10 1607 and later have it
        return reinterpret_cast<Call>(
            reinterpret_cast<void *>(kernel ? GetProcAddress(kernel, "SetThreadDescription") : nullptr));
    }();
    wchar_t wide[64];
    const int bytes = static_cast<int>(std::min<std::size_t>(name.size(), 63));
    const int length = MultiByteToWideChar(CP_UTF8, 0, name.data(), bytes, wide, 63);
    if (!call || length <= 0)
        return;
    wide[length] = 0;
    call(thread, wide);
}
#else
void name_host_thread(pthread_t thread, const std::string &name)
{
#if defined(__linux__)
    pthread_setname_np(thread, name.substr(0, 15).c_str());  // the kernel keeps 15 characters
#else
    (void)thread, (void)name;
#endif
}
#endif

}  // namespace

Thread *Thread::current() { return t_current; }

Thread::Thread(KernelState *kernel, Params params)
    : Object(kernel, Kind::Thread), params_(std::move(params)), host_(std::make_unique<HostThreadData>())
{
    thread_id_ = kernel_->next_thread_id();
    // The constructor's rule: 16 KB of stack at least.
    if (params_.stack_size < 16 * 1024)
        params_.stack_size = 16 * 1024;
    kernel_->register_thread(this);
}

Thread::~Thread()
{
    kernel_->unregister_thread(this);
#if defined(_WIN32)
    if (host_->handle)
        CloseHandle(host_->handle);
#else
    if (host_->made && !host_->joined)
        pthread_detach(host_->thread);
#endif
    MappedGuestSpace &space = kernel_->space();
    space.system_heap_free(scratch_);
    space.system_heap_free(tls_static_);
    space.system_heap_free(pcr_);
    free_stack();
    if (context_) {
        context_->~PPCContext();
        ::operator delete(context_, std::align_val_t(alignof(PPCContext)));
    }
}

void Thread::set_name(std::string_view name)
{
    std::lock_guard<std::mutex> guard(suspend_lock_);
    char suffix[16];
    std::snprintf(suffix, sizeof(suffix), " (%08X)", handle());
    name_ = std::string(name) + suffix;
    show_name();
}

// The name in the PC's list of threads, as the SDK gives it: profilers, crash reports and scripts/r2d/cost.py read it.
void Thread::show_name()
{
#if defined(_WIN32)
    if (host_->handle)
        name_host_thread(host_->handle, name_);
#else
    if (host_->made && !host_->joined)
        name_host_thread(host_->thread, name_);
#endif
}

bool Thread::allocate_stack(u32 size)
{
    bf::platform::memory::Heap *heap = kernel_->space().lookup_heap(kStackRangeBegin);
    if (!heap)
        return false;
    const u32 page = heap->page_size();
    const u32 padding = page * 2;  // a guard page at each end
    size = bf::platform::memory::round_up(size, page);
    const u32 actual = size + padding;
    u32 address = 0;
    if (!heap->alloc_range(kStackRangeBegin, kStackRangeEnd, actual, page,
                           bf::platform::memory::kAllocReserve | bf::platform::memory::kAllocCommit,
                           bf::platform::memory::kProtectRead | bf::platform::memory::kProtectWrite, false, &address))
        return false;
    stack_alloc_base_ = address;
    stack_alloc_size_ = actual;
    stack_limit_ = address + padding / 2;
    stack_base_ = stack_limit_ + size;
    // Junk in the stack, then the guard pages without access.
    std::memset(kernel_->space().translate_virtual(stack_alloc_base_), 0xBE, actual);
    heap->protect(stack_alloc_base_, padding / 2, bf::platform::memory::kProtectNoAccess);
    heap->protect(stack_base_, padding / 2, bf::platform::memory::kProtectNoAccess);
    return true;
}

void Thread::free_stack()
{
    if (!stack_alloc_base_)
        return;
    if (bf::platform::memory::Heap *heap = kernel_->space().lookup_heap(kStackRangeBegin))
        heap->release(stack_alloc_base_, nullptr);
    stack_alloc_base_ = 0;
    stack_alloc_size_ = 0;
    stack_base_ = 0;
    stack_limit_ = 0;
}

void Thread::initialize_guest_object()
{
    MappedGuestSpace &s = kernel_->space();
    const u32 g = guest_object();
    store8(s, g + th::kthread::kType, th::kThreadObjectType);
    store8(s, g + th::kthread::kSuspendCount, (params_.creation_flags & th::kCreateSuspended) ? 1 : 0);

    // The wait timeout timer and its wait block point at themselves.
    store32(s, g + kt::kUnk10, g + 0x10);
    store32(s, g + kt::kUnk14, g + 0x10);
    store32(s, g + kt::kWaitBlock + 0x0, g + 0x20);
    store32(s, g + kt::kWaitBlock + 0x4, g + 0x20);
    store32(s, g + kt::kWaitBlock + 0x8, g);
    store32(s, g + kt::kWaitBlock + 0xC, g + 0x18);
    store16(s, g + kt::kWaitBlock + 0x14, 0x0100);
    store16(s, g + kt::kWaitBlock + 0x16, 0x0201);

    store32(s, g + th::kthread::kStackBase, stack_base_);
    store32(s, g + th::kthread::kStackLimit, stack_limit_);
    store32(s, g + th::kthread::kStackKernel, stack_base_ - 240);
    store32(s, g + th::kthread::kTlsAddress, tls_dynamic_);
    store8(s, g + kt::kThreadState, 0);

    init_list_head(s, g + kt::kApcLists);
    init_list_head(s, g + kt::kApcLists + 8);

    const u32 process = params_.process ? params_.process : kernel_->title_process();
    store32(s, g + th::kthread::kProcess, process);
    store8(s, g + kt::kMayQueueApcs, 1);

    const u32 prcb = pcr_ + th::pcr::kPrcb;
    store32(s, g + kt::kAPrcbPtr, prcb);
    store32(s, g + kt::kAnotherPrcbPtr, prcb);

    // The process type, and the thread at the tail of the process's thread list. ReXGlue takes the list's spin
    // lock around it; the lock word and the irql end as they were, so only our lock is taken here.
    {
        std::lock_guard<std::recursive_mutex> guard(kernel_->lock());
        const u8 type = load8(s, process + kprocess::kProcessType);
        store8(s, g + th::kthread::kProcessType, type);
        store8(s, g + th::kthread::kProcessTypeDup, type);
        const u32 head = process + kprocess::kThreadList;
        const u32 entry = g + kt::kProcessThreads;
        const u32 old_tail = load32(s, head + 4);
        store32(s, entry, head);
        store32(s, entry + 4, old_tail);
        store32(s, old_tail, entry);
        store32(s, head + 4, entry);
        store32(s, process + kprocess::kThreadCount, load32(s, process + kprocess::kThreadCount) + 1);
    }

    store32(s, g + kt::kMsrMask, 0xFDFFD7FF);
    store32(s, g + kt::kStackAllocBase, stack_base_);  // ReXGlue writes the stack base here, not the allocation base
    store64(s, g + kt::kCreateTime, kernel_->clock().guest_system_time());
    init_list_head(s, g + kt::kTimerList);
    store32(s, g + th::kthread::kThreadId, thread_id_);
    store32(s, g + th::kthread::kStartAddress, params_.start_address);
    init_list_head(s, g + kt::kUnk154);
    store32(s, g + th::kthread::kLastError, 0);
    store32(s, g + th::kthread::kCreationFlags, params_.creation_flags);
    store32(s, g + kt::kUnk17C, 1);
}

u32 Thread::create()
{
    MappedGuestSpace &s = kernel_->space();
    if (!create_native(th::kthread::kSize)) {
        write_log(LogLevel::warn, "Unable to allocate thread object");
        return th::kStatusNoMemory;
    }
    if (!allocate_stack(params_.stack_size))
        return th::kStatusNoMemory;

    scratch_ = s.system_heap_alloc(kScratchSize, 0x20);

    // The TLS block: the slots and the static data of the executable's TLS header, else 1024 slots.
    u32 slots = kDefaultTlsSlotCount;
    u32 extended = 0;
    u32 raw_address = 0;
    u32 raw_size = 0;
    const bf::loader::LoadedModule *loaded = kernel_->executable_module() ? kernel_->loaded() : nullptr;
    if (loaded && loaded->header.has_tls && loaded->header.tls.slot_count) {
        slots = loaded->header.tls.slot_count;
        extended = loaded->header.tls.data_size;
        raw_address = loaded->header.tls.raw_data_address;
        raw_size = loaded->header.tls.raw_data_size;
    }
    tls_total_size_ = slots * 4 + extended;
    tls_static_ = s.system_heap_alloc(tls_total_size_, 0x20);
    tls_dynamic_ = tls_static_ + extended;
    if (!tls_static_) {
        write_log(LogLevel::warn, "Unable to allocate thread local storage block");
        return th::kStatusNoMemory;
    }
    s.zero(tls_static_, tls_total_size_);
    if (extended)
        std::memmove(s.translate_virtual(tls_static_), s.translate_virtual(raw_address), raw_size);

    pcr_ = s.system_heap_alloc(th::pcr::kSize, 0x20);
    if (!pcr_) {
        write_log(LogLevel::warn, "Unable to allocate thread state block");
        return th::kStatusNoMemory;
    }

    // The thread state: a context with the stack pointer and the processor control region. The frame at the top is
    // for what the first function keeps in its caller's frame.
    void *raw = ::operator new(sizeof(PPCContext), std::align_val_t(alignof(PPCContext)));
    context_ = new (raw) PPCContext();
    s.zero(stack_base_ - kLinkageSize, kLinkageSize);
    context_->r1.u64 = stack_base_ - kLinkageSize;
    context_->r13.u64 = pcr_;

    // The processor the creation flags name, else the creator's.
    u8 cpu = th::cpu_of_affinity(params_.creation_flags >> 24);
    if (cpu == th::kNoCpu) {
        const Thread *creator = t_current;
        cpu = creator && creator->is_guest() ? load8(s, creator->guest_object() + th::kthread::kCurrentCpu) : 0;
    }

    initialize_guest_object();

    store32(s, pcr_ + th::pcr::kTlsPtr, tls_static_);
    store64(s, pcr_ + th::pcr::kPcrPtr, pcr_);
    store32(s, pcr_ + th::pcr::kCurrentThread, guest_object());
    store32(s, pcr_ + th::pcr::kPrcbPtr, pcr_ + th::pcr::kPrcb);
    const std::uint64_t stash = reinterpret_cast<std::uintptr_t>(context_);
    std::memcpy(s.translate_virtual(pcr_ + pc::kHostStash), &stash, sizeof(stash));
    store8(s, pcr_ + th::pcr::kCurrentIrql, 0);
    store32(s, pcr_ + th::pcr::kStackBase, stack_base_);
    store32(s, pcr_ + th::pcr::kStackEnd, stack_limit_);
    store32(s, pcr_ + th::pcr::kDpcActive, 0);

    // The thread owns itself until it exits.
    retain_handle();

#if defined(_WIN32)
    host_->handle = CreateThread(nullptr, kHostStackSize, host_entry, this,
                                 CREATE_SUSPENDED | STACK_SIZE_PARAM_IS_A_RESERVATION, &host_->id);
    if (!host_->handle) {
        write_log(LogLevel::error, "CreateThread failed");
        return th::kStatusNoMemory;
    }
    const u32 system_id = host_->id;
#else
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, kHostStackSize);
    const int r = pthread_create(&host_->thread, &attr, host_entry, this);
    pthread_attr_destroy(&attr);
    if (r != 0) {
        write_log(LogLevel::error, "CreateThread failed");
        return th::kStatusNoMemory;
    }
    host_->made = true;
    const u32 system_id = static_cast<u32>(reinterpret_cast<std::uintptr_t>(&host_->thread));
#endif
    if (name_.empty()) {
        char text[24];
        std::snprintf(text, sizeof(text), "XThread%04X", system_id);
        set_name(text);
    } else {
        show_name();
    }

    // Flags 0x20 and 0x40 set a host priority (1 for 0x20, else 0).
    if (params_.creation_flags & 0x60) {
#if defined(_WIN32)
        SetThreadPriority(host_->handle, (params_.creation_flags & 0x20) ? 1 : 0);
#endif
    }

    set_active_cpu(cpu);

    if (!(params_.creation_flags & th::kCreateSuspended)) {
#if defined(_WIN32)
        ResumeThread(host_->handle);
#endif
    }
#if !defined(_WIN32)
    // ReXGlue makes every host thread suspended and resumes it here. Ours waits on its gate until now.
    {
        std::lock_guard<std::mutex> guard(suspend_lock_);
        host_->released = true;
    }
    host_->gate.notify_all();
#endif
    return th::kStatusSuccess;
}

void Thread::set_active_cpu(u8 cpu)
{
    MappedGuestSpace &s = kernel_->space();
    if (is_guest())
        store8(s, guest_object() + th::kthread::kCurrentCpu, cpu);
    if (pcr_)
        store8(s, pcr_ + th::pcr::kCurrentCpu, cpu);
    if (logical_processors() >= 6) {
        if (!kernel_->options().ignore_thread_affinities) {
#if defined(_WIN32)
            SetThreadAffinityMask(host_->handle, DWORD_PTR(1) << cpu);
#endif
        }
    } else {
        write_log(LogLevel::warn, "Too few processor cores - scheduling will be wonky");
    }
}

u32 Thread::resume(u32 *previous_suspend_count)
{
    // The count goes down to 0 at most, and the host thread goes on when it reaches 0.
    std::lock_guard<std::mutex> guard(suspend_lock_);
    u8 *count = kernel_->space().translate_virtual(guest_object() + th::kthread::kSuspendCount);
    const u8 previous = *count;
    if (previous_suspend_count)
        *previous_suspend_count = previous;
    if (previous == 0)
        return th::kStatusSuccess;
    *count = u8(previous - 1);
    if (previous > 1)
        return th::kStatusSuccess;
#if defined(_WIN32)
    return ResumeThread(host_->handle) != DWORD(-1) ? th::kStatusSuccess : th::kStatusUnsuccessful;
#else
    host_->gate.notify_all();
    return th::kStatusSuccess;
#endif
}

void Thread::wait()
{
#if defined(_WIN32)
    if (host_->handle)
        WaitForSingleObject(host_->handle, INFINITE);
#else
    if (host_->made && !host_->joined) {
        pthread_join(host_->thread, nullptr);
        host_->joined = true;
    }
#endif
}

void Thread::set_host_priority(int level)
{
#if defined(_WIN32)
    // The five classes of XThread::SetPriority: lowest (-2) to highest (2).
    SetThreadPriority(host_->handle, level);
#else
    (void)level;  // ReXGlue's Linux threads keep the default policy
#endif
}

i32 Thread::host_priority() const
{
#if defined(_WIN32)
    return GetThreadPriority(host_->handle);
#else
    sched_param param{};
    int policy = 0;
    if (host_->made && pthread_getschedparam(host_->thread, &policy, &param) == 0)
        return param.sched_priority;
    return 0;
#endif
}

void Thread::run_on_host()
{
    t_current = this;
    const bf::runtime::GuestThread bound = {context_, kernel_->base()};
    bf::runtime::bind_thread(bound);
#if !defined(_WIN32)
    {
        // A thread made suspended waits here until its suspend count is 0.
        const u8 *count = kernel_->space().translate_virtual(guest_object() + th::kthread::kSuspendCount);
        std::unique_lock<std::mutex> lock(suspend_lock_);
        HostThreadData *host = host_.get();
        host_->gate.wait(lock, [count, host] { return host->released && *count == 0; });
    }
#endif
    running_ = true;
    if (params_.host_fn) {
        const int code = params_.host_fn();
        exit(code);
    }

    // XThread::Execute: through XapiThreadStartup when given, else the start address with the context.
    u32 address = params_.start_address;
    bool want_exit_code = true;
    context_->r3.u64 = params_.start_context;
    if (params_.xapi_startup) {
        address = params_.xapi_startup;
        context_->r3.u64 = params_.start_address;
        context_->r4.u64 = params_.start_context;
        want_exit_code = false;
    }
    bf::runtime::FunctionTable *table = bf::runtime::FunctionTable::current();
    bf::runtime::GuestFunction *function = table ? table->get(address) : nullptr;
    if (!function) {
        write_log(LogLevel::error, "XThread::Execute - No function registered at {:08X}", address);
        exit(0);
    }
    // FPSCR's InitHost: the cache takes the host's control word, which keeps every exception masked.
    context_->fpscr.csr = context_->fpscr.getcsr();
    const u32 root = context_->r1.u32;
    context_->r1.u64 = root - kLinkageSize;
    store32(kernel_->space(), root - kLinkageSize, root);
    context_->lr = kHostReturnAddress;
    function(*context_, kernel_->base());
    context_->r1.u64 = root;
    const int code = static_cast<int>(context_->r3.u32);
    exit(want_exit_code ? code : 0);
}

void Thread::exit(int exit_code)
{
    MappedGuestSpace &s = kernel_->space();
    const u32 g = guest_object();
    store8(s, g + th::kthread::kTerminated, 1);
    // RundownAPCs: no APC queue here yet (docs/loader-start.md). The state is written before the signal: who waits
    // for the thread reads it then.
    store8(s, g + kt::kThreadState, kThreadStateTerminated);
    store64(s, g + kt::kExitTime, kernel_->clock().guest_system_time());
    store32(s, g + th::kthread::kExitStatus, static_cast<u32>(exit_code));
    std::atomic_thread_fence(std::memory_order_release);
    store32(s, g + th::kthread::kSignalState, 1);

    const u32 process = load32(s, g + th::kthread::kProcess);
    if (process) {
        std::lock_guard<std::recursive_mutex> guard(kernel_->lock());
        const u32 entry = g + kt::kProcessThreads;
        const u32 front = load32(s, entry);
        const u32 back = load32(s, entry + 4);
        store32(s, back, front);
        store32(s, front + 4, back);
        store32(s, process + kprocess::kThreadCount, load32(s, process + kprocess::kThreadCount) - 1);
    }

    // The guest stack goes with the thread's run, not with its handle.
    free_stack();
    t_current = nullptr;
    running_ = false;
    bf::runtime::bind_thread({});
    // The object may go with this release: nothing of it is used after.
    release_handle();
    host_exit(exit_code);
}

// The threads group's Runtime on this kernel state.

namespace {

class StartRuntime final : public th::Runtime {
public:
    explicit StartRuntime(KernelState &kernel) : k_(kernel) {}

    u32 title_process() override { return k_.title_process(); }
    u32 system_process() override { return k_.system_process(); }
    u32 default_stack_size() override { return k_.loaded() ? k_.loaded()->stack_size : 0; }

    u32 create_thread(const th::CreateParams &p, u32 *handle, u32 *kthread, u32 *thread_id) override
    {
        Thread::Params params;
        params.stack_size = p.stack_size;
        params.xapi_startup = p.xapi_startup;
        params.start_address = p.start_address;
        params.start_context = p.start_context;
        params.creation_flags = p.creation_flags;
        params.process = p.process;
        params.guest = true;
        Thread *t = new Thread(&k_, std::move(params));
        const u32 result = t->create();
        if (result != th::kStatusSuccess) {
            write_log(LogLevel::error, "Thread creation failed: {:08X}", result);
            t->release();
            return result;
        }
        *handle = t->handle();
        *kthread = t->guest_object();
        *thread_id = t->thread_id();
        t->release();  // the creator's reference; the table and the thread's own handle reference keep it
        return result;
    }

    u32 exit_current_thread(u32 exit_code) override
    {
        if (Thread *t = Thread::current())
            t->exit(static_cast<int>(exit_code));
        return th::kStatusUnsuccessful;
    }

    bool find_thread_by_handle(u32 handle, th::Found *out) override
    {
        Object *o = k_.lookup(handle);
        if (!o)
            return false;
        if (o->kind() != Object::Kind::Thread) {
            o->release();
            return false;
        }
        fill(o, out);
        return true;
    }

    u32 resume_thread(const th::Found &t, u32 *previous) override { return thread(t)->resume(previous); }
    u32 thread_pcr(const th::Found &t) override { return thread(t)->pcr(); }
    i32 host_priority(const th::Found &t) override { return thread(t)->host_priority(); }

    void set_priority(const th::Found &t, i32 increment, th::HostPriority level) override
    {
        thread(t)->set_priority_increment(increment);
        // ignore_thread_priorities is on by default in ReXGlue, and Reborn does not change it.
        if (!k_.options().ignore_thread_priorities)
            thread(t)->set_host_priority(static_cast<int>(level) - 2);
    }

    void set_host_affinity(const th::Found &, u32) override
    {
        if (logical_processors() < 6)
            write_log(LogLevel::warn, "Too few processor cores - scheduling will be wonky");
    }

    i32 current_priority_increment() override
    {
        Thread *t = Thread::current();
        return t ? t->priority() : 0;
    }

    i32 below_normal_value() override
    {
#if defined(_WIN32)
        return -1;
#else
        return 8;
#endif
    }

    u32 scale_ms(u32 ms) override { return ms; }
    void check_title_termination() override {}
    void deliver_apcs() override {}
    bool alertable_sleep_ms(u32 ms) override
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        return false;
    }
    void sleep_us(u32 us) override { std::this_thread::sleep_for(std::chrono::microseconds(us)); }
    void sleep_ms(u32 ms) override { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
    void yield() override { std::this_thread::yield(); }

    // SDK 0.12's delay (tasks T-0251, T-0254). There is no APC queue here yet, so no user APC is pending.
    bool has_pending_user_apcs() override { return false; }
    // scale_ms gives a time as it is, so a relative time is not scaled either.
    th::i64 scale_relative_ticks(th::i64 ticks) override { return ticks; }
    // rex::platform::AlertableSleep. On Windows a high resolution timer, alertable; no host APC is queued to a
    // guest thread here yet, so it runs to the end. Linux has no host alertable sleep: it needs the runtime's own
    // wake of a thread, which is not here yet, so it is the plain sleep.
    bool alertable_sleep_for_us(th::u64 us) override
    {
#if defined(_WIN32)
        return th::host_alertable_sleep_for_us(us);
#else
        th::host_sleep_for_us(us);
        return false;
#endif
    }
    // KernelThread::SleepFor: one high resolution sleep to the end. Its checks of the title's stop between sleeps
    // have nothing to do here, since check_title_termination does nothing.
    void sleep_for_us(th::u64 us) override { th::host_sleep_for_us(us); }

    bool find(u32 handle, th::Found *out) override
    {
        Object *o = nullptr;
        if (handle == th::kCurrentThreadHandle) {
            Thread *t = Thread::current();
            if (!t)
                return false;
            t->retain();
            o = t;
        } else {
            o = k_.lookup(handle);
        }
        if (!o)
            return false;
        fill(o, out);
        return true;
    }

    bool find_by_guest(u32 guest, th::Found *out) override
    {
        Object *o = k_.find_by_guest(guest);
        if (!o)
            return false;
        fill(o, out);
        return true;
    }

    u32 first_handle(const th::Found &f) override { return object(f)->handle(); }
    void retain_handle(const th::Found &f) override { object(f)->retain_handle(); }
    void release_handle_of(const th::Found &f) override { object(f)->release_handle(); }
    void drop(const th::Found &f) override { object(f)->release(); }

    u32 type_object(th::ObjectType type) override
    {
        switch (type) {
        case th::ObjectType::kThread:
            return k_.globals() + globals::kExThreadObjectType;
        case th::ObjectType::kEvent:
            return k_.globals() + globals::kExEventObjectType;
        case th::ObjectType::kMutant:
            return k_.globals() + globals::kExMutantObjectType;
        case th::ObjectType::kSemaphore:
            return k_.globals() + globals::kExSemaphoreObjectType;
        case th::ObjectType::kTimer:
            return k_.globals() + globals::kExTimerObjectType;
        default:
            return 0;
        }
    }

    u32 duplicate_handle(u32 handle, u32 *new_handle) override { return k_.duplicate_handle(handle, new_handle); }
    u32 remove_handle(u32 handle) override { return k_.remove_handle(handle); }
    u32 release_handle(u32 handle) override { return k_.release_handle(handle); }

    void warn(const char *text) override { write_log(LogLevel::warn, "{}", text); }
    void info(const char *text) override { write_log(LogLevel::info, "{}", text); }
    bool handle_trace() override
    {
        static const bool on = [] {
            const char *v = std::getenv("BF_HANDLE_TRACE");
            return v && *v == '1';
        }();
        return on;
    }

private:
    static Object *object(const th::Found &f) { return static_cast<Object *>(f.token); }
    static Thread *thread(const th::Found &f) { return static_cast<Thread *>(object(f)); }

    static void fill(Object *o, th::Found *out)
    {
        out->token = o;
        out->type = o->kind() == Object::Kind::Thread ? th::ObjectType::kThread : th::ObjectType::kOther;
        out->guest = o->guest_object();
        out->raw_type = static_cast<u32>(o->kind());
    }

    KernelState &k_;
};

}  // namespace

std::unique_ptr<th::Runtime> make_runtime(KernelState &kernel) { return std::make_unique<StartRuntime>(kernel); }

}  // namespace bf::loader::start
