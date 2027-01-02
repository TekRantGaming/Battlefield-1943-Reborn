// Our Create Private Match (docs/MENUS-PLAN.md section 7). On the Xbox 360 the host's console asked EA for a game it
// hosted; on PC a match needs a dedicated server, so the player's game starts one of our own on this PC: the same
// bf1943.exe with --server, headless and hidden, on a loopback address of its own (127.0.0.11, as the server package's
// first server), with our GameManager host inside it (gm_host.cpp) on UDP 18300 (or the next free port). The host
// registers it with the main backend, not listed; our menu then joins it as the server browser joins a server
// (game_menu.cpp), and friends join it by Direct connect with the address its page copies. The server ends with the
// player's game (bf_gm_parent_pid) or when the player leaves the match.

#include <random>

#include "private_match.h"
#include <bf/reborn/air_levels.h>  // ours
#include <bf/reborn/arran.h>  // ours
#include <bf/reborn/large_conquest.h>  // ours
#include <bf/reborn/rush_layout.h>  // ours
#include "careers.h"
#include "lang.h"
#include "player_limits.h"
#include "world_sync.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <mutex>
#include <sstream>
#include <string>

#include <bf/reborn/christmas_host.h>  // ours: the Christmas event in a match of this PC
#include <bf/reborn/match_address.h>  // ours: match_address
#include <rex/cvar.h>
#include <rex/logging.h>

#include "server_list.h"  // JsonField; winsock2.h

#if !defined(_WIN32)
#include <netinet/in.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <sys/resource.h>  // setpriority (the benchmark's server)
#include <unistd.h>        // sysconf
#include <fcntl.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>  // _NSGetExecutablePath
#endif

extern char** environ;
#endif

REXCVAR_DECLARE(bool, server);
REXCVAR_DECLARE(std::string, bf_backend_registry);
namespace bf1943 {
void StartCareerKeeper(const std::string& registry);  // game_menu.cpp
int TickRate();  // tick_rate.cpp
}
REXCVAR_DECLARE(std::string, bf_online_host);

