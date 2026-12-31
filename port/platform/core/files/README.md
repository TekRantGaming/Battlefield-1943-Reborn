# Platform core: the files group

Task T-0038, 21 Nov 2026, agent w112105x305. Our answers to the game's file imports in place of ReXGlue's
`xboxkrnl_io.cpp`, `xboxkrnl_io_info.cpp` and its virtual file system. `port/app/src/bind_files.cpp` binds them to the
game's imports. The design rules are those of `docs/platform-core.md`.

## How the game reads its files

`data/platform.tsv` shows only one direct caller of the file imports that ran (`fn_827E4168`, a caller of
`NtOpenFile`). The reason: the game's XAPI wrappers do not call most file imports directly. They call through
a table of kernel entry points in `.data`:

- The word at `0x82AC5728` holds `0x82AC56F8`, the start of the table. No generated function stores to
  `0x82AC5728` (searched for `stw rN,22312(rM)`), so the table never changes. VERIFIED (read in
  `local/image.bin` and the generated code).
- The table, by offset from `0x82AC56F8`: `+0x04 NtClose`, `+0x08 NtDuplicateObject`, `+0x0C NtCreateFile`,
  `+0x10 NtReadFile`, `+0x14 NtReadFileScatter`, `+0x18 NtQueryDirectoryFile`,
  `+0x1C NtQueryVolumeInformationFile`, `+0x20 NtQueryInformationFile`, `+0x24 NtSetInformationFile`,
  `+0x28 NtOpenFile`, `+0x2C NtQueryFullAttributesFile`. Each word is the address of the import's thunk.
  VERIFIED (the thunk addresses are those of `data/platform.tsv`).
- A call through the table is a `bctrl` to the thunk address. The recompiler's function table maps each thunk
  address to `__imp__<Name>` (`bf1943_init.cpp`, for example `{ 0x829FAC3C, __imp__NtReadFile }`), so the call
  reaches the same symbol as a direct call, and a replacement of `__imp__<Name>` sees both. VERIFIED (read).
- The wrappers that use the table and ran in the coverage runs (`data/coverage.tsv`), with the slot each one
  calls: `fn_827D81F0` (NtCreateFile), `fn_827D9BF0` (NtReadFile), `fn_827D9AE8` (NtQueryInformationFile and
  NtSetInformationFile), `fn_827D9A78` (NtQueryInformationFile), `fn_827D5648` (NtClose), `fn_827E4168`
  (NtOpenFile directly, then NtQueryDirectoryFile). VERIFIED. That they are `CreateFileA`, `ReadFile`,
  `SetFilePointer`, `GetFileSize`, `CloseHandle` and `FindFirstFileA`: GUESS from the slots and the arguments.
- `fn_827D9BF0` (ReadFile, GUESS) passes the caller's OVERLAPPED as the I/O status block, its `hEvent` as the
  event, and the OVERLAPPED as the APC context when the low bit of `hEvent` is clear; with no OVERLAPPED it
  waits on the file handle itself with `NtWaitForSingleObjectEx` when the read answers pending. VERIFIED (read
  the instructions at 827D9C30 to 827D9D00).

So the read path is: game code, the XAPI wrappers above, the table at `0x82AC56F8`, `__imp__NtCreateFile`,
`__imp__NtReadFile` and the information calls. `NtQueryDirectoryFile` does run, although `data/platform.tsv`
lists it as "not called". VERIFIED.

The Reborn logs of the coverage runs show what ReXGlue answers today for two paths: `GAME:\dvd-prb` gives
`0xC0000022` (access denied: a create on the read only game folder) and `GAME:\XenonGameSettings.cfg` gives
`0xC000000F` (no such file). VERIFIED (`local/reborn/runs/cov_bf_menus_p1_*/bf1943.log`). The host tests check
both.

## Which paths are answered

- The game folder as `\Device\Harddisk0\Partition1` with the links `game:` and `d:`, and the update folder as
  `\Device\Harddisk0\PartitionUpdate` with `update:` when one is given, as ReXGlue mounts them in `Runtime::SetupVfs`.
