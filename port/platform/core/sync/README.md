# Platform core: the sync group (task T-0036)

Our PC code for the game's kernel calls of critical sections, spin locks, IRQL, critical regions, TLS, events,
semaphores, mutants and waits. It answers them on guest memory in the Xbox byte order with the results ReXGlue
gives, so ReXGlue's kernel emulation is not needed for them. Plan: `docs/platform-core.md`. The rules are those of
SDK 0.12, the ReXGlue of Reborn 0.4.8.12 ("SDK 0.12" below); the group was first written after SDK 0.10.

## Files

| File | What |
|---|---|
| `sync_core.h`, `sync_core.cpp` | The object model: one dispatcher (one lock, as the kernel's dispatcher lock) for every event, semaphore, mutant and wait, guest objects marked in their header, handles in our range, the `Parker` a thread blocks on. No ReXGlue. |
| `sync_entries.h`, `sync_entries.cpp` | The 32 kernel entries, on guest memory. No ReXGlue. Each says where it differs from ReXGlue. |
| `tests/sync_tests.cpp`, `tests/run.sh`, `tests/run.ps1` | Host tests with real threads, without the game. |

Until 23 December 2026 the same entries could also be linked into Reborn's own build on ReXGlue, behind a switch
(`rexglue_binding.cpp`, `*.cmake`). That glue is gone (docs/r2d/sweep.md, "Old glue"). Where this page still speaks of a
switch, of the binding or of what goes to ReXGlue, it speaks of that build. In our program every switch is on.

## The entries

Ours with the switch on (23): `RtlInitializeCriticalSection`, `RtlInitializeCriticalSectionAndSpinCount`,
`RtlEnterCriticalSection`, `RtlTryEnterCriticalSection`, `RtlLeaveCriticalSection`, `KfAcquireSpinLock`,
`KfReleaseSpinLock`, `KeAcquireSpinLockAtRaisedIrql`, `KeReleaseSpinLockFromRaisedIrql`,
`KeRaiseIrqlToDpcLevel`, `KfLowerIrql`, `KeEnterCriticalRegion`, `KeLeaveCriticalRegion`, `KeTlsAlloc`,
`KeTlsFree`, `KeTlsGetValue`, `KeTlsSetValue`, and for guest objects of the types we own (events 0 and 1,
semaphores 5) `KeSetEvent`, `KeResetEvent`, `KeInitializeSemaphore`, `KeReleaseSemaphore`,
`KeWaitForSingleObject`, `KeWaitForMultipleObjects`.

By handle (9): `NtCreateEvent`, `NtSetEvent`, `NtClearEvent`, `NtCreateSemaphore`, `NtReleaseSemaphore`,
`NtCreateMutant`, `NtReleaseMutant`, `NtWaitForSingleObjectEx`, `NtWaitForMultipleObjectsEx`. A handle in our
range is ours; any other handle goes to ReXGlue's entry with the registers unchanged. The three create
entries give handles of our range only with `BF_PLATFORM_CORE_SYNC_HANDLES` also defined (see below).

These are the sync imports of `data/platform.tsv` (group threads) with a caller. `KeInitializeEvent`,
`KePulseEvent`, `NtPulseEvent` and `NtSignalAndWaitForSingleObjectEx` are not imported by the game, so they
are not written. VERIFIED (read `data/platform.tsv`).

## How a call is answered

- Guest objects. ReXGlue makes a native object for a guest header on first use and marks the header with
  `'REX\0'` in `wait_list_flink` and its handle in `wait_list_blink` (`XObject::GetNativeObject`). We do the
  same with `'BFS\0'` and our object id. An object belongs to its address and its type: a mark that came with a copy
  of another header, or a header whose type changed, gets a new object, and who waits on the old one goes on
  waiting. A header of a type we do not own (threads 6, timers 8 and 9, guest mutants 2, and the rest) is not
  answered here (`Answer::forward`): the binding asks the group that owns it. So it does with a wait on many objects
  that holds one of those.
- The critical section waits on its own address as an auto reset event, made from its header type. The event only
  wakes. Who owns the section next is decided by a permit: the owner that leaves a section with waiters writes 1 to
  the header's signal state, and the thread that changes it back to 0 has the section. A thread that waits looks for
  the permit for 4 us before it sleeps, about what going to sleep and waking up cost.
- The calling thread is the KTHREAD at `PCR + 0x100` (`prcb_data.current_thread`), the value ReXGlue writes
  there for every guest thread (`xthread.cpp`). Spin lock owners are the PCR address, as in ReXGlue.
- TLS: the slot bitmap of the KPROCESS, the TLS block at `KTHREAD + 0x68`, the TLS spin lock of
  KernelGuestGlobals. These are all guest memory, so our entries and any ReXGlue code that takes the same
  lock work together.
- Blocking: every wait parks on its thread's `Parker`. In the binding it is an auto reset event of the
  runtime waited on alertable when the guest asks, so the APC hint of `XThread::EnqueueApc` ends an
  alertable wait as before (`kStatusUserApc`, then `XThread::DeliverAPCs`). A negative timeout is a length, a
  positive one the time of day the wait ends. It becomes milliseconds rounded up, so a wait never ends early, then
  the guest clock scale and Reborn's job thread floor apply. A look without a wait never goes to the host. Around a
  wait `XThread::CheckTitleTermination` runs, and `MaybeYield` after a timeout.
- Names compare without case. A create call that names an object which exists opens it when the attributes hold
  `OBJ_OPENIF` (0x80, what the game's library passes, sub_827E5A10): a handle of its own to the same object and
  `STATUS_OBJECT_NAME_EXISTS`. An object of another kind gives `STATUS_OBJECT_TYPE_MISMATCH`, and without the flag
  the answer is `STATUS_OBJECT_NAME_COLLISION`; both write a handle of 0. The name goes with the last handle.

## What needs no lock, and why

Counted in a match on Wake Island (24 December 2026, 170 s, 16 bots): the game sets an event 9.2 million times, 54,000 a
second. Each time it posts a job it sets the events of all its job threads (sub_826070B8), asleep or not. 0.9 million of
those sets woke a thread. Every one took the one lock twice, to look up its handle and to set, and asked all ten waits in
progress whether they could end now. Five threads at once needed 286 ns for a set. Now it is 7 to 11 ns:

- A handle is looked up in a table whose parts never move, without the lock.
- A set of an event that is set does nothing. Who waits for an event takes it, so an event that is set has nobody to
  wake. What the caller stored before the set must still be seen by the thread that takes the event: both sides have a full
  fence, the set before it looks, the wait and the reset after they have changed the state.
- A set of an event that is not set asks only the waits on that event, and none if there is none.
- A thread is woken after the lock is free. Before, it woke up only to wait for the lock its waker held. So a wake can
  arrive after the wait has ended for another reason, and a parker may be needed after its thread has ended: `host_parker`
  hands them on to later threads and never frees one.

## Choices made unattended, and why

1. `BF_PLATFORM_CORE_SYNC_HANDLES`, off by default. ReXGlue's XAM, file and network code signals an event by
   its handle in ReXGlue's table (`KernelState::CompleteOverlappedEx`, `xam_msg.cpp`, `xam_net.cpp`,
   `xboxkrnl_io.cpp`). An event handle of our range would never be signalled there and the game would hang.
   `NtClose`, `NtDuplicateObject` and `ObReferenceObjectByHandle` (threads group, and `NtClose` is replaced
   by Reborn) do not know our handles either. So with only `BF_PLATFORM_CORE_SYNC` the create entries go to
   ReXGlue and every handle stays ReXGlue's; the code for our handles is written and tested, and turns on
   when those callers move. Recommended: the threads group (T-0037) routes `NtClose` and the Ob calls through
   `nt_close` and then turns this on for builds without the other ReXGlue groups.
2. `lock_count` of a critical section is kept in the Xbox byte order (design rule 2). ReXGlue keeps it in host
   order. Only these five entries touch it, so the two never meet in one build. `-1` and `0`, the values a
   game's static data holds, are the same in both orders.
3. `apc_disable_count` stays in host order, because ReXGlue's `DeliverAPCs` reads it.
4. The guest signal state is not written after an object is made, as in ReXGlue, whose state lives in the
   native object. Game code that reads the header sees the same values as today. The permit of a critical section is
   the one exception, there and here.
5. Our handles are `0xF4000000` to `0xF4FFFFFC`, the sync group's block of the range T-0034 picked
   (`port/platform/core/README.md`, "The handle range"), below ReXGlue's `0xF8000000`
   (`XObject::kHandleBase`, and its table only grows upward).

## ReXGlue behaviour kept on purpose (oddities)

- `KeSetEvent`, `KeResetEvent` return 1, and `NtSetEvent` writes 1 as the previous state, whatever the state
  was (`XEvent::Set` returns 1).
- `KeReleaseSemaphore` returns 0 when the release passes the limit, and changes nothing.
- `NtReleaseSemaphore` writes the previous count (0) even when the handle is wrong.
- `KeTlsFree` returns 1 even for a slot of 256 or more.
- A critical section whose header type is 0 (never initialized, zero data) gets a manual reset event, as in
  ReXGlue, which would let a second waiter through. Not seen; noted.

## SDK 0.12

Read against `xboxkrnl_threading.cpp`, `xboxkrnl_rtl.cpp` (the critical sections are there), `dispatcher.cpp`,
`object_table.cpp` and `object_lookup.h` of Reborn 0.4.8.12 (22 Dec 2026). What changed here with it:

| Rule | SDK 0.10 | SDK 0.12, ours now |
|---|---|---|
| Timeouts | cut to whole milliseconds, a positive one was 0 | rounded up, a positive one is a time of day |
| Critical section | the event hands the section over | the permit does, the event only wakes |
| Spinning in `RtlEnterCriticalSection` | the whole count | ends as soon as another thread waits |
| `KeInitializeSemaphore` on a marked header | kept the old object and its count | a new semaphore |
| A header whose type changed | kept the old object | a new object |
| `KeTlsGetValue` one slot past the end | read it | 0 |
| A named object that exists | the same handle again | a handle of its own, only with `OBJ_OPENIF` |

Not taken over, since the game cannot see it or it needs a group that is not here:

- A mutant whose owner ended: there the next wait answers 0x80 on Windows, here it stays owned. The entries learn
  nothing of a thread's end.
- `KeWaitForSingleObject` on an address that holds no object answers 0x80 there, and a wait on many with an unknown
  object or handle 0xC000000D. Here such a wait goes to the forward, so its answer is the host's.
- A user APC that is queued before the wait goes first there, before an object that is signalled.
- `ObReferenceObjectByHandle` takes a reference to the object there, one to the handle here. The game calls it at
  five places, all for a thread.

## Known gaps

- A wait on our objects and ReXGlue's together goes to ReXGlue, which then makes its own object for ours. It
  is logged. The one `KeWaitForMultipleObjects` call site (in sub_827E7FF0) waits on two objects in the game's
  data, 0x82CCB994 and 0x82CCB9B8. VERIFIED (read the instructions before the call). That both are events and
  so ours: UNVERIFIED.
- Mutant abandonment needs the thread exit, which ReXGlue does not tell us. Only with the handles switch.
- Named objects of our range share no names with ReXGlue's table.
- A handle object is looked up without a reference, where ReXGlue holds one. The memory of an object that ended
  stays until 4,096 more have ended, so a call that races an `NtClose` of the same handle touches an object of its own
  kind that nobody else has, not freed memory.

## Tests

`sh port/platform/core/sync/tests/run.sh` (Linux, WSL) and
`powershell -NoProfile -File port/platform/core/sync/tests/run.ps1` (Windows). 248 checks: the page offset of the
physical heap, the init values and byte order of critical sections, recursion, try enter, sections whose waiters
sleep, contention of 8 threads with and without spin,
spin locks with the owner word and IRQL, critical regions, TLS allocation order, bounds and free across
threads and processes, guest events (static headers, auto and manual reset with waiting threads), timeouts,
alertable waits, sets of set events (nothing posted is missed: 4 job threads, 3 threads that post), waits that end by
time while somebody sets, handles looked up while others close, semaphores, semaphores set up again, objects of another kind at the same address, waits for any and
all, handles, names, duplicates, close, mutants with recursion and other threads, and a stress of 6 consumers and 4
producers over 40000 releases.