namespace bf1943 {
namespace {
namespace fs = std::filesystem;

struct State {
  std::mutex mutex;
  fs::path game, user;
#if defined(_WIN32)
  HANDLE process = nullptr;
#else
  pid_t pid = 0;
  int exit_code = -1;  // the server's exit code once Running() reaped it (-1: none yet, or taken)
#endif
  uint16_t port = 0;
  // The match's settings, to start it again after a fault (RestartAfterExitLocked), and the restarts so far.
  PrivateMatchOptions options;
  bool have_options = false;
  int restarts = 0;
  std::vector<std::chrono::steady_clock::time_point> restart_times;
} g;

std::atomic<uint64_t> g_self{0};  // ip << 16 | port, network order; 0: none

fs::path MatchDir() { return g.user / "private_match"; }

// One of the server sizes (player_limits.h), the nearest at or under the one asked for.
int MatchSize(int size) {
  int pick = kServerSizes[0];
  for (const int s : kServerSizes)
    if (s <= size) pick = s;
  return pick;
}

// A rotation entry's map without its Reborn Operations time ("wake:night" is wake; "custom:id:plain" is custom:id).
std::string MapOnly(const std::string& entry) {
  const size_t colon = entry.rfind(':');
  if (colon == std::string::npos) return entry;
  if (entry.rfind("custom:", 0) == 0 && colon <= 6) return entry;
  return entry.substr(0, colon);
}

const char* LevelOf(const std::string& key) {
  if (key == "guadalcanal") return "Levels/Guadal_Canal";
  if (key == "iwo") return "Levels/Iwo_Jima_s";
  if (key == "coral") return "Levels/Coral_sea";
  if (const auto* air = bf::reborn::air_levels::of_key(key)) return air->level;  // ours
  if (key == bf::reborn::large_conquest::kKey) return bf::reborn::large_conquest::kLevel;  // ours
  if (const auto* arran = bf::reborn::arran::way_of_key(key)) return arran->level;  // ours
  for (const auto& m : bf::reborn::rush::kMaps)  // ours
    if (key == m.key) return m.level;
  if (key.rfind("custom:", 0) == 0) {  // a custom map (custom_maps.cpp): Levels/Custom_<id>
    static thread_local std::string level;
    level = "Levels/Custom_" + key.substr(7);
    return level.c_str();
  }
  return "Levels/Wake_island_s";
}

// Test runs (BF_LOOPBACK_ONLY=1, tools\run_game.ps1): the match listens on 127.0.0.1 only, as the tests' own sockets,
// so Windows Firewall never asks on an unattended PC.
bool LoopbackOnly() {
  const char* v = std::getenv("BF_LOOPBACK_ONLY");
  return v && *v == '1';
}

// The loopback address a test run's match listens on: the backend's own when it has one of its own (a test backend
// on 127.0.0.120, say), else 127.0.0.1. The game takes a match registered at 127.0.0.1 for one on the backend's own
// machine and sends to the backend's address instead (18 Nov 2026: every test join of a match hosted from the game
// went to 127.0.0.120:18300, where nothing listened, and timed out); a match on the backend's address is reached as
// registered. Players' matches listen on every address and register their own, so never meet this.
std::string LoopbackListenAddress(const std::string& registry) {
  const std::string host = registry.substr(0, registry.rfind(':'));
  in_addr a{};
  if (inet_pton(AF_INET, host.c_str(), &a) == 1 && (ntohl(a.s_addr) >> 24) == 127) return host;
  return "127.0.0.1";
}

#if defined(_WIN32)
// Ours: whether any program of this PC has this UDP port, at whatever address. To try the port is not enough: where one program has it
// at every address, another may still take it at 127.0.0.1, and gets all that is sent there. On 1 January 2027 a test's match took a
// player's own match that way: it stood still for 30 s and was lost.
bool PortHeld(uint16_t port) {
  using Table = DWORD(WINAPI*)(void*, DWORD*, BOOL, ULONG, int, ULONG);
  static const Table table = [] {
    const HMODULE dll = LoadLibraryW(L"iphlpapi.dll");
    return dll ? reinterpret_cast<Table>(reinterpret_cast<void*>(GetProcAddress(dll, "GetExtendedUdpTable"))) : nullptr;
  }();
  if (!table) return false;
  std::vector<uint8_t> rows(16384);
  for (int tries = 0; tries < 4; ++tries) {
    DWORD size = DWORD(rows.size());
    const DWORD r = table(rows.data(), &size, FALSE, AF_INET, 0 /* UDP_TABLE_BASIC: a count, then address and port of each */, 0);
    if (r == ERROR_INSUFFICIENT_BUFFER) {
      rows.resize(size + 4096);
      continue;
    }
    if (r != NO_ERROR) return false;
    DWORD count = 0, row[2];
    std::memcpy(&count, rows.data(), 4);
    for (DWORD i = 0; i < count && 4 + (i + 1) * 8 <= rows.size(); ++i) {
      std::memcpy(row, rows.data() + 4 + i * 8, 8);
      if (ntohs(uint16_t(row[1])) == port) return true;
    }
    return false;
  }
  return false;
}
#endif

// A UDP port nothing on this PC holds (18300, else the next nine): a server package's servers may run here too.
uint16_t FreePort() {
  for (uint16_t port = 18300; port < 18310; ++port) {
#if defined(_WIN32)
    if (PortHeld(port)) continue;  // ours
#endif
#if defined(_WIN32)
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return 18300;
    BOOL exclusive = TRUE;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
#else
    const int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s < 0) return 18300;
#endif
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(LoopbackOnly() ? INADDR_LOOPBACK : INADDR_ANY);
    const bool free = bind(s, reinterpret_cast<const sockaddr*>(&a), sizeof(a)) == 0;
#if defined(_WIN32)
    closesocket(s);
#else
    close(s);
#endif
    if (free) return port;
  }
  return 18300;
}

// The server's command line after the program, for both platforms. `quoted`: the value goes in quotes on Windows'
// one line (paths and names with spaces); Linux passes each as its own argument and needs none.
struct Arg {
  std::string flag, value;
  bool quoted = false;
};

#if defined(_WIN32)
// The loopback address the server's own game socket takes (UDP 1003): 127.0.0.11, as the server package's first server,
// unless something on this PC holds that already (a server package's servers run on 127.0.0.11 and up: the Hetzner
// box's live official servers, 25 Nov 2026), then the first free one from 127.0.0.51. Each is bound alone,
// exclusively, and let go at once.
std::string ServerLoopbackAddress() {
  auto free = [](uint32_t host) {
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return false;
    BOOL exclusive = TRUE;
    setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&exclusive), sizeof(exclusive));
    sockaddr_in a{};
    a.sin_family = AF_INET, a.sin_port = htons(1003), a.sin_addr.s_addr = htonl(host);
    const bool ok = bind(s, reinterpret_cast<const sockaddr*>(&a), sizeof(a)) == 0;
    closesocket(s);
    return ok;
  };
  auto text = [](uint32_t h) { return fmt::format("{}.{}.{}.{}", h >> 24, (h >> 16) & 255, (h >> 8) & 255, h & 255); };
  if (free(0x7F00000Bu)) return "127.0.0.11";
  for (uint32_t h = 0x7F000033u; h < 0x7F000064u; ++h)
    if (free(h)) {
      REXLOG_INFO("BF private match: 127.0.0.11 is held on this PC (a server's): our server takes {}", text(h));
      return text(h);
    }
  return "127.0.0.11";
}

