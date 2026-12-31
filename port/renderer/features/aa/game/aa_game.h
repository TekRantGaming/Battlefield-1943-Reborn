// The post antialiasing in the game (task T-0211): a listener of the features' frame (T-0209's frame.h) that
// antialiases the scene copy on our layer, where NativeXRenderer's ExecuteResolve does it (renderer.cpp: at a
// resolve of the scene caller into slice 0 of a destination of the output size, g_aa.Apply on its host texture).
// NativeXRenderer copies the finished texture and draws the passes over it. Here the resolve itself writes the picture
// that the passes read (HostSession::resolve_into), and the last pass is the first to write the texture: the same
// picture without that copy. Where the resolve cannot do so (ResolveInto) the texture is antialiased in place, as there.
//
// The method is Reborn's setting native_x_renderer_antialiasing, looked at once a frame and taken at once when it changes
// (its D804). A temporal upscaler's name (dlaa, dlss_*, fsr*, xess_*, taa) means no antialiasing here while the upscaler
// runs (bf_features_aa_set_temporal), and SMAA while it does not, as NativeXRenderer's ConfigureAntialiasing decides it.
// BF_FEATURES_AA=<method>, by the same names (aa.h parse_setting), goes over the setting, and 0 or off turns the
// antialiasing off. In a check build (features/api/feature_switch.h) only that variable counts, and unset means off.
//
// aa_game.cpp adds the feature "aa" to the glue's list of game features (frame.h, task T-0221): the glue calls
// bf_features_aa_attach when it makes its frame, and bf_features_aa_report when it writes its report. The listener reaches
// the session only through its public calls for a feature (session.h): the frame's command buffer, the resolve registry,
// the device and the allocator.
#pragma once
#include <cstdio>

namespace bf::render::features {
struct FeatureHost;
}

// The glue calls this once, when it makes its frame. With no session (host.session null) nothing is done.
void bf_features_aa_attach(const bf::render::features::FeatureHost& host);
// For the upscaler's feature: whether a temporal upscaler runs on the main view from this frame on. Off until it is told.
// Under the glue's lock.
void bf_features_aa_set_temporal(bool running);
// The glue's features_report calls this: `feature aa ...` lines.
void bf_features_aa_report(FILE* out);
