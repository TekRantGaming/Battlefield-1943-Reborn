// The game's own screens read the keyboard natively (docs/native-input.md, N10): out of the world (the deploy screen,
// Loading complete, the end of round, the game's own pages opened from our pause) the keys go to the game's UI as its
// own button presses (the key events its listeners post), and no longer press the pad.
#pragma once

#include <cstdint>
#include <string>

#include <rex/ppc/context.h>

namespace bf1943::flash_keys {

// The game's UI button numbers (sub_82417238 turns them into the Flash key codes the screens' scripts take).
enum Button : int {
  kUp = 0, kDown = 1, kLeft = 2, kRight = 3,
  kY = 4, kA = 5, kX = 6, kB = 7,
  kStart = 8, kBack = 9,
  kLB = 14, kLT = 15, kRB = 16, kRT = 17, kRS = 18,
};

// Keyboard & mouse on and bf_flash_keys.
bool Enabled();
// The pad hook (auto_join.cpp), at each of player 1's pad reads, on the game's thread: `ui` is the game's UI object
// (from its own calls), `screen` whether one of the game's own screens has the input (our menu closed, no chat, out
// of the world or the game's own page from our pause). The keys held become the UI's presses and releases.
void Tick(PPCContext& ctx, uint8_t* base, uint32_t ui, bool screen);
// The same read in the world, where the keys are the soldier's actions (mnk_actions.h): `playing` whether they are now,
// `keys` the ones that show the scoreboard (mnk::ScoreboardKeys). Held, they are the controller's Back to the HUD.
void PlayTick(PPCContext& ctx, uint8_t* base, bool playing, const std::string& keys);
// True while the game's screens take the keys (the pad gets none of them).
bool Active();
// A press and its release of a button, queued for the next reads (the deploy screen's pointer). False when the keys
// are not the screens' now.
bool Click(Button button);
// Whether a key or a click pressed a button since the last call (the deploy screen's own navigation).
bool TakeNavigation();
// A notch of the mouse wheel (look.cpp WheelNotch): up or down on a game screen without our pointer. False when the
// screens do not have it.
bool Wheel(int direction);

}  // namespace bf1943::flash_keys
