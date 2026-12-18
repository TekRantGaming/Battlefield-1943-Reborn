// The input device in use, keyboard and mouse or controller, and what follows it (TekRantGaming, 17 Dec 2026: "a
// small notification at the top right of the screen when the input device has changed ... no sound ... small and
// unintrusive. whats most impotant here is that whilst a contoller is connected if a user then switches to keyboard
// and mouse the controller needs to stop getting vibrations sent to it and if the player then mid game picks the
// controller backup and starts using it then vibrations are sent again"). Always on: no setting. docs/INPUT-DEVICE.md.
//
// The device is the one the prompts already follow (game_menu.cpp device_: TrackDevice in our menus, NoteMatchDevice
// in a match), told here at each real use (Note). Rumble (input_settings.cpp's XamInputSetState hook, the game's only
// way to the motors) passes only while the controller is the device; the moment the keyboard and mouse take over, a
// zero is sent to every controller so a rumble already running stops. The notice: a small dark slip at the top right
// for 2 s, with the device's picture and name, never at the start (the first device used is not a change).
#pragma once

#include <cstdint>

namespace rex::hid {
class IInputSystem;
}
namespace rex::ui {
class ImGuiDrawer;
}

namespace bf1943::input_device {

// A real use of a device (a press, a stick or trigger past its dead zone, the mouse moved or clicked): the device in
// use from now on. Any thread; one atomic compare when nothing changes.
void Note(bool keyboard_mouse);
// The keyboard and mouse are in use (no rumble). False until they are first used.
bool KeyboardMouseActive();

// The input system the stop is sent through (bf1943_app.cpp, at start).
void SetInputSystem(rex::hid::IInputSystem* input);
// The game's pad read (auto_join.cpp, the game's thread, where it sets the motors too): a stop the switch asked for is
// sent here. One atomic load when none is waiting.
void PadReadTick();
// The game's rumble request (input_settings.cpp), motors after the Vibration strength: zeroed while the keyboard and
// mouse are in use. bf_debug_rumble logs each request that changes, sent or held back, with the counts.
void FilterRumble(uint32_t user, uint16_t& left, uint16_t& right);
// A stop to every controller (both motors 0), sent at the game's next pad read: the benchmark's start (none during a
// benchmark: input_settings.cpp's hook zeroes every request while one runs; TekRantGaming, 18 Dec 2026: "during a
// benchmark there should be no controler vibrations sent").
void StopRumble();

// The notice (an overlay of ours; bf1943_app.cpp, before the UiHider).
void CreateNotice(rex::ui::ImGuiDrawer* drawer);

}  // namespace bf1943::input_device
