// Test of the kernel state and the start (task T-0165) without the game code and without ReXGlue:
//   start_tests <default.xex>
// It makes the guest space, the kernel state and the function table, loads the player's default.xex with
// load_module, sets the executable module and prepares the main thread. It checks the guest globals, the process
// blocks, the variables, the module objects, the dispatch thread and the main thread's thread block, processor
// control region, TLS and stack. Then a host function at the entry point stands in for the title's code: it
// checks its registers, makes a second thread through the threads group's ExCreateThread and NtResumeThread on
// this runtime, waits for it, and returns. The test waits for the main thread and checks its end. It also checks
// SDK 0.12's four delay calls on the kernel state's runtime (task T-0261).
#include <bf/loader/start/kernel_state.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <bf/runtime/dispatch.h>

#include "dump.h"
#include "platform/core/memory/native/mapped_space.h"

using namespace bf::loader;
using namespace bf::loader::start;
namespace th = bf::platform::threads;
using bf::platform::memory::MappedGuestSpace;

namespace {

int g_checks = 0;
int g_failed = 0;

void check(bool ok, const std::string &what)
{
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::printf("FAIL: %s\n", what.c_str());
    }
}

std::string hex(u32 v)
{
    char text[16];
    std::snprintf(text, sizeof(text), "%08X", v);
    return text;
}

MappedGuestSpace *g_space = nullptr;
KernelState *g_kernel = nullptr;
u32 g_child_entry = 0;
u32 g_scratch = 0;

u32 rd32(u32 a) { return load32(*g_space, a); }
u8 rd8(u32 a) { return load8(*g_space, a); }
u16 rd16(u32 a) { return static_cast<u16>((rd8(a) << 8) | rd8(a + 1)); }

th::Caller caller(PPCContext &ctx)
{
    th::Caller c;
    c.g.base = g_space->virtual_base();
    c.pcr = ctx.r13.u32;
    c.rt = &g_kernel->runtime();
    return c;
}

// What the child thread saw.
struct ChildSeen {
    u32 r3 = 0;
    u32 r13 = 0;
    u32 r1 = 0;
    u32 lr = 0;
    u8 cpu = 0xFF;
    bool current = false;
} g_child;

void child_entry(PPCContext &ctx, u8 *)
{
    g_child.r3 = ctx.r3.u32;
    g_child.r13 = ctx.r13.u32;
    g_child.r1 = ctx.r1.u32;
    g_child.lr = static_cast<u32>(ctx.lr);
    g_child.cpu = rd8(ctx.r13.u32 + th::pcr::kCurrentCpu);
    g_child.current = Thread::current() && Thread::current()->pcr() == ctx.r13.u32;
    ctx.r3.u64 = 7;
}

