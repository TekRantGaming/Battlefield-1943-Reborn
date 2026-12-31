# Platform core, system group (task T-0173)

Native answers for the 46 imports of the title that no other group of the platform answers. Each answer is ReXGlue's, read in the SDK copy (`local/reborn/sdk/src-bf/src/kernel/xboxkrnl`,
read only, nothing copied), oddities included. No ReXGlue here. Every entry was read again beside SDK 0.12
(`local/reborn-0814`) on 23 December 2026 and answers as it does; the lines in the table are SDK 0.10's.

## Files

| File | What |
|---|---|
| `system_core.h`, `system_core.cpp` | The answers on guest memory in the Xbox byte order. |
| `app_binding.cpp` | Each answer as `bf_app_imp_<Name>` for the build with no ReXGlue (task T-0166's rule). |
| `dos_error_table.inc`, `tools/dos_errors.py` | The table of RtlNtStatusToDosError and its check against Windows. |
| `host_includes.txt` | The include roots of `app_binding.cpp` for the host compile check, the same as `port/app`'s. |
| `tests/system_tests.cpp`, `tests/run.py` | Host tests without the game, Windows and Linux. |

## Wiring

`port/app/build/app_build.py` links the files on its `PLATFORM` list, `system_core.cpp` and `app_binding.cpp` among
them.

## The 46 imports

Done means the answer and a host test are here. The place is ReXGlue's definition.

| Import | ReXGlue | State |
|---|---|---|
| RtlCompareStringN | `xboxkrnl_rtl.cpp` 112. A length of 0xFFFF is the string's own (SDK 0.10 measured it and then took the length as given). | done |
| RtlInitAnsiString | `xboxkrnl_rtl.cpp` 132 | done |
| RtlMultiByteToUnicodeN | `xboxkrnl_rtl.cpp` 243. Each byte one unit, no code page. | done |
| RtlUnicodeToMultiByteN | `xboxkrnl_rtl.cpp` 264. A unit of 256 or more is '?'. | done |
| RtlUpcaseUnicodeChar | `REX_EXPORT_STUB`: a warning, r3 as it was | done |
| RtlCaptureContext, RtlUnwind, __C_specific_handler | `xboxkrnl_rtl.cpp` 557 to 570: only a warning | done |
| IoCheckShareAccess, IoCompleteRequest, IoDeleteDevice, IoDismountVolume, IoInvalidDeviceRequest, IoRemoveShareAccess, IoSetShareAccess | `REX_EXPORT_STUB` in `xboxkrnl_io.cpp` 794 to 806 | done |
| RtlImageXexHeaderField | `xboxkrnl_rtl.cpp` 304: `UserModule::GetOptHeader` on the guest copy of the header | done |
| RtlNtStatusToDosError | `xboxkrnl_error.cpp` 1025. The table is `dos_error_table.inc`: the 613 statuses the kernel maps (the set ReXGlue's table lists), each value the public Windows mapping (ntdll's RtlNtStatusToDosError), except six Xbox values marked in the file. `tools/dos_errors.py` checks the values against the host ntdll on Windows; the host tests check every status against ReXGlue's tables when the SDK copy is there. | done |
| RtlRaiseException, DbgBreakPoint, KeBugCheck, KeBugCheckEx | `xboxkrnl_debug.cpp` 160 to 163. The thread name exception names the thread (information of the type 0x1000, 256 bytes at most, bytes below 32 or above 127 become '?'); a C++ exception and any other code break, the other one after a line in the log with its code, flags, address and parameters. The break is `rex::debug::Break`: `__debugbreak` on Windows, SIGTRAP on Linux, whose first one is swallowed. KeBugCheckEx follows SDK 0.12 (`xboxkrnl_debug.cpp` of Reborn 0.4.8.12): its STOP line at the error level, a break only with a debugger attached, then the end of the title. SDK 0.10 broke always and went on. | done |
| DbgPrint, sprintf, _snprintf, _vsnprintf | `xboxkrnl_strings.cpp` 32, 83, 108, 236 on ReXGlue's format engine (`rex/system/format.h`). See "The format engine" below. | done |
| ExGetXConfigSetting | `xboxkrnl_xconfig.cpp` 130: two secured settings and eleven user settings. The language is the title's, which the layer gives at the start (`StartConfig::language`: the setting `user_language`, 0 for the PC's own); `user_country` (default 103) is defined in `app_binding.cpp`, since nothing of Reborn's defines it. | done |
| ExRegisterTitleTerminateNotification | `xboxkrnl_modules.cpp` 200: a list of the registrations, each once. See "The title's end" below. | done |
| HalReturnToFirmware | `xboxkrnl_hal.cpp` of SDK 0.12: an info line and the end of the title, which the app hears about (`AppHost::end_title`). SDK 0.10 ended the process. | done |
| XeCryptSha, XeKeysConsolePrivateKeySign, XeKeysConsoleSignatureVerification | `xboxkrnl_crypt.cpp` 788 to 810. SHA1 is the loader's (`port/loader/src/crypto.h`); the first key entry writes SDK 0.12's fixed certificate and gives 1, the second accepts every signature. | done |
| XexCheckExecutablePrivilege, XexGetModuleHandle, XexLoadImage, XexUnloadImage, XexGetProcedureAddress | `xboxkrnl_modules.cpp` 26, 46, 86, 124, 151, on the kernel state of T-0165. See "The module entries" below. | done |
| NtDeviceIoControlFile | `xboxkrnl_io.cpp` 676: the drive geometry (0x70000) and the partition information (0x74004) of a 0xFF000 byte cache; a short buffer gives buffer_too_small, another code invalid_parameter (logged at the debug level). A success fills the status block. The handle, the event and the APC are not looked at: the title's only caller (`0x827E3CF8`) gives a file it has just opened, no event and no APC. | done |
| IoCreateDevice | `xboxkrnl_io.cpp` 711: a cleared block of 0x24 from the system heap, a block of 0x1000 whose address goes at its offset 0x18, the first block's address to the sixth argument. | done |
| IoDismountVolumeByFileHandle, StfsCreateDevice, StfsControlDevice | `xboxkrnl_io.cpp` 731, 749, 755: a warning and success. StfsCreateDevice writes nothing. | done |
| ObCreateSymbolicLink, ObDeleteSymbolicLink | `xboxkrnl_ob.cpp` 253, 254, on the links of the files group (`add_link`, `remove_link`). Both take the path canonicalized and without `\??\` in front (SDK 0.10's delete took it as it was). | done |
| KeLockL2, KeUnlockL2 | `xboxkrnl_memory.cpp` 636, 641: 0, and nothing (r3 as it was) | done |
| KiApcNormalRoutineNop | `xboxkrnl_threading.cpp` 1170: 0 | done |

Done: 46 of 46. A stub answers as ReXGlue's: one warning a call, r3 left as it was. ReXGlue's warnings say
`<name> STUB` (or `[STUB] <name> called - not implemented` for the three entries); ours say `<name> STUB` for all.

The text of a log line can differ from ReXGlue's in its prefix (ReXGlue's log names its category); what each
answer writes to guest memory and returns is the same.

## The title's end

The title registers four routines for its end (VERIFIED in the instructions): two of Direct3D (`0x8216C3E0` wakes its worker,
`0x8216C440` stops the video engine), one that ends the task of the cache partition (`0x827D6F88`) and one that sets an event
for a thread of the title's (`0x827E7230`). SDK 0.12 calls them when the title ends, the highest priority first, waits for each
and then stops the title's threads, since its process goes on. Our process ends right after the title
(docs/loader-start.md, "What is left"), and none of the four writes a file or sends anything, so nothing calls them.

## The module entries

The logic is in `system_core.cpp` on a `ModuleHost`; `app_binding.cpp` gives it the kernel state of T-0165. What
the title does with them (VERIFIED in the instructions): `0x82483450` and `0x824858C0` ask `XexGetModuleHandle("xam.xex")`
and an ordinal of it only when `XamGetSystemVersion` is 0x200A3200 or more, which it never is (ReXGlue and the XAM
group give 0). `0x82511ED0` loads `xam.xex` through `0x827D8DC8` (`XexLoadImage`) and asks it, through `0x827D8D88`,
for the ordinals 0x305, 0x30B, 0xAFF, 0xB00, 0xB0B and 0xB10 (XamShowPartyUI, XamShowCommunitySessionsUI and four
XamParty entries), which the title does not import. `0x829A8D40` (a delay load helper) asks ordinals or names it is
given; which ones was not traced.

How an ordinal of a kernel module is answered: a variable of the kernel state gives its address; an import of the
title gives a new thunk to its import thunk's function; the six xam exports above give a thunk to the same answers
as ReXGlue's (`0x807D0003` for XamPartyGetUserList, `X_ERROR_FUNCTION_FAILED` for the others). One thunk for each
module and ordinal, as ReXGlue caches them.

Differences from ReXGlue, none of which the six ordinals above reach (UNVERIFIED for `0x829A8D40`):

- ReXGlue names every ordinal of its export tables and gives a thunk to any native answer of that name. Here an
  ordinal that is neither a variable, an import of the title nor one of the six is not found.
- This host loads no second image: `XexLoadImage` of a module that is not there gives object_name_not_found, as ReXGlue
  does when it finds no file. A user module whose count reaches 0 stays loaded (only the executable can).
- A user module name is resolved through the links game:, d: and update: only (AppHost's `host_path`), not
  through the whole file system.
- The thunk addresses differ from ReXGlue's, as any two runs of thunk allocation can.

## The format engine

`format_guest` is ReXGlue's `format_core` for narrow text, written again: the same states, flags, argument reads
and padding. Oddities kept:

- `%05.3d` pads with zeros (C pads with spaces when there is a precision).
- `%hu` and `%hx` take the value sign extended from 16 bits, then its low 32 bits: `%hu` of 0xFFFF is 4294967295.
- `%lld` takes 32 bits as `%d` does; only `%I64d` takes 64.
- A character that is no conversion is put as it is, without the width before it.
- A string of address 0 is "(null)". A wide character or wide string unit above 0xFF makes the whole call -1.
- `_vsnprintf` with a text longer than the buffer returns the text's length; `_snprintf` returns -1.
- The arguments after the eighth are read as big endian 64 bit values at r1 + 0x54 + 8 * (index - 8), as ReXGlue's
  `StackArgList` reads them, and their low half is taken: bytes 0x58 to 0x5B for the ninth. The title's callers
  store a ninth argument as a 32 bit word at r1 + 0x54 (VERIFIED at a call of NtCreateFile), so this reads the
  wrong word: a bug of ReXGlue, kept. None of the 18 calls of DbgPrint, sprintf and _snprintf stores to the stack
  in the 40 instructions before it (VERIFIED by reading), so the title likely never reaches it (UNVERIFIED).

Floating point text: ReXGlue prints through an ostringstream with the precision, notation, case and showpoint of
the conversion; each of these maps to the C library's printf, which `double_text` calls directly. The host tests
check the two against each other on 20000 values on each platform.

## Tests

```
python -I port/platform/core/system/tests/run.py
python -I port/platform/core/system/tools/dos_errors.py     # Windows: the status table against ntdll
```

Fixed cases from the reading of ReXGlue's entries, random cases against a model of them (the string compare
against the host's own strncmp, which ReXGlue calls too), every status of ReXGlue's status tables (read from the
SDK copy at test time, nothing copied), 40000 conversions against the host's snprintf where ReXGlue's engine and C
agree, and the floating point text against a model of ReXGlue's format_double.

Results, 23 Nov 2026: Windows (Visual Studio's clang) 357027 checks, 0 failed; Linux (WSL Ubuntu 24.04, g++)
357027 checks, 0 failed. `app_binding.cpp` compiles with `app_build.py`'s flags on both (clang), with the 46
functions `bf_app_imp_<Name>`. VERIFIED
