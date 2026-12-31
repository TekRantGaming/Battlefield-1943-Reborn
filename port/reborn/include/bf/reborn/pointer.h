// The mouse's arrow while a controller is in the hand.
//
// It stood in the middle of the menus for a player who never touched the mouse (TekRantGaming, 27 December 2026). A press or a
// push on a controller takes it away, and the mouse brings it back: a real way of it, a button or its wheel. A nudge of the
// desk does not. BF_POINTER_ALWAYS=1 is the way back.
#pragma once

#include <chrono>

namespace bf::reborn::pointer
{

using Clock = std::chrono::steady_clock;

// A controller is used. From any thread.
void controller_used();
// The window's thread: the mouse went this far, in pixels of the window; or a button of it, or its wheel.
void mouse_moved(float x, float y, Clock::time_point at = Clock::now());
void mouse_used();
// Whether the arrow stays away.
bool away();

} // namespace bf::reborn::pointer
