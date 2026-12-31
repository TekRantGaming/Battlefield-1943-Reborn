// The kernel state and the title's start without ReXGlue (task T-0165).
//
// What ReXGlue's KernelState, XObject, XThread, XHostThread, ObjectTable and the variable part of XboxkrnlModule
// do before and at the title's start, on the guest space of T-0060 and on real host threads:
//
// - the kernel's guest globals (the ten object types, OddObj, the idle, title and system process blocks),
// - the three kernel module objects with their loader data entries, and the xboxkrnl variables in ReXGlue's
//   order of system heap allocations, given to load_module through VariableExports,
// - KeTimeStampBundle updated every millisecond,
// - the object table (handles from 0xF8000004 up, ReXGlue's slot rule),
// - the executable module: its handle in the loader data entry, the process block's stack size and TLS fields,
//   XexExecutableModuleHandle and ExLoadedImageName,
// - the "Kernel Dispatch" host thread ReXGlue starts there,
// - guest threads: the thread block, the stack, the scratch, the TLS block and the processor control region of
//   each, the context with r1 and r13, a host thread bound with bf::runtime::bind_thread,
// - the main thread: suspended at the entry point with the header's stack size, named "Main XThread", resumed,
//   waited for.
//
// It also gives the threads group's Runtime (port/platform/core/threads/threads_entries.h) on these threads.
// No ReXGlue header or library. docs/loader-start.md has the order, what was checked and what differs.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <bf/loader/load.h>

#include "platform/core/threads/threads_entries.h"
#include "platform/core/time/time_core.h"

struct PPCContext;

namespace bf::platform::memory {
class MappedGuestSpace;
}

namespace bf::loader::start {

using bf::platform::memory::MappedGuestSpace;
using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i32 = std::int32_t;

// The kernel's guest globals (KernelGuestGlobals of ReXGlue's kernel_state.h), 0x264 bytes.
namespace globals {
constexpr u32 kObjectTypeSize = 0x1C;  // X_OBJECT_TYPE
constexpr u32 kPoolTag = 0x18;         // X_OBJECT_TYPE::pool_tag
constexpr u32 kExThreadObjectType = 0x000;
constexpr u32 kExEventObjectType = 0x01C;
constexpr u32 kExMutantObjectType = 0x038;
constexpr u32 kExSemaphoreObjectType = 0x054;
constexpr u32 kExTimerObjectType = 0x070;
constexpr u32 kIoCompletionObjectType = 0x08C;
constexpr u32 kIoDeviceObjectType = 0x0A8;
constexpr u32 kIoFileObjectType = 0x0C4;
constexpr u32 kObDirectoryObjectType = 0x0E0;
constexpr u32 kObSymbolicLinkObjectType = 0x0FC;
constexpr u32 kOddObj = 0x118;
constexpr u32 kIdleProcess = 0x128;
constexpr u32 kTitleProcess = 0x188;
constexpr u32 kSystemProcess = 0x1E8;
constexpr u32 kDispatcherLock = 0x248;
constexpr u32 kObLock = 0x24C;
constexpr u32 kTlsLock = 0x250;
constexpr u32 kUsbdBootEnumerationDoneEvent = 0x254;
constexpr u32 kSize = 0x264;
}  // namespace globals

// The process block (X_KPROCESS), 0x60 bytes.
namespace kprocess {
constexpr u32 kThreadListSpinlock = 0x00;
constexpr u32 kThreadList = 0x04;
constexpr u32 kQuantum = 0x0C;
constexpr u32 kClrdataaMaskedPtr = 0x10;
constexpr u32 kThreadCount = 0x14;
constexpr u32 kUnk18 = 0x18;
constexpr u32 kUnk19 = 0x19;
constexpr u32 kUnk1A = 0x1A;
constexpr u32 kUnk1B = 0x1B;
constexpr u32 kKernelStackSize = 0x1C;
constexpr u32 kTlsStaticDataAddress = 0x20;
constexpr u32 kTlsDataSize = 0x24;
constexpr u32 kTlsRawDataSize = 0x28;
constexpr u32 kTlsSlotSize = 0x2C;  // be16
constexpr u32 kProcessType = 0x2F;
constexpr u32 kTlsSlotBitmap = 0x30;  // 8 words
constexpr u32 kUnk54 = 0x54;
constexpr u32 kSize = 0x60;
}  // namespace kprocess

constexpr u8 kProcTypeIdle = 0;
constexpr u8 kProcTypeUser = 1;
constexpr u8 kProcTypeSystem = 2;

constexpr u32 kHandleBase = 0xF8000000;     // XObject::kHandleBase
constexpr u32 kObjectHeaderSize = 0x18;     // X_OBJECT_HEADER
constexpr u32 kObjectHeaderTypePtr = 0x10;  // X_OBJECT_HEADER::object_type_ptr
constexpr u32 kXObjSignature = 0x52455800;  // 'REX\0', StashHandle's mark at +8 of a dispatch header
constexpr u32 kStackRangeBegin = 0x70000000;
constexpr u32 kStackRangeEnd = 0x7F000000;
constexpr u32 kScratchSize = 4 * 16;
constexpr u32 kDefaultTlsSlotCount = 1024;
constexpr u32 kHostStackSize = 16 * 1024 * 1024;
constexpr u32 kExLoadedImageNameSize = 256;

// The xboxkrnl variables ReXGlue's XboxkrnlModule makes, with their ordinals.
namespace ordinal {
constexpr u16 kExConsoleGameRegion = 0x000C;
constexpr u16 kExEventObjectType = 0x000E;
constexpr u16 kExMutantObjectType = 0x0012;
constexpr u16 kExSemaphoreObjectType = 0x0017;
constexpr u16 kExThreadObjectType = 0x001B;
constexpr u16 kExTimerObjectType = 0x001C;
constexpr u16 kIoCompletionObjectType = 0x0036;
constexpr u16 kIoDeviceObjectType = 0x003A;
constexpr u16 kIoFileObjectType = 0x003E;
constexpr u16 kKeDebugMonitorData = 0x0059;
constexpr u16 kKeTimeStampBundle = 0x00AD;
constexpr u16 kObDirectoryObjectType = 0x0106;
constexpr u16 kObSymbolicLinkObjectType = 0x0112;
constexpr u16 kXboxHardwareInfo = 0x0156;
constexpr u16 kXboxKrnlVersion = 0x0158;
constexpr u16 kXexExecutableModuleHandle = 0x0193;
constexpr u16 kExLoadedCommandLine = 0x01AE;
constexpr u16 kExLoadedImageName = 0x01AF;
constexpr u16 kVdGlobalDevice = 0x01BE;
constexpr u16 kVdGlobalXamDevice = 0x01BF;
constexpr u16 kVdGpuClockInMHz = 0x01C0;
constexpr u16 kVdHSIOCalibrationLock = 0x01C1;
constexpr u16 kKeCertMonitorData = 0x0266;
constexpr u16 kUsbdBootEnumerationDoneEvent = 0x02DB;
}  // namespace ordinal

class KernelState;

// An object of the table (XObject): its handles, its guest object and its references.
class Object {
public:
    enum class Kind : u8 { Module, Thread };