std::wstring Wide(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  std::wstring w(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
  return w;
}

// This process's environment for the server, without our test settings (BF_*: the developer pad, the join driver, a
// test's own loopback address), plus the server's own loopback address and a window that never takes the focus.
std::wstring ServerEnvironment(const bf::reborn::MatchAddress& loopback, int backend_port = 0) {
  std::wstring block;
  if (wchar_t* env = GetEnvironmentStringsW()) {
    for (const wchar_t* at = env; *at; at += wcslen(at) + 1) {
      const std::wstring entry = at;
      const bool test_setting = _wcsnicmp(entry.c_str(), L"BF_", 3) == 0;
#if defined(BF_DEV_TOOLS)
      // A server's own test aid (BF_DEV_MOVE_SPAWNS: the vehicles' night lamps test hosts a LAN match whose US carrier
      // spawns are moved to the airfield's flag; BF_BOTS and BF_BOT_*: the bots' tests) goes to the server too.
      const bool for_server = _wcsnicmp(entry.c_str(), L"BF_DEV_MOVE_SPAWNS", 18) == 0 ||
                              _wcsnicmp(entry.c_str(), L"BF_BOTS=", 8) == 0 ||
                              _wcsnicmp(entry.c_str(), L"BF_DEV_EVENT_RAMP=", 18) == 0 ||  // Night Ops' build, fast
                              _wcsnicmp(entry.c_str(), L"BF_DEV_MOVE_LOW_PORTS=", 22) == 0 ||  // under Wine (0.4.8.6)
                              _wcsnicmp(entry.c_str(), L"BF_DEV_DEADOBJ_TEST=", 20) == 0 ||  // a fault: the restart test
                              _wcsnicmp(entry.c_str(), L"BF_DEV_LOOPBACK_CUT=", 20) == 0 ||  // ours: a VPN (cut_loopback.cpp)
                              _wcsnicmp(entry.c_str(), L"BF_DEV_SQUAD_AS=", 16) == 0 ||  // squads' tests (squads.cpp)
                              _wcsnicmp(entry.c_str(), L"BF_DEV_STORM_WANDER=", 20) == 0 ||  // D522's timer, short
                              _wcsnicmp(entry.c_str(), L"BF_DEV_CTF_NEAR=", 16) == 0 ||  // Capture the Flag's (ctf.cpp)
                              _wcsnicmp(entry.c_str(), L"BF_DEV_CTF_NEAR_TEAM=", 21) == 0 ||  // (for one team's soldier)
                              _wcsnicmp(entry.c_str(), L"BF_DEV_CTF_OWN_DROPPED=", 23) == 0 ||  // its return's test
                              _wcsnicmp(entry.c_str(), L"BF_BENCH_EXPLODE=", 17) == 0 ||  // the props blown up on cue
                              _wcsnicmp(entry.c_str(), L"BF_BENCH_DIR=", 13) == 0 ||      // (bench_explode.cpp, D528)
                              _wcsnicmp(entry.c_str(), L"BF_DEV_HUMANS_TEAM=", 19) == 0 ||  // the player's side (team_balance.cpp)
                              _wcsnicmp(entry.c_str(), L"BF_DEV_LEVEL_ARCHIVE=", 21) == 0 ||  // ours: a level made by a test
                              _wcsnicmp(entry.c_str(), L"BF_DEV_BOSS_", 12) == 0 ||  // ours: the event's rounds, short
                              _wcsnicmp(entry.c_str(), L"BF_DEV_RUSH_", 12) == 0 ||  // ours: Rush, a base or an armed station
                              _wcsnicmp(entry.c_str(), L"BF_DEV_CORAL_MINUTES=", 21) == 0 ||
                              _wcsnicmp(entry.c_str(), L"BF_DEV_PRESENTS_MINUTES=", 24) == 0 ||
                              _wcsnicmp(entry.c_str(), L"BF_DEV_CHRISTMAS_MUSIC=", 23) == 0 ||
                              _wcsnicmp(entry.c_str(), L"BF_DEV_ROTATE_EVERY=", 20) == 0 ||
                              _wcsnicmp(entry.c_str(), L"BF_BOT_", 7) == 0;
#else
      const bool for_server = false;
#endif
      if ((test_setting && !for_server) || _wcsnicmp(entry.c_str(), L"SDL_WINDOW_ACTIVATE_WHEN_SHOWN=", 31) == 0)
        continue;
      block += entry;
      block += L'\0';
    }
    FreeEnvironmentStringsW(env);
  }
  const std::wstring addr = L"BF_LOOPBACK_ADDR=" + Wide(loopback.address);
  for (const wchar_t* add : {L"BF_LOOPBACK_ONLY=1", addr.c_str(), L"SDL_WINDOW_ACTIVATE_WHEN_SHOWN=0"}) {
    block += add;
    block += L'\0';
  }
  if (loopback.shift) {  // ours: beside a VPN, and port 1003 is held (match_address.h)
    block += L"BF_LOOPBACK_SHIFT=" + std::to_wstring(loopback.shift);
    block += L'\0';
  }
  // A match with its own backend: the server's connects to the usual backend ports moved to it too, as the game's
  // are (socket_fixes.cpp BF_BACKEND_PORTS; stripped with the other BF_ settings above, they would reach whatever
  // backend holds the usual ports on this PC: on a server host, the real one).
  if (backend_port > 0) {
    block += L"BF_BACKEND_PORTS=" + std::to_wstring(backend_port);
    block += L'\0';
  }
  block += L'\0';
  return block;
}

bool Running() { return g.process && WaitForSingleObject(g.process, 0) == WAIT_TIMEOUT; }

void StopLocked() {
  if (!g.process) return;
  if (Running()) careers::AskToFlush({MatchDir() / "user"});  // what was earned in the last seconds
  TerminateProcess(g.process, 0);
  WaitForSingleObject(g.process, 5000);
  CloseHandle(g.process);
  g.process = nullptr;
  REXLOG_INFO("BF private match: our server stopped");
}

std::wstring CommandLine(const std::string& exe, const std::vector<Arg>& args) {
  std::string line = "\"" + exe + "\"";
  for (const Arg& a : args) {
    line += " " + a.flag;
    // Backslashes at the end count twice before the closing quote (ours): a game in the top folder of a drive, "D:\", took
    // the rest of the line with it, and the server did not start.
    const std::string ends(a.value.size() - (a.value.find_last_not_of('\\') + 1), '\\');
    if (!a.value.empty() || a.quoted) line += "=" + (a.quoted ? "\"" + a.value + ends + "\"" : a.value);
  }
  return Wide(line);
}
#else
// This program, as the kernel started it (an AppImage's run copy included: its libraries' path is in the environment
// we pass on).
std::string OwnExecutable() {
  std::error_code ec;
#if defined(__APPLE__)
  char buffer[4096];
  uint32_t size = sizeof(buffer);
  if (_NSGetExecutablePath(buffer, &size) != 0) return std::string();
  const fs::path p = fs::canonical(buffer, ec);
#else
  const fs::path p = fs::read_symlink("/proc/self/exe", ec);
#endif
  return ec ? std::string() : p.string();
}

// As Windows' ServerEnvironment: ours without the test settings, plus the server's loopback address.
std::vector<std::string> ServerEnvironment(const bf::reborn::MatchAddress& loopback, int backend_port = 0) {
  std::vector<std::string> env;
  for (char** at = environ; at && *at; ++at) {
    const std::string entry = *at;
#if defined(BF_DEV_TOOLS)
    if (entry.rfind("BF_DEV_LOOPBACK_CUT=", 0) == 0) env.push_back(entry);  // ours: a VPN (cut_loopback.cpp)
#endif
    if (entry.rfind("BF_", 0) == 0 || entry.rfind("SDL_WINDOW_ACTIVATE_WHEN_SHOWN=", 0) == 0) continue;
    env.push_back(entry);
  }
  for (const char* add : {"BF_LOOPBACK_ONLY=1", "SDL_WINDOW_ACTIVATE_WHEN_SHOWN=0"})
    env.push_back(add);
  env.push_back("BF_LOOPBACK_ADDR=" + loopback.address);  // ours: 127.0.0.11, or beside a VPN 127.0.0.1 (match_address.h)
  if (loopback.shift) env.push_back("BF_LOOPBACK_SHIFT=" + std::to_string(loopback.shift));
  // A match with its own backend (the map editor app's): the server's connects to the usual backend ports moved to it
  // too, as on Windows (socket_fixes.cpp BF_BACKEND_PORTS; stripped with the other BF_ settings above).
  if (backend_port > 0) env.push_back("BF_BACKEND_PORTS=" + std::to_string(backend_port));
  return env;
}

bool Running() {
  if (g.pid <= 0) return false;
  int status = 0;
  const pid_t r = waitpid(g.pid, &status, WNOHANG);
  if (r == 0) return true;
  if (r == g.pid) {
    REXLOG_INFO("BF private match: our server ended ({} {})", WIFSIGNALED(status) ? "signal" : "exit code",
                WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status));
    g.pid = 0;
    g.exit_code = WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
  }
  return false;
}

