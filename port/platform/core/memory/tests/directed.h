// The directed host tests of the memory group (task T-0035): each one makes a fresh guest space, calls our entries
// and checks the guest memory and results against the values ReXGlue gives (README.md). memory_tests.cpp runs them
// on our native heaps; rex_heap_diff.cpp runs the same tests on ReXGlue's heaps, which proves the expected values.
// S is a default constructible holder of a fresh space with a member g() giving its GuestSpace.
#pragma once

#include <cstdio>

#include "../guest_space.h"
#include "../kernel_memory.h"

namespace bf::platform::memory::test {


inline int g_failed = 0;
inline int g_checked = 0;

inline void check(bool ok, const char *what, unsigned long long got, unsigned long long want)
{
    g_checked++;
    if (ok)
        return;
    g_failed++;
    std::printf("FAIL %s: got %llX, want %llX\n", what, got, want);
}

inline void eq(const char *what, unsigned long long got, unsigned long long want)
{
    check(got == want, what, got, want);
}

// Scratch words for the pointer arguments: a committed block of the system heap.
struct Call {
    GuestSpace &g;
    u32 scratch;
    explicit Call(GuestSpace &space) : g(space), scratch(space.system_heap_alloc(0x1000, 0x1000)) {}

    u32 alloc(u32 base, u32 size, u32 type, u32 protect, u32 *out_base, u32 *out_size)
    {
        g.write_u32(scratch, base);
        g.write_u32(scratch + 4, size);
        const u32 status = nt_allocate_virtual_memory(g, scratch, scratch + 4, type, protect, 0);
        *out_base = g.read_u32(scratch);
        *out_size = g.read_u32(scratch + 4);
        return status;
    }
    u32 free(u32 base, u32 size, u32 type, u32 *out_base, u32 *out_size)
    {
        g.write_u32(scratch, base);
        g.write_u32(scratch + 4, size);
        const u32 status = nt_free_virtual_memory(g, scratch, scratch + 4, type, 0);
        *out_base = g.read_u32(scratch);
        *out_size = g.read_u32(scratch + 4);
        return status;
    }
    u32 query(u32 address, u32 type, u32 words[7])
    {
        const u32 status = nt_query_virtual_memory(g, address, scratch + 0x40, type);
        for (u32 i = 0; i < 7; i++)
            words[i] = g.read_u32(scratch + 0x40 + i * 4);
        return status;
    }
};

template <class S>
void test_startup_layout()
{
    S space;
    GuestSpace &g = space.g();
    // The words ReXGlue writes at startup and the physical heaps' shared pool.
    eq("value at 0x8000001C", g.read_u32(0x8000001C), 0x2A6E3F38);
    u32 protect = 1;
    eq("zero page protect query", g.lookup_heap(0x00000000)->query_protect(0x0000F000, &protect), 1);
    eq("zero page has no access", protect, 0);
    RegionInfo info = {};
    g.lookup_heap(0xBFCB0000)->query_region_info(0xBFCB0000, &info);
    eq("startup physical block base", info.allocation_base, 0xBFCB0000);
    eq("startup physical block size", info.allocation_size, 0x340000);
    eq("startup physical block reserved only", info.state, kAllocReserve);
    g.lookup_heap(0xC0000000)->query_region_info(0xC0000000, &info);
    eq("GPU writeback committed", info.state, kAllocReserve | kAllocCommit);
    eq("GPU writeback size", info.allocation_size, 0x01000000);
    eq("the 0x80000000 block", (g.lookup_heap(0x80000000)->query_region_info(0x80000000, &info), info.region_size),
       0x40000);
}

template <class S>
void test_virtual()
{
    S space;
    GuestSpace &g = space.g();
    Call c(g);
    eq("scratch is the first system heap page", c.scratch, 0x30000000);
    u32 b, s;

    eq("first 4 KB alloc", c.alloc(0, 0x1000, kMemCommit | kMemReserve, kPageReadWrite, &b, &s), kStatusSuccess);
    eq("first alloc base, after the zero page", b, 0x00010000);
    eq("first alloc size, 64 KB granularity", s, 0x10000);
    c.alloc(0, 0x10001, kMemCommit | kMemReserve, kPageReadWrite, &b, &s);
    eq("second alloc base", b, 0x00020000);
    eq("second alloc size", s, 0x20000);

    c.alloc(0, 0x1000, kMemCommit | kMemReserve | kMemLargePages, kPageReadWrite, &b, &s);
    eq("large page alloc base", b, 0x40000000);
    eq("large page alloc size", s, 0x10000);

    // Top down in the 4 KB heap: the high bound 0x2FFFFFFF is aligned up to 0x30000000 first and the alignment
    // is one page, so the search starts at 0x2FFF1000, a block that would end on the first page of the system
    // heap. That page holds the scratch block here, so the search steps down to 0x2FFF0000.
    c.alloc(0, 0x1000, kMemCommit | kMemReserve | kMemTopDown, kPageReadWrite, &b, &s);
    eq("top down base", b, 0x2FFF0000);
    eq("top down size", s, 0x10000);

    // A negative size is negated.
    c.alloc(0, 0u - 0x20000, kMemReserve, kPageReadWrite, &b, &s);
    eq("negative size base", b, 0x00040000);
    eq("negative size size", s, 0x20000);

    // Fixed addresses: base rounded down, size rounded to the heap page.
    eq("fixed alloc", c.alloc(0x00100123, 0x1001, kMemCommit | kMemReserve, kPageReadOnly, &b, &s), kStatusSuccess);
    eq("fixed base", b, 0x00100000);
    eq("fixed size", s, 0x2000);
    eq("fixed in xex", c.alloc(0x80100000, 0x1000, kMemCommit, kPageReadWrite, &b, &s), kStatusInvalidParameter);
    eq("fixed with no heap", c.alloc(0x7F100000, 0x1000, kMemCommit, kPageReadWrite, &b, &s),
       kStatusInvalidParameter);
    eq("fixed physical", c.alloc(0xA0100000, 0x1000, kMemCommit, kPageReadWrite, &b, &s), kStatusInvalidParameter);
    eq("reserve twice", c.alloc(0x00100000, 0x1000, kMemReserve, kPageReadWrite, &b, &s), kStatusNoMemory);

    // Bad arguments.
    eq("size 0", c.alloc(0, 0, kMemCommit, kPageReadWrite, &b, &s), kStatusInvalidParameter);
    eq("no type", c.alloc(0, 0x1000, 0, kPageReadWrite, &b, &s), kStatusInvalidParameter);
    eq("reset and commit", c.alloc(0, 0x1000, kMemReset | kMemCommit, kPageReadWrite, &b, &s),
       kStatusInvalidParameter);
    eq("null pointers", nt_allocate_virtual_memory(g, 0, c.scratch + 4, kMemCommit, kPageReadWrite, 0),
       kStatusInvalidParameter);
    eq("region type 3", nt_allocate_virtual_memory(g, c.scratch, c.scratch + 4, kMemCommit, kPageReadWrite, 3),
       kStatusInvalidParameter);
    eq("an unknown type", c.alloc(0, 0x1000, kMemCommit | kMemFree, kPageReadWrite, &b, &s), kStatusInvalidParameter);
    eq("no access given", c.alloc(0, 0x1000, kMemCommit, 0, &b, &s), kStatusInvalidPageProtection);
    eq("two accesses", c.alloc(0, 0x1000, kMemCommit, kPageReadOnly | kPageReadWrite, &b, &s),
       kStatusInvalidPageProtection);
    eq("a guard on no access", c.alloc(0, 0x1000, kMemCommit, kPageNoAccess | kPageGuard, &b, &s),
       kStatusInvalidPageProtection);
    eq("an unknown protection", c.alloc(0, 0x1000, kMemCommit, kPageReadWrite | kPageWriteCopy, &b, &s),
       kStatusInvalidPageProtection);

    // A reset gives the rounded range and changes nothing.
    eq("reset", c.alloc(0x00100123, 0x1001, kMemReset, kPageReadOnly, &b, &s), kStatusSuccess);
    eq("reset base", b, 0x00100000);
    eq("reset size", s, 0x2000);

    // Zeroing: new commits are zeroed, pages that were committed keep their bytes, NOZERO keeps them too.
    c.alloc(0x00200000, 0x2000, kMemCommit | kMemReserve, kPageReadWrite, &b, &s);
    g.write_u32(0x00200010, 0x11223344);
    c.alloc(0x00200000, 0x1000, kMemCommit, kPageReadWrite, &b, &s);
    eq("recommit keeps bytes", g.read_u32(0x00200010), 0x11223344);
    c.free(0x00200000, 0x1000, kMemDecommit, &b, &s);
    eq("decommit size written back", s, 0x1000);
    c.alloc(0x00200000, 0x1000, kMemCommit | kMemNoZero, kPageReadWrite, &b, &s);
    eq("NOZERO keeps bytes", g.read_u32(0x00200010), 0x11223344);
    c.free(0x00200000, 0x1000, kMemDecommit, &b, &s);
    c.alloc(0x00200000, 0x1000, kMemCommit, kPageReadOnly, &b, &s);
    eq("commit after decommit zeroes", g.read_u32(0x00200010), 0);
    eq("protect after zeroing", mm_query_address_protect(g, 0x00200000), kPageReadOnly);

    // Query.
    u32 w[7];
    eq("query status", c.query(0x00100800, 0, w), kStatusSuccess);
    eq("query base address is the address asked", w[0], 0x00100800);
    eq("query allocation base", w[1], 0x00100000);
    eq("query allocation protect", w[2], kPageReadOnly);
    eq("query region size", w[3], 0x2000);
    eq("query state", w[4], kMemCommit);
    eq("query protect", w[5], kPageReadOnly);
    eq("query type", w[6], kMemPrivate);
    eq("query free", (c.query(0x00300000, 2, w), w[4]), kMemFree);
    eq("query bad type", c.query(0x00100000, 3, w), kStatusInvalidParameter);
    eq("query no heap", c.query(0x7F000000, 0, w), kStatusInvalidParameter);
    c.query(0x00040000, 1, w);
    eq("query reserved", w[4], kMemReserve);

    // Free. With a size a release frees that part, and what is left are regions of their own.
    eq("release a part", c.free(0x00020000, 0x1000, kMemRelease, &b, &s), kStatusSuccess);
    eq("the part's size", s, 0x1000);
    c.query(0x00021000, 0, w);
    eq("the rest is a region", w[1], 0x00021000);
    eq("the rest's size", w[3], 0x1F000);
    eq("release it twice", c.free(0x00020000, 0, kMemRelease, &b, &s), kStatusUnsuccessful);
    eq("release from the middle", c.free(0x00028800, 0x1000, kMemRelease, &b, &s), kStatusSuccess);
    eq("the middle's base", b, 0x00028000);
    eq("the middle's size", s, 0x2000);
    c.query(0x00021000, 0, w);
    eq("the region before it", w[3], 0x7000);
    c.query(0x0002A000, 0, w);
    eq("the region after it", w[1], 0x0002A000);
    eq("its size", w[3], 0x16000);
    eq("release over two regions", c.free(0x00027000, 0x4000, kMemRelease, &b, &s), kStatusUnsuccessful);
    eq("release past the end", c.free(0x0003F000, 0x2000, kMemRelease, &b, &s), kStatusUnsuccessful);
    eq("release the first rest", c.free(0x00021000, 0, kMemRelease, &b, &s), kStatusSuccess);
    eq("release writes the region size", s, 0x7000);
    eq("release the second rest", c.free(0x0002A000, 0x16000, kMemRelease, &b, &s), kStatusSuccess);
    eq("release inside a region", c.free(0x00011000, 0, kMemRelease, &b, &s), kStatusUnsuccessful);
    eq("free base 0", c.free(0, 0x1000, kMemRelease, &b, &s), kStatusMemoryNotAllocated);
    eq("free with no heap", c.free(0x7F100000, 0x1000, kMemRelease, &b, &s), kStatusMemoryNotAllocated);
    eq("free xex", c.free(0x80000000, 0x1000, kMemRelease, &b, &s), kStatusInvalidParameter);
    eq("free with no type", c.free(0x00010000, 0, 0, &b, &s), kStatusInvalidParameter);
    eq("free with both types", c.free(0x00010000, 0, kMemRelease | kMemDecommit, &b, &s), kStatusInvalidParameter);
    eq("free region type 3", nt_free_virtual_memory(g, c.scratch, c.scratch + 4, kMemRelease, 3),
       kStatusInvalidParameter);
    eq("decommit of nothing", c.free(0x00100123, 0, kMemDecommit, &b, &s), kStatusSuccess);
    eq("its base stays", b, 0x00100123);
    eq("decommit of every page touched", c.free(0x00100FFF, 2, kMemDecommit, &b, &s), kStatusSuccess);
    eq("its base", b, 0x00100000);
    eq("its size", s, 0x2000);
    c.alloc(0, 0x1000, kMemCommit | kMemReserve, kPageReadWrite, &b, &s);
    eq("freed range is found again", b, 0x00020000);
}

template <class S>
void test_physical()
{
    S space;
    GuestSpace &g = space.g();
    // 64 KB pages, top down in the shared pool: below the startup block at physical 0x1FCB0000.
    u32 a = mm_allocate_physical_memory_ex(g, 0, 0x10000, kPageReadWrite | kMemLargePages, 0, 0xFFFFFFFF, 0);
    eq("64 KB physical", a, 0xBFCA0000);
    eq("its physical address", mm_get_physical_address(g, a), 0x1FCA0000);
    // 4 KB pages: the same pool, one page in; the guest address is 0x1000 lower than the physical one.
    u32 e = mm_allocate_physical_memory_ex(g, 0, 0x1000, kPageReadWrite, 0, 0xFFFFFFFF, 0);
    eq("4 KB physical", e, 0xFFC9E000);
    eq("its physical address", mm_get_physical_address(g, e), 0x1FC9F000);
    // 16 MB pages.
    u32 c = mm_allocate_physical_memory_ex(g, 0, 0x1000, kPageReadWrite | kMem16MbPages, 0, 0xFFFFFFFF, 0);
    eq("16 MB physical", c, 0xDE000000);
    eq("no read or write asked", mm_allocate_physical_memory_ex(g, 0, 0x1000, kPageNoAccess, 0, 0xFFFFFFFF, 0), 0);
    // A bounded range: the high bound is aligned up, so the search starts one page above the maximum.
    u32 low = mm_allocate_physical_memory_ex(g, 0, 0x2000, kPageReadWrite, 0x01000000, 0x01FFFFFF, 0x10000);
    eq("bounded physical", low, 0xE1FEF000);
    eq("its physical address", mm_get_physical_address(g, low), 0x01FF0000);
    // Physical 0 to 16 MB is the GPU writeback block of startup.
    eq("range inside the GPU block", mm_allocate_physical_memory_ex(g, 0, 0x2000, kPageReadWrite, 0x00100000,
                                                                     0x001FFFFF, 0x10000), 0);
    eq("physical of a virtual address", mm_get_physical_address(g, 0x00010000), 0);
    eq("query protect physical", mm_query_address_protect(g, a), kPageReadWrite);
    mm_free_physical_memory(g, 0, a);
    eq("freed physical is free", mm_query_address_protect(g, a), 0);
    u32 again = mm_allocate_physical_memory_ex(g, 0, 0x10000, kPageReadWrite | kMemLargePages, 0, 0xFFFFFFFF, 0);
    eq("freed physical is found again", again, 0xBFCA0000);

    // Fixed ranges: physical memory that is partly in use through another heap is refused whole.
    constexpr u32 kBoth = kAllocReserve | kAllocCommit;
    Heap *small = g.lookup_heap(0xE0000000), *large = g.lookup_heap(0xA0000000);
    eq("a page at physical 0x01000000", small->alloc_fixed(0xE0FFF000, 0x1000, 0x1000, kBoth, kProtectRead), 1);
    eq("the 64 KB over it", large->alloc_fixed(0xA1000000, 0x10000, 0x10000, kBoth, kProtectRead), 0);
    RegionInfo info = {};
    eq("the query", large->query_region_info(0xA1000000, &info), 1);
    eq("nothing of it was taken", info.state, 0);
    small->release(0xE0FFF000, nullptr);
    eq("the 64 KB once the page is free", large->alloc_fixed(0xA1000000, 0x10000, 0x10000, kBoth, kProtectRead), 1);
    large->release(0xA1000000, nullptr);
}

template <class S>
void test_pool()
{
    S space;
    GuestSpace &g = space.g();
    const u32 small = ex_allocate_pool(g, 0x10);
    eq("small pool block", small, 0x30000008);
    eq("pool marker", g.read_u8(0x30000002), 0xAA);
    eq("pool tag None", g.read_u32(0x30000004), 0x656E6F4E);
    const u32 tagged = ex_allocate_pool_type_with_tag(g, 0xFD8, 0x54455354, 1);
    eq("largest small block", tagged, 0x30001008);
    eq("tag", g.read_u32(0x30001004), 0x54455354);
    const u32 large = ex_allocate_pool_type_with_tag(g, 0xFD9, 0x54455354, 0);
    eq("large block has no header", large, 0x30002000);
    ex_free_pool(g, small);
    ex_free_pool(g, large);
    eq("freed small block found again", ex_allocate_pool(g, 0x20), 0x30000008);
    eq("freed large block found again", ex_allocate_pool(g, 0x1000), 0x30002000);
}

template <class S>
void test_rtl()
{
    S space;
    GuestSpace &g = space.g();
    const u32 p = g.system_heap_alloc(0x100, 0x1000);
    rtl_fill_memory_ulong(g, p, 0x13, 0xA1B2C3D4);
    eq("fill first word", g.read_u32(p), 0xA1B2C3D4);
    eq("fill byte order", g.read_u8(p), 0xA1);
    eq("fill stops at length / 4", g.read_u32(p + 0x10), 0);
    eq("compare count", rtl_compare_memory_ulong(g, p, 0x20, 0xA1B2C3D4), 4);
    eq("compare zeros", rtl_compare_memory_ulong(g, p, 0x20, 0), 4);
    eq("compare unaligned address", rtl_compare_memory_ulong(g, p + 2, 0x20, 0xA1B2C3D4), 0);
    eq("compare unaligned length", rtl_compare_memory_ulong(g, p, 0x1E, 0xA1B2C3D4), 0);
}

inline void test_protect_flags()
{
    eq("to xdk none", to_xdk_protect(0), kPageNoAccess);
    eq("to xdk read", to_xdk_protect(kProtectRead), kPageReadOnly);
    eq("to xdk write only", to_xdk_protect(kProtectWrite), kPageReadWrite);
    eq("to xdk all", to_xdk_protect(0xF), kPageReadWrite | kPageNoCache | kPageWriteCombine);
    eq("from xdk read write", from_xdk_protect(kPageReadWrite), kProtectRead | kProtectWrite);
    eq("from xdk read only wins", from_xdk_protect(kPageReadOnly | kPageReadWrite), kProtectRead);
    eq("from xdk execute read", from_xdk_protect(kPageExecuteRead), kProtectRead);
    eq("from xdk no access", from_xdk_protect(kPageNoAccess | kPageNoCache), kProtectNoCache);
}

template <class S>
void run_directed()
{
    test_startup_layout<S>();
    test_virtual<S>();
    test_physical<S>();
    test_pool<S>();
    test_rtl<S>();
    test_protect_flags();
}

}  // namespace bf::platform::memory::test
