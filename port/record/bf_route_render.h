// The client route of Level 3 (task T-0137, docs/verify/levels.md): what the renderer is given each frame.
// route.py includes this header in the route build's copy of Reborn's native_x_renderer_bf1943.cpp, after the
// renderer's own hooks.h and before the list of hooks. It makes each hook of an XDK Direct3D entry point tell
// bf_route.cpp of the call first, then do what the renderer's own hook does. No other file changes.
#pragma once

// kind: 1 a draw from buffers, 4 a draw from the caller's memory (DrawVerticesUP), 2 a clear, 3 a viewport, 5 a
// Present (the end of a frame), 0 any other entry point. call: the renderer's number of the call.
void bf_route_render(int kind, int call, PPCContext &ctx, uint8_t *base);

namespace bf_route_hook {

constexpr int kind(native_x_renderer::Call call)
{
    using native_x_renderer::Call;
    if (call == Call::kDrawIndexedVertices || call == Call::kDrawVertices)
        return 1;
    if (call == Call::kDrawVerticesUP)
        return 4;
    if (call == Call::kClearF)
        return 2;
    if (call == Call::kSetViewport)
        return 3;
    if (call == Call::kPresent)
        return 5;
    return 0;
}

} // namespace bf_route_hook

#undef NATIVE_X_RENDERER_HOOK
#define NATIVE_X_RENDERER_HOOK(address, call)                                                                     \
    REX_EXTERN(__imp__sub_##address);                                                                             \
    REX_HOOK_RAW(sub_##address)                                                                                   \
    {                                                                                                             \
        ::bf_route_render(::bf_route_hook::kind(::native_x_renderer::Call::k##call),                              \
                          int(::native_x_renderer::Call::k##call), ctx, base);                                    \
        if (!::native_x_renderer::detail::g_hooks_active) [[likely]] {                                            \
            __imp__sub_##address(ctx, base);                                                                      \
            return;                                                                                               \
        }                                                                                                         \
        ::native_x_renderer::detail::Enter(::native_x_renderer::Call::k##call, ctx, base);                        \
        __imp__sub_##address(ctx, base);                                                                          \
        ::native_x_renderer::detail::Leave(::native_x_renderer::Call::k##call, ctx, base);                        \
    }
