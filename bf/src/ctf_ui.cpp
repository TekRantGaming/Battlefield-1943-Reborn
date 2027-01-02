// Capture the Flag's HUD (decision D322; the state from the host, ctf.cpp). The user, 12 Dec 2026: "Using the logic
// from Conquest's flags on player HUD, we could have USMC and JP CTF flags always visible to all players, and if a flag
// is taken by a player, they flash indicating a flag has been stolen"; then, from the first screenshots: "hide the
// ticket bars, and instead just show capture number next to their respective US/JP flag", "use the existing US
// stars/stripes or JP rising-sun actual flag icons".
//
// Then: "Maybe we use the ticket bars, but section it up per the number of captures needed to win. Every capture
// fills a segment. This way we're sticking to the game's own theme by reusing it's own assets!" Then, 14 Dec 2026:
// "instead of having the ticket bars reversed where they fill up, why don't we just have them start full like normal,
// and reduce in their segments based on captures?"
//
// So the HUD is the game's own:
//   - the ticket bars at the top, the player's team's on the left: each team's bar its tickets, the captures it can
//     still concede, out of the captures that win (the hook on the HUD's per-team table, below): full at the start, a
//     segment lost each time the other team captures its flag, marked into one segment for each capture; the
//     national flag in a bar blinks while that team's flag is taken (HudTick), and under each bar its flag's state:
//     AT BASE, TAKEN (and by whom) or DROPPED and the seconds until it goes home (capture_points.cpp blanks
//     Conquest's flags);
//   - while the player is in the world, a marker over each flag where it is (its base, its carrier, where it lies),
//     with its distance, as Conquest's markers show a point (the national flags of the Conquest HUD's atlas, icons 223
//     and 225, cut by shader_prep.cpp into cache\extracted\menu); none for the flag the player carries himself;
//   - a line in the middle of the screen for each event (taken, dropped, returned, home by itself, captured), 4 s.

#include <bf/reborn/flag_letters.h>  // ours
#include <bf/reborn/arran.h>  // ours
#include <bf/reborn/large_conquest.h>  // ours
#include "ctf.h"
#include <bf/reborn/rush.h>  // ours
#include <bf/reborn/rush_menu.h>
#include <bf/reborn/game_letters.h>  // ours
#include "diagnostics.h"
#include "xmas_hud.h"

#include <algorithm>
#include <array>
#include <complex>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <format>
#include <string>
#include <vector>

#include <imgui.h>
#include <imgui_internal.h>  // ours: a colour that runs from the top of a mark to its foot
#include <native_x_renderer/native_x_renderer.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>  // ours: a piece of the game's memory
#include <rex/ui/display_mode.h>  // ours: the monitors

#include "bf1943_pch.h"
#include "colour_vision.h"
#include "comms.h"
#include "flash_spawn.h"
#include "lang.h"
#include "launcher_kit.h"
#include "level_variants.h"  // ours
#include "picture_decode.h"
#include "voice_mute.h"  // ours: whether the scoreboard is up

namespace bf1943 {
bool SpawnMouseActive();  // ours: flash_mouse.cpp, the deploy screen's pointer is free
}

REXCVAR_DECLARE(std::string, user_data_root);
REXCVAR_DECLARE(bool, server);  // ours
REXCVAR_DECLARE(double, bf_fov);  // fov.cpp: the angle across at 16:9 (0: the game's own)

namespace bf1943 {
extern std::atomic<float> g_view_fov;  // fov.cpp: the main camera's vertical field of view as rendered (radians)
void FlashCall(const std::string& path);  // auto_join.cpp: a call queued into the game's Flash (its "call:" form)
}  // namespace bf1943