// SIGTERM, up to 5 s (as Windows' wait), then SIGKILL; always reaped.
void StopLocked() {
  if (g.pid <= 0) return;
  careers::AskToFlush({MatchDir() / "user"});  // what was earned in the last seconds
  kill(g.pid, SIGTERM);
  for (int i = 0; i < 50; ++i) {
    if (waitpid(g.pid, nullptr, WNOHANG) == g.pid) {
      g.pid = 0;
      REXLOG_INFO("BF private match: our server stopped");
      return;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  kill(g.pid, SIGKILL);
  waitpid(g.pid, nullptr, 0);
  g.pid = 0;
  REXLOG_INFO("BF private match: our server stopped (killed after 5 s)");
}
#endif

std::string Clean(const std::string& s) {
  std::string out;
  for (char c : s)
    if (c != '"' && c != '\\' && static_cast<unsigned char>(c) >= 0x20) out += c;
  return out.substr(0, 40);
}
}  // namespace

void NotePrivateMatchPaths(const fs::path& game, const fs::path& user) {
  std::lock_guard lock(g.mutex);
  g.game = game, g.user = user;
  // The player's careers (game_menu.cpp): known to the backend while the game runs, and what matches played here without the
  // internet have to tell it.
  static bool sent = false;
  if (sent || EditorApp()) return;
  sent = true;
  std::string registry = REXCVAR_GET(bf_backend_registry);
  if (registry.empty()) registry = REXCVAR_GET(bf_online_host) + ":18250";
  if (registry != "off" && (!LoopbackOnly() || registry.rfind("127.", 0) == 0))
    StartCareerKeeper(registry);
}
bool PrivateMatchRuns() {
  std::lock_guard lock(g.mutex);
  return Running();
}
fs::path PrivateMatchUserDir() {
  std::lock_guard lock(g.mutex);
  return g.user.empty() ? fs::path() : MatchDir() / "user";
}

bool StartLocked(const PrivateMatchOptions& o, std::string* why);

bool StartPrivateMatch(const PrivateMatchOptions& o, std::string* why) {
  std::lock_guard lock(g.mutex);
  StopLocked();
  g.options = o, g.have_options = true, g.restarts = 0, g.restart_times.clear();
#if defined(BF_DEV_TOOLS)
  // Ours, tests: the next LAN match from Custom Match is the Christmas event, on "all" its maps or the ones named.
  if (const char* v = std::getenv("BF_DEV_PM_CHRISTMAS"); v && *v && o.lan && o.maps_dir.empty()) {
    g.options.christmas = true, g.options.maps.clear();
    std::istringstream in(v);
    for (std::string map; std::getline(in, map, ',');)
      if (map != "all") g.options.maps.push_back(map);
#if defined(_WIN32)
    _putenv_s("BF_DEV_PM_CHRISTMAS", "");
#endif
  }
#endif
  // A new match: Reborn Operations' deck and round from an earlier one are not this one's (a restart keeps the deck).
  std::error_code ec;
  if (!g.user.empty()) fs::remove(MatchDir() / "user" / "rotation_deck.txt", ec);
  return StartLocked(g.options, why);
}

// The server ended. Exit code 3 is a server whose crash guards passed over damage ending at a round's end so that it
// is started again (server_rotation.cpp, bf_server_restart_when_damaged): it is, with the same settings and port, so
// the host's game and its friends join it again within seconds. At most three times in ten minutes: a fault that comes
// back at once ends the match instead.
void RestartAfterExitLocked(int code) {
  REXLOG_INFO("BF private match: our server ended (exit code {})", code);
  if (code != 3 || !g.have_options) return;
  const auto now = std::chrono::steady_clock::now();
  std::erase_if(g.restart_times, [&](auto t) { return now - t > std::chrono::minutes(10); });
  if (g.restart_times.size() >= 3) {
    REXLOG_WARN("BF private match: the server ended for a fault again (three restarts in ten minutes): not started again");
    return;
  }
  g.restart_times.push_back(now);
  PrivateMatchOptions o = g.options;
  o.port = g.port;
  std::string why;
  if (StartLocked(o, &why)) {
    ++g.restarts;
    REXLOG_INFO("BF private match: the server ended to clear a fault: started again on UDP {} (restart {})", g.port, g.restarts);
  } else {
    REXLOG_WARN("BF private match: the server ended to clear a fault and could not start again: {}", why);
  }
}

#if defined(_WIN32)
// The priorities Windows gives a program, the lowest first.
struct PriorityClass {
  DWORD flag;
  const char* name;
};
constexpr PriorityClass kPriorities[] = {
    {IDLE_PRIORITY_CLASS, "idle"},     {BELOW_NORMAL_PRIORITY_CLASS, "below normal"},
    {NORMAL_PRIORITY_CLASS, "normal"}, {ABOVE_NORMAL_PRIORITY_CLASS, "above normal"},
    {HIGH_PRIORITY_CLASS, "high"},     {REALTIME_PRIORITY_CLASS, "real time"},
};
const PriorityClass& PriorityOf(HANDLE process) {
  const DWORD flag = GetPriorityClass(process);
  for (const PriorityClass& p : kPriorities)
    if (p.flag == flag) return p;
  return kPriorities[2];  // it did not say: what a program has that nobody changed
}
#endif

bool StartLocked(const PrivateMatchOptions& asked, std::string* why) {
  // Ours: the Christmas event brings its own rounds, each with its time, and a world with weather (christmas_host.h).
  PrivateMatchOptions o = asked;
  if (o.christmas) {
    o.maps = bf::reborn::christmas_host::rotation(asked.maps);
    o.event = 3, o.rotation_times = "plain,dawn", o.rotation_style = "list";
    o.weather_system = true, o.dynamic_storm = false, o.day_night = false;
    o.mode.clear(), o.weather_preset.clear();
  }
  StopLocked();
  if (g.game.empty() || g.user.empty()) {
    if (why) *why = TR("The game's folders are not known yet.");
    return false;
  }
  std::error_code ec;
  fs::create_directories(MatchDir() / "user", ec);
  careers::TakeLeftovers(MatchDir() / "user");
  fs::remove(MatchDir() / "status.json", ec);
  fs::remove(MatchDir() / "user" / "current_map.txt", ec);
  fs::remove(MatchDir() / "user" / "rotation_event.txt", ec);  // the round pair the new run writes (gm_host.cpp reads it)
  // The Christmas modes' switches the benchmark writes for its Christmas scenes (benchmark.cpp ModeFiles): never left
  // on for the next match, even after a run that ended in a crash.
  // Ours: with Capture the Flag's, and written again for a match that is the event.
  bf::reborn::christmas_host::remove_modes(MatchDir() / "user");
  if (o.christmas) bf::reborn::christmas_host::write_modes(MatchDir() / "user");
#if defined(_WIN32)
  wchar_t exe_w[MAX_PATH * 2] = {};
  GetModuleFileNameW(nullptr, exe_w, DWORD(std::size(exe_w)));
  const std::string exe = fs::path(exe_w).string();
  const uint32_t own_pid = GetCurrentProcessId();
#else
  const std::string exe = OwnExecutable();
  if (exe.empty()) {
    if (why) *why = TR("The game could not find its own program to start the server.");
    return false;
  }
  const uint32_t own_pid = uint32_t(getpid());
#endif
  std::string registry = REXCVAR_GET(bf_backend_registry);
  if (registry.empty()) registry = REXCVAR_GET(bf_online_host) + ":18250";
  // A LAN match counts too (careers.cpp): its server asks the main backend itself, when there is one to reach. A test on
  // loopback addresses never goes further than those.
  std::string careers = o.lan && (!o.local || o.offline) && o.careers_backend != "off" ? o.careers_backend : std::string();
  if (LoopbackOnly() && careers.rfind("127.", 0) != 0) careers.clear();
  // The match's own backend, in its own process (lan_backend.cpp): its registry 9 above its FESL port.
  if (o.lan) registry = "127.0.0.1:" + std::to_string(o.lan_port > 0 ? o.lan_port + 9 : 18250);
  std::string rotation;
  for (const auto& m : o.maps) rotation += (rotation.empty() ? "" : ",") + m;
  if (rotation.empty()) rotation = "wake";
  g.port = o.port ? o.port : FreePort();
  const std::string first = o.maps.empty() ? "wake" : MapOnly(o.maps.front());
  const fs::path dir = MatchDir();
  // A key of this match's own: the server takes this game, which shows it, for an admin of its world.
  std::string admin_key;
  {
    std::random_device rd;
    for (int i = 0; i < 4; ++i) admin_key += fmt::format("{:08x}", uint32_t(rd()));
  }
  world::SetAdminKey(admin_key);
  std::vector<Arg> args = {
      {"--game_data_root", g.game.string(), true},
      {"--user_data_root", (dir / "user").string(), true},
      {"--levels_from", (g.user / "cache" / "levels").string(), true},  // ours: a level is made once for the server and this game (level_making.h)
      {"--log_file", (dir / "server.log").string(), true},
      {"--fullscreen", "false"},
      {"--window_start", "hidden"},
      {"--server", ""},
      {"--cl", std::string("-dedicated -level ") + LevelOf(first), true},
      {"--bf_map_rotation", rotation},
      {"--bf_round_end_delay", "45"},
      // At the rate this game runs at: its own game joins it without starting again.
      {"--bf_tick_rate", std::to_string(o.tick ? o.tick : TickRate())},
      // Its size (24, 32 or 64): the players the backend sends it and the room its bots fill (bots.cpp), as a
      // dedicated server's --bf_gm_max_players from the server manager.
      {"--bf_gm_max_players", std::to_string(MatchSize(o.size))},
      {"--bf_bots", std::to_string(std::clamp(o.bots, 0, MatchSize(o.size)))},
      {"--bf_world_event", std::to_string(std::clamp(o.event, 0, 3))},
      // Bots at once (0.4.8.9): the dedicated servers' 75 s wait after a start is for players coming back after a crash
      // restart; a match hosted here is played the moment it starts, often by its host alone with bots.
      {"--bf_bots_start_grace", "0"},
      {"--bf_gm_backend", registry},
      {"--bf_gm_listen", (LoopbackOnly() ? LoopbackListenAddress(registry) : std::string("0.0.0.0")) + ":" + std::to_string(g.port)},
      {"--bf_gm_name", Clean(o.name.empty() ? std::string("Private match") : o.name), true},
      // Never in a test run: the router is the PC owner's (and a loopback host has nothing to forward).
      // Hosted from a player's game: said in the description's first words (server_list.h kPlayerHostTag).
      {"--bf_gm_description", "[player host]", true},
      {"--bf_gm_listed", o.listed && !o.lan ? "true" : "false"},
      {"--bf_gm_upnp", o.upnp && !o.lan && !LoopbackOnly() ? "true" : "false"},
      // Its idle job threads look for work every 20 ms (a job posted wakes them at once), as the server manager's.
      {"--job_wait_floor_ms", "20"},
  };
  if (o.lan) args.push_back({"--bf_lan_backend", "true"});
  if (!careers.empty()) args.push_back({"--bf_careers_backend", careers});
  // The map editor app's match: its backend answers this PC only, on ports of its own (lan_backend.cpp).
  // Test runs and the map editor (BF_LOOPBACK_ONLY, bf1943-editor.exe sets it) too: its LAN backend listened on every
  // address (TCP 18241, UDP 18250) and made Windows add a firewall rule pair for each new program path (slice 16).
  if (o.lan && (o.local || LoopbackOnly())) args.push_back({"--bf_lan_backend_local", "true"});
  if (o.lan && o.lan_port > 0) args.push_back({"--bf_lan_backend_port", std::to_string(o.lan_port)});
  // The map editor's match (map_editor.cpp): this game's maps folder and the editor's reload requests.
  if (!o.maps_dir.empty()) args.push_back({"--bf_maps_dir", o.maps_dir, true});
  if (!o.editor_control.empty()) args.push_back({"--bf_editor_control", o.editor_control, true});
  if (!o.benchmark_dir.empty()) args.push_back({"--bf_benchmark_dir", o.benchmark_dir, true});
  for (const auto& [flag, value] : o.extra) args.push_back({flag, value, value.find(' ') != std::string::npos});  // ours: a path in quotes
  if (!o.password.empty()) args.push_back({"--bf_gm_password", Clean(o.password), true});
  // Reborn Operations (0.4.8.9): the server's rotation deals each round's map and time (server_rotation.cpp), as the
  // server manager's --bf_rotation_times and --bf_rotation_style; gm_host.cpp switches the world from its pair file.
  if (o.event == 3) {
    args.push_back({"--bf_rotation_times", o.rotation_times.empty() ? std::string("night,dawn") : o.rotation_times});
    args.push_back({"--bf_rotation_style", o.rotation_style.empty() ? std::string("deck") : o.rotation_style});
  }
  const auto number = [](float v) {  // as a stream writes it (the command line before Linux hosting)
    std::ostringstream out;
    out << v;
    return out.str();
  };
  for (Arg a : std::initializer_list<Arg>{
           {"--bf_world_day_night", o.day_night ? "true" : "false"},
           {"--bf_world_time", number(o.time)},
           {"--bf_world_day_minutes", number(o.day_minutes)},
           {"--bf_world_cloud_cover", number(o.cloud_cover)},
           {"--bf_world_cloud_rate", number(o.cloud_rate)},
           {"--bf_world_weather", number(o.weather)},
           {"--bf_world_fog", number(o.fog)},
           {"--bf_world_ground_fog", number(o.ground_fog)},
           {"--bf_world_wind", number(o.wind)},
           {"--bf_world_cloud_height", number(o.cloud_height)},
           {"--bf_world_dynamic_storm", o.dynamic_storm ? "true" : "false"},
           {"--bf_world_storm_type", std::to_string(std::clamp(o.storm_type, 0, 1))},  // D224
           {"--bf_world_weather_system", o.weather_system ? "true" : "false"},        // D254
           {"--bf_world_weather_preset", o.weather_preset.empty() ? "none" : o.weather_preset},  // by category (13 Dec 2026)
           {"--bf_world_temperature", number(o.temperature)},
           {"--bf_world_dust", number(o.dust)},
           // As the server manager's: 0 automatic (the map's own scaled to the size), -1 the map's own (match_rules.cpp).
           {"--bf_match_tickets", o.tickets > 0 ? std::to_string(std::min(o.tickets, 9999)) : o.tickets < 0 ? "-1" : "0"},
           {"--bf_match_time_limit", std::to_string(std::clamp(o.time_limit, 0, 600))},
           {"--bf_match_mode", o.mode == "ctf" ? "ctf" : "conquest"},                  // D322
           {"--bf_ctf_captures", std::to_string(std::clamp(o.captures, 1, 99))},
           {"--bf_match_christmas", o.christmas ? "true" : "false"},  // ours
           {"--bf_world_admin_key", admin_key},
           {"--bf_gm_status_file", (dir / "status.json").string(), true},
           {"--bf_gm_parent_pid", std::to_string(own_pid)},
       })
    args.push_back(std::move(a));
#if defined(_WIN32)
  std::wstring command = CommandLine(exe, args);
  std::wstring environment = ServerEnvironment(bf::reborn::match_address(ServerLoopbackAddress()), o.lan && o.lan_port > 0 ? o.lan_port : 0);
  const std::wstring work = fs::path(exe).parent_path().wstring();
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESHOWWINDOW;
  si.wShowWindow = SW_HIDE;
  PROCESS_INFORMATION pi{};
  // The server gets the priority of the game beside it. The game runs one step above normal while it draws
  // (port/app/src/bind_render.cpp), Windows gives a new program normal priority, and one step below the game the server
  // got no processor on a PC with three cores: the match stood still for up to 2.4 s. It is never above the game, and
  // the match's own setting puts it below normal as before.
  const PriorityClass& game_has = PriorityOf(GetCurrentProcess());
  const bool lowered = o.below_normal && &game_has > &kPriorities[1];
  const PriorityClass& wanted = lowered ? kPriorities[1] : game_has;
  if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT | wanted.flag,
                      environment.data(), work.c_str(),
                      &si, &pi)) {
    if (why) *why = TRF("The server could not start (error {}).", GetLastError());
    REXLOG_WARN("BF private match: the server did not start (error {})", GetLastError());
    return false;
  }
  CloseHandle(pi.hThread);
  g.process = pi.hProcess;
  const uint32_t server_pid = pi.dwProcessId;
  const PriorityClass& got = PriorityOf(pi.hProcess);
  const char* const because = lowered ? "this match's setting" : "the same as the game's";
  if (&got == &wanted)
    REXLOG_INFO("BF private match: the server's priority is {}: {}", got.name, because);
  else
    REXLOG_WARN("BF private match: the server's priority is {}: Windows did not give it {}, {}", got.name, wanted.name, because);
