// The twelve memory imports (task T-0035). Each one gives the results ReXGlue's entry of the same name gives
// (xboxkrnl_memory.cpp and xboxkrnl_rtl.cpp of SDK 0.12, Reborn 0.4.8.12), on any GuestSpace. README.md lists the rules
// and the few places where ours differs.
#include "kernel_memory.h"

#include <bit>

namespace bf::platform::memory {

namespace {

// The header ReXGlue puts in front of a small pool block: byte 2 is a marker, the tag follows at +4.
constexpr u32 kPoolHeaderSize = 8;
constexpr u8 kPoolMarker = 170;
constexpr u32 kPoolSmallLimit = 0xFD8;
constexpr u32 kPoolTagNone = 0x656E6F4E;  // 'None'

constexpr u32 kNoPhysicalAddress = 0xFFFFFFFF;

constexpr u32 kLastRegionType = 2;

// The bits an allocation type may have: the operations, the page sizes, no zeroing and top down.
constexpr u32 kAllocationTypeBits = 0x60983000;
constexpr u32 kOperations = kMemCommit | kMemReserve | kMemReset;

constexpr u32 kProtectionBits = 0x00003167 | kPageNoCache | kPageWriteCombine;
constexpr u32 kBaseProtections =
    kPageNoAccess | kPageReadOnly | kPageReadWrite | kPageExecuteRead | kPageExecuteReadWrite;
constexpr u32 kUserProtections = kPageGuard | 0x1000 | 0x2000;

bool valid_allocation_type(u32 type)
{
    if ((type & ~kAllocationTypeBits) || !(type & kOperations))
        return false;
    return !(type & kMemReset) || type == kMemReset;
}

// One access, and no guard on a page without access.
bool valid_protection(u32 bits)
{
    if ((bits & ~kProtectionBits) || ((bits & kPageNoAccess) && (bits & kUserProtections)))
        return false;
    return std::popcount(bits & kBaseProtections) == 1;
}

}  // namespace

u32 to_xdk_protect(u32 protect)
{
    u32 result;
    if (!(protect & kProtectRead) && !(protect & kProtectWrite))
        result = kPageNoAccess;
    else if ((protect & kProtectRead) && !(protect & kProtectWrite))
        result = kPageReadOnly;
    else
        result = kPageReadWrite;
    if (protect & kProtectNoCache)
        result |= kPageNoCache;
    if (protect & kProtectWriteCombine)
        result |= kPageWriteCombine;
    return result;
}

u32 from_xdk_protect(u32 protect_bits)
{
    u32 result = 0;
    if (protect_bits & (kPageReadOnly | kPageExecuteRead))
        result = kProtectRead;
    else if (protect_bits & (kPageReadWrite | kPageExecuteReadWrite))
        result = kProtectRead | kProtectWrite;
    if (protect_bits & kPageNoCache)
        result |= kProtectNoCache;
    if (protect_bits & kPageWriteCombine)
        result |= kProtectWriteCombine;
    return result;
}

/*
 * NtAllocateVirtualMemory(BaseAddress *, RegionSize *, AllocationType, Protect, RegionType). The region types 0 to 2
 * are the same heap. A reset changes nothing and gives the rounded range.
 */
u32 nt_allocate_virtual_memory(GuestSpace &g, u32 base_addr_ptr, u32 region_size_ptr, u32 alloc_type,
                               u32 protect_bits, u32 region_type)
{
    if (region_type > kLastRegionType || !base_addr_ptr || !region_size_ptr)
        return kStatusInvalidParameter;
    const u32 requested_base = g.read_u32(base_addr_ptr);
    const u32 requested_size = g.read_u32(region_size_ptr);
    if (!requested_size || !valid_allocation_type(alloc_type))
        return kStatusInvalidParameter;
    if (!valid_protection(protect_bits))
        return kStatusInvalidPageProtection;

    u32 page_size;
    if (requested_base != 0) {
        // With an address the heap decides the page size; the large page flag is ignored.
        Heap *heap = g.lookup_heap(requested_base);
        if (!heap || heap->kind() != HeapKind::Virtual)
            return kStatusInvalidParameter;
        page_size = heap->page_size();
    } else {
        page_size = (alloc_type & kMemLargePages) ? 64 * 1024 : 4 * 1024;
    }

    const u32 adjusted_base = requested_base - requested_base % page_size;
    // Some games pass a negative size; ReXGlue negates it.
    u32 adjusted_size = static_cast<std::int32_t>(requested_size) < 0 ? 0u - requested_size : requested_size;
    // 64 KB granularity without an address, as on the console; the heap's page size with one.
    adjusted_size = round_up(adjusted_size, adjusted_base ? page_size : 64 * 1024);

    if (alloc_type & kMemReset) {
        g.write_u32(base_addr_ptr, adjusted_base);
        g.write_u32(region_size_ptr, adjusted_size);
        return kStatusSuccess;
    }

    u32 allocation_type = 0;
    if (alloc_type & kMemReserve)
        allocation_type |= kAllocReserve;
    if (alloc_type & kMemCommit)
        allocation_type |= kAllocCommit;
    const u32 protect = from_xdk_protect(protect_bits);

    u32 address = 0;
    Heap *heap;
    bool was_committed = false;
    if (adjusted_base != 0) {
        heap = g.lookup_heap(adjusted_base);
        if (!heap)
            return kStatusInvalidParameter;
        if (heap->page_size() != page_size)
            return kStatusAccessDenied;
        RegionInfo prev = {};
        was_committed = heap->query_region_info(adjusted_base, &prev) && (prev.state & kAllocCommit) != 0;
        if (heap->alloc_fixed(adjusted_base, adjusted_size, page_size, allocation_type, protect))
            address = adjusted_base;
    } else {
        const bool top_down = (alloc_type & kMemTopDown) != 0;
        heap = g.lookup_heap_by_type(false, page_size);
        heap->alloc(adjusted_size, page_size, allocation_type, protect, top_down, &address);
    }
    if (!address)
        return kStatusNoMemory;

    // Zero committed memory unless asked not to. Pages that were committed before keep their bytes.
    if (!(alloc_type & kMemNoZero) && (alloc_type & kMemCommit)) {
        if (!(protect & kProtectWrite))
            heap->protect(address, adjusted_size, kProtectRead | kProtectWrite);
        if (!was_committed)
            g.zero(address, adjusted_size);
        if (!(protect & kProtectWrite))
            heap->protect(address, adjusted_size, protect);
    }

    g.write_u32(base_addr_ptr, address);
    g.write_u32(region_size_ptr, adjusted_size);
    return kStatusSuccess;
}

/*
 * NtFreeVirtualMemory(BaseAddress *, RegionSize *, FreeType, RegionType). With a size, a release frees that part of a
 * region alone: the game's heap gives the end of a big block back so. SDK 0.10 refused it, or freed the whole region.
 */
u32 nt_free_virtual_memory(GuestSpace &g, u32 base_addr_ptr, u32 region_size_ptr, u32 free_type, u32 region_type)
{
    if (region_type > kLastRegionType || (free_type != kMemDecommit && free_type != kMemRelease))
        return kStatusInvalidParameter;
    u32 base_addr_value = g.read_u32(base_addr_ptr);
    u32 region_size_value = g.read_u32(region_size_ptr);
    if (!base_addr_value)
        return kStatusMemoryNotAllocated;

    Heap *heap = g.lookup_heap(base_addr_value);
    if (!heap)
        return kStatusMemoryNotAllocated;
    if (heap->kind() != HeapKind::Virtual)
        return kStatusInvalidParameter;
    bool result;
    if (free_type == kMemDecommit) {
        if (!region_size_value)
            return kStatusSuccess;
        // Every page the range touches.
        const u32 page = heap->page_size();
        const std::uint64_t end = (std::uint64_t{base_addr_value} + region_size_value + page - 1) / page * page;
        base_addr_value -= base_addr_value % page;
        region_size_value = static_cast<u32>(end - base_addr_value);
        result = heap->decommit(base_addr_value, region_size_value);
    } else if (region_size_value) {
        u32 freed_base = 0, freed_size = 0;
        result = heap->release_range(base_addr_value, region_size_value, &freed_base, &freed_size);
        base_addr_value = freed_base;
        region_size_value = freed_size;
    } else {
        result = heap->release(base_addr_value, &region_size_value);
    }
    if (!result)
        return kStatusUnsuccessful;

    g.write_u32(base_addr_ptr, base_addr_value);
    g.write_u32(region_size_ptr, region_size_value);
    return kStatusSuccess;
}

/*
 * NtQueryVirtualMemory(BaseAddress, MEMORY_BASIC_INFORMATION *, RegionType). The seven words are base address,
 * allocation base, allocation protect, region size, state, protect and type.
 */
u32 nt_query_virtual_memory(GuestSpace &g, u32 base_address, u32 info_ptr, u32 region_type)
{
    if (region_type > 2)
        return kStatusInvalidParameter;

    Heap *heap = g.lookup_heap(base_address);
    RegionInfo info;
    if (!heap || !heap->query_region_info(base_address, &info))
        return kStatusInvalidParameter;

    u32 state;
    if (info.state & kAllocCommit)
        state = kMemCommit;
    else if (info.state & kAllocReserve)
        state = kMemReserve;
    else
        state = kMemFree;

    g.write_u32(info_ptr + 0x00, info.base_address);
    g.write_u32(info_ptr + 0x04, info.allocation_base);
    g.write_u32(info_ptr + 0x08, to_xdk_protect(info.allocation_protect));
    g.write_u32(info_ptr + 0x0C, info.region_size);
    g.write_u32(info_ptr + 0x10, state);
    g.write_u32(info_ptr + 0x14, to_xdk_protect(info.protect));
    g.write_u32(info_ptr + 0x18, kMemPrivate);
    return kStatusSuccess;
}

/*
 * MmAllocatePhysicalMemoryEx(Flags, RegionSize, Protect, MinimumAddress, MaximumAddress, Alignment).
 * The page size comes from bits of the protect word. A size or alignment of 0 becomes one page (rex::round_up).
 * The physical bounds are moved into the heap and clamped to its last byte. Always top down.
 */
u32 mm_allocate_physical_memory_ex(GuestSpace &g, u32 flags, u32 region_size, u32 protect_bits, u32 min_addr_range,
                                   u32 max_addr_range, u32 alignment)
{
    (void)flags;
    if (!(protect_bits & (kPageReadOnly | kPageReadWrite)))
        return 0;

    u32 page_size = 4 * 1024;
    if (protect_bits & kMemLargePages)
        page_size = 64 * 1024;
    else if (protect_bits & kMem16MbPages)
        page_size = 16 * 1024 * 1024;

    const u32 adjusted_size = round_up(region_size, page_size);
    const u32 adjusted_alignment = round_up(alignment, page_size);
    const u32 protect = from_xdk_protect(protect_bits);

    Heap *heap = g.lookup_heap_by_type(true, page_size);
    const u32 heap_base = heap->heap_base();
    const u32 heap_physical_offset = heap->physical_address_of(heap_base);
    u32 heap_min = sat_sub(min_addr_range, heap_physical_offset);
    u32 heap_max = sat_sub(max_addr_range, heap_physical_offset);
    const u32 heap_size = heap->heap_size();
    heap_min = heap_base + (heap_min < heap_size - 1 ? heap_min : heap_size - 1);
    heap_max = heap_base + (heap_max < heap_size - 1 ? heap_max : heap_size - 1);

    u32 base_address;
    if (!heap->alloc_range(heap_min, heap_max, adjusted_size, adjusted_alignment, kAllocReserve | kAllocCommit,
                           protect, true, &base_address))
        return 0;
    return base_address;
}

/*
 * MmFreePhysicalMemory(Type, BaseAddress): releases the region in whatever heap holds the address. ReXGlue
 * would crash on an address outside every heap; here nothing happens.
 */
void mm_free_physical_memory(GuestSpace &g, u32 type, u32 base_address)
{
    (void)type;
    Heap *heap = g.lookup_heap(base_address);
    if (!heap)
        return;
    heap->release(base_address, nullptr);
}

/* MmGetPhysicalAddress(BaseAddress): 0 for an address outside the physical heaps. */
u32 mm_get_physical_address(GuestSpace &g, u32 base_address)
{
    u32 physical_address = g.physical_address(base_address);
    if (physical_address == kNoPhysicalAddress)
        physical_address = 0;
    return physical_address;
}

/*
 * MmQueryAddressProtect(Address): the current protection as X_PAGE bits, 0 for no access or a failed query.
 * ReXGlue would crash on an address outside every heap; here it gives 0.
 */
u32 mm_query_address_protect(GuestSpace &g, u32 base_address)
{
    Heap *heap = g.lookup_heap(base_address);
    u32 access = 0;
    if (!heap || !heap->query_protect(base_address, &access))
        access = 0;
    return access ? to_xdk_protect(access) : 0;
}

/* ExAllocatePoolTypeWithTag(Size, Tag, Zero). The zero flag is not read: the system heap always zeroes. */
u32 ex_allocate_pool_type_with_tag(GuestSpace &g, u32 size, u32 tag, u32 zero)
{
    (void)zero;
    if (size <= kPoolSmallLimit) {
        const u32 addr = g.system_heap_alloc(size + kPoolHeaderSize, 64);
        if (!addr)
            return 0;
        g.write_u8(addr + 2, kPoolMarker);
        g.write_u32(addr + 4, tag);
        return addr + kPoolHeaderSize;
    }
    return g.system_heap_alloc(size, 4096);
}

u32 ex_allocate_pool(GuestSpace &g, u32 size)
{
    return ex_allocate_pool_type_with_tag(g, size, kPoolTagNone, 0);
}

/* ExFreePool(Address): a page aligned address is a large block with no header. */
void ex_free_pool(GuestSpace &g, u32 address)
{
    if ((address & (4096 - 1)) == 0)
        g.system_heap_free(address);
    else
        g.system_heap_free(address - kPoolHeaderSize);
}

/* RtlFillMemoryUlong(Destination, Length, Pattern): Length / 4 words; the rest of an odd length is untouched. */
void rtl_fill_memory_ulong(GuestSpace &g, u32 destination, u32 length, u32 pattern)
{
    const u32 count = length >> 2;
    for (u32 n = 0; n < count; n++)
        g.write_u32(destination + n * 4, pattern);
}

/* RtlCompareMemoryUlong(Source, Length, Pattern): how many words equal the pattern, 0 when not aligned. */
u32 rtl_compare_memory_ulong(GuestSpace &g, u32 source, u32 length, u32 pattern)
{
    if (source % 4 || length % 4)
        return 0;
    u32 n = 0;
    for (u32 i = 0; i < length / 4; i++) {
        if (g.read_u32(source + i * 4) == pattern)
            n++;
    }
    return n;
}

}  // namespace bf::platform::memory
