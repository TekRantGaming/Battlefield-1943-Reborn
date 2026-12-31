// What a test program says when it falls: the kind of the fault, the stack of the thread by function, file and line (its .pdb
// lies beside it), and a small dump beside the program, card_bench-<process>.dmp, with every thread's stack. Windows noted
// nothing at all when the bench fell once in some 400 starts (26 Dec 2026). Under Linux the shell keeps a core.
#pragma once

#if defined(_WIN32)
#include <windows.h>

#include <dbghelp.h>

#include <cstdio>
#include <string>

namespace bf::bench {

inline LONG WINAPI tell_fall(EXCEPTION_POINTERS* what) {
  const HANDLE self = GetCurrentProcess(), thread = GetCurrentThread();
  const EXCEPTION_RECORD& fault = *what->ExceptionRecord;
  const bool at_address = fault.ExceptionCode == EXCEPTION_ACCESS_VIOLATION && fault.NumberParameters > 1;
  std::printf("FELL: %08lX at %p, thread %lu%s", fault.ExceptionCode, fault.ExceptionAddress, GetCurrentThreadId(),
              at_address ? "" : "\n");
  if (at_address)
    std::printf(", it %s %p\n", fault.ExceptionInformation[0] == 1 ? "wrote" : fault.ExceptionInformation[0] ? "ran" : "read",
                reinterpret_cast<void*>(fault.ExceptionInformation[1]));
  const HMODULE help = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!help) return EXCEPTION_EXECUTE_HANDLER;
#define BF_HELP(name) const auto name##_ = reinterpret_cast<decltype(&name)>(reinterpret_cast<void*>(GetProcAddress(help, #name)))
  BF_HELP(MiniDumpWriteDump);
  BF_HELP(SymInitialize);
  BF_HELP(SymSetOptions);
  BF_HELP(SymFromAddr);
  BF_HELP(SymGetLineFromAddr64);
  BF_HELP(StackWalk64);
  BF_HELP(SymFunctionTableAccess64);
  BF_HELP(SymGetModuleBase64);
#undef BF_HELP
  wchar_t program[MAX_PATH]{};
  GetModuleFileNameW(nullptr, program, MAX_PATH);
  std::wstring dump(program);
  dump = dump.substr(0, dump.rfind(L'.')) + L"-" + std::to_wstring(GetCurrentProcessId()) + L".dmp";
  // The dump first: what comes after it may fall itself.
  const HANDLE file = CreateFileW(dump.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
  if (file != INVALID_HANDLE_VALUE) {
    MINIDUMP_EXCEPTION_INFORMATION one{GetCurrentThreadId(), what, FALSE};
    const auto kind = MINIDUMP_TYPE(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo);
    const BOOL written = MiniDumpWriteDump_ && MiniDumpWriteDump_(self, GetCurrentProcessId(), file, kind, &one, nullptr, nullptr);
    CloseHandle(file);
    std::printf("  %s: %ls\n", written ? "a dump" : "no dump", dump.c_str());
  }
  if (!SymInitialize_ || !SymSetOptions_ || !SymFromAddr_ || !SymGetLineFromAddr64_ || !StackWalk64_) return EXCEPTION_EXECUTE_HANDLER;
  SymSetOptions_(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_FAIL_CRITICAL_ERRORS);
  SymInitialize_(self, nullptr, TRUE);
  CONTEXT context = *what->ContextRecord;
  STACKFRAME64 frame{};
  frame.AddrPC = {context.Rip, 0, AddrModeFlat};
  frame.AddrFrame = {context.Rbp, 0, AddrModeFlat};
  frame.AddrStack = {context.Rsp, 0, AddrModeFlat};
  for (int i = 0; i < 40; ++i) {
    if (!StackWalk64_(IMAGE_FILE_MACHINE_AMD64, self, thread, &frame, &context, nullptr, SymFunctionTableAccess64_, SymGetModuleBase64_,
                      nullptr) || !frame.AddrPC.Offset)
      break;
    const DWORD64 at = frame.AddrPC.Offset;
    HMODULE in = nullptr;
    wchar_t module[MAX_PATH] = L"?";
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(at), &in))
      GetModuleFileNameW(in, module, MAX_PATH);
    const std::wstring name(module);
    std::printf("  %ls + 0x%llx", name.substr(name.rfind(L'\\') + 1).c_str(), (unsigned long long)(at - reinterpret_cast<DWORD64>(in)));
    alignas(SYMBOL_INFO) char room[sizeof(SYMBOL_INFO) + 1000]{};
    SYMBOL_INFO& symbol = *reinterpret_cast<SYMBOL_INFO*>(room);
    symbol.SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol.MaxNameLen = 999;
    DWORD64 into = 0;
    if (SymFromAddr_(self, at, &into, &symbol)) std::printf("  %s + 0x%llx", symbol.Name, (unsigned long long)into);
    IMAGEHLP_LINE64 line{};
    line.SizeOfStruct = sizeof(line);
    DWORD column = 0;
    // A place on the stack is where the call comes back to, so the line is that of the byte before it.
    if (SymGetLineFromAddr64_(self, i ? at - 1 : at, &column, &line)) std::printf("  %s:%lu", line.FileName, line.LineNumber);
    std::printf("\n");
  }
  return EXCEPTION_EXECUTE_HANDLER;  // the program ends with the fault as its exit code
}

// `on_purpose`: BF_BENCH_FALLS=1, to see that this works.
inline void tell_falls(bool on_purpose) {
  SetUnhandledExceptionFilter(tell_fall);
  if (on_purpose) *reinterpret_cast<volatile int*>(8) = 1;
}

}  // namespace bf::bench
#else
namespace bf::bench {
inline void tell_falls(bool) {}
}  // namespace bf::bench
#endif
