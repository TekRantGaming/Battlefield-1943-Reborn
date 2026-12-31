// The memory group's twelve imports (task T-0035) on the host's guest space (task T-0166). Each reads the
// registers as ReXGlue's entry does and gives r3 where ReXGlue's entry returns a value.
#include <bf/app/app_host.h>

#include "bindings.h"
#include "platform/core/memory/guest_space.h"
#include "platform/core/memory/kernel_memory.h"

namespace
{

namespace mem = bf::platform::memory;

mem::GuestSpace &space()
{
    return bf::app::AppHost::current()->guest_space();
}

} // namespace

BF_APP_IMPORT(NtAllocateVirtualMemory)
{
    ctx.r3.u64 = mem::nt_allocate_virtual_memory(space(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                                 ctx.r7.u32);
}

BF_APP_IMPORT(NtFreeVirtualMemory)
{
    ctx.r3.u64 = mem::nt_free_virtual_memory(space(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32);
}

BF_APP_IMPORT(NtQueryVirtualMemory)
{
    ctx.r3.u64 = mem::nt_query_virtual_memory(space(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

BF_APP_IMPORT(MmAllocatePhysicalMemoryEx)
{
    ctx.r3.u64 = mem::mm_allocate_physical_memory_ex(space(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32, ctx.r6.u32,
                                                     ctx.r7.u32, ctx.r8.u32);
}

BF_APP_IMPORT(MmFreePhysicalMemory)
{
    mem::mm_free_physical_memory(space(), ctx.r3.u32, ctx.r4.u32);
}

BF_APP_IMPORT(MmGetPhysicalAddress)
{
    ctx.r3.u64 = mem::mm_get_physical_address(space(), ctx.r3.u32);
}

BF_APP_IMPORT(MmQueryAddressProtect)
{
    ctx.r3.u64 = mem::mm_query_address_protect(space(), ctx.r3.u32);
}

BF_APP_IMPORT(ExAllocatePoolTypeWithTag)
{
    ctx.r3.u64 = mem::ex_allocate_pool_type_with_tag(space(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

BF_APP_IMPORT(ExAllocatePool)
{
    ctx.r3.u64 = mem::ex_allocate_pool(space(), ctx.r3.u32);
}

BF_APP_IMPORT(ExFreePool)
{
    mem::ex_free_pool(space(), ctx.r3.u32);
}

BF_APP_IMPORT(RtlFillMemoryUlong)
{
    mem::rtl_fill_memory_ulong(space(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}

BF_APP_IMPORT(RtlCompareMemoryUlong)
{
    ctx.r3.u64 = mem::rtl_compare_memory_ulong(space(), ctx.r3.u32, ctx.r4.u32, ctx.r5.u32);
}
