// An include name of the generated code and of the hooks, on our runtime. No SDK header is behind it.
#pragma once

#include <span>

#include "../bf/runtime/function.h"

namespace rex
{

namespace system
{
class KernelState;
}

using RegisterModulesFunc = void (*)(system::KernelState *);
using RecompiledCodeFunc = std::span<const u8> (*)();

struct PPCCodegenFlags
{
    bool skip_lr = false;
    bool ctr_as_local = false;
    bool xer_as_local = false;
    bool reserved_as_local = false;
    bool skip_msr = false;
    bool cr_as_local = false;
    bool non_argument_as_local = false;
    bool non_volatile_as_local = false;
};

// Which arguments a function reads. SDK 0.12's generator lists them for the logs of its kernel.
struct PPCCallUsage
{
    u32 address;
    ::u8 gpr_mask;
    u16 fpr_mask;
};

// Defined by the generated init file. The name is part of its link name. It has the fields of SDK 0.10's generator and
// of SDK 0.12's (which calls the type rex::ppc::PPCImage), so the rest of the program is the same with either.
struct PPCImageInfo
{
    u32 code_base;
    u32 code_size;
    u32 image_base;
    u32 image_size;
    u32 function_table_base = 0; // 0: right after the image, where SDK 0.12 has it too
    const PPCFuncMapping *func_mappings;
    union
    {
        bool rexcrt_heap = false;
        bool shim_heap; // SDK 0.12's name
    };
    RegisterModulesFunc register_modules = nullptr;
    PPCCodegenFlags codegen_flags{};
    RecompiledCodeFunc recompiled_code = nullptr;
    const PPCCallUsage *call_usage = nullptr;
};

} // namespace rex
