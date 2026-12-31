# Platform audio output (task T-0056)

Our PC code that answers the game's XAudio render driver imports in place of ReXGlue. The plan and its design
rules are in `docs/platform-audio.md` (task T-0019, "Order" 1). Nothing here is game code. It reproduces, as
Reborn 0.4.8 has them, ReXGlue's `kernel/xboxkrnl/xboxkrnl_audio.cpp`, `audio/audio_system.cpp`,
`audio/sdl/sdl_audio_driver.cpp`, `audio/sdl/sdl_audio_system.cpp`, `audio/downmix.cpp` and
`include/rex/audio/conversion.h`, with Reborn's render wait (`audio_render_wait_ms`).

## Files

- `downmix.h`, `downmix.cpp`: the arithmetic. First half: the fold to stereo and the pass through to 6 channels of
  SDK 0.10's SSE form, one sample at a time, and the settings of both. Second half: the mix of SDK 0.12, which is
  what plays now (the guard of a stream, the gain ramp, the mono fold, the folds of host floats).
- `output_core.h`, `output_core.cpp`: the six entries, the client table, the per client signals, the frame
  queue, the device fill, the render wait, the callback pacing and the worker. No ReXGlue, no SDL.
- `output_system.h`, `output_system.cpp`: SDK 0.12's whole output: up to eight streams, one mix, one device for the
  process, a timer in its place when there is none, a device that is lost and opened again. No SDL.
- `sdl3_device.h`, `sdl3_device.cpp`: SDL3's device for it. Empty without `BF_HAVE_SDL3`.
- `thread_priority.h`, `thread_priority.cpp`: the audio threads at high priority.
- `tests/`: host tests. `python -I port/platform/audio/output/tests/run.py` on Windows (clang++) and in WSL
  (g++). With the private copies in `local/`, the SDK's own code is compiled into the tests and every sample is
  compared with it bit for bit: `conversion.h` of SDK 0.10 (`local/reborn-048`), `mix.cpp` of Reborn 0.4.8.12
  (`local/reborn-0814`), and on Windows its whole `AudioSystem` beside ours in one program
  (`tests/rex/sdk12_system_diff.cpp`). `tests/sdl3_tests.cpp` runs our SDL3 device on SDL's own silent driver, and
  `tests/played_sound_tests.cpp` on devices that the test plays (`played_sound.c`, a sound driver in the place that SDL
  keeps for one): every rate and layout, none at all, devices that go, come back or refuse. Nothing of ReXGlue is in the
  repository.

## What the entries answer

| Import | Answer |
|---|---|
| `XAudioGetSpeakerConfig(config)` | writes `0x00010001`, returns 0 |
| `XAudioGetVoiceCategoryVolume(category, volume)` | writes 1.0, returns 0 |
| `XAudioGetVoiceCategoryVolumeChangeMask(driver, mask)` | sleeps 1 microsecond, writes 0, returns 0 |
| `XAudioRegisterRenderDriverClient(callback, driver)` | a null callback word: `0x80070057`; else a client, the driver id `0x41550000` or its index, returns 0 |
| `XAudioUnregisterRenderDriverClient(driver)` | frees the client of `driver & 0xFFFF`, returns 0 |
| `XAudioSubmitRenderDriverFrame(driver, samples)` | copies the 6144 bytes into the client's device queue, returns 0 |

The render callback gets one argument: the guest address of a word (system heap, 4 bytes) that holds the
callback argument the game registered, as ReXGlue gives it.

A client may render `audio_maxqframes` frames ahead (8, kept between 4 and 64): its signal count is given
when it registers and one more comes back each time the device plays a frame. The worker waits for any client
with a count (the lowest index first, at most 500 ms; after a wait that ran out it pauses 500 ms more), keeps
two callbacks of one client 3999 microseconds apart, waits for EA's mixer (Reborn's render wait), and runs the
callback. The device plays silence when no frame is queued; silence gives no count back.

