/**
 * @file        hid/bf_mnk.h
 * @brief       The keyboard and mouse pad's additions for a title's own input code
 *
 * @license     BSD 3-Clause License
 *
 * @remarks     Battlefield 1943 Reborn's patch of the SDK (v0.10's rex/input/mnk additions, kept for v0.11's
 *              keyboard and mouse pad, src/hid/keyboard_mouse_pad.cpp): what the keys gave the pad at its last read
 *              (the game's own menus leave a key bound to a game action out of the pad state they take), keys held
 *              by tests without the window's focus, the mouse's look turned on and off by the title, and a bind's
 *              keys asked of the title at each read (a set of keys for each kind of vehicle).
 */

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include <rex/platform.h>

namespace rex::hid::bf {

/** The mouse moves the right stick (hid.mnk_mouse) and the pointer is locked only while this is on (default). */
REX_HID_API void SetMouseLookActive(bool active);
REX_HID_API bool IsMouseLookActive();

/** The buttons (XInput bits) the keys gave the pad at its last read, and whether a key pushed a stick or a trigger. */
REX_HID_API uint16_t LastKeyButtons();
REX_HID_API bool LastKeyAxes();
/** The triggers (0 or 255) and the left stick (-32767 to 32767, up positive) the keys gave at the last read. */
REX_HID_API uint8_t LastKeyTrigger(bool right);
REX_HID_API int16_t LastKeyLeftStick(bool y);
/** The right stick at the last read: the keys' and the mouse's own (hid.mnk_mouse), -32767 to 32767. */
REX_HID_API int16_t LastKeyRightStick(bool y);

/**
 * Native keyboard and mouse (Battlefield 1943 Reborn, 6 Dec 2026, docs/native-input.md): with the feed off the keys
 * and the mouse give the pad nothing (a neutral state, LastKey* all 0), and the title reads them as actions of its own
 * (KeysHeld). On by default: the keys press the pad's buttons as before.
 */
REX_HID_API void SetPadFeed(bool feed);
REX_HID_API bool PadFeed();
/** The buttons (XInput bits) whose binds the held keys press at the last read, given to the pad or not. */
REX_HID_API uint16_t HeldBindButtons();
/**
 * Whether any of the keys in a binding's text ("W,Up", "Shift+F", "LMB", "Mouse4") was held at the last read, by the
 * binds' own rules (a key named with no modifier counts whatever modifiers are held). Wheel notches are never held.
 */
REX_HID_API bool KeysHeld(std::string_view keys);

/** Tests: a key (a VirtualKey below 256) held as if pressed, with or without the window's focus. */
REX_HID_API void SetTestKey(uint16_t virtual_key, bool down);

/**
 * Where a bind's keys come from at each read: given a hid.keybind_* binding's name (keybind_a...), return true and
 * the keys as that setting's text ("Space", "C,Control") to use them instead of the setting's own; false keeps its own.
 */
using BindSource = bool (*)(std::string_view name, std::string& keys);
REX_HID_API void SetBindSource(BindSource source);

}  // namespace rex::hid::bf
