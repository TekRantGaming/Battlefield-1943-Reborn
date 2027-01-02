// Our Create Private Match (docs/MENUS-PLAN.md section 7): a dedicated server of our own started by the player's game
// on this PC, with our GameManager host inside it (gm_host.cpp). private_match.cpp has the details.

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace bf1943 {

struct PrivateMatchOptions {
  std::vector<std::string> maps;  // in turn, by key: wake, guadalcanal, iwo, coral
  bool upnp = true;               // ask the router to forward the match's port (UPnP)
  std::string name;               // its name in the backend's list
  // 13 Nov 2026, Network type LAN: the match's server answers the sign-in and matchmaking itself (lan_backend.cpp),
  // for this network's players, with no internet: nothing is registered with the main backend, no router is asked.
  bool lan = false;
  bool local = false;  // with lan: its backend answers this PC only (the map editor app's match, nobody else joins)
  bool offline = false;  // ours, with local: a match of the player's own against bots, so its career counts
  std::string careers_backend;  // with lan: the main backend's registry, where its players' careers are (careers.h)
  int lan_port = 0;    // with lan: its backend's FESL port (lan_backend.cpp bf_lan_backend_port); 0: 18241
  bool listed = false;  // Online: shown in everybody's server browser (Community), not only joined by its address
  uint16_t port = 0;    // the UDP port players reach it on; 0: the first free one from 18300
  int tick = 0;         // its tick rate (30, 60, 75, 100); 0: this game's own
  int bots = 0;         // bots in the match (bots.cpp, --bf_bots); 0: none
  // 27 Nov 2026 (TekRantGaming: "custom match screen parity in settings and bot counts ... a toggle for daybreak and
  // nightops presets like the servers have"): the match's size (player_limits.h kServerSizes: 24, 32, 64; the bots fill
  // to it) and its event (gm_host.cpp bf_world_event: 0 Classic, 1 Night Ops, 2 Daybreak; 3 Reborn Operations since
  // 0.4.8.9).
  int size = 24;
  int event = 0;
  // Reborn Operations (event 3), as the server manager passes them (server_rotation.cpp): its times ("night", "dawn",
  // "plain", separated by commas) and how its rounds are dealt ("deck" shuffled, "alternate" the times in turn, "list"
  // the maps' own order, an entry "wake:night" with its time). Coral Sea plays its rounds when it is in maps.
  std::string rotation_times, rotation_style;
  std::string password;  // only players who know it are let in; empty: none
  // The match's world (gm_host.cpp's bf_world_*; world_sync.cpp follows it).
  bool day_night = false;
  float time = 16.0f, day_minutes = 0.0f, cloud_cover = 0.35f, cloud_rate = 0.33f, weather = 0.0f, fog = 0.0f, ground_fog = 0.0f, wind = 0.3f;
  float cloud_height = 250.0f;  // metres (D293: 450 before)
  bool dynamic_storm = false;  // the weather builds to a storm over each round and eases again
  int storm_type = 0;          // D224: 0 a thunderstorm, 1 a hurricane
  // The weather by category (13 Dec 2026; WeatherSphere's port/weather_presets.h): the preset's id (empty: none), and
  // the quantities the presets add: the temperature (degrees C; snow under about 2) and the dust (0 to 1).
  std::string weather_preset;
  float temperature = 15.0f, dust = 0.0f;
  // The weather system (D254; the user, 28 Nov 2026): on, the renderer's sky, volumetric clouds, rain and storm in
  // every player's game; off, the game's own sky, graded for the hour. Weather and time's switch, or an event's.
  bool weather_system = false;
  // The match's rules (match_rules.cpp): each team's tickets (0: automatic, the map's own scaled to the size as on our
  // servers; -1: the map's own; else the count) and a round's time limit in minutes (0: none; a round then ends only
  // when a team has no tickets left).
  int tickets = 0, time_limit = 0;
  // Capture the Flag (ctf.cpp, D322): the match's mode ("ctf"; empty: each level's own) and the captures that win.
  std::string mode;
  int captures = 3;
  // Ours: the Christmas event (christmas_host.h). `maps`, `size` and `bots` are taken, the event brings the rest: its
  // mode on each of its four maps, its world and its weather. No maps: all four in turn.
  bool christmas = false;
  // The map editor's match (map_editor.cpp): the server reads this game's maps folder and takes the editor's reload
  // requests from its control folder. Empty: an ordinary match.
  std::string maps_dir, editor_control;
  // The benchmark's match (benchmark.cpp): the folder the server shares with the game (bf_benchmark_dir), and the
  // server at below normal priority (the game's own frames first; its processor time is measured apart).
  std::string benchmark_dir;
  bool below_normal = false;
  // More of the server's settings, each "--name" and its value (the benchmark's: its bots' seed). Empty: none.
  std::vector<std::pair<std::string, std::string>> extra;
};

struct PrivateMatchStatus {
  bool running = false;  // our server process is alive
  std::string state;     // the host's: starting, registered, no backend, port in use, refused, reconnecting; "" none yet
  std::string gid, address, map, why;
  std::string trouble;  // ours: the state "no map": why the server's PC cannot make any of them (level_making.h packed)
  std::string round_time;  // ours: Reborn Operations' round now: "night", "dawn", "plain"; else empty
  std::string reachable;  // "true", "false" or "null" (not known yet)
  int players = 0;
  uint16_t port = 0;  // the UDP port players reach it on
  // How many times the server was started again after a fault (0.4.8.9: a server whose crash guards passed over damage
  // ends at a round's end with exit code 3, server_rotation.cpp bf_server_restart_when_damaged, and is started again
  // here with the same settings and port, as the server manager does for a dedicated server). A change: the host's game
  // joins it again.
  int restarts = 0;
};

// The game's folders as the app resolved them (bf1943_app.h): the server reads the same game, keeps its own user folder.
void NotePrivateMatchPaths(const std::filesystem::path& game, const std::filesystem::path& user);
// Starts the server (an earlier one is stopped first); false with the reason when it cannot start.
bool StartPrivateMatch(const PrivateMatchOptions& options, std::string* why);
void StopPrivateMatch();
bool PrivateMatchRuns();                    // our server's process is alive
std::filesystem::path PrivateMatchUserDir();  // its user folder (careers.h), empty before the game's folders are known
// lan_backend.cpp: FESL ports for the map editor app's own backend that nothing on this PC holds (18241 when free;
// Theater 5 above, the registry 9 above); 0: none free.
int FreeLocalBackendPort();
PrivateMatchStatus ReadPrivateMatchStatus();
// The processor time our server process has used since it started, in seconds (-1: no server, or not known): the
// benchmark measures the share its own match server takes of the PC.
double PrivateMatchServerCpuSeconds();

// This PC's address on its network (the one other PCs of the network reach it at), or empty when it has none.
std::string LanAddress();

// A match this PC hosts: the backend gives joiners the address it saw the host register from, this PC's own public
// one, and many home routers do not loop a PC's packets to its own public address back in. Our socket calls
// (socket_fixes.cpp, socket_overlapped.cpp) send this game's packets for that address and port to 127.0.0.1 instead,
// and what comes back from 127.0.0.1 on that port reads as from that address. Addresses and ports in network order,
// as in a sockaddr_in.
void SetSelfHostedAddress(uint32_t ip, uint16_t port);
bool SelfHostedSend(uint32_t& ip, uint16_t port);     // ip changed to loopback when it is our own match
bool SelfHostedReceive(uint32_t& ip, uint16_t port);  // ip changed back to the public one

// Linux: ports below 1024 need root there, and the console's game sockets use them (a player's 1000, a server's 1003),
// so a guest bind to such a port gets one kHostPortShift higher on the host (socket_fixes.cpp). Traffic on this
// machine follows: a send to such a port on 127.x goes to the moved one, and a packet from a moved port on 127.x reads
// as from the guest's own. Other machines are not affected (they answer the port a packet came from). Identity on
// Windows. Ports and addresses in network order, as in a sockaddr_in.
constexpr uint16_t kHostPortShift = 30000;
uint16_t HostBindPort(uint16_t port);                  // the host port a guest bind to `port` gets
uint16_t HostSendPort(uint32_t ip, uint16_t port);     // a send's destination port
uint16_t GuestSourcePort(uint32_t ip, uint16_t port);  // a received packet's source port as the guest sees it
uint16_t GuestOwnPort(uint16_t port);                  // the socket's own port (getsockname) as the guest sees it
// macOS has only 127.0.0.1 on its loopback: there a 127.0.0.N is 127.0.0.1 with its own block of moved ports
// (socket_fixes.cpp). The address that goes with HostSendPort's and GuestSourcePort's port, from the same ip and port
// they were given; elsewhere `ip` as it is.
uint32_t HostSendAddress(uint32_t ip);
uint32_t GuestSourceAddress(uint32_t ip, uint16_t port);

}  // namespace bf1943
