// The table of functions by guest address, and the calls from the host into the guest.
#pragma once

#include <mutex>
#include <unordered_map>

#include "context.h"
#include "registrar.h"

namespace bf::runtime
{

// Addresses kept behind the code for functions of the host.
inline constexpr u32 kThunkReserve = 0x10000;
// What a call from the host returns for an address without a function.
inline constexpr u64 kNoFunctionResult = 0xDEADBABE;

struct CodeLayout
{
    u32 code_base;
    u32 code_size;
    u32 image_base;
    u32 image_size;

    // The table lies in guest space right after the image: 8 bytes for each 4 of code.
    u32 table_address() const { return image_base + image_size; }
    u32 table_size() const { return (code_size + kThunkReserve) * 2; }
    bool holds(u32 address) const { return address - code_base < code_size + kThunkReserve; }
};

class FunctionTable final : public rex::runtime::IModuleRegistrar
{
public:
    // The guest memory of the table must be committed and writable (the loader's work). The table is
    // cleared and becomes the one of the process. Make it before any guest thread runs.
    FunctionTable(u8 *base, const CodeLayout &layout);
    ~FunctionTable();
    FunctionTable(const FunctionTable &) = delete;
    FunctionTable &operator=(const FunctionTable &) = delete;

    static FunctionTable *current();

    bool SetFunction(u32 guest_address, PPCFunc *function) override;
    // The generated list ends with a null function.
    void install(const PPCFuncMapping *mappings);
    PPCFunc *get(u32 guest_address) const;

    // Gives a host function a guest address, so that guest code can call it through a pointer. 0 when full.
    u32 allocate_thunk(PPCFunc *function);

    // Calls from the host on the guest thread of ctx.
    u64 execute(PPCContext &ctx, u32 address, const u64 *args, std::size_t count);
    // The same, then every register as before (an APC).
    u64 execute_trap(PPCContext &ctx, u32 address, const u64 *args, std::size_t count);
    // An interrupt: under the global lock, with the TLS pointer of the PCR cleared.
    u64 execute_interrupt(PPCContext &ctx, u32 address, const u64 *args, std::size_t count);

    u8 *base;
    CodeLayout layout;

private:
    bool run(PPCContext &ctx, u32 address);

    mutable std::recursive_mutex mutex_;
    std::unordered_map<u32, PPCFunc *> functions_;
    u32 next_thunk_;
};

// The guest thread this host thread runs, or nulls.
struct GuestThread
{
    PPCContext *ctx = nullptr;
    u8 *base = nullptr;
};

GuestThread current_thread();
// Returns the one before.
GuestThread bind_thread(GuestThread thread);

// The lock interrupts and the kernel share.
std::recursive_mutex &global_lock();

} // namespace bf::runtime
