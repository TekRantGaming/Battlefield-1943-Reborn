// The match's world followed by this game, and the admin's panel (14 Nov 2026: "cloud coverage, rate, weather
// percentage, day/night adjustment and time scale settings and sliders for servers and in the create match menu ...
// in-game admin controls for whoever creates a custom match ... giving player IDs admin panel access in-game").
//
// The match's host keeps the world (gm_host.cpp's World in a match a player's game hosts, server/gmhost.py's in the
// server package). This game asks the host for it every two seconds on a UDP socket of its own to the host's port
// (the port players already reach), and hands the answer to the renderer (native_x_renderer::SetWorldState), which
// then draws the host's hour, clouds and weather instead of the player's own sky settings. A host that keeps none
// does not answer: the player's own settings stay.
//
//   ask     "BF43WRLD", version 1, flags (1: a change follows), the player's name and a key (a length byte and text
//           each); for a change: day and night (a byte), then floats: hour, a day's minutes, cloud cover, cloud
//           rate, weather, distance fog, ground fog, wind, and (15 Nov 2026) the cloud base's height in metres
//   answer  "BF43WRLR", version, flags (1 day and night, 2 the asker is an admin), the same eight floats as they are
//           now, the clouds' two clocks as doubles (drift seconds, forming), and the cloud base's height (a float)
// 19 Nov 2026, last in both: the dynamic storm (a byte, 1 on), and in the answer then the match's rules: tickets (16 bits,
// 0 the level's own), the time limit in minutes (16 bits, 0 none) and the round's seconds left (a float, -1 none).
// The cloud height came later and stands last in both: a host from before it sends and reads none (450 m then).
// D224 (20 Nov 2026), last in both: the storm's type, a byte (0 a thunderstorm, 1 a hurricane); none: a thunderstorm.
// Night Ops' admin (24 Nov 2026): a change ends with a u16 of the settings the admin moved (world_sync.h Touched); an
// ask with flag 8 is "Back to Night Ops"; the answer's flags add 4 (a Night Ops server) and 8 (an admin's settings hold
// some of its schedule for the rest of the round). Hosts and games from before read none of them.
// Big endian; the weather's fields are encoded by WeatherSphere's port/weather_state_codec.cpp. An admin is
// the game that shows the host's key (the game that started a private match has it), or a
// joined player whose ID is in the host's list (bf_world_admins; a dedicated server's --admins).
//
// The panel (F9, for an admin only): the same settings as sliders, sent as they are changed.
//
// Players' pings (20 Nov 2026, the scoreboards' ping, world_sync.h OwnPing and PingOf): every second this game sends
// "BF43PING", "PNG1" and a u32 count on the same socket; every host answers BF43PONG with the same bytes at once (the
// server browser's ping), and the time it took is a sample. The ping is the median of the last five. An ask without a
// change sets flag 4 and puts the ping after the key (u16 ms, 0xFFFF unknown): an older host reads neither. A host
// that keeps them answers such an ask with a second datagram, "BF43PNGL": version, a count, then for each player a
// u16 ms (0xFFFF not known) and a name (a length byte and text). Version 2 lists every joined player, so a scoreboard
// row not on it is a bot (IsBot; bots wear no tag since 20 Nov 2026). Only an ask with flag 4 gets it, so an older game
// (its 128 byte buffer) never sees one.

#include <bf/reborn/rush_menu.h>  // ours: the next map in the player's language

#include "lang.h"
#include "world_sync.h"
#include "xmas_boss_client.h"
#include "xmas_coral_client.h"
#include "xmas_presents_client.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <random>  // ours
#include <string>
#include <thread>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>
#include <native_x_renderer/native_x_renderer.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ui/imgui_dialog.h>

#include "comms.h"
#include "diagnostics.h"
#include "free_cam.h"
#include "port/celestial.h"
#include "launcher_kit.h"

REXCVAR_DECLARE(double, native_x_renderer_haze);  // NativeXRenderer renderer.cpp (D444: the Haze row)
REXCVAR_DECLARE(bool, bf_weather_categories);  // gm_host.cpp: the weather by category and preset (13 Dec 2026)

namespace bf1943 {
const std::string& PlayerName();  // live_layers.cpp: the name played under online
uint32_t OnlinePlayerId();        // live_layers.cpp: the player's ID as a match's host sees it
bool InMatch();                   // auto_join.cpp
bool LauncherShowing();           // game_menu.cpp
void StartWeatherAudio();         // weather_audio.cpp
std::string LoadedLevelFolder();   // shader_prep.cpp
std::string LevelFilesFolder(const std::string& folder);  // level_variants.cpp
void LoadStormPatterns();         // storm_patterns.cpp (D228)
void SkinMatchSample(bool night_ops, int time_limit, float time_left);  // fov.cpp
double NextLevelLoads();  // ours, auto_join.cpp: the server's next level loads, for so many seconds; or -1
}  // namespace bf1943