- The open content packages of the XAM system group (task T-0107, "Content packages" below).
- The null device of `\Device\Harddisk0\Partition0`, `Cache0` and `Cache1` (task T-0172, "The null device" below).

A path on any other device has no answer but "no such folder". `cache:` is such a one: ReXGlue leaves it unmounted on
purpose.

## The null device

ReXGlue's `Runtime::SetupVfs` registers a `NullDevice` at `\Device\Harddisk0` with the entries `\Partition0`,
`\Cache0` and `\Cache1`, after the game partition and the update partition. The game names
`\Device\Harddisk0\partition0` and `\Device\Harddisk0\Cache%u` (strings at 0x8207277C, 0x820727C4 and
0x820727E0 of the image, found by T-0166). `add_null_device(mount_path, names)` makes such a device here and
`add_reborn_null_device()` makes that one; call it after `mount_reborn`, since devices resolve in registration
order. What it answers, each from ReXGlue's `null_device.cpp`, `null_entry.cpp`, `null_file.cpp`, the base
`Entry` and `XFile`:

| Call | Answer |
|---|---|
| Resolve by path (opens, full attributes) | The root folder for the mount path itself, else the entry whose registered path equals the whole rest without regard to case. Nothing below an entry. |
| Child by name (the base of an open, a relative open) | Only the root has children: the entries, by the part after the back slash, without regard to case. |
| Open, every disposition that opens | Success; the device is never read only, so a write open stays a write open. |
| Create, supersede, overwrite | No entry is ever made, deleted or truncated: `access_denied`. A new name gives the action "created" (2), supersede and overwrite leave ReXGlue's action unset (0 here). |
| Read, scatter read | `read_data` asked for, else `access_denied`. Success with 0 bytes, the buffer untouched. XFile's buffer checks first; a nonzero offset still sets the position. |
| Write | `write_data` or `append_data` asked for, else `access_denied`. Success with a count of 0; the position does not move. |
| End of file, allocation | `write_data` asked for, else `access_denied`. Success; the size stays 0. |
| Basic information | `unsuccessful`: the base Entry keeps no times and no attributes. |
| Rename | `not_supported` (0xC00000BB), after the target's checks. |
| Network open, full attributes | All times, the size and the allocation 0. Attributes 0x80, the root 0x10. |
| Internal and sector information | The hash of the entry's path as registered (`\Partition0`), not as asked. |
| Volume size | 0x10 units, 0x10 free, 0x80 sectors per unit, 0x200 bytes per sector. |
| Volume attributes | Attributes 0, names of up to 40 characters, the name `NullDevice`. |
| Directory listing | An entry lists nothing. The root lists the entries, but no open reaches the root (its base would be `\Device`, which no device holds). |

The open relative to an entry, duplicates, closes, waits and the asynchronous answers are those of any file of
ours. `close_below` compares the entry's absolute path as ReXGlue's `Entry` joins it: the mount path, one back
slash, then the registered path, so two back slashes stand before `Partition0`.

## Content packages

The XAM system group mounts an open package here. Its three calls are
those of ReXGlue's content manager and file system:

| Call | What it does | ReXGlue's |
|---|---|---|
| `mount_package(root, device, folder)` | a writable device with shared delete, the folder made when missing, the link `<root>:` | `HostPathDevice`, `RegisterDevice`, `RegisterSymbolicLink` |
| `unmount_package(root, device)` | takes the link and the device away, closes no file | `UnregisterSymbolicLink`, `UnregisterDevice` |
| `close_below("<root>:")` | closes every handle, duplicates too, of an object below the link's target | `CloseOpenedFilesFromContent` |

Kept from ReXGlue:

- A link that is there in the same spelling keeps its target. So a package with the root `d` gets no link, and
  the close of that root closes the files of the game folder and takes `d:` away.
- The close compares the full path with the target with regard to case. The link it finds is the first one
  whose name starts `<root>:` without regard to case, and it follows no second link.
- With no such link the target is empty and every handle of ours closes.
- The attributes and times that the game set on an entry go with the device.

Two differences:

- ReXGlue frees a removed device while files may still be open on it. An open object here keeps its device
  until its last handle closes.
- Of two links that both start a path ReXGlue takes the first in the order of its hash table. Here the first
  one made wins.

