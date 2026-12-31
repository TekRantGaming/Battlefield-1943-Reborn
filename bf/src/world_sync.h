// The match's world: its clock and weather, kept by the match's host and followed by every player's game
// (world_sync.cpp; the host's side is gm_host.cpp's and server/gmhost.py's "BF43WRLD").
#pragma once

#include <string>

#include "port/weather_state_codec.h"  // the weather state and its wire encoding (WeatherSphere: LICENSE-WeatherSphere.md)
#include "port/weather_presets.h"      // the weather's presets by category, and the climate part (WeatherSphere)

namespace bf1943::world {

// What a match's host keeps, and what an admin sets (port/weather_state_codec.h WeatherSettings).
using Settings = ::weathersphere::WeatherSettings;

// The server joined ("ip:port", its host's port; "": none). From the menu's join.
void NoteJoined(const std::string& address);
// The joined server was listed as Classic (game_menu.cpp JoinReserved; TekRantGaming, 1 Dec 2026: Classic has no night
// or dawn, no volumetric clouds, no ground fog and no storms): its world is the original game's, whatever its host
// answers (Status::classic). False for Reborn Operations, a Custom Match or LAN. NoteJoined("") clears it.
void SetClassicWorld(bool classic);
std::string JoinedHost();  // the joined match's host ("ip:port"), empty: none
// The joined server is one of the Reborn servers (TekRantGaming, 4 Dec 2026: Community Night is "only going to be on one
// of our official servers ... if they join other servers, that their normal experience isn't changed"): listed by the
// main backend as official and not a promoted community host (ServerInfo::Reborn), never a Custom Match or LAN match.
// Only then does the game take the event's music and look (comms.cpp, packet 13) or a custom map from the server's
// host (custom_maps.cpp). game_menu.cpp JoinReserved sets it; NoteJoined clears it.
void SetJoinedReborn(bool reborn);
bool JoinedReborn();
// The joined server runs the Christmas event as the main backend lists it (ServerInfo::christmas; 0.4.8.11, TekRantGaming,
// 15 Dec 2026: community servers may run the event): an official one, or a community server whose build passed the
// backend's check (a hidden one is never said to run it), so its host can only stream the event's own music (gmhost.py
// music_allowed). Never a Custom Match, a LAN match or a server on another backend. Then the game takes the event's
// look, its modes' states and its music from the server's host as from an official one (comms.cpp). game_menu.cpp
// JoinReserved sets it; NoteJoined clears it.
void SetJoinedEvent(bool event);
bool JoinedEvent();
// The event's packets are taken from the joined server's host: a Reborn (official) server, or an event server above.
// Ours: or a match of this PC, or of a PC in the same network (game_menu.cpp JoinReserved; NoteJoined clears it).
void SetJoinedNear(bool near_by);
bool JoinedNear();
inline bool EventsTaken() { return JoinedReborn() || JoinedEvent() || JoinedNear(); }
// The key of the private match this game started (private_match.cpp makes it): shown to the host, it makes this
// game an admin there. "": none.
void SetAdminKey(const std::string& key);

struct Status {
  bool answered = false;  // the joined match's host keeps a world and answered lately
  bool admin = false;     // and lets this game change it
  Settings now;           // as it is now
  // The match's rules (match_rules.cpp), from a host that tells them (19 Nov 2026):
  int tickets = 0;          // each team's tickets at a round's start; 0: the level's own
  int time_limit = 0;       // minutes a round lasts; 0: none
  float time_left = -1;     // seconds left in the round when answered; -1: no limit or no round running
  double answered_at = 0;   // when (world::Now()), for the time left since
  // A Night Ops server (24 Nov 2026; an older host never says): its schedule drives the time, clouds, weather and fog,
  // and `held`: an admin's settings hold some of them for the rest of the round.
  bool night_ops = false;
  bool held = false;
  // 26 Nov 2026: the event is Daybreak (the answer's flag 16; night_ops is then set too: an event server).
  bool daybreak = false;
  // D254 (28 Nov 2026): the host says whether the match's weather system is on (flag 64, `weather_told`), and it is
  // (flag 32): on, the renderer's sky, volumetric clouds, rain and storm; off, the game's own sky, graded for the hour.
  // An older host never says; the game then keeps its own rule.
  bool weather_told = false;
  bool weather_system = false;
  // Classic (TekRantGaming, 1 Dec 2026): the joined server is Classic, its world the original game's and locked: the
  // host says so (the answer's flag 128), or the server was listed as Classic (SetClassicWorld). The settings above are
  // then the original game's whatever the host sent, and the panel (F9) changes nothing of the match's world.
  bool classic = false;
  // The weather by category (13 Dec 2026, gm_host.cpp bf_weather_categories): the preset the match's weather came
  // from, its temperature and its dust, from a host that sends them (`climate_told`; an older host never does).
  ::weathersphere::Climate climate;
  bool climate_told = false;
  const char* EventName() const { return daybreak ? "Daybreak" : "Night Ops"; }
};
Status Current();
// Which settings an admin moved (Request's `touched`; the host's World.TOUCHED in server/gmhost.py).
enum Touched : unsigned {
  kTouchDayNight = 1, kTouchHour = 2, kTouchDayMinutes = 4, kTouchCover = 8, kTouchRate = 16, kTouchWeather = 32,
  kTouchFog = 64, kTouchGroundFog = 128, kTouchWind = 256, kTouchCloudHeight = 512, kTouchStorm = 1024,
  kTouchStormType = 2048, kTouchFogHeight = 4096, kTouchFogSparse = 8192, kTouchAll = 0x3FFF,
};
// An admin's change: sent to the host, which every player's game then follows. `touched`: the settings moved (a Night
// Ops server takes only those, and holds them for the rest of the round).
void Request(const Settings& settings, unsigned touched = kTouchAll);
// With the weather's preset, temperature and dust (sent after the rest; a host from before reads none).
void Request(const Settings& settings, const ::weathersphere::Climate& climate, unsigned touched = kTouchAll);
// Night Ops: an admin's "Back to Night Ops": everything set this round back on the server's schedule.
void BackToNightOps();

// Ours: an admin ends the match, and the server goes on to its next map with everybody in it.
struct MapSkip {
  bool can = false;     // the joined server's host offers it to this game (an older one does not)
  bool coming = false;  // the match has ended, the next map is on its way
  std::string next;     // what comes next
};
MapSkip CurrentMapSkip();
void SkipMap();

// Seconds on world_sync's clock (Status::answered_at's).
double Now();

// Players' pings (TekRantGaming, 20 Nov 2026: "your active ping reported in the scoreboard ... how Call of Duty Black
// Ops 1 would show everyone's connection and ping, and World at War would even show you the number"). This game times
// its own round trip to the joined server's host (BF43PING, answered at once by every host), tells the host in its
// world ask, and a host that keeps them answers with every player's (world_sync.cpp). In milliseconds; -1 unknown (no
// match, an older host, a player whose game is older, or a bot).
int OwnPing();
int PingOf(const std::string& name);  // "[TAG]Name" or "Name"; the player's own name gives OwnPing()
// A bot (its scoreboard row says BOT, never a number): a name the joined server's host does not list among its joined
// players (bots wear no tag since 20 Nov 2026), or a "[BOT]" name from a server before that. False when the host
// keeps no such list (an older server).
bool IsBot(const std::string& name);

// The in-game admin panel (F9) is open: the mouse and the keys are its own.
bool AdminPanelOpen();

}  // namespace bf1943::world
