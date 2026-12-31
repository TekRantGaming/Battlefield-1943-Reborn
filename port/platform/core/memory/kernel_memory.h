// The twelve memory imports of the game (task T-0035), on the GuestSpace interface. Arguments are the register
// values of the call (guest addresses for pointers); the result is what goes back in r3. README.md has the rules.
#pragma once

#include "guest_space.h"

namespace bf::platform::memory {

// ReXGlue's ToXdkProtectFlags and FromXdkProtectFlags: heap protection to X_PAGE bits and back.
u32 to_xdk_protect(u32 protect);
u32 from_xdk_protect(u32 protect_bits);

u32 nt_allocate_virtual_memory(GuestSpace &g, u32 base_addr_ptr, u32 region_size_ptr, u32 alloc_type,
                               u32 protect_bits, u32 region_type);
u32 nt_free_virtual_memory(GuestSpace &g, u32 base_addr_ptr, u32 region_size_ptr, u32 free_type, u32 region_type);
u32 nt_query_virtual_memory(GuestSpace &g, u32 base_address, u32 info_ptr, u32 region_type);
u32 mm_allocate_physical_memory_ex(GuestSpace &g, u32 flags, u32 region_size, u32 protect_bits, u32 min_addr_range,
                                   u32 max_addr_range, u32 alignment);
void mm_free_physical_memory(GuestSpace &g, u32 type, u32 base_address);
u32 mm_get_physical_address(GuestSpace &g, u32 base_address);
u32 mm_query_address_protect(GuestSpace &g, u32 base_address);
u32 ex_allocate_pool_type_with_tag(GuestSpace &g, u32 size, u32 tag, u32 zero);
u32 ex_allocate_pool(GuestSpace &g, u32 size);
void ex_free_pool(GuestSpace &g, u32 address);
void rtl_fill_memory_ulong(GuestSpace &g, u32 destination, u32 length, u32 pattern);
u32 rtl_compare_memory_ulong(GuestSpace &g, u32 source, u32 length, u32 pattern);

}  // namespace bf::platform::memory
