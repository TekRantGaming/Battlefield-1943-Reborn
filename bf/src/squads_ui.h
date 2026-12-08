// Squad management's pages (docs/SQUADS.md): the list both the pause's Squads card and the deploy screen's panel show,
// the answer box at the top of the screen (S5) and the deploy screen's panel (squads_ui.cpp).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <imgui.h>
#include "squads.h"

namespace bf1943::squads {

// One row of the squads list: a squad, a squad mate, a player to invite, an ask or invitation to answer, or an action.
struct Entry {
  std::string title;   // in capitals
  std::string detail;  // a line under it (members, a count)
  bool own = false;    // the player's own squad's rows
  bool prompt = false; // an ask or an invitation to answer
  bool locked = false; // a private squad
  // The A (or click) action, and the X (or the small button) action; op 0: none.
  uint8_t a_op = 0, x_op = 0;
  std::string a_label, x_label;
  int squad = 0;
  std::string target;
};
// The rows for what the player can do now (translated).
std::vector<Entry> Entries(const View& v);
// An entry's action: its A (`second` false) or its X.
void Act(const Entry& e, bool second);
// The squad's name as shown: "ABLE", "イ" in Japanese for Japan's.
std::string Shown(int team, int squad);

// From the deploy screen pointer's overlay (flash_mouse.cpp), each frame: the answer box and its keys, the last notice,
// and on the deploy screen (`deploy`) the squads panel beside it. `menu_open`: our menu is up (it shows its own).
void DrawOverlay(ImGuiIO& io, bool deploy, bool menu_open);

}  // namespace bf1943::squads
