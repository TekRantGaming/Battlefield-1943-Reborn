// Santa's Air Raid in a player's game (xmas_coral_client.cpp; the mode itself: docs/CHRISTMAS-CORAL.md): the server's
// state (comms kind 19) drawn as the gifts, crackers, Santa's sleigh and Krampus's depots, the snow from the match's
// clock, the sounds, and the HUD (the points, the score feed, health bars, markers, banners).
#pragma once

#include <cstddef>
#include <cstdint>

namespace rex::ui {
class ImGuiDrawer;
}

namespace bf1943::xmas_coral {

// comms.cpp: a state message from the joined server (only an official Reborn server's is passed on). `body` is what
// follows the kind byte.
void ClientPacket(const uint8_t* body, size_t size);
// comms.cpp: this game left the server (the state dropped at once).
void ClientLeft();
// Tests (BF_DEV_CORAL_CAM=1, dev builds): while the mode runs, a camera place and the point it looks at (look.cpp puts
// the local camera there): views of the gifts, a cracker, Santa when he is up, a depot, in turn. False otherwise.
bool DevCamera(float from[3], float to[3]);
// The mode's HUD has the top of the screen (its points in the game's ticket bars' place, its clock in the match
// clock's): world_sync.cpp draws no match clock.
bool HudOwned();

}  // namespace bf1943::xmas_coral

namespace bf1943 {
void CreateXmasCoralOverlay(rex::ui::ImGuiDrawer* drawer);  // xmas_coral_client.cpp: the mode's HUD (bf1943_app.cpp)
}  // namespace bf1943
