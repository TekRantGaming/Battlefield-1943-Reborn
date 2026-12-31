// The features of task T-0214 in the game, on the features' frame (../../game/frame.h) and the draw path.
//
// textures: the texture patcher and the upscalers Reborn sets (rows 23, 42 and 43: D142, D160, D200, N13, win-0486,
//           D149; ../patcher.h): a load hook of the session's textures. The patcher looks at what Reborn asked once a
//           frame, and at a draw only when Reborn changed something since (api::set_versions().textures).
// skin:     the weapon skin Reborn sets (rows 22 and 33; ../skin.h, ../mesh.h, ../overlay.h): its copies drawn in place
//           of the gun's colour texture in the first person weapon's draws, made between the frames; at the scene's end
//           the storm's light on the gun's mesh and the overlay, after the night by night. Nothing is made and no draw
//           is hooked until a skin is worn.
// scope:    the picture in picture scope (row 21; ../scope.h, D168). Reborn notes its view only with bf_scope_pip on, a
//           developer's build's setting. The draws are hooked only while the lens is drawn.
//
// All three are on in the program. BF_FEATURES_EXTRAS=<list>, names separated by commas, leaves only those on (0: none).
// In a test's build (BF_FEATURES_CHECK, features/api/feature_switch.h) only the listed ones are on.
#pragma once
#include <cstdint>
#include <cstdio>

#include "../../../backend/backend.h"

namespace bf::render::features {
struct FeatureHost;
}

// The glue calls this once, when it makes its frame. With no session (host.session null) nothing is done.
void bf_features_extras_attach(const bf::render::features::FeatureHost& host);
// The glue's report: `feature extras ...` lines.
void bf_features_extras_report(FILE* out);
// Larger copies of textures made since the start (HD pictures, sharp text), for Reborn's diagnostics.
uint64_t bf_features_extras_pictures_made();

// For the sky's and the weather's features, once a frame on the draw's thread. `dark`: the cycle's darkness
// (NightLightsAmount): above 0.01 the skin's overlay waits for the night's picture. `wet`: how wet the weapon is
// (wet_count times wet_show), 0 to 1. Both 0 until told.
void bf_features_extras_set_sky(float dark, float wet);

// The image behind a view these features draw in place of a game texture's own: an HD picture (BC1, BC3 or RGBA8), a
// sharper copy of a text (R8 or RGBA8), or the weapon skin's copy (RGBA16F). One layer with all its levels, in
// SHADER_READ_ONLY_OPTIMAL between the passes. False: no view of these features, or its image is gone. On the draw's
// thread.
struct BfExtrasPicture {
  VkImage image = VK_NULL_HANDLE;
  VkFormat format = VK_FORMAT_UNDEFINED;
  uint32_t width = 0, height = 0, levels = 1;
  uint64_t number = 0;  // changes when a view's handle comes back for another image
  bool skin = false;
};
bool bf_features_extras_picture(VkImageView view, BfExtrasPicture& out);
