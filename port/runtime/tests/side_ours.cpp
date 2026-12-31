// The differential test's side on our runtime.

#include "../include/bf/runtime/dispatch.h"
#include "side_host.h"

#include "../include/rex/image_info.h"

extern const rex::PPCImageInfo PPCImageConfig;
void bf1943_RegisterFunctions(rex::runtime::IModuleRegistrar *registrar);

const bf_test::Host *g_test_host;

BF_TEST_EXPORT void bf_test_import(std::uint32_t index, PPCContext &ctx, std::uint8_t *base)
{
    g_test_host->import(index, ctx, base);
}

BF_TEST_EXPORT std::uint32_t bf_test_setup(std::uint8_t *base, const bf_test::Host *host)
{
    using namespace bf::runtime;
    g_test_host = host;

    const CodeLayout layout{PPCImageConfig.code_base, PPCImageConfig.code_size, PPCImageConfig.image_base,
                            PPCImageConfig.image_size};
    if (layout.table_address() != bf_test::kTableBase || layout.table_size() != bf_test::kTableSize)
        return 0;

    static FunctionTable table(base, layout);
    bf1943_RegisterFunctions(&table);
    // The generated list and the generated registration must name the same functions.
    for (const PPCFuncMapping *m = PPCImageConfig.func_mappings; m->host; ++m)
        if (table.get(static_cast<u32>(m->guest)) != m->host)
            return 0;

    set_indirect_resolver(host->resolve);
    set_time_base_source(host->time_base);
    set_device_fallback(host->device_load, host->device_store);
    set_log_sink([](LogLevel, const char *, std::uint64_t) {});
    set_log_level(LogLevel::fatal);
    return sizeof(PPCContext);
}
