// Our GameManager host inside a dedicated server (bf_gm_backend set): the work of server/gmhost.py done in the
// server's own process, so a player's PC can host a match with nothing else installed (our Create Private Match,
// docs/MENUS-PLAN.md section 7; private_match.cpp starts the server). The same layers and messages as gmhost.py,
// ported line for line (its header comment and docs/02-dedicated-server-join.md): the EA tunnel, the link's reliable
// and unreliable sequence numbers, the game link's kinds, the GameManager hello, roster and join, and the game's own
// datagrams passed to the server's game socket (UDP 1003) and back. One thread: one UDP socket for every player
// (bf_gm_listen), one socket per player to the game server, and one TCP link to the backend's server registry (one JSON
// object per line, plasma.py's Registry: register and status out; registered, reachable, join and refused in).
//
// The server package keeps gmhost.py (the official key, the test delay). This host has neither: it is for a match a
// player's own game starts, not listed by default (friends join by Direct connect), and it ends with that game
// (bf_gm_parent_pid).

#define FD_SETSIZE 256  // up to 24 players' sockets to the game server, the players' socket, the backend's link

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <rex/cvar.h>
#include <rex/logging.h>

#include "server_list.h"  // JsonField, JsonString; winsock2.h
#include "private_match.h"  // HostSendPort
#include "map_transfer.h"   // custom maps asked for by players' games (BF43MAPQ)
#include "custom_maps.h"    // a custom map's own world (map_file.h World)
#include "server_stats.h"   // each player's counts, sent with the status
#include "careers.h"
#include "squads.h"         // the players' squad requests (docs/SQUADS.md)
#include "ctf.h"  // Capture the Flag's state to every player (D322)
#include "update.h"  // ours: IsNewerVersion
#include <bf/reborn/rush.h>  // ours
#include "port/weather_state_codec.h"  // the weather's fields in the world sync (WeatherSphere: LICENSE-WeatherSphere.md)
#include "port/weather_presets.h"      // the weather's presets by category, and the climate part (WeatherSphere)
#include "port/storm_wander.h"         // D522: a dynamic storm's intensity on a timer (WeatherSphere)
#include <bf/reborn/christmas_host.h>  // ours: the Christmas event in a match of this PC
#include <bf/reborn/tick_files.h>  // ours: the small files, off the server's tick

#if defined(_WIN32)
#include <natupnp.h>
#include <oleauto.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#endif

REXCVAR_DECLARE(bool, server);          // server_mode.cpp
REXCVAR_DECLARE(std::string, user_data_root);
REXCVAR_DECLARE(std::string, bf_rotation_times);  // server_rotation.cpp: Reborn Operations' times
REXCVAR_DECLARE(bool, bf_squads);       // squads.cpp
REXCVAR_DEFINE_STRING(bf_gm_backend, "", "BF1943",
                      "A dedicated server's own GameManager host: the backend's server registry (host:port). Empty: "
                      "none (the server package runs server/gmhost.py)");
REXCVAR_DEFINE_STRING(bf_gm_listen, "0.0.0.0:18300", "BF1943", "Where players' games reach our GameManager host (UDP)");
REXCVAR_DEFINE_STRING(bf_gm_name, "Private match", "BF1943", "The match's name in the backend's list");
REXCVAR_DEFINE_STRING(bf_gm_description, "", "BF1943", "The match's description in the server browser");
REXCVAR_DEFINE_STRING(bf_gm_password, "", "BF1943",
                      "The match's password (Custom Match): only a player whose game showed it first is let in; empty: "
                      "none");
// The match's world: its clock and weather, kept here and asked for by every player's game (world_sync.cpp), so all
// see the same hour and the same sky; an admin's game may change them while the match runs. 14 Nov 2026: "cloud
// coverage, rate, weather percentage, day/night adjustment and time scale settings and sliders for servers and in
// the create match menu ... in-game admin controls for whoever creates a custom match ... giving player IDs admin
// panel access in-game". server/gmhost.py keeps the same for the server package.
REXCVAR_DEFINE_BOOL(bf_world_day_night, false, "BF1943/World", "The match has day and night: the light follows its clock");
REXCVAR_DECLARE(int32_t, bf_match_tickets);     // match_rules.cpp
REXCVAR_DECLARE(double, bf_match_time_limit);
REXCVAR_DEFINE_DOUBLE(bf_world_time, 16.0, "BF1943/World", "The match's time of day at its start, 0 to 24");
REXCVAR_DEFINE_DOUBLE(bf_world_day_minutes, 0.0, "BF1943/World",
                      "Minutes a whole day and night take in the match; 0: the time stands still");
REXCVAR_DEFINE_DOUBLE(bf_world_cloud_cover, 0.35, "BF1943/World", "The match's cloud cover, 0 to 1");
REXCVAR_DEFINE_DOUBLE(bf_world_cloud_rate, 0.33, "BF1943/World",
                      "How fast the match's clouds form and change, 0 to 1");
REXCVAR_DEFINE_DOUBLE(bf_world_weather, 0.0, "BF1943/World", "The match's weather, 0 fair to 1 a storm");
REXCVAR_DEFINE_DOUBLE(bf_world_fog, 0.0, "BF1943/World", "The match's distance fog, 0 to 1");
REXCVAR_DEFINE_DOUBLE(bf_world_ground_fog, 0.0, "BF1943/World", "The match's ground fog, 0 to 1");
REXCVAR_DEFINE_DOUBLE(bf_world_ground_fog_height, 0.5, "BF1943/World",
                      "How deep the match's ground fog is, metres (0.2 to 5; 0.5 is shin high)");
REXCVAR_DEFINE_DOUBLE(bf_world_ground_fog_sparse, 0.7, "BF1943/World",
                      "How sparse the match's ground fog is, 0 everywhere to 1 a few small patches");
REXCVAR_DEFINE_DOUBLE(bf_world_wind, 0.3, "BF1943/World", "The match's wind, 0 calm to 1 a gale");
REXCVAR_DEFINE_DOUBLE(bf_world_cloud_height, 250.0, "BF1943/World",
                      "The match's cloud base over the sea, metres (100 to 1500): low, the planes fly through the clouds");
REXCVAR_DEFINE_BOOL(bf_world_dynamic_storm, false, "BF1943/World",
                    "The match's weather builds to a storm over each round and eases again (from bf_world_weather; "
                    "over the round's time limit, else over 30 minutes)");
// D224 (the user, 20 Nov 2026: "make the Hurricane and storm-type that can be selected, but by default we just run the
// regular storm"): the storm's type, NativeXRenderer's storm.h StormType.
REXCVAR_DEFINE_INT32(bf_world_storm_type, 0, "BF1943/World",
                     "The match's storm: 0 a thunderstorm (the default), 1 a hurricane; both local to where they are");
// The weather by category (the user, 13 Dec 2026: "separate our weather into categories ... Rain, Snow, Dust; and then
// their own storm selection"; WeatherSphere's port/weather_presets.h): the preset the match's weather came from (its
// quantities are set in the cvars above by whoever started the match), and the two quantities the presets add, the
// temperature (snow) and the dust. Sent to every player's game after the answer's other parts (bf_weather_categories).
REXCVAR_DEFINE_BOOL(bf_weather_categories, true, "BF1943/World",
                    "The weather chosen by category and preset (Clear, Rain, Snow, Dust; their storms) in Custom Match "
                    "and F9, and the match's temperature and dust sent to every player's game; off, the weather "
                    "percentage and storm type alone as before");
REXCVAR_DEFINE_STRING(bf_world_weather_preset, "", "BF1943/World",
                      "The preset the match's weather came from: clear, rain, snow or dust (Fair), or a storm and its "
                      "intensity (thunderstorm, hurricane, blizzard, sandstorm, each _light, _medium, _heavy or _full), "
                      "or <line>_custom once moved by hand; empty or none: none");
// D522 (the user, 14 Dec 2026: "when dynamic storm is enabled, this should follow the atmospherekit's measured weather
// changes, so it can randomly curve between light, medium, heavy, and full based on the same timer"): with the dynamic
// storm on and a storm chosen (bf_weather_categories), its intensity wanders among Storm - Light to Full on
// AtmosphereKit's timer (WeatherSphere port/storm_wander.h) instead of the one build over the round.
REXCVAR_DEFINE_BOOL(bf_world_storm_wander, true, "BF1943/World",
                    "D522: a dynamic storm with a storm type chosen wanders between Storm - Light, Medium, Heavy and "
                    "Full on a timer (AtmosphereKit's weather changes); off, it builds over the round as before");
REXCVAR_DEFINE_DOUBLE(bf_world_storm_wander_min, 200.0, "BF1943/World",
                      "D522: the shortest time between a wandering storm's changes, seconds (the reference data's: 200)");
REXCVAR_DEFINE_DOUBLE(bf_world_storm_wander_max, 300.0, "BF1943/World",
                      "D522: the longest time between a wandering storm's changes, seconds (the reference data's: 300)");
REXCVAR_DEFINE_DOUBLE(bf_world_storm_wander_blend, 0.35, "BF1943/World",
                      "D522: how long a wandering storm's change takes, as a share of its interval (measured: 0.35)");
REXCVAR_DEFINE_BOOL(bf_world_storm_wander_soft, true, "BF1943/World",
                    "D649: a wandering storm leaves and reaches its calm level smoothly (off: its weather jumps there)");
REXCVAR_DEFINE_DOUBLE(bf_world_temperature, 15.0, "BF1943/World",
                      "The match's air temperature, degrees C: under about 2 what falls is snow (all of it under -1)");
REXCVAR_DEFINE_DOUBLE(bf_world_dust, 0.0, "BF1943/World",
                      "The match's dust in the air, 0 none to 1 a sandstorm (kept and sent; not drawn yet)");
REXCVAR_DEFINE_INT32(bf_world_aurora, 0, "BF1943/World",
                     "The match's aurora in the night sky: 0 off, 1 calm, 2 moderate, 3 strong, 4 extreme (D661)");
REXCVAR_DEFINE_INT32(bf_world_date, 0, "BF1943/World",
                     "The match's date, a day of 1943 (1 to 365), for the sun's path, the moon and the stars; 0 none (D662)");
// Night Ops and Daybreak in a Custom Match (TekRantGaming, 27 Nov 2026: "custom match screen parity in settings ... a
// toggle for daybreak and nightops presets like the servers have"): the match runs the event's schedule as the server
// package's host does (server/gmhost.py World: NIGHT_OPS_STAGES, DAYBREAK_STAGES), and says so to every player's game.
// 0.4.8.9 (TekRantGaming, 6 Dec 2026: "all of the benefits of the server also are included in the client"): 3, Reborn
// Operations as the server package runs it, each round's map and time dealt by the server's rotation
// (server_rotation.cpp, bf_rotation_times and bf_rotation_style) and switched here from its rotation_event.txt.
REXCVAR_DEFINE_INT32(bf_world_event, 0, "BF1943/World",
                     "The match's event: 0 none (Classic), 1 Night Ops (18:30, a storm building with the tickets), 2 "
                     "Daybreak (06:10, the same build), 3 Reborn Operations (Night Ops, Daybreak and Daytime (Classic) "
                     "rounds as the rotation deals them); the schedule then drives the clock, clouds, weather and fog");
// D254 (the user, 28 Nov 2026: "if Weather is off, then the default game sky should be used for day and night (graded
// for proper night-time). Weather system and volumetric clouds only used if Weather is enabled in custom match/server
// settings"): told to every player's game in the world answer (flags 32 and 64); an event (Night Ops, Daybreak) has it.
REXCVAR_DEFINE_BOOL(bf_world_weather_system, false, "BF1943/World",
                    "The match's weather system: on, players' games draw the renderer's sky, volumetric clouds, rain and "
                    "storm; off, the game's own sky, graded for the hour (Night Ops and Daybreak always have it)");
REXCVAR_DEFINE_STRING(bf_world_admins, "", "BF1943/World",
                      "Player IDs (as the game's settings show them, separated by commas) whose games may change the "
                      "match's world while it runs");
REXCVAR_DEFINE_STRING(bf_world_admin_key, "", "BF1943/World",
                      "A key that makes the game showing it an admin of the match's world (the game that starts a "
                      "private match makes one for itself); empty: none");
REXCVAR_DEFINE_BOOL(bf_gm_listed, false, "BF1943", "Listed in the server browser (else joined by Direct connect only)");
REXCVAR_DEFINE_INT32(bf_gm_max_players, 24, "BF1943", "The most players the backend sends to the match");
REXCVAR_DEFINE_STRING(bf_gm_status_file, "", "BF1943",
                      "The host's state as JSON for the game that started this server (registered, game, address, "
                      "reachable, players)");
REXCVAR_DEFINE_BOOL(bf_gm_upnp, false, "BF1943", "Ask the router to forward bf_gm_listen's port to this PC (UPnP)");
REXCVAR_DEFINE_STRING(bf_gm_region, "", "BF1943",
                      "A dedicated server's own GameManager host: where the server is, one of the region codes "
                      "(regions.h: gb, de, us-east...); the server browser shows its name and flag");
REXCVAR_DEFINE_INT32(bf_gm_tick, 30, "BF1943",
                     "A dedicated server's own GameManager host: the tick rate in Hz told to the server browser (the "
                     "game's own 30 today)");
REXCVAR_DEFINE_INT32(bf_gm_parent_pid, 0, "BF1943",
                     "End this server when that process (the player's game that started it) ends");

namespace bf1943 {
std::filesystem::path ExecutableDir();  // shader_prep.cpp
const char* BfVersion();  // pipeline_upload.cpp
int TickRate();           // tick_rate.cpp: the simulation rate this server runs at (bf_tick_rate)
std::vector<std::string> RotationTitles();  // server_rotation.cpp: the maps in turn, by title
std::string RotationNextTitle();            // ours, server_rotation.cpp: the map after this round
std::string RotationMode();                 // ours, server_rotation.cpp: this round's mode for the server lists
std::string RotationNeeds(bool flags);      // ours, server_rotation.cpp: the oldest game that knows all of the rotation
bool RotationHasRush();                     // ours, server_rotation.cpp: some of the rotation's rounds are
std::string CurrentMapTitle();              // server_rotation.cpp: the one running now
int BotsPlaying();                          // bots.cpp: the bots on this server now (the browser's "(4) 0 / 24")
struct MatchClock {  // match_rules.cpp: the match's rules and the round's clock
  int tickets = 0;
  int time_limit = 0;
  float seconds_left = -1;
  uint32_t round = 0;
  float left = 1;
};
MatchClock CurrentMatchClock();
bool RequestMapSkip(const std::string& who);  // ours: match_rules.cpp, an admin ends the match; false: it ends already
bool MapSkipComing();                         // ours: match_rules.cpp, the next map is on its way
std::string NextMapSaid();                    // ours: server_rotation.cpp
// bots.cpp: a player's chat line as this host relayed it (a bot may answer it).
void BotsHeardChat(const std::string& name, int team, int squad, int channel, const std::string& text);
std::string LastLevelFolder();              // level_variants.cpp: the level loaded last
}  // namespace bf1943

