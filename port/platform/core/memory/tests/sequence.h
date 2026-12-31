// A fixed random run of the memory entries (task T-0035): the same seed gives the same calls on any GuestSpace,
// as long as the spaces have answered the same so far. Each step returns a record of what was asked and what came
// back. memory_tests.cpp hashes the records of our native heaps; rex_heap_diff.cpp compares them, step by step,
// with the records of ReXGlue's heaps.
//
// The run keeps away from the calls where ReXGlue itself would crash: guest bytes that are not committed for writing.
#pragma once

#include <cstdint>
#include <vector>

#include "../guest_space.h"
#include "../kernel_memory.h"

namespace bf::platform::memory::test {

class Rng {
public:
    explicit Rng(std::uint64_t seed) : s_(seed ? seed : 1) {}
    u32 next()
    {
        // xorshift64*
        s_ ^= s_ >> 12;
        s_ ^= s_ << 25;
        s_ ^= s_ >> 27;
        return static_cast<u32>((s_ * 0x2545F4914F6CDD1Dull) >> 32);
    }
    u32 below(u32 n) { return n ? next() % n : 0; }
    template <class T, std::size_t N>
    T pick(const T (&list)[N]) { return list[below(N)]; }

private:
    std::uint64_t s_;
};

struct Block {
    u32 base;
    u32 size;
};

class Sequence {
public:
    explicit Sequence(std::uint64_t seed) : rng_(seed) {}

    // The guest words the calls write their results to: a block of the system heap.
    void start(GuestSpace &g)
    {
        scratch_ = g.system_heap_alloc(0x1000, 0x1000);
    }
    u32 scratch() const { return scratch_; }

    std::vector<u32> step(GuestSpace &g)
    {
        std::vector<u32> r;
        const u32 op = rng_.below(100);
        if (op < 23)
            alloc_virtual(g, r);
        else if (op < 25)
            alloc_physical_fixed(g, r);
        else if (op < 38)
            alloc_virtual_fixed(g, r);
        else if (op < 52)
            free_virtual(g, r);
        else if (op < 60)
            query_virtual(g, r);
        else if (op < 70)
            alloc_physical(g, r);
        else if (op < 76)
            free_physical(g, r);
        else if (op < 80)
            get_physical(g, r);
        else if (op < 84)
            query_protect(g, r);
        else if (op < 93)
            pool(g, r);
        else
            rtl(g, r);
        return r;
    }

private:
    u32 base_ptr() const { return scratch_; }
    u32 size_ptr() const { return scratch_ + 4; }
    u32 info_ptr() const { return scratch_ + 0x40; }

    u32 random_size()
    {
        switch (rng_.below(5)) {
        case 0: return 1 + rng_.below(0x3000);
        case 1: return 1 + rng_.below(0x100000);
        case 2: return 1 + rng_.below(0x1000000);
        case 3: return 0x10000 * (1 + rng_.below(16));
        default: return 0u - (1 + rng_.below(0x20000));  // a negative size
        }
    }

    // An address with a heap, in a range where every call of the run is safe on ReXGlue.
    u32 random_heap_address()
    {
        switch (rng_.below(6)) {
        case 0: return 0x00010000 + rng_.below(0x3FFE0000);
        case 1: return 0x40010000 + rng_.below(0x3EFE0000);
        case 2: return 0x80000000 + rng_.below(0x20000000);
        case 3: return 0xA0000000 + rng_.below(0x20000000);
        case 4: return 0xC0000000 + rng_.below(0x20000000);
        default: return 0xE0000000 + rng_.below(0x1FCF0000);
        }
    }

    u32 random_any_address()
    {
        return rng_.below(4) == 0 ? rng_.next() : random_heap_address();
    }

    Block *pick_live(std::vector<Block> &list)
    {
        return list.empty() ? nullptr : &list[rng_.below(static_cast<u32>(list.size()))];
    }

    void drop(std::vector<Block> &list, u32 base)
    {
        for (std::size_t i = 0; i < list.size(); i++) {
            if (list[i].base == base) {
                list[i] = list.back();
                list.pop_back();
                return;
            }
        }
    }