namespace bf1943::ctf {
namespace {

struct Stage {
  float s = 1, ox = 0, oy = 0;
  ImVec2 P(float x, float y) const { return ImVec2(ox + x * s, oy + y * s); }
  float operator()(float v) const { return v * s; }
};
// The ticket bars (stage units, measured from a screenshot, 12 Dec): each bar's fill channel, the player's team's on
// the left.
constexpr float kBarHomeX0 = 461, kBarAwayX0 = 667, kBarW = 151, kBarY0 = 62, kBarY1 = 72;

Stage StageOf(const ImGuiIO& io) {
  Stage st;
  st.s = std::min(io.DisplaySize.x / 1280.0f, io.DisplaySize.y / 720.0f);
  st.ox = (io.DisplaySize.x - 1280.0f * st.s) * 0.5f, st.oy = (io.DisplaySize.y - 720.0f * st.s) * 0.5f;
  return st;
}
// Ours: the same for what hangs on the game's ticket bars. They go to the very top of the picture in half of a screen that is split
// left and right, and the setting "HUD scale" makes them smaller, about the middle of the picture's upper edge.
Stage BarsOf(const ImGuiIO& io) {
  Stage st = StageOf(io);
  const native_x_renderer::HudFit fit = native_x_renderer::HudFitNow();
  if (fit.ends) st.oy = 0;
  st.ox += 640.0f * st.s * (1.0f - fit.scale), st.s *= fit.scale;
  return st;
}

// A team's national flag (1 the US, 2 Japan), 44 x 28 pixels, in the box a..b; without the picture, a plain one.
void FlagPicture(ImDrawList* d, int team, ImVec2 a, ImVec2 b, ImU32 tint = IM_COL32_WHITE) {
  const std::filesystem::path file = std::filesystem::u8path(REXCVAR_GET(user_data_root)) / "cache" / "extracted" /
                                     "menu" / (team == 2 ? "flag_jp.png" : "flag_us.png");
  if (kit::DrawImageFile(d, file, a, b, true, false, 0, tint)) return;
  const float w = b.x - a.x, h = b.y - a.y;
  if (team == 2) {
    d->AddRectFilled(a, b, IM_COL32(245, 245, 240, 255));
    d->AddCircleFilled(ImVec2(a.x + w * 0.5f, a.y + h * 0.5f), h * 0.3f, IM_COL32(190, 30, 40, 255));
  } else {
    for (int i = 0; i < 7; ++i)
      d->AddRectFilled(ImVec2(a.x, a.y + h * i / 7.0f), ImVec2(b.x, a.y + h * (i + 0.5f) / 7.0f), IM_COL32(190, 30, 40, 255));
    d->AddRectFilled(a, ImVec2(a.x + w * 0.42f, a.y + h * 0.54f), IM_COL32(30, 45, 110, 255));
  }
  d->AddRect(a, b, IM_COL32(0, 0, 0, 200));
}

// Blinking as the game's flags do (the icons' FrameRate, four frames a second): shown in the even quarters.
bool BlinkOn() {
  const double t = ImGui::GetTime();
  return (int64_t(t * 4.0) % 2) == 0;
}

// Whole sentences for each flag (a translation may need its own word order and case for each).
std::string EventLine(const Event& e) {
  const bool us = e.flag_team == 1;
  switch (e.kind) {
    case kTaken: return us ? TRF("{} took the US flag", e.name) : TRF("{} took the Japanese flag", e.name);
    case kDrop: return us ? TRF("{} dropped the US flag", e.name) : TRF("{} dropped the Japanese flag", e.name);
    case kReturned: return us ? TRF("{} returned the US flag", e.name) : TRF("{} returned the Japanese flag", e.name);
    case kReturnedByTime: return us ? TR("The US flag is back at its base") : TR("The Japanese flag is back at its base");
    case kCaptured: return us ? TRF("{} captured the US flag", e.name) : TRF("{} captured the Japanese flag", e.name);
  }
  return {};
}

// The view's projection (the rendered camera, its vertical angle; the picture 16:9 widened to the window, D43).
struct Cam {
  float pos[3], right[3], up[3], fwd[3];
  float tan_x = 1, tan_y = 1;
  ImVec2 center;
  float half_w = 1, half_h = 1;
};
bool MakeCam(Cam& c, const ImGuiIO& io) {
  float back[3];
  if (!comms::Camera(c.pos, c.right, back)) return false;
  auto norm = [](float* v) {
    const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 1e-6f) v[0] /= l, v[1] /= l, v[2] /= l;
  };
  norm(c.right), norm(back);
  for (int i = 0; i < 3; ++i) c.fwd[i] = -back[i];
  c.up[0] = back[1] * c.right[2] - back[2] * c.right[1];
  c.up[1] = back[2] * c.right[0] - back[0] * c.right[2];
  c.up[2] = back[0] * c.right[1] - back[1] * c.right[0];
  if (c.up[1] < 0) c.up[0] = -c.up[0], c.up[1] = -c.up[1], c.up[2] = -c.up[2];
  float fov = g_view_fov.load(std::memory_order_relaxed);
  if (!(fov > 0.05f && fov < 3.0f)) {
    const double across = REXCVAR_GET(bf_fov);
    fov = float(across > 1.0 ? 2.0 * std::atan(std::tan(across * 0.008726646) * 9.0 / 16.0) : 55.0 * 0.017453293);
  }
  const float w = io.DisplaySize.x, h = io.DisplaySize.y;
  // Ours: over several monitors these marks have the one with the menus, whose part of the view is as wide as it is.
  const float aspect = bf::screens::spread() ? w / h : float(16.0 / 9.0 * native_x_renderer::AspectFactor());
  const float pw = std::min(w, h * aspect), ph = pw / aspect;
  c.center = ImVec2(w * 0.5f, h * 0.5f);
  c.half_w = pw * 0.5f, c.half_h = ph * 0.5f;
  c.tan_y = std::tan(fov * 0.5f), c.tan_x = c.tan_y * aspect;
  return true;
}
bool Project(const Cam& c, const float world[3], ImVec2& out, float* distance) {
  const float d[3] = {world[0] - c.pos[0], world[1] - c.pos[1], world[2] - c.pos[2]};
  const float z = d[0] * c.fwd[0] + d[1] * c.fwd[1] + d[2] * c.fwd[2];
  if (z < 0.5f) return false;
  const float x = d[0] * c.right[0] + d[1] * c.right[1] + d[2] * c.right[2];
  const float y = d[0] * c.up[0] + d[1] * c.up[1] + d[2] * c.up[2];
  out = ImVec2(c.center.x + x / (z * c.tan_x) * c.half_w, c.center.y - y / (z * c.tan_y) * c.half_h);
  *distance = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
  return true;
}

// Text with a dark edge, centred on x.
void Label(ImDrawList* d, ImFont* font, float size, float cx, float y, ImU32 colour, const std::string& text) {
  const float w = kit::TextWidth(font, size, text);
  const ImVec2 at(std::round(cx - w * 0.5f), std::round(y));
  for (int dx = -1; dx <= 1; ++dx)
    for (int dy = -1; dy <= 1; ++dy)
      if (dx || dy) d->AddText(font, size, ImVec2(at.x + dx, at.y + dy), IM_COL32(0, 0, 0, 170), text.c_str());
  d->AddText(font, size, at, colour, text.c_str());
}

// A flag's return (0 to 1) as a thin bar.
void Progress(ImDrawList* d, ImVec2 a, ImVec2 b, float done, ImU32 colour = IM_COL32(150, 220, 120, 255)) {
  d->AddRectFilled(ImVec2(a.x - 1, a.y - 1), ImVec2(b.x + 1, b.y + 1), IM_COL32(0, 0, 0, 170));
  d->AddRectFilled(a, ImVec2(a.x + (b.x - a.x) * std::clamp(done, 0.0f, 1.0f), b.y), colour);
}

// A flag's colour as the player sees it (the user, 14 Dec 2026: "Red if it's the enemy team's flag, Blue if it's
// your team's flag").
ImU32 SideColour(int flag_team, int alpha = 255) {
  const int mine = comms::Team() ? comms::Team() : 1;
  return flag_team == mine ? cv::Im(cv::kFriendly, IM_COL32(80, 160, 255, alpha)) : cv::Im(cv::kEnemy, IM_COL32(240, 70, 55, alpha));
}

// The return's flash (the user, 14 Dec 2026: "Returning bar, text, and circle also should flash when it's actively
// being returned"): on 0.5 s of every 0.8.
bool ReturnFlashOn(double now) { return std::fmod(now, 0.8) < 0.5; }

// A small fixed noise in 0..1 for the painted ring's ragged edges (the same each frame, so the paint does not crawl).
float Grain(int a, int b) {
  uint32_t h = uint32_t(a) * 0x9E3779B1u ^ uint32_t(b) * 0x85EBCA77u;
  h ^= h >> 15, h *= 0x2C1B3C6Du, h ^= h >> 12;
  return float(h & 0xFFFF) / 65535.0f;
}

// The return zone painted on the ground around a lying flag (the user, 14 Dec 2026: "draw that solid zone circle as
// broken up and slowly rotation clockwise ... a bit thicker, and draw it onto the terrain with some translucency.
// Maybe style it like a white stamp or paint streak"): dashes of a dry brush, each a few bristle bands across the
// stroke with ragged, tapered ends, laid flat at the flag's foot and turning once every 24 s (clockwise seen from
// above). The fallback, drawn over the picture (the HUD's layer) where the renderer has not painted the ring into
// the scene (ground_rings.h, which draws the same).
void PaintedRing(ImDrawList* d, const Cam& cam, const float centre[3], float radius, ImU32 rgb, int alpha) {
  constexpr int kDashes = 14, kSteps = 7, kBands = 4;
  constexpr float kWidth = 0.22f;  // metres across the stroke
  const float turn = -float(std::fmod(ImGui::GetTime(), 24.0) / 24.0) * 6.2831853f;  // (as the renderer's, DrawOverlay)
  const float slot = 6.2831853f / kDashes;
  const int r = (rgb >> IM_COL32_R_SHIFT) & 255, g = (rgb >> IM_COL32_G_SHIFT) & 255, b = (rgb >> IM_COL32_B_SHIFT) & 255;
  auto at = [&](float angle, float across, ImVec2& out) {
    const float rr = radius + across;
    const float p[3] = {centre[0] + rr * std::cos(angle), centre[1] + 0.04f, centre[2] + rr * std::sin(angle)};
    float dist = 0;
    return Project(cam, p, out, &dist);
  };
  for (int k = 0; k < kDashes; ++k) {
    // Each dash about 60 % of its slot, its ends shifted a little by hand.
    const float a0 = turn + slot * (k + 0.08f + 0.08f * Grain(k, 1)), a1 = turn + slot * (k + 0.68f + 0.08f * Grain(k, 2));
    // A faint dark bed under the paint, so it reads on pale sand.
    for (int s = 0; s < kSteps; ++s) {
      const float t0 = float(s) / kSteps, t1 = float(s + 1) / kSteps;
      const float e0 = std::min(1.0f, std::min(t0, 1 - t0) * 6 + 0.25f), e1 = std::min(1.0f, std::min(t1, 1 - t1) * 6 + 0.25f);
      const float h0 = kWidth * 0.62f * e0, h1 = kWidth * 0.62f * e1;
      const float b0 = a0 + (a1 - a0) * t0, b1 = a0 + (a1 - a0) * t1;
      ImVec2 q[4];
      if (at(b0, -h0, q[0]) && at(b1, -h1, q[1]) && at(b1, h1, q[2]) && at(b0, h0, q[3]))
        d->AddQuadFilled(q[0], q[1], q[2], q[3], IM_COL32(0, 0, 0, alpha / 5));
    }
    // The bristles: bands across the stroke, each with its own trimmed ends and strength.
    for (int band = 0; band < kBands; ++band) {
      const float lo = -kWidth * 0.5f + kWidth * band / kBands, hi = lo + kWidth / kBands * 0.82f;
      const float trim0 = 0.12f * Grain(k, 10 + band), trim1 = 1 - 0.12f * Grain(k, 20 + band);
      const int a = int(alpha * (0.7f + 0.3f * Grain(k, 30 + band)));
      for (int s = 0; s < kSteps; ++s) {
        const float t0 = std::max(trim0, float(s) / kSteps), t1 = std::min(trim1, float(s + 1) / kSteps);
        if (t1 <= t0) continue;
        // Tapered toward the band's ends, as a brush lifts.
        const float u0 = (t0 - trim0) / (trim1 - trim0), u1 = (t1 - trim0) / (trim1 - trim0);
        const float w0 = std::min(1.0f, std::min(u0, 1 - u0) * 5 + 0.2f), w1 = std::min(1.0f, std::min(u1, 1 - u1) * 5 + 0.2f);
        const float mid = (lo + hi) * 0.5f, half = (hi - lo) * 0.5f;
        const float b0 = a0 + (a1 - a0) * t0, b1 = a0 + (a1 - a0) * t1;
        const float j0 = 0.012f * (Grain(k * 31 + s, band) - 0.5f), j1 = 0.012f * (Grain(k * 31 + s + 1, band) - 0.5f);
        ImVec2 q[4];
        if (at(b0, mid - half * w0 + j0, q[0]) && at(b1, mid - half * w1 + j1, q[1]) &&
            at(b1, mid + half * w1 + j1, q[2]) && at(b0, mid + half * w0 + j0, q[3]))
          d->AddQuadFilled(q[0], q[1], q[2], q[3], IM_COL32(r, g, b, a));
      }
    }
  }
}

uint16_t g_event_seen = 0;
std::atomic<bool> g_bars_up{false};  // the HUD movie's ticket bars are there (HudTick): the player is alive in the world
double g_event_at = -100;
std::string g_event_line;

}  // namespace

