// The GuestSpace interface of the memory group on the heaps of ReXGlue 0.12 (Reborn 0.4.8.12): rex_space.h of SDK 0.10
// with the newer names. Only the comparisons use it (rex_heap_diff, native/tests/rex/mapped_rex_diff). Needs the
// ReXGlue headers (C++23, the Microsoft library on Windows).
#pragma once

#include <cstring>
#include <mutex>

#include <rex/kernel/heap.h>

#include "../guest_space.h"

namespace bf::platform::memory::test {

// One ReXGlue heap behind our Heap interface.
class RexHeap final : public Heap {
public:
    explicit RexHeap(rex::kernel::BaseHeap *heap) : heap_(heap) {}

    HeapKind kind() const override { return static_cast<HeapKind>(heap_->GetHeapType()); }
    u32 heap_base() const override { return heap_->GetHeapBase(); }
    u32 heap_size() const override { return heap_->GetHeapSize(); }
    u32 page_size() const override { return heap_->GetPageSize(); }
    bool alloc(u32 size, u32 alignment, u32 allocation_type, u32 protect, bool top_down, u32 *out) override
    {
        return heap_->Alloc(size, alignment, allocation_type, protect, top_down, out);
    }
    bool alloc_fixed(u32 base_address, u32 size, u32 alignment, u32 allocation_type, u32 protect) override
    {
        return heap_->AllocFixed(base_address, size, alignment, allocation_type, protect);
    }
    bool alloc_range(u32 low, u32 high, u32 size, u32 alignment, u32 allocation_type, u32 protect, bool top_down,
                     u32 *out) override
    {
        return heap_->AllocRange(low, high, size, alignment, allocation_type, protect, top_down, out);
    }
    bool decommit(u32 address, u32 size) override { return heap_->Decommit(address, size); }
    bool release_range(u32 address, u32 size, u32 *out_address, u32 *out_size) override
    {
        return heap_->ReleaseRange(address, size, out_address, out_size);
    }
    bool release(u32 base_address, u32 *out_region_size) override
    {
        return heap_->Release(base_address, out_region_size);
    }
    bool protect(u32 address, u32 size, u32 protect) override { return heap_->Protect(address, size, protect); }
    bool query_region_info(u32 base_address, RegionInfo *out_info) override
    {
        rex::kernel::HeapAllocation info;
        info.allocation_size = out_info->allocation_size;  // ReXGlue leaves it alone for a free page
        if (!heap_->QueryRegionInfo(base_address, &info))
            return false;
        out_info->base_address = info.base_address;
        out_info->allocation_base = info.allocation_base;
        out_info->allocation_protect = info.allocation_protect;
        out_info->allocation_size = info.allocation_size;
        out_info->region_size = info.region_size;
        out_info->state = info.state;
        out_info->protect = info.protect;
        return true;
    }
    bool query_protect(u32 address, u32 *out_protect) override { return heap_->QueryProtect(address, out_protect); }
    u32 physical_address_of(u32 address) const override
    {
        if (heap_->GetHeapType() != rex::kernel::HeapType::kGuestPhysical)
            return 0xFFFFFFFF;
        return static_cast<const rex::kernel::PhysicalHeap *>(heap_)->GetPhysicalAddress(address);
    }

    rex::kernel::BaseHeap *rex_heap() const { return heap_; }

private:
    rex::kernel::BaseHeap *heap_;
};

// ReXGlue's guest address space behind our GuestSpace interface. Its heaps are fixed after startup, so each gets one wrapper.
class RexGuestSpace final : public GuestSpace {
public:
    explicit RexGuestSpace(rex::kernel::GuestAddressSpace *memory) : memory_(memory) {}

    Heap *lookup_heap(u32 address) override { return wrap(memory()->LookupHeap(address)); }
    Heap *lookup_heap_by_type(bool physical, u32 page_size) override
    {
        return wrap(memory()->LookupHeapByType(physical, page_size));
    }
    u32 physical_address(u32 address) override { return memory()->GetPhysicalAddress(address); }
    u32 system_heap_alloc(u32 size, u32 alignment) override { return memory()->SystemHeapAlloc(size, alignment); }
    void system_heap_free(u32 address) override { memory()->SystemHeapFree(address); }

    u8 read_u8(u32 address) override { return *memory()->TranslateVirtual(address); }
    u32 read_u32(u32 address) override
    {
        u32 raw;
        std::memcpy(&raw, memory()->TranslateVirtual(address), 4);
        return __builtin_bswap32(raw);
    }
    void write_u32(u32 address, u32 value) override
    {
        const u32 raw = __builtin_bswap32(value);
        std::memcpy(memory()->TranslateVirtual(address), &raw, 4);
    }
    void write_u8(u32 address, u8 value) override { *memory()->TranslateVirtual(address) = value; }
    void zero(u32 address, u32 size) override { memory()->Zero(address, size); }

    rex::kernel::GuestAddressSpace *memory() const { return memory_; }

private:
    Heap *wrap(rex::kernel::BaseHeap *heap)
    {
        if (!heap)
            return nullptr;
        std::lock_guard<std::mutex> lock(mutex_);
        for (u32 i = 0; i < count_; i++) {
            if (wrappers_[i]->rex_heap() == heap)
                return wrappers_[i];
        }
        // Eight heaps can be reached; the table never fills.
        wrappers_[count_] = new RexHeap(heap);
        return wrappers_[count_++];
    }

    rex::kernel::GuestAddressSpace *memory_;
    std::mutex mutex_;
    RexHeap *wrappers_[16] = {};
    u32 count_ = 0;
};

}  // namespace bf::platform::memory::test
