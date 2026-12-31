// The host switches and the plain types the recompiled game code and Reborn's hooks expect.
// x86 64 bit with SSE4.1 on Windows and Linux. Nothing here is game code or an SDK header.
#pragma once

#include <cstddef>
#include <cstdint>

#if !defined(__x86_64__) && !defined(_M_X64)
#error "the runtime needs an x86 64 bit host"
#endif

// The generated pch tests these names in #if. Every one of them must be defined.
#if defined(_WIN32)
#define REX_PLATFORM_WIN32 1
#define REX_PLATFORM_LINUX 0
#elif defined(__linux__)
#define REX_PLATFORM_WIN32 0
#define REX_PLATFORM_LINUX 1
#else
#error "the runtime supports Windows and Linux"
#endif
#define REX_PLATFORM_MAC 0
// The header of SDK 0.12's generated code asks this one: code adds nothing to an address (physical_host_offset).
#define REX_PHYSICAL_OFFSET_IN_CODE 0
#define REX_ARCH_AMD64 1
#define REX_ARCH_ARM64 0

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using i8 = std::int8_t;
using i16 = std::int16_t;
using i32 = std::int32_t;
using i64 = std::int64_t;
using f32 = float;
using f64 = double;

namespace bf::runtime
{

// What a guest address needs besides the base: nothing. The physical window at E0000000 shows physical memory from its
// second page, and the host maps it so on both systems (port/platform/core/memory/native/host_pages.cpp). SDK 0.10
// mapped that window on Windows from the first page, and every load and store of its generated code asked for the
// address and added the page. The comparisons with SDK 0.10 (BF_RUNTIME_SDK_0_10) still do.
inline constexpr u32 physical_host_offset([[maybe_unused]] u32 address)
{
#if REX_PLATFORM_WIN32 && defined(BF_RUNTIME_SDK_0_10)
    return address >= 0xE0000000u ? 0x1000u : 0u;
#else
    return 0u;
#endif
}

inline u8 *guest_pointer(u8 *base, u32 address)
{
    return base + address + physical_host_offset(address);
}

} // namespace bf::runtime