    Object(KernelState *kernel, Kind kind);
    virtual ~Object();
    Object(const Object &) = delete;
    Object &operator=(const Object &) = delete;

    Kind kind() const { return kind_; }
    u32 handle() const { return handles.empty() ? 0 : handles[0]; }
    u32 guest_object() const { return guest_; }
    void retain() { refs_.fetch_add(1, std::memory_order_relaxed); }
    void release();
    void retain_handle();   // XObject::RetainHandle
    bool release_handle();  // XObject::ReleaseHandle

    std::vector<u32> handles;

protected:
    // XObject::CreateNative: the object header and the object, zeroed, then a type block for the header. The
    // handle is stashed at +8 of the object, as SetNativePointer does.
    bool create_native(u32 size);

    KernelState *kernel_;

private:
    Kind kind_;
    std::atomic<i32> refs_{1};
    u32 guest_ = 0;
    bool allocated_ = false;
};

// A module (XModule): the loader data entry with the handle in its checksum field. A kernel module makes its
// entry itself; the executable's is made by load_module, with the handle from LoadOptions::module_handle.
class Module final : public Object {
public:
    Module(KernelState *kernel, std::string path, bool make_ldr_entry);
    ~Module() override;
    u32 ldr_entry() const { return ldr_entry_; }
    const std::string &path() const { return path_; }
    void set_ldr_entry(u32 address) { ldr_entry_ = address; }

private:
    std::string path_;
    u32 ldr_entry_ = 0;
};

struct HostThreadData;

// A thread (XThread, and XHostThread when host_fn is set).
class Thread final : public Object {
public:
    struct Params {
        u32 stack_size = 0;
        u32 xapi_startup = 0;
        u32 start_address = 0;
        u32 start_context = 0;
        u32 creation_flags = 0;
        u32 process = 0;  // 0: the title process
        bool guest = true;
        std::function<int()> host_fn;  // a host thread's work (XHostThread)
    };

