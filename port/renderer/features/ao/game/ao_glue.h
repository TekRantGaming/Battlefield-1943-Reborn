// The ambient occlusion and the global illumination in the game (task T-0212, in the program since track api of
// docs/recomp-into-decomp.md), as a game feature of the features' frame (port/renderer/features/game/frame.h, tasks
// T-0221 and T-0224): ao_glue.cpp adds the feature "ao" to the glue's list, and the glue
// (features/api/session_features.cpp) attaches it when it makes its frame. No private member of the session is named.
// Its listener hears:
//   - every drawn draw (Listener::drawn), with its surfaces and the main view before it: the projection vote and the
//     scene's targets (OpaqueEffects::draw). The undergrowth is kept by a draw hook (KeepOut);
//   - every Resolve before ours is recorded (Listener::before_resolve): the effects at the AO point, on the frame's
//     command buffer (HostSession::frame_commands), then HostSession::flush; and the start of the Resolve's timer;
//   - every Resolve after ours (Listener::after_resolve): the end of the timer;
//   - Present: the effects' frame end, the settings of the next frame, and in a check build NativeXRenderer's hidden HUD
//     (Frame::set_hud_hidden).
//
// Settings: Reborn's own (native_ao_* and native_gi_*), read once a frame with NativeXRenderer's limits
// (GtaoSettings::FromCvars, SsgiSettings::FromCvars). In a check build, and with BF_FEATURES_AO_SETTINGS, that variable's
// names and values ("native_ao_mode=1,native_ao_samples=2,native_gi_mode=1,...") go over NativeXRenderer's defaults
// instead.
// On in the program, off in a check build without BF_FEATURES_AO=1 (features/api/feature_switch.h).
//   BF_FEATURES_AO_FLUSH=0      the session's commands are not submitted right after the effects ran (on by default:
//                               the GPU then begins the effects while the game records the rest of the frame).
//   BF_FEATURES_AO_TIMES=1      each Resolve of ours is timed on the CPU, with the session's vertex resolve writes
//                               (D140, a read back that waits for the GPU) and submits it made, and the AO point's place
//                               among them; whether our effects are on or not. The report's "feature ao" timing lines.
//   BF_FEATURES_AO_HIDE_HUD=1   for the test of the frame's hooks: native_x_renderer_hide_hud, read at each Present,
//                               is told to the frame. The program tells it itself (port/app/src/bind_render_draw.cpp).
#pragma once

#include "../../game/frame.h"
#include "../src/opaque_effects.h"

namespace bf::render::features::ao {

// The feature's entry in the glue's list (frame.h GameFeature), for a test that attaches it by hand.
GameFeature& game_feature();

// For the upscaler's feature: what the effects take from it (OpaqueEffects::FrameInputs), from the next AO point on. The
// camera's vote is of one frame and goes at Present; the rest stays until the next call. Under the glue's lock.
void set_frame_inputs(const OpaqueEffects::FrameInputs& inputs);

}  // namespace bf::render::features::ao
