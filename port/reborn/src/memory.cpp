// Guest memory on the memory group's interface.

#include <bf/reborn/memory.h>
#include <bf/reborn/virtual_memory.h>

#include <algorithm>

#include <platform/core/memory/guest_space.h>
#include <platform/core/memory/page_changes.h>

#include <iterator>
#include <utility>

namespace rex::memory
{

std::uint64_t HostPageChanges()
{
    return bf::platform::memory::page_changes();
}

void NoteHostPageChange()
{
    bf::platform::memory::note_page_change();
}

bool BaseHeap::Alloc(u32 size, u32 alignment, u32 allocation_type, u32 protect, bool top_down, u32 *out_address)
{
    return heap->alloc(size, alignment, allocation_type, protect, top_down, out_address);
}

bool BaseHeap::AllocFixed(u32 address, u32 size, u32 alignment, u32 allocation_type, u32 protect)
{
    return heap->alloc_fixed(address, size, alignment, allocation_type, protect);
}

bool BaseHeap::Release(u32 address, u32 *out_region_size)
{
    return heap->release(address, out_region_size);
}

bool BaseHeap::QueryRegionInfo(u32 address, HeapAllocationInfo *out)
{
    bf::platform::memory::RegionInfo info{};
    info.allocation_size = out->allocation_size; // left alone for a free page
    if (!heap->query_region_info(address, &info))
        return false;
    *out = {info.base_address, info.allocation_base, info.allocation_protect, info.allocation_size,
            info.region_size,  info.state,           info.protect};
    return true;
}

bool BaseHeap::QueryProtect(u32 address, u32 *out)
{
    return heap->query_protect(address, out);
}

u32 BaseHeap::page_size() const
{
    return heap->page_size();
}

u32 BaseHeap::GetHeapBase() const
{
    return heap->heap_base();
}

u32 BaseHeap::GetHeapSize() const
{
    return heap->heap_size();
}

u32 BaseHeap::GetPageSize() const
{
    return heap->page_size();
}

// Reborn's bots ask this for each address they read: in a match on Wake Island those of a server ask 35,000 times a second,
// about the same few hundred pages again and again. So each thread remembers the pages it found, and an answer holds while
// the count of page changes stands (page_changes.h, Reborn's own rule for its guards). A page that is new is looked up
// alone. A walk of its whole region would tell more, but the memory changes too often for it: with walks this question took
// 11% of a server's tick with 62 bots.
namespace
{

struct ReadablePage
{
    const bf::platform::memory::Heap *heap = nullptr;
    std::uint64_t what = 0; // the page's number below, the count of changes above
};
constinit thread_local ReadablePage g_readable[256];

constexpr u32 kSmallPageShift = 12; // 4 KB, the smallest page of any heap

} // namespace

bool BaseHeap::QueryRangeCommittedReadable(u32 low_address, u32 high_address)
{
    if (low_address > high_address)
        return false;
    // Read before the heap is asked: a change during the look leaves the answer older than the change.
    const std::uint64_t now = bf::platform::memory::page_changes() << (32 - kSmallPageShift);
    const u32 first = low_address >> kSmallPageShift;
    const u32 last = high_address >> kSmallPageShift;
    const auto known = [&](u32 page) -> ReadablePage & { return g_readable[page % std::size(g_readable)]; };
    const bool kept = last - first < 4; // nearly every question is about one page or two
    if (kept)
    {
        u32 page = first;
        while (page <= last && known(page).heap == heap && known(page).what == (now | page))
            ++page;
        if (page > last)
            return true;
    }
    if (!heap->range_readable(low_address, high_address))
        return false;
    if (kept)
    {
        for (u32 page = first; page <= last; ++page)
            known(page) = {heap, now | page};
    }
    return true;
}

namespace
{

// Calls visit(info) for each run of like pages of the heap, from its base to its end, in order.
template <typename Visit>
void each_region(bf::platform::memory::Heap &heap, Visit visit)
{
    const u64 end = u64(heap.heap_base()) + heap.heap_size();
    u64 page = heap.heap_base();
    while (page < end)
    {
        bf::platform::memory::RegionInfo info{};
        if (!heap.query_region_info(u32(page), &info) || !info.region_size)
            return;
        visit(info);
        page += info.region_size;
    }
}

} // namespace

u32 BaseHeap::GetTotalPageCount() const
{
    return heap->heap_size() / heap->page_size();
}

u32 BaseHeap::GetUnreservedPageCount() const
{
    u32 pages = 0;
    each_region(*heap, [&](const bf::platform::memory::RegionInfo &info) {
        if (!info.state)
            pages += info.region_size / heap->page_size();
    });
    return pages;
}

u32 BaseHeap::GetLargestUnreservedRun() const
{
    // Free runs next to each other come as one region, as SDK 0.12's page table walk joins them.
    u32 best = 0;
    u32 run = 0;
    each_region(*heap, [&](const bf::platform::memory::RegionInfo &info) {
        if (info.state)
        {
            run = 0;
            return;
        }
        run += info.region_size / heap->page_size();
        best = run > best ? run : best;
    });
    return best;
}

u32 BaseHeap::GetCommittedPages() const
{
    u32 pages = 0;
    each_region(*heap, [&](const bf::platform::memory::RegionInfo &info) {
        if (info.state & kMemoryAllocationCommit)
            pages += info.region_size / heap->page_size();
    });
    return pages;
}

u32 Memory::GetTitlePages()
{
    // The virtual heaps, the image's two heaps and the three views of the physical memory. Each view keeps its own
    // page table (NativePhysicalHeap), so an allocation of physical memory is in the view it was made through only.
    u64 pages = 0;
    for (u32 address : {0x00000000u, 0x40000000u, 0x80000000u, 0x90000000u, 0xA0000000u, 0xC0000000u, 0xE0000000u})
    {
        if (BaseHeap *found = LookupHeap(address))
            pages += u64(found->GetCommittedPages()) * (found->GetPageSize() / 4096);
    }
    return pages > 0xFFFFFFFFu ? 0xFFFFFFFFu : u32(pages);
}

u32 Memory::SystemHeapAlloc(u32 size, u32 alignment)
{
    return space_.system_heap_alloc(size, alignment);
}

void Memory::SystemHeapFree(u32 address)
{
    space_.system_heap_free(address);
}

BaseHeap *Memory::LookupHeap(u32 address)
{
    bf::platform::memory::Heap *found = space_.lookup_heap(address);
    if (!found)
        return nullptr;
    const auto known = [&](u32 count) -> BaseHeap * {
        for (u32 i = 0; i < count; ++i)
        {
            if (heaps_[i].heap == found)
                return &heaps_[i];
        }
        return nullptr;
    };
    if (BaseHeap *entry = known(heap_count_.load(std::memory_order_acquire)))
        return entry;
    std::lock_guard lock(mutex_);
    const u32 count = heap_count_.load(std::memory_order_relaxed);
    if (BaseHeap *entry = known(count))
        return entry;
    if (count == kHeaps)
        return nullptr; // a guest space has eight heaps, so the table never fills
    heaps_[count].heap = found;
    heap_count_.store(count + 1, std::memory_order_release);
    return &heaps_[count];
}

} // namespace rex::memory

