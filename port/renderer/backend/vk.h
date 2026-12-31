// The Vulkan headers and the function table of the backend core (task T-0153).
//
// The headers are the copy under the SDK's thirdparty folder of the Reborn tree
// (sdk/src-bf/thirdparty/vulkan-headers/include), the same ones Reborn's CMakeLists gives NativeXRenderer and
// DiligentCore, until T-0022 vendors them. Nothing links the Vulkan loader: the backend opens it at run time
// (vulkan-1.dll, libvulkan.so.1) and takes every function through vkGetInstanceProcAddr and vkGetDeviceProcAddr,
// so no prototype is declared (VK_NO_PROTOTYPES).
#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_win32.h>
#define BF_VK_WIN32 1
#else
#include <vulkan/vulkan_core.h>
#if __has_include(<xcb/xcb.h>)
#include <xcb/xcb.h>
#include <vulkan/vulkan_xcb.h>
#define BF_VK_XCB 1
#endif
#if __has_include(<wayland-client.h>)
#include <wayland-client.h>
#include <vulkan/vulkan_wayland.h>
#define BF_VK_WAYLAND 1
#endif
#endif

namespace bf::render::backend {

// Every Vulkan function the backend and its users call. The lists are in functions.inc. A function an older
// device or a missing extension does not have stays null; `Device::create` fails only for a missing core 1.0
// function (the `required` lists).
struct Functions {
#define BF_VK_GLOBAL(name) PFN_##name name = nullptr;
#define BF_VK_INSTANCE(name) PFN_##name name = nullptr;
#define BF_VK_INSTANCE_OPTIONAL(name) PFN_##name name = nullptr;
#define BF_VK_DEVICE(name) PFN_##name name = nullptr;
#define BF_VK_DEVICE_OPTIONAL(name) PFN_##name name = nullptr;
#define BF_VK_DEVICE_ALIAS(name, alias, minor) PFN_##name name = nullptr;
#include "functions.inc"
};

}  // namespace bf::render::backend
