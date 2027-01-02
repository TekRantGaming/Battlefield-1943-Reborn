// Direct deployment-map mouse selection; independent of native pad handling.
#pragma once

#include <cstdint>
#include <rex/ppc/context.h>
#include <string>
#include <vector>

namespace bf1943 {
struct SpawnMouseMarker {
  std::string name;
  uint32_t entity = 0;
  float x = 0, y = 0; // actual movie marker origin in 1280x720 stage units
};
std::vector<SpawnMouseMarker> SpawnMouseMarkers();
void SpawnSelectionFocus(bool focused);
bool QueueSpawnSelection(const std::string &point_name,
                         uint32_t capture_entity);
void CancelSpawnSelection();
// Ours: Large Conquest and the Isle of Arran, which the deploy screen has no marks of its own for: where its flags stand on the picture is worked out from
// their places, and the controller and the keys choose here (docs/r2d/large-map.md). A direction on the map (right and down
// positive), or the next (1) or the one before (-1).
bool SpawnByOwnMap();
void StepSpawnSelection(float right, float down, int next);
void ProcessSpawnSelection(PPCContext &ctx, uint8_t *base, uint32_t ui,
                           bool allowed, bool navigation);
// A number member (such as _visible) set on movie clips of the game's Flash player, each found by its whole path
// ("_root.fCap.home"), through the interpreter's own SetMember: the clips set (-1 with no player yet). Capture the
// Flag hides Conquest's ticket bars with it (ctf_ui.cpp, D322).
int SetClipMembers(PPCContext &ctx, uint8_t *base, uint32_t ui,
                   const std::vector<std::string> &clips, const char *member,
                   int value);
} // namespace bf1943
