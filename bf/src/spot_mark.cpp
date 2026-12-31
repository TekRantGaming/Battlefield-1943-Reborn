// The spot marker (F4), a test build's tool for placing things in a level (TekRantGaming, 15 Dec 2026: an Easter egg
// drawn in the sand on Wake Island "in one very specific spot ... How can I get you the exact coordinates?").
//
// Only with bf_spot_mark = true (a test package's toml; never a release's). F4 marks the spot, and for some seconds a
// line at the bottom left shows where the local soldier's feet are and the way he faces (ours: not all the time). The line
//   <local time>  <level folder>  spot <n>  x=<x> y=<y> z=<z>  facing=<degrees>  forward=<fx> <fz>
// is added to <user folder>\spot_marks.txt and written to the log ("BF spot mark"), and the line says "Spot <n> saved".
// Ours: the numbers go on from the file's last after a new start, and the clipboard holds every spot since the start.
// Marks need the soldier on foot in a level (in a vehicle, dead or on
// the deploy screen there is no soldier to read).
//
// Where the soldier is (map_players.cpp): the player manager (the global at 0x82AF3AE4) holds the local player at
// +0xB8; a player (vtables 0x8200C960, 0x8200C94C) has its soldier at +0x138 (vtable 0x82007518), whose transform rows
// are right +0x3A0, up +0x3B0, forward +0x3C0 and place +0x3D0 (the feet; the camera is 1.6 m higher). The game's y is
// up. facing: the forward row on the ground as degrees from +z towards +x (0 = +z, 90 = +x, 180 = -z, 270 = -x).
//
// The game's thread reads the soldier (SpotMarkTick, from auto_join.cpp's pad read, beside the pause map's players);
// the overlay (the UI thread) shows it and takes F4. Its text is English only: no player ever sees it.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <string>

#include <fmt/format.h>
#include <imgui.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ui/imgui_dialog.h>

#include "comms.h"
#include "launcher_kit.h"
#include "level_variants.h"

REXCVAR_DEFINE_BOOL(bf_spot_mark, false, "BF1943/Dev",
                    "Test builds: F4 marks where the soldier stands (spot_marks.txt, the clipboard)");

namespace bf1943 {

bool LauncherShowing();         // game_menu.cpp
bool GameMenuOpen();            // game_menu.cpp
std::filesystem::path MenuUserDir();  // game_menu.cpp
bool LocalOnFoot();             // look.cpp: the soldier's on foot camera ran in the last frames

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

constexpr uint32_t kManager = 0x82AF3AE4, kPlayerVtable0 = 0x8200C960, kPlayerVtable1 = 0x8200C94C,
                   kSoldierVtable = 0x82007518;

struct Spot {
  bool valid = false;
  float x = 0, y = 0, z = 0, fx = 0, fz = 0;
  Clock::time_point at{};
};
std::mutex g_mutex;
Spot g_spot;

float Facing(float fx, float fz) {
  float deg = std::atan2(fx, fz) * 57.2957795f;
  if (deg < 0) deg += 360.f;
  return deg >= 359.95f ? 0.f : deg;
}

std::string Stamp() {
  const std::time_t t = std::time(nullptr);
  std::tm local{};
#if defined(_WIN32)
  localtime_s(&local, &t);
#else
  localtime_r(&t, &local);
#endif
  char s[32];
  std::snprintf(s, sizeof(s), "%04d-%02d-%02d %02d:%02d:%02d", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
                local.tm_hour, local.tm_min, local.tm_sec);
  return s;
}

class Overlay final : public rex::ui::ImGuiDialog {
 public:
  explicit Overlay(rex::ui::ImGuiDrawer* drawer) : ImGuiDialog(drawer) {}

 protected:
  void OnDraw(ImGuiIO& io) override {
    if (!REXCVAR_GET(bf_spot_mark) || LauncherShowing()) return;
    Spot s;
    {
      std::lock_guard lock(g_mutex);
      s = g_spot;
    }
    const auto now = Clock::now();
    const bool here = s.valid && now - s.at < std::chrono::seconds(1);
    bool pressed = ImGui::IsKeyPressed(ImGuiKey_F4, false);
#if defined(BF_DEV_TOOLS)
    // BF_DEV_SPOT_AT=30,34 (tests): marked by itself, seconds after the first moment on foot.
    static const std::string marks = [] { const char* v = std::getenv("BF_DEV_SPOT_AT"); return std::string(v ? v : ""); }();
    static size_t next = 0;
    static Clock::time_point first{};
    if (here && first == Clock::time_point{}) first = now;
    if (next < marks.size() && first != Clock::time_point{} &&
        std::chrono::duration<double>(now - first).count() >= std::atof(marks.c_str() + next)) {
      pressed = true;
      const size_t comma = marks.find(',', next);
      next = comma == std::string::npos ? marks.size() : comma + 1;
    }
#endif
    if (pressed && !GameMenuOpen() && !comms::Typing()) Mark(s, here);
    if (std::chrono::duration<double>(now - status_at_).count() >= 6.0) return;

    std::string text;
    if (here)
      text = fmt::format("SPOT MARKER (F4)   x {:.2f}   y {:.2f}   z {:.2f}   facing {:.0f}\xC2\xB0", s.x, s.y, s.z,
                         Facing(s.fx, s.fz));
    else
      text = "SPOT MARKER (F4)   no soldier on foot";
    const bool fresh_status = std::chrono::duration<double>(now - status_at_).count() < 6.0;
    const float u = io.DisplaySize.y / 720.0f;
    const kit::Fonts& f = kit::GetFonts();
    const float size = 15 * u;
    const float w = std::max(kit::TextWidth(f.ui, size, text), fresh_status ? kit::TextWidth(f.ui, size, status_) : 0.f);
    const float lines = fresh_status ? 2.f : 1.f;
    const ImVec2 a(16 * u, io.DisplaySize.y - 16 * u - lines * 22 * u - 8 * u), b(a.x + w + 20 * u, io.DisplaySize.y - 16 * u);
    ImDrawList* d = ImGui::GetForegroundDrawList();
    d->AddRectFilled(a, b, IM_COL32(18, 22, 14, 200));
    d->AddText(f.ui, size, ImVec2(a.x + 10 * u, a.y + 4 * u), kit::kCream, text.c_str());
    if (fresh_status)
      d->AddText(f.ui, size, ImVec2(a.x + 10 * u, a.y + 26 * u), status_ok_ ? kit::kGreenBright : IM_COL32(230, 120, 90, 255),
                 status_.c_str());
  }

