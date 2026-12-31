#include <rex/cvar.h>

REXCVAR_DEFINE_BOOL(bf_two_frames_in_flight, false, "BF1943/Performance",
                    "The game's frame throttle waits for the frame before the last presented one, so the game prepares "
                    "the next frame while the renderer draws the current one (one more frame of latency)");

namespace bf1943 {
bool TwoFramesInFlight() { return REXCVAR_GET(bf_two_frames_in_flight); }  // asked at each present (bind_frame.cpp)
}
