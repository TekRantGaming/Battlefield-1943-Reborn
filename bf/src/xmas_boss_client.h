// The Christmas boss mode in a player's game (xmas_boss_client.cpp; the mode itself: docs/CHRISTMAS-BOSS.md): the
// server's state (comms kind 18) drawn as the tree, its presents, its waves and the HUD's bars, with its sounds.
#pragma once

#include <cstddef>
#include <cstdint>

namespace rex::ui {
class ImGuiDrawer;
}

namespace bf1943::xmas_boss {

// comms.cpp: a state message from the joined server (only an official Reborn server's is passed on). `body` is what
// follows the kind byte.
void ClientPacket(const uint8_t* body, size_t size);
// comms.cpp: this game left the server (the state dropped at once).
void ClientLeft();
// Tests (BF_DEV_BOSS_CAM=1, dev builds): while the tree is up, a camera place and the point it looks at, one of three
// views of the fight in turn, five since the three stage fight (look.cpp puts the local camera there). False otherwise.
bool DevCamera(float from[3], float to[3]);
// The fight's HUD is up: the game's ticket bars, its flag row and the match's clock are hidden (world_sync.cpp's clock
// asks).
bool HudOwned();

}  // namespace bf1943::xmas_boss

namespace bf1943 {
void CreateXmasBossOverlay(rex::ui::ImGuiDrawer* drawer);  // xmas_boss_client.cpp: the boss mode's HUD (bf1943_app.cpp)
}  // namespace bf1943