namespace bf1943::world {
double Now() {
  static const auto start = std::chrono::steady_clock::now();
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

namespace {

#if defined(_WIN32)
using Socket = SOCKET;
constexpr Socket kNoSocket = INVALID_SOCKET;
void CloseSocket(Socket s) { closesocket(s); }
#else
using Socket = int;
constexpr Socket kNoSocket = -1;
void CloseSocket(Socket s) { close(s); }
#endif

std::mutex g_mutex;
std::string g_joined, g_key;
Status g_status;
bool g_have_request = false;
Settings g_request;
unsigned g_request_touched = 0;  // every setting moved since the last change went out (sent three times)
::weathersphere::Climate g_request_climate;  // the preset, temperature and dust with it (bf_weather_categories)
bool g_request_has_climate = false;
int g_request_sends = 0;
int g_skip_sends = 0;       // ours: "Skip to the next map", asked three times under one number
uint32_t g_skip_id = 0;
MapSkip g_skip;             // ours: what the host says about it
double g_skip_at = -100;
int g_back_sends = 0;  // Night Ops' "Back to Night Ops": asked until an answer says nothing is held (at most 3)
std::atomic<bool> g_started{false};
std::atomic<bool> g_classic_world{false};  // SetClassicWorld: the joined server was listed as Classic
std::atomic<bool> g_joined_near{false};    // ours, SetJoinedNear: a match of this PC or of one beside it
std::atomic<bool> g_joined_reborn{false};  // SetJoinedReborn: the joined server is a Reborn (official) one
std::atomic<bool> g_joined_event{false};   // SetJoinedEvent: the joined server runs the Christmas event (0.4.8.11)

// The pings (g_mutex): this game's own, and the host's list of every player's (names lower case, without a clan tag).
std::atomic<int> g_own_ping{-1};
std::vector<std::pair<std::string, int>> g_board;  // -1: a joined player whose ping is not known
bool g_board_complete = false;                     // version 2: every joined player is on it (IsBot)
double g_board_at = -100;

std::string BoardKey(const std::string& name) {
  std::string s = comms::PlainName(name);
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// A renderer setting of the player's that the match's weather preset sets while it says one: the player's own value is
// kept and comes back when the match no longer says (a host from before, the weather system off, or the match left).
class HeldFlag {
 public:
  explicit HeldFlag(const char* name) : name_(name) {}
  void Set(const std::string& value) {
    if (!taken_) own_ = rex::cvar::GetFlagByName(name_), taken_ = true, set_.clear();
    if (value != set_) set_ = value, rex::cvar::SetFlagByName(name_, value);
  }
  void Release() {
    if (!taken_) return;
    taken_ = false, set_.clear();
    rex::cvar::SetFlagByName(name_, own_);
    REXLOG_INFO("BF world: the match no longer sets {}: the player's own again ({})", name_, own_);
  }
  const std::string& own() const { return own_; }
  const std::string& value() const { return set_; }
  bool taken() const { return taken_; }

 private:
  const char* name_;
  std::string own_, set_;
  bool taken_ = false;
};

// D523: a menu value's text; "SOFT" (the weather's Soft) title-cased, so it has a key of its own apart from the soft
// shadows' "Soft" (an adjective in the plural in French, Italian and Spanish).
std::string Shown(const char* key) {
  std::string t = TR(key);
  if (std::strcmp(key, "SOFT") != 0) return t;
  bool ascii = true;
  for (const char c : t) ascii = ascii && (unsigned char)c < 0x80;
  if (ascii)
    for (size_t i = 1; i < t.size(); ++i) t[i] = char(std::tolower((unsigned char)t[i]));
  return t;
}

// The match's climate (13 Dec 2026), while the host sends one and its weather system is on:
// - the temperature: what falls is snow in the cold (native_x_renderer_temperature, D302);
// - the rain everywhere (native_x_renderer_rain_here, D298) for rain and snow: the renderer's weather alone puts its
//   rain under the storm's rain clouds, which cover the map only at 100%, so a fair rain at 80% fell elsewhere (the
//   user: "Fair is no rain, what?"). It is the preset's measured precipitation, taken back from the weather through the
//   rain's ramp (precipitation = smoothstep((weather - 0.55) / 0.4)), so moving the weather by hand moves it too;
// - the lightning by the storm's intensity (D521, native_x_renderer_lightning_step; the player's own lightning switch
//   still turns it all off): the user, "Distant thunder on light, only in the clouds at Medium, clouds and strikes at
//   Heavy, and increased frequency at Full". A thunderstorm or hurricane takes its level's step; fair rain, snow, a
//   blizzard and dust none; a Custom intensity or no preset leaves it by the weather, as before.
// - D523, a category's Soft (the user, 14 Dec 2026: "such as rain, is the state where it's wet and dripping, but no
//   raining. For snow, this would be snow covering the ground, but vary rare amount of snow particles falling down"):
//   the ground held wet (native_x_renderer_ground_wet, 0.55: the reference data's Wet in its Foggy weather) for rain,
//   the snow cover held (native_x_renderer_snow_cover, 0.5: the reference data's Light Snow cover) for snow (the
//   reference data never holds a cover with no snow falling: the user's design). A storm's Soft (D522's calm between
//   storms) is its category's. Nothing falls in the
//   rain's Soft and a rare few flakes in the snow's, from its weather through the rain everywhere above.
// The dust has nothing to draw it yet: kept in the status and said in the log.
void ApplyClimate(const Status& s) {
  namespace ws = ::weathersphere;
  static HeldFlag temperature("native_x_renderer_temperature"), rain_here("native_x_renderer_rain_here"),
      lightning("native_x_renderer_lightning_step"), ground_wet("native_x_renderer_ground_wet"),
      snow_cover("native_x_renderer_snow_cover"), dust("native_x_renderer_dust"),
      clouds("native_x_renderer_cloud_weather"), aurora("native_x_renderer_aurora");
  // D661: the match's aurora, whatever its weather is. Off leaves the player's own setting (0 unless changed).
  if (s.climate_told && s.climate.aurora > 0) aurora.Set(fmt::format("{:.2f}", ws::AuroraStrength(s.climate.aurora)));
  else aurora.Release();
  // D662: the match's date, for the sun's path, the moon's phase and the stars, and the map's own latitude.
  static HeldFlag date("native_x_renderer_date"), latitude("native_x_renderer_latitude");
  if (s.climate_told && s.climate.date > 0) date.Set(std::to_string(s.climate.date));
  else date.Release();
  const std::string folder = s.answered ? bf1943::LevelFilesFolder(bf1943::LoadedLevelFolder()) : std::string();
  const char* north = folder.starts_with("wake") ? "19.3" : folder.starts_with("iwo") ? "24.8" : folder.starts_with("guadal") ? "-9.4"
                      : folder.starts_with("coral") ? "-15.0" : nullptr;
  if (north) latitude.Set(north);
  else latitude.Release();
  static int said_preset = -2;  // the line and level last said (line * 256 + level)
  const bool use = s.climate_told && (!s.weather_told || s.weather_system);
  if (!use) {
    if (temperature.taken() || rain_here.taken() || lightning.taken()) said_preset = -2;
    temperature.Release(), rain_here.Release(), lightning.Release(), ground_wet.Release(), snow_cover.Release();
    dust.Release(), clouds.Release();
    return;
  }
  temperature.Set(fmt::format("{:.1f}", s.climate.temperature));
  dust.Set(fmt::format("{:.3f}", s.climate.dust));  // D548: the wind fog's and the flakes' colour by it
  const int line = s.climate.line, level = s.climate.level, cat = ws::CategoryOf(line);
  // D654: the weather's own cloud layers (the renderer's numbers: 0 fair, 1 rain, 2 hurricane, 3 snow, 4 dust).
  if (line == ws::kLineCustom) clouds.Release();
  else clouds.Set(line == ws::kLineHurricane ? "2" : cat == ws::kCategoryRain ? "1" : cat == ws::kCategorySnow ? "3"
                  : cat == ws::kCategoryDust ? "4" : "0");
  if (line != ws::kLineCustom && (cat == ws::kCategoryRain || cat == ws::kCategorySnow)) {
    const float x = std::clamp((float(s.now.weather) - 0.55f) / 0.4f, 0.0f, 1.0f);
    rain_here.Set(fmt::format("{:.2f}", x * x * (3.0f - 2.0f * x)));
  } else {
    rain_here.Release();
  }
  if (line != ws::kLineCustom && level != ws::kLevelCustom) {
    const bool storm = line == ws::kLineThunderstorm || line == ws::kLineHurricane;
    lightning.Set(std::to_string(storm ? std::clamp(int(level), 0, 4) : 0));
  } else {
    lightning.Release();
  }
  const bool soft = line != ws::kLineCustom && level == ws::kLevelFair;  // D523
  if (soft && cat == ws::kCategoryRain) ground_wet.Set("0.55");
  else ground_wet.Release();
  if (soft && cat == ws::kCategorySnow) snow_cover.Set("0.50");
  else snow_cover.Release();
  if (line * 256 + level != said_preset) {
    said_preset = line * 256 + level;
    REXLOG_INFO("BF world: the match's weather preset {}: temperature {:.1f} C, dust {:.0f}% (dust not drawn yet), "
                "rain everywhere {}, lightning {}{}",
                line == ws::kLineCustom ? std::string("none") : ws::PresetId(line, level), s.climate.temperature,
                s.climate.dust * 100, rain_here.taken() ? "set from the weather" : "the renderer's own",
                lightning.taken() ? "step " + lightning.value() : std::string("by the weather"),
                ground_wet.taken()   ? ", the ground held wet " + ground_wet.value()
                : snow_cover.taken() ? ", the snow cover held " + snow_cover.value()
                                     : std::string());
  }
}

void PutText(std::string& b, const std::string& s) {
  const size_t n = std::min<size_t>(s.size(), 64);
  b += char(n);
  b.append(s, 0, n);
}
void Run() {
#if defined(_WIN32)
  WSADATA wsa;
  WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
  Socket sock = kNoSocket;
  sockaddr_in to{};
  std::string target;
  double next_ask = 0, last_answer = -100;
  bool valid = false;
  // The pings: the ones out (count, sent at), the last five round trips, and when the next goes.
  std::vector<std::pair<uint32_t, double>> pings_out;
  std::vector<int> samples;
  uint32_t ping_count = 0;
  double next_ping = 0, last_pong = -100;
  bool said_ping = false;
  for (;;) {
    // Waits for the socket (at most 50 ms), so a ping's answer is timed as it comes, not on a 50 ms step.
    if (sock != kNoSocket) {
      fd_set read;
      FD_ZERO(&read);
      FD_SET(sock, &read);
      timeval wait{0, 50000};
      select(int(sock) + 1, &read, nullptr, nullptr, &wait);
    } else {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    std::string joined, key;
    Settings request;
    ::weathersphere::Climate request_climate;
    bool request_has_climate = false;
    unsigned touched = 0;
    bool have_request = false, back = false, skip = false;
    uint32_t skip_id = 0;
    {
      std::lock_guard lock(g_mutex);
      joined = g_joined, key = g_key;
#if defined(BF_DEV_TOOLS)
      if (const char* v = std::getenv("BF_DEV_ADMIN_KEY"); v && key.empty()) key = v;  // ours, tests: an admin of a server
#endif
      if (g_have_request && g_request_sends > 0) {
        have_request = true, request = g_request, touched = g_request_touched;
        request_climate = g_request_climate, request_has_climate = g_request_has_climate;
      }
      back = !have_request && g_back_sends > 0;
      skip = !have_request && !back && g_skip_sends > 0, skip_id = g_skip_id;
    }
    const double now = Now();
    if (joined != target) {
      target = joined;
      if (sock != kNoSocket) CloseSocket(sock), sock = kNoSocket;
      last_answer = -100, next_ask = 0;
      pings_out.clear(), samples.clear(), next_ping = 0, last_pong = -100, said_ping = false;
      g_own_ping = -1;
      {
        std::lock_guard lock(g_mutex);
        g_board.clear(), g_board_at = -100, g_board_complete = false;
      }
      if (!target.empty()) {
        const size_t colon = target.rfind(':');
        addrinfo hints{}, *found = nullptr;
        hints.ai_family = AF_INET, hints.ai_socktype = SOCK_DGRAM;
        if (colon != std::string::npos &&
            getaddrinfo(target.substr(0, colon).c_str(), target.substr(colon + 1).c_str(), &hints, &found) == 0 && found) {
          std::memcpy(&to, found->ai_addr, sizeof(to));
          freeaddrinfo(found);
          sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
          if (sock != kNoSocket) {
            // Test runs on one PC (BF_LOOPBACK_ONLY): from this client's own loopback address (BF_LOOPBACK_ADDR), as
            // its game's and its comms' sockets, so the host knows the asker for a joined player (its ping, an admin).
            if (const char* lo = std::getenv("BF_LOOPBACK_ONLY"); lo && *lo == '1') {
              sockaddr_in me{};
              me.sin_family = AF_INET;
              const char* a = std::getenv("BF_LOOPBACK_ADDR");
              inet_pton(AF_INET, a && *a ? a : "127.0.0.1", &me.sin_addr);
              bind(sock, reinterpret_cast<const sockaddr*>(&me), sizeof(me));
            }
#if defined(_WIN32)
            u_long on = 1;
            ioctlsocket(sock, FIONBIO, &on);
#else
            fcntl(sock, F_SETFL, fcntl(sock, F_GETFL, 0) | O_NONBLOCK);
#endif
          }
        }
      }
    }
    // Lost for eight seconds (or no match): the player's own settings again.
    if (valid && (sock == kNoSocket || now - last_answer > 8.0)) {
      valid = false;
      native_x_renderer::SetWorldState(native_x_renderer::WorldState{});
      ApplyClimate(Status{});  // the player's own temperature again
      std::lock_guard lock(g_mutex);
      g_status = Status{};
      g_skip = MapSkip{};
      REXLOG_INFO("BF world: the match's host no longer answers: the player's own sky settings again");
    }
    if (sock == kNoSocket) continue;
    // No answer to a ping for eight seconds: unknown again.
    if (now - last_pong > 8.0 && g_own_ping.load() >= 0) g_own_ping = -1, samples.clear();
    if (now >= next_ping && !have_request) {
      next_ping = now + 1.0;
      std::string ping = "BF43PINGPNG1";
      const uint32_t id = ++ping_count;
      for (int s = 24; s >= 0; s -= 8) ping += char((id >> s) & 0xFF);
      sendto(sock, ping.data(), int(ping.size()), 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to));
      pings_out.emplace_back(id, Now());
      if (pings_out.size() > 8) pings_out.erase(pings_out.begin());
    }
    // Ours: while the server's next level loads, sooner: the loading screen shows the hour that is played there.
    const bool level_loads = NextLevelLoads() >= 0;
    if (now >= next_ask || have_request || back || skip || (level_loads && now > next_ask - 1.5)) {
      next_ask = now + (have_request || back || skip ? 0.3 : 2.0);
      std::string ask = "BF43WRLD";
      ask += char(1);
      ask += char(have_request ? 1 : back ? 8 : skip ? 16 : 4);  // (16, ours: the map skipped) 4: the ping follows the key; 8: Back to Night Ops
      PutText(ask, PlayerName());
      PutText(ask, key);
      if (back) {
        std::lock_guard lock(g_mutex);
        --g_back_sends;
      } else if (skip) {
        for (int s = 24; s >= 0; s -= 8) ask += char((skip_id >> s) & 0xFF);
        std::lock_guard lock(g_mutex);
        --g_skip_sends;
      } else if (!have_request) {
        const int own = g_own_ping.load();
        const uint32_t ms = own < 0 ? 0xFFFF : uint32_t(std::min(own, 0xFFFE));
        ask += char(ms >> 8), ask += char(ms & 0xFF);
      }
      if (have_request) {
        pings_out.clear();  // the wait below would add to their times
        ::weathersphere::EncodeChange(ask, request);  // the weather's fields (WeatherSphere)
        // 24 Nov 2026, last: the settings the admin moved (u16; world_sync.h Touched). A Night Ops server takes only
        // those, so a value its schedule moved since this game's last answer is never set back; others read none.
        ask += char((touched >> 8) & 0xFF), ask += char(touched & 0xFF);
        // 13 Dec 2026, last: the weather's preset, temperature and dust (port/weather_presets.h; a host from before
        // reads none).
        if (request_has_climate && REXCVAR_GET(bf_weather_categories)) ::weathersphere::EncodeClimate(ask, request_climate);
        std::lock_guard lock(g_mutex);
        if (--g_request_sends <= 0) g_have_request = false, g_request_touched = 0;
      }
      sendto(sock, ask.data(), int(ask.size()), 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to));
      if (have_request || back || skip) std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    for (;;) {
      uint8_t buf[2048];
      sockaddr_in from{};
#if defined(_WIN32)
      int from_size = sizeof(from);
#else
      socklen_t from_size = sizeof(from);
#endif
      const int n = int(recvfrom(sock, reinterpret_cast<char*>(buf), sizeof(buf), 0, reinterpret_cast<sockaddr*>(&from), &from_size));
      if (n <= 0) break;
      if (from.sin_addr.s_addr != to.sin_addr.s_addr || from.sin_port != to.sin_port) continue;
      const double got_at = Now();
      // A ping's answer: its round trip, and the ping now (the median of the last five).
      if (n >= 16 && std::memcmp(buf, "BF43PONGPNG1", 12) == 0) {
        const uint32_t id = uint32_t(buf[12]) << 24 | uint32_t(buf[13]) << 16 | uint32_t(buf[14]) << 8 | buf[15];
        for (size_t i = 0; i < pings_out.size(); ++i) {
          if (pings_out[i].first != id) continue;
          samples.push_back(int(std::lround((got_at - pings_out[i].second) * 1000.0)));
          if (samples.size() > 5) samples.erase(samples.begin());
          pings_out.erase(pings_out.begin(), pings_out.begin() + std::ptrdiff_t(i) + 1);
          std::vector<int> sorted = samples;
          std::sort(sorted.begin(), sorted.end());
          g_own_ping = sorted[sorted.size() / 2];
          last_pong = got_at;
          if (!said_ping && samples.size() >= 3) {
            said_ping = true;
            REXLOG_INFO("BF ping: {} ms to the match's host {}", g_own_ping.load(), target);
          }
          break;
        }
        continue;
      }
      // The host's list of every player's ping (an answer to an ask with flag 4).
      if (n >= 10 && std::memcmp(buf, "BF43PNGL", 8) == 0 && (buf[8] == 1 || buf[8] == 2)) {
        std::vector<std::pair<std::string, int>> board;
        const int count = buf[9];
        int at = 10;
        for (int i = 0; i < count && at + 3 <= n; ++i) {
          const int ms = int(buf[at]) << 8 | buf[at + 1], len = buf[at + 2];
          at += 3;
          if (at + len > n) break;
          const std::string name(reinterpret_cast<const char*>(buf + at), size_t(len));
          at += len;
          if (!name.empty()) board.emplace_back(BoardKey(name), ms == 0xFFFF ? -1 : ms);
          if (!name.empty()) diagnostics::NotePlayerName(name);  // [player N] in a player's log
        }
        static bool said_board = false;
        if (!said_board) {
          said_board = true;
          REXLOG_INFO("BF ping: the match's host keeps players' pings ({} now)", board.size());
        }
        std::lock_guard lock(g_mutex);
        g_board = std::move(board), g_board_at = got_at, g_board_complete = buf[8] == 2;
        continue;
      }
      // Ours: this game may skip the map there, and what comes next (gm_host.cpp, server/gmhost.py).
      if (n >= 11 && std::memcmp(buf, "BF43SKIP", 8) == 0 && buf[8] == 1 && 11 + int(buf[10]) <= n) {
        std::lock_guard lock(g_mutex);
        g_skip = {true, buf[9] != 0, std::string(reinterpret_cast<const char*>(buf + 11), size_t(buf[10]))};
        g_skip_at = got_at;
        continue;
      }
      ::weathersphere::WorldAnswer a;  // the weather's fields (WeatherSphere)
      if (!::weathersphere::DecodeWorldAnswer(buf, n, a)) continue;
      Status s;
      s.answered = true;
      s.now = a.now;
      s.admin = (buf[9] & 2) != 0;
      s.night_ops = (buf[9] & 4) != 0, s.held = (buf[9] & 8) != 0;  // 24 Nov 2026
      s.daybreak = s.night_ops && (buf[9] & 16) != 0;                // 26 Nov 2026: the event is Daybreak
      s.weather_told = a.weather_told, s.weather_system = a.weather_system;  // D254: the weather system's switch
      s.classic = (buf[9] & 128) != 0 || g_classic_world.load();  // 1 Dec 2026: a Classic server, its world locked
      s.tickets = a.tickets, s.time_limit = a.time_limit, s.time_left = a.time_left;  // the match's rules
      // 13 Dec 2026, after the rest: the weather's preset, temperature and dust (a host from before sends none). The
      // other parts end at byte 80 from both hosts (gm_host.cpp, server/gmhost.py).
      s.climate_told = REXCVAR_GET(bf_weather_categories) && ::weathersphere::DecodeClimate(buf, size_t(n), 80, s.climate);
      s.answered_at = now;
      // Classic (1 Dec 2026): the original game's world whatever the host sent (a host from before, or one that says
      // otherwise): no day and night, no weather system, no rain or fog, no event. The same values as a Classic
      // server's own (gmhost.py CLASSIC_WORLD), so an honest one shows no change. The clouds' clocks pass on as sent.
      if (s.classic) {
        const Settings kept = s.now;
        static double said_at = -100;
        if ((kept.day_night || s.weather_system || s.night_ops || kept.weather > 0 || kept.fog > 0 || kept.ground_fog > 0) &&
            now - said_at > 60) {
          said_at = now;
          REXLOG_WARN("BF world: a Classic server's host sent day and night {}, weather system {}, {}, weather {:.0f}%, "
                      "fog {:.0f}%, ground fog {:.0f}%: the original game's world kept",
                      kept.day_night ? "on" : "off", s.weather_system ? "on" : "off", s.night_ops ? s.EventName() : "no event",
                      kept.weather * 100, kept.fog * 100, kept.ground_fog * 100);
        }
        s.now = Settings{};
        s.now.ground_fog_height = kept.ground_fog_height, s.now.ground_fog_sparse = kept.ground_fog_sparse;
        s.weather_told = true, s.weather_system = false;
        s.night_ops = s.daybreak = s.held = false;
        s.climate = ::weathersphere::Climate{}, s.climate_told = false;
      }
      ApplyClimate(s);
      native_x_renderer::WorldState w;
      w.valid = true;
      w.cloud_height = s.now.cloud_height;
      w.day_night = s.now.day_night;
      w.hour = s.now.hour, w.day_minutes = s.now.day_minutes;
      w.cloud_cover = s.now.cloud_cover, w.cloud_rate = s.now.cloud_rate, w.weather = s.now.weather;
      w.fog = s.now.fog, w.ground_fog = s.now.ground_fog, w.wind = s.now.wind;
      w.ground_fog_height = s.now.ground_fog_height, w.ground_fog_sparse = s.now.ground_fog_sparse;
      w.cloud_seconds = a.cloud_seconds, w.cloud_evolve = a.cloud_evolve;
      w.storm_type = s.now.storm_type;
      w.admin_held = s.held && !s.night_ops;  // D609: flag 8 from a host that is not Night Ops or Daybreak
      native_x_renderer::SetWorldState(w);
      bool was_admin, was_held;
      {
        std::lock_guard lock(g_mutex);
        was_admin = g_status.admin, was_held = g_status.held;
        g_status = s;
        if (!s.held) g_back_sends = 0;  // on Night Ops' schedule: "Back to Night Ops" done
      }
      // Night Ops: an admin's settings now hold its schedule, or it is back on it (every player's game says so).
      if (s.night_ops && valid && s.held != was_held)
        REXLOG_INFO("BF world: {} {}: {:.2f} h, a day in {:.0f} min, clouds {:.0f}%, weather {:.0f}%, fog {:.0f}%, "
                    "ground fog {:.0f}%",
                    s.EventName(), s.held ? "held by an admin's settings for the rest of the round" : "on its schedule again",
                    s.now.hour, s.now.day_minutes, s.now.cloud_cover * 100, s.now.weather * 100, s.now.fog * 100,
                    s.now.ground_fog * 100);
      // The host's event as it changes (Reborn Operations, 1 Dec 2026: its rounds switch between Night Ops and Daybreak
      // as the next level loads): said once each change, with the hour the host sends.
      {
        static int said_event = -1;  // 0 none, 1 Night Ops, 2 Daybreak
        const int event = !s.night_ops ? 0 : s.daybreak ? 2 : 1;
        if (valid && event != said_event) {
          said_event = event;
          REXLOG_INFO("BF world: the match's host's event is {} now: {:.2f} h, clouds {:.0f}%, weather {:.0f}%, surface fog "
                      "{:.1f} m",
                      event == 2 ? "Daybreak" : event == 1 ? "Night Ops" : "none", s.now.hour, s.now.cloud_cover * 100,
                      s.now.weather * 100, s.now.ground_fog_height);
        }
      }
      bf1943::SkinMatchSample(s.night_ops && !s.daybreak, s.time_limit, s.time_left);  // fov.cpp: the skin's unlock
      if (!valid)
        REXLOG_INFO("BF world: the match's host keeps its world: day and night {}, {:.1f} h, a day in {:.0f} min, clouds "
                    "{:.0f}% at rate {:.0f}%, weather {:.0f}%, fog {:.0f}%, ground fog {:.0f}%, wind {:.0f}%, cloud height {:.0f} m{}",
                    s.now.day_night ? "on" : "off", s.now.hour, s.now.day_minutes, s.now.cloud_cover * 100,
                    s.now.cloud_rate * 100, s.now.weather * 100, s.now.fog * 100, s.now.ground_fog * 100, s.now.wind * 100,
                    s.now.cloud_height, s.admin ? "; this game is an admin (F9)" : "");
      else if (s.admin && !was_admin)
        REXLOG_INFO("BF world: this game is an admin of the match's world (F9)");
      valid = true, last_answer = now;
    }
  }
}

void StartOnce() {
  if (g_started.exchange(true)) return;
  LoadStormPatterns();  // storm_patterns.cpp (D228): the storms' radar patterns for the renderer
  std::thread(Run).detach();
  StartWeatherAudio();  // weather_audio.cpp: the rain, wind and thunder follow this world
}

// ---------------------------------------------------------------------------------------------------------------
// The admin's panel (F9): the f8 panel's look, mouse and keys.

// Where the panel's rows are (in the 720 high stage's units `u`): its top, a row's height (as high as fit the screen
// with the title and the help below, 44 at most), and a row's track under its label.
constexpr int kPanelRows = 21;  // (17 before the weather's storm type and intensity rows, 13 Dec 2026; the aurora's, D661; the date's, D662)
struct Layout {
  float y0, rh, track, skip;
};
Layout PanelLayout(float u) {
  Layout l;
  l.y0 = 48 * u;
  l.skip = CurrentMapSkip().can ? 38 * u : 0.0f;  // ours: the row of "Skip to the next map" at the foot
  l.rh = std::min(44 * u, (720 * u - l.y0 - 48 * u - 64 * u - 6 * u - l.skip) / kPanelRows);
  l.track = std::min(30 * u, l.rh - 9 * u);
  return l;
}

class AdminPanel final : public rex::ui::ImGuiDialog {
 public:
  explicit AdminPanel(rex::ui::ImGuiDrawer* drawer) : ImGuiDialog(drawer) {}
  std::atomic<bool> open{false};

 protected:
  void OnDraw(ImGuiIO& io) override {
    const Status status = Current();
#if defined(BF_DEV_TOOLS)
    // Ours, tests: BF_DEV_SKIP_MAP=<seconds>[,<seconds>...]: that long after this game became an admin the panel opens,
    // and the button is clicked twice with a pretend pointer, as a player would.
    if (const char* v = std::getenv("BF_DEV_SKIP_MAP"); v && *v && status.admin) {
      static const double since = ImGui::GetTime();
      static const char* at = v;
      static int stage = 0;
      const double after = ImGui::GetTime() - since - std::atof(at);
      const float du = io.DisplaySize.y / 720.0f;
      const Layout lay = PanelLayout(du);
      const float by = lay.y0 + 48 * du + lay.rh * kPanelRows + (6 + 60 + 14) * du;
      static constexpr double kAt[] = {0, 3, 3.2, 5, 5.2, 9};
      if (*at && after > kAt[stage]) {
        if (stage == 0) open = true, edit_ = status.now, edited_at_ = -100;
        if (stage == 1 || stage == 3) io.AddMousePosEvent(120 * du, by), io.AddMouseButtonEvent(0, true);
        if (stage == 2 || stage == 4) io.AddMouseButtonEvent(0, false);
        if (stage == 5) open = false;
        if (++stage == int(std::size(kAt))) {
          stage = 0;
          const char* comma = std::strchr(at, ',');
          at = comma ? comma + 1 : "";
        }
      }
    }
    // BF_DEV_WORLD_PANEL=<seconds> (a test run has no keyboard or mouse): that long after this game became an admin
    // the panel opens by itself and is used as a player would, with a pretend pointer and keys: the weather's track
    // is clicked at 60% and dragged to 40%, the cloud height's box clicked and 777 typed, the time's box clicked and
    // 18:30:15 typed, each taken with Enter; what the host then keeps is logged (weather 40%, 777 m, 18:30:15 and on).
    if (const char* v = std::getenv("BF_DEV_WORLD_PANEL_PRESET"); v && *v && status.admin && !dev_preset_opened_) {
      static const double since = ImGui::GetTime();  // (opens it; the panel's rows choose, below)
      if (ImGui::GetTime() - since > std::atof(v)) open = true, dev_preset_opened_ = true, edited_at_ = -100;
    }
    if (const char* v = std::getenv("BF_DEV_WORLD_PANEL"); v && *v && status.admin) {
      static const double since = ImGui::GetTime();
      static int stage = 0;
      const double after = ImGui::GetTime() - since - std::atof(v);
      // Where the rows below are drawn: a row's track at a fraction, and its value's box.
      const float du = io.DisplaySize.y / 720.0f;
      const float tx0 = 16 * du + 14 * du, tx1 = 16 * du + 420 * du - 14 * du;
      const Layout lay = PanelLayout(du);
      auto row_y = [&](int i) { return lay.y0 + 48 * du + lay.rh * i; };
      auto track = [&](int i, float at) { return ImVec2(tx0 + (tx1 - tx0) * at, row_y(i) + lay.track); };
      auto box = [&](int i) { return ImVec2(16 * du + 416 * du - 30 * du, row_y(i) + 11 * du); };
      auto type = [&](const char* text) {
        for (const char* c = text; *c; ++c) io.AddInputCharacter(ImWchar(*c));
        io.AddKeyEvent(ImGuiKey_Enter, true);
      };
      // 24 Nov 2026 (Night Ops' admin): BF_DEV_WORLD_PANEL_TIME the time typed (18:30:15 if none), the panel closed
      // two seconds after the log, and BF_DEV_WORLD_PANEL_BACK=<s> (from the same start) opens it again and clicks
      // "Back to Night Ops" (a Night Ops server's last row), then logs what the host keeps and closes it.
      const char* typed_time = std::getenv("BF_DEV_WORLD_PANEL_TIME");
      const char* back_env = std::getenv("BF_DEV_WORLD_PANEL_BACK");
      const double back_at = back_env && *back_env ? std::atof(back_env) : 1e9;
      const double kAt[] = {0.0, 3.0, 3.3, 3.6, 6.0, 6.2, 6.4, 8.0, 8.2, 8.4, 11.0, 13.0,
                            back_at, back_at + 0.5, back_at + 0.7, back_at + 4.0};
      if (stage < int(std::size(kAt)) && after > kAt[stage]) {
        switch (stage) {
          case 0: open = true, edit_ = status.now, edited_at_ = -100; break;
          case 1: io.MousePos = track(5, 0.6f), io.MouseDown[0] = true; break;  // weather: pressed at 60%
          case 2: io.MousePos = track(5, 0.4f); break;                          // dragged to 40%
          case 3: io.MouseDown[0] = false; break;
          case 4: io.MousePos = box(10), io.MouseDown[0] = true; break;  // the cloud height's box
          case 5: io.MouseDown[0] = false, type("777"); break;
          case 6: io.AddKeyEvent(ImGuiKey_Enter, false); break;
          case 7: io.MousePos = box(1), io.MouseDown[0] = true; break;  // the time's box
          case 8: io.MouseDown[0] = false, type(typed_time && *typed_time ? typed_time : "18:30:15"); break;
          case 9: io.AddKeyEvent(ImGuiKey_Enter, false); break;
          case 10:
          case 15: {
            const long t = std::lround(double(status.now.hour) * 3600.0) % 86400;
            REXLOG_INFO("BF world: the panel's test (pointer and keys){}: the host keeps weather {:.0f}%, cloud height "
                        "{:.0f} m, time {:02d}:{:02d}:{:02d}, clouds {:.0f}%, fog {:.0f}%{}",
                        stage == 15 ? " after Back to Night Ops" : "", status.now.weather * 100,
                        status.now.cloud_height, t / 3600, t / 60 % 60, t % 60, status.now.cloud_cover * 100,
                        status.now.fog * 100,
                        !status.night_ops ? ""
                        : status.held     ? fmt::format("; {} held by an admin", status.EventName())
                                          : fmt::format("; {} on its schedule", status.EventName()));
            if (stage == 15) open = false;
            break;
          }
          case 11: open = false, io.MousePos = ImVec2(-1, -1); break;
          case 12: open = true, edit_ = status.now, edited_at_ = -100; break;
          case 13: io.MousePos = ImVec2(16 * du + 420 * du - 12 * du - 90 * du, lay.y0 + 20 * du), io.MouseDown[0] = true; break;
          case 14: io.MouseDown[0] = false; break;
        }
        ++stage;
      }
    }
#endif
    if (ImGui::IsKeyPressed(ImGuiKey_F9, false) && !LauncherShowing()) {
      if (open) open = false;
      else if (status.answered && status.admin) open = true, edit_ = status.now, edited_at_ = -100;
      else told_at_ = ImGui::GetTime();
    }
    const float u = io.DisplaySize.y / 720.0f;
    const kit::Fonts& f = kit::GetFonts();
    ImDrawList* d = ImGui::GetForegroundDrawList();
    // A match with a time limit (match_rules.cpp): the round's time left, for every player, centred above the ticket
    // bars in the HUD's manner (white stencil figures with a dark edge, no box), only while the HUD is up (the scene
    // "playing": not on the loading, deploy, pause or end of round screens); at 0 with both teams level, overtime until
    // the next ticket lost. One colour throughout (the user, 6 Dec 2026: "it doesn't need to change color").
    // (Not in the Christmas boss fight, Santa's Air Raid or Present Run: their own clocks and bars take the top of the HUD.)
    if (status.answered && status.time_left >= 0 && InMatch() && !LauncherShowing() && !xmas_boss::HudOwned() &&
        !xmas_coral::HudOwned() && !xmas_presents::HudOwned() &&
        std::strcmp(diagnostics::SceneName(), "playing") == 0) {
      const long left = long(std::ceil(std::max(0.0, double(status.time_left) - (Now() - status.answered_at))));
      const std::string clock =
          left > 0 ? fmt::format("{}:{:02d}", left / 60, left % 60) : std::string(TR("OVERTIME"));
      const float size = 21 * u, track = 1.0f * u;
      const float w = kit::SpacedWidth(f.stencil, size, clock, track);
      const ImVec2 at(std::round(io.DisplaySize.x * 0.5f - w * 0.5f), std::round(36 * u));
      const float e = std::max(1.0f, std::round(1.2f * u));
      for (const ImVec2 o : {ImVec2(-e, 0), ImVec2(e, 0), ImVec2(0, -e), ImVec2(0, e), ImVec2(e, e)})
        kit::Spaced(d, f.stencil, size, ImVec2(at.x + o.x, at.y + o.y), IM_COL32(12, 14, 10, 220), clock, track);
      kit::Spaced(d, f.stencil, size, at, IM_COL32(240, 238, 228, 255), clock, track);
    }
    // Ours: the match that this admin skipped has ended, so the panel gives way to the end screen.
    if (open && CurrentMapSkip().coming && std::strcmp(diagnostics::SceneName(), "end of round") == 0) open = false;
    if (!open) {
      // F9 without the right: said for four seconds, with the ID a server's owner would add.
      if (ImGui::GetTime() - told_at_ < 4 && told_at_ > 0) {
        char id[16];
        std::snprintf(id, sizeof(id), "%08X", OnlinePlayerId());
        const std::string text = !status.answered ? std::string(TR("This match has no world settings to change."))
                                                  : TRF("Admins only. Your player ID is {}: the server's owner can add it.", id);
        const char* line = text.c_str();
        const float w = kit::TextWidth(f.ui, 15 * u, line) + 24 * u;
        const ImVec2 a(io.DisplaySize.x * 0.5f - w * 0.5f, 60 * u), b(a.x + w, a.y + 30 * u);
        d->AddRectFilled(a, b, IM_COL32(18, 22, 14, 225));
        d->AddText(f.ui, 15 * u, ImVec2(a.x + 12 * u, a.y + 6 * u), kit::kCream, line);
      }
      return;
    }
    // Esc leaves a box being typed in first, then closes the panel.
    const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (escape && typing_ >= 0) typing_ = -1;
    else if (LauncherShowing() || !status.answered || !status.admin || escape) {
      open = false, typing_ = -1;
      return;
    }
    // The host's values, except for a second after a change of ours (its answer is on the way).
    if (ImGui::GetTime() - edited_at_ > 1.5 && drag_ < 0) edit_ = status.now, edit_climate_ = status.climate;
    if (edit_.day_minutes > 0) kept_minutes_ = edit_.day_minutes;

    struct Row {
      const char* label;
      float* value;
      float lo, hi, step;
      const char* help;
    };
    // The first row pauses the clock (16 Nov 2026: turning the day and night off "should just pause the time
    // progression", not bring the game's own afternoon back): the time passes while the match has its clock and a day
    // has a length.
    const bool passed = edit_.day_night && edit_.day_minutes > 0;
    float passes = passed ? 1.0f : 0.0f;
    // The dynamic storm (19 Nov 2026): a switch, as the first row.
    float storm = edit_.dynamic_storm ? 1.0f : 0.0f;
    float storm_type = float(edit_.storm_type);  // D224: a choice, last
    // The weather by category (13 Dec 2026): with bf_weather_categories and a host that sends the climate, the storm
    // type's row is the category (Fair, Rain, Snow, Dust); the next, Storm type, its storms (Off, the plain
    // weather; Rain: Thunderstorm, Hurricane; Snow: Blizzard; Dust: Sandstorm); the next a storm's Intensity
    // (Storm - Light, Medium, Heavy, Full). The user: "have 'Intensity' be 'Storm Type', and have Intensity as it's
    // own presets below Storm Type ... (which automatically sets the Intensity setting to 'Custom')", then "just Storm -
    // Light, Storm - Medium, Storm - Heavy, Storm - Full, since Fair is the default weather without a storm type".
    const bool cat_on = REXCVAR_GET(bf_weather_categories) && status.climate_told;
    namespace ws = ::weathersphere;
    const int line_before = edit_climate_.line;
    const int cat_before = ws::CategoryOf(line_before);
    int cat_lines[3];
    const int line_n = ws::CategoryLines(cat_before, cat_lines);
    int line_at = 0;
    for (int k = 0; k < line_n; ++k)
      if (cat_lines[k] == line_before) line_at = k;
    const bool storm_line = ws::IsStormLine(line_before);
    const int level_shown = edit_climate_.level >= ws::kLevelLight && edit_climate_.level <= ws::kLevelFull
                                ? edit_climate_.level - 1
                                : ws::kLevelFull - 1;
    float category = float(cat_before), line_pick = float(line_at), level = float(level_shown);
    const int aurora_before = std::clamp(edit_climate_.aurora, 0, ws::kAuroraLevels - 1);
    float aurora = float(aurora_before);  // D661
    const int date_before = std::clamp(edit_climate_.date, 0, 365);
    float date = float(date_before);  // D662
#if defined(BF_DEV_TOOLS)
    // BF_DEV_WORLD_PANEL_PRESET=<seconds>,<preset id> (tests): that long after this game became an admin, the panel
    // opens and the preset is chosen through its rows (the weather type, the storm type, the intensity), one a frame,
    // as a player would.
    if (const char* v = std::getenv("BF_DEV_WORLD_PANEL_PRESET"); v && *v && cat_on && !locked_world_dev_done_) {
      static const double since = ImGui::GetTime();
      const char* comma = std::strchr(v, ',');
      int want_line = ws::kLineCustom, want_level = ws::kLevelCustom;
      if (comma && ws::PresetFromId(comma + 1, want_line, want_level) && ImGui::GetTime() - since > 1.0) {
        const int c = ws::CategoryOf(want_line);
        if (c != cat_before || line_before == ws::kLineCustom) {
          category = float(c);
        } else if (want_line != line_before) {
          for (int k = 0; k < line_n; ++k)
            if (cat_lines[k] == want_line) line_pick = float(k);
        } else if (ws::IsStormLine(want_line) && want_level != edit_climate_.level) {
          level = float(want_level - 1);
        } else {
          locked_world_dev_done_ = true;
        }
        REXLOG_INFO("BF world: the panel's test chooses {} (now {})", comma + 1, ws::PresetId(line_before, edit_climate_.level));
      }
    }
#endif
#if defined(BF_DEV_TOOLS)
    // BF_DEV_WORLD_PANEL_AURORA=<level> (tests): chosen through its row as soon as the panel is open.
    if (const char* v = std::getenv("BF_DEV_WORLD_PANEL_AURORA"); v && *v && cat_on) {
      static bool chosen = false;
      if (!chosen) chosen = true, aurora = float(std::clamp(std::atoi(v), 0, ws::kAuroraLevels - 1));
    }
#endif
    float free_cam = freecam::Wanted() ? 1.0f : 0.0f, hide_ui = freecam::HideUi() ? 1.0f : 0.0f;
    // D444: the haze (native_x_renderer_haze), this game's own like the free camera: not the match's.
    float haze = std::clamp(float(REXCVAR_GET(native_x_renderer_haze)), 0.0f, 1.0f);
    const float haze_before = haze;
    const Settings before = edit_;
    // Every slider moves in steps of one (18 Nov 2026: "stepped by 1pt each, with time stepped at 1pt for each
    // second"): a percent, a minute of a day's length, a metre of the cloud base, and a second of the time of day (the
    // hour is kept in hours, so a second is 1/3600 of one; the last second of a day is 23:59:59).
    static constexpr float kSecond = 1.0f / 3600.0f, kLastHour = 86399.0f / 3600.0f;
    Row rows[] = {
        {N_("Time passes"), &passes, 0, 1, 1, N_("Day turns into night while you play. Off keeps the time of day you set below.")},
        {N_("Time of day"), &edit_.hour, 0, kLastHour, kSecond,
         N_("12 is noon, 18 sunset, 0 midnight. Click the value to type it (18:30 or 18:30:15).")},
        {N_("Length of a day"), &edit_.day_minutes, 0, 240, 1, N_("How many real minutes a full day and night take. You can type up to 1440. 0 stops the time.")},
        {N_("Cloud cover"), &edit_.cloud_cover, 0, 1, 0.01f, N_("How much of the sky is covered by clouds.")},
        {N_("Cloud speed"), &edit_.cloud_rate, 0, 1, 0.01f, N_("How fast the clouds change shape.")},
        {N_("Weather"), &edit_.weather, 0, 1, 0.01f, N_("From clear skies to a full storm.")},
        {N_("Distance fog"), &edit_.fog, 0, 1, 0.01f, N_("Hides things that are far away.")},
        {N_("Haze"), &haze, 0, 1, 0.01f,
         N_("Makes far away things softer and paler. At 100% you can see about 1 km. Only on your screen.")},
        {N_("Ground fog"), &edit_.ground_fog, 0, 1, 0.01f,
         N_("How thick the fog on the ground and the water is.")},
        {N_("Ground fog sparseness"), &edit_.ground_fog_sparse, 0, 1, 0.01f,
         N_("0 is fog everywhere, 100 is only a few small patches.")},
        {N_("Wind"), &edit_.wind, 0, 1, 0.01f, N_("How strong the wind is. It follows the weather until you change it here.")},
        {N_("Cloud height"), &edit_.cloud_height, 100, 1500, 1, N_("How high the clouds are above the sea. Set it low and planes fly through them.")},
        {N_("Ground fog height"), &edit_.ground_fog_height, 0.2f, 5, 0.1f,
         N_("How high the ground fog reaches, in metres. 0.5 is about knee high.")},
        {N_("Dynamic storm"), &storm, 0, 1, 1,
         N_("The weather builds up to a storm and then calms down again. Moving Weather turns this off.")},
        cat_on ? Row{N_("Weather type"), &category, 0, float(ws::kCategoryCount - 1), 1,
                     N_("Sets the clouds, weather, wind and fog for you. Dust is not finished yet.")}
               : Row{N_("Storm type"), &storm_type, 0, 1, 1,
                     N_("A thunderstorm brings heavy rain and lightning. A hurricane has a calm centre with the storm turning around it.")},
        {cat_on ? N_("Storm type") : N_("Weather type"), &line_pick, 0, float(std::max(line_n - 1, 1)), 1,
         N_("Adds a storm that fits the weather type: a thunderstorm or hurricane for rain, a blizzard for snow, a sandstorm for dust.")},
        {N_("Intensity"), &level, 0, float(ws::kLevelFull - 1), 1,
         N_("How strong the storm is. It changes to Custom when you move the clouds, weather, wind or fog.")},
        // D661 (the user, 16 Dec 2026: "just have a setting for it in Weather. Doesn't need a weather type to be used").
        {N_("Aurora"), &aurora, 0, float(ws::kAuroraLevels - 1), 1,
         N_("Northern lights in the night sky. Clouds can hide them.")},
        // D662 (the user, 16 Dec 2026: "shade the moon for it's phases so it's not always a full moon, and change the sun
        // and moon's azimuth based on month of year").
        {N_("Date"), &date, 0, 365, 1,
         N_("Sets the sun, the stars and the moon for a day of 1943. Off always shows a full moon.")},
        // 24 Nov 2026 (free_cam.cpp): this game's own, not the match's: only the admin sees them.
        {N_("Free camera"), &free_cam, 0, 1, 1,
         N_("Sticks fly and look, A up, B down, LT faster, RT slower, L3 fast, LB/RB speed, Y HUD, Back off. Only for you.")},
        {N_("Hide HUD and UI"), &hide_ui, 0, 1, 1,
         N_("Hides the HUD while this panel is closed. Y does the same in the free camera. Only on your screen.")},
    };
    constexpr int kHazeRow = 8, kStormRow = 13, kTypeRow = 14, kLineRow = 15, kLevelRow = 16, kAuroraRow = 17,
                  kDateRow = 18, kFreeCamRow = 19, kHideRow = 20;  // (11 and 12: the heights, in metres)
    static_assert(std::size(rows) == kPanelRows);
    auto is_switch = [&](int i) {
      return i == 0 || i == kStormRow || i == kTypeRow || i == kLineRow || i == kLevelRow || i >= kAuroraRow;
    };
    // Classic (1 Dec 2026): the match's world is the original game's and locked; only this game's own rows (the free
    // camera, Hide HUD) still change. The world's rows are shown greyed with the host's values.
    const bool locked = status.classic;
    auto fixed = [&](int i) {
      return (locked && i < kFreeCamRow) ||
             (i == kLineRow && (!cat_on || line_n <= 1 || line_before == ws::kLineCustom)) ||
             (i == kLevelRow && (!cat_on || !storm_line)) || ((i == kAuroraRow || i == kDateRow) && !cat_on);
    };
    if (locked && row_ < kFreeCamRow) row_ = kFreeCamRow;
    // A value put on its row's steps: whole seconds, percents, minutes or metres.
    auto snap = [](const Row& r, float v) {
      if (r.step == kSecond) return std::min(std::round(v * 3600.0f) / 3600.0f, kLastHour);
      return r.lo + std::round((v - r.lo) / r.step) * r.step;
    };
    // The mouse over a rectangle. Unclipped: the panel is drawn on the foreground list with no window of its own, so
    // ImGui's clip would be its hidden 400 by 400 default window's, and most of the panel would not see the mouse.
    auto over = [](ImVec2 a, ImVec2 b) { return ImGui::IsMouseHoveringRect(a, b, false); };
    const int count = int(std::size(rows));
    // Rows as high as fit the screen (24 Nov 2026: sixteen rows of 44 reached past its foot), 44 at most.
    const Layout lay = PanelLayout(u);
    const float w = 420 * u, x0 = 16 * u, x1 = x0 + w, y0 = lay.y0, rh = lay.rh;
    const float y1 = y0 + 48 * u + rh * count + 64 * u + lay.skip;
    d->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(18, 22, 14, 225));
    d->AddRect(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(201, 183, 122, 102), 0, 0, u);
    d->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y0 + 40 * u), IM_COL32(93, 138, 50, 90));
    d->AddText(f.ui_bold, 20 * u, ImVec2(x0 + 12 * u, y0 + 6 * u), kit::kCream, TR("MATCH ADMIN (F9)"));
    // Night Ops (24 Nov 2026): what an admin changes here holds for the rest of the round (server/gmhost.py
    // NIGHT_OPS_HELD); this button, or N, hands it all back to the server's schedule (18:30, the storm by the tickets).
    // In the header: the rows already reach past the screen's foot.
    if (status.classic) {
      const ImVec2 b1(x1 - 12 * u, y0 + 33 * u), b0(b1.x - 180 * u, y0 + 7 * u);
      const char* label = TR("CLASSIC \xC2\xB7 WORLD LOCKED");
      d->AddRectFilled(b0, b1, IM_COL32(18, 22, 14, 80));
      d->AddRect(b0, b1, IM_COL32(232, 226, 204, 60), 0, 0, u);
      d->AddText(f.ui_bold, 12 * u, ImVec2(b0.x + (180 * u - kit::TextWidth(f.ui_bold, 12 * u, label)) * 0.5f, b0.y + 6 * u),
                 IM_COL32(207, 198, 168, 200), label);
    } else if (status.night_ops) {
      const ImVec2 b1(x1 - 12 * u, y0 + 33 * u), b0(b1.x - 180 * u, y0 + 7 * u);
      const bool hot = status.held && over(b0, b1);
      const char* label = status.daybreak ? (status.held ? TR("BACK TO DAYBREAK (N)") : TR("ON DAYBREAK'S SCHEDULE"))
                                          : (status.held ? TR("BACK TO NIGHT OPS (N)") : TR("ON NIGHT OPS' SCHEDULE"));
      d->AddRectFilled(b0, b1, status.held ? (hot ? IM_COL32(201, 183, 122, 90) : IM_COL32(18, 22, 14, 160))
                                           : IM_COL32(18, 22, 14, 80));
      d->AddRect(b0, b1, status.held ? kit::kGold : IM_COL32(232, 226, 204, 60), 0, 0, u);
      d->AddText(f.ui_bold, 12 * u, ImVec2(b0.x + (180 * u - kit::TextWidth(f.ui_bold, 12 * u, label)) * 0.5f, b0.y + 6 * u),
                 status.held ? kit::kCream : IM_COL32(207, 198, 168, 160), label);
      if (status.held && typing_ < 0 &&
          ((hot && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) || ImGui::IsKeyPressed(ImGuiKey_N, false))) {
        BackToNightOps();
        edited_at_ = -100;  // the host's values again as soon as it answers
        REXLOG_INFO("BF world: the admin asked for {}'s schedule back", status.EventName());
      }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) row_ = (row_ + count - 1) % count;
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) row_ = (row_ + 1) % count;
    if (locked && row_ < kFreeCamRow) row_ = row_ == kFreeCamRow - 1 ? count - 1 : kFreeCamRow;  // past the locked rows
    // Left and right: a step; with Shift, ten (sixty on the time: a minute).
    const int key_step = (ImGui::IsKeyPressed(ImGuiKey_RightArrow) ? 1 : 0) - (ImGui::IsKeyPressed(ImGuiKey_LeftArrow) ? 1 : 0);
    const bool key_shift = io.KeyShift;
    bool changed = false;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) drag_ = -1;
    // A value's box, typed in: a click on it, or a digit typed on its row, starts it; Enter takes it.
    if (typing_ >= 0 && typing_ != row_) typing_ = -1;
    {
      ImGuiContext& g = *ImGui::GetCurrentContext();
      g.PlatformImeData.WantTextInput = true;
      g.PlatformImeData.ViewportId = ImGui::GetMainViewport()->ID;
      for (int k = 0; k < io.InputQueueCharacters.Size && !is_switch(row_) && !fixed(row_); ++k) {
        const ImWchar c = io.InputQueueCharacters[k];
        if (!((c >= '0' && c <= '9') || c == ':' || c == '.')) continue;
        if (typing_ != row_) typing_ = row_, typed_.clear();
        if (typed_.size() < 8) typed_ += char(c);  // 18:30:15
      }
      if (typing_ >= 0 && ImGui::IsKeyPressed(ImGuiKey_Backspace)) {
        if (typed_.empty()) typing_ = -1;
        else typed_.pop_back();
      }
      if (typing_ >= 0 && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) {
        if (!typed_.empty()) {
          // The time as hours (18.5), hours and minutes (18:30) or with seconds too (18:30:15).
          const size_t colon = typed_.find(':');
          float v = float(std::atof(typed_.c_str()));
          if (typing_ == 1 && colon != std::string::npos) {
            const size_t colon2 = typed_.find(':', colon + 1);
            v = float(std::atoi(typed_.c_str())) + float(std::atoi(typed_.c_str() + colon + 1)) / 60.0f +
                (colon2 != std::string::npos ? float(std::atoi(typed_.c_str() + colon2 + 1)) / 3600.0f : 0.0f);
          }
          Row& r = rows[typing_];
          if (typing_ == 1) v = std::clamp(v, 0.0f, kLastHour);
          else if (typing_ == 2) v = std::clamp(v, 0.0f, 1440.0f);
          else if (typing_ == 11 || typing_ == 12) v = std::clamp(v, r.lo, r.hi);
          else v = std::clamp(v / 100.0f, 0.0f, 1.0f);
          v = snap(r, v);
          if (v != *r.value) *r.value = v, changed = typing_ != kHazeRow;
        }
        typing_ = -1;
      }
    }
    for (int i = 0; i < count; ++i) {
      Row& r = rows[i];
      const float yy = y0 + 48 * u + rh * i;
      const ImVec2 a(x0 + 4 * u, yy), b(x1 - 4 * u, yy + rh - 2 * u);
      const bool hover = over(a, b);
      // The pointer picks the row, except while a box is typed in (its row stays until Enter, Esc or a click).
      if (hover && typing_ < 0 && drag_ < 0 && !fixed(i) && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) row_ = i;
      if (i == row_) d->AddRectFilled(a, b, IM_COL32(93, 138, 50, 80));
      const ImU32 grey = IM_COL32(150, 146, 128, 150);
      d->AddText(f.ui, 15 * u, ImVec2(a.x + 10 * u, yy + 2 * u), fixed(i) ? grey : kit::kCream, TR(r.label));
      char value[128];  // (a translated word is longer, Japanese three bytes a character)
      if (i == kTypeRow && cat_on) {
        static constexpr const char* kNames[] = {N_("Fair"), N_("Rain"), N_("Snow"), N_("Dust")};
        std::snprintf(value, sizeof(value), "%s",
                      line_before == ws::kLineCustom
                          ? TR("Custom")
                          : TR(kNames[std::clamp(int(std::lround(*r.value)), 0, ws::kCategoryCount - 1)]));
      } else if (i == kLineRow) {
        // (ws::LineTable's English names, translated here.)
        static constexpr const char* kNames[] = {N_("Off"),       N_("Off"),      N_("Thunderstorm"), N_("Hurricane"),
                                                 N_("Off"),       N_("Blizzard"), N_("Off"),          N_("Sandstorm")};  // D523
        const int at = std::clamp(int(std::lround(*r.value)), 0, std::max(line_n - 1, 0));
        std::snprintf(value, sizeof(value), "%s",
                      !cat_on || line_n <= 0 || line_before == ws::kLineCustom ? "-" : Shown(kNames[cat_lines[at]]).c_str());
      } else if (i == kLevelRow) {
        static constexpr const char* kNames[] = {N_("SOFT"), N_("Storm - Light"), N_("Storm - Medium"), N_("Storm - Heavy"),
                                                 N_("Storm - Full")};
        const int lv = edit_climate_.level;
        std::snprintf(value, sizeof(value), "%s",
                      !cat_on || line_before == ws::kLineCustom ? "-"
                      : lv == ws::kLevelCustom                  ? TR("Custom")
                      : !storm_line                             ? Shown("SOFT").c_str()
                                                                : TR(kNames[std::clamp(int(std::lround(*r.value)) + 1, 1, 4)]));
      } else if (i == kDateRow) {
        static constexpr const char* kDays[] = {N_("{} Jan"), N_("{} Feb"), N_("{} Mar"), N_("{} Apr"), N_("{} May"), N_("{} Jun"),
                                                N_("{} Jul"), N_("{} Aug"), N_("{} Sep"), N_("{} Oct"), N_("{} Nov"), N_("{} Dec")};
        static constexpr int kStart[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
        const int day = int(std::lround(*r.value));
        if (day <= 0) {
          std::snprintf(value, sizeof(value), "%s", TR("Off"));
        } else {
          int m = 11;
          while (m > 0 && kStart[m] >= day) --m;
          const double lit = ::weathersphere::MoonLit1943(day - 1 + edit_.hour / 24.0);
          std::snprintf(value, sizeof(value), "%s",
                        (bf1943::lang::F(kDays[m], day - kStart[m]) + " \xC2\xB7 " +
                         TRF("moon {}%", int(std::lround(lit * 100)))).c_str());
        }
      } else if (i == kAuroraRow) {
        static constexpr const char* kNames[] = {N_("Off"), N_("Calm"), N_("Moderate"), N_("Strong"), N_("Extreme")};
        std::snprintf(value, sizeof(value), "%s",
                      TR(kNames[std::clamp(int(std::lround(*r.value)), 0, ws::kAuroraLevels - 1)]));
      } else if (i == kTypeRow) {
        std::snprintf(value, sizeof(value), "%s", *r.value > 0.5f ? TR("Hurricane") : TR("Storm"));
      } else if (is_switch(i)) {
        std::snprintf(value, sizeof(value), "%s", *r.value > 0.5f ? TR("On") : TR("Off"));
      } else if (i == 1) {
        // The time to the second, as the slider steps it (rounded: a running clock's hour has fractions of one).
        const long s = std::lround(double(*r.value) * 3600.0) % 86400;
        std::snprintf(value, sizeof(value), "%02ld:%02ld:%02ld", s / 3600, s / 60 % 60, s % 60);
      } else if (i == 2) {
        std::snprintf(value, sizeof(value), "%s",
                      (*r.value <= 0 ? std::string(TR("Stands still")) : TRF("{} min", int(std::lround(*r.value)))).c_str());
      } else if (i == 11 || i == 12) {
        std::snprintf(value, sizeof(value), i == 12 ? "%.1f m" : "%.0f m", *r.value);
      } else {
        std::snprintf(value, sizeof(value), "%.0f%%", *r.value * 100.0f);
      }
      if (!is_switch(i)) {
        // The value's box: clicked, it is typed in.
        const ImVec2 v0(b.x - 92 * u, yy + 1 * u), v1(b.x - 6 * u, yy + 21 * u);
        const bool typing = typing_ == i;
        if (over(v0, v1) && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !fixed(i)) row_ = i, typing_ = i, typed_.clear();
        d->AddRect(v0, v1, typing ? kit::kGold : IM_COL32(232, 226, 204, 70), 0, 0, u);
        if (typing) std::snprintf(value, sizeof(value), "%s%s", typed_.c_str(), std::fmod(ImGui::GetTime(), 1.0) < 0.5 ? "_" : " ");
      }
      d->AddText(f.ui, 15 * u, ImVec2(b.x - 10 * u - kit::TextWidth(f.ui, 15 * u, value), yy + 2 * u),
                 fixed(i) ? grey : kit::kGreenBright, value);
      // The track: dragged with the mouse, stepped with left and right.
      const float tx0 = a.x + 10 * u, tx1 = b.x - 10 * u, ty = yy + lay.track;
      d->AddRectFilled(ImVec2(tx0, ty - u), ImVec2(tx1, ty + u), IM_COL32(232, 226, 204, 60));
      // A typed day's length past the track's end (up to 1440 minutes) keeps its knob at the end.
      const float at = tx0 + (tx1 - tx0) * std::clamp((*r.value - r.lo) / (r.hi - r.lo), 0.0f, 1.0f);
      d->AddRectFilled(ImVec2(at - 3 * u, ty - 7 * u), ImVec2(at + 3 * u, ty + 7 * u), kit::kGold);
      float v = *r.value;
      // A click on the track (or its knob) sets the value there and holds it until the button is let go.
      if (over(ImVec2(tx0 - 8 * u, ty - 9 * u), ImVec2(tx1 + 8 * u, ty + 12 * u)) &&
          ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !fixed(i)) {
        drag_ = i, row_ = i, typing_ = -1;
      }
      if (drag_ == i) {
        v = snap(r, r.lo + (r.hi - r.lo) * std::clamp((io.MousePos.x - tx0) / (tx1 - tx0), 0.0f, 1.0f));
      } else if (i == row_ && key_step && typing_ < 0) {
        const float steps = is_switch(i) && i != kDateRow ? 1.0f : key_shift ? (i == 1 ? 60.0f : 10.0f) : 1.0f;
        v = snap(r, std::clamp(snap(r, v) + key_step * steps * r.step, r.lo, std::max(r.hi, v)));
      }
      if (fixed(i)) v = *r.value;  // Classic: the match's world stays
      if (v != *r.value) *r.value = v, changed = changed || (i < kFreeCamRow && i != kHazeRow);  // (the last two and the haze: not the match's)
    }
    if ((free_cam > 0.5f) != freecam::Wanted()) freecam::Set(free_cam > 0.5f);
    if ((hide_ui > 0.5f) != freecam::HideUi()) freecam::SetHideUi(hide_ui > 0.5f);
    if (haze != haze_before) rex::cvar::SetFlagByName("native_x_renderer_haze", std::to_string(haze));
    // The first row: on, the clock runs at the length it had (24 minutes if none); off, it stands. A change of the
    // time or of a day's length gives the match its clock's light.
    if ((passes > 0.5f) != passed) {
      edit_.day_night = true;
      edit_.day_minutes = passes > 0.5f ? (kept_minutes_ > 0 ? kept_minutes_ : 24.0f) : 0.0f;
    } else if (edit_.hour != before.hour || edit_.day_minutes != before.day_minutes) {
      edit_.day_night = true;
    }
    // The storm's switch; the weather moved by hand while the storm runs stops it (the storm would take it back).
    edit_.dynamic_storm = storm > 0.5f;
    edit_.storm_type = storm_type > 0.5f ? 1 : 0;  // D224
    // The weather type's row: the category's plain weather (Fair); the storm type's: that line, a storm at its Full
    // (the reference data's measured storm); the intensity's: the storm's step. Each sets the preset's quantities
    // (WeatherSphere ApplyPreset), sent with its name, temperature and dust. Moving the clouds, the weather, the wind
    // or the fog by hand after makes the intensity Custom (the line, temperature and dust stay).
    if (cat_on && !locked) {
      const int cat = std::clamp(int(std::lround(category)), 0, ws::kCategoryCount - 1);
      int pick_line = -1, pick_level = ws::kLevelCustom;
      if (cat != cat_before || (line_before == ws::kLineCustom && category != float(cat_before))) {
        int list[3];
        if (ws::CategoryLines(cat, list) > 0) pick_line = list[0], pick_level = ws::kLevelFair;
      } else if (int(std::lround(line_pick)) != line_at && line_n > 0) {
        pick_line = cat_lines[std::clamp(int(std::lround(line_pick)), 0, line_n - 1)];
        pick_level = ws::DefaultLevel(pick_line);
      } else if (storm_line && int(std::lround(level)) != level_shown) {
        pick_line = line_before, pick_level = std::clamp(int(std::lround(level)), 0, ws::kLevelFull - 1) + 1;
      }
      if (pick_line >= 0) {
        ws::ApplyPreset(pick_line, pick_level, edit_, edit_climate_);
        changed = true;
        REXLOG_INFO("BF world: the admin chose the weather preset {}", ws::PresetId(pick_line, pick_level));
      } else if (line_before != ws::kLineCustom && edit_climate_.level != ws::kLevelCustom &&
                 (edit_.cloud_cover != before.cloud_cover || edit_.weather != before.weather ||
                  edit_.wind != before.wind || edit_.fog != before.fog)) {
        edit_climate_.level = ws::kLevelCustom;
        REXLOG_INFO("BF world: the admin moved the weather by hand: {}", ws::PresetId(line_before, ws::kLevelCustom));
      }
    }
    if (cat_on && !locked && int(std::lround(aurora)) != aurora_before) {
      edit_climate_.aurora = std::clamp(int(std::lround(aurora)), 0, ws::kAuroraLevels - 1);
      changed = true;
      REXLOG_INFO("BF world: the admin set the aurora to {}", edit_climate_.aurora);
    }
    if (cat_on && !locked && int(std::lround(date)) != date_before) {  // (a date is for the sky by the hour, as the time is)
      edit_climate_.date = std::clamp(int(std::lround(date)), 0, 365);
      if (edit_climate_.date > 0) edit_.day_night = true;
      changed = true;
    }
    if (edit_.dynamic_storm && before.dynamic_storm && edit_.weather != before.weather) edit_.dynamic_storm = false;
    // The wind follows the weather while the two are the same (the user, 19 Nov 2026: "unless it's manually adjusted,
    // so 100% weather should result in 100% wind"): a wind set apart from the weather stays where it was put.
    if (edit_.weather != before.weather && edit_.wind == before.wind && std::abs(before.wind - before.weather) < 0.006f)
      edit_.wind = edit_.weather;
    if (changed && !locked) {
      edited_at_ = ImGui::GetTime();
      // What this change moved (24 Nov 2026): a Night Ops server takes only those and holds them for the round.
      const Settings& e = edit_;
      const unsigned touched =
          (e.day_night != before.day_night ? kTouchDayNight : 0) | (e.hour != before.hour ? kTouchHour : 0) |
          (e.day_minutes != before.day_minutes ? kTouchDayMinutes : 0) |
          (e.cloud_cover != before.cloud_cover ? kTouchCover : 0) | (e.cloud_rate != before.cloud_rate ? kTouchRate : 0) |
          (e.weather != before.weather ? kTouchWeather : 0) | (e.fog != before.fog ? kTouchFog : 0) |
          (e.ground_fog != before.ground_fog ? kTouchGroundFog : 0) | (e.wind != before.wind ? kTouchWind : 0) |
          (e.cloud_height != before.cloud_height ? kTouchCloudHeight : 0) |
          (e.dynamic_storm != before.dynamic_storm ? kTouchStorm : 0) |
          (e.storm_type != before.storm_type ? kTouchStormType : 0) |
          (e.ground_fog_height != before.ground_fog_height ? kTouchFogHeight : 0) |
          (e.ground_fog_sparse != before.ground_fog_sparse ? kTouchFogSparse : 0);
      if (cat_on) Request(edit_, edit_climate_, touched);
      else Request(edit_, touched);
    }
    const float fy = y0 + 48 * u + rh * count + 6 * u;
    d->AddLine(ImVec2(x0 + 12 * u, fy), ImVec2(x1 - 12 * u, fy), IM_COL32(201, 183, 122, 64));
    d->AddText(f.ui, 12 * u, ImVec2(x0 + 12 * u, fy + 6 * u), IM_COL32(207, 198, 168, 255), TR(rows[row_].help));
    d->AddText(f.ui, 12 * u, ImVec2(x0 + 12 * u, fy + 24 * u), locked ? kit::kGold : IM_COL32(207, 198, 168, 255),
               locked             ? TR("Classic server: the original game's world. Time, sky and weather stay locked.")
               : status.daybreak  ? TR("Every player sees a change within two seconds. Daybreak: it holds to the round's end.")
               : status.night_ops ? TR("Every player sees a change within two seconds. Night Ops: it holds to the round's end.")
                                : TR("Every player of the match sees a change within two seconds."));
    d->AddText(f.ui, 12 * u, ImVec2(x0 + 12 * u, fy + 40 * u), IM_COL32(207, 198, 168, 255),
               TR("Drag a slider, click a value to type it, or use the arrows \xC2\xB7 F9 or Esc: close"));
    // Ours: the match ended and the server's next map, with everybody in it. Asked twice: it ends the match for all.
    if (lay.skip > 0) {
      const MapSkip skip = CurrentMapSkip();
      const ImVec2 b0(x0 + 12 * u, fy + 60 * u), b1(b0.x + 214 * u, b0.y + 28 * u);
      if (ImGui::GetTime() - skip_asked_ > 5.0) skip_asked_ = -100;
      const bool sure = skip_asked_ > 0 && !skip.coming, hot = !skip.coming && over(b0, b1);
      const char* label = skip.coming ? TR("THE NEXT MAP IS COMING") : sure ? TR("PRESS AGAIN TO END THE MATCH") : TR("SKIP TO THE NEXT MAP (M)");
      d->AddRectFilled(b0, b1, skip.coming ? IM_COL32(18, 22, 14, 80) : sure ? IM_COL32(176, 58, 38, hot ? 255 : 220)
                                                                  : hot ? IM_COL32(201, 183, 122, 90) : IM_COL32(18, 22, 14, 160));
      d->AddRect(b0, b1, skip.coming ? IM_COL32(232, 226, 204, 60) : kit::kGold, 0, 0, u);
      const float size = std::min(12 * u, 12 * u * 202 * u / std::max(1.0f, kit::TextWidth(f.ui_bold, 12 * u, label)));
      d->AddText(f.ui_bold, size, ImVec2((b0.x + b1.x - kit::TextWidth(f.ui_bold, size, label)) * 0.5f, b0.y + 14 * u - size * 0.62f),
                 skip.coming ? IM_COL32(207, 198, 168, 160) : kit::kCream, label);
      const float tx = b1.x + 10 * u, tw = x1 - 12 * u - tx;
      const std::string next = skip.next.empty() ? std::string() : TRF("Next map: {}", bf::reborn::rush::map_said(skip.next));  // ours
      const char* help = TR("Everybody comes along, bots too.");
      const auto fit = [&](const char* text) { return std::min(12 * u, 12 * u * tw / std::max(1.0f, kit::TextWidth(f.ui, 12 * u, text))); };
      d->AddText(f.ui, fit(next.c_str()), ImVec2(tx, b0.y), kit::kCream, next.c_str());
      d->AddText(f.ui, fit(help), ImVec2(tx, b0.y + 15 * u), IM_COL32(207, 198, 168, 255), help);
      if (!skip.coming && ((hot && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) || ImGui::IsKeyPressed(ImGuiKey_M, false))) {
        if (sure) skip_asked_ = -100, SkipMap();
        else skip_asked_ = ImGui::GetTime();
      }
    }
  }

