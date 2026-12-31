# Platform net: XNet and online messages (task T-0050)

Our PC code that answers the game's 25 XNet, XNet logon, XMsg and XAM session imports in place of ReXGlue and of
Reborn's `bf/src/online_services.cpp`. The plan and its design rules are in `docs/platform-net.md` ("Order" 2).
Nothing here is game code. Each answer is Reborn 0.4.8's where Reborn defines the import and ReXGlue's otherwise,
read in the private copy `local/reborn` (Reborn 96ff0b1f, its SDK copy `sdk/src-bf`). `port/app/src/bind_xnet.cpp` binds them to
the game's imports.

Until 23 December 2026 the same entries could also be linked into Reborn's own build on ReXGlue, behind a switch
(`rexglue_binding.cpp`, `*.cmake`). That glue is gone (docs/r2d/sweep.md, "Old glue"). Where this page still speaks of a
switch, of the binding or of what goes to ReXGlue, it speaks of that build. In our program every switch is on.

## Files

| File | What |
|---|---|
| `xnet_core.h`, `xnet_core.cpp` | The entries on guest memory, and the `Runtime` interface for what others own (events, threads, the system heap). No ReXGlue. |
| `xmsg_apps.h`, `xmsg_apps.cpp` | ReXGlue's XLive base app (0xFC) and XGI app (0xFB): every message of their switch with its result and its writes to guest memory. Of the XMP app (0xFA) the one message the game sends, 0x0007001B (task T-0174). |
| `online_config.h`, `online_config.cpp` | Where the EA services are: `bf_online_host`, `BF_ONLINE_HOST`, `BF_ONLINE_PORT_<id>`, `BF_ONLINE_PORT`, as Reborn reads them. |
| `tests/` | Host tests: `python -I port/platform/net/xnet/tests/run.py`, on Windows (clang++) and Linux (g++). |

## What each import answers

| Import | Answer | From |
|---|---|---|
| `XNetStartup(caller, params)` | keeps the 13 parameter bytes, 0 | ReXGlue |
| `XNetCleanup` | 0 | ReXGlue |
| `XNetRandom(caller, buffer, length)` | `length` bytes of 0xBB, 0 | ReXGlue |
| `XNetConnect(caller, address)` | 0, logged once per address | Reborn |
| `XNetGetConnectStatus` | 2, connected | Reborn |
| `XNetXnAddrToInAddr`, `XNetInAddrToXnAddr` | the XNADDR's own address, and back (`common/secure_address.h`) | Reborn |
| `XNetDnsLookup(caller, name, event, &xndns)` | a zeroed 40 byte system heap block with status 1, its address in `*xndns`, the event set, 0 | ReXGlue |
| `XNetDnsRelease`, `XNetQosRelease` | `0xC000000D` for null, else the block freed and 0 | ReXGlue |
| `XNetQosServiceLookup(caller, flags, event, &xnqos)` | a zeroed 32 byte block with both counts 0, the event set, 0 | ReXGlue |
| `XNetQosListen` | `0x65B` | ReXGlue |
| `XNetCreateKey`, `XNetRegisterKey`, `XNetUnregisterKey`, `XNetServerToInAddr`, `XNetQosLookup`, `XNetLogonGetMachineID`, `XNetLogonGetTitleID` | stubs: r3 as the caller left it | ReXGlue |
| `XamSessionCreateHandle(&handle)` | `0xCAFEDEAD`, 0 | ReXGlue |
| `XamSessionRefObjByHandle(handle, &object)` | `0xDEADF00D` for any handle, 0 | ReXGlue |
| `XMsgInProcessCall(app, message, p1, p2)` | Reborn's three XLive base answers (`common/online_answers.h`), then the app message as below | Reborn, ReXGlue |
| `XMsgStartIORequest`, `XMsgStartIORequestEx` | the app message; an app nobody has gives `0x80070057` and the last error `0x490`; an overlapped is completed at once and the result is `0x3E5`; on 0 or `0x3E5` the last error is 0 | ReXGlue |
| `XMsgCancelIORequest(&overlapped, wait)` | waits for the overlapped's event when `wait` is set, 0 | ReXGlue |

App messages: apps 0xFC and 0xFB are ours (every case of ReXGlue's two switches; the host tests read ReXGlue's
source and compare all 33). XGI `0x000B0008` (XGIUserWriteAchievements) goes to the runtime, which unlocks the achievements
that Reborn's achievement code reads.

The XMP app 0xFA and the XAM app 0xFE (task T-0174). The game's code calls XMsg with app 0xFA at two places only,
and with 0xFE nowhere: XMPGetPlaybackController (`XMsgInProcessCall`, 0x0007001B, at 0x82489128) and
XMPSetPlaybackController (`XMsgStartIORequestEx`, 0x0007001A, at 0x82489080). The first runs in all 19 recorded
scenarios (data/coverage.tsv), the second in none. So:

| Message | Answer | Who |
|---|---|---|
| 0xFA 0x0007001B, XMPGetPlaybackController | the words at the controller and locked pointers of the buffer {client, controller, locked} get 0, then a sleep of 10 ms unless the caller is the title's main thread, `X_E_SUCCESS` | ours, as ReXGlue's `XmpApp` |
| every other message of 0xFA (17 in ReXGlue's switch), every message of 0xFE (4) | ReXGlue's app manager inside Reborn; on the host of T-0166 (`port/app/src/bind_xnet.cpp`) logged once as not answered, `X_E_FAIL` | the runtime |

The other XMP messages stay with ReXGlue because its `XmpApp` keeps a state they change (playlists, the playback
client, the volume) and 0x0007001A broadcasts a notification; the game sends none of them in a recorded scenario.
The sleep is `Runtime::sleep_unless_main_thread`: ReXGlue's `XThread::main_thread()` in the ReXGlue binding, and on
the host the thread the kernel state made at the executable's entry point with no XAPI startup routine. The host
tests read ReXGlue's `xmp_app.cpp` and `xam_app.cpp`: the result, the two stores in their order and the sleep of
0x0007001B, and that every other case of the two switches is left to the runtime.

Reborn's three XLive base answers belong to `XMsgInProcessCall` only. The same messages through
`XMsgStartIORequest` get ReXGlue's app answer (`0x00058007` gives `0x80151802` there), as in 0.4.8.

The completion of an overlapped is ReXGlue's `CompleteOverlappedImmediate`: the context word is the calling
thread's handle, result and extended error the code, the length 0 for success and `0xFFFFFFFF` otherwise, then
the event is set and a completion routine is queued on the thread as an APC with the code, the length and the
overlapped.

## Guest memory

A guest address is at base + address (`guest_ptr`), as with SDK 0.12 of Reborn 0.4.8.12. SDK 0.10's entries added
0x1000 from 0xE0000000 on Windows, because it mapped the physical window one page higher in the host. Our mapping puts
that window where its addresses say (`port/platform/core/memory/native/README.md`).

## Where ours differs from ReXGlue

Only where ReXGlue would crash on a null pointer the game never passes: `XNetRandom` with a null buffer and a
length, `XamSessionCreateHandle` and `XamSessionRefObjByHandle` with a null pointer, `XMsgCancelIORequest` with a
null overlapped, XMPGetPlaybackController with a null buffer or null pointers in it (the game passes two words of
its stack). Ours do nothing there. ReXGlue logs every unknown app message as an error; ours logs each one
once. Debug asserts of ReXGlue (the size byte of the XNetStartup parameters, the session handle) are not kept.

ReXGlue's `XMsgInProcessCall_entry` logs "app undefined" only when the answer is `X_ERROR_NOT_FOUND`
(0x490), while its app manager gives `X_E_NOTFOUND` (0x80070490) for an unknown app, so that log never comes
for an unknown app there. Ours tests the same value, so it logs the same. `XMsgStartIORequestEx` tests
`X_E_NOTFOUND` and does log; ours too.

## Results (21 Nov 2026, Windows, private build bf-xnet)

- Host tests: 174 checks pass (172 before the log fix below) on Windows (clang++ of llvm mingw) and in WSL Ubuntu 24.04 (g++ 13.3), with all 33
  cases of ReXGlue's two app switches compared. A planted change in one case made the test fail.
- Scenario two_clients (server, peer, client, 420 s), once in the trace mode and once with the switch on: both
  clients signed in (2 NuXBL360Login answers of the backend), both joined (2 "joined" lines of the GameManager
  host), 2 players for 6 minutes of play (6 traffic lines with 2 players), each client loaded the level and
  spawned. Every answer of the record is the same in the two runs, call for call in the same order, apart from
  the count of XNetRandom (timing) and one heap address. The log of the on run shows our entries answered.

What a match asks (the record of the trace run, client): XMsgInProcessCall to 0xFC with 0x00058004 (5 times),
0x00058006, 0x00058007 (2), 0x0005800E (2, not in ReXGlue's switch: X_E_FAIL), 0x00058020 (3), 0x00058046, and
to 0xFA (XMP) 0x0007001B (3); XMsgStartIORequest to 0xFB with 0x000B0006 (7), 0x000B0010, 0x000B0011,
0x000B0012 (2), 0x000B0018 (3) and to 0xFC with 0x0005000E; XMsgCancelIORequest with wait 1 (3);
XamSessionCreateHandle (1), XamSessionRefObjByHandle (7), XNetStartup (2), XNetConnect, XNetGetConnectStatus,
XNetInAddrToXnAddr (1, answered 0x80070057), XNetQosServiceLookup, XNetQosListen (2), the two XNetLogon stubs,
and XNetRandom about 35 times a second (14839 calls). The dedicated server calls only XNetStartup and
XNetRandom. No overlapped is at or above 0xE0000000. `XMsgStartIORequestEx`, the key imports, the DNS imports,
`XNetServerToInAddr`, `XNetQosLookup`, `XNetQosRelease`, `XNetCleanup` and `XNetXnAddrToInAddr` were not called.

The two XNetLogon stubs leave r3 as the caller set it, so the game reads its own first argument back as the
result: XNetLogonGetTitleID gives 5 and XNetLogonGetMachineID a stack address (0x7018E498). Kept.

Numbers and commands: `swarm/reports/T-0050.md`.