// The use key's prompt DrawOverlay finds (0 none, 1 "to take the flag", 2 "to pick up the flag"); HudTick shows it.
std::atomic<int> g_game_prompt{0};

void DrawOverlay(ImGuiIO& io, bool deploy, bool menu_open) {
  const View v = Current();
  g_game_prompt.store(0, std::memory_order_relaxed);  // (until the prompt below says)
  if (!v.on || io.DisplaySize.x < 16 || io.DisplaySize.y < 16) return native_x_renderer::SetGroundRings(nullptr, 0);
  const double now = ImGui::GetTime();
  if (v.event_id && v.event_id != g_event_seen) {
    g_event_seen = v.event_id, g_event_line = EventLine(v.event), g_event_at = now;
  }
  // Only on a live player's HUD (the user, 12 Dec: "make sure the new HUD elements only draw on a live player's HUD
  // (not over menu elements or deploy screen)"): in the world, with the game's own bars up (they go when he dies).
  if (menu_open || deploy || !comms::InWorld() || !g_bars_up.load(std::memory_order_relaxed))
    return native_x_renderer::SetGroundRings(nullptr, 0);  // (no rings on the ground either)
  ImDrawList* d = ImGui::GetForegroundDrawList();
  Stage st = BarsOf(io);  // (ours: first what hangs on the bars)
  struct Prompt {  // the take prompt HudTick shows (0 none, 1 take, 2 pick up), set once as this returns
    int value = 0;
    ~Prompt() { g_game_prompt.store(value, std::memory_order_relaxed); }
  } prompt;
  const kit::Fonts& f = kit::GetFonts();
  // The ticket bars, one segment for each capture that wins: the marks between the segments, over each bar's channel
  // (the bars themselves its tickets left, the hook below). The player's team's bar is the left one.
  const int mine = comms::Team() ? comms::Team() : 1;
  const int segments = std::clamp(v.captures_to_win, 1, 20);
  for (int k = 0; k < 2; ++k) {
    const int team = k == 0 ? mine : 3 - mine;
    const float x0 = k == 0 ? kBarHomeX0 : kBarAwayX0, x1 = x0 + kBarW;
    for (int i = 1; i < segments; ++i) {
      const float x = x0 + (x1 - x0) * float(i) / float(segments);
      d->AddRectFilled(st.P(x - 0.8f, kBarY0), st.P(x + 0.8f, kBarY1), IM_COL32(40, 40, 38, 235));
      d->AddRectFilled(st.P(x + 0.8f, kBarY0 + 1), st.P(x + 1.6f, kBarY1), IM_COL32(240, 240, 238, 120));
    }
    // Under the bar, its team's flag's state: AT BASE, TAKEN (and by whom) or DROPPED and the seconds until it goes
    // home. (The national flag in the bar blinks while the flag is taken: HudTick.)
    const Flag& fl = v.flags[team - 1];
    const float cx = (x0 + x1) * 0.5f;
    std::string state;
    ImU32 colour = kit::kStripText;
    if (fl.state == kHome) {
      state = TR("AT BASE");
    } else if (fl.state == kCarried) {
      state = TR("TAKEN");
      colour = IM_COL32(255, 210, 90, 255);
    } else if (v.return_progress[team - 1] > 0) {
      state = TR("RETURNING");  // its own team in the zone around it (ctf_rules.h): the bar under shows how far
      colour = SideColour(team);
    } else {
      const int left = std::max(0, int(std::ceil(v.return_left[team - 1])));
      state = TRF("DROPPED {}", std::format("{}:{:02d}", left / 60, left % 60));
      colour = IM_COL32(255, 210, 90, 255);
    }
    if (fl.state == kCarried && !fl.carrier_name.empty()) state += " - " + fl.carrier_name;
    // Large enough to read at a glance (the user, 12 Dec: "enlarge the flag state text under the bars"), and kept
    // inside the bar's width.
    // Larger again (the user, 14 Dec 2026: "make the HUD flag icons, distance, timer, returning bar and text larger").
    const float size = std::min(18.0f, 18.0f * kBarW / std::max(1.0f, kit::TextWidth(f.ui_bold, 18.0f, state)));
    Label(d, f.ui_bold, st(size), st.P(cx, 0).x, st.P(0, kBarY1 + 5).y, colour, state);
    if (fl.state == kDropped && v.return_progress[team - 1] > 0)
      Progress(d, st.P(cx - 50, kBarY1 + 27), st.P(cx + 50, kBarY1 + 33), v.return_progress[team - 1], SideColour(team));
  }
  st = StageOf(io);  // ours
  // The markers in the world.
  Cam cam;
  if (MakeCam(cam, io)) {
    // The return zone (the user, 13 Dec 2026: "draw a 0.5m radius around the flag for a zone the team returning the
    // flag has to stand in to return it faster"), painted on the ground around each lying flag within 60 m: white
    // while it lies, its side's colour flashing while its team returns it. The renderer paints it into the scene
    // under what stands on it (the user, 14 Dec 2026: not over objects, "Just the terrain it's on";
    // native_x_renderer::SetGroundRings); where it has not lately (no AO or GI on: its moment does not exist), it is
    // drawn here over the picture instead.
    {
      native_x_renderer::GroundRing rings[2];
      uint32_t count = 0;
      const float turn = -float(std::fmod(now, 24.0) / 24.0) * 6.2831853f;  // clockwise seen from above, once in 24 s
      for (int t = 0; t < 2; ++t) {
        const Flag& fl = v.flags[t];
        if (fl.state != kDropped || v.return_radius <= 0) continue;
        const float dx = fl.pos[0] - cam.pos[0], dy = fl.pos[1] - cam.pos[1], dz = fl.pos[2] - cam.pos[2];
        if (dx * dx + dy * dy + dz * dz > 60.0f * 60.0f) continue;
        const bool returning = v.return_progress[t] > 0;
        const ImU32 rgb = returning ? SideColour(fl.team) : IM_COL32(245, 243, 236, 255);
        const int alpha = returning ? (ReturnFlashOn(now) ? 200 : 80) : 170;
        native_x_renderer::GroundRing& r = rings[count++];
        std::memcpy(r.centre, fl.pos, sizeof(r.centre));
        r.radius = v.return_radius, r.width = 0.22f, r.turn = turn;
        r.colour[0] = ((rgb >> IM_COL32_R_SHIFT) & 255) / 255.0f, r.colour[1] = ((rgb >> IM_COL32_G_SHIFT) & 255) / 255.0f;
        r.colour[2] = ((rgb >> IM_COL32_B_SHIFT) & 255) / 255.0f, r.colour[3] = alpha / 255.0f;
        if (!native_x_renderer::GroundRingsDrawn()) PaintedRing(d, cam, fl.pos, v.return_radius, rgb, alpha);
      }
      native_x_renderer::SetGroundRings(rings, count);
    }
    // A lying flag's marker drawn last, so its text is not covered by the other's (run ctf26: the base behind it).
    const int order[2] = {v.flags[0].state == kDropped ? 1 : 0, v.flags[0].state == kDropped ? 0 : 1};
    for (const int t : order) {
      const Flag& fl = v.flags[t];
      if (fl.state == kCarried && comms::IsMe(fl.carrier_name)) continue;  // the one he carries
      const float above[3] = {fl.pos[0], fl.pos[1] + (fl.state == kCarried ? 2.4f : 3.0f), fl.pos[2]};
      ImVec2 p;
      float dist = 0;
      if (!Project(cam, above, p, &dist)) continue;
      if (fl.state == kCarried && !BlinkOn()) continue;
      // The marker half again as large (the user, 14 Dec 2026: "make the HUD flag icons, distance, timer, returning
      // bar and text larger").
      const float w = st(36), h = st(22.5f);
      FlagPicture(d, fl.team, ImVec2(p.x - w * 0.5f, p.y - h), ImVec2(p.x + w * 0.5f, p.y));
      Label(d, f.ui_bold, st(14), p.x, p.y + st(2), kit::kStripText, std::format("{} M", int(std::lround(dist))));
      // A lying flag's return (the user, 13 Dec 2026: "The return timer should be part of the 3D HUD icon marker for
      // the flag"): the seconds until it goes home by itself, and while its team stands in its zone, how far they
      // have returned it and how many they are.
      // Larger (the user, 13 Dec 2026: "make the timer and return bar larger, and if a return is happening, replace
      // the timer with a flashing \"Returning!\"").
      // Since 14 Dec 2026 (the user: "If just dropped and not in a returning state, texted should just be
      // \"Dropped!\" below the flags icon in white"), a lying flag reads "Dropped!"; while its team returns it, a
      // flashing "Returning!" and bar in its side's colour (blue the player's own flag, red the enemy's).
      if (fl.state == kDropped) {
        const bool returning = v.return_progress[t] > 0;
        if (!returning) {
          Label(d, f.ui_bold, st(22), p.x, p.y + st(19), kit::kStripText, TR("Dropped!"));
        } else {
          const bool on = ReturnFlashOn(now);
          if (on) Label(d, f.ui_bold, st(22), p.x, p.y + st(19), SideColour(fl.team), TR("Returning!"));
          const ImVec2 a(p.x - st(45), p.y + st(47)), b(p.x + st(45), p.y + st(55));
          Progress(d, a, b, v.return_progress[t], SideColour(fl.team, on ? 255 : 110));
          if (v.returners[t] > 1)
            Label(d, f.ui_bold, st(18), b.x + st(18), a.y - st(7), SideColour(fl.team), std::format("x{}", v.returners[t]));
        }
      }
    }
  }
  // The use key's prompt (the user, 14 Dec 2026: "we need a prompt with the use key to take or pickup the flag"; and
  // "Use the existing interaction prompts we have in the game"): on foot, carrying none, within reach of the other
  // team's flag at its base or lying (2.8 m across from the camera, inside the host's 3 m; not while its own team
  // holds its zone). HudTick shows it as the HUD's own interaction prompt; while it shows, his use key asks the host
  // (CarrierInput).
  if (Cam cam; !Carrying() && OnFoot() && MakeCam(cam, io)) {
    const int mine = comms::Team();
    for (int t = 0; t < 2 && (mine == 1 || mine == 2); ++t) {
      const Flag& fl = v.flags[t];
      // Ours: a team mate that is a bot carries it: the use key takes it off the bot (the host allows 4 m; what it said of
      // the bot's place is up to half a second old).
      if (fl.team != mine && fl.state == kCarried && fl.carrier_bot) {
        const float x = fl.pos[0] - cam.pos[0], z = fl.pos[2] - cam.pos[2], y = fl.pos[1] - cam.pos[1];
        if (x * x + z * z > 3.5f * 3.5f || y < -4.0f || y > 2.0f) continue;
        TakePromptShown();
        prompt.value = 1;
        break;
      }
      if (fl.team == mine || (fl.state != kHome && fl.state != kDropped)) continue;
      if (fl.state == kDropped && v.returners[t] > 0) continue;  // held by its team
      const float dx = fl.pos[0] - cam.pos[0], dz = fl.pos[2] - cam.pos[2], dy = fl.pos[1] - cam.pos[1];
      if (dx * dx + dz * dz > 2.8f * 2.8f || dy < -5.5f || dy > 2.5f) continue;
      TakePromptShown();
      prompt.value = fl.state == kHome ? 1 : 2;
      break;
    }
  }
  // The carrier's badge (the user, 14 Dec 2026: "put a flag icon above the ammo counter that also says \"You have the
  // flag!\" on the player's HUD"): the flag he carries, its national flag, and the line under it, just above the
  // game's ammo counter (its top at about 1147, 560 on the stage, measured from run ctfpose8's shots); seated too.
  for (const Flag& fl : v.flags) {
    if (fl.state != kCarried || !comms::IsMe(fl.carrier_name)) continue;
    const float cx = 1147, bottom = 522, w = 48, h = 30;
    FlagPicture(d, fl.team, st.P(cx - w * 0.5f, bottom - h), st.P(cx + w * 0.5f, bottom));
    Label(d, f.ui_bold, st(15), st.P(cx, 0).x, st.P(0, bottom + 5).y, IM_COL32(255, 210, 90, 255),
          TR("You have the flag!"));
    break;
  }
  // The last event, 4 s.
  if (!g_event_line.empty() && now - g_event_at < 4.0) {
    const float w = kit::TextWidth(f.ui_bold, st(13), g_event_line) + st(28);
    const float y = st.P(0, 150).y;
    const ImVec2 a(st.P(640, 0).x - w * 0.5f, y), b(a.x + w, y + st(26));
    d->AddRectFilled(a, b, kit::kStrip);
    d->AddText(f.ui_bold, st(13), ImVec2(a.x + st(14), a.y + st(5)), kit::kStripText, g_event_line.c_str());
  }
}