namespace {
using bf1943::JsonField;
using Clock = std::chrono::steady_clock;
using Bytes = std::string;  // binary data

#if defined(_WIN32)
using Socket = SOCKET;
constexpr Socket kNoSocket = INVALID_SOCKET;
void CloseSocket(Socket s) { closesocket(s); }
#else
using Socket = int;
constexpr Socket kNoSocket = -1;
void CloseSocket(Socket s) { close(s); }
#endif

constexpr int kVoice = 0, kLinkPort = 1, kControl = 7;
constexpr uint32_t kInit = 1, kConn = 2, kUnrel = 0x80, kData = 0x100;
constexpr uint8_t kStream = 6, kDatagram = 7, kSyncFlag = 0x40;
constexpr double kResendSeconds = 0.3;
const Bytes kPing = "BF43PING", kProbe = "BF43PRBE", kPong = "BF43PONG";

// ---- byte helpers (big endian; GameManager's integers have their sign bit flipped: value + 0x80, + 0x8000, ...)

void Put16(Bytes& b, uint32_t v) {
  b += char((v >> 8) & 0xFF);
  b += char(v & 0xFF);
}
void Put32(Bytes& b, uint32_t v) {
  for (int s = 24; s >= 0; s -= 8) b += char((v >> s) & 0xFF);
}
void Put64(Bytes& b, uint64_t v) {
  for (int s = 56; s >= 0; s -= 8) b += char((v >> s) & 0xFF);
}
uint32_t Get16(const Bytes& b, size_t at) { return uint32_t(uint8_t(b[at])) << 8 | uint8_t(b[at + 1]); }
uint32_t Get32(const Bytes& b, size_t at) { return Get16(b, at) << 16 | Get16(b, at + 2); }
Bytes I8(int64_t v) { return Bytes(1, char((v + 0x80) & 0xFF)); }
Bytes I16(int64_t v) {
  Bytes b;
  Put16(b, uint32_t((v + 0x8000) & 0xFFFF));
  return b;
}
Bytes I32(int64_t v) {
  Bytes b;
  Put32(b, uint32_t((v + 0x80000000LL) & 0xFFFFFFFF));
  return b;
}
Bytes Text(const std::string& s) { return I32(int64_t(s.size())) + s; }
Bytes U16(uint32_t v) {
  Bytes b;
  Put16(b, v);
  return b;
}
Bytes U32(uint32_t v) {
  Bytes b;
  Put32(b, v);
  return b;
}
Bytes U64(uint64_t v) {
  Bytes b;
  Put64(b, v);
  return b;
}

// The id a tunnel goes by: a hash of the user id's decimal text (the module's own id, +0x10).
uint32_t TunnelIdent(uint32_t user_id) {
  uint32_t h = 0;
  for (char c : std::to_string(user_id)) h = (h >> 27) ^ (h << 5) ^ uint8_t(c);
  return h;
}

// An XNADDR: ina, inaOnline, wPortOnline, abEnet, abOnline (36 bytes), for an address in host order.
Bytes XnAddr(uint32_t ip) { return U32(ip) + Bytes(6, '\0') + Bytes(6, '\xCC') + Bytes(20, '\0'); }

// A roster player as a console host writes it (cap1: the host's own entry and the joiner's).
Bytes PlayerBlob(uint32_t pid, int slot, const std::string& name, uint64_t xuid, const Bytes& address, uint32_t port,
                 uint64_t stamp) {
  return I32(pid) + I32(slot) + I32(slot) + Text(name) + I8(0) + U64(stamp) + U64(xuid) + I8(0) + I8(2) + address +
         U16(port) + Bytes("\x00\x80", 2) + Bytes(7, '\0');
}

std::string Hex(const Bytes& b, size_t most = 40) {
  std::string out;
  for (size_t i = 0; i < b.size() && i < most; ++i) out += fmt::format("{:02X}", uint8_t(b[i]));
  return out;
}

Bytes Base64Decode(const std::string& in) {
  static const std::string kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  Bytes out;
  uint32_t acc = 0;
  int bits = 0;
  for (char c : in) {
    if (c == '=') break;
    const size_t v = kAlphabet.find(c);
    if (v == std::string::npos) continue;
    acc = acc << 6 | uint32_t(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out += char((acc >> bits) & 0xFF);
    }
  }
  return out;
}

std::string JsonQuote(const std::string& s) {
  std::string out = "\"";
  for (unsigned char c : s) {
    if (c == '"' || c == '\\') out += '\\', out += char(c);
    else if (c < 0x20 || c == 0x7F) out += fmt::format("\\u{:04x}", c);
    else if (c >= 0x80) out += char(c);  // UTF-8 as it is (a soldier name's trademark sign), not read as Latin-1
    else out += char(c);
  }
  return out + "\"";
}

bool ParseAddress(const std::string& text, sockaddr_in& out) {
  const size_t colon = text.rfind(':');
  if (colon == std::string::npos) return false;
  out = {};
  out.sin_family = AF_INET;
  out.sin_port = htons(uint16_t(std::atoi(text.c_str() + colon + 1)));
  return inet_pton(AF_INET, text.substr(0, colon).c_str(), &out.sin_addr) == 1;
}

std::string FormatAddress(const sockaddr_in& a) {
  char ip[32] = {};
  inet_ntop(AF_INET, &a.sin_addr, ip, sizeof(ip));
  return fmt::format("{}:{}", ip, ntohs(a.sin_port));
}

bool SameAddress(const sockaddr_in& a, const sockaddr_in& b) {
  return a.sin_port == b.sin_port && a.sin_addr.s_addr == b.sin_addr.s_addr;
}

// A UDP socket bound to `address`, not blocking, that ignores Windows' unreachable reports: Windows answers an ICMP
// port unreachable for an earlier send (a player whose game closed) by failing the socket's next receive with
// WSAECONNRESET (gmhost.py's udp_socket, TekRantGaming's list of 9 Nov 2026, item 6).
Socket UdpSocket(const sockaddr_in& address) {
  Socket s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == kNoSocket) return s;
#if defined(_WIN32)
  for (DWORD code : {DWORD(0x9800000C), DWORD(0x9800000F)}) {  // SIO_UDP_CONNRESET, SIO_UDP_NETRESET (TTL expired)
    BOOL off = FALSE;
    DWORD got = 0;
    WSAIoctl(s, code, &off, sizeof(off), nullptr, 0, &got, nullptr, nullptr);
  }
  u_long nonblocking = 1;
  ioctlsocket(s, FIONBIO, &nonblocking);
#else
  fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
#endif
  if (bind(s, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
    CloseSocket(s);
    return kNoSocket;
  }
  return s;
}

// The host's files, on a thread of their own: the status for the game that started this server, written, and the two
// files the server's rotation leaves in its user folder, read. A file can hold whoever uses it for seconds (a busy
// disk, a scanner that looks at what was just written), and while the host's own thread is held no packet of any player
// passes. After 1.6 s of that a player's game and the server both have 31 packets out and stop.
class HostFiles {
 public:
  static HostFiles& Get() {
    static HostFiles* const one = new HostFiles;  // never freed: its thread runs until the process ends
    return *one;
  }
  // The first look at both files, by the caller: nobody plays yet, and what is there is of the server's earlier run.
  void Watch(const std::filesystem::path& dir) {
    if (dir.empty()) return;
    std::string event = ReadEvent(dir);
    const auto notice = ReadNotice(dir);
    std::lock_guard lock(mutex_);
    dir_ = dir, event_ = std::move(event), notice_ = notice;
    Start();
  }
  // The newest one wins: a status that waits while another is written is passed over.
  void Write(const std::string& path, std::string text) {
    {
      std::lock_guard lock(mutex_);
      path_ = path, text_ = std::move(text), write_ = true;
      Start();
    }
    wake_.notify_one();
  }
  // rotation_event.txt's first line ("" none) and the time restart_notice.txt was written, a second old at most.
  std::string Event() {
    std::lock_guard lock(mutex_);
    return event_;
  }
  std::filesystem::file_time_type Notice() {
    std::lock_guard lock(mutex_);
    return notice_;
  }
  static void WriteNow(const std::string& path, const std::string& text) { WriteWhole(path, text); }  // ours

 private:
  void Start() {
    if (running_) return;
    running_ = true;
    std::thread([this] { Run(); }).detach();
  }
  void Run() {
    std::unique_lock lock(mutex_);
    for (;;) {
      wake_.wait_for(lock, std::chrono::seconds(1), [this] { return write_; });
      const bool write = std::exchange(write_, false);
      const std::string path = path_, text = std::move(text_);
      const std::filesystem::path dir = dir_;
      lock.unlock();
#if defined(BF_DEV_TOOLS)
      // BF_DEV_SLOW_FILES=<ms> (tests): each turn takes so long, as on a disk that does not answer.
      static const int slow = [] {
        const char* v = std::getenv("BF_DEV_SLOW_FILES");
        return v ? std::atoi(v) : 0;
      }();
      if (slow > 0) std::this_thread::sleep_for(std::chrono::milliseconds(slow));
#endif
      if (write) WriteWhole(path, text);
      std::string event = dir.empty() ? std::string() : ReadEvent(dir);
      const auto notice = dir.empty() ? std::filesystem::file_time_type{} : ReadNotice(dir);
      lock.lock();
      event_ = std::move(event), notice_ = notice;
    }
  }
  static void WriteWhole(const std::string& path, const std::string& text) {
    std::error_code ec;
    const std::filesystem::path p(path), tmp = p.string() + ".tmp";
    {
      std::ofstream out(tmp, std::ios::trunc);
      out << text;
    }
    std::filesystem::rename(tmp, p, ec);
  }
  static std::string ReadEvent(const std::filesystem::path& dir) {
    std::ifstream in(dir / "rotation_event.txt", std::ios::binary);
    std::string line;
    if (!in || !std::getline(in, line)) return {};
    return line;
  }
  static std::filesystem::file_time_type ReadNotice(const std::filesystem::path& dir) {
    std::error_code ec;
    const auto written = std::filesystem::last_write_time(dir / "restart_notice.txt", ec);
    return ec ? std::filesystem::file_time_type{} : written;
  }

  std::mutex mutex_;
  std::condition_variable wake_;
  bool running_ = false, write_ = false;
  std::string path_, text_, event_;
  std::filesystem::path dir_;
  std::filesystem::file_time_type notice_{};
};

struct Player {
  uint32_t pid = 0;
  std::string name, ticket;
  uint64_t xuid = 0;
  Bytes address;  // its XNADDR (36 bytes)
  Clock::time_point expected_at{};
};

class Host;

// Ours: the round's mode for the server lists, and the oldest game that knows every map and mode of the rotation (empty: every
// game). Never a newer one than this program: a test build whose number is not raised yet would send its own player away.
std::string RoundMode() { return bf1943::ctf::On() ? "ctf" : bf1943::RotationMode(); }
std::string GameNeeds() {
  const std::string needs = bf1943::RotationNeeds(rex::cvar::GetFlagByName("bf_match_mode") == "ctf"), own = bf1943::BfVersion();
  return bf1943::update::IsNewerVersion(needs, own) ? own : needs;
}

// One player's link to us.

// The voice and text chat relay (the user, 19 Nov 2026: "the LAN host doesn't have text chat available to it"):
// server/gmhost.py's Comms, ported for the host a player's own game starts, on the same UDP socket ("BF43COMM", a
// kind byte, big endian fields; comms.cpp is the client). HELLO (a player joined here, by name and address) gets
// WELCOME and an id kept by name; STATE says its team, squad and place; CHAT goes to everyone, the team or the squad
// (twice each: UDP may lose one), at most 5 in 5 s; VOICE goes to those within 80 m; ROSTER every 5 s; a client silent
// for 10 s or no longer in the game is dropped. Also the server's own lines: the bots' chat (GmHostChat, any thread).
constexpr int kCommsProtocol = 1;
enum CommsKind { kCHello = 1, kCWelcome, kCState, kCChatRelay, kCChat, kCRoster, kCVoice, kCVoiceRelay, kCBye, kCRefused,
                 // Squad management (docs/SQUADS.md): a game's request, the squads' state to all, a note to one.
                 kCSquad = 14, kCSquads = 15, kCSquadNote = 16,
                 // Capture the Flag (ctf.cpp, D322): the flags and the last event, to everyone.
                 // (17 to 20 are the official server's events, boss, Air Raid and Present Run: comms.cpp)
                 kCCtf = 21,
                 // A carrier's drop key (ctf.cpp CarrierInput): his flag drops where he stands.
                 kCCtfDrop = 22,
                 // The use key at a flag (ctf.cpp CarrierInput): he takes a flag within reach.
                 kCCtfTake = 23,
                 kCRush = 24 };  // ours: Rush's round (bf/reborn/rush_state.h), to everyone
constexpr size_t kChatMax = 200, kVoiceMax = 400;
constexpr float kVoiceRange = 80.0f;

struct CommsClient {
  uint16_t id = 0;
  sockaddr_in addr{};
  std::string name;
  int team = 0, squad = 0, flags = 0;
  bool has_pos = false;
  float pos[3] = {};
  Clock::time_point last_heard = Clock::now();
  std::vector<Clock::time_point> chat_times;
  std::vector<uint16_t> chat_seen;
  int64_t voice_second = 0;
  int voice_count = 0;
};

struct BotLine {
  std::string name, text;
  int team = 0, squad = 0, channel = 0;
};
// Never destroyed: the host's thread is detached and runs until the process ends, and at an exit that runs the static
// destructors (a quit by signal) it locked a destroyed mutex, which macOS reports (std::system_error: the server aborted).
std::mutex& g_bot_lines_mutex = *new std::mutex;
std::vector<BotLine>& g_bot_lines = *new std::vector<BotLine>;  // the bots' chat lines, sent from the host's thread

struct Peer {
  struct Unacked {
    uint32_t seq;
    Bytes payload;
    Clock::time_point sent;
  };
  enum class State { kLink, kRoster, kJoined };

  Host* host = nullptr;
  sockaddr_in addr{};
  uint32_t connident = 0;
  bool connected = false;
  bool peer_bound = false;    // we have the client's control id
  bool client_bound = false;  // the client says it has ours (its control's bound byte)
  uint32_t next_seq = kData;  // our next reliable seq
  uint32_t peer_ack = kData - 1;  // the last reliable seq we have from the client, in order
  uint32_t unrel = 0;
  std::vector<Unacked> unacked;
  std::optional<Player> player;
  // A hello whose ticket the backend had not yet announced (its join notice comes on another connection and can be
  // later): kept, and taken when Expect hears of the ticket (12 Dec 2026, a finding of upstream pull request 141).
  // Dropped before, the player waited on the loading screen until the join timed out.
  std::string held_ticket;
  State state = State::kLink;
  Socket server = kNoSocket;  // our socket to the dedicated server for this client
  Clock::time_point clock0 = Clock::now(), last_heard = Clock::now();
  bool rejoin = false;  // set by Link: the client linked again with a new connection id
  bool left = false;    // set by Message: the player left the game (dropped once its datagram is read)

  void Note(const std::string& text) const;
  Bytes Datagram(const std::vector<std::pair<int, Bytes>>& subs) const;
  void SendSubs(std::vector<std::pair<int, Bytes>> subs);
  std::pair<int, Bytes> LinkPacket(uint32_t seq, const Bytes& body) const {
    return {kLinkPort, U32(seq) + U32(seq >= kUnrel ? peer_ack : connident) + body};
  }
  Bytes Sync() const {
    const uint32_t now = uint32_t(
        std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - clock0).count() & 0xFFFFFFFF);
    return U32(now) + U32(now) + U16(0);
  }
  void SendReliable(const Bytes& data, uint8_t kind = kStream, bool with_sync = false) {
    const Bytes payload = data + (with_sync ? Sync() : Bytes()) + Bytes(1, char(kind | (with_sync ? kSyncFlag : 0)));
    const uint32_t seq = next_seq++;
    unacked.push_back({seq, payload, Clock::now()});
    SendSubs({LinkPacket(seq, payload)});
  }
  void SendUnreliable(const Bytes& data, uint8_t kind = kDatagram) {
    const uint32_t seq = kUnrel + (unrel & 0x7F);
    ++unrel;
    SendSubs({LinkPacket(seq, data + Bytes(1, char(kind)))});
  }
  void SendAck() { SendSubs({LinkPacket(next_seq, Bytes())}); }
  void Gm(const Bytes& body) { SendReliable(Bytes(1, '\x01') + body); }  // a GameManager message (SendData flag 1)
  void Resend() {
    const auto now = Clock::now();
    for (auto& item : unacked) {
      if (std::chrono::duration<double>(now - item.sent).count() >= kResendSeconds) {
        item.sent = now;
        SendSubs({LinkPacket(item.seq, item.payload)});
      }
    }
  }
  void DropAcked(uint32_t ack) {
    unacked.erase(std::remove_if(unacked.begin(), unacked.end(), [&](const Unacked& u) { return u.seq <= ack; }),
                  unacked.end());
  }

  void Receive(const Bytes& data);
  void Link(const Bytes& sub);
  void Payload(const Bytes& p);
  void Message(const Bytes& m);
  void Welcome(Player p);  // the player of a hello: the roster sent
  void SendRoster();
  Bytes JoinerBlob(uint64_t stamp) const {
    return PlayerBlob(player->pid, 1, player->name, player->xuid, player->address, 1000, stamp);
  }
  void SendJoin() {
    const uint32_t pid = player->pid;
    Gm(I8(5) + I32(pid) + JoinerBlob(0xD85));
    Gm(I8(8) + I32(pid));
    static const Bytes kTail("\x80\x00\x00\x00\x80\x00\x00\x00\x00\x00\x00\x00\x00\x00\x04\x00\x80\x00\x00\x00\x00\x00"
                             "\x00\x00\x00",
                             25);
    Gm(I8(9) + I32(pid) + kTail);
    Gm(I8(0x15) + Bytes(1, '\x01') + I32(PeerHostPid()) + Bytes(1, '\0'));
    state = State::kJoined;
    Note("joined: game packets now go to the server");
  }
  uint32_t PeerHostPid() const;
  void ToServer(const Bytes& body);
  void FromServer(const Bytes& body) { SendUnreliable(Bytes(1, '\0') + body); }
};

class Host {
 public:
  // The registration's identity (the backend's reply) and where things are.
  uint32_t user_id = 0, pid = 0, ident = 0;
  uint64_t xuid = 0;
  std::string name;
  sockaddr_in listen{}, public_addr{}, game_server{};
  Socket sock = kNoSocket;
  std::map<std::string, Player> players;  // ticket -> player, from the backend's join notices
  // A match with a password: the names that showed it (lower case, until when), and how many joins that makes.
  std::map<std::string, Clock::time_point> knocked;
  // The players' pings (world_sync.cpp, the scoreboards' ping): a joined player's name -> its ms and when it said it.
  std::map<std::string, std::pair<int, Clock::time_point>> pings;
  int knocks = 0;
  bool LetIn(const std::string& name) {
    if (REXCVAR_GET(bf_gm_password).empty()) return true;
    std::string lower = name;
    for (char& c : lower) c = char(std::tolower(static_cast<unsigned char>(c)));
    const auto it = knocked.find(lower);
    const bool named = it != knocked.end() && Clock::now() < it->second;
    if (!named && knocks <= 0) return false;
    if (knocks > 0) --knocks;
    return true;
  }
  std::vector<std::unique_ptr<Peer>> peers;
  Clock::time_point pruned_at = Clock::now();

  void Note(const std::string& text) const { REXLOG_INFO("BF GM host: {}", text); }

  void Expect(const std::string& ticket, uint32_t player_pid, const std::string& player_name, uint64_t player_xuid,
              const std::string& address_b64) {
    Bytes address = Base64Decode(address_b64).substr(0, 36);
    if (address.size() != 36) address = XnAddr(0);
    Player p;
    p.pid = player_pid, p.name = player_name, p.xuid = player_xuid, p.address = address, p.ticket = ticket;
    p.expected_at = Clock::now();
    for (auto& q : peers)
      if (!q->player && q->held_ticket == ticket) {  // its hello came first
        q->held_ticket.clear();
        Note("the held hello's ticket " + ticket + " announced");
        q->Welcome(p);
        return;
      }
    players[ticket] = p;
  }

