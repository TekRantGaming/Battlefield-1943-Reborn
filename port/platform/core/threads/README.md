# Platform core: the threads group (task T-0037)

Our PC code for the game's kernel calls of thread creation, exit, resume, priority, affinity, delay and yield,
the process type, and the object reference and handle calls. Plan: `docs/platform-core.md` ("Order" 4).
`port/app/src/bind_threads.cpp` binds them to the game's imports. `NtClose` and `NtDuplicateObject` also answer the sync
group's handles, and they close a timer of the time group (task T-0109, "Timers").

Until 23 December 2026 the same entries could also be linked into Reborn's own build on ReXGlue, behind a switch
(`rexglue_binding.cpp`, `*.cmake`). That glue is gone (docs/r2d/sweep.md, "Old glue"). Where this page still speaks of a
switch, of the binding or of what goes to ReXGlue, it speaks of that build. In our program every switch is on.

## Files

| File | What |
|---|---|
| `threads_entries.h`, `threads_entries.cpp` | The 15 entries, the layouts of the processor control region and the thread block, and `Runtime`, what a thread runtime must give. No ReXGlue. |
| `sync_handle_close.h` | The close that the binding installs for a handle of the sync group's block: a timer in the time group, else in the sync group. |
| `host_sleep.h`, `host_sleep.cpp` | The host sleep of SDK 0.12 (task T-0251): a high resolution waitable timer on Windows, nanosleep on Linux. No ReXGlue. |
| `tests/threads_tests.cpp`, `tests/host_runtime.h` | Host tests without the game and without ReXGlue, with real host threads. |
| `tests/host_sleep_tests.cpp` | Host tests of the host sleep on the real clock (T-0251). |
| `tests/timer_close_tests.cpp` | Host tests of the close of a timer, on the real timer service and dispatcher. |
| `tests/run.ps1`, `tests/run.sh` | Build and run them on Windows and on Linux (WSL). |

## The design

The entries own every step that ReXGlue's entry does on guest memory and in its arguments: the stack size rule,
the process and the handle or object the creation gives back, the suspend count that goes out, the guest
priority byte and the host class it maps to, the processor of an affinity mask and where it is written, the delay's
time arithmetic and its order of APC delivery, sleep and termination checks, the process type read from the
processor control region, the handle range routing, the type check of `ObReferenceObjectByHandle` and Reborn's
stale handle fix of `ObDereferenceObject`.

What needs a host thread that runs guest code goes through `Runtime`. Inside Reborn that is ReXGlue's `XThread`,
since the rest of ReXGlue (APCs, file and network completion, the sync binding's job thread check) still finds
the current thread through `XThread::GetCurrentThread`. A thread made without it would break those paths. So
creation, exit, the host side of resume and the handle table stay ReXGlue's until our runtime (task T-0098)
takes them over; `tests/host_runtime.h` shows a runtime without ReXGlue that the entries already work with.
Choice made unattended, the recommended path of `docs/platform-core.md` (design rule 4: return codes as ReXGlue
gives them today).

Handles: threads made through ReXGlue get ReXGlue's handles (0xF8000004 and up). The threads group's block
0xF5000000 to 0xF5FFFFFC is what the host runtime gives, and what our runtime will give. A handle of the sync
group's block 0xF4000000 to 0xF4FFFFFC goes to the sync group (`SyncHooks`, set by the binding when the sync
switch is on); every other handle goes to the runtime, so to ReXGlue's table in the game (design rule 3).

## The entries

