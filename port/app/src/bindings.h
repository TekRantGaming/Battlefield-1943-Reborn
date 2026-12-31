// The imports of the title bound to the platform groups' native answers (task T-0166).
//
// Each bound import is a function bf_app_imp_<Name> (BF_APP_IMPORT). app_build.py finds them in the objects
// and writes the glue of a build: __imp__<Name> for each one Reborn's code does not define, and the entry of
// bf::runtime::named_functions for every one, so that Reborn's own definitions find their original by name.
#pragma once

#include <cstdint>

#include <bf/runtime/context.h>

namespace bf::app
{

class AppHost;

// After the kernel state and the mounts exist (AppHost::setup).
void bind_platform(AppHost &host);
// After the load: what depends on the executable (its TLS sizes).
void bind_loaded(AppHost &host);
// When the host goes.
void unbind_platform();

// Whether a thread writes the game's millisecond count into its memory, once a millisecond, as ReXGlue does
// (BF_GAME_CLOCK_THREAD=1). Without it the game's GetTickCount reads the clock itself (bind_time.cpp).
bool game_clock_thread();

// The names Reborn's code of this build looks up with original_export, null ended (the glue of app_build.py).
const char *const *reborn_imports();

} // namespace bf::app

#define BF_APP_IMPORT(name) extern "C" void bf_app_imp_##name([[maybe_unused]] PPCContext &ctx, \
                                                              [[maybe_unused]] std::uint8_t *base)
