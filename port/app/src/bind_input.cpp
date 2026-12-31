// The XamInput imports (task T-0166). Reborn's layer answers all three and registers them by name
// (port/reborn/src/input_imports.cpp). Reborn's own code defines XamInputGetState and XamInputSetState and finds
// the layer's answer by name. Nothing defines XamInputGetCapabilities, so it is defined here and calls the
// layer's answer (docs/reborn-on-runtime.md, "What the loader has to do", point 4).
#include <bf/runtime/hook.h>

#include "bind_common.h"

extern "C" void __imp__XamInputGetCapabilities(PPCContext &ctx, std::uint8_t *base)
{
    static PPCFunc *const answer = bf::runtime::find_named_function("__imp__XamInputGetCapabilities");
    if (answer)
        answer(ctx, base);
    else
        bf::app::not_answered("XamInputGetCapabilities", ctx, 0x0000048F, ctx.r3.u32); // ERROR_DEVICE_NOT_CONNECTED
}
