// Where the server of a match that this PC hosts has its game socket. Reborn gives it an address of its own inside the
// PC, 127.0.0.11, beside the player's game on 127.0.0.1. Some VPNs and firewalls let nothing pass there but 127.0.0.1:
// what is sent to any other address inside the PC is gone, without an error (PIA for Windows, 26 December 2026). Then the
// server ran, the backend listed it, and nobody could join it, not even the one who hosts it.
//
// So two sockets try it before a match starts. Where nothing comes back the server lives on 127.0.0.1 too, which is what
// a server without an address of its own always did. Its port, 1003, is another than the player's, 1000.
// patches/0093-a-match-beside-a-vpn.patch
#pragma once

#include <cstdint>
#include <string>

namespace bf::reborn
{

struct MatchAddress
{
    std::string address;     // the server's BF_LOOPBACK_ADDR
    std::uint16_t shift = 0; // its BF_LOOPBACK_SHIFT (port/platform/net/common/ports.h), 0: as this system has it
};

// `wanted`, "127.0.0.11", when it answers. Less than a millisecond when it does, a third of a second when it does not.
// BF_MATCH_ADDRESS=<address> takes that one and tries nothing.
MatchAddress match_address(const std::string &wanted);

// Whether a datagram from an address of this PC to itself arrives. Host order.
bool datagram_comes_back(std::uint32_t address);

namespace testing
{
extern bool (*comes_back)(std::uint32_t address);
}

} // namespace bf::reborn