// The national flag in each ticket bar (the HUD movie's _root.fCap.home.flag and .away.flag) blinks (fades to a
// quarter) while its team's flag is taken, four times a second as the game's own flags do; set when that changes, and again four times a second
// (the HUD movie is made again with each level; the bars go while the player is dead): whether the bars are there is
// what DrawOverlay goes by.
void HudTick(PPCContext& ctx, uint8_t* base, uint32_t ui, bool level_loaded) {
  static const std::vector<std::string> kFlagClip[2] = {{"_root.fCap.home.flag"}, {"_root.fCap.away.flag"}};
  static int shown[2] = {-1, -1};
  static auto refresh = std::chrono::steady_clock::time_point{};
  static int said[2] = {-2, -2};
  const auto now = std::chrono::steady_clock::now();
  const bool again = now >= refresh;
  if (again) refresh = now + std::chrono::milliseconds(250);
  int want[2] = {1, 1};
  static int found[2] = {0, 0};
  const View v = Current();
  const bool on = level_loaded && v.on && HideConquestFlags();
  if (on) {
    const int mine = comms::Team() ? comms::Team() : 1;
    const bool blink = (std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() / 250) % 2;
    for (int k = 0; k < 2; ++k) {
      const int team = k == 0 ? mine : 3 - mine;
      if (v.flags[team - 1].state == kCarried && blink) want[k] = 0;
    }
  }
  // The ammo counter greyed out while the player carries a flag on foot (the user, 14 Dec 2026: "grey-out the ammo
  // counter on the HUD when the player has the flag"): the HUD movie's two ammo clips (the game shows and hides them
  // by these names: gameEventListener.ammoC, ammoHide) at a third of their opacity, the white counter grey over the
  // picture; whole again when he lets it go. Set again four times a second (the movie is made again with each level).
  {
    static const std::vector<std::string> kAmmoClips = {"_root.ammoBar", "_root.ammoClipBar"};
    static int ammo_shown = 100;
    const int alpha = on && Carrying() && OnFoot() ? 35 : 100;
    if (alpha != ammo_shown || (again && alpha != 100)) {
      const int set = SetClipMembers(ctx, base, ui, kAmmoClips, "_alpha", alpha);
      if (set >= 0) ammo_shown = alpha;
    }
  }
  // The take prompt as the HUD's own interaction prompt (the user, 14 Dec 2026: "Use the existing interaction prompts
  // we have in the game"): its kit pick-up frame (_root.interactives.types frame 8, "kitInteraction": "PRESS [B]"
  // and a message laid out by their widths, as the game's own prompts are), our line set in its message (the HUD's
  // text component shows a text that is no string key as it is: TR() has translated it), the frame's kit icons
  // hidden. Shown again each second while it applies (the game may hide its prompt for its own); hidden as the
  // game's own are (startHide). (Its frame "flag" is unfinished art in the game's HUD: not used.)
  {
    static int prompt_shown = 0;
    static auto prompt_again = std::chrono::steady_clock::time_point{};
    const int prompt = on ? g_game_prompt.load(std::memory_order_relaxed) : 0;
    if (prompt != prompt_shown || (prompt && now >= prompt_again)) {
      if (prompt) {
        FlashCall("call:_root.interactives|gotoAndStop|2");  // its "delay" frame: shown
        FlashCall("call:_root.interactives|setInteraction|8");
        FlashCall(std::string("call:_root.interactives.types.message|setValue|") +
                  (prompt == 1 ? TR("TO TAKE THE FLAG") : TR("TO PICK UP THE FLAG")));
        prompt_again = now + std::chrono::seconds(1);
      } else {
        FlashCall("call:_root.interactives|startHide");
      }
      prompt_shown = prompt;
    }
    if (prompt_shown) {
      static const std::vector<std::string> kIcons = {"_root.interactives.types.icons"};
      SetClipMembers(ctx, base, ui, kIcons, "_visible", 0);
    }
  }
  if (!on) {
    g_bars_up.store(false, std::memory_order_relaxed);
    if (shown[0] == 1 && shown[1] == 1) return;  // nothing of ours to undo
  }
  for (int k = 0; k < 2; ++k) {
    if (want[k] == shown[k] && !again) continue;
    // Faded, not hidden, in the blink's off quarters: hidden, the bar's white plate under it showed (the user, 14 Dec
    // 2026: "the JP flag is missing from the top bar").
    const int set = SetClipMembers(ctx, base, ui, kFlagClip[k], "_alpha", want[k] ? 100 : 25);
    shown[k] = set > 0 ? want[k] : -1;
    if (on && again) found[k] = set > 0;
  }
  if (on && again) {
    g_bars_up.store(found[0] || found[1], std::memory_order_relaxed);
    if (found[0] != said[0] || found[1] != said[1]) {
      said[0] = found[0], said[1] = found[1];
      REXLOG_INFO("BF ctf: the ticket bars: home {}, away {}", found[0] ? "up" : "not there", found[1] ? "up" : "not there");
    }
  }
}

