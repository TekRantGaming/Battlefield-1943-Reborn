# The input device in use: the switch notice and the controller's rumble

TekRantGaming's request (17 Dec 2026, for the 0.4.8.12 hotfix):

> We support controller and keyboard switching i would like a small notification at the top right of the screen when
> the input device has changed there is to be no sound for this and its to be small and unintrusive. whats most
> impotant here is that whilst a contoller is connected if a user then switches to keyboard and mouse the controller
> needs to stop getting vibrations sent to it and if the player then mid game picks the controller backup and starts
> using it then vibrations are sent again.

It is always on. There is no setting and no menu row. Code: `bf/src/input_device.cpp` and `input_device.h`.
Decisions: D1301, D1302 and D1303 in `bf/third_party/native-x-renderer/docs/decisions.md`.

## The device in use

There is one notion of "the device in use", the one the button prompts already followed (`game_menu.cpp` `device_`).
Two places decide it, as before:

- **Our menus** (`TrackDevice`): a controller press or a stick pushed past 16000 makes it the controller. Arrows,
  Enter, Esc, the menu letters, typing, a click, the wheel or a real mouse move make it the keyboard and mouse.
- **A match** (`NoteMatchDevice`, from `auto_join.cpp`'s pad read and `look.cpp`'s mouse):
  - The keyboard and mouse: a key or mouse button through the keyboard and mouse driver, the keyboard's Esc, or a real
    mouse move.
  - The controller: a button on the controller itself, a stick past 12000 (37%), or a trigger past 60 of 255.

Both now also tell `input_device::Note`, which keeps the same device for the notice and the rumble.

**What does not switch** (the hysteresis):
- A controller that is only connected, or a stick that drifts under those dead zones.
- A trigger resting under 60.
- A small mouse nudge. In a match the mouse needs 48 counts of moves of 2 counts or more within a quarter second; a
  hand resting on the mouse jitters by 1, and a bumped desk gives a few. In our menus it needs 16 units of the
  1280 x 720 stage within a quarter second, on two frames in a row. The menus' hover still follows any move, as before.

The button prompts get this hysteresis too. A nudge no longer turns the prompts to keys.

## The rumble

The game's only way to the motors is `XamInputSetState`. Our hook in `input_settings.cpp` applies Vibration on/off and
the strength, then `input_device::FilterRumble`:
- **The controller is in use, or nothing was used yet:** the request goes through as before.
- **The keyboard and mouse are in use:** both motors are sent as 0.
- **A benchmark is running** (`benchmark::Running()`, from its start until its report is taken): both motors are sent
  as 0, whatever the device, and a stop goes out as it starts (`input_device::StopRumble`), so a controller left on the
  desk does not shake through its explosions (TekRantGaming, 18 Dec 2026).

At the moment the keyboard and mouse take over, a stop goes out at once. It is a zero for both motors through the
SDK's input system (`IInputSystem::SetVibration`) to every user slot. So a rumble that is already running stops.
- The stop is sent on the game's own pad read (the thread the game sets the motors from), about 1 to 17 ms after the
  switch.
- If the game reads no pad for 250 ms (a level loading), the notice's overlay sends it instead.
- Every rumble path goes through this: SDL3 (`SDL_RumbleGamepad`, Windows, Linux, Steam Deck and ROG Ally) and XInput.
  Nothing in the game or the SDK uses trigger rumble.

When the controller is used again, the game's next request goes through. The game sends its motors on every frame
while it rumbles (about 60 a second), so a rumble that is still going resumes at once, and new ones work as before.

**Log:** `--bf_debug_rumble=true` (a setting, off by default) logs each request that changes:
- the motors asked for;
- whether they were SENT or HELD BACK;
- the running counts of sent, held back and stops.

The switches themselves are always logged:
- `BF input device: the keyboard and mouse now (rumble off: a stop goes to the controller)`
- `BF rumble: stop sent ...`

## The notice

A small dark slip with a picture and the device's name, "Keyboard and mouse" or "Controller". The text uses the
existing TR() keys, so it is translated in all six languages.
- **Look:** the new UI's dark film panel with a yellow edge, the Oswald UI font at 13.5 stage units, and pictures
  drawn with lines and shapes (no image files to load).
- **Where:**
  - In a match: the top right corner, 18 to 46 units down and 24 in from the edge. That is above the achievement slip
    (from 64) and right of the ticket bars (which end at x 823).
  - Over our menus: the player's card holds that corner, so the slip goes inside the page's first panel at its top
    right (100 down, 57 in).
- **When:** it fades in over 0.15 s, holds for 1.6 s and fades out over 0.4 s, with no sound.
  - Never at the start: the first device used is not a change.
  - There is never more than one slip. A change while it shows updates it in place and holds it from then, without
    fading in again.
  - Not over the shader page. Hidden with the rest of our overlays by the hide UI key and the benchmark.
- **Cost:** one atomic compare per input event when nothing changes, and one per frame in the overlay.

## Testing

Tools in `Recomp\input-switch\tools` (not in git):
- `is_match.ps1`: a Guadalcanal match with bots, the client auto joined, a `BF_MATCH_SCRIPT`, sound on and the window
  at the back. Loopback addresses 127.0.0.240-243.
- `is_menu.ps1`: our menus driven by `BF_MENU_STEPS`.

Frames are in `Recomp\input-switch\shots`, never in git. Key names for a script are `key=W`, `key=LMB` and so on
(`BF_TEST_MNK=1`). A script's `rt` and `lt` now count as the controller's.

- Example: `-Script '12:rt/2.5,14.5:key=W/1,18:rt/3,30:esc' -ExtraArgs @('--bf_debug_rumble=true')`.
