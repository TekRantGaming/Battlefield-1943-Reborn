// Native keyboard and mouse (roadmap days B4 and P6, docs/native-input.md): the keys and mouse buttons as action maps
// of their own, written into the game's input concepts, not pressed on a fake controller.
//
// In the world (on foot or in a seat) the SDK's keyboard driver gives the pad nothing (rex::hid::bf::SetPadFeed), so
// the game's pad is the controller's alone; the keys reach the game here instead, through the mapper hook
// (native_input.cpp, sub_822BDB90): each binding set (vehicle_binds.h) has one row per action of the game's own
// (EntryInputActionEnum, docs/input-concepts.md), its analog ones split into digital halves, and each row's keys are
// a setting bf_keys_<set>_<row> in the SDK's text ("W,Up", "LMB", "Shift+F", "WheelUp").
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace bf1943::mnk {

struct Row {
  const char* id;        // the setting's last part: bf_keys_<set>_<id>
  int input_concept;           // the game's concept (0..39)
  int sign;              // an analog concept's half: +1 or -1; 0 a one-sided analog or a digital concept
  const char* foot;      // what it does on foot (the infantry's tab)
  const char* vehicle;   // what it does in a vehicle (the vehicles' tabs)
};
const std::vector<Row>& Rows();
// "bf_keys_infantry_jump", ...
std::string RowCvar(int set, const Row& row);
// The row's label in a set's tab.
const char* RowLabel(int set, const Row& row);
// Whether the set's tab shows the row: an analog action only where one of the set's seats binds it (no brake on foot,
// no strafe in a vehicle).
bool RowShown(int set, const Row& row);
// A row's default keys in a set: the SDK's default keybind_* keys through the game's console layout of that set's
// seats (as the fake pad pressed them), or the row's own.
std::string RowDefault(int set, const Row& row);

// Native keyboard and mouse on (bf_mnk_native and Keyboard & mouse).
bool Enabled();
// The pad hook (auto_join.cpp), once a pad read: whether the game's input is hidden (our menu, chat, the driver) and
// whether the player is in the world. Turns the SDK's feed of the pad off in the world.
void PadRead(bool hidden, bool in_world);
// True while the keys are the game's through the concepts (feed off).
bool Active();
// Whether the keys are the soldier's now (Active, and no menu or chat of ours has them), and the keys that show the
// scoreboard while held in the set the seat uses: the Command / score row's and the Scoreboard row's.
bool Playing();
std::string ScoreboardKeys();
// The mapper hook (native_input.cpp), after the game's own mapping and the mouse's writes: the active set's keys into
// the state (guest address), and the live mapping read for the prompts.
void Apply(uint8_t* base, uint32_t state, uint32_t mapper);
// A notch of the mouse wheel (look.cpp WheelNotch): the rows whose keys name it are pressed for a little over a game
// tick. False when native input is off (the old way then).
bool WheelNotch(int direction);
// The keys of the rows the game's layout puts on a game button in this seat ("a", "lt", "up", "rs_lr", "rs_ud",
// "ls_lr", ...), for the HUD's prompts; false when native input is off or none is found.
bool KeysForPadButton(std::string_view button, std::string& keys);
// At the start, once the saved settings are applied (game_menu.cpp): the first start with the action map seeds every
// row from the player's own keybind_* keys through the console layout, so nobody's keys change. True when `values`
// changed.
bool SeedKeys(std::map<std::string, std::string>& values);

}  // namespace bf1943::mnk