namespace bf::reborn
{

std::vector<GuestRange> held_memory(rex::memory::Memory &memory)
{
    // Each place where the guest sees memory, and how much is added to its addresses to come to where it is given.
    // The view of the 4 KB pages begins at the second page of the physical memory.
    struct Place
    {
        u32 address;
        std::int64_t moved;
    };
    static constexpr Place kPlaces[] = {
        {0x00000000u, 0}, {0x40000000u, 0}, {0xA0000000u, 0}, {0xC0000000u, -0x20000000ll}, {0xE0000000u, -0x3FFFF000ll}};
    std::vector<GuestRange> held;
    for (const Place &place : kPlaces)
    {
        rex::memory::BaseHeap *heap = memory.LookupHeap(place.address);
        if (!heap)
            continue;
        rex::memory::each_region(*heap->heap, [&](const bf::platform::memory::RegionInfo &info) {
            if ((info.state & rex::memory::kMemoryAllocationCommit) && (info.protect & rex::memory::kMemoryProtectRead))
            {
                const std::uint64_t start = info.base_address + place.moved;
                held.push_back({start, start + info.region_size});
            }
        });
    }
    std::sort(held.begin(), held.end(), [](const GuestRange &a, const GuestRange &b) { return a.start < b.start; });
    std::size_t kept = 0;
    for (const GuestRange &range : held)
    {
        if (kept && range.start <= held[kept - 1].end)
            held[kept - 1].end = std::max(held[kept - 1].end, range.end);
        else
            held[kept++] = range;
    }
    held.resize(kept);
    return held;
}

} // namespace bf::reborn
