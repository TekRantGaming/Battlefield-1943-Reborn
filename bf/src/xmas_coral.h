// Santa's Air Raid on the dedicated server (xmas_coral.cpp; docs/CHRISTMAS-CORAL.md): what the other hooks ask of it.
// Its view of the world is mode 1's (xmas_boss.h: WorldPlayers, WorldSpawns, RoundCounters from bots.cpp and
// match_rules.cpp).
#pragma once

#include <cstdint>
#include <string>

struct PPCContext;

namespace bf1943::xmas_coral {

void ServerTick(PPCContext& ctx, uint8_t* base);  // server_rotation.cpp: every server tick
void RoundOver();                                  // server_rotation.cpp: the game's end of round
// match_rules.cpp: the mode's match length in seconds while a round of it runs (0: the server's own time limit).
double LimitSeconds();
// match_rules.cpp, the time is up: true if the mode ended the round itself (by its points).
bool TimeUp(PPCContext& ctx, uint8_t* base);
// The ticket setter's hook (xmas_boss.cpp): while the mode runs the tickets stand still; true with the tickets to set.
bool HoldTickets(uint8_t* base, uint32_t counter, float tickets, float* out);
// bots.cpp: the event server's switch is on, or a round of the mode still runs (switched off mid-round: it plays to its
// end): bots then fly at Coral Sea's targets instead of sitting it out.
bool BotsFly();
// bots.cpp: a round of the mode runs now (its pilots' raid targets and dogfights; not on other levels).
bool RaidOn();
// bots.cpp, a bot flying a plane: the target to fly at and shoot (true), where it will be a moment from now.
bool PlaneTarget(uint32_t player, int team, const float at[3], float target[3]);
// server_stats.cpp, a player killed: an enemy's kill scores for the killer's team (not a team kill, a suicide or a
// death to the world). `where` the victim's place, or null.
void NoteKill(int killer_team, const std::string& killer, int victim_team, const float* where);

// match_rules.cpp: the round's seconds since its counters started (-1: no round running).
double RoundElapsed();

}  // namespace bf1943::xmas_coral
