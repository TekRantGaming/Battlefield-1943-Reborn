// Each player's stats on our dedicated server (TekRantGaming, 16 Nov 2026: "expand upon what stats we collect like
// kills and K/D"; server_stats.cpp): counted from the game's own bookkeeping on the server, so no player's game can
// make up its own (careers.cpp sends them on).
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace bf1943 {

// Once a second from careers.cpp's own thread, with bf_stats_file: careers.cpp's messages into the file for our host (server/gmhost.py --stats-file)
// and the backend's lines from <file>.in. Nothing without the file (our built in host, gm_host.cpp, carries them).
void StatsFileTurn();

namespace careers {
void NoteServer(uint32_t server);  // careers.cpp: the server's object
}
namespace server_stats {
// Each player's counts since the last call: what the original game does not count itself (careers.cpp sends them).
std::map<std::string, std::map<std::string, long long>> TakeCounts();
// The map being played as the counters name it: wake, iwo, guadalcanal, coral ("" none of them).
std::string MapNow();
// `n` more of `what` ("captures", "botkills", ...) for the player `name`.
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
