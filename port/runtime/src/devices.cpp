// The registers of the Xbox 360's chips: nobody answers, but a test may.

#include "bf/runtime/devices.h"

#include <atomic>

#include "bf/runtime/host.h"
#include "bf/runtime/log.h"

namespace bf::runtime
{
namespace
{

std::atomic<DeviceLoad> g_load{nullptr};
std::atomic<DeviceStore> g_store{nullptr};

// The first one is a line of the log. No part of the game that we know of comes here.
void tell(const char *what, u32 address)
{
    static std::atomic<bool> told{false};
    if (!told.exchange(true, std::memory_order_relaxed))
        write_log(LogLevel::warn, "the game {} the register {:08X} of a chip that this program does not have", what,
                  address);
}

} // namespace

void set_device_fallback(DeviceLoad load, DeviceStore store)
{
    g_load.store(load, std::memory_order_release);
    g_store.store(store, std::memory_order_release);
}

DeviceBus *DeviceBus::global_handler()
{
    static DeviceBus bus;
    return &bus;
}

bool DeviceBus::CheckLoad(u32 address, u32 *value)
{
    *value = 0;
    if (const DeviceLoad load = g_load.load(std::memory_order_acquire))
        return load(address, value);
    tell("read", address);
    return false;
}

bool DeviceBus::CheckStore(u32 address, u32 value)
{
    if (const DeviceStore store = g_store.load(std::memory_order_acquire))
        return store(address, value);
    tell("wrote", address);
    return false;
}

} // namespace bf::runtime
