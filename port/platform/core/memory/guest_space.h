// The guest memory interface of the memory group (task T-0035): constants of the Xbox 360 kernel and the heaps
// the entries of kernel_memory.cpp work on. Our native heaps answer it (native_heap.h), and ReXGlue's own in the test that
// compares the two (tests/rex_heap_diff.cpp). README.md has the layout both follow.
#pragma once

#include <cstdint>

namespace bf::platform::memory {

using u8 = std::uint8_t;
using u32 = std::uint32_t;

// Return codes, as ReXGlue's xtypes.h gives them (X_STATUS_*; our names differ, since those are macros there).
constexpr u32 kStatusSuccess = 0x00000000;
constexpr u32 kStatusUnsuccessful = 0xC0000001;
constexpr u32 kStatusInvalidParameter = 0xC000000D;
constexpr u32 kStatusNoMemory = 0xC0000017;
constexpr u32 kStatusAccessDenied = 0xC0000022;
constexpr u32 kStatusInvalidPageProtection = 0xC0000045;
constexpr u32 kStatusMemoryNotAllocated = 0xC00000A0;

// Allocation types of the kernel calls.
constexpr u32 kMemCommit = 0x00001000;
constexpr u32 kMemReserve = 0x00002000;
constexpr u32 kMemDecommit = 0x00004000;
constexpr u32 kMemRelease = 0x00008000;
constexpr u32 kMemFree = 0x00010000;
constexpr u32 kMemPrivate = 0x00020000;
constexpr u32 kMemReset = 0x00080000;
constexpr u32 kMemTopDown = 0x00100000;
constexpr u32 kMemNoZero = 0x00800000;
constexpr u32 kMemLargePages = 0x20000000;
constexpr u32 kMem16MbPages = 0x80000000;

// Page protections of the kernel calls.
constexpr u32 kPageNoAccess = 0x00000001;
constexpr u32 kPageReadOnly = 0x00000002;
constexpr u32 kPageReadWrite = 0x00000004;
constexpr u32 kPageWriteCopy = 0x00000008;
constexpr u32 kPageExecute = 0x00000010;
constexpr u32 kPageExecuteRead = 0x00000020;
constexpr u32 kPageExecuteReadWrite = 0x00000040;
constexpr u32 kPageExecuteWriteCopy = 0x00000080;
constexpr u32 kPageGuard = 0x00000100;
constexpr u32 kPageNoCache = 0x00000200;
constexpr u32 kPageWriteCombine = 0x00000400;

// State and protection inside a heap, the bits of ReXGlue's MemoryAllocationFlag and MemoryProtectFlag.
constexpr u32 kAllocReserve = 1u << 0;
constexpr u32 kAllocCommit = 1u << 1;
constexpr u32 kProtectNoAccess = 0;
constexpr u32 kProtectRead = 1u << 0;
constexpr u32 kProtectWrite = 1u << 1;
constexpr u32 kProtectNoCache = 1u << 2;
constexpr u32 kProtectWriteCombine = 1u << 3;

// The order of ReXGlue's HeapType.
enum class HeapKind : u8 { Virtual = 0, Xex = 1, Physical = 2, HostPhysical = 3 };

// What a region query gives, field for field as ReXGlue's HeapAllocationInfo.
struct RegionInfo {
    u32 base_address;
    u32 allocation_base;
    u32 allocation_protect;
    u32 allocation_size;
    u32 region_size;
    u32 state;
    u32 protect;
};

// One heap. Every call has the meaning of the BaseHeap call of the same name in ReXGlue (README.md).
class Heap {
public:
    virtual HeapKind kind() const = 0;
    virtual u32 heap_base() const = 0;
    virtual u32 heap_size() const = 0;
    virtual u32 page_size() const = 0;
    virtual bool alloc(u32 size, u32 alignment, u32 allocation_type, u32 protect, bool top_down,
                       u32 *out_address) = 0;
    virtual bool alloc_fixed(u32 base_address, u32 size, u32 alignment, u32 allocation_type, u32 protect) = 0;
    virtual bool alloc_range(u32 low_address, u32 high_address, u32 size, u32 alignment, u32 allocation_type,
                             u32 protect, bool top_down, u32 *out_address) = 0;
    virtual bool decommit(u32 address, u32 size) = 0;
    virtual bool release(u32 base_address, u32 *out_region_size) = 0;
    // Frees the pages of a range inside one region (SDK 0.12's ReleaseRange). What is left before and after it become
    // regions of their own.
    virtual bool release_range(u32 address, u32 size, u32 *out_address, u32 *out_size) = 0;
    virtual bool protect(u32 address, u32 size, u32 protect) = 0;
    virtual bool query_region_info(u32 base_address, RegionInfo *out_info) = 0;
    virtual bool query_protect(u32 address, u32 *out_protect) = 0;
    // True when every page from that of low_address to that of high_address, both in this heap, is committed and may be
    // read. The bots ask this of a few bytes many thousand times a second. A heap with pages of its own looks at those
    // alone; this is the long way, where each region info counts all the pages of its region.
    virtual bool range_readable(u32 low_address, u32 high_address)
    {
        const u32 base = heap_base(), pages = page_size();
        if (low_address > high_address || low_address < base || high_address - base >= heap_size())
            return false;
        const u32 last = base + (high_address - base) / pages * pages;
        for (u32 page = base + (low_address - base) / pages * pages;;) {
            RegionInfo info = {};
            if (!query_region_info(page, &info) || !info.region_size)
                return false;
            if (!(info.state & kAllocCommit) || !(info.protect & kProtectRead))
                return false;
            const std::uint64_t next = std::uint64_t(page) + info.region_size;
            if (next > last)
                return true;
            page = u32(next);
        }
    }
    // Physical heaps only: the physical address of a guest address of this heap.
    virtual u32 physical_address_of(u32 address) const = 0;

protected:
    ~Heap() = default;
};

// The whole guest space: heaps by address and by type, the system heap, and the bytes.
class GuestSpace {
public:
    virtual Heap *lookup_heap(u32 address) = 0;
    virtual Heap *lookup_heap_by_type(bool physical, u32 page_size) = 0;
    // 0xFFFFFFFF when the address is not in a physical heap.
    virtual u32 physical_address(u32 address) = 0;
    // ReXGlue's Memory::SystemHeapAlloc with the default flags (virtual), and SystemHeapFree.
    virtual u32 system_heap_alloc(u32 size, u32 alignment) = 0;
    virtual void system_heap_free(u32 address) = 0;

    // Guest bytes. Words are in the Xbox byte order (most significant byte first).
    virtual u8 read_u8(u32 address) = 0;
    virtual u32 read_u32(u32 address) = 0;
    virtual void write_u32(u32 address, u32 value) = 0;
    virtual void write_u8(u32 address, u8 value) = 0;
    virtual void zero(u32 address, u32 size) = 0;

protected:
    ~GuestSpace() = default;
};

// rex::round_up on 32 bit values, with its default force_non_zero: a value of 0 gives the multiple, not 0.
// The sum wraps at 32 bits as it does there. The multiple is never 0 in our calls (ReXGlue would divide by 0).
constexpr u32 round_up(u32 value, u32 multiple)
{
    if (!value)
        return multiple;
    return (value + multiple - 1) / multiple * multiple;
}

// rex::align: round up to a power of two, wrapping at 32 bits.
constexpr u32 align_up(u32 value, u32 alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}

// rex::sat_sub on unsigned values.
constexpr u32 sat_sub(u32 a, u32 b)
{
    return b <= a ? a - b : 0;
}

}  // namespace bf::platform::memory
