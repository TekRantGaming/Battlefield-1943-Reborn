// A name for the calling thread, as Windows' own tools, Reborn's health line and scripts/r2d/cost.py show it. Threads
// that do the same work carry the same name. Linux keeps the first 15 letters.
#pragma once

#if defined(_WIN32)
// As windows.h declares them, without its macros.
extern "C" __declspec(dllimport) long __stdcall SetThreadDescription(void* thread, const wchar_t* name);
extern "C" __declspec(dllimport) void* __stdcall GetCurrentThread();
#elif defined(__linux__)
#include <pthread.h>
#endif

namespace bf {

inline void name_this_thread(const char* name) {
#if defined(_WIN32)
  wchar_t wide[64];
  int length = 0;
  for (; name[length] && length < 63; ++length) wide[length] = wchar_t(static_cast<unsigned char>(name[length]));
  wide[length] = 0;
  SetThreadDescription(GetCurrentThread(), wide);
#elif defined(__linux__)
  char part[16];
  int length = 0;
  for (; name[length] && length < 15; ++length) part[length] = name[length];
  part[length] = 0;
  pthread_setname_np(pthread_self(), part);
#else
  (void)name;
#endif
}

}  // namespace bf