## Where ours differs from ReXGlue

Only where ReXGlue crashes or reads past its table, all cases the game does not reach:

- A ninth client: ReXGlue indexes its table with -1. Ours returns `0xC0000017` (X_STATUS_NO_MEMORY), SDK 0.12's
  answer (it was `0x80004005` before T-0246).
- Unregister of a free slot or an index past 7: ReXGlue calls a null driver. Ours does nothing.
- Submit to a free slot: ReXGlue calls a null driver. Ours drops the frame.

Kept as ReXGlue has them: the null test of the callback pointer never fires (the pointer is translated before
the test, so it is never null); the count of a client whose device did not open is not taken back; a frame the
device refused is spent without a count back. Not carried over: ReXGlue's Save, Restore, Pause and Resume of the
audio system (nothing in Reborn calls them) and its debug log lines.

## SDK 0.12 of Reborn 0.4.8.7 (task T-0246)

Rows K04, K08 and K16 of docs/move-0487.md, checked against SDK 0.12's `kernel/apu.cpp`, `audio` and Reborn
0.4.8.7's `ea_mixer_ready.cpp` (read, VERIFIED). In `output_core.h`, `output_core.cpp` and `thread_priority.*`,
each with its host test in `tests/output_tests.cpp` (228 checks, 0 failed, and the downmix still equal to
ReXGlue's `conversion.h` for 1616 frames):

- K04, the render wait: SDK 0.12 waits on a condition variable that EA's mixer tick notifies, at most 1 ms at a
  time, up to the 12 ms limit. `RenderWait::wait` does the same with `game_mixer_tick()` and
  `notify_game_mixer_tick()`, and counts its waits, the waits that ran out and the time waited.
- K04, the priority: `raise_audio_thread_priority` raises the audio worker (`Worker::set_thread_start`) and logs SDK
  0.12's line; `BF_AB_AUDIO_PRIORITY=0` leaves it. Windows THREAD_PRIORITY_HIGHEST, Linux a nice value of -10.
- K04, the log: every 30 s the worker writes SDK 0.12's line of frames, render waits, time waited, waits that ran
  out and device underruns (`Worker::stats_line`).
- K08, the device: `wanted_device` picks a device by name as SDK 0.12 does, `DeviceWatch` checks every 250 ms for
  a changed setting, a lost or returned device or a changed layout, with SDK 0.12's log lines.
- K16, the stereo fold: `device_open_channels` and `xaudio_get_speaker_config(memory, addr, channels)` give a
  stereo device the game's stereo layout, as SDK 0.12.
- A client whose device did not open no longer keeps its counts (SDK 0.12 takes them only after the open).

T-0246 left out SDK 0.12's mixer redesign. The next part has it.

## The output of Reborn 0.4.8.12

Reborn 0.4.8.12 changed three things in the SDK's sound (`git diff v0.4.8.7 v0.4.8.12` of its `sdk/src-bf`): mono
audio (its decision D1241), a second way to a high thread priority on Linux, and a test aid that writes what goes to
the device. With them the whole mix of SDK 0.12 is here now, so a player hears the same samples:

- `finish_period` ends a period as the SDK's `mix_period` does: the master gain, over one period in equal steps when
  it changed (a mute is a gain of 0), then the mono fold, then the fold to the device. `StreamGuard` silences a stream
  with a sample that is no finite number, or over `apu.peak_limit` for two periods, and brings it back over one.
  `MixSettings` has every setting of the mix: gain, mute, mute without the window's focus, mono, the peak limit and
  the three surround weights.
- `fill_device` (one client, one device) mixes with it, so the program's old device file gains it with no change: a
  mute now takes 5 ms to go down and to come back, and a gain change makes no step.
- `OutputSystem` is the SDK's `AudioSystem`: the device belongs to the process and opens before the game asks for its
  layout; a PC with no sound device, or one whose device went, still gets its frames taken, by a timer, so the game's
  mixer and its films go on; the device is asked for again every 188 periods (a second); a full queue refuses a frame
  and says so once. `ClientTable` uses it as its `DriverFactory`.
- `Sdl3Device` is the SDK's SDL3 driver: the device by its name, the layout asked before it opens, the look every
  250 ms, `REX_APU_DEVICE_OUT=<file>` for the test aid (the file is `<file>.<process id>.f32`, raw 32 bit floats at
  48 kHz in the device's channels).
- `set_thread_nice_fallback`: Linux refuses a normal user's nice value of -10. Reborn asks SDL then
  (`SDL_SetLinuxThreadPriority`), which asks RealtimeKit; the log line says "(nice -10 through RealtimeKit)".
- `set_output_diagnostics`: where the output notes what Reborn's Settings > Diagnostics > Audio sums up. The program
  gives the calls; nothing is noted without them.

Three differences from the SDK in what happens when a device goes (24 December 2026, `tests/played_sound_tests.cpp`):

- The chosen device is there and does not open, because another program holds it for itself. The SDK plays the default,
  takes the chosen one for a device that came back at its next look, closes the default, waits a second and begins again:
  0.2 s of sound in 6 s, for as long as the other program runs. Ours stays on the default and asks the chosen one beside
  it, after 1, 2, 4 and then every 5 seconds.
- A device that played for two seconds and goes gives its place to the next one at once, 0.1 s after a headset was
  pulled out. The SDK waits a second first (1.1 s). A device that is lost sooner, or does not open, still waits.
- `apu.force_stereo` on a surround device: the SDK sees a changed layout at each look and opens the device again for
  ever. Ours compares the device's own layout with the one it had.

One more difference from the SDK, on purpose: without a device the SDK's timer drops the periods it was late for, so on a
system whose timers step by 15.6 ms its game hears a third of its time. Ours makes up to 100 ms of them up. The first
period also takes its gain as it is, where the SDK's ramps from 1: the SDK's mix runs long before the game's stream.

Results (22 Dec 2026, VERIFIED): `run.py` on Windows: 231 checks of the core, 4281 of the mix and the system, 16 of
the SDL3 device, 0 failed; 1600 frames of the parts, 1800 of the guard, 1800 periods of one client and 819200 samples
of three streams equal to the SDK's `mix.cpp`; 7095920 samples of the whole system, with streams that come and go,
all settings and pulls of random sizes, equal to the SDK's own `AudioSystem`, its counters and the frames it took too.

What the program has to do (port/app, the layer track): in docs/r2d/platform.md.

Until 23 December 2026 the same entries could also be linked into Reborn's own build on ReXGlue, behind a switch
(`rexglue_binding.cpp`, `*.cmake`). That glue is gone (docs/r2d/sweep.md, "Old glue"). Where this page still speaks of a
switch, of the binding or of what goes to ReXGlue, it speaks of that build. In our program every switch is on.

## Results of the first form (21 Nov 2026, Windows, in Reborn's own build)

- Host tests: 175 checks pass on Windows (clang++ of llvm mingw) and in WSL Ubuntu 24.04 (g++ 13.3). The
  downmix test compares 1616 frames (202 frames of special values, random floats and random bit patterns, four
  settings of fold, mix and gain, fold and pass through) with ReXGlue's conversion.h: 0 differ. Two changes
  planted by hand (the NaN rule of the clamp, the order of the sum) made 416 and 511 frames differ.
- With `--bf_master_volume=50` every one of 11250 system frames is the raw frame times 0.5 bit for bit: Reborn's master
  volume runs in front of ours.
- Frames of the first 60 seconds (11250 per run), two runs on ReXGlue's output and two on ours: no two runs are equal frame for
  frame, two on ReXGlue's included, since the game's mix follows the timing of its threads. 91.4% of the frames that are not
  silent appear bit for bit in the same order in two runs on ReXGlue's output, 73.3% to 94.6% between one of each. So ours
  adds no difference beyond the one between two runs of the same build.
