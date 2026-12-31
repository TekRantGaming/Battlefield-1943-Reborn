// SDK 0.12's own kernel inside a test. See sdk_kernel.h. How a tool starts the kernel without a game and how a guest
// thread is made for a test follow the SDK's src/codegen/tool_runtime.cpp and tests/unit/kernel/kernel_fixture.cpp
// (BSD 3 clause, see port/runtime/NOTICE.md).
#include "sdk_kernel.h"

#include <cstring>
#include <future>
#include <map>
#include <mutex>
#include <utility>

#include <rex/app/app.h>
#include <rex/apu/audio_system.h>
#include <rex/cli.h>
#include <rex/filesystem/file_system.h>
#include <rex/gpu/graphics_system.h>
#include <rex/hid/input_system.h>
#include <rex/kernel/export.h>
#include <rex/kernel/function_dispatcher.h>
#include <rex/kernel/heap.h>
#include <rex/kernel/thread_state.h>
#include <rex/kernel/title_paths.h>
#include <rex/kernel/title_runtime.h>
#include <rex/memory.h>
#include <rex/path_settings.h>
#include <rex/ppc/context.h>
#include <rex/ppc/image.h>
#include <rex/setting.h>
#include <rex/ui/ui_system.h>

// What rexkernel.dll exports for the SDK's own tests (src/kernel/test_access.h).
namespace rex::kernel {
REX_KERNEL_API GuestAddressSpace &GetAddressSpace(TitleRuntime &runtime);
REX_KERNEL_API FunctionDispatcher &GetFunctionDispatcher(TitleRuntime &runtime);
REX_KERNEL_API void StartDPCQueue(TitleRuntime &runtime);
} // namespace rex::kernel

namespace bf::platform::tests {

namespace {

namespace kernel = rex::kernel;

// Where the kernel may put its thunks: a range no test asks for.
constexpr uint32_t kCodeBase = 0x8F000000;
constexpr uint32_t kCodeSize = 0x10000;
constexpr uint32_t kImageSize = 0x100000;

// An application of the SDK with no driver at all.
class QuietApp final : public rex::app::App
{
public:
    explicit QuietApp(std::filesystem::path root) : App("sdk_kernel_test"), root_(std::move(root)) {}
    ~QuietApp() override { Shutdown(); }

protected:
    rex::Result<void> OnConfigure(rex::SettingsRegistry &) override
    {
        using rex::SettingLayer;
        REX_TRY_VOID(REX_PATHS().user_root.SetText(SettingLayer::kTitle, (root_ / "user").string()));
        REX_TRY_VOID(root.SetText(SettingLayer::kTitle, root_.string()));
        REX_TRY_VOID(GetUI().GetSettings().driver.SetText(SettingLayer::kTitle, "none"));
        REX_TRY_VOID(GetInput().GetSettings().drivers.SetText(SettingLayer::kTitle, "none"));
        REX_TRY_VOID(GetAudio().GetSettings().driver.SetText(SettingLayer::kTitle, "none"));
        REX_TRY_VOID(GetGraphics().GetSettings().driver.SetText(SettingLayer::kTitle, "none"));
        return rex::Ok();
    }

private:
    std::filesystem::path root_;
};

::PPCFunc *entry_of(kernel::ExportModule module, const char *name)
{
    static std::map<std::pair<int, std::string>, ::PPCFunc *> known;
    static std::mutex lock;
    std::lock_guard<std::mutex> hold(lock);
    const auto key = std::make_pair(int(module), std::string(name));
    if (const auto it = known.find(key); it != known.end())
        return it->second;
    ::PPCFunc *found = nullptr;
    for (const kernel::ExportEntry &one : kernel::GetExports(module))
        if (one.name == name)
            found = one.fn;
    return known[key] = found;
}

// The guest function of Caller::routine.
std::mutex g_calls_lock;
std::vector<std::array<uint32_t, 3>> g_calls;

void note_call(PPCContext &ctx, uint8_t *)
{
    std::lock_guard<std::mutex> hold(g_calls_lock);
    g_calls.push_back({ctx.r3.u32, ctx.r4.u32, ctx.r5.u32});
}

class GuestCaller final : public SdkKernel::Caller
{
public:
    GuestCaller(PPCContext &ctx, uint8_t *base, kernel::TitleRuntime &runtime, uint32_t routine)
        : ctx_(ctx), base_(base), runtime_(runtime), routine_(routine)
    {
    }