 private:
  Settings edit_;
  ::weathersphere::Climate edit_climate_;  // the preset, temperature and dust as this panel has them
  bool locked_world_dev_done_ = false;     // BF_DEV_WORLD_PANEL_PRESET: chosen
  bool dev_preset_opened_ = false;         // and the panel opened for it
  double edited_at_ = -100, told_at_ = 0;
  double skip_asked_ = -100;  // ours: "Skip to the next map" pressed once
  int row_ = 0, drag_ = -1;
  int typing_ = -1;       // the row whose value is typed in
  std::string typed_;
  float kept_minutes_ = 24.0f;  // a day's length while the time stands still
};

AdminPanel* g_panel = nullptr;

}  // namespace

void NoteJoined(const std::string& address) {
  {
    std::lock_guard lock(g_mutex);
    g_joined = address;
    g_status.classic = false;
    g_skip = MapSkip{}, g_skip_sends = 0;
  }
  if (address.empty()) g_classic_world = false;
  g_joined_near = false;  // ours
  g_joined_reborn = false, g_joined_event = false;  // (the join's SetJoinedReborn and SetJoinedEvent follow)
  if (!address.empty()) StartOnce();
}

void SetClassicWorld(bool classic) {
  g_classic_world = classic;
  REXLOG_INFO("BF world: the joined server is {}", classic ? "Classic: the original game's world, locked"
                                                           : "not Classic: its world as its host says");
}

