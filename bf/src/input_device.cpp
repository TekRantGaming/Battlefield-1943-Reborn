// The input device in use and what follows it: the controller's rumble and the switch notice (input_device.h,
// docs/INPUT-DEVICE.md; decisions D1301-D1304).

#include "input_device.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <string>

#include <imgui.h>
#include <rex/cvar.h>
#include <rex/hid/input_system.h>
#include <rex/logging.h>
#include <rex/ui/imgui_dialog.h>

#include "lang.h"
#include "launcher_kit.h"

// The rumble the game asks for, sent or held back, in the log (a request that changes, with the running counts), and
// each stop. Off by default: a player's log gets only the switches themselves.
REXCVAR_DEFINE_BOOL(bf_debug_rumble, false, "BF1943/Controls",
                    "Log each change of the controller rumble the game asks for: sent, or held back while the keyboard "
                    "and mouse are in use");

namespace bf1943 {

bool GameMenuOpen();         // game_menu.cpp
bool ShaderScreenShowing();  // game_menu.cpp: the shader page is up (nothing is drawn over it)
bool InMatch();              // auto_join.cpp: the menu driver's in game stage

namespace input_device {
namespace {

using Clock = std::chrono::steady_clock;

int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

// 0: no device used yet (rumble passes, as before this existed), 1: the controller, 2: the keyboard and mouse.
constexpr int kNone = 0, kController = 1, kKeyboardMouse = 2;
std::atomic<int> g_active{kNone};

// The notice: each change after the first device bumps the number; the overlay shows the newest.
std::atomic<uint32_t> g_notice_seq{0};
std::atomic<bool> g_notice_keyboard{false};

// The stop: asked by the switch, sent by the game's next pad read (or the overlay, if the game reads no pad).
std::atomic<rex::hid::IInputSystem*> g_input{nullptr};
std::atomic<bool> g_stop_pending{false};
std::atomic<int64_t> g_stop_asked_ms{0};

// Counts for the log (bf_debug_rumble).
std::atomic<uint32_t> g_sent{0}, g_held{0}, g_stops{0};

void SendStop(const char* from) {
  if (!g_stop_pending.exchange(false)) return;
  rex::hid::IInputSystem* input = g_input.load();
  if (!input) return;
  int pads = 0;
  for (uint32_t user = 0; user < rex::hid::IInputSystem::kMaxUsers; ++user) {
    const auto result = input->SetVibration(user, rex::hid::PadVibration{});
    if (result) ++pads;
  }
  const uint32_t stops = ++g_stops;
  REXLOG_INFO("BF rumble: stop sent (both motors 0) to {} user slot{} with a pad, from {} ({} ms after the switch; "
              "stops {})",
              pads, pads == 1 ? "" : "s", from, NowMs() - g_stop_asked_ms.load(), stops);
}

// ---- the notice

constexpr double kFadeIn = 0.15, kHold = 1.6, kFadeOut = 0.4;  // 2.15 s in all from the last change

ImU32 Faded(ImU32 c, float alpha) {
  const uint32_t a = uint32_t(float((c >> IM_COL32_A_SHIFT) & 0xFF) * alpha + 0.5f);
  return (c & ~IM_COL32_A_MASK) | (std::min<uint32_t>(a, 255) << IM_COL32_A_SHIFT);
}

// A controller, `h` tall, its left middle at `at`, drawn in `ink` with `hole` for its sticks and buttons. Returns the
// width.
float ControllerIcon(ImDrawList* d, ImVec2 at, float h, ImU32 ink, ImU32 hole) {
  const float w = h * 1.55f;
  const float top = at.y - h * 0.5f;
  const ImVec2 a(at.x, top + h * 0.06f), b(at.x + w, top + h * 0.72f);
  d->AddRectFilled(a, b, ink, h * 0.3f);
  // The grips.
  d->AddCircleFilled(ImVec2(at.x + w * 0.2f, top + h * 0.7f), h * 0.27f, ink, 16);
  d->AddCircleFilled(ImVec2(at.x + w * 0.8f, top + h * 0.7f), h * 0.27f, ink, 16);
  // The left stick, the d-pad's cross and the four buttons.
  d->AddCircleFilled(ImVec2(at.x + w * 0.27f, top + h * 0.34f), h * 0.11f, hole, 12);
  const ImVec2 dp(at.x + w * 0.4f, top + h * 0.56f);
  const float arm = h * 0.1f, t = h * 0.035f;
  d->AddRectFilled(ImVec2(dp.x - arm, dp.y - t), ImVec2(dp.x + arm, dp.y + t), hole);
  d->AddRectFilled(ImVec2(dp.x - t, dp.y - arm), ImVec2(dp.x + t, dp.y + arm), hole);
  const ImVec2 bc(at.x + w * 0.73f, top + h * 0.36f);
  const float r = h * 0.055f, s = h * 0.12f;
  for (const ImVec2 o : {ImVec2(0, -s), ImVec2(0, s), ImVec2(-s, 0), ImVec2(s, 0)})
    d->AddCircleFilled(ImVec2(bc.x + o.x, bc.y + o.y), r, hole, 8);
  d->AddCircleFilled(ImVec2(at.x + w * 0.6f, top + h * 0.56f), h * 0.09f, hole, 12);  // the right stick
  return w;
}

// A keyboard and a mouse beside it, `h` tall, its left middle at `at`. Returns the width.
float KeyboardMouseIcon(ImDrawList* d, ImVec2 at, float h, ImU32 ink, ImU32 hole) {
  const float kw = h * 1.45f, kh = h * 0.72f;
  const ImVec2 k0(at.x, at.y - kh * 0.5f), k1(at.x + kw, at.y + kh * 0.5f);
  d->AddRectFilled(k0, k1, ink, h * 0.1f);
  // Three rows of keys, the space bar in the last.
  const float pad = h * 0.09f, gap = h * 0.05f;
  const float key_h = (kh - 2 * pad - 2 * gap) / 3;
  for (int row = 0; row < 3; ++row) {
    const float y0 = k0.y + pad + row * (key_h + gap);
    if (row == 2) {
      d->AddRectFilled(ImVec2(k0.x + kw * 0.28f, y0), ImVec2(k1.x - kw * 0.28f, y0 + key_h), hole);
      continue;
    }
    const int keys = 6;
    const float key_w = (kw - 2 * pad - (keys - 1) * gap) / keys;
    for (int i = 0; i < keys; ++i) {
      const float x0 = k0.x + pad + i * (key_w + gap);
      d->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + key_w, y0 + key_h), hole);
    }
  }
  // The mouse: a rounded body with its buttons' split.
  const float mw = h * 0.5f, mh = h * 0.84f;
  const ImVec2 m0(k1.x + h * 0.16f, at.y - mh * 0.5f), m1(m0.x + mw, m0.y + mh);
  d->AddRectFilled(m0, m1, ink, mw * 0.5f);
  const float line = std::max(1.0f, h * 0.06f);
  d->AddRectFilled(ImVec2(m0.x + mw * 0.5f - line * 0.5f, m0.y + mh * 0.06f), ImVec2(m0.x + mw * 0.5f + line * 0.5f, m0.y + mh * 0.4f),
                   hole);
  d->AddRectFilled(ImVec2(m0.x + mw * 0.08f, m0.y + mh * 0.4f - line * 0.5f), ImVec2(m1.x - mw * 0.08f, m0.y + mh * 0.4f + line * 0.5f),
                   hole);
  return m1.x - at.x;
}

class Notice final : public rex::ui::ImGuiDialog {
 public:
  explicit Notice(rex::ui::ImGuiDrawer* drawer) : ImGuiDialog(drawer) {}