    uint32_t kernel(const char *name, std::initializer_list<uint64_t> arguments) override
    {
        return call(kernel::ExportModule::kXboxkrnl, name, arguments);
    }
    uint32_t xam(const char *name, std::initializer_list<uint64_t> arguments) override
    {
        return call(kernel::ExportModule::kXAM, name, arguments);
    }
    uint8_t *memory(uint32_t address) override
    {
        return kernel::GetAddressSpace(runtime_).TranslateVirtual(address);
    }
    uint32_t allocate(uint32_t bytes) override
    {
        const uint32_t address = kernel::GetAddressSpace(runtime_).SystemHeapAlloc(bytes);
        std::memset(memory(address), 0, bytes);
        return address;
    }
    uint32_t routine() override { return routine_; }
    std::vector<std::array<uint32_t, 3>> routine_calls() override
    {
        std::lock_guard<std::mutex> hold(g_calls_lock);
        return std::exchange(g_calls, {});
    }

private:
    uint32_t call(kernel::ExportModule module, const char *name, std::initializer_list<uint64_t> arguments)
    {
        ::PPCFunc *function = entry_of(module, name);
        if (!function)
        {
            std::fprintf(stderr, "the SDK has no entry %s\n", name);
            std::abort();
        }
        PPCRegister *const registers[] = {&ctx_.r3, &ctx_.r4, &ctx_.r5, &ctx_.r6,
                                          &ctx_.r7, &ctx_.r8, &ctx_.r9, &ctx_.r10};
        const uint64_t stack = ctx_.r1.u64;
        if (arguments.size() > 8)
        {
            if (!extra_)
                extra_ = allocate(0x1000);
            ctx_.r1.u64 = extra_ + 0x800;
        }
        size_t index = 0;
        for (const uint64_t value : arguments)
        {
            if (index < 8)
                registers[index]->u64 = value;
            else
            {
                uint8_t *to = memory(ctx_.r1.u32 + 0x50 + uint32_t(index - 8) * 8);
                for (int byte = 0; byte < 8; ++byte)
                    to[byte] = uint8_t(value >> (56 - 8 * byte));
            }
            ++index;
        }
        function(ctx_, base_);
        ctx_.r1.u64 = stack;
        return ctx_.r3.u32;
    }

    PPCContext &ctx_;
    uint8_t *base_;
    kernel::TitleRuntime &runtime_;
    const uint32_t routine_;
    uint32_t extra_ = 0;
};

// What a new guest thread runs: r3 is the number of its work.
std::mutex g_work_lock;
std::map<uint32_t, std::function<void(SdkKernel::Caller &)>> g_work;
uint32_t g_next_work = 1;
uint32_t g_routine = 0;

void thread_start(PPCContext &ctx, uint8_t *base)
{
    std::function<void(SdkKernel::Caller &)> work;
    {
        std::lock_guard<std::mutex> hold(g_work_lock);
        const auto it = g_work.find(ctx.r3.u32);
        work = std::move(it->second);
        g_work.erase(it);
    }
    GuestCaller caller(ctx, base, kernel::GetCurrent(), g_routine);
    work(caller);
    ctx.r3.u64 = 0;
}

} // namespace

struct SdkKernel::Impl
{
    std::unique_ptr<QuietApp> app;
    std::unique_ptr<kernel::TitleRuntime> runtime;
    uint32_t start_thunk = 0;
    std::string error;

