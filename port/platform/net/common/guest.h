// Guest memory access for the net and XAM code of task T-0018.
//
// The game's memory is in the Xbox byte order (big endian). Every value our code reads or writes there goes
// through these helpers, never through a host copy of a structure. `base` is the host address of guest
// address 0, as the recompiled code passes it to an import.
//
// The socket code also moves network order values (ports and IPv4 addresses) between guest memory and host
// socket structures as raw bytes. That only works because the bytes are copied, not converted, so the host's
// own byte order does not matter for them. Host order values (a port number to compare) are built with
// `swap16` and assume a little endian host, as Reborn does; the static check below keeps that assumption true.
#pragma once

#include <bit>
#include <cstdint>
#include <cstring>

static_assert(std::endian::native == std::endian::little, "the net code assumes a little endian host");

namespace bf::net {

inline uint16_t load_be16(const uint8_t *base, uint32_t address)
{
    const uint8_t *p = base + address;
    return uint16_t(uint16_t(p[0]) << 8 | p[1]);
}

inline uint32_t load_be32(const uint8_t *base, uint32_t address)
{
    const uint8_t *p = base + address;
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}

inline void store_be16(uint8_t *base, uint32_t address, uint16_t value)
{
    base[address] = uint8_t(value >> 8);
    base[address + 1] = uint8_t(value);
}

inline void store_be32(uint8_t *base, uint32_t address, uint32_t value)
{
    uint8_t *p = base + address;
    p[0] = uint8_t(value >> 24);
    p[1] = uint8_t(value >> 16);
    p[2] = uint8_t(value >> 8);
    p[3] = uint8_t(value);
}

// The word that tells another thread that the words written before it are there: written last, in one piece, and seen
// after them on every processor.
inline void publish_be32(uint8_t *base, uint32_t address, uint32_t value)
{
    __atomic_store_n(reinterpret_cast<uint32_t *>(base + address), __builtin_bswap32(value), __ATOMIC_RELEASE);
}

// The bytes of a u16 swapped: a network order port as held in host memory to its number, and back.
constexpr uint16_t swap16(uint16_t value)
{
    return uint16_t(value >> 8 | value << 8);
}

}  // namespace bf::net