    Thread(KernelState *kernel, Params params);
    ~Thread() override;

    u32 create();  // XThread::Create: a status
    u32 resume(u32 *previous_suspend_count);  // XThread::Resume
    // XThread::Exit: from the thread itself. Does not return.
    [[noreturn]] void exit(int exit_code);
    // Waits for the host thread to end.
    void wait();
    void set_name(std::string_view name);  // XThread::set_name: "<name> (<handle>)"
    void set_active_cpu(u8 cpu);           // XThread::SetActiveCpu
    void set_priority_increment(i32 increment) { priority_ = increment; }

    const std::string &name() const { return name_; }
    u32 thread_id() const { return thread_id_; }
    u32 pcr() const { return pcr_; }
    u32 tls_static() const { return tls_static_; }
    u32 tls_dynamic() const { return tls_dynamic_; }
    u32 scratch() const { return scratch_; }
    u32 stack_base() const { return stack_base_; }
    u32 stack_limit() const { return stack_limit_; }
    u32 stack_alloc_base() const { return stack_alloc_base_; }
    u32 stack_alloc_size() const { return stack_alloc_size_; }
    i32 priority() const { return priority_; }
    bool is_guest() const { return params_.guest; }
    const Params &params() const { return params_; }
    PPCContext *context() const { return context_; }
    i32 host_priority() const;
    void set_host_priority(int level);  // -2 (lowest) to 2 (highest)
    bool running() const { return running_.load(); }

    // The thread the calling host thread runs, or null.
    static Thread *current();

    void run_on_host();  // the body of the host thread

private:
    bool allocate_stack(u32 size);
    void free_stack();
    void initialize_guest_object();
    void show_name();  // the name in the PC's list of threads

    Params params_;
    u32 thread_id_ = 0;
    std::string name_;
    u32 stack_alloc_base_ = 0;
    u32 stack_alloc_size_ = 0;
    u32 stack_limit_ = 0;
    u32 stack_base_ = 0;
    u32 scratch_ = 0;
    u32 tls_static_ = 0;
    u32 tls_dynamic_ = 0;
    u32 tls_total_size_ = 0;
    u32 pcr_ = 0;
    PPCContext *context_ = nullptr;
    i32 priority_ = 0;
    std::atomic<bool> running_{false};
    std::unique_ptr<HostThreadData> host_;
    std::mutex suspend_lock_;
};

// What a kernel state is made with.
struct KernelOptions {
    // ExLoadedCommandLine: ReXGlue's "\"default.xex\"", then " " and its cl setting when that is not empty.
    std::string command_line_extra;
    // Start the timer that writes KeTimeStampBundle every millisecond.
    bool timestamp_timer = true;
    // The guest clock (the time group's). Null: a NativeClock of the kernel state.
    bf::platform::time::Clock *clock = nullptr;
    // ReXGlue's settings ignore_thread_priorities and ignore_thread_affinities (both on by default).
    bool ignore_thread_priorities = true;
    bool ignore_thread_affinities = true;
};

// The kernel state. Make it after the guest space and before load_module; it is the VariableExports of the load.
class KernelState final : public bf::loader::VariableExports {
public:
    KernelState(MappedGuestSpace &space, const KernelOptions &options = {});
    ~KernelState() override;
    KernelState(const KernelState &) = delete;
    KernelState &operator=(const KernelState &) = delete;

    static KernelState *shared();

    MappedGuestSpace &space() const { return space_; }
    u8 *base() const;
    u32 globals() const { return globals_; }
    u32 title_process() const { return globals_ + globals::kTitleProcess; }
    u32 system_process() const { return globals_ + globals::kSystemProcess; }
    u32 idle_process() const { return globals_ + globals::kIdleProcess; }
    const KernelOptions &options() const { return options_; }

    // VariableExports: the variables of xboxkrnl.exe ReXGlue's kernel has. xam.xex and xbdm.xex have none.
    bool find(std::string_view library, u16 ordinal, u32 *guest_address) override;
    u32 variable(u16 ordinal) const;  // 0 when there is none

    // The module object of the executable (UserModule's constructor): its handle and the loader data entry go
    // through LoadOptions. Call before load_module.
    Module *create_user_module(const std::string &path);
    // KernelState::SetExecutableModule, after load_module: the title process block, XexExecutableModuleHandle,
    // ExLoadedImageName and the "Kernel Dispatch" thread.
    bool set_executable_module(Module *module, const bf::loader::LoadedModule &loaded, std::string *error);
    Module *executable_module() const { return executable_; }
    const bf::loader::LoadedModule *loaded() const { return loaded_; }

