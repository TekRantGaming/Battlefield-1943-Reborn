// The shadow maps' scale (D92) and the soft shadows (D197, D258) of task T-0223 in the game,
// as a game feature of the features' frame (port/renderer/features/game/frame.h, task T-0221). The work itself is in
// the native draw (port/renderer/draw/src: targets.cpp, soft_shadows.cpp, constants.cpp); this file only hands it
// NativeXRenderer's settings, read from Reborn's own when the glue attaches its features and again at each Present:
//   - native_x_renderer_shadow_scale: HostSession::set_shadow_scale when it changed (NativeXRenderer's D953). A map
//     that exists at another raised scale keeps it until the session lets it go; every new one has the new scale;
//   - native_x_renderer_soft_shadows and native_x_renderer_soft_shadows_alpha_tested, in effect with the next frame.
//
// BF_FEATURES_SHADOWS=0 leaves all of it out: then nothing is set and every target stays at the render scale. In a
// check build (features/api/feature_switch.h) it is off unless the variable is 1. BF_FEATURES_SHADOWS_SCALE=<n> and
// BF_FEATURES_SHADOWS_SOFT=<off|soft|softer> stand in for the settings, for a test. The report's lines start
// "feature shadows".
#pragma once

#include "../../game/frame.h"

namespace bf::render::features::shadows {

// The feature's entry in the glue's list (frame.h GameFeature), for a test that attaches it by hand.
GameFeature& game_feature();

}  // namespace bf::render::features::shadows
