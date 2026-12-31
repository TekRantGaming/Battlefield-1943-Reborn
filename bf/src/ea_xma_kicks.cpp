// The time of EA's control step, for Settings > Diagnostics.
//
// EA's mixer thread ("RWAudioCore Dac") runs a control step (sub_8218DBF8: per-tick callbacks, among them SndPlayer1's
// scheduler, which starts the sounds the game asked for) before each 256-sample mix tick. Its sounds were decoded in
// that step, and later in parallel behind it. Now a sound is decoded when its samples are due, so a start costs the step
// nothing (port/app/src/bind_sound.cpp).

#include <chrono>

#include "diagnostics.h"
#include <rex/hook.h>
#include <rex/ppc/context.h>

REX_EXTERN(__imp__sub_8218DBF8);
REX_HOOK_RAW(sub_8218DBF8) {
  const auto start = std::chrono::steady_clock::now();
  __imp__sub_8218DBF8(ctx, base);
  // Settings > Diagnostics: EA's control step's time (the black box's audio part; EA counts it against its budget).
  bf1943::diagnostics::NoteEaStep(
      std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
}