 protected:
  void OnDraw(ImGuiIO& io) override {
    // A stop the game's thread has not sent (no pad read for a while: a level loading): sent from here.
    if (g_stop_pending.load(std::memory_order_relaxed) && NowMs() - g_stop_asked_ms.load() > 250) SendStop("the overlay");
    const uint32_t seq = g_notice_seq.load(std::memory_order_acquire);
    if (seq == seen_ && !showing_) return;  // nothing to show: all it costs
    const double now = std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
    if (seq != seen_) {
      seen_ = seq;
      keyboard_ = g_notice_keyboard.load();
      // One slip, never a stack: a change while it shows changes it in place and holds it from now, without fading in
      // again from nothing.
      appear_ = showing_ ? now - Alpha(now) * kFadeIn : now;
      last_ = now;
      showing_ = true;
    }
    if (now - last_ > kHold + kFadeOut) {
      showing_ = false;
      return;
    }
    if (ShaderScreenShowing()) return;  // the only thing on screen until it is finished
    Draw(io, float(Alpha(now)));
  }

 private:
  double Alpha(double now) const {
    const double in = std::clamp((now - appear_) / kFadeIn, 0.0, 1.0);
    const double out = 1.0 - std::clamp((now - last_ - kHold) / kFadeOut, 0.0, 1.0);
    return std::min(in, out);
  }

