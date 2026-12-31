// In the place of NativeXRenderer's hooks.h, for Reborn's native_x_renderer_bf1943.cpp and its list of the game's D3D
// entry points. NativeXRenderer hooks each of them; our layer takes the game's D3D calls in port/app (bind_render), so
// here a line of the list makes nothing.
#pragma once
#include <native_x_renderer/native_x_renderer.h>
#define NATIVE_X_RENDERER_HOOK(address, call)