#else
  std::vector<std::string> argv_text = {exe};
  for (const Arg& a : args) argv_text.push_back(a.value.empty() && !a.quoted ? a.flag : a.flag + "=" + a.value);
  std::vector<std::string> env_text = ServerEnvironment(bf::reborn::match_address("127.0.0.11"), o.lan && o.lan_port > 0 ? o.lan_port : 0);
  std::vector<char*> argv, envp;
  for (auto& t : argv_text) argv.push_back(t.data());
  for (auto& t : env_text) envp.push_back(t.data());
  argv.push_back(nullptr), envp.push_back(nullptr);
  // In the program's folder (as Windows' working folder), its output to /dev/null (it has its own log file).
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_addchdir_np(&actions, fs::path(exe).parent_path().c_str());
  posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
  posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
  posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
  pid_t pid = 0;
  const int err = posix_spawn(&pid, exe.c_str(), &actions, nullptr, argv.data(), envp.data());
  posix_spawn_file_actions_destroy(&actions);
  if (err != 0) {
    if (why) *why = TRF("The server could not start ({}).", std::strerror(err));
    REXLOG_WARN("BF private match: the server did not start ({})", std::strerror(err));
    return false;
  }
  g.pid = pid;
  const uint32_t server_pid = uint32_t(pid);
  if (o.below_normal) setpriority(PRIO_PROCESS, id_t(pid), 5);
  const int game_nice = getpriority(PRIO_PROCESS, 0), server_nice = getpriority(PRIO_PROCESS, id_t(pid));
  REXLOG_INFO("BF private match: the server's priority is nice {}: {}", server_nice,
              server_nice == game_nice ? "the same as the game's" : "this match's setting");