| Entry | What it gives, as ReXGlue (or Reborn) does |
|---|---|
| `ExCreateThread` | The title process, or the system process with a warning for flag 2. Stack 0 takes the executable's; then rounded up to 4 KB, 16 KB at least. On success the handle out gets the KTHREAD address for flag 0x80, else the handle, and the thread id out its id. A failure is returned with nothing written. |
| `ExTerminateThread` | `XThread::Exit` of the calling thread. Does not return. |
| `NtResumeThread` | The resume status, and the previous suspend count written (0 when the handle is not a thread, with `X_STATUS_INVALID_HANDLE` and a warning). |
| `KeResumeThread` | The same by KTHREAD address, without the count. |
| `KeSetBasePriorityThread` | The previous host priority class (not the guest increment), then the guest byte set to the increment clamped to 0 to 31 and the host class picked from it. 0 when the address is not a thread. |
| `KeSetAffinityThread` | `X_STATUS_INVALID_PARAMETER` for a mask of 0 or with a bit above the six processors, nothing written; `X_STATUS_INVALID_HANDLE` with a warning when not a thread; else `1 << current cpu` out, the highest processor of the mask written to the KTHREAD and to that thread's PCR, and the host affinity set. |
| `KeDelayExecutionThread` | SDK 0.12's rules (T-0251, below): when alertable and a user APC is queued, the APCs and `X_STATUS_USER_APC` at once. Else the interval read without a check of the pointer, relative ticks scaled and rounded up to microseconds, then an alertable sleep (`X_STATUS_USER_APC` when an APC ended it, then APCs again), or a yield and a sleep, or for 0 a 100 us sleep or a yield. |
| `NtYieldExecution` | A yield, 0. |
| `KeGetCurrentProcessType` | `processtype_value_in_dpc` of the PCR while `dpc_active`, else the current thread's `process_type`. |
| `ObReferenceObjectByHandle` | The pseudo handle 0xFFFFFFFE is the calling thread. `X_STATUS_INVALID_HANDLE` when not found, `X_STATUS_OBJECT_TYPE_MISMATCH` (no reference taken) when a type object is given and does not match one of the five types ReXGlue checks, else a handle reference taken and the guest object written. |
| `ObDereferenceObject` | Always 0. Nothing for 0xDEADF00D and 0 (Reborn adds 0). A guest object of the sync group is left alone (new, see below). Reborn's fix: the release happens only when the object found owns that guest pointer and its first handle still names it, with Reborn's warnings (20 of each) and its `BF_HANDLE_TRACE=1` line. |
| `NtDuplicateObject` | The new handle, or 0xFFFFFFFF and `X_STATUS_INVALID_HANDLE`; option 1 removes the source whatever the result. A handle of the sync group's block is duplicated there, also one of a timer. |
| `NtClose` | A timer's handle to the time group's close, another sync handle to the sync group's; else `ObjectTable::ReleaseHandle` (no pseudo handles). |
| `ObReferenceObject`, `ObIsTitleObject` | ReXGlue has stubs: the warning `__imp__<Name> STUB` and r3 left as it was. Kept. Neither ran in a recorded scenario (`data/platform.tsv`). |

## Oddities kept, and where ours differs

- `KeSetBasePriorityThread` returns the host class value (`-2` to `2` on Windows, `1` to `32` on Linux), not the
  previous increment, because ReXGlue's `QueryPriority` reads the host thread.
- `KeDelayExecutionThread` compares the guest increment with the host constant `kBelowNormal` (-1 on Windows, 8 on
  Linux), so on Linux a 0 ms delay at increment 0 sleeps 100 us where Windows yields.
- An absolute (positive) delay is 0, SDK 0.10's rule, where SDK 0.12 waits until that time. The game never
  passes one (below, "SDK 0.12's delay").
- `KeSetAffinityThread` follows SDK 0.12 since 22 Dec 2026. SDK 0.10 cut the mask to 8 bits and gave the next of six
  processors in turn for a mask with no bit left; no thread gets a processor in turn any more. The loader's threads
  take theirs from the creation flags, else their maker's (`docs/loader-start.md`).
- `1 << cpu` with a cpu byte of 32 or more is undefined in ReXGlue and wraps on x86; ours masks the shift by 31,
  the x86 result.
- `KeResumeThread`, `KeSetBasePriorityThread` and `KeSetAffinityThread` take only an object that is a thread.
  ReXGlue casts whatever `GetNativeObject` finds to `XThread`, which is undefined for any other kind.
- `ObDereferenceObject` on a guest object the sync group marked (`BFS\0` at +8): ReXGlue's `GetNativeObject` would
  make an object of its own for that header and mark it as ReXGlue's, so later calls on it would go to ReXGlue.
  Ours leaves it alone. Only a pointer that is not a reference taken by `ObReferenceObjectByHandle` can be one.
- `NtDuplicateObject` and `NtClose` of a sync handle: ReXGlue does not know these handles (invalid, nothing
  closed). Ours duplicates and closes them in the sync group. Without a place for the new handle none is made. In a
  build on ReXGlue sync handles exist only with `BF_PLATFORM_CORE_SYNC_HANDLES`, which is off there; the program
  without ReXGlue has it on.
- `ObReferenceObjectByHandle` of a sync handle is refused as ReXGlue refuses it: the sync group has no
  reference count of its handles yet.

## SDK 0.12 of Reborn 0.4.8.7 (task T-0246)

Row K16 of docs/move-0487.md: 0.4.8.6 stopped a sleep's end from spinning on Windows; SDK 0.10 never spun. Ours
does not spin either: the host sleep (`host_sleep.cpp`) spins only when the timer ended early, as SDK 0.12 with
Reborn's patch, and the loader's own sleeps are `std::this_thread::sleep_for`. VERIFIED by reading.