  void Draw(ImGuiIO& io, float alpha) {
    if (alpha <= 0) return;
    // The menus' stage (1280 x 720 scaled to the screen), as the achievement slip. In a match it sits in the top right
    // corner above everything the game puts there (its HUD keeps that corner clear; the ticket bars end at x 823, the
    // achievement slip starts at y 64). Over our menus the player's card holds that corner (y 20 to 72) and the page's
    // first panel starts under it: the slip goes inside that panel's top right, at the frame's 43 unit margin
    // (docs/UI-REVAMP.md) plus the panel's own.
    const float u = std::max(0.1f, std::min(io.DisplaySize.y / 720.0f, io.DisplaySize.x / 1280.0f));
    const bool over_menu = GameMenuOpen() || !InMatch();
    const kit::Fonts& f = kit::GetFonts();
    ImFont* font = f.ui ? f.ui : ImGui::GetFont();
    const float size = 13.5f * u, h = 28 * u, icon_h = 15 * u, margin = (over_menu ? 57 : 24) * u, top = (over_menu ? 100 : 18) * u;
    const std::string label = keyboard_ ? TR("Keyboard and mouse") : TR("Controller");
    const float icon_w = keyboard_ ? icon_h * (1.45f + 0.16f + 0.5f) : icon_h * 1.55f;
    const float tw = kit::TextWidth(font, size, label);
    const float accent = 3 * u, pad = 10 * u, gap = 8 * u;
    const float w = accent + pad + icon_w + gap + tw + pad + 2 * u;
    const ImVec2 b(io.DisplaySize.x - margin, top + h), a(b.x - w, top);
    ImDrawList* d = ImGui::GetForegroundDrawList();
    kit::KeepColours keep(d);  // the season's look leaves it as it is
    const float round = 3 * u;
    d->AddRectFilled(ImVec2(a.x + u, a.y + 2 * u), ImVec2(b.x + u, b.y + 2 * u), Faded(IM_COL32(0, 0, 0, 70), alpha), round);
    d->AddRectFilled(a, b, Faded(kit::film::kTint, alpha), round);
    d->AddRect(a, b, Faded(IM_COL32(245, 241, 230, 46), alpha), round, 0, std::max(1.0f, u * 0.75f));
    d->AddRectFilled(a, ImVec2(a.x + accent, b.y), Faded(kit::glass::kYellow, alpha), round, ImDrawFlags_RoundCornersLeft);
    const float mid = (a.y + b.y) * 0.5f;
    const ImU32 ink = Faded(kit::film::kText, alpha * 0.92f), hole = Faded(IM_COL32(26, 22, 18, 255), alpha);
    const ImVec2 icon_at(a.x + accent + pad, mid);
    if (keyboard_) KeyboardMouseIcon(d, icon_at, icon_h, ink, hole);
    else ControllerIcon(d, icon_at, icon_h, ink, hole);
    d->AddText(font, size, ImVec2(icon_at.x + icon_w + gap, mid - size * 0.62f), Faded(kit::film::kText, alpha), label.c_str());
  }

  uint32_t seen_ = 0;
  bool showing_ = false, keyboard_ = false;
  double appear_ = 0, last_ = 0;
};

Notice* g_notice = nullptr;

}  // namespace

void Note(bool keyboard_mouse) {
  const int to = keyboard_mouse ? kKeyboardMouse : kController;
  int was = g_active.load(std::memory_order_relaxed);
  if (was == to) return;  // the usual case: the device in use used again
  if (!g_active.compare_exchange_strong(was, to)) return;  // another thread's change at the same moment won
  if (keyboard_mouse) {
    g_stop_asked_ms.store(NowMs());
    g_stop_pending.store(true);
  }
  // The first device used is not a change (no notice at the start, whichever the player picks up first).
  if (was != kNone) {
    g_notice_keyboard.store(keyboard_mouse);
    g_notice_seq.fetch_add(1, std::memory_order_release);
  }
  REXLOG_INFO("BF input device: the {} now{} (rumble {})", keyboard_mouse ? "keyboard and mouse" : "controller",
              was == kNone ? " (the first used)" : "", keyboard_mouse ? "off: a stop goes to the controller" : "on");
}

bool KeyboardMouseActive() { return g_active.load(std::memory_order_relaxed) == kKeyboardMouse; }

void SetInputSystem(rex::hid::IInputSystem* input) { g_input.store(input); }

void PadReadTick() {
  if (g_stop_pending.load(std::memory_order_relaxed)) SendStop("the game's pad read");
}

void FilterRumble(uint32_t user, uint16_t& left, uint16_t& right) {
  const bool held = KeyboardMouseActive();
  const bool asked = left || right;
  const uint16_t want_l = left, want_r = right;
  if (held) left = right = 0;
  if (asked) (held ? g_held : g_sent).fetch_add(1, std::memory_order_relaxed);
  if (!REXCVAR_GET(bf_debug_rumble)) return;
  // Each request that differs from the last one (the motors asked for, or what became of them).
  static std::atomic<uint64_t> last{~0ull};
  const uint64_t key = uint64_t(want_l) << 32 | uint64_t(want_r) << 16 | uint64_t(user & 0xFF) << 1 | (held ? 1 : 0);
  if (last.exchange(key) == key) return;
  REXLOG_INFO("BF rumble: user {} asks left {} right {}: {} (sent {}, held back {}, stops {})", user, want_l, want_r,
              !asked ? "zero, sent" : held ? "HELD BACK (keyboard and mouse in use)" : "SENT (controller in use)",
              g_sent.load(), g_held.load(), g_stops.load());
}

void StopRumble() {
  g_stop_asked_ms.store(NowMs());
  g_stop_pending.store(true);
}

void CreateNotice(rex::ui::ImGuiDrawer* drawer) {
  if (!g_notice) g_notice = new Notice(drawer);  // lives for the session
}

}  // namespace input_device
}  // namespace bf1943