    void call_alloc(GuestSpace &g, std::vector<u32> &r, u32 base, u32 size, u32 type, u32 protect)
    {
        g.write_u32(base_ptr(), base);
        g.write_u32(size_ptr(), size);
        const u32 status = nt_allocate_virtual_memory(g, base_ptr(), size_ptr(), type, protect, 0);
        const u32 out_base = g.read_u32(base_ptr()), out_size = g.read_u32(size_ptr());
        r.insert(r.end(), {1, base, size, type, protect, status, out_base, out_size});
        if (status == kStatusSuccess && base == 0)
            virtual_.push_back({out_base, out_size});
    }

    void alloc_virtual(GuestSpace &g, std::vector<u32> &r)
    {
        static const u32 types[] = {kMemCommit | kMemReserve,
                                    kMemReserve,
                                    kMemCommit,
                                    kMemCommit | kMemReserve | kMemTopDown,
                                    kMemCommit | kMemReserve | kMemLargePages,
                                    kMemReserve | kMemLargePages | kMemTopDown,
                                    kMemCommit | kMemReserve | kMemNoZero,
                                    0,
                                    kMemReset | kMemCommit,
                                    kMemDecommit};
        static const u32 protects[] = {kPageReadWrite, kPageReadWrite, kPageReadOnly, kPageNoAccess,
                                       kPageReadWrite | kPageNoCache, kPageExecuteReadWrite,
                                       kPageReadWrite | kPageWriteCombine, 0};
        const u32 size = rng_.below(20) == 0 ? 0 : random_size();
        // One draw per statement: the order of function arguments differs between compilers.
        const u32 type = rng_.pick(types);
        const u32 protect = rng_.pick(protects);
        call_alloc(g, r, 0, size, type, protect);
    }

    void alloc_virtual_fixed(GuestSpace &g, std::vector<u32> &r)
    {
        u32 base, size;
        Block *b = pick_live(virtual_);
        if (b && rng_.below(10) < 7) {
            const u32 offset = rng_.below(b->size) & ~0xFFFu;
            base = b->base + offset + rng_.below(16);
            size = 1 + rng_.below(b->size - offset);
        } else {
            base = random_heap_address();
            size = 1 + rng_.below(0x40000);
        }
        // A commit alone keeps old regions, so a range that spans two of them cannot be made writable for the
        // zeroing: it must already be writable. Commit alone is asked for read and write only.
        static const u32 types[] = {kMemCommit, kMemCommit | kMemReserve, kMemReserve, kMemCommit | kMemNoZero};
        const u32 type = rng_.pick(types);
        static const u32 protects[] = {kPageReadWrite, kPageReadOnly, kPageNoAccess, kPageReadWrite | kPageNoCache};
        const u32 protect = (type & kMemReserve) ? rng_.pick(protects) : kPageReadWrite;
        call_alloc(g, r, base, size, type, protect);
    }

    void free_virtual(GuestSpace &g, std::vector<u32> &r)
    {
        u32 base, size, type;
        Block *b = pick_live(virtual_);
        const u32 how = rng_.below(10);
        if (b && how < 4) {
            base = b->base;
            size = rng_.below(2) ? b->size : 0;
            type = kMemRelease;
        } else if (b && how < 6) {
            // A part of a block, which leaves regions before and after it.
            const u32 offset = rng_.below(b->size);
            base = b->base + offset;
            size = 1 + rng_.below(b->size - offset + 0x1000);
            type = kMemRelease;
        } else if (b && how < 8) {
            base = b->base + (rng_.below(b->size) & ~0xFFFu);
            size = 1 + rng_.below(0x20000);
            type = kMemDecommit;
        } else {
            base = rng_.below(10) == 0 ? 0 : random_heap_address();
            size = rng_.below(0x10000);
            type = rng_.below(20) == 0 ? kMemRelease | kMemDecommit : rng_.below(2) ? kMemRelease : kMemDecommit;
        }
        g.write_u32(base_ptr(), base);
        g.write_u32(size_ptr(), size);
        const u32 status = nt_free_virtual_memory(g, base_ptr(), size_ptr(), type, 0);
        r.insert(r.end(), {2, base, size, type, status, g.read_u32(base_ptr()), g.read_u32(size_ptr())});
        if (status == kStatusSuccess && type == kMemRelease)
            drop(virtual_, base);
    }

