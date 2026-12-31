// See ports.h.

#include "ports.h"

#include "guest.h"
#include "sockaddr.h"

namespace bf::net {

uint16_t low_port_shift_from(const char *text)
{
    const long asked = text ? std::strtol(text, nullptr, 10) : 0;
    if (asked >= 1024 && asked <= 48000)
        return uint16_t(asked);
#if defined(_WIN32)
    return 0;
#else
    return host_port_shift;
#endif
}

uint16_t host_bind_port_moved(uint16_t shift, uint16_t port)
{
    if (!shift)
        return port;
    const uint16_t number = swap16(port);
    return number > 0 && number < 1024 ? swap16(uint16_t(number + shift)) : port;
}

uint16_t host_send_port_moved(uint16_t shift, uint32_t ip, uint16_t port)
{
    if (!shift)
        return port;
    return is_loopback(ip) ? host_bind_port_moved(shift, port) : port;
}

uint16_t guest_own_port_moved(uint16_t shift, uint16_t port)
{
    if (!shift)
        return port;
    const uint16_t number = swap16(port);
    return number > shift && number < shift + 1024 ? swap16(uint16_t(number - shift))
                                                                        : port;
}

uint16_t guest_source_port_moved(uint16_t shift, uint32_t ip, uint16_t port)
{
    if (!shift)
        return port;
    return is_loopback(ip) ? guest_own_port_moved(shift, port) : port;
}

}  // namespace bf::net
