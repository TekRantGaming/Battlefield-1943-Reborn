# Platform net: the XAM system group (task T-0052)

Our code for the 37 XAM imports Reborn does not touch: system information, allocation, the loader, content,
enumerators, the guide UI and tasks. The plan and its rules are in `docs/platform-net.md`. Nothing here is game
code. Every answer is ReXGlue's (design rule 3). Content, enumerators and devices were read beside SDK 0.12's
`xam_content.cpp`, `content_manager.cpp`, `xam_content_device.cpp` and `xam_enum.cpp` on 23 December 2026 and answer as they do.

## Files

| File | What |
|---|---|
| `xam_system_core.h`, `.cpp` | The answers, on guest memory in the Xbox byte order. No ReXGlue. |
| `content_store.h`, `.cpp` | Content packages on the host's disk, in ReXGlue's layout. |
| `enumerators.h`, `.cpp` | Our enumerators, their handles and their guest objects. |
| `runtime.h` | What the answers need from a runtime. |
| `guest_memory.h`, `codes.h` | Guest memory, the result codes. |
| `tests/` | Host tests. |

Until 23 December 2026 the same entries could also be linked into Reborn's own build on ReXGlue, behind a switch
(`rexglue_binding.cpp`, `*.cmake`). That glue is gone (docs/r2d/sweep.md, "Old glue"). Where this page still speaks of a
switch, of the binding or of what goes to ReXGlue, it speaks of that build. In our program every switch is on.

## The imports

| Import | Answer |
|---|---|
| `XGetAVPack` | 6 (VGA) |
| `XGetGameRegion` | 0xFFFF |
| `XGetLanguage` | the title's language, which the layer gives at the start (`StartConfig::language`) |
| `XamGetSystemVersion` | 0 |
| `XGetVideoMode` | the configured size and rate, wide from 4:3, NTSC, 0x4A, 1 |
| `XamGetExecutionId` | the address of the title's execution information header, 0 when there is none |
| `XamAlloc`, `XamFree` | a cleared block of the system heap, 0x20 aligned. No pointer, flags that name no heap and a full heap give SDK 0.12's errors |
| `XamLoaderGetLaunchData`, `XamLoaderSetLaunchData` | kept in the process; 0x490 when there is none |
| `XamLoaderLaunchTitle`, `XamLoaderTerminateTitle` | the path and flags kept, then the title ends |
| `XamContentCreateEx` | the five modes on the content folder; deferred with an overlapped |
| `XamContentClose`, `XamContentDelete`, `XamContentGetCreator`, `XamContentSetThumbnail` | the content folder; completed at once with an overlapped |
| `XamContentGetDeviceData`, `XamContentGetDeviceState` | two devices: 1 (Dummy HDD, 20 GB, 3 free) and 2 (Dummy ODD, 7 GB) |
| `XamContentGetLicenseMask` | the setting `license_mask` |
| `XamContentCreateEnumerator` | the user's content, then the common content, as an enumerator of ours |
| `XamCreateEnumeratorHandle` | 0x57 always |
| `XamEnumerate` | ours, or another group's through the runtime; deferred with an overlapped |
| `XamGetPrivateEnumStructureFromHandle` | the guest object, with a reference taken |
| `XamShowSigninUI` | the notices 0xA (1) and 9 (0), then 0 |
| `XamShowDeviceSelectorUI` | device 1, between the two notices of the UI |
| `XamShowKeyboardUI` | headless: the default text; else the host's dialog |
| `XamShowDirtyDiscErrorUI` | the host's dialog, or the log; then the host ends the process with code 1 |
| `XamShowMessageBoxUIEx` | 0, one warning |
| `XamShowFriendsUI`, `XamShowAchievementsUI`, `XamShowGamerCardUIForXUID`, `XamShowPlayerReviewUI`, `XamShowMarketplaceUI` | stubs: a warning, r3 as it was |
| `XamTaskSchedule` | a guest thread; the handle is 12345 |
| `XamTaskShouldExit`, `XamTaskCloseHandle` | 0 |

