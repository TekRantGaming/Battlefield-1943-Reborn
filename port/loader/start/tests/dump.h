// The kernel state's guest memory after the main thread is prepared, written as named regions (task T-0165).
// Both sides of the differential use it: start_tests --dump (ours) and rex/start_dump_rex.cpp (ReXGlue's). Each
// side finds the start addresses its own way; from there the regions are found the same way, through guest
// memory. compare_dumps.py compares two such files. Plain C++: no header of either side.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace bf_start_dump {

using u8 = std::uint8_t;
using u16 = std::uint16_t;
using u32 = std::uint32_t;

// What a heap says of the region at an address (ReXGlue's HeapAllocationInfo).
struct HeapRegion {
    u32 base_address, allocation_base, allocation_protect, allocation_size, region_size, state, protect;
};

struct Inputs {
    const u8 *(*translate)(void *context, u32 address) = nullptr;
    bool (*query)(void *context, u32 address, HeapRegion *out) = nullptr;
    void *context = nullptr;
    u32 globals = 0;
    struct Var {
        u16 ordinal;
        u32 address;
    };
    std::vector<Var> variables;  // the xboxkrnl variables with their own memory
    u32 ldr_xboxkrnl = 0, ldr_xam = 0, ldr_xbdm = 0, ldr_default = 0;
    u32 dispatch_thread = 0;  // the KTHREADs
    u32 main_thread = 0;
};

// The size of each variable with its own memory, as ReXGlue makes it.
inline u32 variable_size(u16 ordinal)
{
    switch (ordinal) {
    case 0x00AD:
        return 24;
    case 0x0156:
        return 16;
    case 0x0158:
        return 8;
    case 0x01AE:
        return 1024;
    case 0x01AF:
        return 256;
    case 0x01C1:
        return 28;
    default:
        return 4;
    }
}

class Writer {
public:
    Writer(const Inputs &in, std::FILE *out) : in_(in), out_(out) {}

    u32 be32(u32 address) const
    {
        const u8 *p = in_.translate(in_.context, address);
        return (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | u32(p[3]);
    }
    u16 be16(u32 address) const
    {
        const u8 *p = in_.translate(in_.context, address);
        return static_cast<u16>((p[0] << 8) | p[1]);
    }

    void region(const std::string &name, u32 address, u32 size)
    {
        std::fprintf(out_, "region %s %08X %X ", name.c_str(), address, size);
        const u8 *p = in_.translate(in_.context, address);
        static const char digits[] = "0123456789ABCDEF";
        std::string hex;
        hex.reserve(size * 2);
        for (u32 i = 0; i < size; ++i) {
            hex += digits[p[i] >> 4];
            hex += digits[p[i] & 15];
        }
        std::fputs(hex.c_str(), out_);
        std::fputc('\n', out_);
    }

    // An address range with no bytes written (the guard pages, which the host does not let us read).
    void range(const std::string &name, u32 address, u32 size)
    {
        std::fprintf(out_, "range %s %08X %X\n", name.c_str(), address, size);
    }

    void thread(const std::string &who, u32 kthread)
    {
        region("object_" + who, kthread - 0x18, 0x18 + 0xAB0);
        const u32 type = be32(kthread - 0x18 + 0x10);
        if (type)
            region("type_" + who, type, 0x1C);
        const u32 pcr = be32(kthread + 0xC0) - 0x100;
        region("pcr_" + who, pcr, 0x2D8);
        const u32 tls = be32(pcr);
        const u32 process = be32(kthread + 0x84);
        const u32 tls_size = be16(process + 0x2C) + be32(process + 0x24);
        region("tls_" + who, tls, tls_size);
        const u32 base = be32(kthread + 0x5C);
        const u32 limit = be32(kthread + 0x60);
        range("guardlow_" + who, limit - 0x10000, 0x10000);
        region("stack_" + who, limit, base - limit);
        range("guardhigh_" + who, base, 0x10000);
    }

    // The regions of the heaps over the ranges the kernel state uses: the system heap's start, the stacks, the
    // physical system heap's end, the image and the function table.
    void heaps()
    {
        static const u32 ranges[][2] = {{0x30000000, 0x30100000}, {0x70000000, 0x70100000},
                                        {0xFFC00000, 0xFFD00000}, {0x82000000, 0x83800000}};
        for (const auto &r : ranges) {
            u32 address = r[0];
            while (address < r[1]) {
                HeapRegion h{};
                if (!in_.query(in_.context, address, &h) || !h.region_size) {
                    std::fprintf(out_, "heap %08X none\n", address);
                    break;
                }
                std::fprintf(out_, "heap %08X %08X %X %X %X %X %X\n", h.base_address, h.allocation_base,
                             h.allocation_protect, h.allocation_size, h.region_size, h.state, h.protect);
                address = h.base_address + h.region_size;
            }
        }
    }

    void write()
    {
        region("globals", in_.globals, 0x264);
        for (const Inputs::Var &v : in_.variables) {
            char name[16];
            std::snprintf(name, sizeof(name), "var_%04X", v.ordinal);
            region(name, v.address, variable_size(v.ordinal));
        }
        region("ldr_xboxkrnl", in_.ldr_xboxkrnl, 0x64);
        region("ldr_xam", in_.ldr_xam, 0x64);
        region("ldr_xbdm", in_.ldr_xbdm, 0x64);
        region("ldr_default", in_.ldr_default, 0x64);
        const u32 header = be32(in_.ldr_default + 0x58);
        region("xex_header", header, be32(header + 8));
        thread("dispatch", in_.dispatch_thread);
        thread("main", in_.main_thread);
        if (in_.query)
            heaps();
    }

private:
    const Inputs &in_;
    std::FILE *out_;
};

// The variables with their own memory, in ReXGlue's order of allocation.
inline const u16 *variable_ordinals(std::size_t *count)
{
    static const u16 ordinals[] = {0x01BE, 0x01BF, 0x01C0, 0x01C1, 0x0059, 0x0266, 0x0156,
                                   0x000C, 0x0193, 0x01AF, 0x01AE, 0x0158, 0x00AD};
    *count = sizeof(ordinals) / sizeof(ordinals[0]);
    return ordinals;
}

}  // namespace bf_start_dump
