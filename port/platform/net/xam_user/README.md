# Platform net: the XAM users group (task T-0051)

Our PC code for the game's 17 imports of users, sign in, the title address and link, notifications and voice. It
answers them in place of ReXGlue and of Reborn's `bf/src/live_layers.cpp`. Plan and design rules:
`docs/platform-net.md`. Nothing here is game code.

## Files

| File | What |
|---|---|
| `xam_user_core.h`, `xam_user_core.cpp` | The answers on guest memory in the Xbox byte order, the profile, the player, Reborn's notice record. No ReXGlue. |
| `tests/xam_user_tests.cpp`, `tests/run.py` | Host tests without the game. |
| `notify_core.h`, `notify_core.cpp` | Our notification listeners and their broadcast, with ReXGlue's rules (task T-0102). No ReXGlue. |
| `notify_sync.h`, `notify_sync.cpp` | The listeners as events of the sync group's dispatcher, and their close (task T-0102). No ReXGlue. |
| `overlapped_core.h`, `overlapped_core.cpp` | The completion of an overlapped call, as `CompleteOverlappedImmediateEx` (task T-0102). No ReXGlue. |
| `tests/notify_tests.cpp` | Host tests of `notify_core` against ReXGlue's listener written again in its own form (task T-0102). |
| `tests/own_objects_tests.cpp` | Host tests of the listeners on the real dispatcher and of the completion (task T-0102). |
| `tests/system_link_tests.cpp` | Host tests with the system group: the achievement enumerator as its object, its notices to our hub (task T-0170). |
| `host_includes.txt` | `port/platform/net` for the host syntax check (`common/`). |

Until 23 December 2026 the same entries could also be linked into Reborn's own build on ReXGlue, behind a switch
(`rexglue_binding.cpp`, `*.cmake`). That glue is gone (docs/r2d/sweep.md, "Old glue"). Where this page still speaks of a
switch, of the binding or of what goes to ReXGlue, it speaks of that build. In our program every switch is on.

## The answers

Each answer is the whole one the game had from Reborn 0.4.8: ReXGlue's entry, then Reborn's change of it, as one
step (design rule 3). For the seven imports Reborn changes, the core has the two steps by name (`rexglue::` and
`reborn::`).

| Import | Answer |
|---|---|
| `XamUserGetSigninState(user)` | 2 (signed in to LIVE) for user 0, else 0. |
| `XamUserGetSigninInfo(user, flags, info)` | The 40 bytes zeroed; for user 0 the online XUID, flags 1 (LIVE enabled), state 2, the player's name (else "User"). `X_E_INVALIDARG` for no buffer, `X_E_NO_SUCH_USER` for another user, both sign extended in r3. |
| `XamUserGetName(user, buffer, size)` | "User" cut to `min(size, 16)` with its end, then the player's name over it (the `min(size, 16)` bytes zeroed first). |
| `XamUserGetXUID(user, mask, ptr)` | The online XUID for user 0 with a mask that has 1, 2 or 4; else 0 written and `X_E_NO_SUCH_USER` (`X_E_INVALIDARG` for a user above 3), sign extended. |
| `XamUserCheckPrivilege(user, privilege, ptr)` | Granted (1), for user 0 and for 0xFF (all users). |
| `XamUserAreUsersFriends` | No friends (0), or through the overlapped: completed with the result, `X_HRESULT_FROM_WIN32` of it and 0. |
| `XamUserReadProfileSettings` | ReXGlue's profile (29 settings of its `UserProfile` constructor), its sizes, its layout and its overlapped answers. |
| `XamUserCreateAchievementEnumerator` | An enumerator object with ReXGlue's item size and messages, listing the title's achievements as ReXGlue's does. |
| `NetDll_XNetGetEthernetLinkStatus` | 0x0B: active, 100 Mbps, full duplex. |
| `NetDll_XNetGetTitleXnAddr(caller, addr)` | 127.0.0.1 (or `BF_LOOPBACK_ADDR`), an Ethernet address of 0xCC bytes, the rest 0; status 0xEE (STATIC, Ethernet, DHCP, gateway, DNS, online). |
| `XamNotifyCreateListener(areas, version)` | A listener object of the runtime, as ReXGlue makes it; Reborn's record of the LIVE ones. |
| `XNotifyGetNext` | ReXGlue's queue, then once per LIVE listener, when nothing else came, `XN_LIVE_CONNECTIONCHANGED` with `XONLINE_S_LOGON_CONNECTION_ESTABLISHED`. |
| `XNotifyPositionUI` | Nothing; r3 left as it was. |
| `XamVoiceCreate(a, b, ptr)` | Access denied (5), the pointer zeroed. |
| `XamVoiceClose`, `XamVoiceHeadsetPresent` | 0. |
| `XamVoiceSubmitPacket` | ReXGlue's stub: r3 left as it was. |

The online XUID: the high word `0x0009` and the low 16 bits of the profile's high word (`0x0009BABE`), the low
word the player's id plus the last byte of `BF_LOOPBACK_ADDR` less 1 (when that byte is not 0). With no player
id and a loopback byte, the low word is the profile's plus the byte less 1, kept from the first call as Reborn's
static keeps it.