  Peer* Find(const sockaddr_in& a) {
    for (auto& p : peers)
      if (SameAddress(p->addr, a)) return p.get();
    return nullptr;
  }
  // At most kMaxPeers linked clients: past that the one not yet joined heard from longest ago gives way, or the new one
  // is not taken (every source a peer for ever grew without limit, and every lookup scanned them all). No cap per
  // address below that (it was 8: a household or a mobile network's shared address could be refused at its ninth
  // player, unlike 0.4.8.7; TekRantGaming, 4 Dec 2026: Custom Match stays as it is).
  static constexpr size_t kMaxPeers = 128, kMaxPerAddress = kMaxPeers;
  Peer* Add(const sockaddr_in& a) {
    size_t same = 0;
    for (const auto& q : peers) same += q->addr.sin_addr.s_addr == a.sin_addr.s_addr;
    if (same >= kMaxPerAddress) return nullptr;
    if (peers.size() >= kMaxPeers) {
      Peer* oldest = nullptr;
      for (const auto& q : peers)
        if (q->state != Peer::State::kJoined && (!oldest || q->last_heard < oldest->last_heard)) oldest = q.get();
      if (!oldest) return nullptr;  // every one a player in the match: none gives way
      Drop(oldest->addr);
    }
    auto p = std::make_unique<Peer>();
    p->host = this, p->addr = a;
    peers.push_back(std::move(p));
    return peers.back().get();
  }
  void Drop(const sockaddr_in& a) {
    for (auto it = peers.begin(); it != peers.end(); ++it) {
      if (SameAddress((*it)->addr, a)) {
        if ((*it)->server != kNoSocket) CloseSocket((*it)->server);
        peers.erase(it);
        return;
      }
    }
  }
  void DropAll() {
    for (auto& p : peers)
      if (p->server != kNoSocket) CloseSocket(p->server);
    peers.clear();
  }

  // ---- the match's world (the cvars above). Asked for with "BF43WRLD": version 1, flags (1: a change follows), the
  // player's name and a key (each a length byte and text), then for a change: day and night (a byte) and eight
  // floats: hour, day's minutes, cloud cover, cloud rate, weather, distance fog, ground fog, wind. Answered with
  // "BF43WRLR": version, flags (1 day and night, 2 the asker is an admin), the same eight floats as they are now, and
  // the clouds' two clocks as
  // doubles (drift seconds, forming). Big endian. Nothing is kept per asker. Last in both (15 Nov 2026; a game from
  // before it sends and reads none): the cloud base's height, metres, a float.
  //
  // The dynamic storm (the user, 19 Nov 2026: "an option for servers to enable dynamic storm, so the weather gradually
  // changes over the time of the match"): while it is on, the weather goes from where it was when the storm began
  // (its base) up to a full storm and back, smoothly, over the round's time limit (else over 30 minutes, and again),
  // with a slow swell on the way; each new round starts it again from its base. The wind goes with it while it
  // follows the weather (the two the same), as an admin's change does. After the cloud height: a byte, 1 on, in both;
  // and in the answer then the match's rules (match_rules.cpp): tickets and the time limit in minutes (16 bits each,
  // 0 the level's own and none) and the round's seconds left (a float, -1 none).
  //
  // D224 (20 Nov 2026), last in both: the storm's type, a byte (0 a thunderstorm, 1 a hurricane). A game or host from
  // before it sends and reads none: a thunderstorm.
  //
  // The weather's fields of both are read and written by WeatherSphere's port/weather_state_codec.cpp.
  // A customised world (1 Dec 2026, plasma.py world_is_custom): no event, and day and night or the weather system on
  // (the match's world before it starts: its settings).
  bool CustomWorld() const {
    if (REXCVAR_GET(bf_world_event) != 0) return false;
    return (world.started ? world.day_night : REXCVAR_GET(bf_world_day_night)) || REXCVAR_GET(bf_world_weather_system);
  }
  // Whether the match is the original game's, for the players' careers (careers.h: Classic or Reborn): Conquest under the
  // original's own afternoon with its own tickets and time. Every match hosted from the game has its clock on ("CustomWorld"
  // above), also one whose host changed nothing: still there at 16:00 in clear weather, it counts as Classic.
  bool OriginalMatch() const {
    if (REXCVAR_GET(bf_world_event) != 0 || REXCVAR_GET(bf_world_weather_system) || bf1943::ctf::On() || bf::reborn::rush::on() ||
        REXCVAR_GET(bf_match_tickets) > 0 || REXCVAR_GET(bf_match_time_limit) > 0)
      return false;
    if (!CustomWorld()) return true;
    const auto is = [](double x, double want) { return std::abs(x - want) < 0.02; };
    if (!world.started)
      return is(REXCVAR_GET(bf_world_time), 16) && is(REXCVAR_GET(bf_world_day_minutes), 0) && is(REXCVAR_GET(bf_world_weather), 0) &&
             is(REXCVAR_GET(bf_world_fog), 0) && is(REXCVAR_GET(bf_world_ground_fog), 0) && !REXCVAR_GET(bf_world_dynamic_storm);
    return is(world.hour, 16) && is(world.day_minutes, 0) && is(world.weather, 0) && is(world.fog, 0) && is(world.ground_fog, 0) &&
           !world.storm;
  }
  struct World {
    bool started = false, day_night = false;
    double hour = 16, day_minutes = 0, cover = 0.35, rate = 0.33, weather = 0, fog = 0, ground_fog = 0, wind = 0.3, seconds = 0,
           evolve = 0, cloud_height = 250, ground_fog_height = 0.5, ground_fog_sparse = 0.7;
    bool storm = false;
    int storm_type = 0;  // D224
    ::weathersphere::Climate climate;  // the preset, the temperature and the dust (bf_weather_categories)
    double storm_base = 0, storm_t = 0;
    ::weathersphere::StormWander wander;  // D522
    uint32_t round = 0;
    Clock::time_point at;
    // Night Ops and Daybreak (bf_world_event): the event, what an admin set this round (kHeld*), how far the round has
    // gone (the build never goes back within a round), the stage said last, and the round the build is on.
    int event = 0;
    int held = 0;
    double progress = 0;
    int stage = -1;
    uint32_t event_round = 0;
    Clock::time_point ramp_from;
    // The weather system now (D254): the host's switch (bf_world_weather_system), or an event round's.
    bool weather_system = false;
    // Reborn Operations (bf_world_event 3; server/gmhost.py's World.reborn_ops): event is then the round now running (0
    // a Daytime (Classic) round, plain), switched from the server's rotation_event.txt; the round's map and the next
    // round's time and map; the round number the level before a switch still shows (has_stale); the round's chat line
    // 15 s into it; and the host's own world that stays for every round (wind, cloud change rate, cloud height, the
    // weather switch for the Daytime rounds).
    bool reborn = false, plain = false;
    std::vector<std::string> times;
    long long event_seq = -1;
    Clock::time_point event_read_at{};
    std::string round_map, next_time, next_map;
    bool has_stale = false;
    uint32_t stale_round = 0, announce_round = 0, announced_round = 0;
    Clock::time_point announce_at{};
    double base_wind = 0.3, base_rate = 0.33, base_cloud_height = 250, base_fog_height = 0.5, base_fog_sparse = 0.7;
    bool base_weather_system = false;
  } world;

