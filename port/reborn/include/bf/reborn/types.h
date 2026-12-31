// The plain types Reborn's own code takes from the old interface: results and big endian fields.
#pragma once

#include <cstdint>
#include <cstring>
#include <type_traits>

#include <bf/runtime/platform.h>

namespace rex
{

using X_STATUS = std::uint32_t;
using X_RESULT = std::uint32_t;

template <typename T>
T byte_swap(T value)
{
    static_assert(std::is_trivially_copyable_v<T>);
    if constexpr (sizeof(T) == 1)
    {
        return value;
    }
    else
    {
        using Bits = std::conditional_t<sizeof(T) == 2, std::uint16_t,
                                        std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>>;
        static_assert(sizeof(T) == sizeof(Bits));
        Bits bits;
        std::memcpy(&bits, &value, sizeof(bits));
        if constexpr (sizeof(T) == 2)
            bits = __builtin_bswap16(bits);
        else if constexpr (sizeof(T) == 4)
            bits = __builtin_bswap32(bits);
        else
            bits = __builtin_bswap64(bits);
        std::memcpy(&value, &bits, sizeof(bits));
        return value;
    }
}

// A value kept in the Xbox byte order.
template <typename T>
struct be
{
    T raw{};

    be() = default;
    be(T value) : raw(byte_swap(value)) {}
    be &operator=(T value)
    {
        raw = byte_swap(value);
        return *this;
    }
    operator T() const { return byte_swap(raw); }
    T get() const { return byte_swap(raw); }

    template <typename V>
    be &operator|=(V value)
    {
        return *this = static_cast<T>(get() | value);
    }
    template <typename V>
    be &operator&=(V value)
    {
        return *this = static_cast<T>(get() & value);
    }
    template <typename V>
    be &operator+=(V value)
    {
        return *this = static_cast<T>(get() + value);
    }
};

} // namespace rex

// Macros, since Reborn writes them without a namespace.
#define X_STATUS_SUCCESS (static_cast<::rex::X_STATUS>(0x00000000))
#define X_STATUS_UNSUCCESSFUL (static_cast<::rex::X_STATUS>(0xC0000001))

#define X_ERROR_SUCCESS (static_cast<::rex::X_RESULT>(0x0000))
#define X_ERROR_BAD_ARGUMENTS (static_cast<::rex::X_RESULT>(0x00A0))
#define X_ERROR_FUNCTION_FAILED (static_cast<::rex::X_RESULT>(0x065B))
#define X_ERROR_DEVICE_NOT_CONNECTED (static_cast<::rex::X_RESULT>(0x048F))
#define X_ERROR_EMPTY (static_cast<::rex::X_RESULT>(0x10D2))