 private:
  void Mark(const Spot& s, bool here) {
    status_at_ = Clock::now();
    if (!here) {
      status_ok_ = false;
      status_ = "Not marked: spawn and stand on the spot on foot";
      REXLOG_INFO("BF spot mark: no soldier on foot");
      return;
    }
    const std::filesystem::path file = MenuUserDir() / "spot_marks.txt";
    if (!count_) {  // the file's last number
      if (FILE* in = std::fopen(file.string().c_str(), "r")) {
        char old[512];
        while (std::fgets(old, sizeof(old), in))
          if (const char* n = std::strstr(old, " spot ")) count_ = std::max(count_, std::atoi(n + 6));
        std::fclose(in);
      }
    }
    ++count_;
    const std::string level = LastLevelFolder();
    const std::string line =
        fmt::format("{}  {}  spot {}  x={:.3f} y={:.3f} z={:.3f}  facing={:.1f}  forward={:.4f} {:.4f}", Stamp(),
                    level.empty() ? "unknown" : level, count_, s.x, s.y, s.z, Facing(s.fx, s.fz), s.fx, s.fz);
    bool saved = false;
    if (FILE* out = std::fopen(file.string().c_str(), "a")) {
      saved = std::fprintf(out, "%s\n", line.c_str()) > 0;
      std::fclose(out);
    }
    bool clipboard = true;
#if defined(BF_DEV_TOOLS)
    // A scripted test (BF_AUTO_JOIN=1) never takes the person's clipboard while they use the PC.
    if (const char* v = std::getenv("BF_AUTO_JOIN"); v && *v == '1') clipboard = false;
#endif
    all_ += line + "\n";
    if (clipboard) ImGui::SetClipboardText(all_.c_str());
    REXLOG_INFO("BF spot mark: {} ({})", line, saved ? file.string() : "not saved: the file could not be opened");
    status_ok_ = saved;
    status_ = saved ? fmt::format("Spot {} saved to spot_marks.txt and copied", count_)
                    : fmt::format("Spot {} copied (spot_marks.txt could not be written)", count_);
  }

  int count_ = 0;
  std::string all_;  // every spot since the start
  std::string status_;
  bool status_ok_ = true;
  Clock::time_point status_at_{};
};

Overlay* g_overlay = nullptr;

}  // namespace

void SpotMarkTick(const uint8_t* base, bool level_loaded) {
  if (!REXCVAR_GET(bf_spot_mark)) return;
  Spot s;
  if (level_loaded && LocalOnFoot()) {
    const uint32_t manager = Load32(base, kManager);
    const uint32_t local = Plausible(manager) ? Load32(base, manager + 0xB8) : 0;
    if (Plausible(local) && Load32(base, local) == kPlayerVtable0 && Load32(base, local + 4) == kPlayerVtable1) {
      const uint32_t soldier = Load32(base, local + 0x138);
      if (Plausible(soldier) && Load32(base, soldier) == kSoldierVtable) {
        s.x = LoadF(base, soldier + 0x3D0), s.y = LoadF(base, soldier + 0x3D4), s.z = LoadF(base, soldier + 0x3D8);
        s.fx = LoadF(base, soldier + 0x3C0), s.fz = LoadF(base, soldier + 0x3C8);
        s.valid = std::isfinite(s.x) && std::isfinite(s.y) && std::isfinite(s.z) && s.fx * s.fx + s.fz * s.fz > 1e-6f;
        s.at = Clock::now();
      }
    }
  }
  std::lock_guard lock(g_mutex);
  g_spot = s;
}

void CreateSpotMarker(rex::ui::ImGuiDrawer* drawer) {
  if (!g_overlay) g_overlay = new Overlay(drawer);  // lives for the session
}

}  // namespace bf1943