`ObCreateSymbolicLink` and `ObDeleteSymbolicLink` work on the same links (`../system/README.md`). Neither ran in a
recorded scenario (`data/platform.tsv`).

Handles: ours are `0xF6000000` to `0xF6FFFFFC` in steps of 4, the block of the files group in the table of
T-0034 (`port/platform/core/README.md`, "The handle range"). ReXGlue gives `0xF8000004` and up, in
steps of 4 (`ObjectTable`, `XObject::kHandleBase`), and uses `0xFFFFFFFD` to `0xFFFFFFFF` as pseudo handles.
The first version of this task used `0xFD000000`, which T-0034 found to be inside the values ReXGlue's table
could reach; it moved here.

## Paths without regard to case

ReXGlue keeps a tree of the folder's entries made at start and compares each part of a path with the
children without regard to ASCII case (`Entry::GetChild`, `utf8_equal_case`). We list the host folder at the
call and take the first entry whose name matches the same way, in the order the system lists them (the order
ReXGlue's tree has), else the exact name. On Linux this is what makes `GAME:\dist\xenon\levels\wake.bin`
open `Dist/XeNon/Levels/Wake.Bin`. VERIFIED (host test on ext4 in WSL).

Differences from ReXGlue's tree, all GUESS to never matter for the game: a file added to the game folder by
another program while the game runs is seen by us and not by ReXGlue; times and attributes come from the disk
at the call, not from the start.

## The entries

`files.h` lists them. Each follows ReXGlue's entry of the same name step by step, and the comments name every
oddity that is kept:

- An explicit read offset of 0 does not reset the position: the position moves on from where it was by the
  bytes read (`XFile::ReadInternal` sets it only for a nonzero offset). A write at an explicit offset only adds
  the bytes written to the position.
- An asynchronous file answers `pending` for a read that is already done (except at the end of the file), and
  for any write, failed or not.
- A read at or past the end fails with `end_of_file` on Windows and succeeds with 0 bytes on Linux, because
  ReXGlue passes on what `ReadFile` and `pread` give. We use the same calls, so each platform keeps its answer.
- A create on the read only game folder answers `access_denied` and writes the action "created" (2) to the
  status block.
- A write open on a read only device silently becomes a read open.
- `NtQueryInformationFile` clears the buffer before it fails on the classes it accepts but does not answer.
  `NtSetInformationFile` answers success for the classes it ignores. The internal and sector information are
  `std::hash` values of the path, so they match ReXGlue only with the same standard library.
- `NtFlushBuffersFile` flushes nothing and does not look the handle up.
- Delete on close is recorded and never done; a rename drops the target's device and renames inside the
  file's own device, on a read only device too.
- Where ReXGlue writes an uninitialized action to the status block (a folder opened as a file, a failed
  supersede or overwrite), we write 0.

No completion port can be registered (`XFileCompletionInformation` answers `invalid_handle`): the game imports
no `NtCreateIoCompletion`. VERIFIED (no generated function calls it).

## Tests

`tests/files_test.cpp` runs without the game and without ReXGlue: a buffer stands for guest memory and a
folder of mixed case names made at run time stands for the game folder. `tests/run_tests.py` builds and runs
it with clang on Windows and with g++ in WSL, on a folder in the Linux file system (names there are case
sensitive). `BF_FILES_LINUX_SCRATCH` gives the Linux run another folder, for an agent that may write only inside
the checkout. A folder under `/mnt` finds names without regard to case, so that run proves less about paths.

The null device test (task T-0172) opens each of the three entries with the spellings the game uses and with
others, then checks every row of the table in "The null device" on it: reads, writes, the access each needs,
lengths, every information class, the volume, listings, the dispositions, paths below an entry, the registration
order, and that the path is forwarded while no null device is registered.

The package test makes a package, writes a file in it, closes the root with the file open and opens the same
root name on another package. It also covers duplicates, a package number that starts another, the close with
no link, and opens on threads while packages come and go.
`port/platform/net/xam_system/tests/xam_system_tests.cpp` (`test_content_files`) does the same through the XAM
system group's own content calls.

```
python -I port/platform/core/files/tests/run_tests.py
```