  // ---- Night Ops and Daybreak: server/gmhost.py's World (NIGHT_OPS_STAGES, DAYBREAK_STAGES), for a Custom Match.
  // Night Ops (TekRantGaming, 20 and 25 Nov 2026): 18:30 held for the whole match, a clear night that clouds over from
  // 40% of the round (the share of its tickets the team with fewer has lost) and a storm rolling in to the full storm
  // at 80%. Daybreak (26 Nov 2026): 06:10 held, the same build with its own fog, mist and wind. Each new round starts
  // clear (and at sunrise). An admin's F9 holds what it moved for the rest of the round; "Back to Night Ops" (the ask's
  // flag 8) hands everything back to the schedule.
  struct EventRow {
    double at, cover, weather, fog, ground_fog, wind;  // wind < 0: not the build's (Night Ops' is the admin's)
  };
  static constexpr EventRow kNightOpsRows[5] = {
      {0.00, 0.15, 0.00, 0.00, 0.00, -1},  // a clear night: stars and the moon
      {0.40, 0.15, 0.00, 0.00, 0.00, -1},  // still clear at 40%
      {0.55, 0.60, 0.30, 0.00, 0.00, -1},  // the clouds gather, the storm forms out at sea
      {0.80, 0.90, 1.00, 0.50, 0.50, -1},  // it rolls in: rain over the map, the fog rises with it
      {1.00, 0.90, 1.00, 0.50, 0.50, -1},  // the full storm to the end
  };
  static constexpr EventRow kDaybreakRows[5] = {
      {0.00, 0.15, 0.00, 0.15, 0.35, 0.15},  // first light: clear, the low sun, a morning haze and a thin mist
      {0.40, 0.15, 0.00, 0.10, 0.10, 0.20},  // still clear at 40%, the mist gone
      {0.55, 0.60, 0.30, 0.10, 0.10, 0.35},  // the clouds gather, the storm forms out at sea
      {0.80, 0.90, 1.00, 0.50, 0.35, 0.80},  // it rolls in: rain over the map, lightning, its mist
      {1.00, 0.90, 1.00, 0.50, 0.35, 0.80},  // the full storm to the end
  };
  static constexpr const char* kNightOpsStages[] = {"a clear night", "the clouds gather", "the storm rolls in", "the full storm"};
  static constexpr const char* kDaybreakStages[] = {"first light", "the clouds gather", "the storm rolls in", "the full storm"};
  static constexpr double kNightOpsHour = 18.5, kDaybreakHour = 6.0 + 10.0 / 60.0;
  enum : int { kHeldClock = 1, kHeldClouds = 2, kHeldWeather = 4, kHeldFog = 8, kHeldGroundFog = 16, kHeldWind = 32 };
  const char* EventName() const { return world.event == 2 ? "Daybreak" : "Night Ops"; }
  // Reborn Operations' times as players read them ('night', 'dawn', 'plain'), as gmhost.py's event_name.
  static const char* TimeName(const std::string& t) {
    return t == "night" ? "Night Ops" : t == "dawn" ? "Daybreak" : t == "plain" ? "Daytime (Classic)" : "";
  }
  std::string RoundTime() const {
    if (!world.reborn) return "";
    return world.event == 1 ? "night" : world.event == 2 ? "dawn" : "plain";
  }
  // Ours: the same, but nothing before the rotation has dealt the first round (the server is registered before that).
  std::string DealtTime() const { return world.event_seq < 0 ? "" : RoundTime(); }
  std::string NextSaid() const {
    const char* name = TimeName(world.next_time);
    return *name && !world.next_map.empty() ? fmt::format("{} on {}", name, world.next_map) : std::string();
  }
  // A Daytime (Classic) round: the original game's daytime world (gmhost.py CLASSIC_WORLD), no storm and no event
  // clock; the wind, the cloud change rate and the cloud height stay the host's own. Not locked as Classic is: the
  // match stays Reborn Operations and an admin's F9 still changes it.
  void PlainWorld() {
    world.day_night = false, world.hour = 16.0, world.day_minutes = 0;
    world.cover = 0.35, world.weather = 0, world.fog = 0, world.ground_fog = 0;
    world.storm = false;
  }
  // Reborn Operations: the server's rotation dealt the next round (rotation_event.txt, written as the next level is
  // asked for), as gmhost.py's switch_event: its time becomes the event (the hour, the build from its start, the
  // surface fog, the wind), an admin's settings of the round before end. first: the file's first read.
  void RebornSwitch(const std::string& time, const std::string& map, const std::string& next_time,
                    const std::string& next_map, bool first) {
    world.round_map = map, world.next_time = next_time, world.next_map = next_map;
    const int event = time == "night" ? 1 : time == "dawn" ? 2 : time == "plain" ? 0 : -1;
    if (event < 0) return;
    const std::string was = world.event_seq >= 0 || !first ? TimeName(RoundTime()) : "";
    world.event = event, world.plain = event == 0;
    world.weather_system = world.base_weather_system || event != 0;
    world.ground_fog_height = event == 2 ? 1.2 : world.base_fog_height;
    world.ground_fog_sparse = event == 2 ? 0.6 : world.base_fog_sparse;
    if (event != 2) world.wind = world.base_wind;  // Daybreak's build drives its own
    world.rate = world.base_rate, world.cloud_height = world.base_cloud_height;  // the host's, every round
    world.held = 0, world.stage = -1, world.storm = false;
    if (event == 0) PlainWorld();
    else EventClock();
    if (!first) {
      // The next level is loading: the match's clock still shows the last round until the new one's ticket counters
      // are made (match_rules.cpp), and its storm must not come back. Passed over until the round changes.
      world.has_stale = true, world.stale_round = bf1943::CurrentMatchClock().round;
      world.ramp_from = Clock::now();
      if (event) EventSet(0.0);
    }
    const std::string now_name = TimeName(time), next = NextSaid();
    Note(fmt::format("world: Reborn Operations: {} on {}{} ({}); next {}", now_name, map.empty() ? "?" : map,
                     first ? "" : " as the level loads",
                     was.empty() ? std::string("the first round") : was != now_name ? "was " + was : std::string("the same time as before"),
                     next.empty() ? std::string("not dealt yet") : next));
  }
  // Each second: the server's rotation_event.txt ("<number> <time> <map> <next time> <next map>", tab separated); a
  // new number is a new round dealt (gmhost.py read_event).
  void RebornRead() {
    if (!world.reborn) return;
    const auto now = Clock::now();
    if (now < world.event_read_at) return;
    world.event_read_at = now + std::chrono::seconds(1);
    std::string line = HostFiles::Get().Event();
    if (line.empty()) return;
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    std::vector<std::string> parts;
    for (size_t at = 0;;) {
      const size_t tab = line.find('\t', at);
      parts.push_back(line.substr(at, tab == std::string::npos ? std::string::npos : tab - at));
      if (tab == std::string::npos) break;
      at = tab + 1;
    }
    if (parts.size() < 5 || parts[0].empty() || parts[0].find_first_not_of("0123456789") != std::string::npos) return;
    const long long seq = std::atoll(parts[0].c_str());
    if (seq == world.event_seq) return;
    const bool first = world.event_seq < 0;
    world.event_seq = seq;
    RebornSwitch(parts[1], parts[2], parts[3], parts[4], first);
  }
  // A chat line 15 s into each round (the players' games are in the level by then): the round and the next, so nobody
  // is surprised by the time of the next map (gmhost.py announce).
  void RebornAnnounce() {
    if (!world.reborn || world.announce_round == 0 || world.announced_round == world.announce_round ||
        Clock::now() < world.announce_at)
      return;
    world.announced_round = world.announce_round;
    std::string text = fmt::format("Reborn Operations: {} on {}.", TimeName(RoundTime()),
                                   world.round_map.empty() ? std::string("this map") : world.round_map);
    std::string next = NextSaid();
    if (bf::reborn::christmas_host::on()) {  // ours: the event's rounds by their modes
      namespace event = bf::reborn::christmas_host;
      const std::string map = world.round_map.empty() ? bf1943::CurrentMapTitle() : world.round_map;
      if (const std::string name = event::round_name(map); !name.empty()) text = "The Christmas event: " + name + ".";
      if (const std::string name = event::round_name(world.next_map); !name.empty()) next = name;
    }
    if (!next.empty()) text += " Next round: " + next + ".";
    ServerChat(text);
  }
  // Ours: what comes after this match, for the admin's skip; the event's rounds by their modes.
  std::string NextRoundSaid() {
    if (bf::reborn::christmas_host::on())
      if (const std::string name = bf::reborn::christmas_host::round_name(world.next_map); !name.empty()) return name;
    return bf1943::NextMapSaid();
  }
  std::string HeldList() const {
    std::string s;
    const std::pair<int, const char*> names[] = {{kHeldClock, "clock"}, {kHeldClouds, "clouds"}, {kHeldWeather, "weather"},
                                                 {kHeldFog, "fog"}, {kHeldGroundFog, "ground fog"}, {kHeldWind, "wind"}};
    for (const auto& [bit, name] : names)
      if (world.held & bit) s += (s.empty() ? "" : ", ") + std::string(name);
    return s;
  }
  std::string HeldSaid() const {
    const std::string list = HeldList();
    return list.empty() ? list : "; held by an admin this round: " + list;
  }
  std::string ClimateSaid() const {
    const auto& c = world.climate;
    return fmt::format("weather preset {}, temperature {:.1f} C, dust {:.0f}%, aurora {}, date {}",
                       c.line == ::weathersphere::kLineCustom ? std::string("none")
                                                               : ::weathersphere::PresetId(c.line, c.level),
                       c.temperature, c.dust * 100, c.aurora, c.date);
  }
  std::string WorldSaid() const {
    return fmt::format("day and night {}, {:.1f} h, a day in {:.0f} min, clouds {:.0f}% at rate {:.0f}%, weather {:.0f}%, "
                       "fog {:.0f}%, ground fog {:.0f}%, wind {:.0f}%, cloud height {:.0f} m",
                       world.day_night ? "on" : "off", world.hour, world.day_minutes, world.cover * 100, world.rate * 100,
                       world.weather * 100, world.fog * 100, world.ground_fog * 100, world.wind * 100, world.cloud_height);
  }
  void EventClock() {  // the event's clock at a round's start: held at its hour
    world.day_night = true, world.day_minutes = 0;
    world.hour = world.event == 2 ? kDaybreakHour : kNightOpsHour;
  }
  // The event's build at a round's progress (0 to 1), on every setting an admin has not set this round.
  void EventSet(double progress) {
    world.progress = progress;
    const EventRow* rows = world.event == 2 ? kDaybreakRows : kNightOpsRows;
    constexpr int n = 5;
    const double p = std::clamp(progress, 0.0, 1.0);
    int i = 0;
    while (i < n - 2 && p > rows[i + 1].at) ++i;
    const EventRow &a = rows[i], &b = rows[i + 1];
    const double t = b.at <= a.at ? 0.0 : std::clamp((p - a.at) / (b.at - a.at), 0.0, 1.0);
    auto lerp = [t](double x, double y) { return x + (y - x) * t; };
    if (!(world.held & kHeldClouds)) world.cover = lerp(a.cover, b.cover);
    if (!(world.held & kHeldWeather)) world.weather = lerp(a.weather, b.weather);
    if (!(world.held & kHeldFog)) world.fog = lerp(a.fog, b.fog);
    if (!(world.held & kHeldGroundFog)) world.ground_fog = lerp(a.ground_fog, b.ground_fog);
    if (a.wind >= 0 && !(world.held & kHeldWind)) world.wind = lerp(a.wind, b.wind);
    const int stage = p <= rows[1].at ? 0 : std::min(3, p < rows[n - 2].at ? i : i + 1);
    if (stage != world.stage) {
      world.stage = stage;
      Note(fmt::format("world: {} at {:.0f}% of the round: {}, {}{}", EventName(), p * 100,
                       (world.event == 2 ? kDaybreakStages : kNightOpsStages)[stage], WorldSaid(), HeldSaid()));
    }
  }
  // Each step: the round's progress from the match's rules (match_rules.cpp); a new round starts clear.
  void EventStep() {
    const bf1943::MatchClock clock = bf1943::CurrentMatchClock();
    if (world.reborn) {
      if (world.has_stale) {  // the round before a switch, still on the match's clock
        if (clock.round == world.stale_round) return;
        world.has_stale = false, world.event_round = 0;  // the new level's first round: a fresh start below
      }
      if (clock.round != 0 && clock.round != world.announce_round)
        world.announce_round = clock.round, world.announce_at = Clock::now() + std::chrono::seconds(15);
      if (!world.event) world.event_round = clock.round;
    }
    if (!world.event) return;
    double progress = std::clamp(1.0 - double(clock.left), 0.0, 1.0);
#if defined(BF_DEV_TOOLS)
    // Tests: the whole build in this many seconds, not the tickets (gmhost.py's BF_DEV_EVENT_RAMP).
    static const double ramp_s = [] {
      const char* v = std::getenv("BF_DEV_EVENT_RAMP");
      return v && *v ? std::max(1.0, std::atof(v)) : 0.0;
    }();
    if (ramp_s > 0)
      progress = std::min(1.0, std::chrono::duration<double>(Clock::now() - world.ramp_from).count() / ramp_s);
#endif
    if (clock.round != world.event_round) {
      if (world.event_round != 0)
        Note(fmt::format("world: {} round {} starts {}{}", EventName(), clock.round, world.event == 2 ? "at sunrise" : "clear",
                         world.held ? ", the last round's admin settings ended" : ""));
      if (world.held || world.event == 2) world.held = 0, EventClock();
      world.event_round = clock.round, world.stage = -1, world.ramp_from = Clock::now();
      EventSet(0.0);
      return;
    }
    if (progress > world.progress + 1e-6) EventSet(progress);
  }
  // "Back to Night Ops" / "Back to Daybreak": everything an admin set this round back on the schedule.
  void EventBack(const std::string& who) {
    if (!world.event || !world.held) return;  // on it already (the panel sends it until an answer says so)
    const std::string had = HeldList();
    world.held = 0;
    EventClock();
    world.stage = -1;
    Note(fmt::format("world: {} put {} back on its schedule ({})", who.empty() ? "an admin" : who, EventName(), had));
    EventSet(world.progress);
  }
  void StormBegin() { world.storm_base = world.weather, world.storm_t = 0; }
  void StormSet(double weather) {
    if (std::abs(world.wind - world.weather) < 0.006) world.wind = weather;
    world.weather = weather;
  }
  void StormStep(double dt) {
    const bf1943::MatchClock clock = bf1943::CurrentMatchClock();
    if (clock.round != world.round) {
      const bool first = world.round == 0;
      world.round = clock.round;
      if (world.storm && !first) {
        world.storm_t = 0;
        StormSet(world.storm_base);
        Note(fmt::format("world: a new round, the storm starts again from weather {:.0f}%", world.storm_base * 100));
      }
    }
    if (!world.storm) {
      if (world.wander.started()) world.wander = {};
      return;
    }
    if (WanderStep(dt)) return;  // D522
    world.storm_t += dt;
    const double period = clock.time_limit > 0 ? clock.time_limit * 60.0 : 30 * 60.0;
    const double phase = std::fmod(world.storm_t, period) / period;
    const double build = 0.5 - 0.5 * std::cos(2 * 3.14159265358979 * phase);  // 0, up to 1 halfway, 0 again
    const double swell = 0.06 * std::sin(2 * 3.14159265358979 * world.storm_t / 290.0) * build;
    StormSet(std::clamp(world.storm_base + (1.0 - world.storm_base) * build + swell, 0.0, 1.0));
    // Said at each tenth of its course (the logs show it moving).
    static double said = -1;
    if (world.storm_t < said) said = -1;
    if (world.storm_t - said >= period / 10 || said < 0) {
      said = world.storm_t;
      Note(fmt::format("world: the storm at {:.0f} s of {:.0f}: weather {:.0f}%, wind {:.0f}%", world.storm_t, period,
                       world.weather * 100, world.wind * 100));
    }
  }
  // D522: a dynamic storm with a storm line chosen wanders between its Light to Full on AtmosphereKit's timer. It
  // starts from the weather as it is; an admin choosing another line, or a level it is not between, starts it again
  // from there. False: not wandering (the round's build runs).
  bool WanderStep(double dt) {
    namespace ws = ::weathersphere;
    auto& w = world.wander;
    const auto& c = world.climate;
    if (!REXCVAR_GET(bf_world_storm_wander) || !REXCVAR_GET(bf_weather_categories) || !ws::IsStormLine(c.line) ||
        world.event) {
      if (w.started()) w = {};
      return false;
    }
    ws::PresetValues now{float(world.cover), float(world.weather), float(world.wind), float(world.fog), c.temperature,
                         c.dust};
    if (!w.started() || w.Line() != c.line || (c.level != w.From() && c.level != w.To())) {
      ws::WanderConfig config;
      config.interval_min = REXCVAR_GET(bf_world_storm_wander_min);
      config.interval_max = REXCVAR_GET(bf_world_storm_wander_max);
      config.transition = REXCVAR_GET(bf_world_storm_wander_blend);
      config.soft_ends = REXCVAR_GET(bf_world_storm_wander_soft);  // D649
#if defined(BF_DEV_TOOLS)
      // BF_DEV_STORM_WANDER=min,max,blend (tests): a short timer (the match's server gets no test cvars).
      if (const char* v = std::getenv("BF_DEV_STORM_WANDER"))
        std::sscanf(v, "%lf,%lf,%lf", &config.interval_min, &config.interval_max, &config.transition);
#endif
      w.Start(c.line, c.level, now, uint64_t(Clock::now().time_since_epoch().count()), config);
      Note(fmt::format("world: the storm wanders (D522) from {}: the next change in {:.0f} s",
                       ws::PresetId(c.line, c.level), w.Interval()));
    }
    if (w.Step(dt))
      Note(fmt::format("world: the storm turns from {} to {} over {:.0f} s; the next change in {:.0f} s",
                       ws::LevelName(w.From()), ws::LevelName(w.To()), w.Duration(), w.Interval()));
    if (w.Duration() > 0) {
      const auto& v = w.Now();
      world.cover = v.cloud_cover, world.fog = v.fog;
      StormSet(v.weather);
      world.wind = v.wind;
      world.climate.temperature = v.temperature, world.climate.dust = v.dust;
    }
    const int level = w.Level();
    if (level != world.climate.level) {
      world.climate.level = level;
      Note(fmt::format("world: the storm is now {} ({})", ws::LevelName(level), ClimateSaid()));
    }
    // Said every 10 s while a change runs (the logs show it move).
    static double said = 0;
    said += dt;
    if (w.Duration() > 0 && w.Alpha() < 1.0 && said >= 10.0) {
      said = 0;
      Note(fmt::format("world: the storm's change {:.0f}%: clouds {:.0f}%, weather {:.1f}%, wind {:.0f}%, fog {:.0f}%",
                       w.Alpha() * 100, world.cover * 100, world.weather * 100, world.wind * 100, world.fog * 100));
    }
    return true;
  }
  void WorldAdvance() {
    const auto now = Clock::now();
    if (!world.started) {
      world.started = true, world.at = now;
      world.day_night = REXCVAR_GET(bf_world_day_night);
      world.hour = std::fmod(std::max(REXCVAR_GET(bf_world_time), 0.0), 24.0);
      world.day_minutes = std::clamp(REXCVAR_GET(bf_world_day_minutes), 0.0, 1440.0);
      world.cover = std::clamp(REXCVAR_GET(bf_world_cloud_cover), 0.0, 1.0);
      world.rate = std::clamp(REXCVAR_GET(bf_world_cloud_rate), 0.0, 1.0);
      world.weather = std::clamp(REXCVAR_GET(bf_world_weather), 0.0, 1.0);
      world.fog = std::clamp(REXCVAR_GET(bf_world_fog), 0.0, 1.0);
      world.ground_fog = std::clamp(REXCVAR_GET(bf_world_ground_fog), 0.0, 1.0);
      world.ground_fog_height = std::clamp(REXCVAR_GET(bf_world_ground_fog_height), 0.2, 5.0);
      world.ground_fog_sparse = std::clamp(REXCVAR_GET(bf_world_ground_fog_sparse), 0.0, 1.0);
      world.wind = std::clamp(REXCVAR_GET(bf_world_wind), 0.0, 1.0);
      world.cloud_height = std::clamp(REXCVAR_GET(bf_world_cloud_height), 100.0, 1500.0);
      world.storm = REXCVAR_GET(bf_world_dynamic_storm);
      world.storm_type = std::clamp(REXCVAR_GET(bf_world_storm_type), 0, 1);
      world.climate.line = ::weathersphere::kLineCustom, world.climate.level = ::weathersphere::kLevelCustom;
      ::weathersphere::PresetFromId(REXCVAR_GET(bf_world_weather_preset), world.climate.line, world.climate.level);
      world.climate.temperature = float(std::clamp(REXCVAR_GET(bf_world_temperature), -60.0, 60.0));
      world.climate.dust = float(std::clamp(REXCVAR_GET(bf_world_dust), 0.0, 1.0));
      world.climate.aurora = std::clamp(int(REXCVAR_GET(bf_world_aurora)), 0, ::weathersphere::kAuroraLevels - 1);
      world.climate.date = std::clamp(int(REXCVAR_GET(bf_world_date)), 0, 365);
      world.event = std::clamp(REXCVAR_GET(bf_world_event), 0, 3);
      world.weather_system = world.base_weather_system = REXCVAR_GET(bf_world_weather_system);
      world.base_wind = world.wind, world.base_rate = world.rate, world.base_cloud_height = world.cloud_height;
      world.base_fog_height = world.ground_fog_height, world.base_fog_sparse = world.ground_fog_sparse;
      if (world.event == 3) {
        // Reborn Operations: its first time until the server's rotation says which round runs (RebornRead).
        world.reborn = true;
        std::string list = REXCVAR_GET(bf_rotation_times);
        for (size_t at = 0; at <= list.size();) {
          size_t end = list.find(',', at);
          if (end == std::string::npos) end = list.size();
          std::string t = list.substr(at, end - at);
          t.erase(0, t.find_first_not_of(' '));
          t.erase(t.find_last_not_of(' ') + 1);
          if (t == "daybreak") t = "dawn";
          if (t == "day" || t == "classic" || t == "daytime") t = "plain";
          if ((t == "night" || t == "dawn" || t == "plain") && std::find(world.times.begin(), world.times.end(), t) == world.times.end())
            world.times.push_back(t);
          at = end + 1;
        }
        if (world.times.empty()) world.times = {"night", "dawn"};
        world.event = 0;
        RebornSwitch(world.times[0], "", "", "", true);
        world.event_seq = -1;
        world.ramp_from = now;
        std::string listed;
        for (const auto& t : world.times) listed += (listed.empty() ? "" : ", ") + t;
        Note(fmt::format("world: a Reborn Operations match ({}): each round's time from the server's rotation", listed));
        if (world.event) EventSet(0.0);
      } else if (world.event) {
        // The event drives the world (no dynamic storm of its own): its clock, and Daybreak's calf deep mist in patches.
        world.storm = false;
        if (world.event == 2) world.ground_fog_height = 1.2, world.ground_fog_sparse = 0.6;
        EventClock();
        world.ramp_from = now;
        EventSet(0.0);
      } else if (!world.weather_system) {
        // D254: Weather off: players' games draw the game's own sky, and the world has no rain, fog or storm.
        world.weather = world.fog = world.ground_fog = 0.0;
        world.storm = false;
      }
      StormBegin();
      const bf1943::MatchClock clock = bf1943::CurrentMatchClock();
      Note(fmt::format("world: day and night {}, {:.1f} h, a day in {:.0f} min, clouds {:.0f}% at rate {:.0f}%, weather "
                       "{:.0f}%, fog {:.0f}%, ground fog {:.0f}%, wind {:.0f}%, cloud height {:.0f} m, dynamic storm {}, "
                       "storm type {}, weather system {}; tickets {}, time limit {}",
                       world.day_night ? "on" : "off", world.hour, world.day_minutes, world.cover * 100, world.rate * 100,
                       world.weather * 100, world.fog * 100, world.ground_fog * 100, world.wind * 100,
                       world.cloud_height, world.storm ? "on" : "off", world.storm_type == 1 ? "hurricane" : "storm",
                       world.event != 0 || world.weather_system ? "on" : "off",
                       clock.tickets > 0 ? std::to_string(clock.tickets) : std::string("the level's own"),
                       clock.time_limit > 0 ? fmt::format("{} min", clock.time_limit) : std::string("none")));
      if (world.event && !world.reborn)
        Note(fmt::format("world: a {} match: its schedule drives the clock, clouds, weather and fog", EventName()));
      if (!world.reborn) world.weather_system = world.event != 0 || world.base_weather_system;
      if (REXCVAR_GET(bf_weather_categories)) Note("world: " + ClimateSaid());
    }
    // A custom map with a world of its own (the map editor's Environment tab, map_file.h World): taken when the
    // server loads it, in place of the server's own settings; the next level of another map keeps it as it is.
    {
      static std::string seen;
      const std::string folder = bf1943::LastLevelFolder();
      if (folder != seen) {
        seen = folder;
        const std::string id = bf1943::maps::IdOfFolder(folder);
        bf1943::maps::Map m;
        if (!id.empty()) {
          const auto file = bf1943::maps::FindMapFile(id);
          if (!file.empty() && bf1943::maps::Load(file, m) && m.world.set) {
            const bf1943::maps::World& w = m.world;
            // A Night Ops or Daybreak match keeps its own clock (its schedule), as server/gmhost.py's apply_map does.
            if (!world.event) world.day_night = w.day_night, world.hour = w.hour, world.day_minutes = w.day_minutes;
            world.cover = w.cloud_cover, world.rate = w.cloud_rate, world.weather = w.weather, world.fog = w.fog;
            world.ground_fog = w.ground_fog, world.wind = w.wind, world.cloud_height = w.cloud_height;
            Note(fmt::format("world: the map {}'s own ({:.1f} h, clouds {:.0f}%, weather {:.0f}%, fog {:.0f}%)", id,
                             world.hour, world.cover * 100, world.weather * 100, world.fog * 100));
          }
        }
      }
    }
    const double dt = std::chrono::duration<double>(now - world.at).count();
    world.at = now;
    if (world.day_night && world.day_minutes > 0) {
      const double hour = world.hour + dt / (world.day_minutes * 60) * 24;
      if (hour >= 24.0 && world.climate.date > 0) world.climate.date = world.climate.date % 365 + 1;  // D662: midnight
      world.hour = std::fmod(hour, 24.0);
    }
    world.seconds += dt;
    // D213: the clouds form and change faster under the storm, 1 to 3 times the rate set (native-x-renderer's
    // storm.h RateFactor: the players' games run their clock on between answers the same way).
    const double storm_t = std::clamp((world.weather - 0.25) / 0.75, 0.0, 1.0);
    world.evolve += dt * world.rate * (1.0 + 2.0 * storm_t * storm_t * (3.0 - 2.0 * storm_t));
    StormStep(dt);
    RebornRead();
    EventStep();
    ChristmasWeather(dt);  // ours
  }
  // A joined player from that address (the game's own socket has another port: the IP and the name) whose ID, the
  // low half of its XUID as eight hex digits, is in bf_world_admins.
  bool WorldAdmin(const std::string& name, const std::string& key, const sockaddr_in& from) {
    const std::string own_key = REXCVAR_GET(bf_world_admin_key);
    if (!own_key.empty() && key == own_key) return true;
    std::string admins = REXCVAR_GET(bf_world_admins);
    if (admins.empty()) return false;
    for (char& c : admins) c = char(std::toupper(static_cast<unsigned char>(c)));
    for (const auto& p : peers) {
      if (p->state != Peer::State::kJoined || !p->player || p->player->name != name ||
          p->addr.sin_addr.s_addr != from.sin_addr.s_addr) {
        continue;
      }
      const std::string id = fmt::format("{:08X}", uint32_t(p->player->xuid & 0xFFFFFFFFull));
      for (size_t at = 0; at < admins.size();) {
        size_t end = admins.find_first_of(", ;", at);
        if (end == std::string::npos) end = admins.size();
        std::string one = admins.substr(at, end - at);
        while (one.size() < 8 && !one.empty()) one.insert(one.begin(), '0');
        if (one == id) return true;
        at = end + 1;
      }
    }
    return false;
  }
  void WorldDatagram(const Bytes& data, const sockaddr_in& from) {
    size_t at = 8;
    auto u8 = [&]() -> int { return at < data.size() ? uint8_t(data[at++]) : (at = Bytes::npos, 0); };
    auto text = [&]() {
      const int n = u8();
      if (at == Bytes::npos || at + size_t(n) > data.size()) return at = Bytes::npos, std::string();
      std::string s = data.substr(at, size_t(n));
      at += size_t(n);
      return s;
    };
    const int version = u8(), flags = u8();
    const std::string name = text(), key = text();
    if (at == Bytes::npos || version != 1) return;
    WorldAdvance();
    const bool admin = WorldAdmin(name, key, from);
    // The asker's ping (flag 4, an ask without a change; a game from before 20 Nov 2026 sends none): kept for a joined
    // player, by the name it plays under.
    if ((flags & 4) && !(flags & 1) && at + 2 <= data.size()) {
      const int ms = int(Get16(data, at));
      bool joined = false;
      for (const auto& p : peers)
        joined = joined || (p->state == Peer::State::kJoined && p->player && p->player->name == name &&
                            p->addr.sin_addr.s_addr == from.sin_addr.s_addr);
      if (joined && ms != 0xFFFF) {
        if (!pings.count(name)) Note(fmt::format("ping: {} at {} ms", name, ms));
        pings[name] = {ms, Clock::now()};
      } else if (joined) {
        pings.erase(name);
      }
    }
    if ((flags & 8) && admin) EventBack(name);  // Night Ops / Daybreak: "Back to Night Ops" (24 Nov 2026)
    // Ours: "Skip to the next map" (flag 16, then the ask's own number: it comes three times, UDP may lose one).
    if ((flags & 16) && admin && at + 4 <= data.size() && Get32(data, at) != map_skip_id) {
      map_skip_id = Get32(data, at);
      const std::string next = NextRoundSaid();
      if (bf1943::RequestMapSkip(name)) {
        const std::string said = "An admin ended this match." + (next.empty() ? std::string() : " Next: " + next + ".");
        ServerChat(said);
        Broadcast(said, 0, 8);
        Note(fmt::format("match: {} skips the map; next {}", name.empty() ? "an admin" : name, next));
      }
    }
    if ((flags & 1) && admin && world.event == 0) christmas.admin = true;  // ours: the event's storm ends (D609)
    if ((flags & 1) && admin) {
      // The weather's fields (weather_state_codec.cpp DecodeChange): those an older game does not send stay as they are.
      ::weathersphere::HostChange c;
      c.cloud_height = world.cloud_height, c.storm = world.storm, c.storm_type = world.storm_type;
      c.fog_height = world.ground_fog_height, c.fog_sparse = world.ground_fog_sparse;
      at = ::weathersphere::DecodeChange(data, at, c);
      const int day_night = c.day_night;
      const double hour = c.hour, minutes = c.minutes, cover = c.cover, rate = c.rate, weather = c.weather, fog = c.fog,
                   ground_fog = c.ground_fog, wind = c.wind;
      double cloud_height = c.cloud_height;
      // The dynamic storm's switch; while it stays on, it keeps the weather (the asker's is up to two seconds old), and
      // the wind too while the asker's follows its weather.
      bool storm = c.storm;
      int storm_type = c.storm_type;  // D224
      double fog_height = c.fog_height, fog_sparse = c.fog_sparse;
      // Last (24 Nov 2026, as gmhost.py reads it): which settings the admin moved, a u16; -1 from a game without it.
      int touched = -1;
      if (at != Bytes::npos && at + 2 <= data.size()) touched = int(Get16(data, at)), at += 2;
      // Then the climate (bf_weather_categories, 13 Dec 2026; a game from before sends none): the preset, the
      // temperature and the dust, taken as sent. An event's build leaves them be.
      if (at != Bytes::npos && REXCVAR_GET(bf_weather_categories)) {
        ::weathersphere::Climate climate = world.climate;
        if (::weathersphere::DecodeClimate(reinterpret_cast<const uint8_t*>(data.data()), data.size(), at, climate)) {
          const bool changed = climate.line != world.climate.line || climate.level != world.climate.level ||
                               std::abs(climate.temperature - world.climate.temperature) > 0.05f ||
                               std::abs(climate.dust - world.climate.dust) > 0.005f ||
                               climate.aurora != world.climate.aurora || climate.date != world.climate.date;
          world.climate = climate;
          if (changed) Note(fmt::format("world: {} set {}", name.empty() ? "an admin" : name, ClimateSaid()));
        }
      }
      if (at != Bytes::npos && world.event) {
        // An event: each setting the admin moved takes their value, and those the build drives are held for the rest
        // of the round; the rest stay as they are (gmhost.py night_ops_set). Its storm is the build's (no dynamic one).
        enum { kDayNight = 1, kHour = 2, kMinutes = 4, kCover = 8, kRate = 16, kWeather = 32, kFog = 64, kGroundFog = 128,
               kWind = 256, kHeight = 512 };
        if (touched < 0) {  // a game from before the mask: what is not the server's
          touched = ((day_night != 0) != world.day_night ? kDayNight : 0) |
                    (std::abs(hour - world.hour) > 0.5 / 3600 ? kHour : 0) |
                    (std::abs(minutes - world.day_minutes) > 0.5 ? kMinutes : 0) |
                    (std::abs(cover - world.cover) > 0.005 ? kCover : 0) | (std::abs(rate - world.rate) > 0.005 ? kRate : 0) |
                    (std::abs(weather - world.weather) > 0.005 ? kWeather : 0) |
                    (std::abs(fog - world.fog) > 0.005 ? kFog : 0) |
                    (std::abs(ground_fog - world.ground_fog) > 0.005 ? kGroundFog : 0) |
                    (std::abs(wind - world.wind) > 0.005 ? kWind : 0) |
                    (std::abs(cloud_height - world.cloud_height) > 0.5 ? kHeight : 0);
        }
        const std::string before = WorldSaid();
        const int held_before = world.held;
        if (touched & (kDayNight | kHour | kMinutes)) {
          world.day_night = day_night != 0;
          world.hour = std::fmod(std::max(hour, 0.0), 24.0);
          world.day_minutes = std::clamp(minutes, 0.0, 1440.0);
          world.held |= kHeldClock;
        }
        if (touched & kCover) world.cover = std::clamp(cover, 0.0, 1.0), world.held |= kHeldClouds;
        if (touched & kWeather) world.weather = std::clamp(weather, 0.0, 1.0), world.held |= kHeldWeather;
        if (touched & kFog) world.fog = std::clamp(fog, 0.0, 1.0), world.held |= kHeldFog;
        if (touched & kGroundFog) world.ground_fog = std::clamp(ground_fog, 0.0, 1.0), world.held |= kHeldGroundFog;
        if (touched & kRate) world.rate = std::clamp(rate, 0.0, 1.0);
        if (touched & kWind) {
          world.wind = std::clamp(wind, 0.0, 1.0);
          if (world.event == 2) world.held |= kHeldWind;  // Daybreak's build drives the wind too
        }
        if (touched & kHeight) world.cloud_height = cloud_height;
        world.storm_type = storm_type;
        world.ground_fog_height = fog_height, world.ground_fog_sparse = fog_sparse;
        if (WorldSaid() != before || world.held != held_before)
          Note(fmt::format("world: {} set {}{}", name.empty() ? "an admin" : name, WorldSaid(), HeldSaid()));
        at = Bytes::npos;  // done: not the plain path below
      }
      double weather_set = weather, wind_set = wind;
      if (storm && world.storm) {
        weather_set = world.weather;
        if (std::abs(wind - weather) < 0.006) wind_set = world.wind;
      }
      if (at != Bytes::npos) {
        const bool changed = world.day_night != (day_night != 0) || std::abs(world.hour - hour) > 0.01 ||
                             world.day_minutes != minutes || world.cover != cover || world.rate != rate ||
                             world.weather != weather_set || world.fog != fog || world.ground_fog != ground_fog ||
                             world.wind != wind_set || world.cloud_height != cloud_height || world.storm != storm ||
                             world.storm_type != storm_type || world.ground_fog_height != fog_height ||
                             world.ground_fog_sparse != fog_sparse;
        world.ground_fog_height = fog_height, world.ground_fog_sparse = fog_sparse;
        world.day_night = day_night != 0;
        world.hour = std::fmod(std::max(hour, 0.0), 24.0);
        world.day_minutes = std::clamp(minutes, 0.0, 1440.0);
        world.cover = std::clamp(cover, 0.0, 1.0);
        world.rate = std::clamp(rate, 0.0, 1.0);
        world.weather = std::clamp(weather_set, 0.0, 1.0);
        world.fog = std::clamp(fog, 0.0, 1.0);
        world.ground_fog = std::clamp(ground_fog, 0.0, 1.0);
        world.wind = std::clamp(wind_set, 0.0, 1.0);
        world.cloud_height = cloud_height;
        if (!world.weather_system) world.weather = world.fog = world.ground_fog = 0.0, storm = false;  // D254
        if (storm && !world.storm) StormBegin();
        world.storm = storm;
        world.storm_type = storm_type;
        if (changed)
          Note(fmt::format("world: {} set day and night {}, {:.1f} h, a day in {:.0f} min, clouds {:.0f}% at rate {:.0f}%, "
                           "weather {:.0f}%, fog {:.0f}%, ground fog {:.0f}%, wind {:.0f}%, cloud height {:.0f} m, "
                           "dynamic storm {}, storm type {}",
                           name.empty() ? "an admin" : name,
                           world.day_night ? "on" : "off", world.hour, world.day_minutes, world.cover * 100,
                           world.rate * 100, world.weather * 100, world.fog * 100, world.ground_fog * 100,
                           world.wind * 100, world.cloud_height, world.storm ? "on" : "off",
                           world.storm_type == 1 ? "hurricane" : "storm"));
      }
    }
    Bytes reply = "BF43WRLR";
    reply += char(1);
    // Flags 4, 8 and 16 (as gmhost.py sends them since 24 and 26 Nov 2026; a game from before reads only 1 and 2): an
    // event match (Night Ops or Daybreak), an admin's settings hold some of its build this round, the event is Daybreak.
    // D254: 64, this host says whether the weather system is on; 32, it is (a game from before reads neither, and keeps
    // its own rule for the look).
    const bool weather_system = world.event != 0 || world.weather_system;
    reply += char((world.day_night ? 1 : 0) | (admin ? 2 : 0) | (world.event ? 4 : 0) | (world.event && world.held ? 8 : 0) |
                  (world.event == 2 ? 16 : 0) | (weather_system ? 32 : 0) | 64);
    {  // the weather's fields (weather_state_codec.cpp EncodeAnswerBody), with the match's rules
      const bf1943::MatchClock clock = bf1943::CurrentMatchClock();
      ::weathersphere::HostWorld w;
      w.hour = world.hour, w.day_minutes = world.day_minutes, w.cover = world.cover, w.rate = world.rate;
      w.weather = world.weather, w.fog = world.fog, w.ground_fog = world.ground_fog, w.wind = world.wind;
      w.seconds = world.seconds, w.evolve = world.evolve, w.cloud_height = world.cloud_height;
      w.ground_fog_height = world.ground_fog_height, w.ground_fog_sparse = world.ground_fog_sparse;
      w.storm = world.storm, w.storm_type = world.storm_type;
      w.tickets = clock.tickets, w.time_limit = clock.time_limit, w.seconds_left = clock.seconds_left;
      ::weathersphere::EncodeAnswerBody(reply, w);
      // The climate last (bf_weather_categories; a game from before reads none of it).
      if (REXCVAR_GET(bf_weather_categories)) ::weathersphere::EncodeClimate(reply, world.climate);
    }
    sendto(sock, reply.data(), int(reply.size()), 0, reinterpret_cast<const sockaddr*>(&from), sizeof(from));
    if (admin) {  // ours: this host can skip the map, whether the next one is on its way, and its name
      const std::string next = NextRoundSaid().substr(0, 80);
      Bytes skip = "BF43SKIP";
      skip += char(1), skip += char(bf1943::MapSkipComing() ? 1 : 0), skip += char(next.size()), skip += next;
      sendto(sock, skip.data(), int(skip.size()), 0, reinterpret_cast<const sockaddr*>(&from), sizeof(from));
    }
    if (flags & 4) {
      // BF43PNGL (server/gmhost.py's ping_list): version, a count, then each joined player's ping (u16 ms, 0xFFFF not
      // known) and name (a length byte and text). Version 2: every joined player is on it, so a scoreboard row that is
      // not is a bot (bots wear no tag since 20 Nov 2026); version 1 when they do not all fit (64, under 1400 bytes).
      const auto now = Clock::now();
      for (auto it = pings.begin(); it != pings.end();)
        it = now - it->second.second > std::chrono::seconds(10) ? pings.erase(it) : std::next(it);
      std::vector<std::string> names;
      for (const auto& p : peers)
        if (p->state == Peer::State::kJoined && p->player) names.push_back(p->player->name);
      for (const auto& [n, v] : pings)
        if (std::find(names.begin(), names.end(), n) == names.end()) names.push_back(n);
      Bytes body;
      int count = 0;
      bool complete = true;
      for (const std::string& n : names) {
        const std::string raw = n.substr(0, 64);
        if (count >= 64 || body.size() + 3 + raw.size() > 1380) {
          complete = false;
          break;
        }
        const auto it = pings.find(n);
        Put16(body, it == pings.end() ? 0xFFFFu : uint32_t(std::min(it->second.first, 0xFFFE)));
        body += char(raw.size());
        body += raw;
        ++count;
      }
      Bytes list = "BF43PNGL";
      list += char(complete ? 2 : 1);
      list += char(count);
      list += body;
      sendto(sock, list.data(), int(list.size()), 0, reinterpret_cast<const sockaddr*>(&from), sizeof(from));
    }
  }

