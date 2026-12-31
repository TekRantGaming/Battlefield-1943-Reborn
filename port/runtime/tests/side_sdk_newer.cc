// The differential test's reference side for the form locals: the same generated code on SDK 0.12's headers.
//
// The SDK's libraries are not linked. The few functions its headers leave outside are answered by the test, the same
// way as on our side. runtime_build.side_flags takes the import marks off their declarations.

#include <csetjmp>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <unordered_map>

#include <rex/chrono.h>
#include <rex/kernel/function_dispatcher.h>
#include <rex/kernel/module.h>
#include <rex/ppc/context.h>
#include <rex/ppc/mmio.h>
#include <rex/ppc/recompiled_code.h>

#include "side_host.h"

void bf1943_RegisterFunctions(rex::kernel::IFunctionRegistrar *registrar);

static const bf_test::Host *g_host;

namespace
{

struct TableWriter final : rex::kernel::IFunctionRegistrar
{
    std::uint8_t *base = nullptr;

    bool SetFunction(std::uint32_t address, ::PPCFunc *function) override
    {
        std::uint8_t *slot = base + bf_test::kTableBase + (address - bf_test::kCodeBase) * 2;
        std::memcpy(slot, &function, sizeof(function));
        return true;
    }
};

std::unordered_map<std::uint32_t, std::jmp_buf> g_buffers;

std::uint32_t read_device(void *, std::uint32_t address)
{
    std::uint32_t value = 0;
    g_host->device_load(address, &value);
    return value;
}

void write_device(void *, std::uint32_t address, std::uint32_t value)
{
    g_host->device_store(address, value);
}

} // namespace

namespace rex
{

u64 Clock::QueryGuestTickCount()
{
    return g_host->time_base();
}

namespace ppc
{

namespace detail
{
MMIORecipient mmio_slots[2] = {{nullptr, read_device, write_device}, {nullptr, read_device, write_device}};
} // namespace detail

u32 MMIOLoad32(u32 address)
{
    return read_device(nullptr, address);
}

void MMIOStore32(u32 address, u32 value)
{
    write_device(nullptr, address, value);
}

u8 MMIOLoad8(u32 address)
{
    return static_cast<u8>(read_device(nullptr, address & ~3u) >> ((3 - (address & 3)) * 8));
}

u16 MMIOLoad16(u32 address)
{
    return static_cast<u16>(read_device(nullptr, address & ~3u) >> ((2 - (address & 2)) * 8));
}

void MMIONarrowStore(u32, u32)
{
    std::abort();
}

PPCFunc *ResolveFunction(u32 target)
{
    return g_host->resolve(target);
}

void Trap(PPCContext &, ::u8 *, u16)
{
}

std::jmp_buf &GetJumpBuffer(u32 address)
{
    return g_buffers[address];
}

void LongJump(u32 address, int value)
{
    const auto found = g_buffers.find(address);
    if (found != g_buffers.end())
        std::longjmp(found->second, value);
    std::abort();
}

void UnimplementedInstruction(const char *opcode)
{
    throw std::runtime_error(opcode);
}

} // namespace ppc
} // namespace rex

BF_TEST_EXPORT void bf_test_import(std::uint32_t index, PPCContext &ctx, std::uint8_t *base)
{
    g_host->import(index, ctx, base);
}

BF_TEST_EXPORT std::uint32_t bf_test_setup(std::uint8_t *base, const bf_test::Host *host)
{
    g_host = host;
    std::memset(base + bf_test::kTableBase, 0, bf_test::kTableSize);
    static TableWriter writer;
    writer.base = base;
    bf1943_RegisterFunctions(&writer);
    return sizeof(PPCContext);
}
