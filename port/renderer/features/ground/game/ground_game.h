// The marks on the ground in the game (docs/r2d/hud.md): the drawing in the sand of Wake Island's beach (../decal.h) and
// the rings of Capture the Flag (../rings.h), on the features' frame (../../game/frame.h).
//
// Both are drawn into the scene at the end of its opaque draws, where the frame says so. While the game gives neither,
// nothing is made and nothing is looked at. Their pipelines come from the program's workers, from the first mark on.
// NativeXRenderer draws them only with the ambient occlusion or the global light on, since it has no such moment without
// them; here they are always drawn.
//
// BF_FEATURES_GROUND=0 leaves both out.
#pragma once
#include <cstdio>

namespace bf::render::features {
struct FeatureHost;
}

void bf_features_ground_attach(const bf::render::features::FeatureHost& host);
// The report's lines, `feature ground ...`.
void bf_features_ground_report(FILE* out);
