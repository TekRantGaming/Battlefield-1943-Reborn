# Switching backends and tick rates without restarting the game

Research of 1 Dec 2026 (macOS, Mac Studio). The goal: leaving a match, joining another server, or hosting one never
closes and reopens the program (on a Mac every restart shows the window's full-screen animation again).

## Backends: done (this pull request)

The game signs in to EA once and keeps that session. Tests, one run each:

| Test | Result |
|---|---|
| Every `XOnlineGetServiceInfo` call logged, a match left and another joined | The services were asked once, at the first sign in only |
| Ethernet unplugged at the menu, then a join | Nothing noticed; the join hung on loading |
| Xbox LIVE reported lost to every LIVE listener (`XN_LIVE_CONNECTIONCHANGED`, `XONLINE_S_LOGON_DISCONNECTED`), then back | Notices taken and ignored; the next join used the old session |
| The game's TCP connections to the backend shut down | "Connection to EA lost", the services asked again 15 ms later, a new sign in |

So a switch is: the address `XOnlineGetServiceInfo` answers changed (`online_services.cpp`, `SwitchOnlineBackend`),
then the game's connections to sign in (FESL, TCP 18241) and Theater (TCP 18246) shut down on a guest thread. The game
signs in to the new backend on its own. The lost connection notice it leaves is taken away by the menu driver
(`auto_join.cpp`) once Theater is connected again and has settled: an A pressed during the sign in stopped it. Joins
and hosting wait for the same moment (`OnlineBackendReady`, no game dialog open).

Used for: leaving a LAN or own-backend match (was a restart since 0.4.2), joining a server on its own backend (was
"Restart to join"), hosting a LAN match while the game runs (was a restart).

## Tick rate: written, off until tested (below), and findings

A server of another tick rate still starts the program again (`TickPopup`). Two ways were tried.

### Changing the rate while the game runs

The rate is copied into several places when the game starts:

- the main loop's two timers, `sub_822C7270(timer, rate, mode)` from `0x8239709C` and `0x823970C8`: the rate at
  `timer+44`, the step `1/rate` at `+232` and in ten frame steps `+152` to `+224`, `+240` the step times `+136`;
- the shared float 1/30 at `0x820071D4` (12 readers);
- `sub_822BB9F8`, a GameTime's step: `1 / time+4` unless `time+40` holds its own at `+20`;
- the client update `sub_823961E8(client, f1 = step, ...)`, which hands `f1` to each client tick `sub_82380600`.

Rewriting only the timers and 1/30: a 30 Hz match ticked 30 times a second, each tick still 1/60 s long (half speed;
the client tick's `f1` was 0.0167). Rewriting the client update's `f1` and the GameTime step as well: the player
said the match felt "extremely rubber band-y". Not every copy has been found; the next step is a list of every reader
of the rate, tied to one value (`TickRate()`), as our own fixes already are (movement, jump, swim, gun: `rate / 30`).

Note: that second test ran on a build whose `Join` had lost its reservation by mistake (fixed before this pull
request), so it is worth running again.

### 12 Dec 2026: written, off until tested (D320)

Upstream pull request 149 found the set that works: the timers, the GameTimes and the 1/30, but **not** the client
update's `f1` (rewriting it was the rubber banding above). `tick_rate.cpp` now does that our own way behind
`bf_tick_switch_live` (off by default): `SetTickRate` outside a match takes the new rate, and each timer (before its
step) and each GameTime (as its step is read) is made again on its own thread when next used. Not yet tested from start
to end: try `--bf_tick_switch_live=true`, start at 60 and join a 30 Hz server; the log should say "switched between
matches", walking 4.5 m/s and a standing jump 1.26 m as at 30.

### Starting only the Xbox 360 game again inside the program

The SDK can (`TitleApp::UnloadTitle`, `LaunchTitle`). Tried with the renderer kept across it (DiligentCore makes one
Vulkan device a process: a second `Initialize` failed with "can not simultaneously create more than one instance and
logical device"), its draw path made again from the new title's memory, and the menu driver reset. The game booted
again behind our menu in about 11 s at the new rate (30.0 ticks a second, 0.0333 s a tick). But our code assumes one
launch a run: in a level after the restart, `look.cpp`'s yaw hook read the last launch's soldier (SIGBUS), and the
colours were wrong (the renderer's register and surface state). 38 files hold 157 hooks and 13 run threads that read
guest memory; each would need a reset. Shelved.
