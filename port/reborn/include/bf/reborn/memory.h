// Guest memory as Reborn's code reads it, on the memory group's GuestSpace (port/platform/core/memory).
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

#include <bf/runtime/platform.h>

namespace bf::platform::memory
{
class GuestSpace;
class Heap;
} // namespace bf::platform::memory

namespace rex::memory
{

enum MemoryAllocationFlag : u32
{
    kMemoryAllocationReserve = 1u << 0,
    kMemoryAllocationCommit = 1u << 1,
};

enum MemoryProtectFlag : u32
{
    kMemoryProtectRead = 1u << 0,
    kMemoryProtectWrite = 1u << 1,
};

struct HeapAllocationInfo
{
    u32 base_address;
    u32 allocation_base;
    u32 allocation_protect;
    u32 allocation_size;
    u32 region_size;
    u32 state;
    u32 protect;
};

class BaseHeap
{
public:
    bool Alloc(u32 size, u32 alignment, u32 allocation_type, u32 protect, bool top_down, u32 *out_address);
    bool AllocFixed(u32 address, u32 size, u32 alignment, u32 allocation_type, u32 protect);
    bool Release(u32 address, u32 *out_region_size = nullptr);
    bool QueryRegionInfo(u32 address, HeapAllocationInfo *out);
    bool QueryProtect(u32 address, u32 *out);
    u32 page_size() const;
    // SDK 0.12's names (Reborn 0.4.8.7, task T-0243). The base, the size and the page size as BaseHeap::Initialize
    // kept them, the same in SDK 0.10 and 0.12.
    u32 GetHeapBase() const;
    u32 GetHeapSize() const;
    u32 GetPageSize() const;
    // K10 of docs/move-0487.md (Reborn's patch of hotfix 0.4.8.1): true when every page of [low_address,
    // high_address], both in this heap, is committed and readable. As in SDK 0.12 only the pages asked about are looked
    // at, and a thread remembers those it found until the memory changes.
    bool QueryRangeCommittedReadable(u32 low_address, u32 high_address);
    // The page counts of SDK 0.12 that Reborn 0.4.8.7's diagnostics read (Settings > Diagnostics, the server's
    // memory line). SDK 0.12 keeps them as counters; here each is counted from the heap's region info when asked.
    u32 GetTotalPageCount() const;
    u32 GetUnreservedPageCount() const;
    u32 GetReservedPageCount() const { return GetTotalPageCount() - GetUnreservedPageCount(); }
    u32 GetLargestUnreservedRun() const;
    u32 GetCommittedPages() const;

    bf::platform::memory::Heap *heap = nullptr;
};

class Memory
{
public:
    Memory(bf::platform::memory::GuestSpace &space, u8 *virtual_base, u8 *physical_base)
        : space_(space), virtual_base_(virtual_base), physical_base_(physical_base)
    {
    }
    Memory(const Memory &) = delete;
    Memory &operator=(const Memory &) = delete;

    u8 *virtual_membase() const { return virtual_base_; }
    u8 *physical_membase() const { return physical_base_; }
    u8 *GetVirtualMembase() const { return virtual_base_; } // SDK 0.12's name

    // SDK 0.12 splits the guest memory object from its address space (Memory::space()). On our layer they are one.
    Memory &space() { return *this; }
    // SDK 0.12 counts the 4 KB pages the title committed, against its budget. Our memory group keeps no such
    // count: this is every committed page of the guest's heaps in 4 KB pages, so the system's own allocations
    // are in it too.
    u32 GetTitlePages();

    template <typename T = u8 *>
    T TranslateVirtual(u32 address) const
    {
        return reinterpret_cast<T>(bf::runtime::guest_pointer(virtual_base_, address));
    }

    template <typename T = u8 *>
    T TranslatePhysical(u32 address) const
    {
        return reinterpret_cast<T>(physical_base_ + (address & 0x1FFFFFFFu));
    }

    u32 SystemHeapAlloc(u32 size, u32 alignment = 0x20);
    void SystemHeapFree(u32 address);

    // Null outside every heap. The same object each time for one heap.
    BaseHeap *LookupHeap(u32 address);

private:
    static constexpr int kHeaps = 16;

    bf::platform::memory::GuestSpace &space_;
    u8 *virtual_base_;
    u8 *physical_base_;
    std::mutex mutex_; // for a heap that is new to the table
    BaseHeap heaps_[kHeaps];
    std::atomic<u32> heap_count_{0};
};

} // namespace rex::memory

namespace bf::reborn
{

// Guest addresses, [start, end).
struct GuestRange
{
    std::uint64_t start;
    std::uint64_t end;
};

// What a search through all of the game's memory has to read: what the game holds and may read, lowest address first and
// every byte once, without the program's image. The guest sees its physical memory at three places (0xA0000000,
// 0xC0000000, 0xE0000000), and here it is at the first of them whichever way the game took it.
//
// Windows' own list of committed pages is no measure: all 512 MB of physical memory are committed from the start and seen
// three times. A search through that list gives memory to every page that the game never touched.
std::vector<GuestRange> held_memory(rex::memory::Memory &memory);

} // namespace bf::reborn
