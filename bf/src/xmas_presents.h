// Present Run on the dedicated server (xmas_presents.cpp; docs/CHRISTMAS-PRESENTS.md): what the other hooks ask of it.
// Its view of the world is mode 1's (xmas_boss.h: WorldPlayers, WorldFlags, RoundCounters from bots.cpp and
// match_rules.cpp).
#pragma once

#include <cstdint>
#include <string>

struct PPCContext;

namespace bf1943::xmas_presents {

void ServerTick(PPCContext& ctx, uint8_t* base);  // server_rotation.cpp: every server tick
void RoundOver();                                  // server_rotation.cpp: the game's end of round
void LevelChange();                                // server_rotation.cpp: the game is changing the level
// match_rules.cpp: the mode's match length in seconds while a round of it runs (0: the server's own time limit).
double LimitSeconds();
// match_rules.cpp, the time is up: true if the mode ended the round itself (by its points).
bool TimeUp(PPCContext& ctx, uint8_t* base);
// The ticket setter's hook (xmas_boss.cpp): while the mode runs the tickets stand still; true with the tickets to set.
bool HoldTickets(uint8_t* base, uint32_t counter, float tickets, float* out);
// server_stats.cpp, a player killed (`victim` the game's player object): a carrier killed by the other team scores
// for the killer's team (the intercept) and drops its presents at once.
void NoteKill(int killer_team, const std::string& killer, uint32_t victim, int victim_team);
// bots.cpp, a bot on foot: where the mode wants it to go (true): a present to pick up, a tree to take its present to, a
// carrier of the other team to hunt. `carrying`: it carries a present (it keeps running for its tree, not fighting).
bool BotGoal(uint32_t player, int team, const float at[3], float goal[3], bool* carrying);
// The mode's round is running (bots.cpp: its goals asked).
bool Running();

}  // namespace bf1943::xmas_presents