## SDK 0.12's delay (task T-0251)

SDK 0.12's `KeDelayExecutionThread_entry` and `KernelThread::Delay` (`kernel_thread.cpp`, `object.cpp`,
`threading_win.cpp`, `threading_posix.cpp` of local/reborn, Reborn 0.4.8.7) differ from SDK 0.10's in four rules.
What the game passes was measured first, then each rule was built or written down.

What the game passes, statically: the only call of the import is in SleepEx (0x827E43E8). It passes `ms * -10000`
for a count of milliseconds (0 for 0) and 0x8000000000000000 for INFINITE (-1), never a positive (absolute) time.
SleepEx is called by Sleep (0x827D81D8, not alertable, 19 call sites) and by 0x827D81A0 (alertable as asked), which
0x827B99E8 (alertable, a tail call), 0x827B9FF0 (alertable, 1 ms in a wait loop) and 0x8280D4E8 (not alertable)
call. VERIFIED (read every call of the
thunk 0x829FAF9C and of these functions in the generated code of local/reborn).

In the game, one run of `two_clients` (Guadalcanal, 8 bots, a server and two clients, 420 s,
4 Dec 2026 02:00 to 02:08 UTC, run `t0251_two_20261204T020034`, seat 2) on a private copy of Reborn 0.4.8.7
(`local/T-0251/reborn`, not committed) with a trace of the import in its `bf/src/dev_io_stats.cpp`
(`BF_DELAY_TRACE=1`). The host log shows exactly the two expected players, and the server log the bind of
`0.0.0.0:1003 at 127.0.0.41:1003` and no later one. The trace counts every call until its last 30 s summary:
54,626 calls in the three games (21,096 main client, 16,244 second client, 17,286 server), all processor mode 1,
all relative whole milliseconds (1, 10 to 16, 20, 50 and 100 ms). None was 0, INFINITE, absolute or under a
millisecond. 110 were alertable (1 ms and 10 ms, the two clients), none with a user APC queued at entry, all with
result 0. VERIFIED (run, logs read).

| Rule of SDK 0.12 | Reached | Ours |
|---|---|---|
| Microseconds, rounded up after the scale (`DelayFromTicks`), at most 0xFFFFFFFE ms | Every call. With the time scale at 1 (SDK 0.12 sets only 1.0) the game's whole milliseconds give the same length; the change shows only for INFINITE (cut to 0xFFFFFFFE ms, no longer the wrap of SDK 0.10), which the run did not pass. Built anyway, since every call goes through it and the new sleeps take microseconds. | Built: `delay_us_from_ticks`, through `Runtime::scale_relative_ticks`. |
| An absolute (positive) time waits until that guest time | Never: the game's one caller cannot pass one (above), and the run saw none. | Written down, not built: 0, SDK 0.10's rule. |
| A user APC already queued ends an alertable delay at once (`HasPendingAPCs`) | The game makes alertable delays (above); 110 in the run, none with an APC queued at entry, so the rule did not change the run. | Built: `Runtime::has_pending_user_apcs`; the APCs and `X_STATUS_USER_APC` with no sleep and no read of the interval. |
| A high resolution timer (`SleepFor`, `AlertableSleep`), and a yield before a sleep that is not 0 | Every sleep that is not 0. | Built: `Runtime::sleep_for_us` and `alertable_sleep_for_us`, on `host_sleep.cpp` in the binding. |

The new calls of `Runtime` have defaults made of the old ones, so the runtimes of other folders (`port/loader/start`,
`port/app`) build and behave as before: no APC is ever queued, no scale, `sleep_us` while the microseconds fit in 32
bits, whole milliseconds rounded up for an alertable sleep. Those runtimes deliver no APCs today, so the first
default is right for them; the sleep there stays `std::this_thread::sleep_for`, not a high resolution timer.
Proposal swarm/proposed/T-0251-1.md.

The binding (SDK 0.10's ReXGlue, Reborn 0.4.8) gives all four: the pending check reads the user APC list and
`apc_disable_count` of the KTHREAD under its APC lock, as both SDKs do; the scale is
`Clock::ScaleGuestDurationFileTime`; the sleeps use `host_sleep.cpp` on Windows, and SDK 0.10's `AlertableSleep` on
Linux, which needs ReXGlue's own wake of a thread. `sleep_for_us` sleeps alertable to the end and checks the title's
termination after each wake, as `KernelThread::SleepFor` does. The 100 us sleep of a 0 delay at a low priority is
now a real 100 us sleep, as in SDK 0.12, where SDK 0.10 gave `::Sleep(0)` on Windows. Checked: the binding compiles
against SDK 0.10's headers with THREADS alone, with SYNC, and with SYNC, FILES and TIME (clang, the flags of the
bf-dev build of local/reborn-048), and SDK 0.10's rexruntime.dll exports the four ReXGlue calls it adds. Not built
into a game: the swap of our code on Reborn 0.4.8.7 waits for task T-0234.