    void query_virtual(GuestSpace &g, std::vector<u32> &r)
    {
        Block *b = pick_live(virtual_);
        const u32 address = (b && rng_.below(2)) ? b->base + rng_.below(b->size) : random_any_address();
        const u32 type = rng_.below(8) == 0 ? 3 : rng_.below(3);
        for (u32 i = 0; i < 7; i++)
            g.write_u32(info_ptr() + i * 4, 0xDEAD0000 + i);
        const u32 status = nt_query_virtual_memory(g, address, info_ptr(), type);
        r.insert(r.end(), {3, address, type, status});
        for (u32 i = 0; i < 7; i++)
            r.push_back(g.read_u32(info_ptr() + i * 4));
    }

    void alloc_physical(GuestSpace &g, std::vector<u32> &r)
    {
        static const u32 protects[] = {kPageReadWrite | kMemLargePages, kPageReadWrite, kPageReadOnly | kMem16MbPages,
                                       kPageNoAccess, kPageReadWrite | kPageWriteCombine | kMemLargePages,
                                       kPageReadWrite | kPageNoCache};
        static const u32 mins[] = {0, 0, 0, 0x10000000, 0x00100000, 0x00001000};
        static const u32 maxs[] = {0xFFFFFFFF, 0xFFFFFFFF, 0x1FFFFFFF, 0x1FFFFFFF, 0x00800000, 0x0FFFFFFF};
        static const u32 aligns[] = {0, 0, 0x1000, 0x10000, 0x100000, 32};
        const u32 size = rng_.below(4) == 0 ? 1 + rng_.below(0x400000) : 1 + rng_.below(0x40000);
        const u32 protect = rng_.pick(protects);
        const u32 range = rng_.below(6);
        const u32 alignment = rng_.pick(aligns);
        const u32 address = mm_allocate_physical_memory_ex(g, 0, size, protect, mins[range], maxs[range], alignment);
        r.insert(r.end(), {4, size, protect, mins[range], maxs[range], alignment, address});
        if (address)
            physical_.push_back({address, size});
    }

    // A range at an address, through one of the three physical heaps. The game does not ask for one; the startup does.
    void alloc_physical_fixed(GuestSpace &g, std::vector<u32> &r)
    {
        static const u32 types[] = {kAllocReserve | kAllocCommit, kAllocReserve | kAllocCommit, kAllocReserve, kAllocCommit};
        Block *b = pick_live(physical_);
        u32 address = 0xA0000000 + rng_.below(0x5FCF0000);
        if (b && rng_.below(2)) {
            // Close to a block of another heap: its physical memory through this one.
            const u32 physical = g.physical_address(b->base) + rng_.below(0x20000);
            address = rng_.below(2) ? 0xA0000000 + physical : 0xE0000000 + (physical < 0x1000 ? 0 : physical - 0x1000);
        }
        Heap *heap = g.lookup_heap(address);
        if (!heap)
            return;
        address -= address % heap->page_size();
        const u32 size = 1 + rng_.below(0x40000);
        const u32 type = rng_.pick(types);
        const bool made = heap->alloc_fixed(address, size, heap->page_size(), type, kProtectRead | kProtectWrite);
        RegionInfo info = {};
        heap->query_region_info(address, &info);
        r.insert(r.end(), {12, address, size, type, made, info.state, info.allocation_base, info.region_size});
        if (made && type != kAllocCommit)
            physical_.push_back({address, size});
    }

    void free_physical(GuestSpace &g, std::vector<u32> &r)
    {
        Block *b = pick_live(physical_);
        const u32 address = (b && rng_.below(4) != 0) ? b->base : 0xA0000000 + rng_.below(0x5FCF0000);
        mm_free_physical_memory(g, 0, address);
        RegionInfo info = {};
        g.lookup_heap(address)->query_region_info(address, &info);
        r.insert(r.end(), {5, address, info.state, info.region_size});
        drop(physical_, address);
    }

