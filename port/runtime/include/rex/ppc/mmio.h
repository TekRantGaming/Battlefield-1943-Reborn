// An include name of the generated code and of the hooks, on our runtime. No SDK header is behind it.
#pragma once

#include "../../bf/runtime/calls.h"

namespace rex::ppc
{

namespace detail
{
inline constexpr const bf::runtime::DeviceSlot (&mmio_slots)[2] = bf::runtime::device_slots;
} // namespace detail

inline constexpr bool IsMMIOBlockAddress(u32 address)
{
    return bf::runtime::in_device_block(address);
}
// Only for an address IsMMIOBlockAddress says yes to, as the generated macros ask it.
inline u32 MMIOLoad32(u32 address)
{
    return bf::runtime::device_slots[0].read(nullptr, address);
}
inline void MMIOStore32(u32 address, u32 value)
{
    bf::runtime::device_slots[0].write(nullptr, address, value);
}
[[noreturn]] inline void MMIONarrowStore(u32 address, u32 size)
{
    bf::runtime::narrow_device_store(address, size);
}

} // namespace rex::ppc