    // KernelState::PrepareModuleLaunch: the main thread, suspended, named "Main XThread". Null on failure.
    Thread *prepare_module_launch();
    // KernelState::LaunchModule: the same, then resumed.
    Thread *launch_module();
    Thread *dispatch_thread() const { return dispatch_thread_; }
    // xboxkrnl.exe, xam.xex and xbdm.xex, in that order.
    const std::vector<Module *> &kernel_modules() const { return kernel_modules_; }

    // The object table (util::ObjectTable).
    u32 add_handle(Object *object, u32 *out_handle);
    Object *lookup(u32 handle);  // retained; null when none
    u32 retain_handle(u32 handle);
    u32 release_handle(u32 handle);
    u32 remove_handle(u32 handle);
    u32 duplicate_handle(u32 handle, u32 *out_handle);
    Object *find_by_guest(u32 guest);  // retained; an object of this table whose guest object is there
    std::vector<Object *> all_objects();  // retained

    // Threads by id, as ReXGlue's RegisterThread keeps them.
    void register_thread(Thread *thread);
    void unregister_thread(Thread *thread);
    u32 next_thread_id() { return next_thread_id_.fetch_add(1) + 1; }

    // The deferred work of the "Kernel Dispatch" thread (KernelState::CompleteOverlappedDeferred and friends).
    void dispatch(std::function<void()> work);

    bf::platform::time::Clock &clock() { return *clock_; }
    bf::platform::time::GuestMemory guest_memory() const;

    // The threads group's Runtime on this kernel state.
    bf::platform::threads::Runtime &runtime() { return *runtime_; }

    std::recursive_mutex &lock() { return lock_; }

private:
    void initialize_process(u32 process, u8 type, u8 unk18, u8 unk19, u8 unk1a);
    void set_process_tls(u32 process, u32 slots, u32 raw_data_address);
    void make_kernel_module(const char *path);
    void make_xboxkrnl_variables();
    u32 system_alloc(u32 size);
    u32 physical_alloc(u32 size);
    void set_variable(u16 ordinal, u32 address);
    void dispatch_loop();

    MappedGuestSpace &space_;
    KernelOptions options_;
    std::recursive_mutex lock_;
    u32 globals_ = 0;
    struct Variable {
        u16 ordinal;
        u32 address;
    };
    std::vector<Variable> variables_;
    std::vector<Module *> kernel_modules_;

    struct Entry {
        Object *object = nullptr;
        u32 handle_refs = 0;
    };
    std::vector<Entry> table_;
    u32 last_free_ = 0;

    std::vector<Thread *> threads_;
    std::atomic<u32> next_thread_id_{0};

    Module *executable_ = nullptr;
    const bf::loader::LoadedModule *loaded_ = nullptr;
    Thread *dispatch_thread_ = nullptr;
    std::mutex dispatch_lock_;
    std::condition_variable dispatch_cv_;
    std::deque<std::function<void()>> dispatch_queue_;
    bool dispatch_running_ = false;

    std::unique_ptr<bf::platform::time::NativeClock> own_clock_;
    bf::platform::time::Clock *clock_ = nullptr;
    bf::platform::time::TimeStampTicker ticker_;

    std::unique_ptr<bf::platform::threads::Runtime> runtime_;
};

// Memory::InitializeFunctionTable: the function table's pages right after the image, 8 bytes for each 4 of code
// and of the thunk reserve, reserved and committed in the 64 KB xex heap and zeroed. ReXGlue does it before the
// load, whose heap reset then frees the pages in the table of the heap and leaves their bytes.
bool reserve_function_table(MappedGuestSpace &space, u32 code_base, u32 code_size, u32 image_base, u32 image_size);

// The threads group's Runtime on a kernel state (guest_thread.cpp).
std::unique_ptr<bf::platform::threads::Runtime> make_runtime(KernelState &kernel);

// Big endian helpers on the guest space.
void store8(MappedGuestSpace &space, u32 address, u8 value);
void store16(MappedGuestSpace &space, u32 address, u16 value);
void store32(MappedGuestSpace &space, u32 address, u32 value);
void store64(MappedGuestSpace &space, u32 address, u64 value);
u8 load8(MappedGuestSpace &space, u32 address);
u32 load32(MappedGuestSpace &space, u32 address);
// XeInitializeListHead: both links point at the head.
void init_list_head(MappedGuestSpace &space, u32 head);

}  // namespace bf::loader::start