#endif
  REXLOG_INFO("BF private match: our server started (PID {}, maps {}, UDP {}, size {}, {} bots, {}{})", server_pid,
              rotation, g.port, MatchSize(o.size), std::clamp(o.bots, 0, MatchSize(o.size)),
              o.event == 1 ? "Night Ops" : o.event == 2 ? "Daybreak" : o.event == 3 ? "Reborn Operations" : "Classic",
              o.lan ? ", a LAN match with its own backend" : o.upnp && !LoopbackOnly() ? ", router port asked" : "");
  return true;
}

void StopPrivateMatch() {
  SetSelfHostedAddress(0, 0);
  std::lock_guard lock(g.mutex);
  g.have_options = false;  // ended by the player: never started again
  StopLocked();
}

double PrivateMatchServerCpuSeconds() {
  std::lock_guard lock(g.mutex);
#if defined(_WIN32)
  if (!g.process) return -1;
  FILETIME c{}, e{}, k{}, u{};
  if (!GetProcessTimes(g.process, &c, &e, &k, &u)) return -1;
  const auto ticks = [](FILETIME f) { return (uint64_t(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
  return double(ticks(k) + ticks(u)) / 1e7;
#else
  if (g.pid <= 0) return -1;
  // /proc/<pid>/stat's utime and stime (fields 14 and 15, after the name in parentheses).
  std::ifstream stat("/proc/" + std::to_string(g.pid) + "/stat");
  std::string text((std::istreambuf_iterator<char>(stat)), std::istreambuf_iterator<char>());
  const size_t close = text.rfind(')');
  if (close == std::string::npos) return -1;
  std::istringstream in(text.substr(close + 2));
  std::string field;
  uint64_t ticks = 0;
  for (int i = 3; i <= 15 && in >> field; ++i)
    if (i == 14 || i == 15) ticks += std::strtoull(field.c_str(), nullptr, 10);
  return double(ticks) / double(std::max(1L, sysconf(_SC_CLK_TCK)));
#endif
}

PrivateMatchStatus ReadPrivateMatchStatus() {
  PrivateMatchStatus st;
  fs::path file;
  {
    std::lock_guard lock(g.mutex);
#if defined(_WIN32)
    st.running = g.process && WaitForSingleObject(g.process, 0) == WAIT_TIMEOUT;
    if (g.process && !st.running) {
      DWORD code = 0;
      GetExitCodeProcess(g.process, &code);
      CloseHandle(g.process);
      g.process = nullptr;
      RestartAfterExitLocked(int(code));
      st.running = g.process && WaitForSingleObject(g.process, 0) == WAIT_TIMEOUT;
    }
#else
    st.running = Running();
    if (!st.running && g.exit_code >= 0) {
      const int code = g.exit_code;
      g.exit_code = -1;
      RestartAfterExitLocked(code);
      st.running = Running();
    }
#endif
    st.restarts = g.restarts;
    st.port = g.port;
    file = MatchDir() / "status.json";
  }
  std::ifstream in(file);
  if (!in) return st;
  std::stringstream text;
  text << in.rdbuf();
  const std::string json = text.str();
  st.state = JsonField(json, "state");
  st.gid = JsonField(json, "gid");
  st.address = JsonField(json, "address");
  st.map = JsonField(json, "map");
  st.why = JsonField(json, "why");
  st.trouble = JsonField(json, "trouble");  // ours
  st.round_time = JsonField(json, "round_time");
  st.reachable = JsonField(json, "reachable");
  if (st.reachable.empty()) st.reachable = "null";
  st.players = std::atoi(JsonField(json, "players").c_str());
  return st;
}

void SetSelfHostedAddress(uint32_t ip, uint16_t port) {
  g_self = ip && port ? (uint64_t(ip) << 16 | port) : 0;
  if (ip && port) {
    const uint8_t* b = reinterpret_cast<const uint8_t*>(&ip);
    REXLOG_INFO("BF private match: our game reaches its own match at {}.{}.{}.{}:{} through 127.0.0.1", b[0], b[1], b[2],
                b[3], ntohs(port));
  }
}

bool SelfHostedSend(uint32_t& ip, uint16_t port) {
  const uint64_t self = g_self.load(std::memory_order_relaxed);
  if (!self || uint16_t(self & 0xFFFF) != port || uint32_t(self >> 16) != ip) return false;
  ip = htonl(INADDR_LOOPBACK);
  return true;
}

bool SelfHostedReceive(uint32_t& ip, uint16_t port) {
  const uint64_t self = g_self.load(std::memory_order_relaxed);
  if (!self || uint16_t(self & 0xFFFF) != port || ip != htonl(INADDR_LOOPBACK)) return false;
  ip = uint32_t(self >> 16);
  return true;
}

// The address the network's other PCs reach this one at: the local address of a UDP socket pointed at a private
// address (nothing is sent), which is the adapter the network's traffic leaves by.
std::string LanAddress() {
#if defined(_WIN32)
  const SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == INVALID_SOCKET) return {};
#else
  const int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s < 0) return {};
#endif
  std::string out;
  for (const char* target : {"192.168.255.254", "10.255.255.254", "172.31.255.254", "8.8.8.8"}) {
    sockaddr_in to{};
    to.sin_family = AF_INET, to.sin_port = htons(9);
    inet_pton(AF_INET, target, &to.sin_addr);
    sockaddr_in own{};
    socklen_t n = sizeof(own);
    char text[32] = {};
    if (connect(s, reinterpret_cast<sockaddr*>(&to), sizeof(to)) != 0 ||
        getsockname(s, reinterpret_cast<sockaddr*>(&own), &n) != 0)
      continue;
    inet_ntop(AF_INET, &own.sin_addr, text, sizeof(text));
    const std::string ip = text;
    if (ip.empty() || ip.rfind("127.", 0) == 0 || ip == "0.0.0.0") continue;
    // A private address first; a public one only when the PC has no other.
    const bool is_private = ip.rfind("192.168.", 0) == 0 || ip.rfind("10.", 0) == 0 || ip.rfind("172.", 0) == 0 ||
                            ip.rfind("169.254.", 0) == 0;
    if (out.empty() || is_private) out = ip;
    if (is_private) break;
  }
#if defined(_WIN32)
  closesocket(s);
#else
  close(s);
#endif
  return out;
}

}  // namespace bf1943
