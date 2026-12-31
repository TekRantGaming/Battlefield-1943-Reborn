// XNetXnAddrToInAddr and XNetInAddrToXnAddr as Reborn 0.4.8 answers them (`online_services.cpp`).
//
// On the console a secure address stands for a player's XNADDR and session key id, made by the Xbox security
// gateway. On PC there is no gateway: plain IP needs no key exchange, so the XNADDR's own IPv4 address (its
// first 4 bytes) is the address, and the XNADDR and key id are remembered by that address for the reverse
// lookup. ReXGlue stubs both to fail; a host of a console hosted private match then dropped every joiner with
// "XNetXnAddrToInAddr failed" (Reborn run duo8).
//
// Registers: XNetXnAddrToInAddr(caller r3, &xnaddr r4, &xnkid r5, &address r6) and
// XNetInAddrToXnAddr(caller r3, address r4, &xnaddr r5, &xnkid r6). The address in r4 is the value a guest
// load of the 4 address bytes gives, and the table is keyed by that value.
#pragma once

#include <cstdint>
#include <map>
#include <mutex>

#include "layout.h"

namespace bf::net {

constexpr uint32_t e_invalidarg = 0x80070057u;  // E_INVALIDARG

class SecureAddressTable {
public:
    // XNetXnAddrToInAddr: returns r3.
    uint32_t xnaddr_to_inaddr(uint8_t *base, uint32_t xnaddr, uint32_t xnkid, uint32_t out);

    // XNetInAddrToXnAddr: returns r3.
    uint32_t inaddr_to_xnaddr(uint8_t *base, uint32_t address, uint32_t xnaddr, uint32_t xnkid);

private:
    struct Entry {
        uint8_t xnaddr[layout::xnaddr::size] = {};
        uint8_t xnkid[layout::xnkid::size] = {};
    };
    std::mutex mutex_;
    std::map<uint32_t, Entry> entries_;
};

}  // namespace bf::net
