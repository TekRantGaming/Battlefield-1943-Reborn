// The title's start on our kernel state with the recompiled game code (task T-0165), with no ReXGlue header or
// library: start_entry <default.xex>
//
// It makes the guest space, the kernel state and the function table of all the game's functions, loads
// default.xex with load_module, sets the executable module, makes the main thread suspended at the entry point
// and resumes it. The entry (xstart, 0x827D78B0) runs as recompiled code until its first call into the kernel.
// Every kernel and XAM import of this program is a stub (entry_run.py writes them): the first one called records
// its name and the thread's registers and ends the thread. The test then checks where the thread got to.
#include <bf/loader/start/kernel_state.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <bf/runtime/dispatch.h>
#include <rex/image_info.h>

#include "platform/core/memory/native/mapped_space.h"

extern const rex::PPCImageInfo PPCImageConfig;

using namespace bf::loader;
using namespace bf::loader::start;
namespace th = bf::platform::threads;
using bf::platform::memory::MappedGuestSpace;

namespace {

constexpr u32 kStubExit = 0xC0DE0001;

std::atomic<const char *> g_first{nullptr};
std::atomic<int> g_calls{0};
u32 g_lr = 0;
u32 g_r1 = 0;
u32 g_r3 = 0;
u32 g_r13 = 0;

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

}  // namespace

// Called by every import stub.
extern "C" void bf_start_entry_import(const char *name, PPCContext &ctx)
{
    g_calls.fetch_add(1);
    const char *expected = nullptr;
    if (g_first.compare_exchange_strong(expected, name)) {
        g_lr = static_cast<u32>(ctx.lr);
        g_r1 = ctx.r1.u32;
        g_r3 = ctx.r3.u32;
        g_r13 = ctx.r13.u32;
    }
    if (Thread *t = Thread::current())
        t->exit(static_cast<int>(kStubExit));
    std::printf("FAIL: import %s called outside a guest thread\n", name);
    std::fflush(stdout);
    std::_Exit(3);
}

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc < 2) {
        std::printf("usage: start_entry <default.xex>\n");
        return 2;
    }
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

    // A watchdog: the entry must reach a kernel call within a minute.
    std::thread([] {
        std::this_thread::sleep_for(std::chrono::seconds(60));
        std::printf("FAIL: no kernel call within 60 s\n");
        std::fflush(stdout);
        std::_Exit(4);
    }).detach();

    KernelState kernel(*space);
    const rex::PPCImageInfo &image = PPCImageConfig;
    check(reserve_function_table(*space, image.code_base, image.code_size, image.image_base, image.image_size),
          "function table pages");
    bf::runtime::FunctionTable table(space->virtual_base(),
                                     {image.code_base, image.code_size, image.image_base, image.image_size});
    table.install(image.func_mappings);

    Module *module = kernel.create_user_module("\\Device\\Harddisk0\\Partition1\\default.xex");
    LoadOptions options;
    options.module_handle = module->handle();
    LoadedModule loaded;
    if (!load_module(*space, file.data(), file.size(), &kernel, options, &loaded, &error)) {
        std::printf("FAIL load_module: %s\n", error.c_str());
        return 1;
    }
    check(loaded.entry_point == 0x827D78B0, "the entry point");
    check(table.get(loaded.entry_point) != nullptr, "the entry has recompiled code");
    if (!kernel.set_executable_module(module, loaded, &error)) {
        std::printf("FAIL set_executable_module: %s\n", error.c_str());
        return 1;
    }
    Thread *main_thread = kernel.prepare_module_launch();
    if (!main_thread) {
        std::printf("FAIL prepare_module_launch\n");
        return 1;
    }
    const u32 stack_base = main_thread->stack_base();
    const u32 stack_limit = main_thread->stack_limit();
    const u32 pcr = main_thread->pcr();
    check(main_thread->name() == "Main XThread (F8000018)", "the main thread: " + main_thread->name());

    const auto began = std::chrono::steady_clock::now();
    u32 previous = 0;
    check(main_thread->resume(&previous) == th::kStatusSuccess && previous == 1, "resume");
    main_thread->wait();
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();

    const char *first = g_first.load();
    check(first != nullptr, "the entry reached a kernel call");
    const u32 g = main_thread->guest_object();
    check(load32(*space, g + th::kthread::kExitStatus) == kStubExit, "the thread ended in the stub");
    check(load32(*space, g + th::kthread::kSignalState) == 1, "the thread block is signaled");
    check(g_r13 == pcr, "r13 is the main thread's processor control region");
    check(g_r1 < stack_base && g_r1 >= stack_limit, "r1 is in the main thread's stack: " + hex(g_r1));
    check(g_calls.load() == 1, "one kernel call");
    // The entry found the header through XexExecutableModuleHandle and the loader data entry.
    if (first && std::string(first) == "RtlImageXexHeaderField")
        check(g_r3 == loaded.guest_header, "RtlImageXexHeaderField gets the header copy: " + hex(g_r3));
    std::printf("first kernel call: %s, from %s, r3 %s, r1 %s (%u bytes of stack used), after %.1f ms\n",
                first ? first : "(none)", hex(g_lr).c_str(), hex(g_r3).c_str(), hex(g_r1).c_str(), stack_base - g_r1,
                ms);
    main_thread->release();
    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    std::fflush(stdout);
    // The kernel state and the table go with the process: the watchdog thread is still asleep.
    std::_Exit(g_failed ? 1 : 0);
}