// The ticket bars' fill (the game's per-team table the HUD reads each frame: a fraction and a blink for each team,
// sub_824083E8 from its ticket counters): in Capture the Flag, the captures the team can still concede (the captures
// that win less the other team's captures) out of the captures that win, no blink. The bars' u() draws frame round(max(1, fraction * 100)) of the fill.
// ---- the flags on the maps

namespace {
// Where the national flags go in the icon atlas (ours: beside the seventeen lettered flags, bf/reborn/flag_letters.h; they were in
// the H flag's place), the picture 22 x 14 (the HUD's 44 x 28 flag halved) inside a border of one.
using bf::reborn::flag_letters::kNationalPlaces;
constexpr AtlasRect kNational[2] = {{kNationalPlaces[0].x, kNationalPlaces[0].y, 22, 14}, {kNationalPlaces[1].x, kNationalPlaces[1].y, 22, 14}};
constexpr AtlasRect kNationalCell[2] = {{kNationalPlaces[0].x - 1, kNationalPlaces[0].y - 1, 24, 16}, {kNationalPlaces[1].x - 1, kNationalPlaces[1].y - 1, 24, 16}};
std::atomic<bool> g_atlas_flags{false};  // the game's atlas has them (the runtime patch)

struct Rgba {
  std::vector<uint8_t> px;
  int w = 0, h = 0;
};
Rgba LoadFlag(int team) {
  Rgba out;
  const std::filesystem::path file = std::filesystem::u8path(REXCVAR_GET(user_data_root)) / "cache" / "extracted" /
                                     "menu" / (team == 2 ? "flag_jp.png" : "flag_us.png");
  std::ifstream in(file, std::ios::binary);
  if (!in) return out;
  const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  out.px = DecodePicture(bytes.data(), bytes.size(), out.w, out.h);
  if (out.px.size() < size_t(out.w) * out.h * 4) out = {};
  return out;
}
}  // namespace

