// The guest space of the build without ReXGlue (task T-0060). The page tables are the heaps of native_heap.cpp;
// what this file adds is the host page work of ReXGlue's BaseHeap and PhysicalHeap (src/system/xmemory.cpp of
// Reborn v0.4.8-testing) and its Memory::Initialize. Each host step takes its range with ReXGlue's arithmetic
// from the arguments of the call. README.md of this folder lists where ours differs.
#include "mapped_space.h"

#include <cstring>

namespace bf::platform::memory {

namespace {

u32 log2_of(u32 value)
{
    u32 shift = 0;
    while ((1u << shift) < value)
        shift++;
    return shift;
}

HostView view_of(u8 *membase, const NativeHeap &heap)
{
    HostView v;
    v.membase = membase;
    v.heap_base = heap.heap_base();
    v.page_size = heap.page_size();
    v.page_size_shift = log2_of(heap.page_size());
    return v;
}

// ReXGlue's ToPageAccess: write combine counts as write; write without read is no access.
host::Access to_access(u32 protect)
{
    const bool writable = (protect & kProtectWrite) || (protect & kProtectWriteCombine);
    if ((protect & kProtectRead) && !writable)
        return host::Access::ReadOnly;
    if ((protect & kProtectRead) && writable)
        return host::Access::ReadWrite;
    return host::Access::NoAccess;
}

// SDK 0.12's HostAccessFor. SDK 0.10 gave the view of all physical memory the access of its table too.
host::Access host_access(const HostView &v, u32 protect)
{
    return v.raw_physical ? host::Access::ReadWrite : to_access(protect);
}

// ReXGlue asks the host for a reserve when the type has no commit bit and is not reserve alone. The range is in
// a view already, so that fails on both hosts and the call returns false with no change. Such a call is refused
// before the page table sees it.
bool host_refuses(u32 allocation_type)
{
    return allocation_type != kAllocReserve && !(allocation_type & kAllocCommit);
}

// The host step of BaseHeap::AllocFixed: its alignment clamp, its size and its page count.
bool fixed_host(const HostView &v, u32 base_address, u32 size, u32 alignment, u32 allocation_type, u32 protect)
{
    if (allocation_type == kAllocReserve)
        return true;  // "Reserve is not needed, as we are mapped already."
    alignment = round_up(alignment, v.page_size);
    if (base_address % alignment != 0)
        alignment = v.page_size;
    size = align_up(size, alignment);
    const u32 page_count = round_up(size, v.page_size) >> v.page_size_shift;
    const u32 start_page_number = (base_address - v.heap_base) >> v.page_size_shift;
    return host::commit(v.host(start_page_number << v.page_size_shift), page_count << v.page_size_shift,
                        host_access(v, protect));
}

// The host step of BaseHeap::AllocRange, at the address the search found.
bool range_host(const HostView &v, u32 address, u32 size, u32 allocation_type, u32 protect)
{
    if (allocation_type == kAllocReserve)
        return true;
    const u32 page_count = round_up(size, v.page_size) >> v.page_size_shift;
    const u32 start_page_number = (address - v.heap_base) >> v.page_size_shift;
    return host::commit(v.host(start_page_number << v.page_size_shift), page_count << v.page_size_shift,
                        host_access(v, protect));
}

// The host step of BaseHeap::Protect, for guest pages at least as large as host pages.
bool protect_host(const HostView &v, u32 address, u32 size, u32 protect)
{
    if (v.raw_physical)
        return true;
    const u32 start_page_number = (address - v.heap_base) >> v.page_size_shift;
    const u32 end_page_number =
        static_cast<u32>((static_cast<std::uint64_t>(address) + size - 1 - v.heap_base) >> v.page_size_shift);
    const u32 page_count = end_page_number - start_page_number + 1;
    return host::protect(v.host(start_page_number << v.page_size_shift), page_count << v.page_size_shift,
                         to_access(protect));
}

}  // namespace

void MappedHeap::attach(const HostView &own, const HostView *parent)
{
    own_ = own;
    has_parent_ = parent != nullptr;
    if (parent)
        parent_ = *parent;
}

bool MappedHeap::host_after_alloc(u32 size, u32 alignment, u32 allocation_type, u32 protect, u32 address)
{
    const u32 page = heap_->page_size();
    if (!is_physical())
        return range_host(own_, address, round_up(size, page), allocation_type, protect);
    // PhysicalHeap::Alloc: the parent's AllocRange, then BaseHeap::AllocFixed with the alignment asked.
    size = round_up(size, page);
    alignment = round_up(alignment, page);
    return range_host(parent_, heap_->physical_address_of(address), size, allocation_type, protect) &&
           fixed_host(own_, address, size, alignment, allocation_type, protect);
}

bool MappedHeap::host_after_alloc_range(u32 size, u32 alignment, u32 allocation_type, u32 protect, u32 address)
{
    (void)alignment;  // the host step does not use it
    const u32 page = heap_->page_size();
    if (!is_physical())
        return range_host(own_, address, size, allocation_type, protect);
    // PhysicalHeap::AllocRange: the parent's AllocRange, then BaseHeap::AllocFixed with the page as alignment.
    size = round_up(size, page);
    return range_host(parent_, heap_->physical_address_of(address), size, allocation_type, protect) &&
           fixed_host(own_, address, size, page, allocation_type, protect);
}

bool MappedHeap::host_after_alloc_fixed(u32 base_address, u32 size, u32 alignment, u32 allocation_type,
                                        u32 protect)
{
    const u32 page = heap_->page_size();
    if (!is_physical())
        return fixed_host(own_, base_address, size, alignment, allocation_type, protect);
    // PhysicalHeap::AllocFixed: the parent's AllocFixed, then BaseHeap::AllocFixed with the page as alignment.
    size = round_up(size, page);
    alignment = round_up(alignment, page);
    return fixed_host(parent_, heap_->physical_address_of(base_address), size, alignment, allocation_type,
                      protect) &&
           fixed_host(own_, base_address, size, page, allocation_type, protect);
}

bool MappedHeap::host_after_protect(u32 address, u32 size, u32 protect)
{
    // PhysicalHeap::Protect: the parent's Protect, then BaseHeap::Protect.
    if (is_physical() && !protect_host(parent_, heap_->physical_address_of(address), size, protect))
        return false;
    return protect_host(own_, address, size, protect);
}

bool MappedHeap::alloc(u32 size, u32 alignment, u32 allocation_type, u32 protect, bool top_down, u32 *out_address)
{
    std::lock_guard<std::mutex> lock(space_->heap_lock());
    *out_address = 0;
    if (host_refuses(allocation_type))
        return false;
    if (!heap_->alloc(size, alignment, allocation_type, protect, top_down, out_address))
        return false;
    if (!host_after_alloc(size, alignment, allocation_type, protect, *out_address)) {
        // The host is out of memory. ReXGlue fails before its table changes: the new region is taken back.
        heap_->release(*out_address, nullptr);
        *out_address = 0;
        return false;
    }
    return true;
}

bool MappedHeap::alloc_fixed(u32 base_address, u32 size, u32 alignment, u32 allocation_type, u32 protect)
{
    std::lock_guard<std::mutex> lock(space_->heap_lock());
    if (host_refuses(allocation_type))
        return false;
    if (!heap_->alloc_fixed(base_address, size, alignment, allocation_type, protect))
        return false;
    // A failure here leaves the table changed, where ReXGlue's is not (README.md).
    return host_after_alloc_fixed(base_address, size, alignment, allocation_type, protect);
}

bool MappedHeap::alloc_range(u32 low_address, u32 high_address, u32 size, u32 alignment, u32 allocation_type,
                             u32 protect, bool top_down, u32 *out_address)
{
    std::lock_guard<std::mutex> lock(space_->heap_lock());
    *out_address = 0;
    if (host_refuses(allocation_type))
        return false;
    if (!heap_->alloc_range(low_address, high_address, size, alignment, allocation_type, protect, top_down,
                            out_address))
        return false;
    if (!host_after_alloc_range(size, alignment, allocation_type, protect, *out_address)) {
        heap_->release(*out_address, nullptr);
        *out_address = 0;
        return false;
    }
    return true;
}

// ReXGlue does not decommit host pages ("mapped memory cannot be decommitted"), and with protect_on_release off,
// its default and Reborn's, a release leaves them as they are. Guest pages of 4 KB and more need no host change.
bool MappedHeap::decommit(u32 address, u32 size)
{
    std::lock_guard<std::mutex> lock(space_->heap_lock());
    return heap_->decommit(address, size);
}

bool MappedHeap::release(u32 base_address, u32 *out_region_size)
{
    std::lock_guard<std::mutex> lock(space_->heap_lock());
    return heap_->release(base_address, out_region_size);
}

bool MappedHeap::release_range(u32 address, u32 size, u32 *out_address, u32 *out_size)
{
    std::lock_guard<std::mutex> lock(space_->heap_lock());
    return heap_->release_range(address, size, out_address, out_size);
}

bool MappedHeap::protect(u32 address, u32 size, u32 protect)
{
    std::lock_guard<std::mutex> lock(space_->heap_lock());
    if (!heap_->protect(address, size, protect))
        return false;
    return host_after_protect(address, size, protect);
}

bool MappedHeap::query_region_info(u32 base_address, RegionInfo *out_info)
{
    std::lock_guard<std::mutex> lock(space_->heap_lock());
    return heap_->query_region_info(base_address, out_info);
}

bool MappedHeap::range_readable(u32 low_address, u32 high_address)
{
    std::lock_guard<std::mutex> lock(space_->heap_lock());
    return heap_->range_readable(low_address, high_address);
}

bool MappedHeap::query_protect(u32 address, u32 *out_protect)
{
    std::lock_guard<std::mutex> lock(space_->heap_lock());
    return heap_->query_protect(address, out_protect);
}

MappedGuestSpace::MappedGuestSpace()
    : v00000000_(this, heaps_.lookup_native(0x00000000)), v40000000_(this, heaps_.lookup_native(0x40000000)),
      v80000000_(this, heaps_.lookup_native(0x80000000)), v90000000_(this, heaps_.lookup_native(0x90000000)),
      physical_(this, &heaps_.physical_heap()), vA0000000_(this, heaps_.lookup_native(0xA0000000)),
      vC0000000_(this, heaps_.lookup_native(0xC0000000)), vE0000000_(this, heaps_.lookup_native(0xE0000000))
{
}

std::unique_ptr<MappedGuestSpace> MappedGuestSpace::create(std::string *error)
{
    std::unique_ptr<MappedGuestSpace> space(new MappedGuestSpace());
    if (!space->start(error))
        return nullptr;
    return space;
}

bool MappedGuestSpace::start(std::string *error)
{
    // Every heap's page is 4 KB or more, so with 4 KB host pages ReXGlue's SyncHostPageAccess does nothing and
    // each guest page has host pages of its own. Larger host pages are not supported.
    if (host::page_size() != 0x1000) {
        if (error)
            *error = "the guest space needs host pages of 4 KB, this host has " + std::to_string(host::page_size());
        return false;
    }
    if (!mapping_.open(error))
        return false;

    u8 *const vbase = mapping_.virtual_base();
    HostView physical_view = view_of(mapping_.physical_base(), heaps_.physical_heap());
    physical_view.raw_physical = true;
    v00000000_.attach(view_of(vbase, *v00000000_.native()), nullptr);
    v40000000_.attach(view_of(vbase, *v40000000_.native()), nullptr);
    v80000000_.attach(view_of(vbase, *v80000000_.native()), nullptr);
    v90000000_.attach(view_of(vbase, *v90000000_.native()), nullptr);
    physical_.attach(physical_view, nullptr);
    vA0000000_.attach(view_of(vbase, *vA0000000_.native()), &physical_view);
    vC0000000_.attach(view_of(vbase, *vC0000000_.native()), &physical_view);
    vE0000000_.attach(view_of(vbase, *vE0000000_.native()), &physical_view);

    // NativeGuestSpace made the page table side of Memory::Initialize. Its host side, in the same order.
    std::lock_guard<std::mutex> lock(lock_);
    bool ok = true;
    // The zero page, without access (protect_zero, on by default and in Reborn).
    ok &= v00000000_.host_after_alloc_fixed(0x00000000, 0x10000, 0x10000, kAllocReserve | kAllocCommit,
                                            kProtectNoAccess);
    // The top 64 KB of physical memory, reserved only: no host step.
    ok &= physical_.host_after_alloc_fixed(0x1FFF0000, 0x10000, 0x10000, kAllocReserve, kProtectNoAccess);
    // The GPU writeback range.
    ok &= vC0000000_.host_after_alloc_fixed(0xC0000000, 0x01000000, 32, kAllocReserve | kAllocCommit,
                                            kProtectRead | kProtectWrite);
    // All of physical memory committed for reads and writes, as ReXGlue does for its GPU.
    ok &= host::commit(physical_view.host(0), heaps_.physical_heap().heap_size(), host::Access::ReadWrite);
    // The registers of the GPU and of the sound decoder: the game's code asks the device bus for them, so nothing may
    // reach the memory behind them (SDK 0.12's ReserveMMIOBlocks). A stray access is a fault at its address.
    for (const u32 block : {0x7FC80000u, 0x7FEA0000u})
        ok &= host::commit(vbase + block, 0x10000, host::Access::NoAccess);
    // The 0x340000 bytes of vA0000000 are reserved only: no host step.
    // The committed range at the start of the xex heap, and its constant.
    RegionInfo xex = {};
    const bool xex_found = heaps_.lookup_native(0x80000000)->query_region_info(0x80000000, &xex) &&
                           (xex.state & kAllocCommit) && xex.allocation_size == 0x40000;
    ok &= xex_found;
    if (xex_found)
        ok &= v80000000_.host_after_alloc(0x40000, 4 * 1024, kAllocCommit, kProtectRead | kProtectWrite, 0x80000000);
    if (!ok) {
        if (error)
            *error = "the host refused a startup allocation of the guest space";
        return false;
    }
    write_u32(0x80000000 + 0x1C, 0x2A6E3F38);
    return true;
}

Heap *MappedGuestSpace::wrap(NativeHeap *heap)
{
    MappedHeap *all[] = {&v00000000_, &v40000000_, &v80000000_, &v90000000_,
                         &physical_,  &vA0000000_, &vC0000000_, &vE0000000_};
    for (MappedHeap *h : all) {
        if (h->native() == heap)
            return h;
    }
    return nullptr;
}

u32 MappedGuestSpace::system_heap_alloc(u32 size, u32 alignment)
{
    u32 address = 0;
    {
        std::lock_guard<std::mutex> lock(lock_);
        // Memory::SystemHeapAlloc with its default flags: the system heap of v00000000.
        NativeHeap *heap = v00000000_.native();
        if (!heap->alloc_system_heap(size, alignment, kAllocReserve | kAllocCommit, kProtectRead | kProtectWrite,
                                     false, &address))
            return 0;
        // BaseHeap::AllocSystemHeap rounds the size up to the page before its AllocRange.
        if (!v00000000_.host_after_alloc_range(round_up(size, heap->page_size()), alignment,
                                               kAllocReserve | kAllocCommit, kProtectRead | kProtectWrite,
                                               address)) {
            heap->release(address, nullptr);
            return 0;
        }
    }
    zero(address, size);
    return address;
}

void MappedGuestSpace::system_heap_free(u32 address)
{
    if (!address)
        return;
    // ReXGlue does not check for an address with no heap; NativeGuestSpace does, and so do we.
    if (Heap *heap = lookup_heap(address))
        heap->release(address, nullptr);
}

u8 *MappedGuestSpace::translate_virtual(u32 address) const
{
    return virtual_base() + address;
}

u32 MappedGuestSpace::host_to_guest_virtual(const void *host_address) const
{
    return static_cast<u32>(static_cast<const u8 *>(host_address) - virtual_base());
}

u32 MappedGuestSpace::read_u32(u32 address)
{
    u8 raw[4];
    std::memcpy(raw, translate_virtual(address), 4);
    return (u32(raw[0]) << 24) | (u32(raw[1]) << 16) | (u32(raw[2]) << 8) | u32(raw[3]);
}

void MappedGuestSpace::write_u32(u32 address, u32 value)
{
    const u8 raw[4] = {static_cast<u8>(value >> 24), static_cast<u8>(value >> 16), static_cast<u8>(value >> 8),
                       static_cast<u8>(value)};
    std::memcpy(translate_virtual(address), raw, 4);
}

void MappedGuestSpace::zero(u32 address, u32 size)
{
    std::memset(translate_virtual(address), 0, size);
}

}  // namespace bf::platform::memory
