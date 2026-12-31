// Read before each source of FSR 3.1 that our build for Linux compiles, and by no other file (README.md): the names of
// Microsoft's C library that AMD's code uses, the standard headers that Microsoft's compiler brings by itself, and the few
// Vulkan functions that it calls by their names. Our program links no Vulkan library: ../../renderer/features/temporal/
// fsr_source.cpp has the pointers. From NativeXRenderer (ffx_linux_compat.h, MIT, Copyright (c) 2026 Gustavo Garcia).
#pragma once
#include <vulkan/vulkan.h>

#include <bit>
#include <cmath>
#include <codecvt>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <locale>
#include <string>

#if !defined(_WIN32)  // (a test may build it on Windows too)
#define FFX_UNUSED(x) ((void)(x))
#define sprintf_s snprintf

template <typename T, size_t N>
char (&ffx_countof_helper(T (&)[N]))[N];
#define _countof(a) (sizeof(ffx_countof_helper(a)))

// Copies at most size - 1 characters and always ends the text.
inline int wcscpy_s(wchar_t* to, size_t size, const wchar_t* from) {
  if (!to || !size) return 22;
  size_t n = from ? wcslen(from) : 0;
  if (n >= size) n = size - 1;
  if (n) wmemcpy(to, from, n);
  to[n] = 0;
  return from ? 0 : 22;
}
template <size_t N>
int wcscpy_s(wchar_t (&to)[N], const wchar_t* from) {
  return wcscpy_s(to, N, from);
}
inline int strcpy_s(char* to, size_t size, const char* from) {
  if (!to || !size) return 22;
  size_t n = from ? strlen(from) : 0;
  if (n >= size) n = size - 1;
  if (n) memcpy(to, from, n);
  to[n] = 0;
  return from ? 0 : 22;
}
template <size_t N>
int strcpy_s(char (&to)[N], const char* from) {
  return strcpy_s(to, N, from);
}

#endif

#define BF_FFX_VULKAN(X)                                                                                       \
  X(vkGetDeviceProcAddr) X(vkCreateBuffer) X(vkEnumerateDeviceExtensionProperties) X(vkGetPhysicalDeviceFeatures) \
  X(vkGetPhysicalDeviceFeatures2) X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceProperties)         \
  X(vkGetPhysicalDeviceProperties2)
#define BF_FFX_DECLARE(name) extern PFN_##name name;
BF_FFX_VULKAN(BF_FFX_DECLARE)
#undef BF_FFX_DECLARE