ReXGlue behaviour kept, with what it means:

- An i32 entry (`XamUserGetSigninInfo`, `XamUserGetXUID`) leaves its result sign extended in r3, a u32 entry
  zero extended. Kept, so r3 is the same 64 bits.
- ReXGlue's hook passes only the low word of r3 as `XamNotifyCreateListener`'s 64 bit mask; Reborn reads all of
  r3 for the LIVE area. Both kept.
- `XamUserReadProfileSettings` answers a setting that the profile does not have, and every setting of an XUID that is not
  the profile's, without a source and a value (SDK 0.10 refused the whole call for the first). The title argument is not
  read. The game's three calls name no XUID.
- Where ReXGlue writes through a null pointer (a crash there), nothing is written here: the name buffer, the
  privilege result, the title address. GUESS that the game never passes one; no call with one was seen.
- `XamVoiceSubmitPacket` logs one warning here, not one per call.

## What the group needs from a runtime (design rule 6)

`port/app/src/bind_xam.cpp` gives it: the title id, the title's user content folder (three title specific profile settings, read
from a file named by the setting id, as `UserProfile::LoadSetting` does), the achievement list, the unlock times, the calling
thread's handle. The APC of a completion routine is logged and not queued: no thread of ours has an APC queue yet.

## Tests

`python -I port/platform/net/xam_user/tests/run.py` on Windows, `python3 -I port/platform/net/xam_user/tests/run.py`
in WSL Ubuntu-24.04 (`--cxx clang++-20` for clang). The reference is ReXGlue's entries and Reborn's change,
written again in the test from their sources in their own form, on a second copy of a random guest buffer.
Random users, masks, pointers (0 now and then), sizes, players (names up to 28 bytes, ids, loopback addresses),
setting lists (known and unknown ids, 0 to 39 of them), buffer sizes, XUID lists, overlapped pointers, content
folder files that appear later, achievement lists with long strings, and broadcast queues.

Results are in `swarm/reports/T-0051.md`.

## Our own objects (task T-0102)

`notify_core.cpp`, `notify_sync.cpp` and `overlapped_core.cpp`:

- `XamNotifyCreateListener` makes a manual reset event of the sync group's dispatcher, not set, and registers it in
  `NotifyHub` with the mask (the low word of r3, as ReXGlue's hook passes it) and the version (at most 10). The
  handle is the event's, in the sync group's block 0xF4000000 and up. A wait of the game on it goes to the sync
  group's wait entries.
- `XNotifyGetNext` takes from the hub. The hub sets the event when a notice is queued and resets it when a dequeue
  empties the queue, as `XNotifyListener` does with its own event.
- The hub's rules are ReXGlue's (`xnotifylistener.cpp`, `KernelState::RegisterNotifyListener`,
  `BroadcastNotification`): the mask index is bits 25 to 30 of the id and the version bits 16 to 24; a broadcast
  goes to every listener in the order they were made; the first listener with the system bit gets the eight
  startup notices once.
- Who sends: the system group's notices (`XamShowSigninUI`, the device selector) go to the hub directly (task T-0170), so
  the order stays the order sent.
- The close. `NtClose` of a listener goes to the sync group. Nothing tells us, so a listener is looked at when it is used: when its
  handle no longer names its event (each object of the dispatcher has a serial number that is never given twice) it is forgotten, and its signal
  never touches what the handle names now. ReXGlue keeps a closed listener in its list for ever, but no handle
  reaches it, so the game sees the same.
- Overlapped completions (`XamUserReadProfileSettings`, `XamUserAreUsersFriends`) are `complete_overlapped_now`,
  `KernelState::CompleteOverlappedImmediateEx` in its order: the calling thread's handle into the context word,
  the result, the extended error, the length; then the event is set (a handle of the sync group's block in the
  sync group, any other through ReXGlue's table); then the completion routine is queued as an APC to the thread of
  the context word, through ReXGlue's `XThread`.

Known gaps:

- A listener's event is looked up without a reference, as in the sync group's own entries: a broadcast racing an
  `NtClose` of the same listener on another thread could touch a freed object.
- `ObReferenceObjectByHandle` of a listener is refused, as for every sync handle.
Host tests (`tests/run.py` builds all four programs):

- `notify_tests`: the hub against ReXGlue's listener and list written again in their own form, 400 random
  sequences of 400 steps and fixed cases.
- `own_objects_tests`: the listeners on the sync group's real dispatcher (handles, event state, a thread that waits on a listener and wakes
  on a broadcast, closes, a closed handle given again to a listener and to another event, 2000 creates and closes
  against a thread that broadcasts), and 20000 completions against `CompleteOverlappedImmediateEx` written again
  (event and routine present or not, the heap and the physical heap, with and without the page).

- `system_link_tests` (task T-0170): the achievement list through the system group's
  `create_other_enumerator` and `XamEnumerate` (60 lists, three item sizes, pages of 1 to 25, at once and
  overlapped) against the same list written directly, then the private structure and the close; the system
  group's notices through a runtime whose broadcast is the hub, to listeners by the hub's rules.

Results are in `swarm/reports/T-0102.md` and `swarm/reports/T-0170.md`.
