// The bot spectator (developer builds; the user, 2 Dec 2026: "a third person view as well as a text block (likely
// upper left corner) showing the bot's thoughts"; docs/superpowers/specs/2026-12-02-bot-spectator-design.md).
//
// BF_BOT_SPECTATE=<port> (tools/pilot_rounds.py --spectate: a hosted test match, the player left on the spawn screen):
// the server sends each bot's thoughts to 127.0.0.1:<port> four times a second (bots.cpp SpectateTick: its name, a
// newline, its lines). This game reads them, finds that bot's soldier in the game's player list (map_players.cpp's
// reading: the manager at 0x82AF3AE4, players +0x98 to +0x9C, a name at +8, the soldier at +0x138, its transform rows
// at +0x3A0: right, up, forward, place at the feet), and the free camera (free_cam.cpp) sits behind and over its
// shoulder. LB / RB: the previous / next bot; Back: the camera flies free (Back again: back to following).

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <imgui.h>
#include <fmt/format.h>
#include <rex/logging.h>
#include <rex/ui/imgui_dialog.h>

#if defined(BF_DEV_TOOLS)
#if defined(_WIN32)
#include <winsock2.h>
#else
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#endif

namespace bf1943 {
bool InMatch();  // auto_join.cpp
}

namespace bf1943::spectate {
#if defined(BF_DEV_TOOLS)
namespace {
using Clock = std::chrono::steady_clock;

uint32_t Load32(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
float LoadF(const uint8_t* base, uint32_t a) {
  const uint32_t u = Load32(base, a);
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
bool Plausible(uint32_t a) { return a >= 0x00100000u && a < 0xFFF00000u && !(a & 3); }

struct Thought {
  std::string text;
  bool placed = false;  // the server's place and heading of it (alive): x, y, z, yaw
  float x = 0, y = 0, z = 0, yaw = 0;
  Clock::time_point at;
};
std::mutex g_mutex;
std::map<std::string, Thought> g_thoughts;  // by bot name
std::string g_name;                         // the bot followed
bool g_following = true;
#if defined(_WIN32)
SOCKET g_sock = INVALID_SOCKET;
#else
int g_sock = -1;
#endif

int Port() {
  static const int port = [] {
    const char* v = std::getenv("BF_BOT_SPECTATE");
    return v && *v ? std::atoi(v) : 0;
  }();
  return port;
}

void Receive() {
  if (!Port()) return;
  static bool open = false;
  if (!open) {
    open = true;
#if defined(_WIN32)
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    g_sock = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in at{};
    at.sin_family = AF_INET, at.sin_port = htons(uint16_t(Port())), at.sin_addr.s_addr = htonl(0x7F000001);
    if (bind(g_sock, reinterpret_cast<sockaddr*>(&at), sizeof(at)) != 0)
      REXLOG_WARN("BF spectator: port {} could not be bound", Port());
#if defined(_WIN32)
    u_long nonblocking = 1;
    ioctlsocket(g_sock, FIONBIO, &nonblocking);
#else
    fcntl(g_sock, F_SETFL, O_NONBLOCK);
#endif
    REXLOG_INFO("BF spectator: the bots' thoughts on port {}", Port());
  }
  char buf[1500];
  int n;
  const auto now = Clock::now();
  std::lock_guard lock(g_mutex);
  while ((n = int(recv(g_sock, buf, int(sizeof(buf)), 0))) > 0) {
    const std::string t(buf, size_t(n));
    const size_t nl = t.find('\n');
    if (nl == std::string::npos || nl == 0) continue;
    Thought th{t.substr(nl + 1), false, 0, 0, 0, 0, now};
    if (th.text.size() > 1 && th.text[0] == '@') {
      th.placed = std::sscanf(th.text.c_str() + 1, "%f %f %f %f", &th.x, &th.y, &th.z, &th.yaw) == 4;
      th.text.erase(0, std::min(th.text.size(), th.text.find('\n') + 1));
    }
    g_thoughts[t.substr(0, nl)] = th;
  }
  for (auto it = g_thoughts.begin(); it != g_thoughts.end();)  // a bot gone from the server
    it = now - it->second.at > std::chrono::seconds(3) ? g_thoughts.erase(it) : std::next(it);
  if (g_name.empty() || !g_thoughts.count(g_name)) g_name = g_thoughts.empty() ? "" : g_thoughts.begin()->first;
}

// The followed bot's soldier: its transform's rows (right, up, forward) and its feet.
bool Soldier(const uint8_t* base, const std::string& name, float place[3], float fwd[3]) {
  const uint32_t manager = Load32(base, 0x82AF3AE4);
  if (!Plausible(manager)) return false;
  const uint32_t begin = Load32(base, manager + 0x98), end = Load32(base, manager + 0x9C);
  if (!Plausible(begin) || !Plausible(end) || end < begin || (end - begin) / 4 > 64) return false;
  for (uint32_t e = begin; e < end; e += 4) {
    const uint32_t p = Load32(base, e);
    if (!Plausible(p) || Load32(base, p) != 0x8200C960u) continue;
    const uint32_t b = Load32(base, p + 8), en = Load32(base, p + 12);
    if (!Plausible(b & ~3u) || en < b || en - b > 32 || std::string(reinterpret_cast<const char*>(base + b), en - b) != name)
      continue;
    const uint32_t soldier = Load32(base, p + 0x138);
    if (!Plausible(soldier) || Load32(base, soldier) != 0x82007518u) return false;  // dead
    for (int i = 0; i < 3; ++i) place[i] = LoadF(base, soldier + 0x3D0 + 4 * i), fwd[i] = LoadF(base, soldier + 0x3C0 + 4 * i);
    return std::isfinite(place[0]) && std::isfinite(fwd[0]) && std::hypot(fwd[0], fwd[2]) > 0.2f;
  }
  return false;
}

class Overlay final : public rex::ui::ImGuiDialog {
 public:
  explicit Overlay(rex::ui::ImGuiDrawer* drawer) : ImGuiDialog(drawer) {}

 protected:
  void OnDraw(ImGuiIO&) override {
    if (!Port() || !InMatch()) return;
    std::string name, text;
    size_t count;
    {
      std::lock_guard lock(g_mutex);
      name = g_name, count = g_thoughts.size();
      if (auto it = g_thoughts.find(name); it != g_thoughts.end()) text = it->second.text;
    }
    ImGui::SetNextWindowPos({16, 16});
    ImGui::SetNextWindowBgAlpha(0.6f);
    ImGui::Begin("##bot_spectator", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    if (name.empty()) {
      ImGui::TextUnformatted("Spectator: waiting for the bots' thoughts");
    } else {
      ImGui::TextColored({1.0f, 0.85f, 0.3f, 1.0f}, "%s", name.c_str());
      ImGui::TextUnformatted(text.c_str());
      ImGui::TextDisabled("%s | LB/RB: bot (%zu) | Back: %s", g_following ? "following" : "free camera", count,
                          g_following ? "fly free" : "follow");
    }
    ImGui::End();
  }
};
}  // namespace

bool On() { return Port() != 0; }

void CreateOverlay(rex::ui::ImGuiDrawer* drawer) {
  if (Port()) new Overlay(drawer);  // lives for the session
}

// At each pad read while the free camera is on: the buttons just pressed (LB 0x0100, RB 0x0200, Back 0x0020), and
// where the camera should be and look (true while it follows a bot that is alive).
bool Follow(const uint8_t* base, uint16_t pressed, float eye[3], float at[3]) {
  Receive();
  std::string name;
  {
    std::lock_guard lock(g_mutex);
    if (pressed & 0x0020) g_following = !g_following;
    if ((pressed & 0x0300) && !g_thoughts.empty()) {
      auto it = g_thoughts.find(g_name);
      if (pressed & 0x0200) it = it == g_thoughts.end() || std::next(it) == g_thoughts.end() ? g_thoughts.begin() : std::next(it);
      else it = it == g_thoughts.begin() || it == g_thoughts.end() ? std::prev(g_thoughts.end()) : std::prev(it);
      g_name = it->first;
      REXLOG_INFO("BF spectator: following {}", g_name);
    }
    if (!g_following) return false;
    name = g_name;
  }
  float feet[3], fwd[3];
  static Clock::time_point lost{}, logged{};
  const auto now = Clock::now();
  const bool on_foot = !name.empty() && Soldier(base, name, feet, fwd);
  bool found = on_foot;
  if (!found && !name.empty()) {  // in a vehicle (no soldier in the game's list then): the server's place and heading
    std::lock_guard lock(g_mutex);
    if (auto it = g_thoughts.find(name); it != g_thoughts.end() && it->second.placed) {
      const Thought& th = it->second;
      feet[0] = th.x, feet[1] = th.y, feet[2] = th.z;
      fwd[0] = -std::sin(th.yaw), fwd[1] = 0, fwd[2] = std::cos(th.yaw);  // bots.cpp YawTo's convention
      found = true;
    }
  }
  if (now - logged > std::chrono::seconds(5)) {
    logged = now;
    REXLOG_INFO("BF spectator: {} ({}){}", name.empty() ? "no bot yet" : name, found ? "followed" : "dead",
                found ? fmt::format(" at {:.0f} {:.0f} {:.0f}", feet[0], feet[1], feet[2]) : "");
  }
  if (!found) {
    // Dead for 3 s: the next bot that is alive.
    if (lost == Clock::time_point{}) lost = now;
    if (now - lost > std::chrono::seconds(3)) {
      lost = {};
      std::lock_guard lock(g_mutex);
      for (const auto& [n, t] : g_thoughts) {
        if (n != name && t.placed) {
          g_name = n;
          REXLOG_INFO("BF spectator: {} is dead: following {}", name, n);
          break;
        }
      }
    }
    return false;
  }
  lost = {};
  const float l = std::hypot(fwd[0], fwd[2]), fx = fwd[0] / l, fz = fwd[2] / l;
  // 3.5 m behind (12 m in a vehicle), 0.7 m to the right (its right on the ground: forward turned a quarter), 2.3 m up (5 m); looking at a point
  // 10 m ahead of its head.
  const float rx = fz, rz = -fx;
  const float back = on_foot ? 3.5f : 12.0f, up = on_foot ? 2.3f : 5.0f;  // farther behind a vehicle
  eye[0] = feet[0] - fx * back + rx * 0.7f, eye[1] = feet[1] + up, eye[2] = feet[2] - fz * back + rz * 0.7f;
  at[0] = feet[0] + fx * 10.0f, at[1] = feet[1] + 1.4f, at[2] = feet[2] + fz * 10.0f;
  return true;
}

#else
bool On() { return false; }
void CreateOverlay(rex::ui::ImGuiDrawer*) {}
bool Follow(const uint8_t*, uint16_t, float[3], float[3]) { return false; }  // float[3]: MSVC mangles it unlike float*
#endif

}  // namespace bf1943::spectate
