// The threads of this program.
//
// CreateToolhelp32Snapshot tells them too, with every other thread of the PC: 80 ms of a processor on a PC with 10,000
// threads, and on a full PC, or one with few processors, the game stood still for 30 to 70 ms meanwhile
// (docs/r2d/platform.md, "Few cores"). Windows is asked for this program's alone here, which takes 0.02 ms.
#pragma once

#if defined(_WIN32)

#include <windows.h>

#include <tlhelp32.h>

namespace bf {

// Calls take(HANDLE thread, DWORD id) for each one, the calling thread too. The handle has `access` and is take's to
// close. `of_all`: by the list of the whole PC, for a test.
template <typename Take>
void each_own_thread(DWORD access, Take take, bool of_all = false) {
  access |= THREAD_QUERY_LIMITED_INFORMATION;  // GetThreadId
  using Next = LONG(NTAPI*)(HANDLE process, HANDLE thread, ACCESS_MASK access, ULONG attributes, ULONG flags, PHANDLE next);
  static const auto next = reinterpret_cast<Next>(
      reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtGetNextThread")));
  const auto give = [&](HANDLE thread) {
    DWORD code = 0;
    // One that has ended stays in Windows' list as long as somebody has a handle of it.
    if (GetExitCodeThread(thread, &code) && code != STILL_ACTIVE) CloseHandle(thread);
    else take(thread, GetThreadId(thread));
  };
  HANDLE last = nullptr, one = nullptr;
  while (next && !of_all && next(GetCurrentProcess(), last, access, 0, 0, &one) >= 0) {
    if (last) give(last);  // not before: it says where the next one is
    last = one;
  }
  if (last) return give(last);
  // A Wine before 7 has no such call.
  const HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
  if (all == INVALID_HANDLE_VALUE) return;
  THREADENTRY32 entry{};
  entry.dwSize = sizeof(entry);
  for (BOOL more = Thread32First(all, &entry); more; more = Thread32Next(all, &entry)) {
    if (entry.th32OwnerProcessID != GetCurrentProcessId()) continue;
    if (const HANDLE thread = OpenThread(access, FALSE, entry.th32ThreadID)) take(thread, entry.th32ThreadID);
  }
  CloseHandle(all);
}

}  // namespace bf

#endif