void SetJoinedReborn(bool reborn) {
  g_joined_reborn = reborn;
  REXLOG_INFO("BF world: the joined server is {}", reborn ? "a Reborn (official) server: its event and custom maps taken"
                                                         : "not an official Reborn server: no event, no custom maps from it");
}

bool JoinedReborn() { return g_joined_reborn.load(); }

void SetJoinedEvent(bool event) {
  g_joined_event = event;
  if (event)
    REXLOG_INFO("BF world: the joined server runs the Christmas event (listed so by the main backend): its event taken");
}

bool JoinedEvent() { return g_joined_event.load(); }

void SetJoinedNear(bool near_by) { g_joined_near = near_by; }
bool JoinedNear() { return g_joined_near.load(); }

std::string JoinedHost() {
  std::lock_guard lock(g_mutex);
  return g_joined;
}

void SetAdminKey(const std::string& key) {
  std::lock_guard lock(g_mutex);
  g_key = key;
}

Status Current() {
  std::lock_guard lock(g_mutex);
  return g_status;
}

void Request(const Settings& settings, const ::weathersphere::Climate& climate, unsigned touched) {
  Request(settings, touched);
  std::lock_guard lock(g_mutex);
  g_request_climate = climate, g_request_has_climate = true;
}

void Request(const Settings& settings, unsigned touched) {
  std::lock_guard lock(g_mutex);
  g_request_has_climate = false;
  // UDP may lose one; a change still going out keeps what it moved (its values are in this one too: the panel's).
  g_request_touched = (g_have_request ? g_request_touched : 0) | (touched & kTouchAll);
  g_request = settings, g_have_request = true, g_request_sends = 3;
  g_back_sends = 0;
}

