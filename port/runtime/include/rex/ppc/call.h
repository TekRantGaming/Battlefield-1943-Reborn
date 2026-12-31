// An include name of the generated code and of the hooks, on our runtime. No SDK header is behind it.
#pragma once

#include "../../bf/runtime/calls.h"
#include "context.h"

// What the macros of the generated header call. They are here and not in recompiled_code.h, whose name port/reborn
// answers itself for Reborn's code.
namespace rex::ppc
{

inline PPCFunc *ResolveFunction(u32 target)
{
    return bf::runtime::ResolveIndirectFunction(target);
}
inline std::jmp_buf &GetJumpBuffer(u32 address)
{
    return bf::runtime::jump_buffer(address);
}
[[noreturn]] inline void LongJump(u32 address, int value)
{
    bf::runtime::long_jump(address, value);
}
inline void Trap(PPCContext &ctx, u8 *base, u16 kind)
{
    bf::runtime::trap(ctx, base, kind);
}
[[noreturn]] inline void UnimplementedInstruction(const char *name)
{
    bf::runtime::unknown_instruction(name);
}

} // namespace rex::ppc

// The guest's tail calls: a chain of them must not grow the host's stack.
#define REX_MUSTTAIL [[clang::musttail]]
