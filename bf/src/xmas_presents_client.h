// Present Run in a player's game (xmas_presents_client.cpp; the mode itself: docs/CHRISTMAS-PRESENTS.md): the server's
// state (comms kind 20) drawn as the trees at the flags, their piles, the presents on the ground and on the carriers'
// backs, the sleigh and its golden present, the sounds, and the HUD (the points, the feed, markers, banners).
#pragma once

#include <cstddef>
#include <cstdint>

namespace rex::ui {
class ImGuiDrawer;
}

namespace bf1943::xmas_presents {

// comms.cpp: a state message from the joined server (only an official Reborn server's is passed on). `body` is what
// follows the kind byte.
void ClientPacket(const uint8_t* body, size_t size);
// comms.cpp: this game left the server (the state dropped at once).
void ClientLeft();
// Tests (BF_DEV_PRESENTS_CAM=1, dev builds): while the mode runs, a camera place and the point it looks at (look.cpp
// puts the local camera there): at eye height by a carrier, a tree and its pile, a present on the ground, the golden
// present or the sleigh when they are out. False otherwise.
bool DevCamera(float from[3], float to[3]);
// The mode's HUD has the top of the screen (its points in the game's ticket bars' place, its clock in the match
// clock's): world_sync.cpp draws no match clock.
bool HudOwned();

}  // namespace bf1943::xmas_presents

namespace bf1943 {
void CreateXmasPresentsOverlay(rex::ui::ImGuiDrawer* drawer);  // xmas_presents_client.cpp: the mode's HUD (bf1943_app.cpp)
}  // namespace bf1943
