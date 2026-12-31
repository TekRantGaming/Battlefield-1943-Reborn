// The guest space of the build without ReXGlue (task T-0060): the heaps of native_heap.cpp (T-0035) on the host
// mapping of host_pages.h, with the host page work ReXGlue's heaps do. Guest bytes are the mapping's bytes, so
// the recompiled code, Reborn's code and the kernel entries all see one memory. README.md of this folder.
#pragma once

#include <memory>
#include <mutex>
#include <string>

#include "../guest_space.h"
#include "../native_heap.h"
#include "host_pages.h"

namespace bf::platform::memory {

class MappedGuestSpace;

// Where one heap's pages are on the host: ReXGlue's membase_, heap_base_, page_size_ and host_address_offset_,
// so that host(relative) is BaseHeap::TranslateRelative.
struct HostView {
    u8 *membase = nullptr;
    u32 heap_base = 0;
    u32 page_size = 0;
    u32 page_size_shift = 0;
    // The view of all physical memory (the heap at 0). It stays open for reads and writes whatever its table says, as in
    // SDK 0.12, since the host reads the game's textures and buffers through it.
    bool raw_physical = false;

    u8 *host(u32 relative) const { return membase + heap_base + relative; }
};

// One heap of native_heap.cpp with ReXGlue's host page work around each call. A physical heap also does the
// host work of its parent's step on the parent's view, as ReXGlue's PhysicalHeap calls into its parent.
class MappedHeap final : public Heap {
public:
    MappedHeap(MappedGuestSpace *space, NativeHeap *heap) : space_(space), heap_(heap) {}
    // Where its pages are, once the mapping is made. parent is the physical heap's view, for a physical heap.
    void attach(const HostView &own, const HostView *parent);

    HeapKind kind() const override { return heap_->kind(); }
    u32 heap_base() const override { return heap_->heap_base(); }
    u32 heap_size() const override { return heap_->heap_size(); }
    u32 page_size() const override { return heap_->page_size(); }

    bool alloc(u32 size, u32 alignment, u32 allocation_type, u32 protect, bool top_down, u32 *out_address) override;
    bool alloc_fixed(u32 base_address, u32 size, u32 alignment, u32 allocation_type, u32 protect) override;
    bool alloc_range(u32 low_address, u32 high_address, u32 size, u32 alignment, u32 allocation_type, u32 protect,
                     bool top_down, u32 *out_address) override;
    bool decommit(u32 address, u32 size) override;
    bool release(u32 base_address, u32 *out_region_size) override;
    bool release_range(u32 address, u32 size, u32 *out_address, u32 *out_size) override;
    bool protect(u32 address, u32 size, u32 protect) override;
    bool query_region_info(u32 base_address, RegionInfo *out_info) override;
    bool range_readable(u32 low_address, u32 high_address) override;
    bool query_protect(u32 address, u32 *out_protect) override;
    u32 physical_address_of(u32 address) const override { return heap_->physical_address_of(address); }

    NativeHeap *native() const { return heap_; }
    const HostView &view() const { return own_; }

    // The host part of alloc, alloc_range and alloc_fixed, for a call the heap of native_heap.cpp has made with
    // these arguments and given this address. The startup of MappedGuestSpace uses them for the allocations
    // NativeGuestSpace makes in its constructor.
    bool host_after_alloc(u32 size, u32 alignment, u32 allocation_type, u32 protect, u32 address);
    bool host_after_alloc_range(u32 size, u32 alignment, u32 allocation_type, u32 protect, u32 address);
    bool host_after_alloc_fixed(u32 base_address, u32 size, u32 alignment, u32 allocation_type, u32 protect);
    bool host_after_protect(u32 address, u32 size, u32 protect);

private:
    bool is_physical() const { return has_parent_; }

    MappedGuestSpace *space_;
    NativeHeap *heap_;
    HostView own_;
    HostView parent_;
    bool has_parent_ = false;
};

class MappedGuestSpace final : public GuestSpace {
public:
    // Maps the guest space and makes ReXGlue's startup allocations. Null with a reason when the host refuses.
    // Needs host pages of 4 KB (README.md).
    static std::unique_ptr<MappedGuestSpace> create(std::string *error);

    MappedGuestSpace(const MappedGuestSpace &) = delete;
    MappedGuestSpace &operator=(const MappedGuestSpace &) = delete;
    ~MappedGuestSpace() = default;

    Heap *lookup_heap(u32 address) override { return wrap(heaps_.lookup_native(address)); }
    Heap *lookup_heap_by_type(bool physical, u32 page_size) override
    {
        return wrap(heaps_.lookup_native_by_type(physical, page_size));
    }
    u32 physical_address(u32 address) override { return heaps_.physical_address(address); }
    u32 system_heap_alloc(u32 size, u32 alignment) override;
    void system_heap_free(u32 address) override;

    u8 read_u8(u32 address) override { return *translate_virtual(address); }
    u32 read_u32(u32 address) override;
    void write_u32(u32 address, u32 value) override;
    void write_u8(u32 address, u8 value) override { *translate_virtual(address) = value; }
    void zero(u32 address, u32 size) override;

    // What the loader's Host gives Reborn (port/reborn/include/bf/reborn/host.h): ReXGlue's virtual_membase and
    // physical_membase.
    u8 *virtual_base() const { return mapping_.virtual_base(); }
    u8 *physical_base() const { return mapping_.physical_base(); }
    // ReXGlue's Memory::TranslateVirtual, TranslatePhysical and HostToGuestVirtual.
    u8 *translate_virtual(u32 address) const;
    u8 *translate_physical(u32 address) const { return physical_base() + (address & 0x1FFFFFFF); }
    u32 host_to_guest_virtual(const void *host_address) const;

    // The heap not reachable by a guest address, and the page tables behind the heaps, for the tests.
    MappedHeap &physical_heap() { return physical_; }
    NativeGuestSpace &tables() { return heaps_; }

    // Every heap call and its host work run under this lock, so the host pages follow the page tables in the
    // same order. ReXGlue holds its heap lock over both.
    std::mutex &heap_lock() { return lock_; }

private:
    MappedGuestSpace();
    bool start(std::string *error);
    Heap *wrap(NativeHeap *heap);

    host::Mapping mapping_;
    NativeGuestSpace heaps_;
    std::mutex lock_;
    MappedHeap v00000000_;
    MappedHeap v40000000_;
    MappedHeap v80000000_;
    MappedHeap v90000000_;
    MappedHeap physical_;
    MappedHeap vA0000000_;
    MappedHeap vC0000000_;
    MappedHeap vE0000000_;
};

}  // namespace bf::platform::memory
