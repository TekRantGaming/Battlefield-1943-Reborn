// Each player's stats on our dedicated server (TekRantGaming, 16 Nov 2026: "expand upon what stats we collect like
// kills and K/D"; server_stats.cpp): counted from the game's own bookkeeping on the server, so no player's game can
// make up its own, and sent to the backend (server/player_stats.py) with the server's status every 5 seconds.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bf1943 {

// The counts since the last call, as the backend's "player_stats" message ({"op": "player_stats", "rows": [...]}),
// or "" when nothing changed. `map` is the map now running (its title, server_rotation.cpp). gm_host.cpp sends it.
std::string TakeServerStatsMessage(const std::string& map);

// From the server's tick: every 5 s, the counts as one line into bf_stats_file for our host (server/gmhost.py
// --stats-file sends each line to the backend). Nothing without the file (our built in host, gm_host.cpp, sends them).
void ServerStatsTick();

namespace server_stats {
// `n` more of `what` (a player_stats.py count: "kills", "deaths", "captures", ...) for the player `name`.
void Add(const std::string& name, const char* what, long long n = 1);

// The players on the server now (bots.cpp, once a second, the game's own player list): the life of a name no longer
// among them is closed (opt-server, 14 Dec 2026: a player dropped by a time-out or a crash gets no "gone from the server"
// event, so their life stayed open, their seconds and kit time went on being counted after they had gone, and their name
// never left the table: churn2, 82 names counted each report with 6 players on).
void NoteOnServer(const uint8_t* base, const std::vector<uint32_t>& players);

// While one lives (on the server thread), a death the mode itself causes (the Christmas boss sending a soldier to its
// carrier, or back onto its deck) is no suicide: the game's -10 award for it is made 0 and the stats count no death or
// suicide (13 Dec 2026: every send-back cost the player 10 points; the event is for fun).
struct ModeKill {
  ModeKill();
  ~ModeKill();
};
}  // namespace server_stats

}  // namespace bf1943