AtlasRect NationalFlagRect(int team) { return kNational[team == 2 ? 1 : 0]; }

int DrawNationalFlags(std::vector<uint8_t>& rgba, uint32_t width, uint32_t height, int scale) {
  const int s = std::max(1, scale), aw = 512 * s, ah = 256 * s;
  if (width != uint32_t(aw) || height != uint32_t(ah) || rgba.size() < size_t(aw) * ah * 4) return 0;
  int drawn = 0;
  for (int k = 0; k < 2; ++k) {
    const Rgba src = LoadFlag(k + 1);
    if (src.w < 2 || src.h < 2) continue;
    const AtlasRect cell = kNationalCell[k], at = kNational[k];
    for (int y = 0; y < cell.h * s; ++y)  // the cell clear: nothing of the H flag around the picture
      std::memset(&rgba[(size_t(cell.y * s + y) * aw + cell.x * s) * 4], 0, size_t(cell.w) * s * 4);
    // Each texel the mean of the source's texels under it (4 x 4 samples, bilinear between them).
    auto sample = [&](float fx, float fy, int c) {
      fx = std::clamp(fx - 0.5f, 0.0f, float(src.w - 1)), fy = std::clamp(fy - 0.5f, 0.0f, float(src.h - 1));
      const int x0 = int(fx), y0 = int(fy), x1 = std::min(x0 + 1, src.w - 1), y1 = std::min(y0 + 1, src.h - 1);
      const float ax = fx - x0, ay = fy - y0;
      auto v = [&](int x, int y) { return float(src.px[(size_t(y) * src.w + x) * 4 + c]); };
      return (v(x0, y0) * (1 - ax) + v(x1, y0) * ax) * (1 - ay) + (v(x0, y1) * (1 - ax) + v(x1, y1) * ax) * ay;
    };
    const int tw = at.w * s, th = at.h * s;
    for (int y = 0; y < th; ++y)
      for (int x = 0; x < tw; ++x) {
        float sum[4] = {};
        for (int j = 0; j < 4; ++j)
          for (int i = 0; i < 4; ++i) {
            const float fx = (x + (i + 0.5f) / 4.0f) * src.w / tw, fy = (y + (j + 0.5f) / 4.0f) * src.h / th;
            const float a = sample(fx, fy, 3);
            for (int c = 0; c < 3; ++c) sum[c] += sample(fx, fy, c) * a;  // weighed by coverage: no dark fringe
            sum[3] += a;
          }
        uint8_t* px = &rgba[(size_t(at.y * s + y) * aw + at.x * s + x) * 4];
        for (int c = 0; c < 3; ++c) px[c] = uint8_t(std::clamp(sum[3] > 0 ? sum[c] / sum[3] : 0.0f, 0.0f, 255.0f) + 0.5f);
        px[3] = uint8_t(std::clamp(sum[3] / 16.0f, 0.0f, 255.0f) + 0.5f);
      }
    ++drawn;
  }
  if (drawn == 2) g_atlas_flags.store(true, std::memory_order_relaxed);
  return drawn;
}

std::vector<MapFlag> MapFlags() {
  std::vector<MapFlag> out;
  if (!HideConquestFlags()) return out;
  const View v = Current();
  for (const Flag& f : v.flags) {
    if (f.team != 1 && f.team != 2) continue;
    // A taken flag blinks, as on the HUD (four times a second; asked from the game's thread too, so not ImGui's clock).
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch());
    if (f.state == kCarried && (ms.count() / 250) % 2) continue;
    out.push_back({f.team, f.pos[0], f.pos[2]});
  }
  return out;
}

// The game's maps (the minimap, the deploy screen's): each draws its icons from a table of items (sub_824354B0, the
// map object in r3: 512 items of 288 bytes; an item, as capture_points.cpp has it, r28: the picture's number at +0, its
// world place at -0x30 (x) and -0x28 (z), the colour at -0x20 (4 floats), the sprite's matrix at -0xA0 (4 x 4
// floats), with +8 (a word) and +29 (a byte) handed on) through sub_8241FA58 (the map, the colour, the matrix, the
// picture's rectangle in the atlas (u0, v0, u1, v1), the word, the byte), which queues the sprite. The capture
// points' small flags (pictures 0x89 to 0x8B: still drawn in Capture the Flag, blank) give where the world is on that
// map: their places and their matrices' offsets fit the map's own turn, scale and shift (least squares, a stray one
// left out); a national flag is then drawn as a copy of one of them, its offset moved to the flag's place.
namespace {
thread_local bool t_collect = false;
thread_local bool t_bases = false;  // ours: Rush has no flags, but marks of a base (pictures 0x19 to 0x1B)
thread_local std::vector<uint32_t> t_items;

float GuestF(const uint8_t* base, uint32_t a) {
  const uint32_t u = uint32_t(base[a]) << 24 | uint32_t(base[a + 1]) << 16 | uint32_t(base[a + 2]) << 8 | base[a + 3];
  float f;
  std::memcpy(&f, &u, 4);
  return f;
}
void GuestStoreF(uint8_t* base, uint32_t a, float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  base[a] = uint8_t(u >> 24), base[a + 1] = uint8_t(u >> 16), base[a + 2] = uint8_t(u >> 8), base[a + 3] = uint8_t(u);
}

// A map's place for a world place: w = alpha * p + beta (or alpha * conj(p) + beta: a mirrored map), p = x + i z and
// w the sprite's offset in screen pixels at 1280 x 720 (the offset is the screen's -1 to 1 across, -1 to 1 up).
struct MapFit {
  std::complex<double> alpha, beta;
  bool mirrored = false;
  std::complex<double> At(double x, double z) const {
    const std::complex<double> p(x, z);
    return alpha * (mirrored ? std::conj(p) : p) + beta;
  }
};
struct MapPoint {
  std::complex<double> p, w;  // the world place, the offset (pixels)
};
// The fit most of the points agree with (two at a time, the others within 1.5 pixels), then refined over those;
// the points it leaves out are the ones the map holds at its rim (and stale ones).
bool FitMap(const std::vector<MapPoint>& pts, MapFit& out, std::vector<bool>& inlier) {
  size_t best = 0;
  for (int mirror = 0; mirror < 2; ++mirror)
    for (size_t i = 0; i < pts.size(); ++i)
      for (size_t j = i + 1; j < pts.size(); ++j) {
        auto q = [&](const MapPoint& m) { return mirror ? std::conj(m.p) : m.p; };
        const std::complex<double> dz = q(pts[i]) - q(pts[j]);
        if (std::abs(dz) < 5.0) continue;  // two places too close to tell a scale
        MapFit f;
        f.mirrored = mirror != 0, f.alpha = (pts[i].w - pts[j].w) / dz, f.beta = pts[i].w - f.alpha * q(pts[i]);
        if (std::abs(f.alpha) < 1e-4) continue;  // the two held at one place
        size_t n = 0;
        for (const MapPoint& m : pts) n += std::abs(f.At(m.p.real(), m.p.imag()) - m.w) < 1.5;
        if (n > best) best = n, out = f;
      }
  if (best < 3) return false;
  inlier.assign(pts.size(), false);
  std::complex<double> pm, wm;
  int n = 0;
  for (size_t k = 0; k < pts.size(); ++k)
    if (std::abs(out.At(pts[k].p.real(), pts[k].p.imag()) - pts[k].w) < 1.5) {
      inlier[k] = true, ++n;
      pm += out.mirrored ? std::conj(pts[k].p) : pts[k].p, wm += pts[k].w;
    }
  pm /= double(n), wm /= double(n);
  std::complex<double> num, den;
  for (size_t k = 0; k < pts.size(); ++k)
    if (inlier[k]) {
      const std::complex<double> dp = (out.mirrored ? std::conj(pts[k].p) : pts[k].p) - pm;
      num += (pts[k].w - wm) * std::conj(dp), den += std::norm(dp);
    }
  if (den.real() > 1e-9) out.alpha = num / den.real(), out.beta = wm - out.alpha * pm;
  return true;
}
}  // namespace

