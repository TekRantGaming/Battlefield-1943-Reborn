# Guest memory without ReXGlue (task T-0060)

The guest space of the build without ReXGlue: one host mapping laid out as ReXGlue's `Memory::Initialize` lays
it out, the heaps of `../native_heap.cpp` (task T-0035) for the page tables, and the host page work ReXGlue's
heaps do. The twelve memory entries of `../kernel_memory.cpp` run on it unchanged, and its bytes are the bytes the
recompiled code reads through `virtual_base()`.

The ReXGlue code that was read for every rule here is `src/system/xmemory.cpp`, `src/core/memory_win.cpp`,
`src/core/memory_posix.cpp` and `include/rex/system/xmemory.h` of the SDK of the private copy of Reborn
v0.4.8-testing (`local/reborn/sdk/src-bf`). None of it is copied. Since 22 Dec 2026 the rules are those of SDK 0.12
(`src/kernel/memory.cpp` and `src/base/memory_win.cpp` of Reborn 0.4.8.12).

| File | What |
|---|---|
| `host_pages.h`, `host_pages.cpp` | The host side: the file mapping, its nine views, commit, protect, and a page state query for the tests. Windows and Linux. |
| `mapped_space.h`, `mapped_space.cpp` | `MappedGuestSpace`, the `GuestSpace` of `../guest_space.h` on that mapping, and `MappedHeap`, one heap of `native_heap.cpp` with ReXGlue's host steps around each call. |
| `native.cmake` | The source list, for the build of the loader (T-0099). |
| `tests/` | `mapped_tests` (no SDK, Windows and Linux) and `rex/mapped_rex_diff` (against ReXGlue's own `Memory`, Windows). |

## Use

```cpp
std::string error;
std::unique_ptr<MappedGuestSpace> space = MappedGuestSpace::create(&error);  // null with a reason
u8 *membase = space->virtual_base();     // ReXGlue's virtual_membase: guest address 0
u8 *physical = space->physical_base();   // ReXGlue's physical_membase: virtual_base() + 4 GB
nt_allocate_virtual_memory(*space, ...); // the entries of ../kernel_memory.h
```

`translate_virtual`, `translate_physical` and `host_to_guest_virtual` are ReXGlue's `TranslateVirtual`,
`TranslatePhysical` and `HostToGuestVirtual`. The loader's `Host` (`port/reborn/include/bf/reborn/host.h`) gives
`guest_space()`, `virtual_base()` and `physical_base()` from it.

## The mapping

One file of `0x120000000` bytes rounded up to the mapping step, plus one step: `0x120010000` on Windows (64 KB
steps), `0x120001000` on Linux (4 KB). Windows: a paging file section with `SEC_RESERVE` (reserved, not
committed). Linux: a `memfd`. Nine views of it, at the first base `1 << n` (n from 32 up) where all fit:

| Guest range | File offset | What |
|---|---|---|
| `0x00000000` to `0x3FFFFFFF` | `0x000000000` | virtual 4 KB pages |
| `0x40000000` to `0x7EFFFFFF` | `0x040000000` | virtual 64 KB pages |
| `0x7F000000` to `0x7FFFFFFF` | `0x100000000` | GPU writeback, physical memory |
| `0x80000000` to `0x8FFFFFFF` | `0x080000000` | xex 64 KB pages |
| `0x90000000` to `0x9FFFFFFF` | `0x080000000` | xex 4 KB pages, the same bytes as the line above |
| `0xA0000000` to `0xBFFFFFFF` | `0x100000000` | physical 64 KB pages |
| `0xC0000000` to `0xDFFFFFFF` | `0x100000000` | physical 16 MB pages |
| `0xE0000000` to `0xFFFFFFFF` | `0x100001000` | physical 4 KB pages |
| `0x100000000` to `0x11FFFFFFF` | `0x100000000` | physical memory itself (`physical_base()`) |

The 4 KB physical view begins at the second page of physical memory. `MapViewOfFileEx` takes only multiples of 64 KB,
so ReXGlue of SDK 0.10 mapped that view from the first page, and every load and store of the generated code added
`0x1000` to an address from `0xE0000000` on. SDK 0.12 maps it where it belongs, with a placeholder (`VirtualAlloc2`,
then `MapViewOfFile3` in its place, Windows 10 1803 or later), and its generated code adds nothing. Ours does the
same: every guest address is `virtual_base()` plus itself, on both systems (VERIFIED by `mapped_tests`).

## The host step of each heap call

Every heap has 4 KB pages or larger, and the host pages are 4 KB, so ReXGlue's `SyncHostPageAccess` does nothing
and each call does at most the steps below. The page range of each step is worked out from the call's arguments
with ReXGlue's arithmetic, after the heap of `native_heap.cpp` (the same arithmetic) has said yes.

| Call | Host step (Windows `VirtualAlloc` with `MEM_COMMIT` or `VirtualProtect`; Linux `mprotect`) |
|---|---|
| `alloc_fixed`, `alloc_range`, `alloc` | Commit the pages of the region with the access of the protection (`ToPageAccess`: write combine counts as write, write without read is no access). Nothing for a reserve alone. A physical heap first does its parent's step on the physical view, always for reading and writing, then its own on its view. |
| `protect` | Protect the pages of the range. The view of all physical memory (`physical_base()`) stays open whatever the tables say, since the program reads textures and buffers through it. SDK 0.10 closed it too. |
| `decommit`, `release`, `release_range` | Nothing. ReXGlue never decommits host pages, and with `protect_on_release` off a release leaves them. |
| startup | The zero page committed with no access; `0xC0000000` to `0xC0FFFFFF` and physical 0 to 16 MB committed for writing; all 512 MB of physical memory committed for writing; the registers of the GPU and of the sound decoder (64 KB each at `0x7FC80000` and `0x7FEA0000`) with no access, as SDK 0.12's `ReserveMMIOBlocks`; `0x80000000` to `0x8003FFFF` committed for writing and `0x2A6E3F38` at `0x8000001C`. |

A type with no commit bit that is not a reserve alone makes ReXGlue ask the host for a reserve inside a view, which
fails on both hosts before its table changes. Ours refuses such a call before the table sees it.

All heap calls and their host steps run under one lock of the space, so host pages change in the same order as
the tables. Byte reads and writes take no lock, as in ReXGlue.

Each change of a table and each `protect` of host pages raises `page_changes()` (`../page_changes.h`) once it is made,
as SDK 0.12 of Reborn 0.4.8.12 counts them. The SDK counts each page table entry; ours counts a call once, after its
last entry, which is what the guards need. `mapped_tests` checks which calls count, and in a random run that no page
lost its access while the count stood still (207959 kept answers, 0 wrong; VERIFIED 22 Dec 2026).

## What ReXGlue does that is not here

- The access callbacks and write watches of the physical heaps: they serve ReXGlue's GPU
  and devices, which our render layer and runtime replace. A fault in guest memory is a plain host fault here.
- The settings `protect_zero` (always on here), `protect_on_release` and `scribble_heap` (always off). These are
  ReXGlue's defaults, and Reborn sets none of them. Reborn's crash report reads `protect_zero` for its null page
  guard; the zero page here is without access, as it expects.
- Host pages larger than 4 KB. `create` refuses them with a reason. ReXGlue then reconciles host pages shared by
  guest pages.
- Saving and restoring the heaps, `Dispose`, and macOS.

## Where ours differs

- Linux: views are mapped with `MAP_FIXED_NOREPLACE`, so a base the host uses already is skipped. ReXGlue uses
  `MAP_FIXED`, which would replace what is there. The result is the same when the range is free.
- The mapping has no name (Windows) and is a `memfd` (Linux). ReXGlue names it in the Local namespace (Windows) or
  opens a shared memory object and removes the name at once (Linux). Nothing opens it by name.
- Linux, SDK 0.12 of Reborn 0.4.8.7 (row K09 of docs/move-0487.md, task T-0246; `base/memory_posix.cpp` read,
  VERIFIED): the `memfd` is SDK 0.12's too. `BF_GUEST_MEMORY_SHM=1`, or a `memfd_create` that fails, gives a shared
  memory object in /dev/shm instead. Every view is advised `MADV_HUGEPAGE` (huge pages where
  `/sys/kernel/mm/transparent_hugepage/shmem_enabled` allows them) and `MADV_DONTDUMP` (out of core dumps) unless
  `BF_FULL_CORE=1`. `Mapping::backing()` says which backing is in use. Two small differences from SDK 0.12: the two
  variables are read at each open, not once for the process, and the /dev/shm name goes at once (SDK 0.12 removes
  it at close). No game or test sets them while running, and a name removed at once is what ReXGlue 0.10 did.
- When the host refuses a commit (the PC is out of memory): ReXGlue fails before its table changes. Ours takes a
  new region of `alloc` and `alloc_range` back, which leaves the table as ReXGlue's; for `alloc_fixed` and
  `protect` the table keeps the change and the call returns false. When the own step of a physical heap call
  fails after its parent's step, the parent's host step is not undone, as in ReXGlue. Not reached by any test.
- The heaps of `native_heap.cpp` refuse the few calls where ReXGlue would crash or index past its table
  (`../README.md`, "Known differences").

## Facts found on the way

- On Windows a commit through one view commits the pages of the file, so they show committed in every view of
  them. After the startup all of physical memory is committed, so every page of the four physical views
  (`0x7F000000`, `0xA0000000`, `0xC0000000`, `0xE0000000`) is committed for reading and writing in the host, unless a
  heap call protected it; and `0x90000000` to `0x9003FFFF` is committed because `0x80000000` to `0x8003FFFF` is.
  At startup the host has committed the zero page without access, then for writing `0x7F000000` to `0x8003FFFF` but
  for the two blocks of registers, `0x90000000` to `0x9003FFFF` and `0xA0000000` to the end of physical memory, the
  rest not. ReXGlue's mapping is the same (`mapped_rex_diff` compares them).
- On Linux every view is mapped for reading and writing from the start, so a page that is only reserved can be
  read and written there and not on Windows. Same in ReXGlue.
- The 4 KB physical heap ends at `0xFFD00000`, but the view goes on to `0xFFFFFFFF`. The guest addresses from
  `0xFFD00000` to `0xFFFFEFFF` show the last 3 MB of physical memory, as with SDK 0.12. The last page, from
  `0xFFFFF000`, lies one page past the end of physical memory. Nothing commits it, so on Windows an access there is
  an access violation (`mapped_tests`). With the offset of SDK 0.10 that page was the first page of physical memory,
  and a bad address such as -4 read or wrote it without a word. On Linux the page is mapped, and answers with zeros.

## Host tests

```
cmake -S port/platform/core/memory/native/tests -B build/T-0060/host -G Ninja
cmake --build build/T-0060/host
build/T-0060/host/mapped_tests [steps]
```

`mapped_tests` runs the directed tests and the random run of T-0035 on the mapped space (the hash of the first
20000 steps is ReXGlue's), the startup host state, the views that share bytes, and after the run checks that every
committed page of every heap has host pages committed with its access.

`mapped_rex_diff` is built when `-DREX_SDK=<sdk/src-bf/out/install/win-amd64>` is given, on Windows, with Visual
Studio's `clang-cl` in a Visual Studio command prompt; `rexruntime.dll` of the SDK's `bin` must be on the path. It
runs the random run on ReXGlue's own `rex::memory::Memory` and on the mapped space, step by step, and compares the
host pages of the two mappings over all 4.5 GB at startup, every 20000 steps and at the end, then the tables and the
bytes of every committed page.

## Results (23 Nov 2026)

4 Dec 2026 (T-0246, the backing of row K09 added): `mapped_tests` 148 checks, 0 failed on Windows (MinGW clang);
161 on Linux (WSL Ubuntu 24.04, g++ 13.3.0), where /proc/self/smaps shows the memfd, the `dd` and `hg` flags, no
`dd` with `BF_FULL_CORE=1`, and the deleted /dev/shm object with `BF_GUEST_MEMORY_SHM=1` or a refused memfd. The
hash of the first 20000 steps is still `83B2E93A0765BDB6`. VERIFIED.

Before:

- `mapped_tests`: 145 checks, 0 failed on Windows (MinGW clang 22.1.8 and Visual Studio's clang 19.1.5); 144 on
  Linux (WSL Ubuntu 24.04, g++ 13.3.0, one check is for Windows only). The hash of the first 20000 steps is
  `83B2E93A0765BDB6`, ReXGlue's. 200000 steps give `59963E2C39B07AFE` on both systems.
- `mapped_rex_diff`, 200000 steps: 92 directed checks pass on both; every step equal; the host pages equal at
  startup (7 runs) and at all 10 checks (7603 runs at the end); every region of the eight tables equal; the bytes
  of every committed readable page equal (about 1.7 GB over the heaps' views).
- `rex_heap_diff` and `memory_tests` of T-0035 still pass with the files of this folder present.
