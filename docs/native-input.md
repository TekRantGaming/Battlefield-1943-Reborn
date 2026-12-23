# Native mouse and keyboard (roadmap days B4 and P6, 6 Dec 2026)

The user, 6 Dec 2026: "If we could get native mouse and keyboard controls in 1943 like in BC2 first, that would be
absolutely awesome", and: "We need native input directly to the game, not a fake controller."

Until now the keyboard was a fake controller: the SDK's keyboard driver (`sdk/src-bf/src/hid/keyboard_mouse_pad.cpp`)
turned each key into a pad button or a stick push (`keybind_*`: Space is A, W pushes the left stick up), and the game
read that pad through its console layout. The mouse was mostly native already: on foot `look.cpp` turns the aim by a
fixed angle per count, and in vehicles `native_input.cpp` writes the game's yaw, pitch and roll concepts; only a
mouse-to-stick push under the game's dead zone was left in the SDK. This page is the design that replaces the fake
controller, and the decisions taken (N1...).

## B4: what was studied

### Bad Company 2 (the user's own PC copy; a guide only, nothing of it in git)

Names and addresses in the unpacked `BFBC2Game.exe` (Ghidra project `bc2-reference\ghidra\BC2`; study script outside
the repository):

| Address | What it is |
|---|---|
| `0x007ED6E0` | The PC input setup: `DirectInput8Create`, then two device objects, the keyboard (class made by `0x007DE4F0`, vtable `0x01432580`, 0x850 bytes) and the mouse (made by `0x007DE600`, vtable `0x014325C8`, 0x2B00 bytes), each opened through its vtable slot `+0x3C` with `GUID_SysKeyboard` / `GUID_SysMouse`; both kept in one device list. Called from `0x007F13F0` and `0x007F1440` (two input managers) |
| `0x007CBE70` | A mouse axis as an input value: axis ids 0 to 7 (x, y, each half, the wheel); the value is the device's movement since the last read times the axis's own sensitivity (`+0x10` for x, `+0x14` for y: `MouseSensitivityX/Y`) times the binding's own scale. No curve and no acceleration; the wheel honours `InvertScrollWheel`. With the binding's clamp flag the value is cut to -1..1 and the part past it carried into the next read (`0x007CBD10`), so a fast flick is spread over the following reads and not lost |
| `0x007CC1C0` | The same axis read as a virtual stick: the movement is added up into a position (clamped), with a small dead zone round its centre. Used where a mouse must hold a deflection (flying) |
| `0x007D3E30` | One mouse binding's evaluation: picks the plain read (`0x007CBE70`) or the virtual stick (`0x007CC1C0`) by a flag of the binding |

Its reflection names the data: `InputConceptIdentifiers` (77 values, with digital MoveForward, MoveBackward, MoveLeft,
MoveRight at 2..5 beside the two-sided MoveFB and MoveLR), `KeyboardInputActionData`, `MouseInputActionData`,
`PadInputActionData`, `InputConfigurationAsset`, `EditableActionMap`, `UseMouseAndKeyboardSystem`, `InvertYaw`,
`InvertPitch`. So on the PC the engine keeps one action map per device, each binding a device input to a concept, the
keys as digital move actions, the mouse as raw movement times a sensitivity per axis (or a virtual stick for flying),
and all of them feeding the same concepts the pad does.

### 1943 (the recompiled image)

- The game's 41 actions are its own `EntryInputActionEnum` (records at image offset `0xD3D398`); `sub_821C8760` maps
  action to concept (identity but 17 -> 29, 18..29 -> 17..28, 40 Undefined -> 128 none). The concept table is in
  `docs/input-concepts.md` (corrected: 11 Zoom, 12 Jump, 16 Interact).
- `sub_822BDB90(mapper, state)`, called once a tick at `0x822644B0` by the local player's input update
  (`sub_82264278`), is where the pad becomes concepts. It runs two loops over concepts 0..39: the first asks the
  seat's mapping (`mapper+12`, vtable slot `+4`) whether each concept is analog and sets bits 0..7 of the digital word
  `state+120` for those; the second reads each concept's one input (mapping slot `+16` gives the input, the device at
  `mapper+8` reads it, slot `+20` analog, `+24` digital), clamps an analog value and writes it to `state+8+4c`, or sets
  or clears the digital bit. Nothing else is in it: the time each concept has been held (`state+40`) is worked out
  later from this state and the last (`sub_822C15D0`), so concepts written right after this call are exactly what the
  game would have mapped itself.
