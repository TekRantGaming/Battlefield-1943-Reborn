// Ports below 1024 on Linux, as Reborn moves them (`socket_fixes.cpp`, `private_match.h` at 96ff0b1f).
//
// The game binds ports below 1024 (the server's 1003, the client's VDP port 1000). Linux allows that only to
// root, so a guest bind to such a port gets one 30000 higher on the host, and every port that leaves or reaches
// this machine through the loopback address is moved the same way, so two games on one PC still find each
// other. Windows needs no move: there every function gives the port back unchanged.
//
// The server of a match that this PC hosts moves its ports by another number when it has no address of its own and
// port 1003 is taken: BF_LOOPBACK_SHIFT, from port/reborn/src/match_address.cpp. It alone gets that variable.
//
// All ports here are network order values as held in memory (`InetAddress::port`). Each function has a
// `_moved` form that takes the move as an argument, 0 for none, so the tests can check every rule on any host.
#pragma once

#include <cstdint>
#include <cstdlib>

namespace bf::net {

constexpr uint16_t host_port_shift = 30000;  // private_match.h kHostPortShift

// The number that `text` asks for, else this system's own: 30000 on Linux, 0 on Windows. Below 1024 nothing is won,
// and above 48000 they would lie among the ports that a system gives out by itself.
uint16_t low_port_shift_from(const char *text);

inline uint16_t low_port_shift()
{
    static const uint16_t shift = low_port_shift_from(std::getenv("BF_LOOPBACK_SHIFT"));
    return shift;
}

uint16_t host_bind_port_moved(uint16_t shift, uint16_t port);
uint16_t host_send_port_moved(uint16_t shift, uint32_t ip, uint16_t port);
uint16_t guest_own_port_moved(uint16_t shift, uint16_t port);
uint16_t guest_source_port_moved(uint16_t shift, uint32_t ip, uint16_t port);

// The port a guest bind to `port` gets on this host.
inline uint16_t host_bind_port(uint16_t port)
{
    return host_bind_port_moved(low_port_shift(), port);
}

// The port a datagram to `ip`:`port` goes to on this host (moved only for this machine's own addresses).
inline uint16_t host_send_port(uint32_t ip, uint16_t port)
{
    return host_send_port_moved(low_port_shift(), ip, port);
}

// A host port of this machine as the guest knows it (getsockname).
inline uint16_t guest_own_port(uint16_t port)
{
    return guest_own_port_moved(low_port_shift(), port);
}

// The port a datagram from `ip`:`port` is reported from to the guest.
inline uint16_t guest_source_port(uint32_t ip, uint16_t port)
{
    return guest_source_port_moved(low_port_shift(), ip, port);
}

}  // namespace bf::net
