// What a recompiled function is, and the fallback of a call through a pointer.
#pragma once

#include "host.h"
#include "platform.h"

using PPCFunc = bf::runtime::GuestFunction;

// The generated tables fill it in order: the guest address, then the host function. SDK 0.12 names the guest
// address `address`, and Reborn 0.4.8.7 reads that name; the runtime reads `guest`. Both are one field.
struct PPCFuncMapping
{
    union
    {
        std::size_t guest;
        std::size_t address;
    };
    PPCFunc *host;
};
static_assert(sizeof(PPCFuncMapping) == sizeof(std::size_t) + sizeof(PPCFunc *), "two fields, as both SDKs have them");

namespace bf::runtime
{

// The generated code asks this when the target is out of range or its table slot is empty.
PPCFunc *ResolveIndirectFunction(u32 target);

} // namespace bf::runtime

#define REX_JOIN(x, y) x##y
#define REX_XSTRINGIFY(x) #x
#define REX_STRINGIFY(x) REX_XSTRINGIFY(x)
// The bare signature. The place that declares gives the linkage.
#define REX_FUNC(x) void x([[maybe_unused]] PPCContext &__restrict ctx, u8 *base)
#define REX_EXTERN(x) extern "C" REX_FUNC(x)
