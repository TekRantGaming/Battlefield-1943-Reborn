# Platform core: the memory group (task T-0035)

Our PC code for the twelve memory imports of the game. It answers them in place of ReXGlue's kernel entries, with
the same return codes, the same guest addresses and the same writes to guest memory. Plan: `docs/platform-core.md`.

| Import | Address of the thunk | Ran in the coverage runs |
|---|---|---|
| `NtAllocateVirtualMemory` | `0x829FAC7C` | yes |
| `NtFreeVirtualMemory` | `0x829FAC6C` | yes |
| `NtQueryVirtualMemory` | `0x829FAE6C` | yes |
| `MmAllocatePhysicalMemoryEx` | `0x829FA99C` | yes |
| `MmFreePhysicalMemory` | `0x829FA81C` | yes |
| `MmGetPhysicalAddress` | `0x829FA89C` | yes |
| `MmQueryAddressProtect` | `0x829FA8BC` | no |
| `ExAllocatePool` | `0x829FAE1C` | no |
| `ExAllocatePoolTypeWithTag` | `0x829FAEDC` | no |
| `ExFreePool` | `0x829FAE0C` | no |
| `RtlFillMemoryUlong` | `0x829FA92C` | yes |
| `RtlCompareMemoryUlong` | `0x829FAE5C` | yes |

Source of the table: `data/platform.tsv` (the `runs` column). The ReXGlue code that was read for every rule below
is `sdk/src-bf/src/kernel/xboxkrnl/xboxkrnl_memory.cpp`, `xboxkrnl_rtl.cpp` and `src/system/xmemory.cpp` of the
private copy of Reborn v0.4.8-testing (commit 96ff0b1f). Since 22 Dec 2026 the rules are those of SDK 0.12, as Reborn
0.4.8.12 has it (`src/kernel/xboxkrnl/xboxkrnl_memory.cpp`, `src/kernel/memory.cpp`); "SDK 0.12" at the end says what
changed.

## The guest layout ReXGlue gives out

The game stores the addresses it gets and compares them (pool headers, physical ranges, page alignment), so every
address our entries give must be the one ReXGlue would give for the same calls in the same order.

### Heaps

The 32 bit guest space is cut into fixed heaps. A heap is a page table: one entry per page with the first page of
its region, the page count of the region, the protection given at allocation, the current protection and a state
(reserved, committed). An address belongs to the heap of its range:

| Range | Heap | Kind | Page | Size |
|---|---|---|---|---|
| `0x00000000` to `0x3FFFFFFF` | v00000000 | virtual | 4 KB | `0x40000000` |
| `0x40000000` to `0x7EFFFFFF` | v40000000 | virtual | 64 KB | `0x3F000000` |
| `0x7F000000` to `0x7FFFFFFF` | none (GPU writeback view) | | | |
| `0x80000000` to `0x8FFFFFFF` | v80000000 | xex | 64 KB | `0x10000000` |
| `0x90000000` to `0x9FFFFFFF` | v90000000 | xex | 4 KB | `0x10000000` |
| `0xA0000000` to `0xBFFFFFFF` | vA0000000 | physical | 64 KB | `0x20000000` |
| `0xC0000000` to `0xDFFFFFFF` | vC0000000 | physical | 16 MB | `0x20000000` |
| `0xE0000000` to `0xFFCFFFFF` | vE0000000 | physical | 4 KB | `0x1FD00000` |
| `0xFFD00000` and up | none | | | |

A seventh heap, the physical heap, covers physical addresses `0x00000000` to `0x1FFFFFFF` with 4 KB pages. No guest
address reaches it. It is the parent of the three physical heaps: every physical allocation first takes its pages
there, so vA0000000, vC0000000 and vE0000000 share one pool of 512 MB.

Heap by type, for allocations without an address: virtual 4 KB pages and smaller go to v00000000, larger to
v40000000; physical 4 KB and smaller to vE0000000, up to 64 KB to vA0000000, larger to vC0000000.

### Physical addresses

`MmGetPhysicalAddress` and the physical heaps use: vA0000000 gives `address - 0xA0000000`, vC0000000 gives
`address - 0xC0000000`, vE0000000 gives `address - 0xE0000000 + 0x1000`. Any other heap has no physical address
(ReXGlue returns `0xFFFFFFFF` inside, the import turns it into 0). So `0xE0000000` and `0xA0001000` name the same
physical page.

The host view of vE0000000 begins at the second page of physical memory, so every guest address is the base plus
itself (`native/README.md`). SDK 0.10 mapped it one page higher on Windows, which changed only where the host bytes
are, not any guest address.

### How a free range is found

