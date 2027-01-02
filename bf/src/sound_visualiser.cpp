// Sound visualiser (Settings > Accessibility > Sound visualiser; TekRantGaming, 17 Dec 2026: "an audio visualizer",
// on-screen indicators for gunfire, explosions, footsteps and vehicles, their direction and rough distance).
//
// Where the sounds come from (run probe1, 17 Dec 2026, BF_DEV_A11Y_PROBE=1 below; RUN.md in Recomp\accessibility):
//   - The game's effect spawn sub_822B93E0(manager r3, blueprint r4, world matrix r5: the place at +48): every sound
//     and effect the game plays in the world goes through it, its caller saying which:
//       0x822CD5DC  a footstep ("Sound/Character/Footsteps/..."): the local soldier's only (run t1_all: team mates
//                   walking 3 to 8 m away spawned none), so the others' steps come from the movers below
//       0x822CDD04  a weapon's fire sound ("Sound/Beach_SFX/Weapons/<gun>/..._FireFX"; the local player's own)
//       0x822CFF14  a weapon's tail ("..._RVBFX"), once a burst, at the shooter, for every player's and bot's gun
//   - Explosions: fog_events.cpp's hook on the client's explosion entity (grenades, shells, bombs, vehicles dying).
//   - Vehicles and aircraft, and the other soldiers' footsteps: tick_blend.cpp's movers (what moved in the last tick
//     within 110 m: a vehicle as a box, a soldier as a circle), a soldier on foot moving at 2 to 12 m/s (walking and
//     running; crouching and standing are quiet).
// Each becomes an event for 1 to 2 s; the overlay draws a mark for each on a ring round the crosshair, in its direction
// from where the camera looks (the top of the ring is ahead), larger and stronger the nearer it is. A sound by a team
// mate is left out unless Team mates' sounds is on; an enemy's is drawn in the enemy's colour, one by nobody near in
// white (colour_vision.h's palette with a colour vision mode on).
//   - The alarm of an armed M-COM Station (Rush): the port's own code tells each call of its horn, in red for both sides.
// Off (the default), each spawn costs one cvar read.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <imgui.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ui/imgui_dialog.h>

#include "capture_points.h"
#include "colour_vision.h"
#include "comms.h"
#include "dev_guest_memory.h"
#include "diagnostics.h"
#include "sound_visualiser.h"

REXCVAR_DECLARE(double, native_x_renderer_hud_scale);
REXCVAR_DEFINE_BOOL(bf_sound_vis, false, "BF1943",
                    "Sound visualiser: marks round the crosshair for the sounds near you, their direction and distance");
REXCVAR_DEFINE_BOOL(bf_sound_vis_gunfire, true, "BF1943", "Sound visualiser: gunfire");
REXCVAR_DEFINE_BOOL(bf_sound_vis_explosions, true, "BF1943", "Sound visualiser: explosions");
REXCVAR_DEFINE_BOOL(bf_sound_vis_footsteps, true, "BF1943", "Sound visualiser: footsteps");
REXCVAR_DEFINE_BOOL(bf_sound_vis_vehicles, true, "BF1943", "Sound visualiser: vehicles and aircraft");
REXCVAR_DEFINE_BOOL(bf_sound_vis_alarms, true, "BF1943", "Sound visualiser: the alarm of an armed M-COM Station");
REXCVAR_DEFINE_BOOL(bf_sound_vis_team, false, "BF1943", "Sound visualiser: team mates' sounds too");

namespace bf1943 {
bool InMatch();          // auto_join.cpp
bool GameMenuOpen();     // game_menu.cpp
bool LauncherShowing();  // game_menu.cpp
bool LocalOnFoot();      // look.cpp
bool LocalSeatedNow();   // hud_glyphs.cpp
}  // namespace bf1943