  void Datagram(const Bytes& data, const sockaddr_in& from) {
    // The server browser's ping and the backend's reachability probe (SERVERS-PLAN.md sections 5 and 6): answered at
    // once, never a game packet (those start with a flag byte, 0 or 1).
    if (data.compare(0, 8, kPing) == 0 || data.compare(0, 8, kProbe) == 0) {
      const Bytes reply = kPong + data.substr(8, 32);
      sendto(sock, reply.data(), int(reply.size()), 0, reinterpret_cast<const sockaddr*>(&from), sizeof(from));
      return;
    }
    // 13 Nov 2026, a match with a password: a player's game shows it before it joins ("BF43PASS", its name, a zero
    // byte, the password's hash: server_list.h KnockMatch). The right one lets that name in for two minutes, and one
    // join by any name (the backend may have given the player another).
    if (data.compare(0, 8, "BF43PASS") == 0) {
      const std::string password = REXCVAR_GET(bf_gm_password);
      const size_t zero = data.find('\0', 8);
      // The name as a player's name can be (the game's are 15 characters): at most 32, printable only, so a packet
      // cannot fill the host's list or its log (pull request 20's review, 14 Nov 2026).
      std::string name;
      if (zero != Bytes::npos)
        for (size_t i = 8; i < std::min<size_t>(zero, 40); ++i) {
          const char c = data[i];
          if (data.compare(i, 3, "\xE2\x84\xA2") == 0) {  // a soldier name's trademark sign (player_name.h)
            name += data.substr(i, 3), i += 2;
          } else if (static_cast<unsigned char>(c) >= 0x20 && static_cast<unsigned char>(c) < 0x7f) {
            name += c;
          }
        }
      const bool right = password.empty() ||
                         (zero != Bytes::npos && data.substr(zero + 1, 16) == bf1943::MatchPasswordHash(password));
      if (right && !password.empty()) {
        std::string lower = name;
        for (char& c : lower) c = char(std::tolower(static_cast<unsigned char>(c)));
        // The names let in lately: the expired ones dropped, at most 64 kept (a match has 24 players).
        const auto now = Clock::now();
        for (auto it = knocked.begin(); it != knocked.end();) it = it->second <= now ? knocked.erase(it) : std::next(it);
        if (knocked.size() < 64) knocked[lower] = now + std::chrono::seconds(120);
        knocks = std::min(knocks + 1, 24);
      }
      const Bytes reply = right ? "BF43PSOK" : "BF43PSNO";
      sendto(sock, reply.data(), int(reply.size()), 0, reinterpret_cast<const sockaddr*>(&from), sizeof(from));
      Note(fmt::format("password: {} {}", name.empty() ? "a player" : name, right ? "showed the right one" : "showed a wrong one"));
      return;
    }
    if (data.compare(0, 8, "BF43WRLD") == 0) {
      WorldDatagram(data, from);
      return;
    }
    if (data.compare(0, 8, "BF43COMM") == 0) {  // the chat relay's, never a game packet
      CommsDatagram(data, from);
      return;
    }
    if (data.compare(0, 8, "BF43MAPQ") == 0) {  // a custom map's file, for a player's game that lacks it
      // Not from a player's own match: players' games take maps only from the official Reborn servers
      // (world_sync.h JoinedReborn), so an answer here would only be traffic (TekRantGaming, 4 Dec 2026).
      return;
    }
    Peer* peer = Find(from);
    if (!peer) {
      peer = Add(from);
      if (!peer) return;  // the peers are full (or this address has its share): not taken
      peer->Note("new client");
    }
    peer->Receive(data);
    if (peer->rejoin) {
      // A connected client's GameManager linking again with a new connection id (it left the game and joins again
      // from the same address and port): its old session is dropped and a fresh one takes the datagram.
      peer->Note("linking again with a new connection: its old session is dropped");
      Drop(from);
      peer = Add(from);
      if (!peer) return;
      peer->Note("new client (rejoin)");
      peer->Receive(data);
    }
    if (peer->left) Drop(from);
  }

