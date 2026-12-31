// IPv4 socket addresses between guest memory and host sockets.
//
// The guest's sockaddr_in holds its port and address in network order, the same bytes a host sockaddr_in
// holds. So the bytes are copied as they are, never converted. ReXGlue's own sendto and recvfrom convert them
// through its byte swapping fields and get them wrong (127.0.0.1:1003 sent to 1.0.0.127 on port 60163, the
// sender's port swapped); Reborn replaced both with this copy (`socket_fixes.cpp`, run join2), and its bind,
// connect and WSARecvFrom move the same raw bytes. VERIFIED by reading both sources.
#pragma once

#include <cstdint>
#include <optional>

namespace bf::net {

// A port and an IPv4 address in network order, as the bytes sit in memory. `port` and `ip` can be stored
// straight into a host sockaddr_in (`sin_port`, `sin_addr.s_addr`).
struct InetAddress {
    uint16_t port = 0;
    uint32_t ip = 0;
};

// The port and address bytes of the guest sockaddr_in at `address`. The family is not read, as Reborn's
// sendto does not read it.
InetAddress read_guest_inet(const uint8_t *base, uint32_t address);

// A guest sockaddr_in as Reborn's recvfrom, getsockname, getpeername and WSARecvFrom write it: 16 bytes
// zeroed, family 2 big endian, then the port and address bytes.
void write_guest_inet(uint8_t *base, uint32_t address, const InetAddress &value);

// The guest's address length word after such a write: 16, big endian.
void write_guest_inet_length(uint8_t *base, uint32_t length_address);

// The first byte of the address is 127 (an address of this machine).
bool is_loopback(uint32_t ip);

// An IPv4 address in dotted form as Reborn's BF_LOOPBACK_ADDR is read: four numbers, each taken as it is
// (no range check), as a host order value. Nothing when the text does not have four numbers.
std::optional<uint32_t> parse_dotted(const char *text);

// Reborn's bind for unattended tests (BF_LOOPBACK_ONLY=1): a bind to every interface (family 2, address
// 0.0.0.0) is made a bind to `loopback` (host order) instead, so no firewall prompt appears. Returns whether
// it rewrote the guest's sockaddr. The guest's bytes stay rewritten after the call, as in Reborn.
bool rewrite_bind_to_loopback(uint8_t *base, uint32_t address, uint32_t loopback);

}  // namespace bf::net