namespace bf1943::sv {
namespace {

using Clock = std::chrono::steady_clock;

uint32_t Load32(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
float LoadF(const uint8_t* base, uint32_t a) {
  const uint32_t v = Load32(base, a);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}
bool Plausible(uint32_t a) { return a >= 0x00100000u && a < 0xFFF00000u && !(a & 3); }
bool Place(const float* p) {
  for (int c = 0; c < 3; ++c)
    if (!std::isfinite(p[c]) || std::fabs(p[c]) > 4096.0f) return false;
  return true;
}

// Each kind: how far it is heard (metres), how long its mark stays (seconds), and how near another of its kind must
// be to be the same sound (a burst, a running soldier, a moving vehicle: one mark that moves).
struct KindInfo {
  float range, life, merge;
};
constexpr KindInfo kKinds[kKindCount] = {
    {150.0f, 1.6f, 6.0f},   // gunfire
    {200.0f, 2.2f, 8.0f},   // explosions
    {30.0f, 1.0f, 4.0f},    // footsteps
    {110.0f, 0.8f, 10.0f},  // vehicles and aircraft (renewed every tick while they move)
    {150.0f, 1.3f, 4.0f},   // the alarm of an armed station (renewed with every call of its horn)
};
const char* KindName(Kind k, bool air) {
  return k == kGunfire ? "gunfire" : k == kExplosion ? "an explosion" : k == kFootsteps ? "footsteps" : k == kAlarm ? "an alarm" : air ? "an aircraft" : "a vehicle";
}

bool KindOn(Kind k) {
  switch (k) {
    case kGunfire: return REXCVAR_GET(bf_sound_vis_gunfire);
    case kExplosion: return REXCVAR_GET(bf_sound_vis_explosions);
    case kFootsteps: return REXCVAR_GET(bf_sound_vis_footsteps);
    case kVehicle: return REXCVAR_GET(bf_sound_vis_vehicles);
    case kAlarm: return REXCVAR_GET(bf_sound_vis_alarms);
    default: return false;
  }
}

struct Event {
  Kind kind;
  float at[3];
  Clock::time_point when;
  bool air = false;  // a vehicle that flies
  int team = -2;     // 0 a team mate's, 1 an enemy's, -1 nobody's near; -2 not looked at yet (the overlay does)
};
std::mutex g_mutex;
std::vector<Event> g_events;  // the live ones, at most kMax
constexpr size_t kMax = 48;
std::atomic<uint32_t> g_noted[kKindCount] = {};

const bool g_probe = std::getenv("BF_DEV_A11Y_PROBE") != nullptr;

}  // namespace

bool On() { return REXCVAR_GET(bf_sound_vis); }

void Note(Kind kind, const float at[3], bool air) {
  if (!On() || kind < 0 || kind >= kKindCount || !KindOn(kind) || !Place(at)) return;
  float cam[3], right[3], back[3];
  if (!comms::Camera(cam, right, back)) return;
  const float dx = at[0] - cam[0], dy = at[1] - cam[1], dz = at[2] - cam[2];
  const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
  // The player's own: a sound within 3 m of the camera (his steps and shots), within 10 m while seated (his vehicle
  // and its guns, the camera behind it).
  const float own = LocalSeatedNow() ? 10.0f : 3.0f;
  if (d < own || d > kKinds[kind].range) return;
  const auto now = Clock::now();
  const uint32_t n = g_noted[kind].fetch_add(1, std::memory_order_relaxed);
  if (n < 3 || (n & (n - 1)) == 0)
    REXLOG_INFO("BF sound visualiser: {} at {:.0f} m ({:.1f} {:.1f} {:.1f}; #{})", KindName(kind, air), d, at[0], at[1],
                at[2], n + 1);
  std::lock_guard lock(g_mutex);
  const float merge2 = kKinds[kind].merge * kKinds[kind].merge;
  for (Event& e : g_events) {
    if (e.kind != kind) continue;
    const float ex = e.at[0] - at[0], ey = e.at[1] - at[1], ez = e.at[2] - at[2];
    if (ex * ex + ey * ey + ez * ez > merge2) continue;
    std::copy(at, at + 3, e.at), e.when = now, e.air = air, e.team = kind == kAlarm ? -1 : -2;
    return;
  }
  if (g_events.size() >= kMax) {  // full: the oldest goes
    auto oldest = std::min_element(g_events.begin(), g_events.end(),
                                   [](const Event& l, const Event& r) { return l.when < r.when; });
    g_events.erase(oldest);
  }
  g_events.push_back(Event{kind, {at[0], at[1], at[2]}, now, air, kind == kAlarm ? -1 : -2});
}
void NoteAlarm(const float at[3]) { Note(kAlarm, at); }

void NoteMover(const float at[3], const float velocity[3], bool vehicle) {
  if (!On()) return;
  const float speed = std::sqrt(velocity[0] * velocity[0] + velocity[1] * velocity[1] + velocity[2] * velocity[2]);
  if (vehicle) {
    if (speed > 1.5f) Note(kVehicle, at, speed > 28.0f);  // (an idling engine is not told: the movers are what moved)
  } else if (speed > 2.0f && speed < 12.0f) {
    Note(kFootsteps, at);
  }
}

namespace {

// The marks' look: a dark outline under each shape, so it reads on a bright sky and on dark ground alike.
constexpr ImU32 kOutline = IM_COL32(8, 10, 12, 200);

ImU32 WithAlpha(ImU32 c, float a) {
  const uint32_t alpha = uint32_t(std::clamp(a, 0.0f, 1.0f) * float((c >> IM_COL32_A_SHIFT) & 0xFF) + 0.5f);
  return (c & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
}

// Each kind's symbol about c, `s` its half size.
void Symbol(ImDrawList* d, const Event& e, ImVec2 c, float s, ImU32 col, float alpha) {
  const ImU32 out = WithAlpha(kOutline, alpha);
  const float line = std::max(1.5f, s * 0.22f);
  switch (e.kind) {
    case kGunfire: {  // a muzzle burst: six rays about a dot
      for (int pass = 0; pass < 2; ++pass) {
        const ImU32 ink = pass ? col : out;
        const float grow = pass ? 0.0f : 1.0f;
        for (int k = 0; k < 6; ++k) {
          const float a = float(k) * 1.0472f + 0.5236f;
          d->AddLine(ImVec2(c.x + std::cos(a) * s * 0.35f, c.y + std::sin(a) * s * 0.35f),
                     ImVec2(c.x + std::cos(a) * s, c.y + std::sin(a) * s), ink, line + 2.0f * grow);
        }
        d->AddCircleFilled(c, s * 0.28f + grow, ink, 12);
      }
      break;
    }
    case kExplosion: {  // a star of eight points
      ImVec2 pts[16];
      for (int k = 0; k < 16; ++k) {
        const float a = float(k) * 0.3927f - 1.5708f, r = (k & 1) ? s * 0.48f : s * 1.1f;
        pts[k] = ImVec2(c.x + std::cos(a) * r, c.y + std::sin(a) * r);
      }
      d->AddConcavePolyFilled(pts, 16, col);
      d->AddPolyline(pts, 16, out, ImDrawFlags_Closed, 1.5f);
      break;
    }
    case kFootsteps: {  // two footprints, one ahead of the other
      for (int k = 0; k < 2; ++k) {
        const ImVec2 f(c.x + (k ? s * 0.38f : -s * 0.38f), c.y + (k ? -s * 0.32f : s * 0.32f));
        d->AddEllipseFilled(f, ImVec2(s * 0.3f + 1.0f, s * 0.55f + 1.0f), out, 0.0f, 14);
        d->AddEllipseFilled(f, ImVec2(s * 0.3f, s * 0.55f), col, 0.0f, 14);
      }
      break;
    }
    case kVehicle: {
      if (e.air) {  // a plane from above: wings, body and tail
        const float w = std::max(2.0f, s * 0.3f);
        for (int pass = 0; pass < 2; ++pass) {
          const ImU32 ink = pass ? col : out;
          const float grow = pass ? 0.0f : 2.0f;
          d->AddLine(ImVec2(c.x - s, c.y - s * 0.1f), ImVec2(c.x + s, c.y - s * 0.1f), ink, w + grow);
          d->AddLine(ImVec2(c.x, c.y - s * 0.8f), ImVec2(c.x, c.y + s * 0.9f), ink, w + grow);
          d->AddLine(ImVec2(c.x - s * 0.45f, c.y + s * 0.75f), ImVec2(c.x + s * 0.45f, c.y + s * 0.75f), ink,
                     w * 0.8f + grow);
        }
      } else {  // a vehicle from the side: its body on two wheels
        const ImVec2 b0(c.x - s, c.y - s * 0.55f), b1(c.x + s, c.y + s * 0.25f);
        d->AddRectFilled(ImVec2(b0.x - 1, b0.y - 1), ImVec2(b1.x + 1, b1.y + 1), out, s * 0.2f);
        d->AddRectFilled(b0, b1, col, s * 0.2f);
        for (const float wx : {-0.55f, 0.55f}) {
          d->AddCircleFilled(ImVec2(c.x + s * wx, c.y + s * 0.45f), s * 0.32f + 1.0f, out, 12);
          d->AddCircleFilled(ImVec2(c.x + s * wx, c.y + s * 0.45f), s * 0.32f, col, 12);
        }
      }
      break;
    }
    case kAlarm: {  // a horn's call: a dot, and rings that go out from it to both sides
      for (int pass = 0; pass < 2; ++pass) {
        const ImU32 ink = pass ? col : out;
        const float grow = pass ? 0.0f : 2.0f;
        d->AddCircleFilled(c, s * 0.34f + grow * 0.5f, ink, 14);
        for (const float r : {0.72f, 1.16f})
          for (const float side : {0.0f, 3.1416f}) {
            d->PathArcTo(c, s * r, side - 0.85f, side + 0.85f, 10);
            d->PathStroke(ink, ImDrawFlags_None, line + grow);
          }
      }
      break;
    }
    default: break;
  }
}

class Overlay final : public rex::ui::ImGuiDialog {
 public:
  explicit Overlay(rex::ui::ImGuiDrawer* drawer) : ImGuiDialog(drawer) {}

 protected:
  void OnDraw(ImGuiIO& io) override {
    if (!On()) {
      std::lock_guard lock(g_mutex);
      g_events.clear();
      return;
    }
    // Only in the match itself, alive (on foot or seated), with none of our menus up.
    if (!InMatch() || GameMenuOpen() || LauncherShowing() || std::strcmp(diagnostics::SceneName(), "playing") != 0 ||
        !(LocalOnFoot() || LocalSeatedNow()))
      return;
    float cam[3], right[3], back[3];
    if (!comms::Camera(cam, right, back)) return;
    const auto now = Clock::now();
    std::vector<Event> events;
    {
      std::lock_guard lock(g_mutex);
      g_events.erase(std::remove_if(g_events.begin(), g_events.end(),
                                    [&](const Event& e) {
                                      return std::chrono::duration<float>(now - e.when).count() > kKinds[e.kind].life;
                                    }),
                     g_events.end());
      for (Event& e : g_events)
        if (e.team == -2) e.team = TeamOfSound(e.at, e.kind == kVehicle ? 5.0f : 3.0f);
      events = g_events;
    }
    if (events.empty()) return;
    const bool team_too = REXCVAR_GET(bf_sound_vis_team);
    // The view on the ground: ahead and to the right.
    float fx = -back[0], fz = -back[2], rx = right[0], rz = right[2];
    const float fl = std::hypot(fx, fz), rl = std::hypot(rx, rz);
    if (fl < 0.05f || rl < 0.05f) return;  // looking straight up or down: no ground direction
    fx /= fl, fz /= fl, rx /= rl, rz /= rl;
    const float w = io.DisplaySize.x, h = io.DisplaySize.y;
    const float hud = float(std::clamp(REXCVAR_GET(native_x_renderer_hud_scale), 50.0, 100.0) / 100.0);
    const float unit = h / 720.0f * hud;
    const ImVec2 centre(w * 0.5f, h * 0.5f);
    const float ring = std::min(h * 0.30f, w * 0.24f);  // clear of the crosshair, inside the HUD's corners
    ImDrawList* d = ImGui::GetBackgroundDrawList();
    const ImU32 white = IM_COL32(240, 240, 232, 235);
    const ImU32 enemy = cv::Im(cv::kEnemy, IM_COL32(240, 84, 64, 235));
    const ImU32 mate = cv::Im(cv::kFriendly, IM_COL32(110, 165, 245, 235));
    const ImU32 alarm = IM_COL32(255, 74, 44, 245);  // as the lamp of an armed station burns, for either side
    // Far ones first, so a near one is drawn over them.
    std::sort(events.begin(), events.end(), [&](const Event& l, const Event& r) {
      return std::hypot(l.at[0] - cam[0], l.at[2] - cam[2]) > std::hypot(r.at[0] - cam[0], r.at[2] - cam[2]);
    });
    for (const Event& e : events) {
      if (e.team == 0 && !team_too) continue;
      const float dx = e.at[0] - cam[0], dy = e.at[1] - cam[1], dz = e.at[2] - cam[2];
      const float across = dx * rx + dz * rz, ahead = dx * fx + dz * fz;
      const float flat = std::hypot(across, ahead);
      const float angle = std::atan2(across, ahead);  // 0 ahead, positive to the right
      const float closeness = std::clamp(1.0f - flat / kKinds[e.kind].range, 0.0f, 1.0f);
      const float age = std::chrono::duration<float>(now - e.when).count() / kKinds[e.kind].life;
      // An alarm is what the round turns on: strong however far away, and it beats with the horn.
      const float alpha = e.kind == kAlarm ? std::clamp(1.15f - age * 0.75f, 0.0f, 1.0f)
                                           : std::clamp((1.0f - age) * 1.6f, 0.0f, 1.0f) * (0.55f + 0.45f * closeness);
      const ImU32 col = WithAlpha(e.kind == kAlarm ? alarm : e.team == 1 ? enemy : e.team == 0 ? mate : white, alpha);
      const ImVec2 dir(std::sin(angle), -std::cos(angle));
      // The arc on the ring: wider and thicker the nearer.
      const float half = 0.10f + 0.12f * closeness, thick = unit * (2.5f + 4.0f * closeness);
      d->PathArcTo(centre, ring, angle - 1.5708f - half, angle - 1.5708f + half, 16);
      d->PathStroke(WithAlpha(kOutline, alpha), ImDrawFlags_None, thick + 2.5f);
      d->PathArcTo(centre, ring, angle - 1.5708f - half, angle - 1.5708f + half, 16);
      d->PathStroke(col, ImDrawFlags_None, thick);
      // The symbol just outside the ring.
      const float s = unit * (9.0f + 6.0f * closeness) * (e.kind == kAlarm ? 1.35f - 0.25f * std::min(age * 3.0f, 1.0f) : 1.0f);
      const ImVec2 at(centre.x + dir.x * (ring + s + unit * 8.0f), centre.y + dir.y * (ring + s + unit * 8.0f));
      Symbol(d, e, at, s, col, alpha);
      // Well above or below (a plane, a floor up): a small chevron beside it, pointing up or down.
      if (std::fabs(dy) > 5.0f && std::fabs(dy) > flat * 0.35f) {
        const float cx = at.x + s * 1.6f, cy = at.y, k = unit * 4.0f * (dy > 0 ? -1.0f : 1.0f);
        d->AddTriangleFilled(ImVec2(cx - unit * 4.0f, cy - k * 0.5f), ImVec2(cx + unit * 4.0f, cy - k * 0.5f),
                             ImVec2(cx, cy + k), col);
      }
    }
  }
};

}  // namespace

void CreateSoundVisualiser(rex::ui::ImGuiDrawer* drawer) {
  new Overlay(drawer);  // lives for the rest of the session
}

}  // namespace bf1943::sv

namespace {
using bf1943::sv::g_probe;
using bf1943::sv::Load32;
using bf1943::sv::LoadF;
using bf1943::sv::Plausible;

// A printable string at a guest pointer, or empty (the probe's).
std::string GuestString(const uint8_t* base, uint32_t p) {
  if (!p || !bf1943::dev::GuestReadable(base, p, 64)) return {};
  std::string s;
  for (uint32_t i = 0; i < 64; ++i) {
    const char c = char(base[p + i]);
    if (!c) break;
    if (c < 32 || c > 126) return {};
    s += c;
  }
  return s;
}
}  // namespace

// The game's sounds as they are spawned (the comment at the top): their caller says what they are.
REX_EXTERN(__imp__sub_822B93E0);
REX_HOOK_RAW(sub_822B93E0) {
  using namespace bf1943::sv;
  const uint32_t from = uint32_t(ctx.lr), matrix = ctx.r5.u32;
  if (On() || g_probe) {
    Kind kind = kKindCount;
    if (from == 0x822CD5DC) kind = kFootsteps;
    else if (from == 0x822CDD04 || from == 0x822CFF14) kind = kGunfire;
    if ((kind != kKindCount || g_probe) && Plausible(matrix) && bf1943::dev::GuestReadable(base, matrix, 64)) {
      const float at[3] = {LoadF(base, matrix + 48), LoadF(base, matrix + 52), LoadF(base, matrix + 56)};
      if (kind != kKindCount) Note(kind, at);
      if (g_probe) {  // BF_DEV_A11Y_PROBE: each caller's first spawns and then every power of two, with the name
        static std::mutex mutex;
        static std::map<uint32_t, uint32_t> counts;
        uint32_t n;
        {
          std::lock_guard lock(mutex);
          n = ++counts[from];
        }
        if (n <= 6 || (n & (n - 1)) == 0) {
          const uint32_t blueprint = ctx.r4.u32;
          const std::string name = Plausible(blueprint) && bf1943::dev::GuestReadable(base, blueprint, 16)
                                       ? GuestString(base, Load32(base, blueprint + 12))
                                       : std::string();
          REXLOG_INFO("BF a11y probe: effect from {:08X} #{} at {:.1f} {:.1f} {:.1f} \"{}\"", from, n, at[0], at[1],
                      at[2], name);
        }
      }
    }
  }
  __imp__sub_822B93E0(ctx, base);
}

namespace bf1943 {
// BF_DEV_A11Y_PROBE: every different colour the game's map icons are tinted with (sub_8241FA58's r4), with the
// picture's rectangle in its atlas and the caller, to find the friendly, enemy and neutral colours.
void A11yProbeIcon(uint8_t* base, uint32_t vec, uint32_t rect, uint32_t from) {
  using namespace bf1943::sv;
  if (!g_probe || !Plausible(vec) || !Plausible(rect)) return;
  if (!dev::GuestReadable(base, vec, 16) || !dev::GuestReadable(base, rect, 16)) return;
  const float c[4] = {LoadF(base, vec), LoadF(base, vec + 4), LoadF(base, vec + 8), LoadF(base, vec + 12)};
  const float r[4] = {LoadF(base, rect), LoadF(base, rect + 4), LoadF(base, rect + 8), LoadF(base, rect + 12)};
  char key[96];
  std::snprintf(key, sizeof(key), "%.3f %.3f %.3f|%.3f %.3f|%08X", c[0], c[1], c[2], r[0], r[1], from);
  static std::mutex mutex;
  static std::map<std::string, uint32_t> seen;
  std::lock_guard lock(mutex);
  if (seen.size() < 400 && ++seen[key] == 1)
    REXLOG_INFO("BF a11y probe: icon colour {:.3f} {:.3f} {:.3f} {:.3f} picture {:.3f} {:.3f} {:.3f} {:.3f} from {:08X}",
                c[0], c[1], c[2], c[3], r[0], r[1], r[2], r[3], from);
}
}  // namespace bf1943
