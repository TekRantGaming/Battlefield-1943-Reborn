// The differential test's reference side: the same generated code on the SDK's headers.
//
// The SDK's runtime library is not linked. The few functions its headers leave outside are answered by the
// test, the same way as on our side.

#include <cstring>

#include <rex/ppc.h>
#include <rex/chrono/clock.h>
#include <rex/logging.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/mmio_handler.h>

#include "side_host.h"

void bf1943_RegisterFunctions(rex::runtime::IModuleRegistrar *registrar);

static const bf_test::Host *g_host;

namespace
{

struct TableWriter final : rex::runtime::IModuleRegistrar
{
    std::uint8_t *base = nullptr;

    bool SetFunction(std::uint32_t address, ::PPCFunc *function) override
    {
        std::uint8_t *slot = base + bf_test::kTableBase + (address - bf_test::kCodeBase) * 2;
        std::memcpy(slot, &function, sizeof(function));
        return true;
    }
};

alignas(16) unsigned char g_device_bus[256];

} // namespace

namespace rex
{

// No logger, so nothing is logged.
spdlog::logger *GetLoggerRaw(LogCategoryId)
{
    return nullptr;
}

LogCategoryId RegisterLogCategory(const char *)
{
    return LogCategoryId(0);
}

namespace chrono
{

std::uint64_t Clock::QueryGuestTickCount()
{
    return g_host->time_base();
}

} // namespace chrono

namespace runtime
{

PPCFunc *ResolveIndirectFunction(std::uint32_t target)
{
    return g_host->resolve(target);
}

MMIOHandler *MMIOHandler::global_handler()
{
    // The two functions below are all that is reached, and neither reads the object.
    return reinterpret_cast<MMIOHandler *>(g_device_bus);
}

bool MMIOHandler::CheckLoad(std::uint32_t address, std::uint32_t *value)
{
    return g_host->device_load(address, value);
}

bool MMIOHandler::CheckStore(std::uint32_t address, std::uint32_t value)
{
    return g_host->device_store(address, value);
}

} // namespace runtime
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
