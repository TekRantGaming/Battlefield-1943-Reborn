// The kernel as Reborn's code reads it: the guest thread it runs on, the list of the guest threads, and the
// achievements. Nothing is kept here but the achievements: the threads are the host's (host.h).
#pragma once

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <bf/runtime/context.h>
#include <bf/runtime/function.h>

#include "achievements.h"
#include "host.h"
#include "memory.h"
#include "title_data.h"
#include "types.h"

namespace bf::reborn
{
// The language of the title for a value of the setting user_language, a number of XGetLanguage's: 0 is the PC's own (or
// English when the title has none of the PC's), a number that is no language is English.
std::uint32_t resolve_title_language(std::uint32_t setting);
// The same for the setting as it stands at the first call: SDK 0.12 asks once too, when the title starts.
std::uint32_t title_language();
} // namespace bf::reborn

namespace rex::runtime
{

class ThreadState
{
public:
    // The guest thread this host thread runs, or null.
    static ThreadState *Get();

    PPCContext *GetContext() const { return context_; }
    rex::memory::Memory *GetAddressSpace() const; // the guest memory
    u32 GetThreadID() const;

    void bind(PPCContext *context) { context_ = context; }

private:
    PPCContext *context_ = nullptr;
};

class FunctionDispatcher
{
public:
    PPCFunc *GetFunction(u32 guest_address) const;
};

} // namespace rex::runtime

namespace rex::kernel
{

// A guest thread as the registry lists it.
class ListedThread
{
public:
    struct CreationParams
    {
        u32 start_address = 0;
        u32 start_context = 0;
    };

    explicit ListedThread(::bf::reborn::GuestThreadInfo info) : info_(std::move(info))
    {
        params_ = {info_.start_address, info_.start_context};
        state_.bind(info_.context);
    }

    runtime::ThreadState *GetThreadState() { return &state_; }
    u32 GetThreadID() const { return info_.id; }
    u32 GetHandle() const { return info_.handle; }
    bool IsMainThread() const { return info_.main; }
    bool IsGuestThread() const { return info_.guest; }
    const CreationParams *GetCreationParams() const { return &params_; }
    const std::string &GetName() const { return info_.name; }

private:
    ::bf::reborn::GuestThreadInfo info_;
    CreationParams params_;
    runtime::ThreadState state_;
};

// SDK 0.12's thread registry: the guest threads as the host lists them when asked (Reborn 0.4.8.7's dev_stacks.cpp).
class ThreadRegistry
{
public:
    explicit ThreadRegistry(::bf::reborn::Host &host) : host_(host) {}
    // A view of each thread at the time of the call. Its context lives while the thread does.
    std::vector<std::shared_ptr<ListedThread>> All() const;

private:
    ::bf::reborn::Host &host_;
};

} // namespace rex::kernel

namespace rex::system
{

// SDK 0.12's title runtime as KernelState::runtime() gives it: only its thread registry.
class KernelRuntime
{
public:
    explicit KernelRuntime(bf::reborn::Host &host) : threads_(host) {}
    kernel::ThreadRegistry &GetThreadRegistry() { return threads_; }

private:
    kernel::ThreadRegistry threads_;
};

class KernelState
{
public:
    explicit KernelState(bf::reborn::Host &host);
    ~KernelState();
    KernelState(const KernelState &) = delete;
    KernelState &operator=(const KernelState &) = delete;

    rex::memory::Memory *memory() { return &memory_; }
    runtime::FunctionDispatcher *function_dispatcher() { return &dispatcher_; }
    AchievementManager &achievements() { return achievements_; }
    KernelRuntime &runtime() { return runtime_; }
    // SDK 0.12 gives the database as an object of its own (rex::filesystem::IXDBFTitleData). Null never.
    std::unique_ptr<util::XdbfGameData> title_xdbf() const;
    u32 title_id() const;
    void LoadAchievementsData(const std::filesystem::path &user_root);
    void TerminateTitle();

private:
    bf::reborn::Host &host_;
    rex::memory::Memory memory_;
    runtime::FunctionDispatcher dispatcher_;
    AchievementManager achievements_;
    KernelRuntime runtime_;
};

// Null until the runtime is set up.
KernelState *kernel_state();

} // namespace rex::system

namespace rex::runtime
{
inline system::KernelState *current_kernel_state() { return system::kernel_state(); }
} // namespace rex::runtime

#define REX_KERNEL_STATE() (::rex::runtime::current_kernel_state())
#define REX_KERNEL_MEMORY() (REX_KERNEL_STATE()->memory())
