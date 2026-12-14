# Battlefield 1943 input concepts (research, 12 Nov 2026)

How the game turns the pad into the per-seat input that is simulated and sent to the server, for the 0.4.0 native mouse
and keyboard work. Static study of the recompiled code (`bf/generated/default`); nothing here was run yet. Concept
meanings are inferred from what reads them.

## Pipeline, once a game tick for the local player

`sub_82264278` (the local player's input update, called through `sub_8226E1C0`), in order (return addresses):

| Return | Step |
|---|---|
| | dt, tick and flag set on `state = player+324` |
| | settings read; `sub_821D09E0(ctrl, InputType)` picks the scheme's mapping (rebuilt with `sub_822CEB78` on a change) |
| **0x822644B0** | **`sub_822BDB90(mapper, state)`: pad to concepts** (mapper = `controllable+268`, vtable 0x8200E4A0, slot +12) |
| 0x822644D4 | event 31/41 broadcast with the state |
| 0x822644DC | `sub_8224C298`: concepts disabled by `player+96` (analog) / `+100` (digital) cleared |
| 0x822644F4 | FlipY: `sub_822BA5F0(state, 5)` inverts concept 5 |
| 0x82264504 | `sub_822532C8`: local prediction; sets bit 40 and the absolute aim yaw/pitch at +136/+140 (Sensitivity is its f2) |
| 0x82264510 | `sub_822C15D0(player+320, state)`: into the player's EntryInput |

The client tick `sub_82380600` then sends it: `sub_82378138(clientConn, dt)` copies `player+324` into a 192-byte message
(`sub_822BA8C0`), concepts 13 and 14 cleared when `+2404 == 0 && +2120`, queued through `sub_82371D00`. Serialized by
`sub_822BADF8` (tick 32 bits, entry 25, value 6, digital bits 8..33 and 40..43, the 8 analog floats, the aim angles when
bit 40 is set); read by `sub_822BA928`; the server feeds it to its EntryInput in `sub_823AF4A0`. **Digital concepts
34..39 are never sent.**

**Hook point for native input:** `sub_822BDB90` when `lr == 0x822644B0` (save r4, the state, before the call): after the
game's mapping, before its post-processing, local prediction and the send. Mind FlipY (pre-invert concept 5) and the
disabled masks.

Why writes in a turret's step (`sub_822ADE38`) were lost: the vehicle entry code works on a stack copy
(`sub_822C1518`), with input curves (`sub_822CBC10`) and scales (`sub_821D3C98`) applied to it, and the soldier's
prediction ticks a copy too.

## EntryInputState (176 bytes, vtable 0x8200E48C, made by `sub_822C1478`)

| Offset | Contents |
|---|---|
| +8..+0x24 | 8 analog floats: concept c at +8+4c (two-sided -1..1: 0, 1, 4, 5, 6; one-sided 0..1: 2, 3, 7) |
| +40 | 41 half floats: how long each concept has been held |
| +120 | u64 of digital concepts, big endian: bit i in byte +120+7-i/8, mask 1 << (i % 8); bit 40 aim valid, 43 from the client |
| +128 / +132 | dt / a float |
| +136 / +140 | absolute aim yaw / pitch (bit 40) |
| +152 / +156 / +160 | tick / entry (seat) / `player+316` |

EntryInput (360 bytes): states at +0 and +176; **+0x160 the current state**, +0x164 the previous.
API: value `sub_822BD248(ei, c)`, down `sub_822BD2A8`, pressed `sub_822BD2B0`, released `sub_822BD308`, held longer than
f1 `sub_822C1818`; on a state: set digital `sub_822BA578(state, c, bool)`, set analog clamped `sub_822BD518(state, c, f)`,
invert `sub_822BA5F0(state, c)`.

## Pad inputs (`sub_821C7FD8(pad, id)`)

0/1 LX+/-, 2/3 LY+/-, 4/5 RX+/-, 6/7 RY+/-, 8 Start, 9 Back, 10 LS, 11 RS, 12 A, 13 B, 14 X, 15 Y, 18 LB, 19 RB,
20 LT, 21 RT, 22-25 d-pad up/down/left/right. A concept's bindings: `sub_822BAF90(mapper, c)` (8-byte entries,
`buttonData+12` the pad input). EntryInputActionEnum to concept: `sub_821C8760` (identity but 17->29, 18..29->17..28,
40->128 none).

## Concepts (named, 6 Dec 2026)

The guesses that stood here were replaced by the game's own names: its image holds `EntryInputActionEnum` (41 values,
records at image offset `0xD3D398`), and through `sub_821C8760` above each concept is one named action
(`docs/bc2-reference.md` section 2). The 12 Nov guesses for 11 (jump), 12 (pose) and 16 (scoreboard) were wrong: they
are Zoom, Jump and Interact. The console layout on foot (logged with `bf_debug_native_input`) is in brackets.

| c | Action | Kind | c | Action | Kind |
|---|---|---|---|---|---|
| 0 | Throttle (LY) | analog, two-sided | 20 | Reload (X) | digital |
| 1 | Strafe (LX) | analog, two-sided | 21 | ToggleCamera (d-pad up, in seats) | digital |
| 2 | Brake | analog, one-sided | 22 | Sprint (LS) | digital |
| 3 | HandBrake | analog, one-sided | 23 | IngameMenu (Start) | digital |
| 4 | Yaw (RX) | analog, two-sided | 24 | ScoreboardMenu | digital |
| 5 | Pitch (RY; FlipY after the map) | analog, two-sided | 25 | CarHorn | digital |
| 6 | Roll (RX in gun seats) | analog, two-sided | 26 | GearUp | digital |
| 7 | Fire (RT) | analog, one-sided | 27 | GearDown | digital |
| 8 | FireCountermeasure | digital | 28 | GiveOrder (Back) | digital |
| 9 | AltFire (Y) | digital | 29 | ToggleParachute (A) | digital |
| 10 | CycleRadioChannel | digital | 30-33 | SelectWeapon1-4 | digital |
| 11 | Zoom (LT) | digital | 34 | MapZoom | digital, never sent |
| 12 | Jump (A) | digital | 35 | SnapView (d-pad down, in seats) | digital, never sent |
| 13 | ChangeVehicle (B) | digital, cleared at send | 36 | SelectAll | digital, never sent |
| 14 | ChangeEntry (A, in seats) | digital, cleared at send | 37-39 | Select1-3 | digital, never sent |
| 15 | ChangePose (RS) | digital | 128 | Undefined (action 40) | none |
| 16 | Interact (B) | digital | | | |
| 17 | CyclePrimaryInventory (RB) | digital | | | |
| 18 | CycleSecondaryInventory (LB) | digital | | | |
| 19 | SelectMeleeWeapon (Y) | digital | | | |

Readers found on 12 Nov (still true): soldier `sub_8220C100` (0), vehicle virtuals 84/92/104/108/112/116 (0, 2, 4, 5,
1, 6), weapons `sub_821F57B0` (7), `sub_822001A0` (11), `sub_82201DC8` / `sub_82308268` (12, 15, 29), `sub_82398E08`
and the HUD `sub_824534F0` (16), `sub_822DD670` (17..19), `sub_821D9108` / `sub_822E84E0` (21, 35), `sub_823A1F80`
(13, 14 cleared at send).

Native mouse and keyboard write these concepts directly in the mapper hook: `docs/native-input.md`.

To confirm at run time: the u32 at 0x8200E4A0+12 is 0x822BDB90; log the state after the map call per seat while
pressing each control.
