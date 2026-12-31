// The kernel state without ReXGlue (task T-0165): the guest globals, the kernel modules and the xboxkrnl
// variables, the object table, the executable module and the main thread's launch. The steps follow ReXGlue's
// KernelState, XboxkrnlModule, RegisterVideoExports, XModule, ObjectTable and KernelState::SetExecutableModule
// (SDK of the private copy of Reborn v0.4.8-testing). None of that code is copied. docs/loader-start.md.
#include <bf/loader/start/kernel_state.h>

#include <algorithm>
#include <cstring>

#include "platform/core/memory/native/mapped_space.h"

namespace bf::loader::start {
namespace {

using bf::platform::memory::kAllocCommit;
using bf::platform::memory::kAllocReserve;
using bf::platform::memory::kProtectRead;
using bf::platform::memory::kProtectWrite;

KernelState *g_shared = nullptr;

// A pool tag: the four letters, the last one in the highest byte.
constexpr u32 pool_tag(const char (&t)[5])
{
    return (u32(u8(t[3])) << 24) | (u32(u8(t[2])) << 16) | (u32(u8(t[1])) << 8) | u32(u8(t[0]));
}

// The X_LDR_DATA_TABLE_ENTRY checksum field, where XModule puts its handle.
constexpr u32 kLdrChecksum = 0x48;

}  // namespace

void store8(MappedGuestSpace &space, u32 address, u8 value) { *space.translate_virtual(address) = value; }

void store16(MappedGuestSpace &space, u32 address, u16 value)
{
    u8 *p = space.translate_virtual(address);
    p[0] = u8(value >> 8);
    p[1] = u8(value);
}

void store32(MappedGuestSpace &space, u32 address, u32 value) { space.write_u32(address, value); }

void store64(MappedGuestSpace &space, u32 address, u64 value)
{
    space.write_u32(address, u32(value >> 32));
    space.write_u32(address + 4, u32(value));
}

u8 load8(MappedGuestSpace &space, u32 address) { return *space.translate_virtual(address); }

u32 load32(MappedGuestSpace &space, u32 address) { return space.read_u32(address); }

void init_list_head(MappedGuestSpace &space, u32 head)
{
    store32(space, head, head);
    store32(space, head + 4, head);
}

bool reserve_function_table(MappedGuestSpace &space, u32 code_base, u32 code_size, u32 image_base, u32 image_size)
{
    (void)code_base;
    constexpr u32 kThunkReserve = 0x10000;
    const u32 table = image_base + image_size;
    const u32 size = (code_size + kThunkReserve) * 2;
    bf::platform::memory::Heap *heap = space.lookup_heap(table);
    if (!heap || !heap->alloc_fixed(table, size, 0x10000, kAllocReserve | kAllocCommit, kProtectRead | kProtectWrite))
        return false;
    space.zero(table, size);
    return true;
}

// Objects.

Object::Object(KernelState *kernel, Kind kind) : kernel_(kernel), kind_(kind)
{
    handles.reserve(10);
    // XObject's constructor puts every object in the table.
    kernel_->add_handle(this, nullptr);
}

Object::~Object()
{
    if (allocated_) {
        MappedGuestSpace &space = kernel_->space();
        const u32 header = guest_ - kObjectHeaderSize;
        if (const u32 type = load32(space, header + kObjectHeaderTypePtr))
            space.system_heap_free(type);
        space.system_heap_free(header);
    }
}

void Object::release()
{
    if (refs_.fetch_sub(1, std::memory_order_acq_rel) == 1)
        delete this;
}

void Object::retain_handle() { kernel_->retain_handle(handles[0]); }

bool Object::release_handle() { return kernel_->release_handle(handles[0]) == bf::platform::threads::kStatusSuccess; }

bool Object::create_native(u32 size)
{
    std::lock_guard<std::recursive_mutex> guard(kernel_->lock());
    MappedGuestSpace &space = kernel_->space();
    const u32 total = size + kObjectHeaderSize;
    const u32 header = space.system_heap_alloc(total, 0x20);
    if (!header)
        return false;
    allocated_ = true;
    space.zero(header, total);
    // SetNativePointer: StashHandle marks the dispatch header with 'REX\0' and the handle.
    guest_ = header + kObjectHeaderSize;
    store32(space, guest_ + 8, kXObjSignature);
    store32(space, guest_ + 12, handle());
    if (const u32 type = space.system_heap_alloc(0x1C, 0x20))
        store32(space, header + kObjectHeaderTypePtr, type);
    return true;
}

Module::Module(KernelState *kernel, std::string path, bool make_ldr_entry)
    : Object(kernel, Kind::Module), path_(std::move(path))
{
    if (!make_ldr_entry)
        return;
    // XModule's constructor: the loader data entry, with the handle in its checksum field.
    ldr_entry_ = kernel_->space().system_heap_alloc(kLdrEntrySize, 0x20);
    if (ldr_entry_)
        store32(kernel_->space(), ldr_entry_ + kLdrChecksum, handle());
}

Module::~Module()
{
    kernel_->space().system_heap_free(ldr_entry_);
}

// The kernel state.

KernelState::KernelState(MappedGuestSpace &space, const KernelOptions &options) : space_(space), options_(options)
{
    g_shared = this;
    if (options_.clock) {
        clock_ = options_.clock;
    } else {
        own_clock_ = std::make_unique<bf::platform::time::NativeClock>();
        clock_ = own_clock_.get();
    }
    runtime_ = make_runtime(*this);

    // KernelState's constructor: the guest globals first.
    globals_ = system_alloc(globals::kSize);
    space_.zero(globals_, globals::kSize);
    const struct {
        u32 offset;
        u32 tag;
    } tags[] = {
        {globals::kExThreadObjectType, pool_tag("Thre")},
        {globals::kExEventObjectType, pool_tag("Even")},
        {globals::kExMutantObjectType, pool_tag("Muta")},
        {globals::kExSemaphoreObjectType, pool_tag("Sema")},
        {globals::kExTimerObjectType, pool_tag("Time")},
        {globals::kIoCompletionObjectType, pool_tag("Comp")},
        {globals::kIoDeviceObjectType, pool_tag("Devi")},
        {globals::kIoFileObjectType, pool_tag("File")},
        {globals::kObDirectoryObjectType, pool_tag("Dire")},
        {globals::kObSymbolicLinkObjectType, pool_tag("Symb")},
    };
    for (const auto &t : tags)
        store32(space_, globals_ + t.offset + globals::kPoolTag, t.tag);

    // UsbdBootEnumerationDoneEvent: a signaled synchronization event.
    store8(space_, globals_ + globals::kUsbdBootEnumerationDoneEvent, 1);
    store32(space_, globals_ + globals::kUsbdBootEnumerationDoneEvent + 4, 1);

    // OddObj points at itself.
    const u32 odd = globals_ + globals::kOddObj;
    store32(space_, odd + 0, 0x1000000);
    store32(space_, odd + 4, 1);
    store32(space_, odd + 8, odd + 8);
    store32(space_, odd + 12, odd + 8);

    initialize_process(idle_process(), kProcTypeIdle, 0, 0, 0);
    store32(space_, idle_process() + kprocess::kQuantum, 0x7F);
    initialize_process(system_process(), kProcTypeSystem, 2, 5, 9);
    set_process_tls(system_process(), 32, 0);
    // The title process gets its full fields from the executable (set_executable_module).
    initialize_process(title_process(), kProcTypeUser, 0, 0, 0);

    // rex::kernel::InitializeKernel: xboxkrnl.exe, then xam.xex, then xbdm.xex. xboxkrnl's variables are made
    // in its constructor, after its loader data entry.
    make_kernel_module("xe:\\xboxkrnl.exe");
    make_xboxkrnl_variables();
    make_kernel_module("xe:\\xam.xex");
    make_kernel_module("xe:\\xbdm.xex");
}

KernelState::~KernelState()
{
    ticker_.stop();
    {
        std::lock_guard<std::mutex> guard(dispatch_lock_);
        dispatch_running_ = false;
    }
    dispatch_cv_.notify_all();
    if (dispatch_thread_) {
        dispatch_thread_->wait();
        dispatch_thread_->release();
        dispatch_thread_ = nullptr;
    }
    // The table's references, as ObjectTable::Reset drops them.
    for (Entry &e : table_) {
        if (e.object) {
            Object *o = e.object;
            e.object = nullptr;
            o->release();
        }
    }
    for (Module *m : kernel_modules_)
        m->release();
    if (executable_)
        executable_->release();
    if (g_shared == this)
        g_shared = nullptr;
}

KernelState *KernelState::shared() { return g_shared; }

u8 *KernelState::base() const { return space_.virtual_base(); }

bf::platform::time::GuestMemory KernelState::guest_memory() const
{
    bf::platform::time::GuestMemory mem;
    mem.base = space_.virtual_base();
    return mem;
}

u32 KernelState::system_alloc(u32 size) { return space_.system_heap_alloc(size, 0x20); }

u32 KernelState::physical_alloc(u32 size)
{
    // Memory::SystemHeapAlloc with kSystemHeapPhysical: the 4 KB physical heap, whose AllocSystemHeap is Alloc.
    u32 address = 0;
    bf::platform::memory::Heap *heap = space_.lookup_heap_by_type(true, 4096);
    if (!heap || !heap->alloc(size, 32, kAllocReserve | kAllocCommit, kProtectRead | kProtectWrite, false, &address))
        return 0;
    space_.zero(address, size);
    return address;
}

void KernelState::initialize_process(u32 p, u8 type, u8 unk18, u8 unk19, u8 unk1a)
{
    store8(space_, p + kprocess::kUnk18, unk18);
    store8(space_, p + kprocess::kUnk19, unk19);
    store8(space_, p + kprocess::kUnk1A, unk1a);
    store8(space_, p + kprocess::kUnk1B, 0x06);
    store32(space_, p + kprocess::kQuantum, 60);
    store32(space_, p + kprocess::kClrdataaMaskedPtr, 0);
    store32(space_, p + kprocess::kThreadCount, 0);
    store32(space_, p + kprocess::kKernelStackSize, 64 * 1024);
    store16(space_, p + kprocess::kTlsSlotSize, 0x80);
    store8(space_, p + kprocess::kProcessType, type);
    init_list_head(space_, p + kprocess::kThreadList);
    init_list_head(space_, p + kprocess::kUnk54);
}

void KernelState::set_process_tls(u32 p, u32 slots, u32 raw_data_address)
{
    // SetProcessTLSVars: the slot size and the bitmap of used slots, high bits first.
    const u32 padded = (slots + 3) & ~u32(3);
    store16(space_, p + kprocess::kTlsSlotSize, static_cast<u16>(4 * padded));
    store32(space_, p + kprocess::kTlsStaticDataAddress, raw_data_address);
    const u32 full = padded / 32;
    for (u32 i = 0; i < 8; ++i) {
        u32 word = 0;
        if (i < full)
            word = 0xFFFFFFFF;
        else if (i == full)
            word = (padded % 32) ? ~0u << (32 - padded % 32) : 0;
        store32(space_, p + kprocess::kTlsSlotBitmap + i * 4, word);
    }
}

void KernelState::make_kernel_module(const char *path)
{
    Module *module = new Module(this, path, true);
    kernel_modules_.push_back(module);
}

void KernelState::set_variable(u16 ord, u32 address)
{
    variables_.push_back({ord, address});
}

void KernelState::make_xboxkrnl_variables()
{
    // RegisterVideoExports: four blocks of the physical system heap.
    const u32 vd_device = physical_alloc(4);
    set_variable(ordinal::kVdGlobalDevice, vd_device);
    store32(space_, vd_device, 0);
    const u32 vd_xam_device = physical_alloc(4);
    set_variable(ordinal::kVdGlobalXamDevice, vd_xam_device);
    store32(space_, vd_xam_device, 0);
    const u32 vd_clock = physical_alloc(4);
    set_variable(ordinal::kVdGpuClockInMHz, vd_clock);
    store32(space_, vd_clock, 500);
    const u32 vd_lock = physical_alloc(28);
    set_variable(ordinal::kVdHSIOCalibrationLock, vd_lock);
    // xeRtlInitializeCriticalSectionAndSpinCount with 10000: an auto reset event header with the spin count over
    // 256 (rounded up, at most 255), lock count -1, no recursion, no owner.
    const u32 spin = std::min<u32>((10000 + 255) >> 8, 255);
    store8(space_, vd_lock + 0, 1);
    store8(space_, vd_lock + 1, static_cast<u8>(spin));
    store32(space_, vd_lock + 4, 0);
    store32(space_, vd_lock + 0x10, 0xFFFFFFFF);
    store32(space_, vd_lock + 0x14, 0);
    store32(space_, vd_lock + 0x18, 0);

    // KeDebugMonitorData and KeCertMonitorData, with ReXGlue's monitors off.
    const u32 debug_monitor = system_alloc(4);
    store32(space_, debug_monitor, 0);
    set_variable(ordinal::kKeDebugMonitorData, debug_monitor);
    const u32 cert_monitor = system_alloc(4);
    store32(space_, cert_monitor, 0);
    set_variable(ordinal::kKeCertMonitorData, cert_monitor);

    // XboxHardwareInfo: flags 0x20, 6 processors.
    const u32 hardware = system_alloc(16);
    set_variable(ordinal::kXboxHardwareInfo, hardware);
    store32(space_, hardware, 0x20);
    store8(space_, hardware + 4, 0x06);

    // ExConsoleGameRegion: all bits set.
    const u32 region = system_alloc(4);
    set_variable(ordinal::kExConsoleGameRegion, region);
    store32(space_, region, 0xFFFFFFFF);

    // XexExecutableModuleHandle: set when the executable is known.
    set_variable(ordinal::kXexExecutableModuleHandle, system_alloc(4));

    // ExLoadedImageName: the path of the executable, set with it.
    set_variable(ordinal::kExLoadedImageName, system_alloc(kExLoadedImageNameSize));

    // ExLoadedCommandLine: "\"default.xex\"", and ReXGlue's cl setting after a space, in 1 KB steps.
    std::string command_line = "\"default.xex\"";
    if (!options_.command_line_extra.empty())
        command_line += " " + options_.command_line_extra;
    const u32 command_size = (static_cast<u32>(command_line.size()) + 1 + 1023) & ~u32(1023);
    const u32 command = system_alloc(command_size);
    set_variable(ordinal::kExLoadedCommandLine, command);
    space_.zero(command, command_size);
    std::memcpy(space_.translate_virtual(command), command_line.data(), command_line.size());

    // XboxKrnlVersion: 2.0xFFFF.0xFFFF.0x80.0x00.
    const u32 version = system_alloc(8);
    set_variable(ordinal::kXboxKrnlVersion, version);
    store16(space_, version + 0, 2);
    store16(space_, version + 2, 0xFFFF);
    store16(space_, version + 4, 0xFFFF);
    store8(space_, version + 6, 0x80);
    store8(space_, version + 7, 0x00);

    // KeTimeStampBundle: 24 bytes, the uptime at +16, written every millisecond.
    const u32 bundle = system_alloc(bf::platform::time::kTimeStampBundleSize);
    set_variable(ordinal::kKeTimeStampBundle, bundle);
    bf::platform::time::time_stamp_bundle_init(guest_memory(), bundle, *clock_);
    if (options_.timestamp_timer)
        ticker_.start(guest_memory(), bundle, *clock_);

    // The object types and the boot event live in the guest globals.
    set_variable(ordinal::kExThreadObjectType, globals_ + globals::kExThreadObjectType);
    set_variable(ordinal::kExEventObjectType, globals_ + globals::kExEventObjectType);
    set_variable(ordinal::kExMutantObjectType, globals_ + globals::kExMutantObjectType);
    set_variable(ordinal::kExSemaphoreObjectType, globals_ + globals::kExSemaphoreObjectType);
    set_variable(ordinal::kExTimerObjectType, globals_ + globals::kExTimerObjectType);
    set_variable(ordinal::kIoCompletionObjectType, globals_ + globals::kIoCompletionObjectType);
    set_variable(ordinal::kIoDeviceObjectType, globals_ + globals::kIoDeviceObjectType);
    set_variable(ordinal::kIoFileObjectType, globals_ + globals::kIoFileObjectType);
    set_variable(ordinal::kObDirectoryObjectType, globals_ + globals::kObDirectoryObjectType);
    set_variable(ordinal::kObSymbolicLinkObjectType, globals_ + globals::kObSymbolicLinkObjectType);
    set_variable(ordinal::kUsbdBootEnumerationDoneEvent, globals_ + globals::kUsbdBootEnumerationDoneEvent);
}

bool KernelState::find(std::string_view library, u16 ord, u32 *guest_address)
{
    if (library != "xboxkrnl.exe")
        return false;
    const u32 address = variable(ord);
    if (!address)
        return false;
    *guest_address = address;
    return true;
}

u32 KernelState::variable(u16 ord) const
{
    for (const Variable &v : variables_)
        if (v.ordinal == ord)
            return v.address;
    return 0;
}

// The object table, with ReXGlue's slot rule: a scan from the last slot it grew to, slot 0 never given.

u32 KernelState::add_handle(Object *object, u32 *out_handle)
{
    std::lock_guard<std::recursive_mutex> guard(lock_);
    const u32 capacity = static_cast<u32>(table_.size());
    u32 slot = last_free_;
    u32 scanned = 0;
    bool found = false;
    while (scanned < capacity) {
        if (!table_[slot].object) {
            found = true;
            break;
        }
        ++scanned;
        slot = (slot + 1) % capacity;
        if (slot == 0) {
            ++scanned;
            ++slot;
        }
    }
    if (!found) {
        const u32 grown = std::max<u32>(16 * 1024, capacity * 2);
        table_.resize(grown);
        last_free_ = capacity;
        slot = ++last_free_;
    }
    Entry &entry = table_[slot];
    entry.object = object;
    entry.handle_refs = 1;
    const u32 handle = kHandleBase + (slot << 2);
    object->handles.push_back(handle);
    object->retain();
    if (out_handle)
        *out_handle = handle;
    return bf::platform::threads::kStatusSuccess;
}

namespace {
u32 translate_handle(u32 handle)
{
    if (handle == 0xFFFFFFFF)
        return 0;
    if (handle == 0xFFFFFFFE) {
        Thread *t = Thread::current();
        return t ? t->handle() : 0;
    }
    return handle;
}
}  // namespace

Object *KernelState::lookup(u32 handle)
{
    handle = translate_handle(handle);
    if (!handle)
        return nullptr;
    std::lock_guard<std::recursive_mutex> guard(lock_);
    const u32 slot = (handle - kHandleBase) >> 2;
    if (slot >= table_.size() || !table_[slot].object)
        return nullptr;
    table_[slot].object->retain();
    return table_[slot].object;
}

u32 KernelState::retain_handle(u32 handle)
{
    handle = translate_handle(handle);
    std::lock_guard<std::recursive_mutex> guard(lock_);
    const u32 slot = (handle - kHandleBase) >> 2;
    if (!handle || slot >= table_.size())
        return bf::platform::threads::kStatusInvalidHandle;
    ++table_[slot].handle_refs;
    return bf::platform::threads::kStatusSuccess;
}

u32 KernelState::release_handle(u32 handle)
{
    const u32 translated = translate_handle(handle);
    std::lock_guard<std::recursive_mutex> guard(lock_);
    const u32 slot = (translated - kHandleBase) >> 2;
    if (!translated || slot >= table_.size())
        return bf::platform::threads::kStatusInvalidHandle;
    if (--table_[slot].handle_refs == 0)
        return remove_handle(handle);
    return bf::platform::threads::kStatusSuccess;
}

u32 KernelState::remove_handle(u32 handle)
{
    handle = translate_handle(handle);
    if (!handle)
        return bf::platform::threads::kStatusInvalidHandle;
    Object *object = nullptr;
    {
        std::lock_guard<std::recursive_mutex> guard(lock_);
        const u32 slot = (handle - kHandleBase) >> 2;
        if (slot >= table_.size())
            return bf::platform::threads::kStatusInvalidHandle;
        Entry &entry = table_[slot];
        if (!entry.object)
            return bf::platform::threads::kStatusSuccess;
        object = entry.object;
        entry.object = nullptr;
        entry.handle_refs = 0;
        auto it = std::find(object->handles.begin(), object->handles.end(), handle);
        if (it != object->handles.end())
            object->handles.erase(it);
    }
    object->release();
    return bf::platform::threads::kStatusSuccess;
}

u32 KernelState::duplicate_handle(u32 handle, u32 *out_handle)
{
    Object *object = lookup(handle);
    if (!object)
        return bf::platform::threads::kStatusInvalidHandle;
    const u32 result = add_handle(object, out_handle);
    object->release();
    return result;
}

Object *KernelState::find_by_guest(u32 guest)
{
    std::lock_guard<std::recursive_mutex> guard(lock_);
    for (Entry &e : table_)
        if (e.object && e.object->guest_object() == guest && guest) {
            e.object->retain();
            return e.object;
        }
    return nullptr;
}

std::vector<Object *> KernelState::all_objects()
{
    std::lock_guard<std::recursive_mutex> guard(lock_);
    std::vector<Object *> out;
    for (Entry &e : table_)
        if (e.object && std::find(out.begin(), out.end(), e.object) == out.end()) {
            e.object->retain();
            out.push_back(e.object);
        }
    return out;
}

void KernelState::register_thread(Thread *thread)
{
    std::lock_guard<std::recursive_mutex> guard(lock_);
    threads_.push_back(thread);
}

void KernelState::unregister_thread(Thread *thread)
{
    std::lock_guard<std::recursive_mutex> guard(lock_);
    threads_.erase(std::remove(threads_.begin(), threads_.end(), thread), threads_.end());
}

// The executable.

Module *KernelState::create_user_module(const std::string &path)
{
    // The loader data entry is load_module's first allocation (docs/loader.md), so not made here.
    return new Module(this, path, false);
}

bool KernelState::set_executable_module(Module *module, const bf::loader::LoadedModule &loaded, std::string *error)
{
    if (module == executable_)
        return true;
    if (executable_)
        executable_->release();
    executable_ = module;
    loaded_ = &loaded;
    if (!executable_)
        return true;
    executable_->set_ldr_entry(loaded.ldr_entry);

    // The title process block's fields from the header. The block is not made again: threads may be in it.
    const u32 p = title_process();
    store8(space_, p + kprocess::kUnk18, 10);
    store8(space_, p + kprocess::kUnk19, 13);
    store8(space_, p + kprocess::kUnk1A, 17);
    if (loaded.stack_size) {
        u32 stack = bf::platform::memory::round_up(loaded.stack_size, 4096);
        if (stack < 16 * 1024)
            stack = 16 * 1024;
        store32(space_, p + kprocess::kKernelStackSize, stack);
    }
    if (loaded.header.has_tls) {
        store32(space_, p + kprocess::kTlsDataSize, loaded.header.tls.data_size);
        store32(space_, p + kprocess::kTlsRawDataSize, loaded.header.tls.raw_data_size);
        set_process_tls(p, loaded.header.tls.slot_count, loaded.header.tls.raw_data_address);
    }

    store32(space_, variable(ordinal::kXexExecutableModuleHandle), loaded.ldr_entry);

    // ExLoadedImageName: the path, cut to 255 characters and a zero.
    const u32 name = variable(ordinal::kExLoadedImageName);
    const std::string &path = executable_->path();
    const std::size_t n = std::min<std::size_t>(path.size(), kExLoadedImageNameSize - 1);
    std::memcpy(space_.translate_virtual(name), path.data(), n);
    store8(space_, name + static_cast<u32>(n), 0);

    // The deferred dispatch worker, a host thread of 128 KB.
    if (!dispatch_running_) {
        dispatch_running_ = true;
        Thread::Params params;
        params.stack_size = 128 * 1024;
        params.guest = false;
        params.host_fn = [this]() {
            dispatch_loop();
            return 0;
        };
        dispatch_thread_ = new Thread(this, std::move(params));
        dispatch_thread_->set_name("Kernel Dispatch");
        const u32 status = dispatch_thread_->create();
        if (status != bf::platform::threads::kStatusSuccess) {
            dispatch_running_ = false;
            if (error)
                *error = "cannot make the kernel dispatch thread";
            return false;
        }
    }
    return true;
}

void KernelState::dispatch(std::function<void()> work)
{
    {
        std::lock_guard<std::mutex> guard(dispatch_lock_);
        dispatch_queue_.push_back(std::move(work));
    }
    dispatch_cv_.notify_one();
}

void KernelState::dispatch_loop()
{
    std::unique_lock<std::mutex> lock(dispatch_lock_);
    while (dispatch_running_) {
        if (dispatch_queue_.empty()) {
            dispatch_cv_.wait(lock);
            if (!dispatch_running_)
                break;
            if (dispatch_queue_.empty())
                continue;
        }
        std::function<void()> work = std::move(dispatch_queue_.front());
        dispatch_queue_.pop_front();
        lock.unlock();
        work();
        lock.lock();
    }
}

Thread *KernelState::prepare_module_launch()
{
    if (!executable_ || !loaded_)
        return nullptr;
    Thread::Params params;
    params.stack_size = loaded_->stack_size;
    params.start_address = loaded_->entry_point;
    params.creation_flags = bf::platform::threads::kCreateSuspended;
    params.guest = true;
    Thread *thread = new Thread(this, std::move(params));
    thread->set_name("Main XThread");
    if (thread->create() != bf::platform::threads::kStatusSuccess) {
        thread->release();
        return nullptr;
    }
    return thread;
}

Thread *KernelState::launch_module()
{
    Thread *thread = prepare_module_launch();
    if (thread)
        thread->resume(nullptr);
    return thread;
}

}  // namespace bf::loader::start