    rex::Result<void> start(const std::filesystem::path &game, const std::filesystem::path &work)
    {
        app = std::make_unique<QuietApp>(work);
        REX_TRY_VOID(app->Init(rex::CLIArgList::Parse(std::span<const std::string>{})));
        runtime = std::make_unique<kernel::TitleRuntime>(rex::ppc::PPCImage{});
        kernel::TitlePaths &title = runtime->GetTitlePaths();
        REX_TRY_VOID(title.game_root.Set(game));
        REX_TRY_VOID(title.entry.Set(std::string()));
        REX_TRY_VOID(title.imports.Set(std::string()));
        REX_TRY_VOID(runtime->Load());
        kernel::FunctionDispatcher &dispatcher = kernel::GetFunctionDispatcher(*runtime);
        if (!dispatcher.InitializeFunctionTable(kCodeBase, kCodeSize, kCodeBase, kImageSize, true))
            return rex::Err(rex::Error{rex::ErrorCategory::kRuntime, "no function table", 0});
        start_thunk = dispatcher.AllocateThunk(&thread_start, 0);
        g_routine = dispatcher.AllocateThunk(&note_call, 0);
        kernel::StartDPCQueue(*runtime);
        return rex::Ok();
    }
};

SdkKernel::SdkKernel(const std::filesystem::path &game, const std::filesystem::path &work)
    : impl_(std::make_unique<Impl>())
{
    std::error_code ignored;
    std::filesystem::create_directories(work / "user", ignored);
    if (auto done = impl_->start(game, work); !done)
        impl_->error = done.error().message.empty() ? "no reason given" : done.error().message;
}

SdkKernel::~SdkKernel()
{
    if (impl_->runtime)
        impl_->runtime->Unload();
    impl_->runtime.reset();
    impl_->app.reset();
}

bool SdkKernel::started() const
{
    return impl_->error.empty();
}

const std::string &SdkKernel::error() const
{
    return impl_->error;
}

bool SdkKernel::mount(const std::string &device, const std::filesystem::path &folder, bool writable)
{
    namespace fs = rex::filesystem;
    return impl_->runtime->GetFileSystem()
        .Mount({device, fs::ProviderType::kHostDirectory, folder,
                writable ? fs::MountFlags::kWritable : fs::MountFlags::kNone, {}})
        .has_value();
}

bool SdkKernel::unmount(const std::string &device)
{
    return impl_->runtime->GetFileSystem().Unmount(device).has_value();
}

bool SdkKernel::link(const std::string &name, const std::string &target)
{
    return impl_->runtime->GetFileSystem().Link(name, target).has_value();
}

bool SdkKernel::unlink(const std::string &name)
{
    return impl_->runtime->GetFileSystem().Unlink(name).has_value();
}

void SdkKernel::run(const std::function<void(Caller &)> &body)
{
    kernel::TitleRuntime &runtime = *impl_->runtime;
    // The calling thread becomes a guest thread for as long as it makes the new one.
    kernel::ThreadState state(0, 0, 0, &kernel::GetAddressSpace(runtime), &runtime);
    kernel::ThreadState *previous = kernel::ThreadState::Get();
    kernel::ThreadState::Bind(&state);
    GuestCaller caller(*state.GetContext(), kernel::GetAddressSpace(runtime).GetVirtualMembase(), runtime,
                       g_routine);

    std::promise<void> finished;
    std::future<void> done = finished.get_future();
    uint32_t number = 0;
    {
        std::lock_guard<std::mutex> hold(g_work_lock);
        number = g_next_work++;
        g_work[number] = [&](Caller &guest) {
            body(guest);
            finished.set_value();
        };
    }
    const uint32_t handle_out = caller.allocate(4);
    const uint32_t status =
        caller.kernel("ExCreateThread", {handle_out, 0x10000, 0, 0, impl_->start_thunk, number, 0});
    if (status)
    {
        std::fprintf(stderr, "ExCreateThread of the SDK answered %08X\n", status);
        std::abort();
    }
    done.wait();
    const uint8_t *word = caller.memory(handle_out);
    caller.kernel("NtClose", {uint64_t(uint32_t(word[0]) << 24 | uint32_t(word[1]) << 16 | uint32_t(word[2]) << 8 | word[3])});
    kernel::ThreadState::Bind(previous);
}

} // namespace bf::platform::tests