- Sizes are rounded up to the page size of the heap, alignments up to the page size.
- Bottom up: from the lowest page of the range, in steps of the alignment, the first base whose pages are all
  free. After a taken page the search goes on at the next aligned page after it.
- Top down: from the highest aligned base that still fits, downwards in steps of the alignment.
- An allocation without an address in a virtual heap may not use the top of the heap: v00000000 gives out
  `0x00000000` to `0x2FFFFFFF` (the top 256 MB, from `0x30000000`, is the system heap), v40000000 gives out
  `0x40000000` to `0x70FFFFFF`.
- Physical heaps always search top down, in the parent heap, and then pin the same pages in their own table.

### What ReXGlue allocates before the game runs

`Memory::Initialize`, in this order:

1. v00000000: `0x00000000`, 64 KB, reserved and committed, no access.
2. Physical heap: `0x1FFF0000`, 64 KB, reserved, no access.
3. vC0000000: `0xC0000000`, 16 MB, reserved and committed, read and write (GPU writeback); physical
   `0x00000000` to `0x00FFFFFF`.
4. vA0000000: 0x340000 bytes, top down, reserved only: `0xBFCB0000` (physical `0x1FCB0000`).
5. v80000000: 0x40000 bytes, bottom up, committed: `0x80000000`; the value `0x2A6E3F38` is written at
   `0x8000001C`.

Then the loader maps the game image in the xex heaps, and ReXGlue's kernel takes its own objects (threads, events,
stacks) from the system heap and from `0x70000000` up. Those allocations are not ours and our entries never see
them, but they take pages from the same heaps. This is why our entries use ReXGlue's heaps while ReXGlue still runs
(below).

### The rules of each import

- `NtAllocateVirtualMemory(base *, size *, type, protect, region type)`: `X_STATUS_INVALID_PARAMETER`
  (`0xC000000D`) for a null pointer, a size of 0, a region type above 2, a type with none of commit, reserve and
  reset or with a bit that is not known (allowed: `0x60983000`), or reset with any other bit.
  `X_STATUS_INVALID_PAGE_PROTECTION` (`0xC0000045`) unless the protection names exactly one access, without an unknown
  bit and without a guard on "no access". Reset gives the rounded range back and changes nothing. With an address: the heap of that address must be virtual, its page size is used, the base is rounded down to
  it and the size up to it. Without one: 4 KB pages (64 KB with `X_MEM_LARGE_PAGES`), the size rounded up to
  64 KB, top down with `X_MEM_TOP_DOWN`. A negative size is negated first. Committed memory is zeroed unless
  `X_MEM_NOZERO` is set or the pages were already committed (with an address only). Failure is
  `X_STATUS_NO_MEMORY` (`0xC0000017`), a heap page size other than the one asked is `X_STATUS_ACCESS_DENIED`
  (`0xC0000022`). The base and size written back are the ones given out.
- `NtFreeVirtualMemory(base *, size *, type, region type)`: `X_STATUS_INVALID_PARAMETER` for a region type above 2 or
  a type that is not decommit alone or release alone. A base of 0, or one in no heap, is
  `X_STATUS_MEMORY_NOT_ALLOCATED` (`0xC00000A0`); a heap that is not virtual is `X_STATUS_INVALID_PARAMETER`.
  Decommit takes every page that the range touches; a size of 0 is success and nothing. Release with a size of 0 frees
  the whole region and writes its size back; the base must be the region's. Release with a size frees the pages of that
  range alone, and what is left before and after them become regions of their own. The base and size written back are
  whole pages. Failure is `X_STATUS_UNSUCCESSFUL` (`0xC0000001`).
- `NtQueryVirtualMemory(address, info *, type)`: type 0, 1 or 2, else `X_STATUS_INVALID_PARAMETER`. Writes the
  seven words of `MEMORY_BASIC_INFORMATION` in the Xbox byte order; the type is always `X_MEM_PRIVATE`.
- `MmAllocatePhysicalMemoryEx(flags, size, protect, min, max, alignment)`: 0 unless read only or read and write
  is asked. Page size 4 KB, 64 KB with `X_MEM_LARGE_PAGES`, 16 MB with `X_MEM_16MB_PAGES` (bits of the protect
  word). `min` and `max` are physical; they are clamped into the heap. Always top down.
- `MmFreePhysicalMemory(type, address)`: releases the region in the heap of the address.
- `MmQueryAddressProtect(address)`: the current protection as `X_PAGE_*` bits, 0 for no access.
- `ExAllocatePoolTypeWithTag(size, tag, zero)`: up to `0xFD8` bytes, a system heap block of size + 8 aligned to 64
  with an 8 byte header (byte 2 is `0xAA`, the tag at +4 in the Xbox byte order) and the address after the header;
  larger sizes get a block aligned to 4096 with no header. `ExAllocatePool` uses the tag `'None'`.
  `ExFreePool` frees the address itself when it is page aligned, else the address minus 8.
