// The function table, the fallback of a call through a pointer and the calls from the host into the guest.

#include "bf/runtime/dispatch.h"

#include <atomic>
#include <cstdlib>
#include <cstring>

#include "bf/runtime/log.h"

namespace bf::runtime
{
namespace
{

// A call from the host leaves this much above the new frame: a linkage area, and 64 bytes more since some
// game functions write past their frame into the caller's.
constexpr u32 kExecuteFrame = 64 + 112;
constexpr u32 kExecuteStackArguments = 0x54;
constexpr u64 kExecuteReturn = 0xBCBCBCBC;
constexpr std::size_t kExecuteRegisters = 8;
constexpr std::size_t kInterruptRegisters = 5;

std::atomic<FunctionTable *> g_current{nullptr};
std::atomic<IndirectResolver> g_resolver{nullptr};
std::atomic<bool> g_skip_invalid{false};
std::atomic<u32> g_skipped{0};
thread_local GuestThread t_thread;

void invalid_function(PPCContext &ctx, u8 *)
{
    if (g_skip_invalid.load(std::memory_order_relaxed))
    {
        const u32 n = ++g_skipped;
        // The first 20, then each power of two.
        if (n <= 20 || (n & (n - 1)) == 0)
            write_log(LogLevel::error,
                      "Call to invalid or unregistered function at guest address 0x{:08X} skipped (caller's return "
                      "address 0x{:08X}); {} skipped so far",
                      ctx.last_indirect_target, static_cast<u32>(ctx.lr), n);
        ctx.r3.u64 = 0;
        return;
    }
    write_log(LogLevel::fatal,
              "Call to invalid or unregistered function at guest address 0x{:08X} (caller's return address 0x{:08X})",
              ctx.last_indirect_target, static_cast<u32>(ctx.lr));
    std::abort();  // the program's handler of SIGABRT writes a crash report (port/reborn/patches/0018)
}

void set_register_arguments(PPCContext &ctx, const u64 *args, std::size_t count, std::size_t most)
{
    PPCRegister *const registers[kExecuteRegisters] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6,
                                                       &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
    for (std::size_t i = 0; i < count && i < most; ++i)
        registers[i]->u64 = args[i];
}

} // namespace

void set_indirect_resolver(IndirectResolver resolver)
{
    g_resolver.store(resolver, std::memory_order_release);
}

void set_invalid_call_skip(bool skip)
{
    g_skip_invalid.store(skip, std::memory_order_relaxed);
}

PPCFunc *ResolveIndirectFunction(u32 target)
{
    if (const IndirectResolver resolver = g_resolver.load(std::memory_order_acquire))
        return resolver(target);
    if (FunctionTable *table = FunctionTable::current())
        if (PPCFunc *function = table->get(target))
            return function;
    return &invalid_function;
}

GuestThread current_thread()
{
    return t_thread;
}

GuestThread bind_thread(GuestThread thread)
{
    const GuestThread before = t_thread;
    t_thread = thread;
    return before;
}

std::recursive_mutex &global_lock()
{
    static std::recursive_mutex lock;
    return lock;
}

FunctionTable::FunctionTable(u8 *guest_base, const CodeLayout &code)
    : base(guest_base), layout(code), next_thunk_(code.code_base + code.code_size)
{
    std::memset(guest_pointer(base, layout.table_address()), 0, layout.table_size());
    g_current.store(this, std::memory_order_release);
}

FunctionTable::~FunctionTable()
{
    FunctionTable *self = this;
    g_current.compare_exchange_strong(self, nullptr);
}

FunctionTable *FunctionTable::current()
{
    return g_current.load(std::memory_order_acquire);
}

bool FunctionTable::SetFunction(u32 guest_address, PPCFunc *function)
{
    std::lock_guard guard(mutex_);
    if (!layout.holds(guest_address))
    {
        write_log(LogLevel::error, "SetFunction: address {:08X} is outside the code", guest_address);
        return false;
    }
    functions_[guest_address] = function;
    const u32 slot = layout.table_address() + (guest_address - layout.code_base) * 2;
    std::memcpy(guest_pointer(base, slot), &function, sizeof(function));
    return true;
}

void FunctionTable::install(const PPCFuncMapping *mappings)
{
    for (const PPCFuncMapping *m = mappings; m->host; ++m)
        SetFunction(static_cast<u32>(m->guest), m->host);
}

PPCFunc *FunctionTable::get(u32 guest_address) const
{
    std::lock_guard guard(mutex_);
    const auto found = functions_.find(guest_address);
    return found == functions_.end() ? nullptr : found->second;
}

u32 FunctionTable::allocate_thunk(PPCFunc *function)
{
    std::lock_guard guard(mutex_);
    const u32 address = next_thunk_;
    if (!layout.holds(address))
    {
        write_log(LogLevel::error, "no guest address is left for a host function");
        return 0;
    }
    if (!SetFunction(address, function))
        return 0;
    next_thunk_ += 4;
    return address;
}

bool FunctionTable::run(PPCContext &ctx, u32 address)
{
    PPCFunc *function = get(address);
    if (!function)
    {
        write_log(LogLevel::error, "Execute({:08X}): no function at this address", address);
        return false;
    }
    const GuestThread thread_before = bind_thread({&ctx, base});
    ctx.r1.u64 -= kExecuteFrame;
    const u64 lr_before = ctx.lr;
    ctx.lr = kExecuteReturn;

    function(ctx, base);

    ctx.lr = lr_before;
    ctx.r1.u64 += kExecuteFrame;
    bind_thread(thread_before);
    return true;
}

u64 FunctionTable::execute(PPCContext &ctx, u32 address, const u64 *args, std::size_t count)
{
    set_register_arguments(ctx, args, count, kExecuteRegisters);
    // Past the registers only the low word is passed.
    for (std::size_t i = kExecuteRegisters; i < count; ++i)
    {
        const u32 at = static_cast<u32>(ctx.r1.u64) + kExecuteStackArguments - kExecuteFrame +
                       static_cast<u32>(i - kExecuteRegisters) * 8;
        const u32 word = __builtin_bswap32(static_cast<u32>(args[i]));
        std::memcpy(guest_pointer(base, at), &word, sizeof(word));
    }
    return run(ctx, address) ? ctx.r3.u64 : kNoFunctionResult;
}

u64 FunctionTable::execute_trap(PPCContext &ctx, u32 address, const u64 *args, std::size_t count)
{
    const PPCContext saved = ctx;
    const u64 result = execute(ctx, address, args, count);
    ctx = saved;
    ctx.fpscr.restoreGuestBits(saved.fpscr.csr);
    return result;
}

u64 FunctionTable::execute_interrupt(PPCContext &ctx, u32 address, const u64 *args, std::size_t count)
{
    std::lock_guard guard(global_lock());
    set_register_arguments(ctx, args, count, kInterruptRegisters);

    u8 *const pcr_tls = guest_pointer(base, ctx.r13.u32);
    u32 tls_before;
    std::memcpy(&tls_before, pcr_tls, sizeof(tls_before));
    std::memset(pcr_tls, 0, sizeof(tls_before));

    // The old runtime's oddity, kept: without a function the TLS pointer stays cleared.
    if (!run(ctx, address))
        return kNoFunctionResult;

    std::memcpy(pcr_tls, &tls_before, sizeof(tls_before));
    return ctx.r3.u64;
}

} // namespace bf::runtime