    void get_physical(GuestSpace &g, std::vector<u32> &r)
    {
        Block *b = pick_live(physical_);
        const u32 address = (b && rng_.below(2)) ? b->base + rng_.below(b->size) : random_any_address();
        r.insert(r.end(), {6, address, mm_get_physical_address(g, address)});
    }

    void query_protect(GuestSpace &g, std::vector<u32> &r)
    {
        Block *b = pick_live(virtual_);
        const u32 address = (b && rng_.below(2)) ? b->base + rng_.below(b->size) : random_heap_address();
        r.insert(r.end(), {7, address, mm_query_address_protect(g, address)});
    }

    void pool(GuestSpace &g, std::vector<u32> &r)
    {
        const u32 how = rng_.below(10);
        if (how < 6 || pool_.empty()) {
            const u32 size = rng_.below(3) == 0 ? 0xF00 + rng_.below(0x2000) : 1 + rng_.below(0x200);
            u32 address;
            if (rng_.below(2)) {
                const u32 tag = rng_.next();
                address = ex_allocate_pool_type_with_tag(g, size, tag, 0);
                r.insert(r.end(), {8, size, tag, address});
            } else {
                address = ex_allocate_pool(g, size);
                r.insert(r.end(), {8, size, address});
            }
            if (address) {
                pool_.push_back({address, size});
                const u32 head = (address & 0xFFF) ? address - 8 : address;
                r.push_back(g.read_u32(head));
                r.push_back(g.read_u32(head + 4));
            }
        } else {
            Block *b = pick_live(pool_);
            const u32 address = b->base;
            ex_free_pool(g, address);
            const u32 head = (address & 0xFFF) ? address - 8 : address;
            RegionInfo info = {};
            g.lookup_heap(head)->query_region_info(head, &info);
            r.insert(r.end(), {9, address, info.state, info.region_size});
            drop(pool_, address);
        }
    }

    void rtl(GuestSpace &g, std::vector<u32> &r)
    {
        Block *b = pick_live(virtual_);
        if (!b) {
            r.push_back(10);
            return;
        }
        const u32 start = b->base + (rng_.below(b->size) & ~3u);
        u32 length = rng_.below(0x4000);
        if (rng_.below(4) == 0)
            length |= 1;  // a length that is not a multiple of 4
        // Only bytes that are committed for writing, in one region (the host pages are protected on ReXGlue).
        Heap *heap = g.lookup_heap(start);
        RegionInfo info = {};
        if (!heap || !heap->query_region_info(start, &info) || !(info.state & kAllocCommit) ||
            (info.protect & (kProtectRead | kProtectWrite)) != (kProtectRead | kProtectWrite)) {
            r.insert(r.end(), {10, start, 0xFFFFFFFF});
            return;
        }
        const u32 room = info.region_size - ((start - heap->heap_base()) % heap->page_size());
        if (length > room)
            length = room;
        const u32 pattern = rng_.below(3) == 0 ? 0 : rng_.next();
        const u32 source = start + (rng_.below(8) == 0 ? 2 : 0);
        rtl_fill_memory_ulong(g, start, length, pattern);
        const u32 same = rtl_compare_memory_ulong(g, source, length & ~3u, pattern);
        const u32 zeros = rtl_compare_memory_ulong(g, start, length & ~3u, 0);
        r.insert(r.end(), {10, start, length, pattern, same, zeros, length >= 4 ? g.read_u32(start) : 0});
    }

    Rng rng_;
    u32 scratch_ = 0;
    std::vector<Block> virtual_;
    std::vector<Block> physical_;
    std::vector<Block> pool_;
};

// FNV 1a over the words of a record, carried across records.
inline std::uint64_t hash_record(std::uint64_t h, const std::vector<u32> &r)
{
    for (u32 w : r) {
        for (u32 i = 0; i < 4; i++) {
            h ^= (w >> (8 * i)) & 0xFF;
            h *= 0x100000001B3ull;
        }
    }
    return h;
}

constexpr std::uint64_t kHashStart = 0xCBF29CE484222325ull;

}  // namespace bf::platform::memory::test
