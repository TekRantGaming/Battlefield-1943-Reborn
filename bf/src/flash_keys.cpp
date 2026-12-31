// The game's own screens read the keyboard natively (docs/native-input.md, N10).
//
// The game's menus are Flash movies whose scripts read only key events: each screen's dice.Joypad listener takes
// Key.getCode() and looks it up in the table setActionsGame made (302 buttondown, 303 buttonright, 37 to 40 the d-pad,
// ...), then fires that action's event to the screen's handlers. The game's UI makes those key events from the
// controller: its input listener gets each button's press and release as the UI's own button number, turns the
// number into the key code (sub_82417238) and posts the event to the Flash player of the game's UI (sub_8269CC08 on
// the UI at 0x82CAE5BC).
//
// So, as Bad Company 2's PC menus take the keyboard's events, the keys here make the same events: a key held is its
// button's key code posted as down, its release as up, by the game's own two calls, on the game's thread at its pad
// read. The pad gets none of it (the SDK's feed of the pad is off while this has the keys, mnk_actions.cpp PadRead).
// The controller is read by the game as before and reaches the same scripts. (The listeners' own handlers were tried
// first, at +48 of the UI as their classes' constructors place them; the game's UI there is not one of those objects,
// run mnk_fk_deploy, so the events are posted as the listeners post them.)
//
// In the world the keys are the soldier's actions (mnk_actions.cpp), all but one: the scoreboard held with Back is no
// action but the HUD movie's own, on Back's key event. PlayTick gives that event for the keys of the Command / score
// row (Tab), by the in-game listener's own press and release (sub_8243A038, sub_8241B468: for Back they read nothing
// of the listener), and while it is held the scoreboard's row cursor (up, down) and its Y (mute).
//
// Keys: each button's "Menu keys" row (the SDK's keybind_a ... keybind_start, and the shoulders and triggers), and,
// whatever those say, Enter is A (accept), Esc is B (back) and the arrows are the d-pad, as on a PC's menus. The mouse
// buttons in those rows are left out: on the deploy screen the mouse is its pointer (flash_mouse.cpp); on the other
// screens the left button is A, the right B and the wheel's notches up and down (the screens' own rows are not
// hit-tested yet, so a click takes the row the screen has chosen).

#include "flash_keys.h"
#include "flash_spawn.h"  // ours: StepSpawnSelection

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/input/mnk/mnk_input_driver.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>

REXCVAR_DEFINE_BOOL(bf_flash_keys, true, "BF1943/Controls",
                    "The game's own screens (the deploy screen, the end of round) take the keys as their own buttons "
                    "(false: the keys press the controller's buttons there, as before)");
REXCVAR_DEFINE_BOOL(bf_debug_flash_keys, false, "BF1943/Controls",
                    "Log each key the game's own screens get, and the game's UI they are posted to (bf1943.log)");
REXCVAR_DECLARE(bool, mnk_mode);

REX_EXTERN(sub_82417238);  // a UI button number to its Flash key code
REX_EXTERN(sub_8269CC08);  // post a key event {code, 0 down or 1 up, 2 a key} to the UI's Flash player
REX_EXTERN(sub_8243A038);  // the in-game listener's press of a UI button (r4)
REX_EXTERN(sub_8241B468);  // the in-game listener's release of a UI button (r4): Back's alone does anything

namespace bf1943 {
void NoteMatchDevice(bool keyboard);      // game_menu.cpp: the prompts follow the device used
void GameMenuPassingKey(uint16_t xinput);  // game_menu.cpp: our pause follows the keys on the game's own pages
bool SpawnMouseActive();                   // flash_mouse.cpp: the deploy screen's pointer is free
}  // namespace bf1943