// What the main thread saw.
struct MainSeen {
    u32 r1 = 0;
    u32 r13 = 0;
    u32 r3 = 0;
    bool bound = false;
    u32 create_status = 0xFFFFFFFF;
    u32 child_handle = 0;
    u32 child_id = 0;
    u32 resume_status = 0xFFFFFFFF;
    u32 previous_count = 0xFFFFFFFF;
    u32 child_exit = 0;
    u8 child_state = 0;
    bool child_exit_time = false;
    bool child_ended = false;
    u32 current_type = 0xFFFFFFFF;
    u32 above = 0;               // what r1 points at: the frame before
    u32 second_resume = 0xFFFFFFFF;
    u32 second_count = 0xFFFFFFFF;
    u8 count_after = 0xFF;
    u8 cpus[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    u32 no_function_exit = 0xFFFFFFFF;
} g_main;

void main_entry(PPCContext &ctx, u8 *base)
{
    g_main.r1 = ctx.r1.u32;
    g_main.r13 = ctx.r13.u32;
    g_main.r3 = ctx.r3.u32;
    g_main.above = rd32(ctx.r1.u32);
    g_main.bound = bf::runtime::current_thread().ctx == &ctx && bf::runtime::current_thread().base == base;
    const th::Caller c = caller(ctx);
    g_main.current_type = th::ke_get_current_process_type(c);
    // The main thread goes to processor 4, and a thread it makes starts there.
    th::ke_set_affinity_thread(c, rd32(ctx.r13.u32 + th::pcr::kCurrentThread), 0x10, 0);
    // ExCreateThread(handle out, stack 0, id out, no startup, the child, context 0x5555, suspended).
    g_main.create_status = th::ex_create_thread(c, g_scratch, 0, g_scratch + 4, 0, g_child_entry, 0x5555,
                                                th::kCreateSuspended);
    g_main.child_handle = rd32(g_scratch);
    g_main.child_id = rd32(g_scratch + 4);
    g_main.resume_status = th::nt_resume_thread(c, g_main.child_handle, g_scratch + 8);
    g_main.previous_count = rd32(g_scratch + 8);
    // Wait for the child's thread block to say it ended.
    th::Found f;
    if (g_kernel->runtime().find_thread_by_handle(g_main.child_handle, &f)) {
        for (int i = 0; i < 5000 && !rd32(f.guest + th::kthread::kSignalState); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        g_main.child_ended = rd32(f.guest + th::kthread::kSignalState) == 1;
        g_main.child_exit = rd32(f.guest + th::kthread::kExitStatus);
        g_main.child_state = rd8(f.guest + 0x6C);
        g_main.child_exit_time = rd32(f.guest + 0x138) >= rd32(f.guest + 0x130) && rd32(f.guest + 0x138) != 0;
        // Once more: the count stays at 0.
        g_main.second_resume = th::nt_resume_thread(c, g_main.child_handle, g_scratch + 8);
        g_main.second_count = rd32(g_scratch + 8);
        g_main.count_after = rd8(f.guest + th::kthread::kSuspendCount);
        g_kernel->runtime().drop(f);
    }
    th::nt_close(c, g_main.child_handle);

    // The processor of a new thread: the creator's, the one its flags name, and again the creator's when they name
    // none of the six. The last one has no function to run and ends by itself.
    const u32 flags[4] = {0, 0x06000000, 0x40000000, 0x01000000};
    for (int i = 0; i < 4; ++i) {
        if (th::ex_create_thread(c, g_scratch, 0, 0, 0, i < 3 ? g_child_entry : 0x82160000, 0x5555, flags[i]) != 0)
            continue;
        const u32 handle = rd32(g_scratch);
        if (g_kernel->runtime().find_thread_by_handle(handle, &f)) {
            for (int k = 0; k < 5000 && !rd32(f.guest + th::kthread::kSignalState); ++k)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            g_main.cpus[i] = rd8(f.guest + th::kthread::kCurrentCpu);
            if (i == 3 && rd32(f.guest + th::kthread::kSignalState) == 1)
                g_main.no_function_exit = rd32(f.guest + th::kthread::kExitStatus);
            g_kernel->runtime().drop(f);
        }
        th::nt_close(c, handle);
    }
    ctx.r3.u64 = 0x1234;
}

bool list_is_empty(u32 head) { return rd32(head) == head && rd32(head + 4) == head; }

long long elapsed_us(std::chrono::steady_clock::time_point since)
{
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - since).count();
}

// SDK 0.12's four delay calls on the loader's runtime (tasks T-0254, T-0261). Each sleep must last at least its
// time. There is no upper limit, so a loaded PC does not fail it.
void check_delay(th::Runtime &rt)
{
    check(!rt.has_pending_user_apcs(), "delay: no user APC is pending");
    check(rt.scale_relative_ticks(-50000) == -50000, "delay: a relative time is not scaled");
    check(rt.scale_relative_ticks(0) == 0, "delay: a time of 0 stays 0");

    auto start = std::chrono::steady_clock::now();
    rt.sleep_for_us(1000);
    long long took = elapsed_us(start);
    check(took >= 1000, "delay: sleep_for_us(1000) took " + std::to_string(took) + " us");

    start = std::chrono::steady_clock::now();
    const bool alerted = rt.alertable_sleep_for_us(2000);
    took = elapsed_us(start);
    check(!alerted, "delay: alertable_sleep_for_us(2000) was not alerted");
    check(took >= 2000, "delay: alertable_sleep_for_us(2000) took " + std::to_string(took) + " us");

    // A time of 0 is a yield on Windows and an empty sleep on Linux. The check is that it comes back.
    rt.sleep_for_us(0);
    check(true, "delay: sleep_for_us(0) returns");
}

void check_globals(KernelState &k)
{
    const u32 g = k.globals();
    // The letters of each tag stand from its low byte up.
    const char *tags[] = {"erhT", "nevE", "atuM", "ameS", "emiT", "pmoC", "iveD", "eliF", "eriD", "bmyS"};
    for (u32 i = 0; i < 10; ++i) {
        const u32 t = g + i * globals::kObjectTypeSize;
        for (u32 j = 0; j < 0x18; j += 4)
            check(rd32(t + j) == 0, "object type " + std::to_string(i) + " is zero but its tag");
        char tag[5] = {};
        std::memcpy(tag, g_space->translate_virtual(t + globals::kPoolTag), 4);
        check(std::string(tag) == tags[i], std::string("pool tag ") + tags[i]);
    }
    check(rd32(g + globals::kOddObj) == 0x1000000 && rd32(g + globals::kOddObj + 4) == 1, "OddObj fields");
    check(rd32(g + globals::kOddObj + 8) == g + globals::kOddObj + 8 &&
              rd32(g + globals::kOddObj + 12) == g + globals::kOddObj + 8,
          "OddObj points at itself");
    check(rd8(g + globals::kUsbdBootEnumerationDoneEvent) == 1 &&
              rd32(g + globals::kUsbdBootEnumerationDoneEvent + 4) == 1,
          "the boot event is a signaled synchronization event");
    check(rd32(g + globals::kDispatcherLock) == 0 && rd32(g + globals::kObLock) == 0 && rd32(g + globals::kTlsLock) == 0,
          "the three locks are free");

    // The idle and the system process blocks.
    const u32 idle = k.idle_process();
    check(rd8(idle + kprocess::kProcessType) == 0 && rd32(idle + kprocess::kQuantum) == 0x7F, "idle process");
    check(rd8(idle + kprocess::kUnk1B) == 6 && rd32(idle + kprocess::kKernelStackSize) == 0x10000 &&
              rd16(idle + kprocess::kTlsSlotSize) == 0x80,
          "idle process sizes");
    check(list_is_empty(idle + kprocess::kThreadList) && list_is_empty(idle + kprocess::kUnk54), "idle process lists");
    const u32 sys = k.system_process();
    check(rd8(sys + kprocess::kProcessType) == 2 && rd8(sys + kprocess::kUnk18) == 2 && rd8(sys + kprocess::kUnk19) == 5 &&
              rd8(sys + kprocess::kUnk1A) == 9 && rd32(sys + kprocess::kQuantum) == 60,
          "system process");
    check(rd16(sys + kprocess::kTlsSlotSize) == 128 && rd32(sys + kprocess::kTlsSlotBitmap) == 0xFFFFFFFF &&
              rd32(sys + kprocess::kTlsSlotBitmap + 4) == 0,
          "system process TLS: 32 slots");
}

void check_variables(KernelState &k, const LoadedModule &m)
{
    u32 bound = 0;
    for (const ImportRecord &r : m.imports)
        if (r.variable && r.bound)
            ++bound;
    check(bound == 11 && m.unbound.empty(), "the eleven variables are bound, " + std::to_string(bound));
    const u32 version = k.variable(ordinal::kXboxKrnlVersion);
    check(rd16(version) == 2 && rd16(version + 2) == 0xFFFF && rd16(version + 4) == 0xFFFF && rd8(version + 6) == 0x80 &&
              rd8(version + 7) == 0,
          "XboxKrnlVersion");
    const u32 command = k.variable(ordinal::kExLoadedCommandLine);
    check(std::string(reinterpret_cast<const char *>(g_space->translate_virtual(command))) == "\"default.xex\"",
          "ExLoadedCommandLine");
    check(rd32(k.variable(ordinal::kVdGpuClockInMHz)) == 500, "VdGpuClockInMHz");
    check(rd32(k.variable(ordinal::kVdGlobalDevice)) == 0 && rd32(k.variable(ordinal::kVdGlobalXamDevice)) == 0,
          "the two devices");
    check(k.variable(ordinal::kVdGlobalDevice) >= 0xE0000000, "the video variables are in the physical heap");
    const u32 lock = k.variable(ordinal::kVdHSIOCalibrationLock);
    check(rd8(lock) == 1 && rd8(lock + 1) == 40 && rd32(lock + 4) == 0 && rd32(lock + 0x10) == 0xFFFFFFFF &&
              rd32(lock + 0x14) == 0 && rd32(lock + 0x18) == 0,
          "VdHSIOCalibrationLock: spin count 10000");
    check(rd32(k.variable(ordinal::kKeDebugMonitorData)) == 0 && rd32(k.variable(ordinal::kKeCertMonitorData)) == 0,
          "the two monitors");
    check(k.variable(ordinal::kExThreadObjectType) == k.globals(), "ExThreadObjectType is the first type");
    check(rd32(k.variable(ordinal::kXexExecutableModuleHandle)) == m.ldr_entry,
          "XexExecutableModuleHandle is the loader data entry");
    // Every variable slot of the image holds the variable's address.
    for (const ImportRecord &r : m.imports)
        if (r.variable)
            check(rd32(r.address) == k.variable(r.ordinal), "the slot of variable " + hex(r.ordinal));
    // ReXGlue's order of system heap allocations: each later variable lies higher.
    const u16 order[] = {ordinal::kKeDebugMonitorData, ordinal::kKeCertMonitorData, ordinal::kXboxHardwareInfo,
                         ordinal::kExConsoleGameRegion, ordinal::kXexExecutableModuleHandle,
                         ordinal::kExLoadedImageName, ordinal::kExLoadedCommandLine, ordinal::kXboxKrnlVersion,
                         ordinal::kKeTimeStampBundle};
    for (std::size_t i = 1; i < sizeof(order) / sizeof(order[0]); ++i)
        check(k.variable(order[i]) > k.variable(order[i - 1]), "allocation order at " + hex(order[i]));
    // KeTimeStampBundle moves.
    const u32 bundle = k.variable(ordinal::kKeTimeStampBundle);
    const u32 before = rd32(bundle + 16);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    check(rd32(bundle + 16) > before, "KeTimeStampBundle is updated");
    check(rd32(bundle) == 0 && rd32(bundle + 8) == 0 && rd32(bundle + 20) == 0, "KeTimeStampBundle's other words");
}

void check_thread(KernelState &k, Thread &t, const LoadedModule &m, bool main)
{
    const std::string who = main ? "main thread: " : "dispatch thread: ";
    const u32 g = t.guest_object();
    const u32 pcr = t.pcr();
    check(rd8(g) == 6, who + "type 6");
    check(rd32(g + 8) == kXObjSignature && rd32(g + 12) == t.handle(), who + "the handle stash");
    check(rd32(g - kObjectHeaderSize + kObjectHeaderTypePtr) != 0, who + "a type block in the header");
    check(rd8(g + th::kthread::kSuspendCount) == (main ? 1 : 0), who + "suspend count");
    check(rd32(g + 0x10) == g + 0x10 && rd32(g + 0x40) == g + 0x20 && rd32(g + 0x48) == g && rd32(g + 0x4C) == g + 0x18,
          who + "wait block links");
    check(rd16(g + 0x54) == 0x0100 && rd16(g + 0x56) == 0x0201, who + "wait block status and type");
    check(rd32(g + th::kthread::kStackBase) == t.stack_base() && rd32(g + th::kthread::kStackLimit) == t.stack_limit() &&
              rd32(g + th::kthread::kStackKernel) == t.stack_base() - 240,
          who + "stack fields");
    check(rd32(g + th::kthread::kTlsAddress) == t.tls_dynamic(), who + "TLS address");
    check(list_is_empty(g + 0x74) && list_is_empty(g + 0x7C), who + "APC lists");
    check(rd32(g + th::kthread::kProcess) == k.title_process(), who + "the title process");
    check(rd8(g + 0x8B) == 1 && rd32(g + 0x9C) == 0xFDFFD7FF, who + "may queue APCs, msr mask");
    check(rd32(g + 0xC0) == pcr + 0x100 && rd32(g + 0xC4) == pcr + 0x100, who + "prcb pointers");
    check(rd8(g + th::kthread::kProcessType) == 1 && rd8(g + th::kthread::kProcessTypeDup) == 1, who + "process type");
    check(rd32(g + 0xD0) == t.stack_base(), who + "stack_alloc_base holds the stack base");
    check(rd32(g + 0x130) != 0 || rd32(g + 0x134) != 0, who + "a create time");
    check(rd32(g + th::kthread::kThreadId) == t.thread_id() && rd32(g + th::kthread::kStartAddress) ==
                                                                   (main ? m.entry_point : 0),
          who + "id and start");
    check(list_is_empty(g + 0x144) && list_is_empty(g + 0x154), who + "timer and 154 lists");
    check(rd32(g + th::kthread::kCreationFlags) == (main ? 1u : 0u) && rd32(g + 0x17C) == 1, who + "flags, 17C");
    check(rd8(g + th::kthread::kCurrentCpu) == (main ? rd8(pcr + th::pcr::kCurrentCpu) : 0), who + "current cpu");

    // The processor control region.
    check(rd32(pcr + th::pcr::kTlsPtr) == t.tls_static(), who + "PCR TLS");
    check(rd32(pcr + th::pcr::kPcrPtr) == 0 && rd32(pcr + th::pcr::kPcrPtr + 4) == pcr, who + "PCR self");
    check(rd32(pcr + th::pcr::kCurrentThread) == g && rd32(pcr + th::pcr::kPrcbPtr) == pcr + 0x100, who + "PCR thread");
    check(rd32(pcr + th::pcr::kStackBase) == t.stack_base() && rd32(pcr + th::pcr::kStackEnd) == t.stack_limit(),
          who + "PCR stack");
    check(rd32(pcr + th::pcr::kDpcActive) == 0 && rd8(pcr + th::pcr::kCurrentIrql) == 0, who + "PCR dpc, irql");

    // TLS: 64 slots after 0x2C bytes of the image's raw data.
    check(m.header.tls.slot_count == 64 && m.header.tls.data_size == t.tls_dynamic() - t.tls_static(), who + "TLS split");
    check(std::memcmp(g_space->translate_virtual(t.tls_static()),
                      g_space->translate_virtual(m.header.tls.raw_data_address), m.header.tls.raw_data_size) == 0,
          who + "TLS raw data copied");
    bool slots_zero = true;
    for (u32 i = 0; i < 64; ++i)
        slots_zero = slots_zero && rd32(t.tls_dynamic() + i * 4) == 0;
    check(slots_zero, who + "TLS slots zero");

    // The stack: in the stack range, a guard page of 64 KB at each end without access, the rest 0xBE.
    check(t.stack_alloc_base() >= kStackRangeBegin && t.stack_base() < kStackRangeEnd, who + "stack range");
    check(t.stack_limit() - t.stack_alloc_base() == 0x10000, who + "low guard page");
    u32 protect = 0;
    bf::platform::memory::Heap *heap = g_space->lookup_heap(kStackRangeBegin);
    check(heap && heap->query_protect(t.stack_alloc_base(), &protect) && protect == 0, who + "low guard no access");
    check(heap && heap->query_protect(t.stack_base(), &protect) && protect == 0, who + "high guard no access");
    if (main) {
        check(rd8(t.stack_limit()) == 0xBE && rd8(t.stack_base() - 0x51) == 0xBE, who + "stack junk");
        bool clear = true;
        for (u32 i = 1; i <= 0x50; ++i)
            clear = clear && rd8(t.stack_base() - i) == 0;
        check(clear, who + "the frame at the top is zeros");
    }
}

const bf_start_dump::u8 *translate(void *context, bf_start_dump::u32 address)
{
    return static_cast<MappedGuestSpace *>(context)->translate_virtual(address);
}

bool query(void *context, bf_start_dump::u32 address, bf_start_dump::HeapRegion *out)
{
    bf::platform::memory::Heap *heap = static_cast<MappedGuestSpace *>(context)->lookup_heap(address);
    bf::platform::memory::RegionInfo info{};
    if (!heap || !heap->query_region_info(address, &info))
        return false;
    *out = {info.base_address, info.allocation_base, info.allocation_protect, info.allocation_size,
            info.region_size, info.state, info.protect};
    return true;
}

// The state for the differential with ReXGlue (dump.h, compare_dumps.py).
void write_dump(KernelState &k, const LoadedModule &m, Thread &main_thread, const char *path)
{
    bf_start_dump::Inputs in;
    in.translate = translate;
    in.query = query;
    in.context = g_space;
    in.globals = k.globals();
    std::size_t count = 0;
    const bf_start_dump::u16 *ordinals = bf_start_dump::variable_ordinals(&count);
    for (std::size_t i = 0; i < count; ++i)
        in.variables.push_back({ordinals[i], k.variable(ordinals[i])});
    in.ldr_xboxkrnl = k.kernel_modules()[0]->ldr_entry();
    in.ldr_xam = k.kernel_modules()[1]->ldr_entry();
    in.ldr_xbdm = k.kernel_modules()[2]->ldr_entry();
    in.ldr_default = m.ldr_entry;
    in.dispatch_thread = k.dispatch_thread()->guest_object();
    in.main_thread = main_thread.guest_object();
    std::FILE *out = std::fopen(path, "w");
    if (!out) {
        check(false, std::string("cannot write ") + path);
        return;
    }
    bf_start_dump::Writer(in, out).write();
    std::fclose(out);
}

}  // namespace

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2) {
        std::printf("usage: start_tests <default.xex> [--dump FILE]\n");
        return 2;
    }
    const char *dump_path = (argc >= 4 && std::string(argv[2]) == "--dump") ? argv[3] : nullptr;
    std::ifstream in(argv[1], std::ios::binary);
    std::vector<u8> file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (file.empty()) {
        std::printf("cannot read %s\n", argv[1]);
        return 2;
    }

    std::string error;
    std::unique_ptr<MappedGuestSpace> space = MappedGuestSpace::create(&error);
    if (!space) {
        std::printf("FAIL MappedGuestSpace::create: %s\n", error.c_str());
        return 2;
    }
    g_space = space.get();
    {
        KernelState kernel(*space);
        g_kernel = &kernel;
        check_globals(kernel);
        check_delay(g_kernel->runtime());

        // The function table, before the load, as ReXGlue's Runtime::Setup makes it.
        constexpr u32 kCodeBase = 0x82160000, kCodeSize = 0x94A1BC, kImageBase = 0x82000000, kImageSize = 0xDB0000;
        check(reserve_function_table(*space, kCodeBase, kCodeSize, kImageBase, kImageSize), "function table pages");
        bf::runtime::FunctionTable table(space->virtual_base(), {kCodeBase, kCodeSize, kImageBase, kImageSize});
        table.SetFunction(0x827D78B0, main_entry);
        g_child_entry = table.allocate_thunk(child_entry);
        check(g_child_entry == kCodeBase + kCodeSize, "the child gets the first thunk address");

        Module *module = kernel.create_user_module("\\Device\\Harddisk0\\Partition1\\default.xex");
        check(module->handle() == 0xF8000010, "the module handle follows the three kernel modules: " +
                                                   hex(module->handle()));
        LoadOptions options;
        options.module_handle = module->handle();
        LoadedModule loaded;
        if (!load_module(*space, file.data(), file.size(), &kernel, options, &loaded, &error)) {
            std::printf("FAIL load_module: %s\n", error.c_str());
            return 1;
        }
        check(rd32(loaded.ldr_entry + 0x48) == module->handle(), "the loader data entry has the module handle");
        check(kernel.set_executable_module(module, loaded, &error), "set_executable_module: " + error);
        check_variables(kernel, loaded);

        const u32 tp = kernel.title_process();
        check(rd8(tp + kprocess::kUnk18) == 10 && rd8(tp + kprocess::kUnk19) == 13 && rd8(tp + kprocess::kUnk1A) == 17,
              "title process unk fields");
        check(rd32(tp + kprocess::kKernelStackSize) == 0x40000, "title process stack size");
        check(rd32(tp + kprocess::kTlsDataSize) == loaded.header.tls.data_size &&
                  rd32(tp + kprocess::kTlsRawDataSize) == loaded.header.tls.raw_data_size &&
                  rd32(tp + kprocess::kTlsStaticDataAddress) == loaded.header.tls.raw_data_address,
              "title process TLS fields");
        check(rd16(tp + kprocess::kTlsSlotSize) == 256 && rd32(tp + kprocess::kTlsSlotBitmap) == 0xFFFFFFFF &&
                  rd32(tp + kprocess::kTlsSlotBitmap + 4) == 0xFFFFFFFF && rd32(tp + kprocess::kTlsSlotBitmap + 8) == 0,
              "title process TLS bitmap: 64 slots");
        const std::string image_name(
            reinterpret_cast<const char *>(space->translate_virtual(kernel.variable(ordinal::kExLoadedImageName))));
        check(image_name == "\\Device\\Harddisk0\\Partition1\\default.xex", "ExLoadedImageName " + image_name);

        Thread *dispatch = kernel.dispatch_thread();
        check(dispatch && dispatch->handle() == 0xF8000014 && dispatch->name() == "Kernel Dispatch (F8000014)",
              "the dispatch thread");
        if (dispatch)
            check_thread(kernel, *dispatch, loaded, false);
        // Work given to the dispatch thread runs.
        std::atomic<int> ran{0};
        kernel.dispatch([&ran] { ran = 1; });
        for (int i = 0; i < 2000 && !ran; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        check(ran == 1, "the dispatch thread runs work");

        Thread *main_thread = kernel.prepare_module_launch();
        check(main_thread != nullptr, "prepare_module_launch");
        if (!main_thread) {
            std::printf("%d checks, %d failed\n", g_checks, g_failed + 1);
            return 1;
        }
        check(main_thread->handle() == 0xF8000018 && main_thread->name() == "Main XThread (F8000018)",
              "the main thread: " + main_thread->name());
        check(main_thread->thread_id() == 2, "the main thread id follows the dispatch thread's");
        check(main_thread->stack_base() - main_thread->stack_limit() == 0x40000, "the header's stack size");
        check_thread(kernel, *main_thread, loaded, true);
        check(rd32(tp + kprocess::kThreadCount) == 2, "the title process has two threads");
        const u32 head = tp + kprocess::kThreadList;
        check(rd32(head) == dispatch->guest_object() + 0x110 && rd32(head + 4) == main_thread->guest_object() + 0x110,
              "the thread list: dispatch, then main");
        check(rd32(main_thread->stack_base() - 0x54) == 0xBEBEBEBE, "the main thread has not run");
        if (dump_path)
            write_dump(kernel, loaded, *main_thread, dump_path);

        g_scratch = space->system_heap_alloc(16, 0x20);
        const u32 main_stack_base = main_thread->stack_base();
        u32 previous = 0xFFFFFFFF;
        check(main_thread->resume(&previous) == th::kStatusSuccess && previous == 1, "resume");
        main_thread->wait();

        check(g_main.r1 == main_stack_base - 0xA0 && g_main.above == main_stack_base - 0x50,
              "the entry has a frame above it: " + hex(g_main.r1) + " " + hex(g_main.above));
        check(g_main.r13 == main_thread->pcr() && g_main.r3 == 0,
              "the entry's r1, r13 and r3: " + hex(g_main.r1) + " " + hex(g_main.r13) + " " + hex(g_main.r3) + " base " +
                  hex(main_stack_base) + " pcr " + hex(main_thread->pcr()));
        check(g_main.bound, "the guest thread is bound");
        check(g_main.current_type == 1, "KeGetCurrentProcessType is the title's");
        check(g_main.create_status == 0 && g_main.child_handle == 0xF800001C && g_main.child_id == 3,
              "ExCreateThread on this runtime: " + hex(g_main.create_status) + " " + hex(g_main.child_handle));
        check(g_main.resume_status == 0 && g_main.previous_count == 1, "NtResumeThread");
        check(g_main.child_ended && g_main.child_exit == 7, "the child ran and ended with 7");
        check(g_child.r3 == 0x5555 && g_child.current, "the child's start context and binding");
        check(g_child.r1 > kStackRangeBegin && g_child.r1 < kStackRangeEnd, "the child's stack");
        check(g_child.lr == 0xBCBCBCBC, "the child's return address: " + hex(g_child.lr));
        check(g_main.child_state == 4 && g_main.child_exit_time, "the child's end: its state and its time");
        check(g_main.second_resume == 0 && g_main.second_count == 0 && g_main.count_after == 0,
              "a second resume leaves the count at 0");
        check(g_main.cpus[0] == 4 && g_main.cpus[1] == 2 && g_main.cpus[2] == 4 && g_main.cpus[3] == 0,
              "the processors of new threads: " + hex(g_main.cpus[0]) + " " + hex(g_main.cpus[1]) + " " +
                  hex(g_main.cpus[2]) + " " + hex(g_main.cpus[3]));
        check(g_main.no_function_exit == 0, "a thread with no function ends with 0");

        const u32 mg = main_thread->guest_object();
        check(rd32(mg + th::kthread::kExitStatus) == 0x1234 && rd32(mg + th::kthread::kSignalState) == 1 &&
                  rd8(mg + th::kthread::kTerminated) == 1,
              "the main thread's end");
        for (int i = 0; i < 2000 && rd32(tp + kprocess::kThreadCount) != 1; ++i)  // a thread signals, then leaves
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        check(rd32(tp + kprocess::kThreadCount) == 1, "only the dispatch thread is left in the title process");
        check(rd32(head) == dispatch->guest_object() + 0x110 && rd32(head + 4) == dispatch->guest_object() + 0x110,
              "the thread list after the end");
        check(main_thread->stack_alloc_base() == 0, "the main thread's stack is freed");
        main_thread->release();
        g_kernel = nullptr;
    }
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