  int PlayerCount() const {
    int n = 0;
    for (const auto& p : peers) n += p->state == Peer::State::kJoined;
    return n;
  }
  std::vector<std::string> PlayerNames() const {
    std::vector<std::string> out;
    for (const auto& p : peers)
      if (p->state == Peer::State::kJoined && p->player && out.size() < 64) out.push_back(p->player->name);
    return out;
  }


  // ---- the chat relay (above)
  std::vector<CommsClient> comms;
  std::map<std::string, uint16_t> comms_ids;  // by name, for the server's life (a rejoin keeps its id)
  uint16_t comms_next_id = 1, bot_msg = 0;
  Clock::time_point roster_at{};
  void CommsSend(int kind, const Bytes& body, const sockaddr_in& to) const {
    const Bytes d = Bytes("BF43COMM") + char(kind) + body;
    sendto(sock, d.data(), int(d.size()), 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to));
  }
  static Bytes ShortText(const std::string& t) { return char(std::min<size_t>(t.size(), 255)) + t.substr(0, 255); }
  bool JoinedHere(const std::string& name, const sockaddr_in& from) const {
    for (const auto& p : peers)
      if (p->state == Peer::State::kJoined && p->player && p->player->name == name &&
          p->addr.sin_addr.s_addr == from.sin_addr.s_addr)
        return true;
    return false;
  }
  uint16_t CommsId(const std::string& name) {
    auto it = comms_ids.find(name);
    if (it != comms_ids.end()) return it->second;
    const uint16_t id = comms_next_id;
    comms_next_id = uint16_t(comms_next_id % 65535 + 1);
    comms_ids[name] = id;
    return id;
  }
  // One chat line to those it is for, twice each.
  void Relay(uint16_t id, uint16_t msg, int channel, int team, int squad, const std::string& name, const std::string& text,
             const CommsClient* from) const {
    Bytes body;
    Put16(body, id), Put16(body, msg);
    body += char(channel), body += char(team);
    const std::string n = name.substr(0, 64), t = text.substr(0, kChatMax);
    body += char(n.size()), body += n, body += char(t.size()), body += t;
    for (const CommsClient& c : comms) {
      if (channel == 1 && c.team != team) continue;
      if (channel == 2 && (c.team != team || c.squad != squad || !squad)) continue;
      (void)from;
      for (int k = 0; k < 2; ++k) CommsSend(kCChatRelay, body, c.addr);
    }
  }
  void CommsDatagram(const Bytes& data, const sockaddr_in& from) {
    if (data.size() < 9) return;
    const int kind = uint8_t(data[8]);
    const Bytes body = data.substr(9);
    const auto now = Clock::now();
    auto u8 = [&](size_t at) { return at < body.size() ? int(uint8_t(body[at])) : -1; };
    CommsClient* client = nullptr;
    for (CommsClient& c : comms)
      if (SameAddress(c.addr, from)) client = &c;
    if (kind == kCHello) {
      if (body.size() < 4) return;
      const int proto = u8(0), team = u8(1), squad = u8(2), n = u8(3);
      const std::string name = body.substr(4, size_t(n));
      if (proto != kCommsProtocol) {
        CommsSend(kCRefused, Bytes(1, char(2)) + ShortText(fmt::format("this server speaks comms version {}", kCommsProtocol)),
                  from);
        return;
      }
      if (!JoinedHere(name, from)) {
        CommsSend(kCRefused, Bytes(1, char(1)) + ShortText("not in the game on this server yet"), from);
        return;
      }
      if (!client) {
        comms.erase(std::remove_if(comms.begin(), comms.end(), [&](const CommsClient& c) { return c.name == name; }),
                    comms.end());
        CommsClient c;
        c.id = CommsId(name), c.addr = from, c.name = name;
        comms.push_back(c);
        client = &comms.back();
        Note(fmt::format("comms: {} in (id {})", name, c.id));
        roster_at = {};
      }
      client->team = team, client->squad = squad, client->last_heard = now;
      Bytes w;
      Put16(w, client->id);
      w += char(kCommsProtocol);
      CommsSend(kCWelcome, w, from);
      if (!broadcast_last.empty() && now < broadcast_until) CommsSend(kCBroadcast, broadcast_last, from);
      return;
    }
    if (!client) {
      CommsSend(kCRefused, Bytes(1, char(3)) + ShortText("say hello first"), from);
      return;
    }
    client->last_heard = now;
    if (kind == kCState && body.size() >= 17) {
      client->team = u8(2), client->squad = u8(3), client->flags = u8(4);
      float v[3];
      for (int i = 0; i < 3; ++i) {
        uint32_t bits = uint32_t(u8(5 + 4 * i)) << 24 | uint32_t(u8(6 + 4 * i)) << 16 | uint32_t(u8(7 + 4 * i)) << 8 |
                        uint32_t(u8(8 + 4 * i));
        std::memcpy(&v[i], &bits, 4);
      }
      client->has_pos = (client->flags & 1) && std::fabs(v[0]) < 1e6f && std::fabs(v[1]) < 1e6f && std::fabs(v[2]) < 1e6f;
      if (client->has_pos) std::copy(v, v + 3, client->pos);
    } else if (kind == kCChat && body.size() >= 6) {
      const uint16_t msg = uint16_t(Get16(body, 2));
      const int channel = u8(4), n = u8(5);
      std::string text = body.substr(6, std::min<size_t>(size_t(n), kChatMax));
      while (!text.empty() && (text.back() == ' ' || text.back() == '\n')) text.pop_back();
      if (std::find(client->chat_seen.begin(), client->chat_seen.end(), msg) != client->chat_seen.end()) return;
      client->chat_seen.push_back(msg);
      if (client->chat_seen.size() > 32) client->chat_seen.erase(client->chat_seen.begin());
      client->chat_times.erase(std::remove_if(client->chat_times.begin(), client->chat_times.end(),
                                              [&](Clock::time_point t) { return now - t > std::chrono::seconds(5); }),
                               client->chat_times.end());
      client->chat_times.push_back(now);
      if (text.empty() || client->chat_times.size() > 5 || channel < 0 || channel > 2) return;
      if ((channel == 1 && !client->team) || (channel == 2 && !client->squad)) return;
      Relay(client->id, msg, channel, client->team, client->squad, client->name, text, client);
      Note(fmt::format("comms chat {} {}: {}", channel == 0 ? "all" : channel == 1 ? "team" : "squad", client->name,
                       text.substr(0, 80)));
      bf1943::BotsHeardChat(client->name, client->team, client->squad, channel, text);
    } else if (kind == kCVoice && body.size() >= 19) {
      const size_t n = Get16(body, 17);
      if (n > kVoiceMax || body.size() < 19 + n) return;
      const int64_t second = std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count();
      if (second != client->voice_second) client->voice_second = second, client->voice_count = 0;
      if (++client->voice_count > 60) return;
      float at[3];
      for (int i = 0; i < 3; ++i) {
        uint32_t bits = uint32_t(u8(4 + 4 * i)) << 24 | uint32_t(u8(5 + 4 * i)) << 16 | uint32_t(u8(6 + 4 * i)) << 8 |
                        uint32_t(u8(7 + 4 * i));
        std::memcpy(&at[i], &bits, 4);
      }
      Bytes relay;
      Put16(relay, client->id);
      relay += body.substr(2, 17 + n);
      for (const CommsClient& other : comms) {
        if (&other == client) continue;
        if (other.has_pos) {
          const float dx = other.pos[0] - at[0], dy = other.pos[1] - at[1], dz = other.pos[2] - at[2];
          if (dx * dx + dy * dy + dz * dz > kVoiceRange * kVoiceRange) continue;
        }
        CommsSend(kCVoiceRelay, relay, other.addr);
      }
    } else if (kind == kCSquad && body.size() >= 3) {
      const int n = u8(2);
      bf1943::squads::Request(client->name, uint8_t(u8(0)), u8(1), body.substr(3, size_t(std::max(n, 0))));
    } else if (kind == kCCtfDrop) {
      bf1943::ctf::AskedToDrop(client->name);
    } else if (kind == kCCtfTake) {
      bf1943::ctf::AskedToTake(client->name);
    } else if (kind == kCBye) {
      Note(fmt::format("comms: {} out", client->name));
      const std::string name = client->name;
      comms.erase(std::remove_if(comms.begin(), comms.end(), [&](const CommsClient& c) { return c.name == name; }),
                  comms.end());
      roster_at = {};
    }
  }
  // ---- the server's own lines (gmhost.py Comms.server_chat and broadcast): a chat line from "Server" to everyone
  // (every game since the chat's first version shows it), and the broadcast box (kind 11: id, kind, seconds, the text;
  // sent three times 0.35 s apart, and again to a player who links while it is on screen).
  static constexpr int kCBroadcast = 11;
  uint16_t server_msg = 0, broadcast_id = 0;
  uint32_t map_skip_id = 0;  // ours: the last "Skip to the next map" taken
  std::vector<std::pair<Clock::time_point, Bytes>> broadcast_due;
  Bytes broadcast_last;
  Clock::time_point broadcast_until{};
  void ServerChat(const std::string& text) {
    server_msg = uint16_t(server_msg % 0xFFFF + 1);
    Relay(0, server_msg, 0, 0, 0, "Server", text, nullptr);
    Note(fmt::format("comms: server chat to all ({} players): {}", comms.size(), text));
  }
  void Broadcast(const std::string& text, int kind, int seconds) {
    if (text.empty()) return;
    broadcast_id = uint16_t(broadcast_id % 0xFFFF + 1);
    seconds = std::clamp(seconds, 3, 30);
    Bytes body;
    Put16(body, broadcast_id);
    body += char(kind), body += char(seconds), body += ShortText(text.substr(0, 200));
    const auto now = Clock::now();
    for (int k = 0; k < 3; ++k) broadcast_due.push_back({now + std::chrono::milliseconds(350 * k), body});
    broadcast_last = body, broadcast_until = now + std::chrono::seconds(seconds);
    Note(fmt::format("comms: broadcast {} to {} players: {}", broadcast_id, comms.size(), text));
  }
  // The game's own restart notice (0.4.8.9, server_rotation.cpp): restart_notice.txt in the server's user folder,
  // written once when its crash guards passed over damage; the server then restarts at the round's end
  // (bf_server_restart_when_damaged) and the game that started it starts it again (private_match.cpp). Players are told
  // in the chat and the broadcast box, as gmhost.py's read_restart_notice.
  bool notice_looked_once = false;
  std::filesystem::file_time_type notice_seen{};
  Clock::time_point notice_looked{};
  void ReadRestartNotice(Clock::time_point now) {
    if (now - notice_looked < std::chrono::seconds(2)) return;
    notice_looked = now;
    const auto seen = HostFiles::Get().Notice();
    if (!notice_looked_once) {  // as the host starts: a notice already there was for the server's earlier run
      notice_looked_once = true, notice_seen = seen;
      return;
    }
    if (seen == notice_seen) return;
    notice_seen = seen;
    if (seen == std::filesystem::file_time_type{}) return;
    const std::string text = "This server restarts at the end of the round to clear a fault. Join again in a few seconds.";
    ServerChat(text);
    Broadcast(text, 0, 15);
  }
  // Squad management (squads.cpp): each note to its player, three times (the game keeps the first by its id); the
  // squads' state to everyone every 2 s and at once on a change (a game shows the squad tools only while it gets it).
  uint16_t squad_note_id = 0;
  uint32_t squads_sent = 0;
  Clock::time_point squads_at{};
  void SquadsTick(Clock::time_point now) {
    if (!REXCVAR_GET(bf_squads)) return;
    auto plain = [](const std::string& n) {
      const size_t close = n.size() > 2 && n[0] == '[' ? n.find(']') : std::string::npos;
      return close != std::string::npos && close + 1 < n.size() ? n.substr(close + 1) : n;
    };
    for (const bf1943::squads::Note& note : bf1943::squads::TakeNotes()) {
      squad_note_id = uint16_t(squad_note_id % 0xFFFF + 1);
      Bytes body;
      Put16(body, squad_note_id);
      body += char(note.kind), body += char(note.squad), body += ShortText(note.name.substr(0, 64));
      for (const CommsClient& c : comms)
        if (plain(c.name) == note.to)
          for (int k = 0; k < 3; ++k) CommsSend(kCSquadNote, body, c.addr);
    }
    const bf1943::squads::ServerState state = bf1943::squads::State();
    // Every 2 s, and on a change at most every half second (a leader making a squad private and public again and
    // again would otherwise send the state to every player each time).
    if (comms.empty() || now - squads_at < (state.version == squads_sent ? std::chrono::milliseconds(2000)
                                                                        : std::chrono::milliseconds(500)))
      return;
    squads_sent = state.version, squads_at = now;
    Bytes body(1, char(1));
    for (const uint32_t m : state.masks) body += char(m >> 16), body += char(m >> 8), body += char(m);
    const size_t count = std::min<size_t>(state.leaders.size(), 48);
    body += char(count);
    for (size_t i = 0; i < count; ++i) {
      const auto& [team, squad, name] = state.leaders[i];
      body += char(team), body += char(squad), body += ShortText(name.substr(0, 64));
    }
    for (const CommsClient& c : comms) CommsSend(kCSquads, body, c.addr);
  }
  // Capture the Flag (ctf.cpp): its state to everyone twice a second and at once on a change (each game shows the
  // flags while it gets it; the last event's number tells a game a new one).
  uint32_t ctf_sent = 0;
  Clock::time_point ctf_at{};
  void CtfTick(Clock::time_point now) {
    uint32_t version = 0;
    const std::string body = bf1943::ctf::HostBody(&version);
    if (body.empty() || comms.empty() || (version == ctf_sent && now - ctf_at < std::chrono::milliseconds(500))) return;
    ctf_sent = version, ctf_at = now;
    for (const CommsClient& c : comms) CommsSend(kCCtf, body, c.addr);
  }
  // Ours: Rush the same way.
  uint32_t rush_sent = 0;
  Clock::time_point rush_at{};
  void RushTick(Clock::time_point now) {
    uint32_t version = 0;
    const std::string body = bf::reborn::rush::host_body(&version);
    if (body.empty() || comms.empty() || (version == rush_sent && now - rush_at < std::chrono::milliseconds(500))) return;
    rush_sent = version, rush_at = now;
    for (const CommsClient& c : comms) CommsSend(kCRush, body, c.addr);
  }
#include <bf/reborn/christmas_host.inc>  // ours: ChristmasWeather, ChristmasTick, ChristmasMusic
  void CommsTick(Clock::time_point now) {
    ReadRestartNotice(now);
    for (auto it = broadcast_due.begin(); it != broadcast_due.end();) {
      if (now < it->first) {
        ++it;
        continue;
      }
      for (const CommsClient& c : comms) CommsSend(kCBroadcast, it->second, c.addr);
      it = broadcast_due.erase(it);
    }
    for (auto it = comms.begin(); it != comms.end();) {
      const bool silent = now - it->last_heard > std::chrono::seconds(10);
      if (silent || !JoinedHere(it->name, it->addr)) {
        Note(fmt::format("comms: {} out ({})", it->name, silent ? "silent" : "not in the game"));
        it = comms.erase(it);
        roster_at = {};
      } else {
        ++it;
      }
    }
    std::vector<BotLine> lines;
    {
      std::lock_guard lock(g_bot_lines_mutex);
      lines.swap(g_bot_lines);
    }
    for (const BotLine& l : lines) {
      bot_msg = uint16_t(bot_msg % 0xFFFF + 1);
      Relay(CommsId(l.name), bot_msg, l.channel, l.team, l.squad, l.name, l.text, nullptr);
      Note(fmt::format("comms chat {} {} (bot): {}", l.channel == 0 ? "all" : l.channel == 1 ? "team" : "squad", l.name,
                       l.text.substr(0, 80)));
    }
    SquadsTick(now);
    CtfTick(now);
    RushTick(now);       // ours
    ChristmasTick(now);  // ours
    if (!comms.empty() && now - roster_at > std::chrono::seconds(5)) {
      roster_at = now;
      Bytes body(1, char(std::min<size_t>(comms.size(), 64)));
      for (size_t i = 0; i < comms.size() && i < 64; ++i) {
        const std::string n = comms[i].name.substr(0, 64);
        Put16(body, comms[i].id);
        body += char(comms[i].team), body += char(comms[i].squad), body += char(n.size()), body += n;
      }
      for (const CommsClient& c : comms) CommsSend(kCRoster, body, c.addr);
    }
  }

  void Tick() {
    const auto now = Clock::now();
    CommsTick(now);
    if (REXCVAR_GET(bf_world_event) == 3) WorldAdvance(), RebornAnnounce();
    std::vector<sockaddr_in> silent;
    for (auto& p : peers) {
      p->Resend();
      if (std::chrono::duration<double>(now - p->last_heard).count() > 30) silent.push_back(p->addr);
    }
    for (const auto& a : silent) {
      if (Peer* p = Find(a)) p->Note("silent for 30 s, dropped");
      Drop(a);
    }
    // A join the backend announced whose client never linked (its game failed to connect): forgotten after 5 minutes.
    if (std::chrono::duration<double>(now - pruned_at).count() > 10) {
      pruned_at = now;
      for (auto it = players.begin(); it != players.end();) {
        if (std::chrono::duration<double>(now - it->second.expected_at).count() > 300) it = players.erase(it);
        else ++it;
      }
    }
  }
};

