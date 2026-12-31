// Platform net, XAM system group (task T-0052): guest memory as the entries of this group see it.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

#include "common/guest.h"

namespace bf::net::xam_system {

// The host address of a guest address is base plus the address.
struct Guest {
    uint8_t *base = nullptr;

    uint8_t *ptr(uint32_t address) const { return base + address; }
    uint16_t load16(uint32_t address) const { return load_be16(ptr(address), 0); }
    uint32_t load32(uint32_t address) const { return load_be32(ptr(address), 0); }
    void store32(uint32_t address, uint32_t value) const { store_be32(ptr(address), 0, value); }
    void store64(uint32_t address, uint64_t value) const
    {
        uint8_t *p = ptr(address);
        store_be32(p, 0, uint32_t(value >> 32));
        store_be32(p, 4, uint32_t(value));
    }
    void fill(uint32_t address, uint8_t value, size_t size) const { std::memset(ptr(address), value, size); }

    // ReXGlue's string arguments: up to the first zero. A null pointer is the empty string.
    uint32_t length8(uint32_t address) const
    {
        return address ? uint32_t(std::strlen(reinterpret_cast<const char *>(ptr(address)))) : 0;
    }
    std::string string8(uint32_t address, uint32_t length) const
    {
        return address ? std::string(reinterpret_cast<const char *>(ptr(address)), length) : std::string();
    }
    // ReXGlue's wide string argument (MappedPtr<char16_t>::value) is a view of the guest's units as the host
    // reads them, with no swap. XamShowKeyboardUI copies such a view with a swap, so the default text lands in
    // the game's buffer with the two bytes of each unit reversed. Kept.
    std::u16string string16_unswapped(uint32_t address) const
    {
        std::u16string text;
        if (address) {
            for (uint32_t at = address; const uint16_t c = load16(at); at += 2)
                text.push_back(char16_t(swap16(c)));
        }
        return text;
    }
    // ReXGlue's copy_and_swap_truncating: at most count less 1 units, then one zero. The rest stays.
    void store_string16(uint32_t address, const std::u16string &text, uint32_t count) const
    {
        if (!count)
            return;
        const uint32_t n = text.size() < count - 1 ? uint32_t(text.size()) : count - 1;
        uint8_t *p = ptr(address);
        for (uint32_t i = 0; i < n; ++i)
            store_be16(p, 2 * i, uint16_t(text[i]));
        store_be16(p, 2 * n, 0);
    }
};

}  // namespace bf::net::xam_system