void BackToNightOps() {
  std::lock_guard lock(g_mutex);
  g_back_sends = 3, g_have_request = false, g_request_touched = 0;
}

MapSkip CurrentMapSkip() {
  std::lock_guard lock(g_mutex);
  return Now() - g_skip_at > 10.0 ? MapSkip{} : g_skip;
}
void SkipMap() {
  static std::mt19937 number{std::random_device{}()};
  std::lock_guard lock(g_mutex);
  g_skip_id = std::max<uint32_t>(1, uint32_t(number())), g_skip_sends = 3;
  g_skip.coming = true;
  REXLOG_INFO("BF world: the admin skips to the next map ({})", g_skip.next);
}

bool AdminPanelOpen() { return g_panel && g_panel->open.load(); }

int OwnPing() { return g_own_ping.load(); }

int PingOf(const std::string& name) {
  if (comms::IsMe(name)) return OwnPing();
  const std::string key = BoardKey(name);
  std::lock_guard lock(g_mutex);
  if (Now() - g_board_at > 10.0) return -1;
  for (const auto& [n, ms] : g_board)
    if (n == key) return ms;
  return -1;
}

bool IsBot(const std::string& name) {
  if (name.rfind("[BOT]", 0) == 0) return true;  // a server from before 20 Nov 2026's untagged bots
  if (name.empty() || comms::IsMe(name)) return false;
  const std::string key = BoardKey(name);
  std::lock_guard lock(g_mutex);
  if (!g_board_complete || Now() - g_board_at > 10.0) return false;
  for (const auto& entry : g_board)
    if (entry.first == key) return false;
  return true;
}

}  // namespace bf1943::world

namespace bf1943 {
void CreateWorldAdminPanel(rex::ui::ImGuiDrawer* drawer) {
  if (!world::g_panel) world::g_panel = new world::AdminPanel(drawer);  // lives for the session
}
}  // namespace bf1943
