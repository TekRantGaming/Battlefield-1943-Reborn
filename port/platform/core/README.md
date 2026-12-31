# Platform core: the handle range

The groups `files`, `memory`, `sync`, `system`, `threads` and `time` answer the game's kernel imports in place of ReXGlue. Each
has its own page. The plan and its design rules are in `docs/platform-core.md`. This page holds what they share: which group a
handle belongs to.

## The handle range

ReXGlue's handle table (`sdk/src-bf/src/system/util/object_table.cpp`, read at 96ff0b1f):

- A handle is `XObject::kHandleBase + slot * 4` with `kHandleBase = 0xF8000000`. Slot 0 is never given. The
  table starts with 16384 slots and doubles when full. A free slot is searched from the last one freed.
- A lookup computes `(handle - 0xF8000000) >> 2` in 32 bits and takes it only when it is below the table's
  capacity. `0xFFFFFFFF` is the current process, `0xFFFFFFFE` the current thread (`TranslateHandle`).
- So a handle of that table is 0xF8000004 or above. The kernel state of our program (`port/loader/start`) follows the same rule
  for its threads and modules.
- Reborn's own sources (`bf/src`) give out no handles of their own. VERIFIED (searched).

The groups take handles from **0xF2800000 to 0xF7FFFFFC** (multiples of 4), one block for each, so a call that takes a handle
knows the owner from the value alone. No two blocks overlap:

| Group | First handle | Last handle | Where it stands |
|---|---|---|---|
| XAM users (the achievement enumerator) | 0xF2800000 | 0xF2FFFFFC | `port/app/src/bind_xam.cpp`, `kAchievementShift` |
| XAM system (enumerators) | 0xF3000000 | 0xF3FFFFFC | `port/platform/net/xam_system/enumerators.h`, `kHandleFirst`, `kHandleLast` |
| sync (events, semaphores, mutants, timers, notice listeners) | 0xF4000000 | 0xF4FFFFFC | `sync/sync_core.h` |
| threads | 0xF5000000 | 0xF5FFFFFC | `threads/threads_entries.h`; the program's threads have handles of the kernel state |
| files | 0xF6000000 | 0xF6FFFFFC | `files/files.h` |
| nobody | 0xF7000000 | 0xF77FFFFC | was kept for the timers, which are objects of the sync group |
| net sockets | 0xF7800000 | 0xF7FFFFFC | `port/platform/net/sockets/socket_table.h` |

A group that gives handles later takes a new block below this range and adds its row here. The XNet group answers one fixed
session handle, 0xCAFEDEAD (`port/platform/net/xnet/xnet_core.h`), which is outside every block.

`NtClose` and `NtDuplicateObject` (`port/app/src/bind_threads.cpp`) and the waits (`bind_sync.cpp`) send a handle to its group by
this table.
