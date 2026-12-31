// A test program has no window. While other programs have theirs in front, Windows gives such a program next to nothing
// of the card, unless it asks for its full speed: beside two games the renderer's track saw 2.5 frames a second
// without this call and 108 with it. Every time of the card that was measured beside a game needs it.
#pragma once

#ifdef _WIN32
#include <windows.h>
#undef near
#undef far
#endif

namespace bf::render::weather::test {

inline void ask_for_full_power() {
#ifdef _WIN32
  struct {
    ULONG version = 1, control = 5, state = 0;  // the speed and the timer: ours to set, and neither is held back
  } state;
  using Set = BOOL(WINAPI*)(HANDLE, int, void*, DWORD);
  const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
  if (const auto set = reinterpret_cast<Set>(reinterpret_cast<void*>(GetProcAddress(kernel, "SetProcessInformation"))))
    set(GetCurrentProcess(), 4, &state, sizeof(state));  // ProcessPowerThrottling
#endif
}

}  // namespace bf::render::weather::test
