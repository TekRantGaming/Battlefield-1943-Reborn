// The medals and ranks the game's own HUD announces to this player, kept for the pause menu's "This round" page
// (game_menu_career.inc). The original had the list too ("awardInRoundList"), on a screen our menus replace.
#pragma once

#include <string>
#include <vector>

namespace bf1943::round_medals {

struct Shown {
  std::string what, picture, sound, more;  // the HUD's own words for it: its text's key, its picture and its sound
  double at = 0;                      // ImGui's clock
};
// The message of a dog tag this player took, from the player `what`: 1, 2, 3 for its metal (bronze, silver, gold), 0 for any
// other message. (One lost is not announced.)
int DogTag(const Shown& s);
std::vector<Shown> List();  // this round's, the oldest first. Any thread.
void Clear();               // a new round, or another server

}  // namespace bf1943::round_medals