Not part of the four rules, found on the way: SDK 0.12 writes the thread's CPU time in milliseconds to KTHREAD+0x58
(`kernel_time`, `WriteKernelTime`) in every delay, yield and wait. The game reads KTHREAD+0x58 in eight functions
(below, "What the game reads itself"). SDK 0.10 never wrote it, so the game read 0 there. Proposal
swarm/proposed/T-0251-2.md, task T-0255: the game's behaviour does not depend on that word, so our entries keep
writing nothing (below, "The thread's CPU time at KTHREAD+0x58").

## Timers

Task T-0109. A timer of the time group (T-0085) has a handle in the sync group's block, so `is_sync_handle` is
true for it. `close_sync_group_handle` gives it to
`bf::platform::time::nt_close_timer`, which stops the timer and then gives the sync object back. Closed only in
the sync group, the timer kept a pointer to the freed object and wrote to it when it fired.

- The close asks `nt_close_timer` directly and takes its "not a timer" answer. It does not ask `is_timer` first:
  another thread could close the handle between the two calls.
- A duplicate of a timer's handle is the same timer, and the timer ends with its last handle. `NtDuplicateObject`
  with option 1 closes its source through the same function.

## What the game reads itself

Item 2 of the task. The recompiled code reads the PCR at `r13` directly, outside the imports: 45 loads in 39
functions of `bf/generated/default`, no stores. VERIFIED (scanned every `(r13)` access of the generated code of
the private copy, `local/reborn`).

| PCR offset | Field | Functions | Then reads |
|---|---|---|---|
| 0x000 | `tls_ptr` | 15 (for example sub_82651FF0, sub_8262C620, sub_825562B0) | the static TLS block |
| 0x100 | `prcb_data.current_thread` | 17 (for example sub_8217C468, sub_827D81E0, sub_827D7A90) | KTHREAD+0x58 (eight of them), +0x14C `thread_id` (sub_827D81E0), +0x160 `last_error` read and written (sub_827D7A90, sub_827D7AA8, sub_827D7AE0) |
| 0x10C | `prcb_data.current_cpu` | 10 (for example sub_827EA010, sub_827E7F40) | |
| 0x150 | `prcb_data.dpc_active` | 3 (sub_827D7A90, sub_827D7AA8, sub_827D7AE0, before the last error) | |

So the PCR and the thread block must stay as ReXGlue's `XThread::Create` lays them out, and the affinity entry
must keep `current_cpu` of the PCR in step, which it does. KTHREAD+0x58 is `unk_58` in ReXGlue's layout, which
`InitializeGuestObject` never writes, so the game reads 0 there. VERIFIED (read `xthread.cpp`). What the game
does with it: the next section.

## The thread's CPU time at KTHREAD+0x58

Task T-0255. SDK 0.12 (Reborn 0.4.8.7) writes the calling thread's CPU time in milliseconds to its own KTHREAD+0x58
(`X_KTHREAD::kernel_time`) at the start of `KernelThread::Delay`, `NtYieldExecution`, and the waits `Wait`,
`SignalAndWait` and `WaitMultiple` (after the stop check, at most once a millisecond of the steady clock), and when
the thread exits. `WriteKernelTime` writes only the thread that calls it (`GetBoundCurrentThread`). VERIFIED (read
`kernel_thread.cpp` lines 532 to 558 and 1088 to 1093, `object.cpp`, `xboxkrnl_threading.cpp` of local/reborn/sdk).
Our entries follow SDK 0.10 and write nothing, so the word stays 0. Decision: they stay so. The trace below shows
that the game behaves the same with either.

The eight readers are all in the Direct3D library: the shared poll of a GPU wait and its end, and six waits that
use them. VERIFIED (scanned every `lwz rN,256(r13)` of the generated code and the loads from that register, then
read the instructions of each).