- `RtlFillMemoryUlong(dest, length, pattern)`: `length / 4` words of the pattern in the Xbox byte order.
- `RtlCompareMemoryUlong(src, length, pattern)`: 0 when the address or the length is not a multiple of 4, else the
  count of words (read in the Xbox byte order) equal to the pattern.

## How it is built

| File | What |
|---|---|
| `guest_space.h` | The constants (`X_STATUS_*`, `X_MEM_*`, `X_PAGE_*`) and the interface to the heaps and guest memory. |
| `kernel_memory.h`, `kernel_memory.cpp` | The twelve entries, on that interface. |
| `native_heap.h`, `native_heap.cpp` | Our own heaps: the page table, the search and the startup allocations above. |
| `page_changes.h` | The count of changes that can take memory away (Reborn 0.4.8.12's `rex::memory::HostPageChanges`): Reborn's guards keep "this page is live" while it has not moved. |
| `tests/` | Host tests without the game. |

The heaps are ours (`native_heap.cpp`), with the same rules as ReXGlue's. The host tests run the entries on them, and on
Windows a test runs the same calls on ReXGlue's own heaps and checks that every address and every result is equal. In the
program they work on the mapping of `native/`, and `port/app/src/bind_memory.cpp` binds the entries to the game's imports.
Until 23 December 2026 the entries could also be linked into Reborn's own build, on ReXGlue's heaps. That glue is gone
(docs/r2d/sweep.md).

## Host tests

```
cmake -S port/platform/core/memory/tests -B build/T-0035/host -G Ninja
cmake --build build/T-0035/host
build/T-0035/host/memory_tests
```

`memory_tests` needs only a C++20 compiler and runs on Windows and Linux. `rex_heap_diff` is built when
`-DREX_SDK=<path of sdk/src-bf/out/install/win-amd64>` is given, on Windows, with Visual Studio's clang: it makes
ReXGlue's own `rex::memory::Memory` and our native heaps and runs the same random calls on both.

## Results (21 Nov 2026)

Host tests pass on Windows and Linux; `rex_heap_diff` finds ReXGlue's heaps and ours equal for the directed tests
and 200000 random calls; in the game runs with our entries on, the client reaches the main menu and loads Wake
Island, and no call gets another answer than with ReXGlue. The numbers are in `swarm/reports/T-0035.md`.

## SDK 0.12

Read and compared on 22 Dec 2026 (`rex_heap_diff` is built with SDK 0.12's own heaps since then). What changed:

| Rule | SDK 0.10 | SDK 0.12, ours now |
|---|---|---|
| Release with a size | refused unless the base is the region's, then the whole region | the pages of the range, the rest stays |
| Decommit | the size alone rounded up | every page that the range touches |
| Bits of a type or a protection that do not exist | ignored | refused |
| `X_MEM_RESET` | went on with no operation | the rounded range, nothing else |
| Physical memory at a fixed address | the parent's pages again, even when partly in use | refused when some of them are in use |
| A physical view that cannot have the range | the parent's pages stayed taken | given back |
| Release of a free page | walked 4 G pages | refused, as ours did |

The game's own heap uses the first one: it gives back the end of a big block. With SDK 0.10 those pages stayed taken.

Not taken over: the pool of SDK 0.12 (`ExAllocatePool`: its units are 32 bytes, with a descriptor for the title and
one for the system), and `title_memory_mb` (480), a budget that `MmQueryStatistics` and the allocations of the title are
counted against. The addresses of pool blocks differ for that reason. No game code depends on them (GUESS: the game
calls the pool from two places, and no run has reached them).

VERIFIED on Windows, 22 Dec 2026: `rex_heap_diff` 200,000 of 200,000 random calls equal; the hash of the first 20,000
calls is `BFCD1449F79C4A68` on both sides.

## Known differences and oddities

- SDK 0.10 took a page number one past the end of a table in `AllocFixed`, `QueryRegionInfo` and `QueryProtect`, and
  read or wrote behind it. Ours always refused it, and SDK 0.12 does so too.
- `NtProtectVirtualMemory` is not one of the twelve. ReXGlue's `Protect` takes the old protection from the host
  page; our native heap takes it from the page table. Only the entries of this group use it, and they never ask
  for it.
- `RtlCompareMemoryUlong` and `RtlFillMemoryUlong` read and write guest memory of any heap without a check, as
  ReXGlue does.
