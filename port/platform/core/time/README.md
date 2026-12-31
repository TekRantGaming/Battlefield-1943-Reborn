# Platform core: the time group (tasks T-0034 and T-0085)

Our PC code for the game's kernel calls of the clock and the calendar. It answers them on guest memory in the
Xbox byte order with the results ReXGlue gives today, so ReXGlue's kernel emulation is not needed for them. Plan:
`docs/platform-core.md`. `port/app/src/bind_time.cpp` binds them to the game's imports.

Until 23 December 2026 the same entries could also be linked into Reborn's own build on ReXGlue, behind a switch
(`rexglue_binding.cpp`, `*.cmake`). That glue is gone (docs/r2d/sweep.md, "Old glue"). Where this page still speaks of a
switch, of the binding or of what goes to ReXGlue, it speaks of that build. In our program every switch is on.

## Files

| File | What |
|---|---|
| `time_core.h`, `time_core.cpp` | The entries, the calendar, guest memory helpers, our native clock and the KeTimeStampBundle updater. No ReXGlue. |
| `timer_core.h`, `timer_core.cpp` | The three timer entries on the sync group's object model. No ReXGlue. |
| `tests/time_tests.cpp`, `tests/timer_tests.cpp`, `tests/run.py` | Host tests without the game. |

## The entries

Ours: `KeQueryPerformanceFrequency`, `KeQuerySystemTime`, `RtlTimeToTimeFields`,
`RtlTimeFieldsToTime`.

The timers are in their own section, "The timers".

| Entry | ReXGlue's answer, kept |
|---|---|
| `KeQueryPerformanceFrequency` | The guest tick frequency, 50 MHz (`runtime.cpp` sets it), cut to 32 bits, in r3. |
| `KeQuerySystemTime(time_ptr)` | The guest system time (FILETIME) stored big endian at `time_ptr`, nothing when it is 0. r3 is left as it was. |
| `RtlTimeToTimeFields(time_ptr, fields_ptr)` | The 16 bytes of TIME_FIELDS (year, month, day, hour, minute, second, milliseconds, weekday with 0 for Sunday), each 16 bit big endian. Neither pointer is checked. r3 is left as it was. |
| `RtlTimeFieldsToTime(fields_ptr, time_ptr)` | 1 and the FILETIME at `time_ptr`, or 0 and nothing written. |

The calendar is ReXGlue's `std::chrono` arithmetic on Windows (Microsoft's library, where `system_clock` counts
100 ns): the FILETIME is a signed count moved to 1970 and floored to whole days, then to milliseconds. Oddities
kept on purpose:

- The year is an `int` stored in a 16 bit field, so a year before 0 comes out as 65536 plus the year.
- `RtlTimeFieldsToTime` checks the fields in ReXGlue's order and never reads the weekday. Its year goes through
  `std::chrono::year`, which holds a short: 32768 is refused, 32769 to 65535 are taken as the years -32767 to -1.
- Sums that leave 64 bits (times beyond about 29000 years from 1970) wrap. In ReXGlue they are signed overflow;
  the compiler's code wraps there in practice. GUESS for the shipped build; the host tests use `-fwrapv`.
- ReXGlue on Linux differs: libstdc++'s `system_clock` counts nanoseconds, so its arithmetic overflows before
  about 1678 and after about 2262 and gives other fields and times there. Ours gives the Windows answer on both.
  VERIFIED by the host tests (counts below). The game's callers pass times near today. GUESS.

## The clock

Inside Reborn the binding reads ReXGlue's guest clock (`rex::chrono::Clock`), the same clock that answers the
`mftb` instruction and ReXGlue's waits, so the game sees one clock. Our entries own the rest: the registers, the
guest memory and the calendar.

`NativeClock` in `time_core.cpp` is the clock for a build without ReXGlue: ReXGlue's arithmetic at time scale
1.0 (the lock free path of `src/core/clock.cpp`): 50 MHz ticks scaled from the host's steady clock with the
same overflow safe product, system time = base + ticks / 5, uptime = (ticks / 5) / 10000. The uptime
has 32 bits and goes round after 49.7 days, where ReXGlue holds it at the highest value. ReXGlue's tick count starts a little before its system time base is taken (its counter starts at the
runtime's static start, the base in `runtime.cpp`), ours starts with the base, so the two system times differ by
part of that start up gap. GUESS: well under a second.

## The timers

The timers (task T-0085): `NtCreateTimer`, `NtSetTimerEx`, `NtCancelTimer`. A timer is an event of the sync
group's dispatcher (manual reset for a notification timer, auto reset for a synchronization timer), with a
handle in the sync group's block, so a wait on it goes through the sync group's wait entries. One service thread
signals each timer at its due time, moves a periodic one on by its period, and queues the APC routine to the
thread that set it. A handle outside the block is not answered here (`TimerAnswer::forward`).
`timer_core.*` is the model.

What is kept of ReXGlue (`xboxkrnl_threading.cpp`, `timer_object.cpp` of SDK 0.12): a name in use follows the sync
group's rule (`port/platform/core/sync/README.md`): with `OBJ_OPENIF` a handle of its own to the same timer and
NAME_EXISTS, whatever type is asked for; a type above 1 is refused with INVALID_PARAMETER; `resume` gives
STATUS_TIMER_RESUME_IGNORED and changes nothing; a negative due time is relative in 100 ns, any other is absolute
guest time; the period may be any 32 bit count (SDK 0.12 also scales it by its guest clock, whose scale is 1); `NtCancelTimer` writes 0 as the
current state whatever it was, also for a wrong handle, and leaves the signal as it is. A timer lives until its last
handle closes, and the service keeps it by its object, not by a handle.