void Peer::Note(const std::string& text) const { host->Note(FormatAddress(addr) + " " + text); }
uint32_t Peer::PeerHostPid() const { return host->pid; }

Bytes Peer::Datagram(const std::vector<std::pair<int, Bytes>>& subs) const {
  Bytes heads, bodies;
  for (const auto& [port, d] : subs) {
    Put16(heads, uint32_t(d.size() << 4 | uint32_t(port)));
    bodies += d;
  }
  const Bytes body = heads + bodies;
  return U16(uint32_t(body.size())) + body;
}

void Peer::SendSubs(std::vector<std::pair<int, Bytes>> subs) {
  if (!client_bound)
    subs.insert(subs.begin(), {kControl, Bytes(1, '\0') + U32(host->ident) + Bytes(1, char(peer_bound ? 1 : 0))});
  const Bytes d = Datagram(subs);
  sendto(host->sock, d.data(), int(d.size()), 0, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr));
}

void Peer::Receive(const Bytes& data) {
  if (data.size() < 4) return;  // (not heard: a datagram too short to be a link's keeps no peer alive)
  last_heard = Clock::now();
  std::vector<std::pair<size_t, int>> heads;  // (length, port index)
  size_t at = 2, total = 0;
  while (at + 2 <= data.size()) {
    const uint32_t h = Get16(data, at);
    heads.push_back({h >> 4, int(h & 15)});
    total += h >> 4;
    at += 2;
    if (at + total >= data.size()) break;
  }
  for (const auto& [n, port] : heads) {
    const Bytes sub = at < data.size() ? data.substr(at, n) : Bytes();
    at += n;
    if (port == kControl && sub.size() >= 6) {
      if (!peer_bound) {
        peer_bound = true;
        Note(fmt::format("tunnel: client id {:08X}", Get32(sub, 1)));
      }
      if (sub[5] && !client_bound) {
        client_bound = true;
        Note("tunnel bound both ways");
      }
    } else if (port == kLinkPort && sub.size() >= 8) {
      Link(sub);
      if (rejoin || left) return;
    }
    // port 0: voice chat (COd connect, PNG ping, DSC): no voice server here
  }
}

void Peer::Link(const Bytes& sub) {
  const uint32_t seq_word = Get32(sub, 0), ack = Get32(sub, 4);
  const uint32_t seq = seq_word & 0x0FFFFFFF;
  Bytes body = sub.substr(8);
  // The seq's top nibble counts older payloads appended for redundancy, each followed by its size byte (the payload
  // for seq - k at index k).
  std::vector<Bytes> parts;
  for (uint32_t i = 0; i < (seq_word >> 28); ++i) {
    if (body.empty()) break;
    const size_t n = uint8_t(body.back());
    const size_t start = n + 1 > body.size() ? 0 : body.size() - 1 - n;
    parts.insert(parts.begin(), body.substr(start, body.size() - 1 - start));
    body.resize(start);
  }
  parts.insert(parts.begin(), body);
  if (seq == kInit) {
    if (connected && ack != connident) {
      // A new link from a client we had: the old session's sequence numbers and its socket to the server are stale
      // (TekRantGaming could not rejoin after leaving a game: every INIT was answered, every packet after it dropped).
      rejoin = true;
      return;
    }
    connident = ack;
    Note(fmt::format("link INIT {:08X}", ack));
    SendSubs({{kLinkPort, U32(kConn) + U32(connident)}});
    if (!connected) {
      connected = true;
      SendReliable(Bytes(), 0, true);  // the host's first data packet: a sync (cap1)
    }
    return;
  }
  if (seq == kConn) {
    connected = true;
    return;
  }
  if (seq >= kData) {
    DropAcked(ack);
    bool got = false;
    for (size_t k = parts.size(); k-- > 0;) {
      if (seq - uint32_t(k) == peer_ack + 1 && !parts[k].empty()) {
        ++peer_ack;
        got = true;
        Payload(parts[k]);
      }
    }
    if (got) SendAck();
  } else if (seq >= kUnrel) {
    DropAcked(ack);
    if (!parts[0].empty()) Payload(parts[0]);
  }
}

void Peer::Payload(const Bytes& p) {
  uint8_t kind = uint8_t(p.back());
  Bytes data = p.substr(0, p.size() - 1);
  if (kind & kSyncFlag) data = data.size() > 10 ? data.substr(0, data.size() - 10) : Bytes();
  kind &= 0x3F;
  if (data.empty()) return;
  const uint8_t flag = uint8_t(data[0]);
  const Bytes body = data.substr(1);
  if (kind == kStream && flag == 1) Message(body);
  else if (kind == kDatagram) ToServer(body);
  else Note(fmt::format("game link kind {} flag {}: {}", kind, flag, Hex(body)));
}

void Peer::Welcome(Player p) {
  player = std::move(p);
  Note(fmt::format("hello from {} (PID {})", player->name, player->pid));
  SendRoster();
}

void Peer::Message(const Bytes& m) {
  if (m.empty()) return;
  const int t = int(uint8_t(m[0])) - 0x80;
  if (t == 0) {  // hello: u16 version, the ticket as text
    if (m.size() < 7) return;
    const size_t n = size_t(Get32(m, 3) - 0x80000000u);
    const std::string ticket = m.substr(7, std::min(n, m.size() - 7));
    auto it = host->players.find(ticket);
    if (it == host->players.end()) {
      Note("hello with a ticket not yet announced, held: " + ticket);
      held_ticket = ticket;
      return;
    }
    Player p = it->second;
    host->players.erase(it);
    Welcome(p);
  } else if (t == 4) {  // roster ack
    Note("roster ack");
    if (player) SendJoin();
  } else if (t == 1) {  // the player leaves the game
    Note("left the game");
    left = true;  // dropped by Host::Datagram once this datagram is read
  } else {
    Note(fmt::format("GameManager message {}: {}", t, Hex(m)));
  }
}

void Peer::SendRoster() {
  const Bytes host_blob = PlayerBlob(host->pid, 0, host->name, host->xuid, XnAddr(ntohl(host->public_addr.sin_addr.s_addr)),
                                     6001, 0xB86);
  const Bytes game = I8(2) + I16(0x14) + Text(host->name) + I16(0) + I8(1) + I8(1) + I8(1) + Bytes(2, '\0') +
                     Bytes("\0\0\x01\0", 4) + I8(0) + Bytes(1, '\x01') + Bytes("\x00\x10\x01\x00\x00\x00", 6) +
                     Bytes(8, '\0') + U16(2) + Bytes(1, '\x01') + host_blob;
  Gm(game);
  Gm(I8(3) + JoinerBlob(0xD83));
  state = State::kRoster;
}

void Peer::ToServer(const Bytes& body) {
  if (!player) return;  // no ticket shown yet (no hello taken): nothing of its goes to the server
  if (server == kNoSocket) {
    // At most 64 sockets to the game server (a match holds up to 64 players): each peer opened one, and past
    // FD_SETSIZE a socket was never read (Windows) or written past the fd_set (Linux).
    size_t open = 0;
    for (const auto& q : host->peers) open += q->server != kNoSocket;
    if (open >= 64) {
      Note("too many sockets to the game server: not taken");
      return;
    }
    sockaddr_in local = host->game_server;
    local.sin_port = 0;  // its own port on the game server's loopback address
    server = UdpSocket(local);
    if (server == kNoSocket) {
      Note("no socket to the game server");
      return;
    }
#if !defined(_WIN32)
    if (server >= FD_SETSIZE) {  // a descriptor select cannot watch: never handed to FD_SET
      CloseSocket(server);
      server = kNoSocket;
      Note("no socket to the game server (descriptor past what select takes)");
      return;
    }
#endif
  }
  const Bytes d = U16(uint32_t(body.size())) + body;  // its game socket takes VDP datagrams (u16 length first)
  sendto(server, d.data(), int(d.size()), 0, reinterpret_cast<const sockaddr*>(&host->game_server),
         sizeof(host->game_server));
}

// ---- the backend's link (one JSON object per line) and the state file for the game that started this server

struct Link {
  Socket s = kNoSocket;
  std::string in;
  bool Send(const std::string& line) {
    const std::string out = line + "\n";
    size_t at = 0;
    while (at < out.size()) {
      const int n = send(s, out.data() + at, int(out.size() - at), 0);
      if (n <= 0) return false;
      at += size_t(n);
    }
    return true;
  }
  // The next whole line, waiting up to `ms`; false when the link closed or nothing came.
  bool ReadLine(std::string& line, int ms) {
    const auto until = Clock::now() + std::chrono::milliseconds(ms);
    for (;;) {
      const size_t nl = in.find('\n');
      if (nl != std::string::npos) {
        line = in.substr(0, nl);
        in.erase(0, nl + 1);
        return true;
      }
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - Clock::now()).count();
      if (left <= 0) return false;
      fd_set read;
      FD_ZERO(&read);
      FD_SET(s, &read);
      timeval tv{decltype(timeval::tv_sec)(left / 1000), decltype(timeval::tv_usec)((left % 1000) * 1000)};
      if (select(int(s) + 1, &read, nullptr, nullptr, &tv) <= 0) return false;
      if (!Fill()) return false;
    }
  }
  bool Fill() {
    char buffer[4096];
    const int n = recv(s, buffer, sizeof(buffer), 0);
    if (n <= 0) return false;
    in.append(buffer, size_t(n));
    return in.size() < (1 << 20);
  }
};

Socket Connect(const std::string& target) {
  const size_t colon = target.rfind(':');
  if (colon == std::string::npos) return kNoSocket;
  addrinfo hints{}, *found = nullptr;
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  if (getaddrinfo(target.substr(0, colon).c_str(), target.substr(colon + 1).c_str(), &hints, &found) || !found)
    return kNoSocket;
  Socket s = socket(found->ai_family, found->ai_socktype, found->ai_protocol);
  if (s != kNoSocket && connect(s, found->ai_addr, int(found->ai_addrlen)) != 0) {
    CloseSocket(s);
    s = kNoSocket;
  }
  freeaddrinfo(found);
  return s;
}

struct Status {
  std::string state = "starting", gid, address, why, map;
  std::string reachable = "null";  // true, false, or null (not known yet, or a server on the backend's own machine)
  bool listed = false;
  int players = 0;
  std::string round_time;  // ours: Reborn Operations' round that is played now, for the screen of the host's own join
  std::string trouble;     // ours: why no map can be made (GmHostNoMap)
};

std::string StatusText(const Status& st) {
  return fmt::format(
      "{{\"state\": {}, \"gid\": {}, \"listed\": {}, \"address\": {}, \"reachable\": {}, \"players\": {}, \"map\": {}, "
      "\"why\": {}, \"trouble\": {}, \"round_time\": {}, \"at\": {}}}",
      JsonQuote(st.state), JsonQuote(st.gid), st.listed ? "true" : "false", JsonQuote(st.address), st.reachable,
      st.players, JsonQuote(st.map), JsonQuote(st.why), JsonQuote(st.trouble), JsonQuote(st.round_time),
      std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}
void WriteStatus(const Status& st) {
  const std::string path = REXCVAR_GET(bf_gm_status_file);
  if (path.empty()) return;
  HostFiles::Get().Write(path, StatusText(st));
}

#if defined(_WIN32)
// The router's port for this match (UPnP, Windows' own NAT traversal object, as the server package's
// start_servers.ps1): asked once at the start, on its own thread (the router's discovery takes seconds).
void OpenRouterPort(uint16_t port, std::string local_ip) {
  std::thread([port, local_ip] {
    static const GUID kClsidUPnPNAT = {0xAE1E00AA, 0x3FD5, 0x403C, {0x8A, 0x27, 0x2B, 0xBD, 0xC3, 0x0C, 0xD0, 0xE1}};
    static const GUID kIidIUPnPNAT = {0xB171C812, 0xCC76, 0x485A, {0x94, 0xD8, 0xB6, 0xB3, 0xA2, 0x79, 0x4E, 0x99}};
    const HRESULT init = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IUPnPNAT* nat = nullptr;
    IStaticPortMappingCollection* mappings = nullptr;
    std::string result = "no UPnP router answered";
    if (SUCCEEDED(CoCreateInstance(kClsidUPnPNAT, nullptr, CLSCTX_ALL, kIidIUPnPNAT, reinterpret_cast<void**>(&nat))) &&
        nat && SUCCEEDED(nat->get_StaticPortMappingCollection(&mappings)) && mappings) {
      const std::wstring client(local_ip.begin(), local_ip.end());
      BSTR protocol = SysAllocString(L"UDP"), internal = SysAllocString(client.c_str()),
           description = SysAllocString(L"Battlefield 1943 Reborn private match");
      IStaticPortMapping* mapping = nullptr;
      const HRESULT hr = mappings->Add(port, protocol, port, internal, VARIANT_TRUE, description, &mapping);
      result = SUCCEEDED(hr) ? fmt::format("UDP {} forwarded to {}", port, local_ip)
                             : fmt::format("the router refused UDP {} (0x{:08X})", port, uint32_t(hr));
      if (mapping) mapping->Release();
      SysFreeString(protocol), SysFreeString(internal), SysFreeString(description);
      mappings->Release();
    }
    if (nat) nat->Release();
    if (SUCCEEDED(init)) CoUninitialize();
    REXLOG_INFO("BF GM host: router port (UPnP): {}", result);
  }).detach();
}

// The address this PC uses toward `to` (its LAN address behind a router): what UPnP forwards the port to.
std::string LocalAddressToward(const std::string& target) {
  sockaddr_in to{};
  if (!ParseAddress(target, to)) {
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = AF_INET;
    const size_t colon = target.rfind(':');
    if (getaddrinfo(target.substr(0, colon).c_str(), nullptr, &hints, &found) || !found) return {};
    to = *reinterpret_cast<sockaddr_in*>(found->ai_addr);
    to.sin_port = htons(18250);
    freeaddrinfo(found);
  }
  Socket s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == kNoSocket) return {};
  std::string out;
  sockaddr_in me{};
  int size = sizeof(me);
  if (connect(s, reinterpret_cast<const sockaddr*>(&to), sizeof(to)) == 0 &&
      getsockname(s, reinterpret_cast<sockaddr*>(&me), &size) == 0) {
    char ip[32] = {};
    inet_ntop(AF_INET, &me.sin_addr, ip, sizeof(ip));
    out = ip;
  }
  CloseSocket(s);
  return out;
}

// bf_gm_parent_pid: this server ends with the player's game that started it (a match nobody hosts any more).
void WatchParent(uint32_t pid) {
  HANDLE parent = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!parent) {
    REXLOG_WARN("BF GM host: the game that started this server (PID {}) is not running: the server ends", pid);
    TerminateProcess(GetCurrentProcess(), 0);
    return;
  }
  std::thread([parent, pid] {
    // Ours: a game one of whose threads the graphics driver never lets go does not signal its end, but it has an exit code.
    DWORD code = STILL_ACTIVE;
    while (WaitForSingleObject(parent, 500) == WAIT_TIMEOUT && (!GetExitCodeProcess(parent, &code) || code == STILL_ACTIVE)) {
    }
    REXLOG_INFO("BF GM host: the game that started this server (PID {}) ended: the server ends", pid);
    bf1943::careers::Flush();
    bf::reborn::tick_files::finish_all();  // what the tick handed over
    TerminateProcess(GetCurrentProcess(), 0);
  }).detach();
}
#else
// Linux: the game starts its server as its own child (private_match.cpp), so the game's end shows as a new parent.
void WatchParent(uint32_t pid) {
  if (getppid() != pid_t(pid)) {
    REXLOG_WARN("BF GM host: the game that started this server (PID {}) is not running: the server ends", pid);
    _exit(0);
  }
  std::thread([pid] {
    while (getppid() == pid_t(pid)) std::this_thread::sleep_for(std::chrono::milliseconds(500));
    REXLOG_INFO("BF GM host: the game that started this server (PID {}) ended: the server ends", pid);
    bf1943::careers::Flush();
    bf::reborn::tick_files::finish_all();  // what the tick handed over
    _exit(0);
  }).detach();
}
#endif

