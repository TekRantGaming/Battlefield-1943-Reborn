// See secure_address.h.

#include "secure_address.h"

#include <cstring>

#include "guest.h"

namespace bf::net {

uint32_t SecureAddressTable::xnaddr_to_inaddr(uint8_t *base, uint32_t xnaddr, uint32_t xnkid, uint32_t out)
{
    if (!xnaddr || !out)
        return e_invalidarg;
    const uint32_t address = load_be32(base, xnaddr + layout::xnaddr::ina);
    {
        std::lock_guard lock(mutex_);
        Entry &entry = entries_[address];
        std::memcpy(entry.xnaddr, base + xnaddr, layout::xnaddr::size);
        // Without a key id the one seen before with this address stays (zeros for a new address).
        if (xnkid)
            std::memcpy(entry.xnkid, base + xnkid, layout::xnkid::size);
    }
    store_be32(base, out, address);
    return 0;
}

uint32_t SecureAddressTable::inaddr_to_xnaddr(uint8_t *base, uint32_t address, uint32_t xnaddr, uint32_t xnkid)
{
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(address);
    if (it == entries_.end())
        return e_invalidarg;  // not an address this console was given
    if (xnaddr)
        std::memcpy(base + xnaddr, it->second.xnaddr, layout::xnaddr::size);
    if (xnkid)
        std::memcpy(base + xnkid, it->second.xnkid, layout::xnkid::size);
    return 0;
}

}  // namespace bf::net
