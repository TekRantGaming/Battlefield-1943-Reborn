// See sockaddr.h.

#include "sockaddr.h"

#include <cstdio>
#include <cstring>

#include "guest.h"
#include "layout.h"

namespace bf::net {

InetAddress read_guest_inet(const uint8_t *base, uint32_t address)
{
    InetAddress out;
    std::memcpy(&out.port, base + address + layout::sockaddr_in::port, 2);
    std::memcpy(&out.ip, base + address + layout::sockaddr_in::address, 4);
    return out;
}

void write_guest_inet(uint8_t *base, uint32_t address, const InetAddress &value)
{
    uint8_t *out = base + address;
    std::memset(out, 0, layout::sockaddr_in::size);
    out[1] = uint8_t(layout::sockaddr_in::af_inet);
    std::memcpy(out + layout::sockaddr_in::port, &value.port, 2);
    std::memcpy(out + layout::sockaddr_in::address, &value.ip, 4);
}

void write_guest_inet_length(uint8_t *base, uint32_t length_address)
{
    store_be32(base, length_address, layout::sockaddr_in::size);
}

bool is_loopback(uint32_t ip)
{
    uint8_t first;
    std::memcpy(&first, &ip, 1);
    return first == 127;
}

std::optional<uint32_t> parse_dotted(const char *text)
{
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (!text || std::sscanf(text, "%u.%u.%u.%u", &a, &b, &c, &d) != 4)
        return std::nullopt;
    return uint32_t(a << 24 | b << 16 | c << 8 | d);
}

bool rewrite_bind_to_loopback(uint8_t *base, uint32_t address, uint32_t loopback)
{
    if (!address)
        return false;
    const uint8_t *in = base + address;
    if (in[0] != 0 || in[1] != 2 || in[4] || in[5] || in[6] || in[7])
        return false;
    store_be32(base, address + layout::sockaddr_in::address, loopback);
    return true;
}

}  // namespace bf::net
