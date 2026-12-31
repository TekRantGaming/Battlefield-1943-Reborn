// Our own guest heaps (task T-0035): the page tables, the free range search and the startup allocations of
// ReXGlue's memory system (src/system/xmemory.cpp of Reborn v0.4.8-testing), without the host page work. The host
// tests run the entries on them, and tests/rex_heap_diff.cpp checks them against ReXGlue's heaps. README.md has the
// layout.
#pragma once

#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "guest_space.h"

namespace bf::platform::memory {

class NativeHeap : public Heap {
public:
    NativeHeap(HeapKind kind, u32 heap_base, u32 heap_size, u32 page_size);
    virtual ~NativeHeap() = default;

    HeapKind kind() const override { return kind_; }
    u32 heap_base() const override { return heap_base_; }
    u32 heap_size() const override { return heap_size_; }
    u32 page_size() const override { return page_size_; }

    bool alloc(u32 size, u32 alignment, u32 allocation_type, u32 protect, bool top_down, u32 *out_address) override;
    bool alloc_fixed(u32 base_address, u32 size, u32 alignment, u32 allocation_type, u32 protect) override;
    bool alloc_range(u32 low_address, u32 high_address, u32 size, u32 alignment, u32 allocation_type, u32 protect,
                     bool top_down, u32 *out_address) override;
    bool decommit(u32 address, u32 size) override;
    bool release(u32 base_address, u32 *out_region_size) override;
    bool release_range(u32 address, u32 size, u32 *out_address, u32 *out_size) override;
    // Whether all, or some, of the pages from this address on are free.
    enum class Use { free, partly, used, outside };
    Use use_of(u32 address, u32 size);
    bool protect(u32 address, u32 size, u32 protect) override;
    bool query_region_info(u32 base_address, RegionInfo *out_info) override;
    bool range_readable(u32 low_address, u32 high_address) override;
    bool query_protect(u32 address, u32 *out_protect) override;
    u32 physical_address_of(u32 address) const override;

    // BaseHeap::AllocSystemHeap: the top 256 MB of a virtual heap.
    virtual bool alloc_system_heap(u32 size, u32 alignment, u32 allocation_type, u32 protect, bool top_down,
                                   u32 *out_address);

    u32 unreserved_page_count() const { return unreserved_page_count_; }
    u32 page_count() const { return static_cast<u32>(page_table_.size()); }

protected:
    // One page, as ReXGlue's PageEntry: the fields keep only the bits ReXGlue's bit fields keep.
    struct PageEntry {
        u32 base_address;       // 20 bits: first page of the region
        u32 region_page_count;  // 20 bits
        u32 allocation_protect; // 4 bits
        u32 current_protect;    // 4 bits
        u32 state;              // 2 bits: kAllocReserve, kAllocCommit
    };

    // BaseHeap's versions, which the physical heap calls past its own overrides.
    bool base_alloc_fixed(u32 base_address, u32 size, u32 alignment, u32 allocation_type, u32 protect);
    bool base_alloc_range(u32 low_address, u32 high_address, u32 size, u32 alignment, u32 allocation_type,
                          u32 protect, bool top_down, u32 *out_address);
    bool base_decommit(u32 address, u32 size);
    bool base_release(u32 base_address, u32 *out_region_size);
    bool base_protect(u32 address, u32 size, u32 protect);
    bool query_size(u32 address, u32 *out_size);

    static void set_entry(PageEntry &e, u32 base, u32 count, u32 allocation_protect, u32 current_protect, u32 state);
    u32 page_count_of(u32 size) const { return round_up(size, page_size_) >> page_size_shift_; }

    HeapKind kind_;
    u32 heap_base_;
    u32 heap_size_;
    u32 page_size_;
    u32 page_size_shift_;
    u32 unreserved_page_count_;
    std::recursive_mutex mutex_;
    std::vector<PageEntry> page_table_;
};

// ReXGlue's PhysicalHeap: every allocation takes the same pages in the parent heap first.
class NativePhysicalHeap : public NativeHeap {
public:
    NativePhysicalHeap(u32 heap_base, u32 heap_size, u32 page_size, NativeHeap *parent);

    bool alloc(u32 size, u32 alignment, u32 allocation_type, u32 protect, bool top_down, u32 *out_address) override;
    bool alloc_fixed(u32 base_address, u32 size, u32 alignment, u32 allocation_type, u32 protect) override;
    bool alloc_range(u32 low_address, u32 high_address, u32 size, u32 alignment, u32 allocation_type, u32 protect,
                     bool top_down, u32 *out_address) override;
    bool alloc_system_heap(u32 size, u32 alignment, u32 allocation_type, u32 protect, bool top_down,
                           u32 *out_address) override;
    bool decommit(u32 address, u32 size) override;
    bool release(u32 base_address, u32 *out_region_size) override;
    bool protect(u32 address, u32 size, u32 protect) override;
    u32 physical_address_of(u32 address) const override;

private:
    // Takes the parent's pages back when this heap cannot have the same range (SDK 0.12).
    bool pin(u32 address, u32 size, u32 alignment, u32 allocation_type, u32 protect, u32 parent_address);

    NativeHeap *parent_;
};

// The guest space of ReXGlue's Memory: eight heaps, the startup allocations, and the guest bytes, kept by the
// offset of ReXGlue's backing file so that aliased views (the physical heaps, the two xex heaps) share bytes.
class NativeGuestSpace final : public GuestSpace {
public:
    NativeGuestSpace();

    Heap *lookup_heap(u32 address) override { return lookup_native(address); }
    Heap *lookup_heap_by_type(bool physical, u32 page_size) override { return lookup_native_by_type(physical, page_size); }
    u32 physical_address(u32 address) override;
    u32 system_heap_alloc(u32 size, u32 alignment) override;
    void system_heap_free(u32 address) override;

    u32 read_u32(u32 address) override;
    void write_u32(u32 address, u32 value) override;
    void write_u8(u32 address, u8 value) override;
    void zero(u32 address, u32 size) override;
    u8 read_u8(u32 address) override;

    NativeHeap *lookup_native(u32 address);
    NativeHeap *lookup_native_by_type(bool physical, u32 page_size);
    NativeHeap &physical_heap() { return physical_; }

private:
    static std::uint64_t file_offset(u32 address);
    u8 *byte_at(u32 address, bool create);

    NativeHeap v00000000_;
    NativeHeap v40000000_;
    NativeHeap v80000000_;
    NativeHeap v90000000_;
    NativeHeap physical_;
    NativePhysicalHeap vA0000000_;
    NativePhysicalHeap vC0000000_;
    NativePhysicalHeap vE0000000_;

    std::mutex bytes_mutex_;
    std::unordered_map<std::uint64_t, std::unique_ptr<u8[]>> pages_;
};

}  // namespace bf::platform::memory