- After it the caller clears the concepts the player may not use now (`sub_8224C298`), applies FlipY to concept 5,
  runs the local prediction (aim angles, `+136/+140`) and keeps the state, which the client sends to the server
  (`sub_82378138`).

So this is where native keyboard and mouse enter, as Bad Company 2's keyboard and mouse maps feed the same concepts
as its pad: a hook on `sub_822BDB90` at that one call (`native_input.cpp` has it already for the mouse's vehicle aim).

## P6: the design

### Where input enters (N1)

- **The pad the game reads, in a match: the controller's alone.** The SDK's keyboard driver keeps reading the keys and
  the mouse, but while the player is in the world (on foot or in a seat) and no menu has the input, it gives the pad
  nothing (`rex::hid::bf::SetPadFeed(false)`, our patch in `bf_mnk.h`). The controller is then exactly what it was,
  with the game's own dead zone, curve and layout, and any mix of controller and keyboard works at once.
- **Keys and mouse buttons: our action map, written into the concepts** (`bf/src/mnk_actions.cpp`), in the mapper
  hook right after the game's own mapping: a digital concept is set when any of its keys is held (the controller's own
  press stays); an analog concept takes the keys' value where it is stronger than the controller's.
- **The mouse's movement: as it was.** On foot `look.cpp` turns the aim by a fixed angle per raw count (SDL's relative
  mode: Windows raw input, no pointer acceleration), with the zoom's own ratio while aiming down sights; in vehicles the
  gun's aim, the plane's virtual stick and the seat's look are written into concepts 4, 5 and 6 (`native_input.cpp`,
  `vehicle_mouse.cpp`, `plane_mouse.cpp`). What feed-off removes is the SDK's small mouse-to-stick push.
- **Out of the world, the game's own screens take the keys as their own buttons (N10).** At the deploy screen, the
  end of round, the game's dialogs and the game's own pages opened from our pause (My Squad, Scoreboard,
  Leaderboards), the keys go to the game's UI as its own button presses (`flash_keys.cpp`, below), and the pad gets
  none of them there either. Our own menus read the keyboard themselves, as before.

### The action map (N2)

Rows per binding set (the infantry's, ground vehicles', air vehicles' and boats', `vehicle_binds.h`; the set the
seat uses now, `ActiveBindSet`):

- the 32 digital actions (concepts 8..39) by the game's own names (ChangeVehicle, Interact, SelectWeapon1, MapZoom,
  ... all bindable, those the console never maps included);
- the analog ones as digital halves, as Bad Company 2's PC concepts have them: Throttle forward / back (concept 0),
  Strafe left / right (1), Yaw left / right (4), Pitch up / down (5), Roll left / right (6), and one-sided Brake (2),
  HandBrake (3), Fire (7). A half's key gives +1 or -1 (both held: 0); a one-sided key gives 1.

A set's seats read the same concept differently (the game's own mapping per seat, below): a land driver steers with
c4 (LeftThumbX) and turns the turret with c5 / c6 (the right stick, squared), while a gunner of the same vehicle turns
his gun with c4 and c6 (RightThumbX). So, as Bad Company 2 does it (its `InputConfigurationAsset` holds
`EditableActionMap`s of `EditableActions` the player rebinds, applied to each seat's own `EntryInputActionMapData`), an
analog row is an action with a **role**: the pad input its concept reads in the set's main seat (the driver's or the
pilot's). In any seat the row's keys feed the concepts that seat's mapping reads that input with: the driver's Turret
left is the gunner's c4 and c6; the driver's Steer left feeds nothing in a gun seat. Digital rows stay one concept each.
The tabs show an analog row only where a seat of the set binds it (no Brake on foot, no Strafe in a vehicle).

Each row is a setting `bf_keys_<set>_<row>` holding keys and mouse buttons in the SDK's own text ("W,Up", "LMB",
"Shift+F", "Mouse4", "WheelUp"), the SDK's rules for modifiers (a key with none fires with any held). The wheel's
notches press their action for a little over a game tick (the game reads the state at 30 Hz).

