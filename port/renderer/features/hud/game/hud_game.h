// The HUD in the game (docs/r2d/hud.md), on the features' frame (../../game/frame.h) and the draw path:
//
//   its place on a picture that is not 16:9, and its size (../hud_place.h): each of the HUD's draws gets a viewport
//     and a scissor of its own. At 16:9 with every size at 100 the draws are not hooked at all.
//   the crosshair left out while the player aims with a launcher or over an iron sight (../crosshair.h). The draws are
//     hooked only while Reborn asks for it.
//   the level of the reduced flashes (native_x_renderer_reduce_flashes), told to the features that flash.
//   the limiter of flashing lights and the colour vision filter (../comfort.h), as a filter of the present's chain:
//     whoever makes the chain gives it the filter.
//
// BF_FEATURES_HUD=0 leaves all of it out.
#pragma once
#include <cstdio>

namespace bf::render::features {
struct FeatureHost;
}
namespace bf::render::present {
class PictureFilter;  // ../../present/src/chain.h
}

void bf_features_hud_attach(const bf::render::features::FeatureHost& host);
// The report's lines, `feature hud ...`.
void bf_features_hud_report(FILE* out);
// For Chain::set_filter, on the thread that draws; null when the feature is switched off. It is never freed.
bf::render::present::PictureFilter* bf_features_hud_picture_filter();
