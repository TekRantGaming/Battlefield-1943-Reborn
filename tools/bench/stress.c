// Low-end gate helper (tools/bench/lowend_gate.py, perf-04861): slows the processors a test game runs on towards an
// older PC's per thread speed. One thread on each processor of the mask given (the SMT siblings of the game's cores):
// integer work plus a random walk over its own buffer, so the game's threads share their cores and most of the L3.
// stress.exe <hex mask> <MB per thread> <seconds>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
static size_t g_words;
static volatile LONG g_stop = 0;
static DWORD WINAPI Work(LPVOID p) {
  uint32_t* buf = (uint32_t*)VirtualAlloc(NULL, g_words * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
  if (!buf) return 1;
  uint64_t x = (uint64_t)(uintptr_t)p * 2654435761u + 1;
  for (size_t i = 0; i < g_words; ++i) buf[i] = (uint32_t)i;
  for (size_t i = g_words - 1; i > 0; --i) {  // one random cycle (Sattolo) for a dependent pointer chase
    x ^= x << 13, x ^= x >> 7, x ^= x << 17;
    size_t j = (size_t)(x % i);
    uint32_t t = buf[i]; buf[i] = buf[j]; buf[j] = t;
  }
  uint32_t at = 0;
  uint64_t acc = 1;
  while (!g_stop) {
    for (int k = 0; k < 4096; ++k) {
      at = buf[at];
      acc = acc * 6364136223846793005ull + at;
      acc ^= acc >> 29;
    }
  }
  return (DWORD)acc;
}
int main(int argc, char** argv) {
  if (argc < 4) { fprintf(stderr, "stress <hex mask> <MB per thread> <seconds>\n"); return 2; }
  unsigned long long mask = strtoull(argv[1], NULL, 16);
  g_words = (size_t)atoi(argv[2]) * 1024 * 1024 / 4;
  int seconds = atoi(argv[3]);
  HANDLE th[64]; int n = 0;
  for (int cpu = 0; cpu < 64; ++cpu) {
    if (!(mask >> cpu & 1)) continue;
    th[n] = CreateThread(NULL, 0, Work, (LPVOID)(uintptr_t)(cpu + 1), CREATE_SUSPENDED, NULL);
    SetThreadAffinityMask(th[n], 1ull << cpu);
    ResumeThread(th[n]);
    ++n;
  }
  printf("stress: %d threads, %s MB each, %d s\n", n, argv[2], seconds);
  fflush(stdout);
  Sleep((DWORD)seconds * 1000);
  g_stop = 1;
  WaitForMultipleObjects(n, th, TRUE, 5000);
  return 0;
}