void NoteMapItem(uint32_t item, uint32_t icon) {
  if (t_collect && t_items.size() < 160) t_items.push_back(item | ((t_bases ? icon >= 0x19 && icon <= 0x1B : icon >= 0x89 && icon <= 0x8B) ? 1u : 0u));  // (bit 0: a flag)
}

namespace {
struct MapSprite {  // (ours: also the stations of Rush)
  double x, z;
  AtlasRect r;
  float wide, high = 1;  // against the picture that it copies: the small flag's 20 texels, or the square mark of a base
  float strength = 1;    // of its colours: a station whose ground is not open yet, and the dark beat of one that is armed
};
void DrawFlagsOnMap(PPCContext& ctx, uint8_t* base, uint32_t map, uint32_t sp, const std::vector<MapSprite>& flags);
std::vector<MapSprite> SpritesOnMap(bool rush) {
  std::vector<MapSprite> out;
  if (rush)
    for (const bf::reborn::rush::MapStation& s : bf::reborn::rush::map_stations())
      out.push_back({s.x, s.z, {s.picture.x, s.picture.y, bf::reborn::rush::kMarkW, bf::reborn::rush::kMarkH}, 1.14f, 0.8f, s.strength});
  else
    for (const MapFlag& f : MapFlags()) out.push_back({f.x, f.z, NationalFlagRect(f.team), 22.0f / 20.0f});  // the national flag's 22 texels, not 20
  return out;
}
}  // namespace
}  // namespace bf1943::ctf

// Ours: the deploy screen's map. sub_8241FE38 turns the distance of a map's camera into the part of the picture that is shown, and
// never gives more than the picture's own width (0.95). The frame is half as wide again as high, so on Large Conquest flags and
// carriers in the north and the south were cut off. There the far camera (large_objects.h) shows all of it.
REX_EXTERN(__imp__sub_8241FE38);
REX_HOOK_RAW(sub_8241FE38) {
  const double off = ctx.f1.f64;
  __imp__sub_8241FE38(ctx, base);
#if defined(BF_DEV_TOOLS)
  if (static const bool wanted = std::getenv("BF_DEV_RUSH_MAP") != nullptr; wanted) {
    static double said = -1;
    if (std::fabs(off - said) > 1) {
      said = off;
      REXLOG_INFO("BF rush map view: far {:.0f} shows {:.4f} of the picture", off, ctx.f1.f64);
    }
  }
#endif
  if (const float near_share = bf::reborn::rush::on() ? bf::reborn::rush::near_map() : 0; near_share > 0) ctx.f1.f64 = near_share;  // Rush: the running base
  if (off > 7500.0 && bf1943::SpawnByOwnMap())
    ctx.f1.f64 = float(ctx.f1.f64 * (1.0 + 0.42 * std::min((off - 7500.0) / 2900.0, 1.0)));
}

REX_EXTERN(sub_8241FA58);  // a map's sprite (map, colour, matrix, rectangle, word, byte): queued
REX_EXTERN(__imp__sub_824354B0);
REX_HOOK_RAW(sub_824354B0) {
  using namespace bf1943::ctf;
  const uint32_t map = ctx.r3.u32, sp = ctx.r1.u32;
  const bool on = g_atlas_flags.load(std::memory_order_relaxed) && HideConquestFlags();
  const bool rush = !on && bf::reborn::rush::on();  // ours: its marks say where the world is on the deploy screen's map
  t_items.clear();
  t_collect = on || rush, t_bases = rush;
  __imp__sub_824354B0(ctx, base);
  t_collect = false;
  if (rush) bf::reborn::rush::note_map_items(base, t_items);
  if (on || (rush && g_atlas_flags.load(std::memory_order_relaxed))) DrawFlagsOnMap(ctx, base, map, sp, SpritesOnMap(rush));
}