| Function | What it does with KTHREAD+0x58 |
|---|---|
| fn_82160850 (`D3DDevice_Present`), fn_82164870, fn_82164EA0, fn_821659B0 (the frame throttle), fn_8217C468, fn_8217CF20 | Fills a wait record on its own stack once, before its wait loop: +0 the device, +4 the kind of block, +8 the fence word the GPU writes, +12 and +16 the word at KTHREAD+0x58, +20 the time base (`mftb`). Then loops on fn_8216B640 until the wait ends or the poll returns 0, then calls fn_8216B578 once. Each loop calls nothing but fn_8216B640. |
| fn_8216B640 (the poll) | Reads the word as `now` each poll. When the fence word moved since the record's +8, or the device's owner thread (+10888) is this thread and +11008 is set, it stores `now` at +12. When `now - record[+12]` is 5000 or more (unsigned), it calls fn_8217C108, D3D's hung GPU report: DbgPrint, then with a handler at device +13432 either nothing (a global set: the poll stores `now` at +12 and goes on) or the device marked so every wait ends and a crash dump named `crashdump.pix2` asked for; without one, a break into the debugger (`twi`). Else it returns 1. |
| fn_8216B578 (the end) | Passes `now - record[+16]` in r6 to the device's block callback (+13436), with the block kind in r4 and the time base difference times +21592 times 1000.0 in f1. |

Why the write changes nothing:

- Within one wait the word cannot change. The record lives on the waiting thread's stack and is filled from the word
  just before the loop. SDK 0.12 changes the word only in that same thread's own delay, yield or wait, and the loop
  makes none: its guest calls are fn_8216B640, fn_827D81E0 (reads `thread_id` at KTHREAD+0x14C) and fn_8217C108,
  which is behind the 5000 test. Reborn 0.4.8.7's hook of fn_8216B640 (`bf/src/frame_rate.cpp`) yields or sleeps
  through the host (`SwitchToThread`, `sched_yield`, a waitable timer, the command processor's signal wait) and
  `KernelThread::CheckStop`, none of which writes the word, and its hook of fn_821659B0 (`bf/src/frame_throttle.cpp`)
  only changes the fence it waits for. So `now - record[+12]` and `now - record[+16]` are 0 in every poll and at the
  end, with SDK 0.10 (0 minus 0) and with SDK 0.12 (the same CPU time minus itself). VERIFIED (read the six loops,
  the poll, the end, and both hooks).
- So fn_8217C108 never runs from a wait under either SDK. It is "not seen running" in any recorded scenario
  (data/coverage.tsv), which fits. VERIFIED (read).
- The block callback ignores r6. The game sets it once: `D3DDevice_SetBlockCallback` (0x8216BD20), called at
  0x82592B34 in fn_825927C8 with 0x82583618. That function reads only r4 and two globals, and every case of its jump
  table returns (`src/render/c0533/misc.cpp`). Only the setter writes +13436 (our C++ of it in `src/d3d/c1087` and
  the render layer's entry store what the game passes); Reborn's code does not. VERIFIED (read). That r6 is the
  callback's thread time argument is a GUESS from the Xbox 360 call rules; it does not matter here.

A caution for later work: if a hook or a swapped function ever made a guest delay, yield or wait inside one of these
loops, the word would advance under SDK 0.12's rule, and after 5000 ms of the thread's CPU time with no fence
progress fn_8217C108 would mark the device hung and end every wait. Keeping the word at 0 rules that out. Our render
layer's fence wait (`port/app/src/bind_frame.cpp`, `wait_for_fence`) has no hang report either.

## Tests

`powershell -NoProfile -File port/platform/core/threads/tests/run.ps1` (Windows) and
`sh port/platform/core/threads/tests/run.sh [--sanitize]` (Linux, WSL). Both then run `timer_close_tests`
(648 checks, T-0109): a periodic timer closed through `NtClose` fires no more and its handle is given out
again, a close before the due time, duplicates with and without option 1, other handles as before, and 200 closes of
firing timers. Before it, `host_sleep_tests` (T-0251): sleeps of 1 us to 15 ms are never shorter than asked, the median of
1 ms sleeps is printed (1.03 ms before the game run of T-0251, 5 to 31 ms with the CPU at 100%, so not
checked), the timer never fell back, and on Windows an alertable sleep ends early with
true for a host APC queued before it or by another thread. The first program has 209 checks: the processor
of a mask and priority classes, creation (stack rule, flags 0x80 and 2, a failure), suspended start and resume, exit codes,
unknown handles and kinds, priority and affinity with their guest writes, every delay path of SDK 0.12 (T-0251:
SDK 0.12's own values of `DelayFromTicks`, the scale before the rounding, relative, under a millisecond, 0, absolute,
INFINITE and the longest, the two below normal constants, alertable with and without an APC, a queued APC with no
sleep, and the defaults of a runtime without the new calls), the process type, references with the type
check, Reborn's two stale handle cases and its trace line, the sync mark, duplicate and close with and without
the sync group, the two stubs, and a stress of 4 threads making 100 threads that reference and dereference
themselves.