// One registration with the backend, then the match until the backend's link ends (then registered again, as
// gmhost.py's serve()).
void Serve() {
  const std::string backend = REXCVAR_GET(bf_gm_backend);
  Host host;
  if (!ParseAddress(REXCVAR_GET(bf_gm_listen), host.listen)) {
    REXLOG_ERROR("BF GM host: bf_gm_listen {} is not an address", REXCVAR_GET(bf_gm_listen));
    return;
  }
  host.public_addr = host.listen;
  host.name = REXCVAR_GET(bf_gm_name);
  HostFiles::Get().Watch(REXCVAR_GET(user_data_root));
#if defined(_WIN32)
  // Every packet of every player goes through this thread, and it needs a few microseconds for one: it comes before
  // the work of a full PC.
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#endif
  // The dedicated server's game socket: its own loopback address (BF_LOOPBACK_ADDR, private_match.cpp), port 1003.
  {
    const char* v = std::getenv("BF_LOOPBACK_ADDR");
    ParseAddress(std::string(v && *v ? v : "127.0.0.1") + ":1003", host.game_server);
    // Linux: the server's own bind to 1003 got the moved port (private_match.h kHostPortShift: 31003), so its players'
    // datagrams go there; macOS: 127.0.0.1 and its address's block of ports. Windows: the same port.
    host.game_server.sin_port = bf1943::HostSendPort(host.game_server.sin_addr.s_addr, host.game_server.sin_port);
    host.game_server.sin_addr.s_addr = bf1943::HostSendAddress(host.game_server.sin_addr.s_addr);
  }
  Status st;
  st.listed = REXCVAR_GET(bf_gm_listed);
  bool upnp_asked = false;
  for (;;) {
    Link link;
    link.s = Connect(backend);
    if (link.s == kNoSocket) {
      st.state = "no backend", st.why = backend;
      WriteStatus(st);
      REXLOG_WARN("BF GM host: backend {} not reachable, retrying", backend);
      std::this_thread::sleep_for(std::chrono::seconds(5));
      continue;
    }
    // Listening before the backend is told: its reachability probe comes at once.
    host.sock = UdpSocket(host.listen);
    if (host.sock == kNoSocket) {
      st.state = "port in use", st.why = REXCVAR_GET(bf_gm_listen);
      WriteStatus(st);
      REXLOG_ERROR("BF GM host: cannot listen on {} (another server there?)", REXCVAR_GET(bf_gm_listen));
      CloseSocket(link.s);
      std::this_thread::sleep_for(std::chrono::seconds(5));
      continue;
    }
#if defined(_WIN32)
    // A host on a loopback address (tests) has nothing for a router to forward.
    if (REXCVAR_GET(bf_gm_upnp) && !upnp_asked && (ntohl(host.listen.sin_addr.s_addr) >> 24) != 127) {
      upnp_asked = true;
      const std::string local = LocalAddressToward(backend);
      if (!local.empty()) OpenRouterPort(ntohs(host.listen.sin_port), local);
    }
#endif
    std::vector<std::string> titles = bf1943::RotationTitles();
    std::string current = bf1943::CurrentMapTitle();
    if (current.empty()) current = titles.empty() ? "Wake Island" : titles[0];
    std::string maps;
    for (const auto& t : titles) maps += (maps.empty() ? "" : ", ") + JsonQuote(t);
    // "mode": every server plays the game's own movement and aiming since v0.4.0 (Modern was retired); the field
    // stays for the players still on an older version, whose browsers list servers by it. "version": this server's.
    std::string reg = fmt::format(
        "{{\"op\": \"register\", \"name\": {}, \"port\": {}, \"map\": {}, \"max_players\": {}, \"mode\": \"classic\", "
        "\"version\": {}, \"region\": {}, \"tick\": {}, \"description\": {}, \"maps\": [{}], \"listed\": {}",
        JsonQuote(host.name), ntohs(host.public_addr.sin_port), JsonQuote(current), REXCVAR_GET(bf_gm_max_players),
        JsonQuote(bf1943::BfVersion()), JsonQuote(REXCVAR_GET(bf_gm_region).substr(0, 16)), bf1943::TickRate(),
        JsonQuote((REXCVAR_GET(bf_gm_password).empty() ? "" : std::string(bf1943::kLockedTag) + " ") +
                  REXCVAR_GET(bf_gm_description).substr(0, 180)),
        maps, st.listed ? "true" : "false");
    // Night Ops or Daybreak (bf_world_event; plasma.py's Registry "night", "daybreak"): the browser's TYPE.
    if (const int event = REXCVAR_GET(bf_world_event); event == 1) reg += ", \"night\": true";
    else if (event == 2) reg += ", \"daybreak\": true";
    // Reborn Operations (0.4.8.9, as gmhost.py registers it): one kind in the list; night and daybreak say the round
    // now running (a game from before still sets the look from them).
    else if (event == 3) {
      host.WorldAdvance();
      std::string times;
      for (const auto& t : host.world.times) times += (times.empty() ? "" : ", ") + JsonQuote(t);
      reg += fmt::format(", \"event\": \"reborn_ops\", \"times\": [{}], \"night\": {}, \"daybreak\": {}", times,
                         host.world.event == 1 ? "true" : "false", host.world.event == 2 ? "true" : "false");
    }
    // A customised world (1 Dec 2026, plasma.py world_is_custom): day and night or the weather system on, listed as
    // Reborn Operations, never as Classic. A status says so too once an admin's change has made it one.
    else if (host.CustomWorld()) reg += ", \"custom_world\": true";
    if (const std::string mode = RoundMode(); !mode.empty()) reg += ", \"match_mode\": " + JsonQuote(mode);  // ours
    if (const std::string needs = GameNeeds(); !needs.empty()) {  // ours: an older game does not know the map or its mode
      reg += ", \"needs_version\": " + JsonQuote(needs);
      REXLOG_INFO("BF GM host: this match is for games from version {} on", needs);
    }
    bf1943::careers::WorldIs(host.OriginalMatch());
    reg += host.OriginalMatch() ? ", \"original_match\": true" : ", \"original_match\": false";
    // A host on one address of its own (tests) says where; one on every address is found by the backend.
    if (host.listen.sin_addr.s_addr != htonl(INADDR_ANY)) {
      char ip[32] = {};
      inet_ntop(AF_INET, &host.public_addr.sin_addr, ip, sizeof(ip));
      reg += fmt::format(", \"address\": [\"{}\", {}]", ip, ntohs(host.public_addr.sin_port));
    }
    reg += "}";
    std::string reply;
    if (!link.Send(reg) || !link.ReadLine(reply, 15000)) {
      REXLOG_WARN("BF GM host: the backend did not answer the registration, retrying");
      CloseSocket(host.sock), CloseSocket(link.s);
      std::this_thread::sleep_for(std::chrono::seconds(5));
      continue;
    }
    if (JsonField(reply, "op") == "refused") {
      st.state = "refused", st.why = JsonField(reply, "why");
      WriteStatus(st);
      REXLOG_WARN("BF GM host: the backend refused the server: {}", st.why);
      CloseSocket(host.sock), CloseSocket(link.s);
      std::this_thread::sleep_for(std::chrono::seconds(30));
      continue;
    }
    host.user_id = uint32_t(std::strtoul(JsonField(reply, "uid").c_str(), nullptr, 10));
    host.pid = uint32_t(std::strtoul(JsonField(reply, "pid").c_str(), nullptr, 10));
    host.ident = TunnelIdent(host.user_id);
    host.xuid = 0x0009000000000000ull + host.user_id;
    st.state = "registered", st.gid = JsonField(reply, "gid"), st.address = JsonField(reply, "address");
    st.listed = JsonField(reply, "listed") != "false", st.reachable = "null", st.why.clear(), st.map = current, st.round_time = host.DealtTime();
    WriteStatus(st);
    host.Note(fmt::format("listening on {} for game server {}; registered with the backend as game {}{}",
                          FormatAddress(host.listen), FormatAddress(host.game_server), st.gid,
                          st.listed ? "" : " (not listed: Direct connect only)"));

    auto beat_at = Clock::now(), tick_at = Clock::now(), career_at = Clock::now();
    const bool own_careers = bf1943::careers::OwnLink();
    if (!own_careers) bf1943::careers::LinkIsNew();
    bool alive = true;
    std::vector<char> buffer(65536);  // a datagram of any size, as gmhost.py reads them
    while (alive) {
      fd_set read;
      FD_ZERO(&read);
      FD_SET(link.s, &read);
      FD_SET(host.sock, &read);
      Socket top = std::max(link.s, host.sock);
      for (const auto& p : host.peers) {
        if (p->server == kNoSocket) continue;
        FD_SET(p->server, &read);
        top = std::max(top, p->server);
      }
      timeval tv{0, 50000};
      // A turn of this loop takes far less than a millisecond. One that takes long holds every packet of every player:
      // the log says which part of it did.
      auto since = Clock::now();
      const auto held = [&since](const char* what) {
        const auto at = Clock::now();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(at - since).count();
        if (ms > 350) REXLOG_WARN("BF GM host: no packet passed for {} ms: {}", ms, what);
        since = at;
      };
      const int ready = select(int(top) + 1, &read, nullptr, nullptr, &tv);
      held("this thread waited for its turn");
      if (ready > 0 && FD_ISSET(host.sock, &read)) {
        for (int i = 0; i < 256; ++i) {  // everything queued, not one datagram a wake
          sockaddr_in from{};
          socklen_t size = sizeof(from);
          const int n = recvfrom(host.sock, buffer.data(), int(buffer.size()), 0, reinterpret_cast<sockaddr*>(&from),
                                 &size);
          if (n <= 0) break;
          host.Datagram(Bytes(buffer.data(), size_t(n)), from);
        }
      }
      if (ready > 0) {
        for (size_t i = 0; i < host.peers.size(); ++i) {
          Peer* p = host.peers[i].get();
          if (p->server == kNoSocket || !FD_ISSET(p->server, &read)) continue;
          for (int k = 0; k < 256; ++k) {
            const int n = recv(p->server, buffer.data(), int(buffer.size()), 0);
            if (n < 2) break;
            const size_t length = Get16(Bytes(buffer.data(), 2), 0);
            p->FromServer(Bytes(buffer.data() + 2, std::min(length, size_t(n) - 2)));
          }
        }
      }
      held("the packets themselves");
      if (ready > 0 && FD_ISSET(link.s, &read)) {
        if (!link.Fill()) {
          host.Note("backend link lost");
          alive = false;
        }
        std::string line;
        while (alive && link.ReadLine(line, 0)) {
          const std::string op = JsonField(line, "op");
          if (op == "reachable") {
            // null: it answers, but it runs on the backend's own machine, so whether players outside reach it is
            // not known (the backend's probe skips the machine's firewall)
            const std::string ok = JsonField(line, "ok");
            st.reachable = ok == "true" ? "true" : ok == "false" ? "false" : "null";
            WriteStatus(st);
            host.Note(fmt::format("backend: {} at {}",
                                  ok == "true"    ? "players can reach this server"
                                  : ok == "false" ? "players cannot reach this server"
                                                  : "this server answers on the backend's own machine",
                                  JsonField(line, "address")));
          } else if (op == "join" && !host.LetIn(JsonField(line, "name"))) {
            host.Note(fmt::format("backend: {} joins, but showed no password: not let in", JsonField(line, "name")));
          } else if (op == "join") {
            host.Expect(JsonField(line, "ticket"), uint32_t(std::strtoul(JsonField(line, "pid").c_str(), nullptr, 10)),
                        JsonField(line, "name"), std::strtoull(JsonField(line, "xuid").c_str(), nullptr, 10),
                        JsonField(line, "xnaddr"));
            host.Note(fmt::format("backend: {} joins (PID {})", JsonField(line, "name"), JsonField(line, "pid")));
          } else if (op.starts_with("career")) {
            bf1943::careers::HostLine(line);
          }
        }
      }
      held("the backend's messages");
      const auto now = Clock::now();
      if (now - tick_at >= std::chrono::milliseconds(100)) {
        tick_at = now;
        host.Tick();
        // Ours: the first round's time and map as soon as they are dealt, not at the next beat: the host's own join shows them.
        if (const std::string time = host.DealtTime(); time != st.round_time) {
          if (st.round_time.empty() && !host.world.round_map.empty()) st.map = host.world.round_map;
          st.round_time = time;
          WriteStatus(st);
        }
      }
      host.ChristmasMusic();  // ours
      held("the chat, the squads and the world");
      if (alive && now - beat_at >= std::chrono::seconds(5)) {
        beat_at = now;
        // The map now running (server_rotation.cpp) and the next of the rotation.
        current = bf1943::CurrentMapTitle();
        if (current.empty()) current = st.map;
        if (current != st.map) host.Note("map now " + current);
        st.map = current;
        titles = bf1943::RotationTitles();
        const auto it = std::find(titles.begin(), titles.end(), current);
        std::string upcoming = it == titles.end() ? "" : titles[size_t((it - titles.begin() + 1)) % titles.size()];
        if (bf1943::RotationHasRush()) upcoming = bf1943::RotationNextTitle();  // ours: a map can come twice in a row there
        std::string names;
        for (const auto& n : host.PlayerNames()) names += (names.empty() ? "" : ", ") + JsonQuote(n);
        st.players = host.PlayerCount();
        // Reborn Operations: the round now running and the next, as the server's rotation dealt them.
        std::string reborn;
        if (host.world.reborn) {
          host.WorldAdvance();
          st.round_time = host.DealtTime();
          if (!host.world.next_map.empty()) upcoming = host.world.next_map;
          reborn = fmt::format(", \"night\": {}, \"daybreak\": {}, \"round_time\": {}, \"next_time\": {}",
                               host.world.event == 1 ? "true" : "false", host.world.event == 2 ? "true" : "false",
                               JsonQuote(host.RoundTime()), JsonQuote(host.world.next_time));
        }
        const std::string mode = RoundMode();  // ours
        if (!link.Send(fmt::format("{{\"op\": \"status\", \"players\": {}, \"bots\": {}, \"map\": {}, \"next_map\": {}, "
                                   "\"names\": [{}]{}{}}}",
                                   st.players, bf1943::BotsPlaying(), JsonQuote(current), JsonQuote(upcoming), names,
                                   std::string(host.CustomWorld() ? ", \"custom_world\": true" : "") +
                                       (mode.empty() ? std::string() : ", \"match_mode\": " + JsonQuote(mode)) +  // ours
                                       (host.OriginalMatch() ? "" : ", \"original_match\": false"),
                                   reborn))) {
          host.Note("backend link lost (status)");
          alive = false;
        }
        WriteStatus(st);
        bf1943::careers::WorldIs(host.OriginalMatch());
      }
      // The players' careers (careers.cpp): what they earned since the last message.
      if (alive && now - career_at >= std::chrono::seconds(1)) {
        career_at = now;
        if (const std::string m = own_careers ? std::string() : bf1943::careers::NextMessage(); !m.empty() && !link.Send(m)) {
          host.Note("backend link lost (careers)");
          alive = false;
        }
      }
      held("the status for the backend");
    }
    host.DropAll();
    host.players.clear();
    CloseSocket(host.sock), CloseSocket(link.s);
    host.sock = kNoSocket;
    st.state = "reconnecting";
    WriteStatus(st);
    std::this_thread::sleep_for(std::chrono::seconds(2));
  }
}
}  // namespace

namespace bf1943 {
bool StartLanBackend();  // lan_backend.cpp: a LAN match's own backend (bf_lan_backend), before this host registers
// From the dedicated server's tick (server_rotation.cpp): our GameManager host starts once the server runs its level,
// when bf_gm_backend is set.
void GmHostStart() {
  static std::once_flag once;
  std::call_once(once, [] {
    if (!REXCVAR_GET(server) || REXCVAR_GET(bf_gm_backend).empty()) return;
#if defined(_WIN32)
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    if (const int parent = REXCVAR_GET(bf_gm_parent_pid); parent > 0) WatchParent(uint32_t(parent));
    REXLOG_INFO("BF GM host: starting (backend {}, players reach {}, {})", REXCVAR_GET(bf_gm_backend),
                REXCVAR_GET(bf_gm_listen), REXCVAR_GET(bf_gm_listed) ? "listed" : "not listed");
    // A LAN match whose own backend could not start must not go on: it would register with, and its players sign in
    // to, whatever else holds those ports on this PC (on the Hetzner box, the live official backend: 25 Nov 2026).
    if (!StartLanBackend()) {
      REXLOG_ERROR("BF GM host: not started: this LAN match's own backend could not start");
      // Said to the host's game (private_match.cpp status.json): its Custom Match page shows why at once. Without it
      // the page waited on "Loading the map" with no word until its 150 s limit (15 Dec 2026, a test's LAN match
      // started while another held TCP 18241).
      Status st;
      st.state = "no backend", st.why = "the LAN match's own backend: a port is taken";
      WriteStatus(st);
      return;
    }
    std::thread(Serve).detach();
  });
}

// Ours: a server that ends, for this PC can make none of its maps (server_rotation.cpp). Here and now, not by the thread of the small files.
void GmHostNoMap(const std::string& why, const std::string& trouble) {
  Status st;
  st.state = "no map", st.why = why, st.trouble = trouble;
  if (const std::string path = REXCVAR_GET(bf_gm_status_file); !path.empty()) HostFiles::WriteNow(path, StatusText(st));
}

// A bot's chat line (bots.cpp), sent to those it is for by the host's thread at its next tick: channel 0 all, 1 the
// team, 2 the squad, as a player's.
void GmHostChat(const std::string& name, int team, int squad, int channel, const std::string& text) {
  if (text.empty() || channel < 0 || channel > 2) return;
  std::lock_guard lock(g_bot_lines_mutex);
  if (g_bot_lines.size() < 64) g_bot_lines.push_back({name, text.substr(0, kChatMax), team, squad, channel});
}
}  // namespace bf1943
