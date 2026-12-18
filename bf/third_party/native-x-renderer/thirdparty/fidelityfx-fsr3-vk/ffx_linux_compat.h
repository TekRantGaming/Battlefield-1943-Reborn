// The few Microsoft C library names FidelityFX SDK 1.1.4's FSR 3.1 upscaler and Vulkan backend use, for builds
// outside MSVC (NativeXRenderer's Linux build). Force included (-include) into those sources only.
#pragma once
// Vulkan through volk (VK_NO_PROTOTYPES): the functions called by name are volk's pointers, loaded by DiligentCore.
#if defined(VK_NO_PROTOTYPES) && defined(__cplusplus)
#include <volk.h>
#endif
#ifndef _WIN32
#include <cstddef>
#include <cstring>
#include <cwchar>
#ifndef _countof
template <typename T, size_t N> char (&ffx_countof_helper(T (&)[N]))[N];
#define _countof(a) (sizeof(ffx_countof_helper(a)))
#endif
// Copies at most size - 1 characters and always ends the result (MSVC's behaviour on success).
inline int wcscpy_s(wchar_t* dst, size_t size, const wchar_t* src)
{
    if (!dst || size == 0) return 22;
    if (!src) { dst[0] = 0; return 22; }
    size_t n = wcslen(src);
    if (n >= size) n = size - 1;
    wmemcpy(dst, src, n);
    dst[n] = 0;
    return 0;
}
template <size_t N> inline int wcscpy_s(wchar_t (&dst)[N], const wchar_t* src) { return wcscpy_s(dst, N, src); }
inline int strcpy_s(char* dst, size_t size, const char* src)
{
    if (!dst || size == 0) return 22;
    if (!src) { dst[0] = 0; return 22; }
    size_t n = strlen(src);
    if (n >= size) n = size - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
    return 0;
}
template <size_t N> inline int strcpy_s(char (&dst)[N], const char* src) { return strcpy_s(dst, N, src); }
#endif
#ifndef _WIN32
#include <cmath>
#include <codecvt>
#include <locale>
#include <string>
#ifndef FFX_UNUSED
#define FFX_UNUSED(x) ((void)(x))
#endif
#endif
#ifndef _WIN32
#include <cstdio>
#define sprintf_s snprintf
#endif