namespace bf1943::flash_keys {
namespace {
using Clock = std::chrono::steady_clock;

uint32_t Load32(const uint8_t* base, uint32_t a) {
  const uint8_t* p = base + a;
  return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
void Store32(uint8_t* base, uint32_t a, uint32_t v) {
  for (int i = 0; i < 4; ++i) base[a + i] = uint8_t(v >> (24 - 8 * i));
}
bool Guest(uint32_t a) { return a >= 0x10000 && a < 0xF0000000; }

struct Binding {
  Button button;
  const char* bind;     // the SDK's keybind_* setting (the Menu keys rows), or null
  const char* fixed;    // the PC's own keys for it, always
  uint16_t xinput;      // the controller's bit for it (our pause's tracking of the game's pages), 0 none
};
constexpr Binding kBindings[] = {
    {kUp, "keybind_dpad_up", "Up", 0x0001},
    {kDown, "keybind_dpad_down", "Down", 0x0002},
    {kLeft, "keybind_dpad_left", "Left", 0x0004},
    {kRight, "keybind_dpad_right", "Right", 0x0008},
    {kStart, "keybind_start", nullptr, 0x0010},
    {kBack, "keybind_back", nullptr, 0x0020},
    {kRS, "keybind_rstick_press", nullptr, 0x0080},
    {kLB, "keybind_left_shoulder", nullptr, 0x0100},
    {kRB, "keybind_right_shoulder", nullptr, 0x0200},
    {kA, "keybind_a", "Return,NumpadEnter", 0x1000},
    {kB, "keybind_b", "Escape", 0x2000},
    {kX, "keybind_x", nullptr, 0x4000},
    {kY, "keybind_y", nullptr, 0x8000},
    {kLT, "keybind_left_trigger", nullptr, 0},
    {kRT, "keybind_right_trigger", nullptr, 0},
};

// A bind's keys without those the PC's own keys have (Enter, Esc, the arrows: Return is the SDK's Start, the arrows
// its right stick) and without the mouse's buttons and wheel (the pointer's).
std::string ScreenKeys(const std::string& text) {
  static std::unordered_map<std::string, std::string> cache;
  if (auto it = cache.find(text); it != cache.end()) return it->second;
  static constexpr std::string_view kTaken[] = {"Up",  "Down", "Left", "Right",  "Return", "NumpadEnter", "Escape",
                                                "LMB", "RMB",  "MMB",  "Mouse4", "Mouse5", "MB4",         "MB5",
                                                "WheelUp", "WheelDown"};
  std::string out;
  size_t pos = 0;
  while (pos <= text.size()) {
    const size_t comma = std::min(text.find(',', pos), text.size());
    const std::string token = text.substr(pos, comma - pos);
    pos = comma + 1;
    if (token.empty()) continue;
    const size_t plus = token.rfind('+');
    const std::string_view key = std::string_view(token).substr(plus == std::string::npos ? 0 : plus + 1);
    bool taken = false;
    for (std::string_view t : kTaken) taken = taken || key == t;
    if (taken) continue;
    if (!out.empty()) out += ',';
    out += token;
  }
  if (cache.size() > 256) cache.clear();
  return cache[text] = out;
}

struct State {
  std::mutex mutex;  // the click queue (the overlay's thread)
  std::deque<Button> clicks;
  // The game's thread's own:
  std::array<bool, 19> held{};
  std::array<bool, 2> mouse{};  // the left and right mouse buttons
  bool seed = true;             // the next read takes what is held as already held
  int click_down = -1;  // a click's button pressed at the last read: its release at this one
  Clock::time_point next_click{};
  bool logged = false;
  uint32_t scratch = 0;
  // In the world (PlayTick): the scoreboard's keys.
  bool playing = false;
  bool play_key = false;                 // the key held at the last read
  bool play_back = false;                // Back's press given, its release not yet
  std::array<bool, 3> play_rows{};       // up, down and Y at the last read, while it is held
} g;
std::atomic<bool> g_active{false};
std::atomic<bool> g_navigation{false};

constexpr uint32_t kGameUi = 0x82CAE5BC;  // the game's UI, as its own posts read it (sub_8243A038)

// A button's key event, down or up, posted to the Flash player of the game's UI as its listeners post it.
void Send(PPCContext& ctx, uint8_t* base, uint32_t ui, Button button, bool down) {
  const uint32_t game_ui = Load32(base, kGameUi);
  if (!g.logged) {
    g.logged = true;
    REXLOG_INFO("BF flash keys: the game's UI {:08X} (the menu's calls came from {:08X})", game_ui, ui);
  }
  if (Guest(game_ui)) ui = game_ui;
  if (!Guest(ui) || !Guest(Load32(base, ui + 20))) return;  // (sub_8269CC08 posts nothing without the player)
  if (!g.scratch) g.scratch = REX_KERNEL_MEMORY()->SystemHeapAlloc(16);
  if (!g.scratch) return;
  PPCContext call = ctx;
  call.r4.u64 = uint64_t(button);
  sub_82417238(call, base);
  const uint32_t code = call.r3.u32;
  if (!code) return;
  Store32(base, g.scratch, code);
  Store32(base, g.scratch + 4, down ? 0 : 1);
  Store32(base, g.scratch + 8, 2);
  call = ctx;
  call.r3.u64 = ui;
  call.r4.u64 = g.scratch;
  sub_8269CC08(call, base);
}

// Back's press or release in a match, as the in-game listener takes the controller's.
void SendPlayBack(PPCContext& ctx, uint8_t* base, bool down) {
  const uint32_t ui = Load32(base, kGameUi);
  if (!Guest(ui) || !Guest(Load32(base, ui + 20))) return;  // (as Send: nothing without the player)
  PPCContext call = ctx;
  call.r3.u64 = ui;
  call.r4.u64 = uint64_t(kBack);
  if (down) sub_8243A038(call, base);
  else sub_8241B468(call, base);
  if (REXCVAR_GET(bf_debug_flash_keys)) REXLOG_INFO("BF flash keys: the scoreboard's key {}", down ? "down" : "up");
}

void Pressed(Button button, const char* how) {
  g_navigation.store(true, std::memory_order_relaxed);
  NoteMatchDevice(true);
  for (const Binding& b : kBindings)
    if (b.button == button && b.xinput) GameMenuPassingKey(b.xinput);
  if (REXCVAR_GET(bf_debug_flash_keys)) REXLOG_INFO("BF flash keys: button {} ({})", int(button), how);
}
}  // namespace

bool Enabled() { return REXCVAR_GET(bf_flash_keys) && REXCVAR_GET(mnk_mode); }

bool Active() { return g_active.load(std::memory_order_relaxed); }

bool Click(Button button) {
  if (!Active()) return false;
  std::lock_guard lock(g.mutex);
  if (g.clicks.size() < 8) g.clicks.push_back(button);
  return true;
}

bool TakeNavigation() { return g_navigation.exchange(false, std::memory_order_relaxed); }

bool Wheel(int direction) {
  if (!Active() || SpawnMouseActive()) return false;
  return Click(direction > 0 ? kUp : kDown);
}

void Tick(PPCContext& ctx, uint8_t* base, uint32_t ui, bool screen) {
  const bool active = screen && Enabled();
  if (g_active.exchange(active) != active) {
    REXLOG_INFO("BF flash keys: {}", active ? "the game's own screen takes the keys as its buttons (the pad none)"
                                            : "the game's own screens do not have the keys");
    // Whatever is held now stays with what it was pressed for (the click that chose a page of our pause, the key that
    // spawned): only a press after this counts.
    // (Back held as the world comes: its release here, the scoreboard would wait for it for ever.)
    if (!active && g.held[size_t(kBack)]) Send(ctx, base, ui, kBack, false);
    if (!active) g.held[size_t(kBack)] = false;
    g.seed = true;
    g.click_down = -1;
    std::lock_guard lock(g.mutex);
    g.clicks.clear();
  }
  if (!active) return;
  const auto now = Clock::now();
  // A click's release, the read after its press (as a button tapped on the controller).
  if (g.click_down >= 0) {
    if (!g.held[size_t(g.click_down)]) Send(ctx, base, ui, Button(g.click_down), false);
    g.click_down = -1;
    g.next_click = now + std::chrono::milliseconds(120);
  }
  for (const Binding& b : kBindings) {
    std::string keys = b.bind ? ScreenKeys(rex::cvar::GetFlagByName(b.bind)) : std::string();
    if (b.fixed) keys = keys.empty() ? std::string(b.fixed) : keys + "," + b.fixed;
    const bool down = !keys.empty() && rex::input::mnk::KeysHeld(keys);
    bool& was = g.held[size_t(b.button)];
    if (down == was || g.seed) {
      was = down;
      continue;
    }
    was = down;
    if ((b.button == kUp || b.button == kDown) && SpawnMouseActive() && SpawnByOwnMap()) {  // ours: the next flag to spawn at
      if (down) NoteMatchDevice(true), StepSpawnSelection(0, 0, b.button == kDown ? 1 : -1);
      continue;
    }
    Send(ctx, base, ui, b.button, down);
    if (down) Pressed(b.button, "key");
  }
  // The mouse's buttons, where the screen has no pointer of ours (the deploy screen's is flash_mouse.cpp): the left
  // confirms (A) and the right goes back (B), as the screen's own buttons.
  const bool pointer = SpawnMouseActive();
  for (const auto& [button, key, index] : {std::tuple{kA, "LMB", 0}, std::tuple{kB, "RMB", 1}}) {
    const bool down = !pointer && rex::input::mnk::KeysHeld(key);
    bool& was = g.mouse[size_t(index)];
    if (down == was || g.seed) {
      was = down;
      continue;
    }
    was = down;
    if (g.held[size_t(button)]) continue;  // its key holds it already
    Send(ctx, base, ui, button, down);
    if (down) Pressed(button, key);
  }
  g.seed = false;
  if (now >= g.next_click) {
    Button click;
    {
      std::lock_guard lock(g.mutex);
      if (g.clicks.empty()) return;
      click = g.clicks.front();
      g.clicks.pop_front();
    }
    if (!g.held[size_t(click)]) {
      Send(ctx, base, ui, click, true);
      Pressed(click, "click");
      g.click_down = int(click);
    }
  }
}

void PlayTick(PPCContext& ctx, uint8_t* base, bool playing, const std::string& keys) {
  const bool down = playing && !keys.empty() && rex::input::mnk::KeysHeld(keys);
  // A key held as play begins (the spawn, our menu or the chat closing) is no press.
  const bool seed = playing && !g.playing;
  g.playing = playing;
  const bool pressed = down && !g.play_key && !seed;
  g.play_key = down;
  if (pressed && !g.play_back) {
    g.play_back = true;
    SendPlayBack(ctx, base, true);
  } else if (!down && g.play_back) {
    g.play_back = false;
    SendPlayBack(ctx, base, false);
  }
  // The scoreboard's own buttons, only while it is held: everywhere else in play these keys are the soldier's alone.
  constexpr Button kRowButtons[] = {kUp, kDown, kY};
  for (size_t i = 0; i < std::size(kRowButtons); ++i) {
    bool held = false;
    if (g.play_back)
      for (const Binding& b : kBindings) {
        if (b.button != kRowButtons[i]) continue;
        std::string k = ScreenKeys(rex::cvar::GetFlagByName(b.bind));
        if (b.fixed) k = k.empty() ? std::string(b.fixed) : k + "," + b.fixed;
        held = !k.empty() && rex::input::mnk::KeysHeld(k);
      }
    if (held == g.play_rows[i]) continue;
    g.play_rows[i] = held;
    if (!pressed) Send(ctx, base, 0, kRowButtons[i], held);  // (held already as the scoreboard opens: no press)
  }
}

}  // namespace bf1943::flash_keys
