// Our own guest heaps (task T-0035). Each function follows the BaseHeap or PhysicalHeap function of the same name
// in ReXGlue's src/system/xmemory.cpp (Reborn v0.4.8-testing): the same rounding, the same search, the same page
// table. What ReXGlue does on the host (committing and protecting host pages, filling with 0xCD on request) has no
// guest visible result and is left out. Where ReXGlue would index past its page table, we refuse (README.md).
#include "native_heap.h"

#include <cstring>

#include "page_changes.h"

namespace bf::platform::memory {

namespace {

constexpr u32 kNone = 0xFFFFFFFF;

u32 log2_of(u32 value)
{
    u32 shift = 0;
    while ((1u << shift) < value)
        shift++;
    return shift;
}

}  // namespace

NativeHeap::NativeHeap(HeapKind kind, u32 heap_base, u32 heap_size, u32 page_size)
    : kind_(kind), heap_base_(heap_base), heap_size_(heap_size), page_size_(page_size),
      page_size_shift_(log2_of(page_size)), unreserved_page_count_(heap_size / page_size),
      page_table_(heap_size / page_size, PageEntry{})
{
}

void NativeHeap::set_entry(PageEntry &e, u32 base, u32 count, u32 allocation_protect, u32 current_protect, u32 state)
{
    e.base_address = base & 0xFFFFF;
    e.region_page_count = count & 0xFFFFF;
    e.allocation_protect = allocation_protect & 0xF;
    e.current_protect = current_protect & 0xF;
    e.state = state & 0x3;
}

u32 NativeHeap::physical_address_of(u32 address) const
{
    (void)address;
    return kNone;
}

bool NativeHeap::alloc(u32 size, u32 alignment, u32 allocation_type, u32 protect, bool top_down, u32 *out_address)
{
    *out_address = 0;
    size = round_up(size, page_size_);
    alignment = round_up(alignment, page_size_);
    // A virtual heap keeps its top for the system heap: 256 MB, or 240 MB in the 64 KB heap.
    u32 reserved_top = 0;
    if (kind_ == HeapKind::Virtual)
        reserved_top = page_size_ == 0x10000 ? 0x0F000000 : 0x10000000;
    const u32 low_address = heap_base_;
    const u32 high_address = heap_base_ + (heap_size_ - 1) - reserved_top;
    return alloc_range(low_address, high_address, size, alignment, allocation_type, protect, top_down, out_address);
}

bool NativeHeap::alloc_system_heap(u32 size, u32 alignment, u32 allocation_type, u32 protect, bool top_down,
                                   u32 *out_address)
{
    *out_address = 0;
    size = round_up(size, page_size_);
    alignment = round_up(alignment, page_size_);
    u32 low_address = heap_base_;
    if (kind_ == HeapKind::Virtual)
        low_address = heap_base_ + heap_size_ - 0x10000000;
    const u32 high_address = heap_base_ + (heap_size_ - 1);
    return alloc_range(low_address, high_address, size, alignment, allocation_type, protect, top_down, out_address);
}

bool NativeHeap::alloc_fixed(u32 base_address, u32 size, u32 alignment, u32 allocation_type, u32 protect)
{
    return base_alloc_fixed(base_address, size, alignment, allocation_type, protect);
}

bool NativeHeap::base_alloc_fixed(u32 base_address, u32 size, u32 alignment, u32 allocation_type, u32 protect)
{
    alignment = round_up(alignment, page_size_);
    if (base_address % alignment != 0) {
        if (base_address % page_size_ != 0)
            return false;
        // ReXGlue warns and clamps the alignment to the page size.
        alignment = page_size_;
    }
    size = align_up(size, alignment);
    const u32 page_count = page_count_of(size);
    const u32 start_page_number = (base_address - heap_base_) >> page_size_shift_;
    const u32 end_page_number = start_page_number + page_count - 1;
    const u32 pages = static_cast<u32>(page_table_.size());
    // ReXGlue accepts an end page equal to the page count and writes one entry past its table; we refuse it.
    if (start_page_number >= pages || end_page_number >= pages)
        return false;

    std::lock_guard<std::recursive_mutex> lock(mutex_);
    for (u32 page_number = start_page_number; page_number <= end_page_number; ++page_number) {
        const u32 state = page_table_[page_number].state;
        if (allocation_type == kAllocReserve && state)
            return false;  // reserving pages that are reserved already
        if (allocation_type == kAllocCommit && !(state & kAllocReserve)) {
            // ReXGlue warns and reserves them too.
            allocation_type |= kAllocReserve;
            break;
        }
    }

    for (u32 page_number = start_page_number; page_number <= end_page_number; ++page_number) {
        PageEntry &e = page_table_[page_number];
        u32 base = e.base_address;
        u32 count = e.region_page_count;
        if (allocation_type & kAllocReserve) {
            if (!e.state)
                unreserved_page_count_--;
            base = start_page_number;
            count = page_count;
        }
        set_entry(e, base, count, protect, protect, kAllocReserve | allocation_type);
    }
    note_page_change();
    return true;
}

bool NativeHeap::alloc_range(u32 low_address, u32 high_address, u32 size, u32 alignment, u32 allocation_type,
                             u32 protect, bool top_down, u32 *out_address)
{
    return base_alloc_range(low_address, high_address, size, alignment, allocation_type, protect, top_down,
                            out_address);
}

bool NativeHeap::base_alloc_range(u32 low_address, u32 high_address, u32 size, u32 alignment, u32 allocation_type,
                                  u32 protect, bool top_down, u32 *out_address)
{
    *out_address = 0;
    alignment = round_up(alignment, page_size_);
    const u32 page_count = page_count_of(size);
    const u32 heap_last = heap_base_ + (heap_size_ - 1);
    low_address = align_up(low_address, alignment);
    if (low_address < heap_base_)
        low_address = heap_base_;
    // The high bound is aligned up, so it can reach one page past the range asked (into the system heap).
    high_address = align_up(high_address, alignment);
    if (high_address > heap_last)
        high_address = heap_last;
    if (high_address < low_address)
        return false;

    const u32 last_page = static_cast<u32>(page_table_.size()) - 1;
    u32 low_page_number = (low_address - heap_base_) >> page_size_shift_;
    u32 high_page_number = (high_address - heap_base_) >> page_size_shift_;
    if (low_page_number > last_page)
        low_page_number = last_page;
    if (high_page_number > last_page)
        high_page_number = last_page;
    if (high_page_number < low_page_number)
        return false;

    const u32 available_page_count = high_page_number - low_page_number + 1;
    if (!page_count || page_count > available_page_count)
        return false;

    std::lock_guard<std::recursive_mutex> lock(mutex_);
    u32 start_page_number = kNone;
    u32 end_page_number = kNone;
    const u32 page_scan_stride = alignment >> page_size_shift_;
    u32 max_base_page_number = high_page_number + 1 - page_count;
    if (top_down) {
        max_base_page_number -= max_base_page_number % page_scan_stride;
        for (std::int64_t base_page_number = max_base_page_number; base_page_number >= low_page_number;
             base_page_number -= page_scan_stride) {
            if (page_table_[static_cast<std::size_t>(base_page_number)].state != 0)
                continue;
            start_page_number = static_cast<u32>(base_page_number);
            end_page_number = static_cast<u32>(base_page_number) + page_count - 1;
            bool any_taken = false;
            for (u32 page_number = static_cast<u32>(base_page_number); !any_taken && page_number <= end_page_number;
                 ++page_number) {
                if (page_table_[page_number].state != 0) {
                    any_taken = true;
                    // Go on below the taken page, at the aligned base whose region would end under it.
                    if (page_count > page_number) {
                        base_page_number = -1;
                    } else {
                        base_page_number = page_number - page_count;
                        base_page_number -= base_page_number % page_scan_stride;
                        base_page_number += page_scan_stride;  // the loop takes it off again
                    }
                    break;
                }
            }
            if (!any_taken)
                break;
            start_page_number = end_page_number = kNone;
        }
    } else {
        for (u32 base_page_number = low_page_number; base_page_number <= max_base_page_number;
             base_page_number += page_scan_stride) {
            if (page_table_[base_page_number].state != 0)
                continue;
            start_page_number = base_page_number;
            end_page_number = base_page_number + page_count - 1;
            bool any_taken = false;
            for (u32 page_number = base_page_number; !any_taken && page_number <= end_page_number; ++page_number) {
                if (page_table_[page_number].state != 0) {
                    any_taken = true;
                    // Go on at the first aligned base after the taken page.
                    base_page_number = round_up(page_number + 1, page_scan_stride);
                    base_page_number -= page_scan_stride;  // the loop adds it again
                    break;
                }
            }
            if (!any_taken)
                break;
            start_page_number = end_page_number = kNone;
        }
    }
    if (start_page_number == kNone || end_page_number == kNone)
        return false;  // no free range: ReXGlue logs "heap exhausted"

    for (u32 page_number = start_page_number; page_number <= end_page_number; ++page_number) {
        PageEntry &e = page_table_[page_number];
        if (!e.state)
            unreserved_page_count_--;
        set_entry(e, start_page_number, page_count, protect, protect, kAllocReserve | allocation_type);
    }
    note_page_change();
    *out_address = heap_base_ + (start_page_number << page_size_shift_);
    return true;
}

bool NativeHeap::decommit(u32 address, u32 size)
{
    return base_decommit(address, size);
}

bool NativeHeap::base_decommit(u32 address, u32 size)
{
    const u32 page_count = page_count_of(size);
    const u32 last_page = static_cast<u32>(page_table_.size()) - 1;
    u32 start_page_number = (address - heap_base_) >> page_size_shift_;
    u32 end_page_number = start_page_number + page_count - 1;
    if (start_page_number > last_page)
        start_page_number = last_page;
    if (end_page_number > last_page)
        end_page_number = last_page;

    std::lock_guard<std::recursive_mutex> lock(mutex_);
    for (u32 page_number = start_page_number; page_number <= end_page_number; ++page_number)
        page_table_[page_number].state &= ~kAllocCommit;
    note_page_change();
    return true;
}

bool NativeHeap::release(u32 base_address, u32 *out_region_size)
{
    return base_release(base_address, out_region_size);
}

bool NativeHeap::base_release(u32 base_address, u32 *out_region_size)
{
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const u32 base_page_number = (base_address - heap_base_) >> page_size_shift_;
    if (base_page_number >= page_table_.size())
        return false;  // ReXGlue would read past its table
    const PageEntry base_entry = page_table_[base_page_number];
    if (!base_entry.state || base_entry.base_address != base_page_number)
        return false;  // not the start of a region
    if (heap_base_ == 0x00000000 && base_page_number == 0)
        return false;  // freeing the zero page
    if (out_region_size)
        *out_region_size = base_entry.region_page_count << page_size_shift_;

    const u32 end_page_number = base_page_number + base_entry.region_page_count - 1;
    for (u32 page_number = base_page_number; page_number <= end_page_number; ++page_number) {
        page_table_[page_number] = PageEntry{};
        unreserved_page_count_++;
    }
    note_page_change();
    return true;
}

bool NativeHeap::release_range(u32 address, u32 size, u32 *out_address, u32 *out_size)
{
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (!size || address < heap_base_)
        return false;
    const u32 first_page = (address - heap_base_) >> page_size_shift_;
    const std::uint64_t last_page_wide = (std::uint64_t{address} + size - 1 - heap_base_) >> page_size_shift_;
    if (last_page_wide >= page_table_.size())
        return false;
    const u32 last_page = static_cast<u32>(last_page_wide);
    const PageEntry first_entry = page_table_[first_page];
    if (!first_entry.state)
        return false;
    const u32 region_first = first_entry.base_address;
    const u32 region_last = region_first + first_entry.region_page_count - 1;
    if (last_page > region_last)
        return false;
    for (u32 page_number = first_page; page_number <= last_page; ++page_number) {
        if (!page_table_[page_number].state)
            return false;
    }
    if (heap_base_ == 0x00000000 && first_page == 0)
        return false;  // freeing the zero page

    for (u32 page_number = first_page; page_number <= last_page; ++page_number) {
        page_table_[page_number] = PageEntry{};
        unreserved_page_count_++;
    }
    for (u32 page_number = region_first; page_number < first_page; ++page_number)
        page_table_[page_number].region_page_count = first_page - region_first;
    for (u32 page_number = last_page + 1; page_number <= region_last; ++page_number) {
        page_table_[page_number].base_address = last_page + 1;
        page_table_[page_number].region_page_count = region_last - last_page;
    }
    note_page_change();
    if (out_address)
        *out_address = heap_base_ + (first_page << page_size_shift_);
    if (out_size)
        *out_size = (last_page - first_page + 1) << page_size_shift_;
    return true;
}

NativeHeap::Use NativeHeap::use_of(u32 address, u32 size)
{
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const u32 first = (address - heap_base_) >> page_size_shift_;
    const u32 count = size >> page_size_shift_;
    if (first + count > page_table_.size())
        return Use::outside;
    u32 free_pages = 0;
    for (u32 page_number = first; page_number < first + count; ++page_number)
        free_pages += page_table_[page_number].state == 0;
    return free_pages == count ? Use::free : free_pages ? Use::partly : Use::used;
}

bool NativeHeap::protect(u32 address, u32 size, u32 protect)
{
    return base_protect(address, size, protect);
}

bool NativeHeap::base_protect(u32 address, u32 size, u32 protect)
{
    if (!size)
        return false;
    const u32 pages = static_cast<u32>(page_table_.size());
    const u32 start_page_number = (address - heap_base_) >> page_size_shift_;
    if (start_page_number >= pages)
        return false;
    const u32 end_page_number =
        static_cast<u32>((static_cast<std::uint64_t>(address) + size - 1 - heap_base_) >> page_size_shift_);
    if (end_page_number >= pages)
        return false;

    std::lock_guard<std::recursive_mutex> lock(mutex_);
    u32 first_base_address = kNone;
    for (u32 page_number = start_page_number; page_number <= end_page_number; ++page_number) {
        const PageEntry &e = page_table_[page_number];
        if (first_base_address == kNone)
            first_base_address = e.base_address;
        else if (first_base_address != e.base_address)
            return false;  // the range spans regions
        if (!(e.state & kAllocCommit))
            return false;  // uncommitted page
    }
    for (u32 page_number = start_page_number; page_number <= end_page_number; ++page_number)
        page_table_[page_number].current_protect = protect & 0xF;
    note_page_change();
    return true;
}

bool NativeHeap::query_region_info(u32 base_address, RegionInfo *out_info)
{
    const u32 start_page_number = (base_address - heap_base_) >> page_size_shift_;
    // ReXGlue lets a page number equal to the page count through; we refuse it.
    if (start_page_number >= page_table_.size())
        return false;

    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const PageEntry start = page_table_[start_page_number];
    out_info->base_address = base_address;
    out_info->allocation_base = 0;
    out_info->allocation_protect = 0;
    out_info->region_size = 0;
    out_info->state = 0;
    out_info->protect = 0;
    // allocation_size is left as it was for a free page, as in ReXGlue.
    if (start.state) {
        out_info->allocation_base = heap_base_ + (start.base_address << page_size_shift_);
        out_info->allocation_protect = start.allocation_protect;
        out_info->allocation_size = start.region_page_count << page_size_shift_;
        out_info->state = start.state;
        out_info->protect = start.current_protect;
        for (u32 page_number = start_page_number; page_number < start.base_address + start.region_page_count;
             ++page_number) {
            const PageEntry &e = page_table_[page_number];
            if (e.base_address != start.base_address || e.state != start.state ||
                e.current_protect != start.current_protect)
                break;
            out_info->region_size += page_size_;
        }
    } else {
        for (u32 page_number = start_page_number; page_number < page_table_.size(); ++page_number) {
            if (page_table_[page_number].state)
                break;
            out_info->region_size += page_size_;
        }
    }
    return true;
}

bool NativeHeap::range_readable(u32 low_address, u32 high_address)
{
    if (low_address > high_address || low_address < heap_base_)
        return false;
    const u32 first = (low_address - heap_base_) >> page_size_shift_;
    const u32 last = (high_address - heap_base_) >> page_size_shift_;
    if (last >= page_table_.size())
        return false;
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    for (u32 page = first; page <= last; ++page)
        if (!(page_table_[page].state & kAllocCommit) || !(page_table_[page].current_protect & kProtectRead))
            return false;
    return true;
}

bool NativeHeap::query_size(u32 address, u32 *out_size)
{
    const u32 page_number = (address - heap_base_) >> page_size_shift_;
    if (page_number >= page_table_.size()) {
        *out_size = 0;
        return false;
    }
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    *out_size = page_table_[page_number].region_page_count << page_size_shift_;
    return true;
}

bool NativeHeap::query_protect(u32 address, u32 *out_protect)
{
    const u32 page_number = (address - heap_base_) >> page_size_shift_;
    if (page_number >= page_table_.size()) {
        *out_protect = 0;
        return false;
    }
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    *out_protect = page_table_[page_number].current_protect;
    return true;
}

NativePhysicalHeap::NativePhysicalHeap(u32 heap_base, u32 heap_size, u32 page_size, NativeHeap *parent)
    : NativeHeap(HeapKind::Physical, heap_base, heap_size, page_size), parent_(parent)
{
}

u32 NativePhysicalHeap::physical_address_of(u32 address) const
{
    address -= heap_base_;
    // The 4 KB physical heap starts one page into physical memory.
    if (heap_base_ >= 0xE0000000)
        address += 0x1000;
    return address;
}

bool NativePhysicalHeap::alloc(u32 size, u32 alignment, u32 allocation_type, u32 protect, bool top_down,
                               u32 *out_address)
{
    (void)top_down;
    *out_address = 0;
    size = round_up(size, page_size_);
    alignment = round_up(alignment, page_size_);
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const u32 parent_heap_start = physical_address_of(heap_base_);
    const u32 parent_heap_end = physical_address_of(heap_base_ + (heap_size_ - 1));
    u32 parent_address;
    // Physical memory is always taken from the top.
    if (!parent_->alloc_range(parent_heap_start, parent_heap_end, size, alignment, allocation_type, protect, true,
                              &parent_address))
        return false;
    const u32 address = heap_base_ + parent_address - parent_heap_start;
    if (!pin(address, size, alignment, allocation_type, protect, parent_address))
        return false;
    *out_address = address;
    return true;
}

bool NativePhysicalHeap::pin(u32 address, u32 size, u32 alignment, u32 allocation_type, u32 protect,
                             u32 parent_address)
{
    if (base_alloc_fixed(address, size, alignment, allocation_type, protect))
        return true;
    parent_->release(parent_address, nullptr);
    return false;
}

bool NativePhysicalHeap::alloc_fixed(u32 base_address, u32 size, u32 alignment, u32 allocation_type, u32 protect)
{
    size = round_up(size, page_size_);
    alignment = round_up(alignment, page_size_);
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const u32 parent_base_address = physical_address_of(base_address);
    // Physical memory that is partly in use belongs to somebody (SDK 0.12).
    const u32 parent_size = parent_base_address % alignment == 0 ? align_up(size, alignment) : size;
    const Use use = parent_->use_of(parent_base_address, parent_size);
    if (use == Use::partly)
        return false;
    if (!parent_->alloc_fixed(parent_base_address, size, alignment, allocation_type, protect))
        return false;
    const u32 address = heap_base_ + parent_base_address - physical_address_of(heap_base_);
    if (use == Use::free)
        return pin(address, size, page_size_, allocation_type, protect, parent_base_address);
    return base_alloc_fixed(address, size, page_size_, allocation_type, protect);
}

bool NativePhysicalHeap::alloc_range(u32 low_address, u32 high_address, u32 size, u32 alignment,
                                     u32 allocation_type, u32 protect, bool top_down, u32 *out_address)
{
    *out_address = 0;
    size = round_up(size, page_size_);
    alignment = round_up(alignment, page_size_);
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (low_address < heap_base_)
        low_address = heap_base_;
    if (high_address > heap_base_ + (heap_size_ - 1))
        high_address = heap_base_ + (heap_size_ - 1);
    const u32 parent_low_address = physical_address_of(low_address);
    const u32 parent_high_address = physical_address_of(high_address);
    u32 parent_address;
    if (!parent_->alloc_range(parent_low_address, parent_high_address, size, alignment, allocation_type, protect,
                              top_down, &parent_address))
        return false;
    const u32 address = heap_base_ + parent_address - physical_address_of(heap_base_);
    if (!pin(address, size, page_size_, allocation_type, protect, parent_address))
        return false;
    *out_address = address;
    return true;
}

bool NativePhysicalHeap::alloc_system_heap(u32 size, u32 alignment, u32 allocation_type, u32 protect,
                                           bool top_down, u32 *out_address)
{
    return alloc(size, alignment, allocation_type, protect, top_down, out_address);
}

bool NativePhysicalHeap::decommit(u32 address, u32 size)
{
    if (!parent_->decommit(physical_address_of(address), size))
        return false;
    return base_decommit(address, size);
}

bool NativePhysicalHeap::release(u32 base_address, u32 *out_region_size)
{
    if (!parent_->release(physical_address_of(base_address), out_region_size))
        return false;
    return base_release(base_address, out_region_size);
}

bool NativePhysicalHeap::protect(u32 address, u32 size, u32 protect)
{
    if (!parent_->protect(physical_address_of(address), size, protect))
        return false;
    return base_protect(address, size, protect);
}

NativeGuestSpace::NativeGuestSpace()
    : v00000000_(HeapKind::Virtual, 0x00000000, 0x40000000, 4096),
      v40000000_(HeapKind::Virtual, 0x40000000, 0x40000000 - 0x01000000, 64 * 1024),
      v80000000_(HeapKind::Xex, 0x80000000, 0x10000000, 64 * 1024),
      v90000000_(HeapKind::Xex, 0x90000000, 0x10000000, 4096),
      physical_(HeapKind::Physical, 0x00000000, 0x20000000, 4096),
      vA0000000_(0xA0000000, 0x20000000, 64 * 1024, &physical_),
      vC0000000_(0xC0000000, 0x20000000, 16 * 1024 * 1024, &physical_),
      vE0000000_(0xE0000000, 0x1FD00000, 4096, &physical_)
{
    // The allocations of ReXGlue's Memory::Initialize, in its order (README.md).
    v00000000_.alloc_fixed(0x00000000, 0x10000, 0x10000, kAllocReserve | kAllocCommit, kProtectNoAccess);
    physical_.alloc_fixed(0x1FFF0000, 0x10000, 0x10000, kAllocReserve, kProtectNoAccess);
    vC0000000_.alloc_fixed(0xC0000000, 0x01000000, 32, kAllocReserve | kAllocCommit, kProtectRead | kProtectWrite);
    u32 unknown_physical;
    vA0000000_.alloc(0x340000, 64 * 1024, kAllocReserve, kProtectNoAccess, true, &unknown_physical);
    u32 unknown_xex;
    v80000000_.alloc(0x40000, 4 * 1024, kAllocCommit, kProtectRead | kProtectWrite, false, &unknown_xex);
    write_u32(0x80000000 + 0x1C, 0x2A6E3F38);
}

NativeHeap *NativeGuestSpace::lookup_native(u32 address)
{
    if (address < 0x40000000)
        return &v00000000_;
    if (address < 0x7F000000)
        return &v40000000_;
    if (address < 0x80000000)
        return nullptr;
    if (address < 0x90000000)
        return &v80000000_;
    if (address < 0xA0000000)
        return &v90000000_;
    if (address < 0xC0000000)
        return &vA0000000_;
    if (address < 0xE0000000)
        return &vC0000000_;
    if (address < 0xFFD00000)
        return &vE0000000_;
    return nullptr;
}

NativeHeap *NativeGuestSpace::lookup_native_by_type(bool physical, u32 page_size)
{
    if (physical) {
        if (page_size <= 4096)
            return &vE0000000_;
        if (page_size <= 64 * 1024)
            return &vA0000000_;
        return &vC0000000_;
    }
    if (page_size <= 4096)
        return &v00000000_;
    return &v40000000_;
}

u32 NativeGuestSpace::physical_address(u32 address)
{
    NativeHeap *heap = lookup_native(address);
    if (!heap || heap->kind() != HeapKind::Physical)
        return kNone;
    return heap->physical_address_of(address);
}

u32 NativeGuestSpace::system_heap_alloc(u32 size, u32 alignment)
{
    NativeHeap *heap = lookup_native_by_type(false, 4096);
    u32 address;
    if (!heap->alloc_system_heap(size, alignment, kAllocReserve | kAllocCommit, kProtectRead | kProtectWrite, false,
                                 &address))
        return 0;
    zero(address, size);
    return address;
}

void NativeGuestSpace::system_heap_free(u32 address)
{
    if (!address)
        return;
    NativeHeap *heap = lookup_native(address);
    if (heap)
        heap->release(address, nullptr);
}

// Where ReXGlue's backing file holds the byte of a guest address (its map_info table): the virtual heaps map
// straight, both xex heaps map at 0x80000000, the GPU writeback view and the physical heaps map physical memory at
// 0x100000000, the 4 KB physical heap one page in.
std::uint64_t NativeGuestSpace::file_offset(u32 address)
{
    if (address < 0x7F000000)
        return address;
    if (address < 0x80000000)
        return 0x100000000ull + (address - 0x7F000000);
    if (address < 0x90000000)
        return address;
    if (address < 0xA0000000)
        return 0x80000000ull + (address - 0x90000000);
    if (address < 0xC0000000)
        return 0x100000000ull + (address - 0xA0000000);
    if (address < 0xE0000000)
        return 0x100000000ull + (address - 0xC0000000);
    return 0x100001000ull + (address - 0xE0000000);
}

u8 *NativeGuestSpace::byte_at(u32 address, bool create)
{
    const std::uint64_t offset = file_offset(address);
    const std::uint64_t page = offset >> 12;
    auto it = pages_.find(page);
    if (it == pages_.end()) {
        if (!create)
            return nullptr;
        std::unique_ptr<u8[]> bytes(new u8[4096]);
        std::memset(bytes.get(), 0, 4096);
        it = pages_.emplace(page, std::move(bytes)).first;
    }
    return it->second.get() + (offset & 0xFFF);
}

u8 NativeGuestSpace::read_u8(u32 address)
{
    std::lock_guard<std::mutex> lock(bytes_mutex_);
    const u8 *p = byte_at(address, false);
    return p ? *p : 0;
}

void NativeGuestSpace::write_u8(u32 address, u8 value)
{
    std::lock_guard<std::mutex> lock(bytes_mutex_);
    *byte_at(address, true) = value;
}

u32 NativeGuestSpace::read_u32(u32 address)
{
    u32 value = 0;
    for (u32 i = 0; i < 4; i++)
        value = (value << 8) | read_u8(address + i);
    return value;
}

void NativeGuestSpace::write_u32(u32 address, u32 value)
{
    for (u32 i = 0; i < 4; i++)
        write_u8(address + i, static_cast<u8>(value >> (24 - 8 * i)));
}

void NativeGuestSpace::zero(u32 address, u32 size)
{
    std::lock_guard<std::mutex> lock(bytes_mutex_);
    u32 done = 0;
    while (done < size) {
        const u32 here = address + done;
        const u32 in_page = 4096 - (file_offset(here) & 0xFFF);
        const u32 n = size - done < in_page ? size - done : in_page;
        if (u8 *p = byte_at(here, false))
            std::memset(p, 0, n);
        done += n;
    }
}

}  // namespace bf::platform::memory
