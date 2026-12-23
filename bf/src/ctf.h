// Capture the Flag (decision D322; ctf_rules.h has the rules, ctf.cpp the server and the players' side, ctf_ui.cpp the
// HUD). The match's server runs it (--bf_match_mode=ctf); its host tells every player's game (comms kind 21).
#pragma once

#include <cstdint>
#include <string>

#include "ctf_rules.h"

#include <vector>

#include <rex/ppc/context.h>

struct ImGuiIO;

namespace bf1943::ctf {

// ---- the server

bool On();         // this server plays Capture the Flag (bf_match_mode ctf; the event's on Guadalcanal's rounds)
bool EventRound();   // a round of the event's CTF (ctf_mode.txt) on Guadalcanal: its own 15 minutes (match_rules.cpp)
double EventMinutes();  // its length from ctf_mode.txt ("minutes N"): -1 not given (15), 0 none of its own
void LevelChange();  // server_rotation.cpp: the level changes (the event's CTF looks for Guadalcanal again)
int Captures();    // the captures that win a round (bf_ctf_captures)
// From the server's tick (server_rotation.cpp): the level's flags found, the players' places read, the rules stepped.
void ServerTick(PPCContext& ctx, uint8_t* base);
// The ticket hook (sub_82335388, xmas_boss.cpp): in Capture the Flag a team's tickets are its captures still to
// concede, so every change but ours (and the time limit's end, match_rules.cpp) is held.
bool HoldsTicketChange();
void AllowTicketChange(bool allow);  // around our own call, and the time limit's
// For our GameManager host (gm_host.cpp): the state for every player's game, with a number that changes with it;
// empty when the server plays no Capture the Flag.
std::string HostBody(uint32_t* version);
// gm_host.cpp: a player's drop key (comms kind 22), by his name; his flag drops at the next tick where he stands.
void AskedToDrop(const std::string& name);
// gm_host.cpp: a player's use key at a flag (comms kind 23), by his name; for a second he takes a flag within reach.
void AskedToTake(const std::string& name);

// ---- a player's game

// comms.cpp: the host's state (kind 21).
void NoteFromHost(const uint8_t* data, size_t size);
// What the HUD shows (ctf_ui.cpp): as the host last said, for a few seconds.
struct View {
  bool on = false;
  int captures_to_win = 0;
  int captured[2] = {};  // each team's captures this round
  Flag flags[2];         // [0] the US's, [1] Japan's (pos, state, carrier_name; return_left in seconds)
  float return_left[2] = {};
  float return_progress[2] = {};  // how far its own team has returned each lying flag (0 to 1)
  int returners[2] = {};          // its own team in each lying flag's zone now
  float return_radius = 2.0f;     // that zone's radius (metres)
  uint16_t event_id = 0;
  Event event{kTaken, 0, "", 0};
};
View Current();
// The HUD (ctf_ui.cpp), every frame from the overlay (flash_mouse.cpp): the ticket bars' segments and the flags'
// states under them, the flags' markers, the events.
// `deploy`: the deploy screen is up (the player is not in the world: no markers).
void DrawOverlay(ImGuiIO& io, bool deploy, bool menu_open);
// From the pad hook (auto_join.cpp), on the game's thread: in a Capture the Flag match the national flag in a ticket
// bar (the HUD movie's _root.fCap.home.flag and .away.flag) blinks while that team's flag is taken.
void HudTick(PPCContext& ctx, uint8_t* base, uint32_t ui, bool level_loaded);
// The carrier's rules on his own game: from the mapper hook (native_input.cpp) on the game's thread, after the game's
// and the keys' mapping, with the tick's input state (guest address). No weapon, no sprint; the weapon switch on foot
// asks the host to drop the flag.
void CarrierInput(uint8_t* base, uint32_t state, bool on_foot);
bool Carrying();      // the local player carries a flag (as the host last said)
bool TakeDropAsk();   // comms.cpp: the drop key was pressed since the last call (send kind 22)
bool TakeTakeAsk();   // comms.cpp: the use key was pressed at a flag since the last call (send kind 23)
void TakePromptShown();  // ctf_ui.cpp, each frame it shows the take prompt: the use key now asks to take the flag
bool OnFoot();           // the local player was on foot at the last input tick (CarrierInput)
// tick_blend.cpp, after each skeleton update: its bone transforms (count of them, 64 bytes each from first_bone), placed
// (ctf_pose.cpp: the carrier's holding pose).
void SkeletonPosed(uint8_t* base, uint32_t first_bone, uint32_t count);
void SkeletonBegin(uint8_t* base, uint32_t first_bone, uint32_t count, uint32_t root);  // before it (root: r9)
// tick_blend.cpp's bone composers, inside a skeleton update: a bone's local rotation (a quaternion) or local transform
// (a matrix) of ours in place of the game's, in our guest memory; 0 to keep the game's.
bool PoseBone(uint8_t* base, uint32_t bone, uint32_t& position, uint32_t& rotation, uint32_t parent);
// ctf_world.cpp: the pole held in the fist of the posed carrier nearest `near` (within 1.6 m, posed in the last
// 0.3 s): its foot and its direction (the world's); `first_person`: the local carrier's, rebuilt from the camera now.
bool HeldPole(const float near[3], float foot[3], float axis[3], bool* first_person);
// A first person pole's matrix stretched into the arms' projection; `whole`: its axes too, else only its place.
void InArmsView(float m[16], bool whole);
// D551: the held pole's and flag's world matrices (as AwayMatrices sets them, InArmsView's included) to the renderer, which
// draws their draws again in the first person weapon's pass (the matrices name their draws).
void PublishHeld(const float pole[16], const float flag[16]);
// Where the soldier carrying team `team`'s flag is now (ctf_world.cpp, his soldier's own place), for the pose.
void NoteCarrierBody(int team, const float pos[3]);
#if defined(BF_DEV_TOOLS)
void DevNote(const char* what, const float at[3]);  // BF_DEV_CTF_BONES: a point in the camera's axes
void DevComposed(uint8_t* base, uint32_t bone, const float pos[4], const float rot[4], const float parent[16]);
#endif
uint32_t PoseMatrix(uint8_t* base, uint32_t bone, uint32_t local);
// Capture the Flag is on in this player's match: the Conquest flags' pictures are hidden (capture_points.cpp).
bool HideConquestFlags();

// The flags on the maps (the user, 12 Dec 2026: "The flag icons should also show on the Map, Deploy screen, Minimap,
// and 3D HUD; so that if taken, every player can see where that flag is moving"), each its team's national flag:
//   - the icon atlas (hud_glyphs.cpp's patcher, and shader_prep.cpp's copy for the pause menu's map): the two flags
//     painted into the lettered flags' H row (no level has eight lettered points), 22 x 14 texels each, from
//     cache\extracted\menu\flag_us.png and flag_jp.png; the number drawn (0 without the pictures);
int DrawNationalFlags(std::vector<uint8_t>& rgba, uint32_t width, uint32_t height, int scale = 1);
struct AtlasRect {
  int x, y, w, h;  // texels of the 512 x 256 atlas
};
AtlasRect NationalFlagRect(int team);
//   - the game's minimap and deploy screen map (sub_824354B0, hooked in ctf_ui.cpp): capture_points.cpp hands in
//     each item that map draws with its picture, and after it the flags are drawn by the game's own sprite call;
void NoteMapItem(uint32_t item, uint32_t icon);
//   - the pause menu's map (game_menu_map.inc): where each flag is to be drawn now (a taken one blinking).
struct MapFlag {
  int team;
  float x, z;
};
std::vector<MapFlag> MapFlags();

// The level is being made for Capture the Flag in this game (ctf_world.cpp builds the poles by it): a server by its
// mode, a player's game by the host's word (kind 21, which comes a few seconds before its level is made).
bool WorldIsCtf();

}  // namespace bf1943::ctf