namespace bf1943::ctf {
namespace {
void DrawFlagsOnMap(PPCContext& ctx, uint8_t* base, uint32_t map, uint32_t sp, const std::vector<MapSprite>& flags) {
#if defined(BF_DEV_TOOLS)
  // BF_DEV_CTF_MAPLOG=1: the items the fit reads, every 5 s (tests).
  if (std::getenv("BF_DEV_CTF_MAPLOG")) {
    static auto next = std::chrono::steady_clock::time_point{};
    if (std::chrono::steady_clock::now() >= next) {
      next = std::chrono::steady_clock::now() + std::chrono::seconds(5);
      for (uint32_t tagged : t_items) {
        const uint32_t it = tagged & ~1u;
        std::string m;
        for (int i = -0xA0; i < 0x20; i += 4) m += std::format(" {:.3g}", GuestF(base, it + i));
        REXLOG_INFO("BF ctf map: map {:08X} item {:08X} icon {:X}:{}", map, it, REX_LOAD_U32(it), m);
      }
    }
  }
#endif
  if (flags.empty() || t_items.size() < 3) return;
  // Every icon the map drew this time: its world place and its sprite's offset (matrix elements 12, 13).
  std::vector<MapPoint> pts;
  uint32_t model = 0;  // a capture point's flag: the sprite a national flag copies (its size, its colour)
  for (uint32_t tagged : t_items) {
    const uint32_t it = tagged & ~1u;
    if ((tagged & 1u) && !model) model = it;
    const double x = GuestF(base, it - 0x30), z = GuestF(base, it - 0x28);
    const double tx = GuestF(base, it - 0xA0 + 48), ty = GuestF(base, it - 0xA0 + 52);
    if (std::isfinite(x) && std::isfinite(z) && std::isfinite(tx) && std::isfinite(ty) && std::fabs(tx) < 4 && std::fabs(ty) < 4)
      pts.push_back({{x, z}, {tx * 640.0, ty * 360.0}});
  }
  MapFit fit;
  std::vector<bool> in;
  const bool fitted = model && FitMap(pts, fit, in);
  // The rim: a minimap keeps an icon beyond its reach at its edge, on the way from the player (its middle) to it. How
  // far that edge is: the icons it held there (those the fit leaves out, nearer the middle than the fit puts them).
  float cam[3], right[3], back[3];
  const bool centred = fitted && comms::Camera(cam, right, back);
  const std::complex<double> centre = centred ? fit.At(cam[0], cam[2]) : std::complex<double>();
  double rim = 0;
  int held = 0;
  if (centred)
    for (size_t k = 0; k < pts.size(); ++k) {
      if (in[k]) continue;
      const double now = std::abs(pts[k].w - centre), free = std::abs(fit.At(pts[k].p.real(), pts[k].p.imag()) - centre);
      if (free > now + 2.0) rim += now, ++held;
    }
  if (held) rim /= held;
  static int said = -1;  // logged when it changes: no fit, a fit, a fit with a rim
  if (const int kind = !fitted ? 0 : held ? 2 : 1; kind != said) {
    said = kind;
    if (!fitted)
      REXLOG_INFO("BF ctf: the map's flags: no fit of the map ({} icons)", pts.size());
    else
      REXLOG_INFO("BF ctf: the map's flags: {} of {} icons fit{}, {} held at its rim{}", std::count(in.begin(), in.end(), true),
                  pts.size(), fit.mirrored ? " (mirrored)" : "", held, held ? std::format(", {:.0f} px out", rim) : "");
  }
  if (!fitted) return;
  PPCContext call = ctx;
  const uint32_t frame = (sp - 0x600) & ~0xFu;  // below the caller's frame: the matrix, colour and rectangle
  const uint32_t matrix = frame + 0x100, colour = frame + 0x140, rect = frame + 0x160;
  std::vector<std::complex<double>> places;
  for (const MapSprite& f : flags) {
    std::complex<double> w = fit.At(f.x, f.z);
    if (held && std::abs(w - centre) > rim) w = centre + (w - centre) * (rim / std::abs(w - centre));
    places.push_back(w);
  }
  // Ours: the two stations of a base stand near to each other: their marks lie beside each other, never one on the other.
  if (t_bases && places.size() == 2) {
    constexpr double kApart = 22;
    const std::complex<double> way = places[1] - places[0], middle = (places[0] + places[1]) * 0.5;
    const double away = std::abs(way);
    if (away < kApart) {
      const std::complex<double> half = away > 0.5 ? way / away * (kApart * 0.5) : std::complex<double>(kApart * 0.5, 0);
      places[0] = middle - half, places[1] = middle + half;
    }
  }
  const bool small_map = t_bases && centred && !bf1943::SpawnMouseActive();
  size_t nth = 0;
  for (const MapSprite& f : flags) {
    for (int i = 0; i < 16; ++i) GuestStoreF(base, matrix + 4 * i, GuestF(base, model - 0xA0 + 4 * i));
    GuestStoreF(base, matrix, GuestF(base, model - 0xA0) * f.wide);
    GuestStoreF(base, matrix + 20, GuestF(base, model - 0xA0 + 20) * f.high);
    const std::complex<double> w = places[nth++];
    GuestStoreF(base, matrix + 48, float(w.real() / 640.0));
    GuestStoreF(base, matrix + 52, float(w.imag() / 360.0));
    // (Ours: a base's mark in Rush has a tint of its own, the stations' marks are painted ready.)
    for (int i = 0; i < 4; ++i) GuestStoreF(base, colour + 4 * i, t_bases && i < 3 ? 1.0f : GuestF(base, model - 0x20 + 4 * i));
    // And on the small map a mark does not hide the player's own arrow when they stand at the station.
    const double near_by = small_map ? std::clamp((std::hypot(f.x - cam[0], f.z - cam[2]) - 6.0) / 8.0, 0.25, 1.0) : 1.0;
    if (t_bases) GuestStoreF(base, colour + 12, float(GuestF(base, model - 0x20 + 12) * f.strength * near_by));
    const AtlasRect r = f.r;
    GuestStoreF(base, rect, r.x / 512.0f), GuestStoreF(base, rect + 4, r.y / 256.0f);
    GuestStoreF(base, rect + 8, (r.x + r.w) / 512.0f), GuestStoreF(base, rect + 12, (r.y + r.h) / 256.0f);
    call.r1.u64 = frame;
    call.r3.u64 = map;
    call.r4.u64 = colour;
    call.r5.u64 = matrix;
    call.r6.u64 = rect;
    call.r7.u64 = REX_LOAD_U32(model + 8);
    call.r8.u64 = REX_LOAD_U8(model + 29);
    sub_8241FA58(call, base);
  }
}
}  // namespace

}  // namespace bf1943::ctf

REX_EXTERN(sub_824009C0);  // the table's entry for a team (table, &team): fraction (float) at +0, blink (byte) at +4
REX_EXTERN(__imp__sub_824083E8);
REX_HOOK_RAW(sub_824083E8) {
  const uint32_t table = ctx.r3.u32, sp = ctx.r1.u32;
  __imp__sub_824083E8(ctx, base);
  using namespace bf1943::ctf;
  const bf::reborn::rush::View rush = bf::reborn::rush::view();  // ours: the attackers' tickets, and defenders without end
  if (!HideConquestFlags() && !rush.fresh()) return;
  const View v = Current();
  if (!rush.fresh() && (!v.on || v.captures_to_win < 1)) return;
  for (int team = 1; team <= 2; ++team) {
    PPCContext call = ctx;
    call.r1.u64 = (sp - 0x100) & ~0xFu;  // a frame of our own below the caller's
    const uint32_t key = call.r1.u32 + 80;
    REX_STORE_U32(key, uint32_t(team));
    call.r3.u64 = table;
    call.r4.u64 = key;
    sub_824009C0(call, base);
    const uint32_t entry = call.r3.u32;
    if (!entry) continue;
    int left = v.captures_to_win - v.captured[2 - team], full = v.captures_to_win;  // full at the start; each capture against it, one less
    bool few = false;
    if (rush.fresh()) {  // ours
      const bool attacks = team == rush.state.attackers;
      full = std::max(1, rush.state.full), left = attacks ? rush.state.tickets : full;
      few = attacks && rush.state.tickets <= bf::reborn::rush::Numbers{}.few_of(rush.state.full);
    }
    const float fraction = std::clamp(float(left) / float(full), 0.0f, 1.0f);
    uint32_t bits;
    std::memcpy(&bits, &fraction, 4);
    REX_STORE_U32(entry, bits);
    REX_STORE_U8(entry + 4, few ? 1 : 0);
  }
}

namespace bf1943::ctf {
}  // namespace bf1943::ctf

#include <bf/reborn/game/rush_ui.inc>  // ours: Rush
#include <bf/reborn/game/sides_voices.inc>  // ours: the British and the Germans speak
#include <bf/reborn/game/rush_placer.inc>  // ours: Rush's placing tool, developers' builds