### The game's layouts (6 Dec 2026, input type 0)

Read from the seat's mapping in memory (`bf_debug_native_input`): each concept's entries `{name, id}` carry the game's
own input names, so these are the engine's, not the SDK's or SDL3's. The ids are the input node enum (Bad Company 2's
`InputNodeType`, two higher in 1943): Trigger1 is the analog trigger, Trigger2 the bumper (the scripts' `rt` writes the
pad's right trigger and the game reads it as RightTrigger1).

| Seat | Layout |
|---|---|
| On foot | c0 LeftThumbY, c1 LeftThumbX, c4 RightThumbX, c5 RightThumbY, c7 RightTrigger1, c11 LeftTrigger1, c12/c29 ButtonDown, c13/c16 ButtonRight, c20 ButtonLeft, c9/c19 ButtonUp, c17 RightTrigger2, c18 LeftTrigger2, c15/c22 thumb buttons, c28 Alt |
| Land and boat driver (Sherman, Willys, LCVP) | c0 LeftTrigger1, c2 LeftTrigger2, c4 LeftThumbX, c5 RightThumbYSquared, c6 RightThumbXSquared, c7 RightTrigger1, c8 RightTrigger2, c10 DpadLeft, c13 ButtonRight, c14 ButtonDown, c21 DpadUp, c23 Start, c25 LeftThumbButton, c28 Alt, c35 DpadDown |
| Gun or passenger seat | c4 / c6 RightThumbX, c5 RightThumbY, c7 RightTrigger1, c11 LeftTrigger1, c13, c14, c17, c18, c19, c20, c21, c28, c29, c35 |
| Plane pilot (Corsair) | c0 LeftTrigger1, c4 LeftThumbX, c5 RightThumbYSquared, c6 RightThumbXSquared, c7 RightTrigger1, c8 RightTrigger2, c11 LeftTrigger2, c13, c14, c21, c23, c28, c35 |
| Air raid bomber | c4 LeftThumbX, c7 RightTrigger1, c21 DpadUp, c23 Start |

Measured (camera traces, BF_DEV_POS_TRACE): in the Sherman W (c0 = +1) drove forward at 7.6 m/s and S (the brake, c2)
from a standstill reversed at 7.6 m/s; c0 = -1 did not reverse (the throttle is a trigger: no negative half), so a
driver's or pilot's Move back row is hidden and never written. In the LCVP W reached 14 m/s and S reversed at 4.6 m/s.

### Defaults and what players keep (N3)

The first start with the action map seeds every row from the player's own `keybind_*` keys through the game's console
layout of that set, the way the fake pad pressed it: for each row the pad input the game's layout puts on that action
(on foot A is Jump, B Interact and ChangeVehicle; in a vehicle the walk keys throttle and brake, as
`KeyboardInVehicle` made them), and the keys bound to that pad input. So nothing a player had changes on the first
start; from then on each action has its own keys. A row takes its keys from the first seat of its set that binds its
concept (the driver's or the pilot's first), so a gunner's right-stick keys do not also become the driver's steering. Actions the console never maps start with keys of their own where
the PC needs one (none of the game's never-sent 34..39). Reset puts the seeded defaults back.

### Pitch, FlipY and inverts (N4)

The keys' pitch is written before the game's FlipY, as the controller's, so Pitch up does what the right stick's up
did with the same Vertical look / Vertical fly setting (as the old keys did). The controller's own inverts and stick
remapping (`bf_invert_*`, `bf_axis_*`) are the controller's and no longer touch the keys.

### Sensitivity (N5)

The mouse keeps one horizontal speed per place (`bf_mouse_sensitivity` on foot, `bf_mouse_vehicle_sensitivity` in
vehicles, `bf_plane_mouse_sensitivity` for the plane's stick) and `bf_mouse_zoom_sensitivity` for sights and scopes;
new is `bf_mouse_vertical_scale` (50 to 200%, default 100): the vertical speed against the horizontal, as Bad Company
2's `MouseSensitivityY` beside `MouseSensitivityX`.

### The bindings menu and the prompts (N6)

The keyboard page's Bindings rows are the action map's rows of the chosen set (the same two keys and two mouse
buttons per row, the same capture). Chat, voice, seat keys, Free-Look and Mark a problem keep their own settings, as
they are no game action. The HUD's key prompts ask which concept the game's layout has on the prompt's button in this
seat (read from the live mapping) and show that row's keys.

### Switching device mid-match (N7)

Both work at once: the controller through the pad, keys and mouse through the concepts. The HUD's prompts follow the
last device used (`NoteMatchDevice`: a bound key or mouse button held, or the mouse moved, says keyboard).

### The game's own screens (N10, N11)

The user, 6 Dec 2026: "Can't we make the menus read mouse and keyboard natively too, like how Bad Company 2 does?"
Bad Company 2's menus are PC movies that take the keyboard's and the mouse's events. 1943's are the console's: every
screen's script (the `dice.Joypad` class in each movie: `igm_mp_cq`, `common_screens`, `hud_popups`, read with
`tools/apt_disasm.py`) is a Flash `Key` listener that looks `Key.getCode()` up in the table `setActionsGame` made and
fires that action's event to the screen's handlers. The codes are the console's: 302 A (`buttondown`), 303 B, 304 X,
305 Y, 301 Start, 300 Back, 306 to 309 the shoulders and triggers, 310 and 311 the stick presses, and Flash's own
arrow codes (37 to 40) for the d-pad. (`setActionsPC`, the developers' table for a PC Flash player, is used only
under the movies' `debug` flag.) No movie has mouse code, and the runtime raises no mouse event (13 Nov).

The game's UI makes those key events from the controller. Its input listener gets each button's press and release as
the UI's own button number (0 to 3 the d-pad, 4 Y, 5 A, 6 X, 7 B, 8 Start, 9 Back, 14 LB, 15 LT, 16 RB, 17 RT, 18 RS),
turns it into the key code (`sub_82417238`) and posts the event, `{code, 0 down or 1 up, 2 a key}`, to the Flash player
of the game's UI (`sub_8269CC08` on the UI at `82CAE5BC`, which queues it with `sub_82954448`). For Start and Back the
in-game listener's press (`sub_8243A038`) first gives the game its own say. The listener classes' constructors place
them at +48 of their owner, but the game's UI there is not one of them (run mnk_fk_deploy: +48 holds a float), so the
keys post the events as the listeners do.

**N10: the keys are the UI's own key events.** Out of the world (neither on foot nor in a vehicle's seat, as the log's
scene has it, or on the game's own page from our pause), with our menu, the chat, the editor and the free camera away,
`flash_keys.cpp` turns the keys held into those buttons' key events, down and up, posted by the game's own two calls on
the game's thread at its pad read: the events the controller's buttons make, below the pad. The SDK's feed of the pad is off while the screens have the keys (`mnk_actions.cpp` PadRead),
so no key presses the pad anywhere in a match. The keys: each button's Menu keys row (`keybind_a` ...
`keybind_start`, the shoulders and triggers), and whatever those say, Enter is A, Esc is B and the arrows are the
d-pad, as on a PC's menus. A key already held when a screen takes the keys is not a press. Our pause follows the keys
on the game's own pages (`GameMenuPassingKey`), as it follows the controller there. `bf_flash_keys` false puts the keys
back on the pad there.

**N13: the scoreboard held in a match (23 Dec 2026).** The controller's Back does two things there: the GiveOrder concept
(c28, the command) and Back's key event to the HUD's movie, which shows the scoreboard while it is held. The action map
gives only the concept, so from 0.4.8.10 to 0.4.8.13 Tab held showed nothing. `flash_keys.cpp` PlayTick now gives the
HUD Back's press and release for the keys of the Command / score row and the Scoreboard row of the seat's set, by the
in-game listener's own two handlers (`sub_8243A038` press, `sub_8241B468` release: for Back they read nothing of the
listener). While it is held, up, down and Y (the row cursor and the mute, docs/VOICE-MUTE.md) reach the scoreboard too;
otherwise no key press in play is a Flash event. A menu, the chat or a death lets it go.

**N11: the mouse.** On the deploy screen the pointer is `flash_mouse.cpp`'s, as before, its clicks now the UI's own
presses too (a kit card: left or right; Set to flag spawn, Enter battle, Back: Y, A, B; a spawn point: the screen's
own selection, `flash_spawn.cpp`). On the other screens the left button is A, the right B and the wheel's notches up
and down, posted the same way. Those screens' rows are not hit-tested: a click takes the row the screen has
chosen. Hovering a row to choose it (the lists are the movies' `dice.List`: `_clips`, `_row_spacing`, `selectItem`) was
to be a step of its own: see N12.

**N12: no row hover on the game's screens, because none with rows is left (6 Dec 2026).** Every list a player met on the
game's screens is now a page of ours: the main menu's rows (Quick Match, the server browser, friends, Custom Match,
Stats & Awards, Settings, Achievements, Leaderboards, Help: `game_menu.cpp` MainPage opens ours for each), the pause
and its squad page. The in-game menu's lists in `igm_mp_cq` (the pause's `selectItem` with `confirmSuicide` and
`confirmQuit`, the squad menu's with `isInSquad`) are never shown now. What is left: the deploy screen (its own
pointer, N11), the end of round screen (no rows: X shows the next info screen, A goes on) and the game's dialogs
(`hud_popups` `dice.Dialog`: a left and a right action, A and B, no rows; left click A, right click B). So there are
no rows to hit-test. If a screen of the game with rows comes back, the way is the one N11 names. Patching the movies
at the first run (as `level_variants.cpp` builds archives into the user's cache) would not by itself bring the mouse:
the runtime raises no mouse event to a movie's handlers.

### What the per-vehicle bindings work keeps (agreed with its session, 6 Dec 2026)

- Free-Look stays its own key per set (`keybind_{ground,air}_free_look`): `vehicle_views.cpp` now reads it from the
  keys held (`HeldBindButtons() & 0x0400`), which the SDK still works out with the feed off, not from the pad.
- The plane's mouse axes (`plane_mouse.cpp`, `bf_plane_mouse_x/y`) are unchanged: the keys write an analog concept only
  when they are stronger than its value, so the stronger of mouse and keys still wins.
- The controller's stick remap per set (`input_settings.cpp` AxisRemap) subtracts the keys' and mouse's part of the
  pad; with the feed off in the world that part is zero, so the remap sees the controller alone.
- The controller page's capture (`CapturePad`, `GameMenuPadRaw`) reads the controller and is untouched.

## Tests (6 Dec 2026, sdk012 bf-dev, hosted LAN match on Wake Island, keys held by the scripts' `key=` words)

| Run | Seat | Result |
|---|---|---|
| mnk_foot | On foot | W c0 +1, A c1 -1, Space c12 + c29, R c20, LMB c7, RMB c11; the controller's RT alone gave c7 (the pad is the controller's, untouched). The prompts switched to keys ("Press E"). Neither RMB nor the controller's LT showed raised sights in the background test window: the same for both |
| mnk_tank | Sherman driver | W forward 7.6 m/s; S (brake c2) reversed 7.6 m/s; c0 -1 did nothing (N9) |
| mnk_boat | LCVP driver | W forward to 14 m/s; S reversed to 4.6 m/s |
| mnk_air | Corsair pilot | W c0 (throttle), I c5 (pitch), J c6 (roll), LMB c7 |
| mnk_gunner | Sherman driver, then gunner | Driver: J c6 only (turret), A c4 (steer). Gunner: J c4 and c6 (the gun), A nothing, I c5 (N8) |
| mnk_fk_deploy | Deploy screen after a test suicide | The keys were the screen's 4 s after the death (they had waited about 20 s for the seat test): Right selectKit (2), Left selectKit (0), Enter doSpawn and "now playing", every one a posted key event ("button 3 (key)"), no pad press. Flash keys posted to the game's UI DE4D31B0 |
| mnk_fk_pass | Our pause, Scoreboard and Leaderboards | Both are our own pages now (nothing hands a pause row to the game's screens: `RunPauseRow` is unused), so the keys stay ours there; the game's own screens are met only out of the world (the deploy screen, the end of round) and from the main menu's rows of the game |
| mnk_round_ours, mnk_round_base | A round's end (time limit 2 minutes), with and without our squads and Flash keys | With them, R on the END OF ROUND scoreboard gave X (NEXT INFO SCREEN) and the next round loaded; both runs reached the next round and closed normally (the hang seen once at a round's end did not come back) |

Not covered by these runs: rebinding in the menu (the capture is the SDK's, unchanged), the deploy screen with keys (outside the world the keys press the pad as before), the mouse's own aim (look.cpp and the vehicle mouse are unchanged; N5 only scales vertical).

## Decisions

| N | Decision | Why |
|---|---|---|
| N1 | Keys and mouse never reach the game's pad in the world; the action map writes concepts in the `sub_822BDB90` hook | The user: native input, not a fake controller. The pad stays the controller's alone, so it is unchanged |
| N2 | Rows are the game's own actions, analog ones split into digital halves | Bad Company 2's PC shape (digital Move* concepts); every one of the 41 actions bindable |
| N3 | Seeded once from each player's `keybind_*` through the console layout | Nobody's keys change on the update |
| N4 | Keys' pitch before FlipY, as the controller's | Same behaviour as the old keys under every Vertical look / fly setting |
| N5 | Vertical mouse speed as a ratio of the horizontal | One new setting covers on foot and vehicles |
| N6 | The menu rows are the action map's; the prompts find the key through the live mapping | One place holds a key; prompts stay right in any seat |
| N7 | Controller and keyboard both live at once | Switching hands mid-match needs no mode |
| N8 | An analog row feeds, in each seat, the concepts that read its role input (its concept's input in the set's main seat) | One concept means different things per seat (steer vs gun); Bad Company 2's rebindable actions feed each seat's own map |
| N9 | No negative throttle: Move back hidden where its role is a trigger; S brakes and reverses | Measured: the game ignores c0 = -1 in a driver's seat |
| N10 | On the game's own screens the keys are the UI's own key events, posted as its input listener posts them, never the pad; Enter, Esc and the arrows always confirm, back and move | The screens read only the key events the UI makes from its buttons; that layer is the game's own, as Bad Company 2's menus take the keyboard's events |
| N11 | The mouse: the deploy screen's pointer as before, its clicks the UI's presses; elsewhere left A, right B, the wheel up and down | The screens have no mouse code; hit-testing each list's rows is its own step |
| N12 | No row hover on the game's own screens | None that a player meets has rows any more: the lists are our pages; the deploy screen has its pointer, the end of round and the dialogs only A and B |
| N13 | In the world the scoreboard's key is also Back's key event to the HUD | The scoreboard is the HUD movie's, not an action: no concept shows it |

## Found in the merge check (9 Dec 2026, 0.4.8.10)

- **On for everyone who plays with keyboard and mouse:** `bf_mnk_native` and `bf_flash_keys` are on by default. The
  first start writes the action map's rows (`bf_keys_<set>_<row>`, about 45 a set, and `native_keys_seeded`) into the
  settings file from the player's own `keybind_*`, which are left as they were. Squad accept and decline are new keys,
  F5 and F6.
- A key sent to the game's own screens as held is not let go when the screens stop taking the keys (`flash_keys.cpp`),
  so the game may see it held, for example Enter held while spawning.
- In a match the keyboard no longer presses the pad, so a key bound to Start other than Esc no longer opens the pause
  there (Esc still does).
- A seat whose mapping the game reaches from another caller than the one hooked would get no keys at all.
- `ReadLive` (`mnk_actions.cpp`) and `flash_keys.cpp` follow the game's pointers with the range check only, not the
  readable checks other hooks use, and now on every tick.
- The SDK's keyboard driver changed (`bf_mnk.h`, `keyboard_mouse_pad.cpp`): the SDK's files are new builds, for code
  signing and Smart App Control.