Every value is zero extended in r3. A void entry and a stub leave r3.

## Handles and their close

Our enumerators take 0xF3000000 to 0xF3FFFFFC, their block in the table of `port/platform/core/README.md` ("The handle
range"). The game closes an enumerator with CloseHandle, which reaches NtClose through the kernel table of `.data`. The
program's NtClose (`port/app/src/bind_threads.cpp`) asks this group first for a handle of our block, then the others by
their blocks. A handle of ours is not known to NtDuplicateObject, to ObReferenceObjectByHandle or to a wait. The game only
enumerates and closes.

## Content

The folders are ReXGlue's, under the runtime's content root (the user data folder):

- `<xuid>/<title>/<type>/<name>/` is a package;
- `<xuid>/<title>/Headers/<type>/<name>.header` is its 0x148 byte record, then maybe a license mask.

So saves and the enumerator see the same files as ReXGlue's content manager. An open package is a device
`\Device\Content\<n>\` with the link `<root>:`, writable and with shared delete, made and taken away with
`mount_package`, `unmount_package` and `close_below` of the files group (`port/platform/core/files/files.h`, task T-0107).

A close of the root closes every file open below it first, so those handles are invalid afterwards.

What SDK 0.12 does and 0.10 did not, ours since that day: a package folder without a header goes by its name in a list, a
create that fails leaves no header, a header that cannot be written takes its package with it, content that is open elsewhere is
not made anew, the license word is written only with the content, and `XamEnumerate` with an overlapped says 0x65B when it
failed, with the reason in the extended error. The game has never made or opened content in any run (`data/platform.tsv`): its
saves are the profile's settings.

## ReXGlue's oddities, kept

- `XamShowKeyboardUI` headless writes the default text with the two bytes of each unit reversed (it swaps a
  string it never loaded with a swap).
- A content file name is joined to the folder as it is: an empty name deletes every package of its type, and
  `..` climbs out. The game's names are its own.
- `XamAlloc` gives 0 with a null pointer when the heap is full.
- The private structure of an enumerator carries no dispatcher signature (its fields overwrite the stash), so
  ObDereferenceObject on it never gives the reference back.
- Where ReXGlue writes through a null pointer or file, or throws on a bad file name, ours writes nothing.

## What the group needs from a runtime

Design rule 6, `runtime.h`. The program's is `HostXamRuntime` in `port/app/src/bind_xam.cpp`: overlapped completions and the
deferred ones 100 ms later, the notices (to the XAM users group's hub), the system heap, the profile's xuid, the title id, the
execution header, the video mode settings, the mounts of open content (the files group), guest threads for XamTaskSchedule.
The group's two dialogs (keyboard, disc error) are not drawn in the program. The keyboard is asked for by two commands of the
game's own menu that Reborn's pages never give. After a disc error the program ends with Reborn's own page for a failed start
(`port/reborn/patches/0020-unreadable-game-file.patch`), and the log names the read that failed.

## Other groups (task T-0170)

`System::create_other_enumerator` (`EnumeratorTable::create`) makes an enumerator of ours for another group: the guest object of
`XEnumerator::Initialize` with the fields it is given, a handle of our block, the items its `Enumerator` writes. The program
has the achievement enumerator in a table of its own instead (`port/app/src/bind_xam.cpp`: handles 0xF2800000 to 0xF2FFFFFC) and
gives it to `XamEnumerate` through `Runtime::other_enumerator`. So only the tests call `create_other_enumerator`:
`test_other_group_enumerators` in `tests/xam_system_tests.cpp`, and the users group's `tests/system_link_tests.cpp`.

## Tests

`python -I port/platform/net/xam_system/tests/run.py` runs the host tests (also with the files group), on Windows and Linux.
Until 23 December 2026 a differential test ran 33 of the 37 imports and NtClose in random sequences on ReXGlue's entries of
SDK 0.10 and on ours, and compared r3, guest memory, the overlapped, the notifications and the content folder after every call.

Results are in `swarm/reports/T-0052.md`.
