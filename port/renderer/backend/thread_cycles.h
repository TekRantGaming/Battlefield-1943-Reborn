// The work of the calling thread so far, in cycles of its processor: what a call costs whatever else the PC does.
#pragma once

#include <cstdint>
#include <ctime>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace bf::render::backend {

inline uint64_t thread_cycles() {
#ifdef _WIN32
  ULONG64 cycles = 0;
  QueryThreadCycleTime(GetCurrentThread(), &cycles);
  return cycles;
#else
  timespec at{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &at);
  return (uint64_t(at.tv_sec) * 1'000'000'000 + uint64_t(at.tv_nsec)) * 3;  // as if at 3 GHz
#endif
}

}  // namespace bf::render::backend