The game's one user (read in the instructions): a thread routine of the online code, fn_82944390, makes a
timer through the XDK wrapper fn_829C5578 (all three arguments 0), sets it through fn_829C5508 with a due time of 10 ms
(0xFFFFFFFFFFFE7960, relative) and a period of 10 ms, then waits on it and calls fn_82943CE8 each time until the
state word at +1300 is 3. It then cancels it (fn_829C54C8), closes it and ends the thread. So it is a 10 ms tick
of the online service. VERIFIED (instructions); that the state word means "stopped" is a GUESS.

### The handle

A timer's handle is in the sync group's block (0xF4000000 to 0xF4FFFFFC), not in the block from 0xF7000000 that
the task named. The sync group's wait entries answer only their own block (`sync::is_our_handle`), so a timer
with another handle could not be waited on through them, which is what the task needs. The task's range would
also meet the sockets group's, which took 0xF7800000 to 0xF7FFFFFC after the task was written (T-0092). The row
"time" of `port/platform/core/README.md` is therefore unused: 0xF7000000 to
0xF77FFFFC is given out by nobody.

### Where they differ from ReXGlue

- A due time in the past fires at once and a periodic timer then follows a period later, as on Windows. ReXGlue
  on Linux puts it at most one period back, so it can fire twice at once there. VERIFIED (read).
- After the host stood still, a periodic timer catches up on every missed period, as ReXGlue's timer queue does
  on Linux: one signal, and one APC for each period when it has a routine. That Windows' waitable timer gives
  fewer APCs there is a GUESS. The game's timer has no routine (VERIFIED, the instructions).
- Names are folded for ASCII only. The game's timer has no name.
- A wait for several objects that mixes a timer and one of ReXGlue's handles goes to ReXGlue, which does not
  know the timer (the sync group logs it). The game waits on its timer alone.
- `NtClose` must go through `nt_close_timer`, which the threads group does (`threads/README.md`, "Timers"). With
  THREADS off a closed timer stays. The game's one user cancels before it closes.
- A timer whose last handle closes while a thread waits for it fires no more, so that wait ends only by its own
  timeout. In ReXGlue the wait holds the timer.
- `KeInitializeTimerEx` and the other timers on guest memory are not part of this: they stay ReXGlue's.

## KeTimeStampBundle

The game imports it: `xboxkrnl.exe` ordinal 0xAD, a variable import whose record is at 0x82000954 (VERIFIED: the
import table of `default.xex` lists 11 variable imports of xboxkrnl, this one among them). The game's
GetTickCount, `fn_827D8B98` (`lis r11,-32256; lwz r11,2388(r11); lwz r3,16(r11)`, 12 callers, runs in every
recorded scenario), reads the bundle's word at +16. VERIFIED (read the instructions).

ReXGlue allocates the 24 bytes, writes zero in the two times and at +20, and a 1 ms timer writes the guest
uptime in milliseconds at +16 (`xboxkrnl_module.cpp`). `time_stamp_bundle_init` and `TimeStampTicker` do the same.

The app does without that thread: `fn_827D8B98` is the only code of the game that reads the variable (VERIFIED: every load in
the game's generated code was looked through), so the app puts the clock itself in its place (`port/app/src/bind_time.cpp`,
docs/r2d/platform.md, "Few cores"). `BF_GAME_CLOCK_THREAD=1` brings the thread back.

## Tests

`python -I port/platform/core/time/tests/run.py` on Windows (Visual Studio's clang 19, Microsoft's library) and
`python3 -I port/platform/core/time/tests/run.py` in WSL Ubuntu-24.04 (g++ 13, or `--cxx clang++-20`).

The reference for the calendar is ReXGlue's own `std::chrono` expressions written again in the test. Random
inputs: 1800011 times (any 64 bit value, 1601 to 30827, and 2022 to 2222) and 1500000 sets of fields (valid and
invalid, years from 0 to 65535), plus known dates, the entries on a guest buffer, the page offset of the
physical heap, the bundle, the native clock and the ticker.

| Host | Result |
|---|---|
| Windows, clang 19 with Microsoft's library | 3400052 checks, 0 failed. Every time and every set of fields equal to the reference. VERIFIED |
| WSL, g++ 13 with libstdc++ | 1483184 checks, 0 failed: 647857 times and 735286 field sets inside libstdc++'s range equal; outside it 1152040 of 1152154 times and 752594 of 764714 field sets differ, as said above. VERIFIED |
| WSL, clang 20 with libstdc++ | the same numbers. VERIFIED |

Timers (`--only timers`): create, names, relative and absolute due times, a timeout wait, periodic timers,
notification and synchronization timers, the longest periods, two waiters, cancel, the answers of set, the APC, the
clock scaling, waits for several objects, close, close while armed and many timers, with real threads. The number of
checks differs with the timing of each run. With the rules of SDK 0.12 (22 Dec 2026, Windows, clang 19): 2,850,796
checks, 0 failed. VERIFIED.

| Host | Result |
|---|---|
| Windows, clang 19 | 11 runs of the final code, 0 failed, 1.3 to 3.2 million checks a run. VERIFIED |
| WSL Ubuntu 24.04, g++ 13 | 11 runs of the final code, 0 failed, 0.1 to 0.9 million checks a run. VERIFIED |
| WSL, `--sanitize` (address sanitizer) | 0 failed, no report. Before the fix of 22 Nov 2026 it found a read of a closed timer in the service thread's wait. VERIFIED |
| WSL, built by hand with `-fsanitize=thread`, run under `setarch -R` | 0 failed, no report. VERIFIED |
