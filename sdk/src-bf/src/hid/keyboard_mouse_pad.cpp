/**
 * @file        hid/keyboard_mouse_pad.cpp
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <ranges>
#include <utility>

#include <rex/logging/log_category.h>
#include <rex/hid/bf_mnk.h>
#include <rex/hid/pad.h>
#include <rex/input_keys.h>

#include "hid/input_internal.h"

namespace rex::hid::detail {

namespace {

// Battlefield 1943 Reborn patch (bf_mnk.h): what the keys gave the pad at its last read, the tests' keys, the
// mouse's look and the bind source.
std::atomic<bool> g_mouse_look_active{true};
std::atomic<u32> g_last_key_buttons{0};
std::atomic<bool> g_last_key_axes{false};
std::atomic<u32> g_last_key_triggers{0};     // left in the low byte, right in the next
std::atomic<u32> g_last_key_left_stick{0};   // x in the low 16 bits, y in the high 16 (signed)
std::atomic<u32> g_last_key_right_stick{0};  // the same, the keys' and the mouse's
std::mutex g_test_keys_mutex;
bool g_test_keys[256] = {};
std::atomic<int> g_test_keys_held{0};
std::atomic<rex::hid::bf::BindSource> g_bind_source{nullptr};
// Native keyboard and mouse (bf_mnk.h SetPadFeed, KeysHeld): the feed switch, the keys held at the last read, the
// buttons their binds press, and the binding texts parsed so far.
std::atomic<bool> g_pad_feed{true};
std::atomic<u32> g_held_bind_buttons{0};
std::mutex g_held_mutex;
bool g_held[256] = {};
std::unordered_map<std::string, std::vector<KeyChord>> g_held_chords;

u32 PackPair(i32 low, i32 high) {
  return u32(u16(i16(low))) | (u32(u16(i16(high))) << 16);
}

constexpr rex::hid::PadDeviceID kKeyboardMouseDevice = rex::hid::PadDeviceID{0x4D4E4B00};
constexpr size_t kMaxQueuedKeystrokes = 256;
constexpr f64 kMouseBaseScale = 200.0;

KeyModifiers HeldModifiers(const bool (&key_down)[256]) {
  KeyModifiers mods = KeyModifiers::kNone;
  if (key_down[std::to_underlying(VirtualKey::kShift)]) {
    mods |= KeyModifiers::kShift;
  }
  if (key_down[std::to_underlying(VirtualKey::kControl)]) {
    mods |= KeyModifiers::kCtrl;
  }
  if (key_down[std::to_underlying(VirtualKey::kMenu)]) {
    mods |= KeyModifiers::kAlt;
  }
  return mods;
}

// Battlefield 1943 Reborn patch (27 Nov 2026, v0.10's mnk rules again): a bind with no modifier fires whatever
// modifiers are held (Shift is sprint and Control crouch, and W has to keep walking and Space jumping while they are
// held); one that names modifiers ("Shift+Up") needs exactly those, leaving out the bound key's own (a bind to
// "Shift" holds Shift while pressed). v0.11 asked every bind for exactly the held modifiers, so holding Shift stopped
// all the plain keys.
u8 ModifierOf(VirtualKey key) {
  switch (key) {
    case VirtualKey::kShift:
      return std::to_underlying(KeyModifiers::kShift);
    case VirtualKey::kControl:
      return std::to_underlying(KeyModifiers::kCtrl);
    case VirtualKey::kMenu:
      return std::to_underlying(KeyModifiers::kAlt);
    default:
      return 0;
  }
}

bool IsBindPressed(const bool (&key_down)[256], const std::vector<KeyChord>& chords) {
  const u8 live = std::to_underlying(HeldModifiers(key_down));
  return std::ranges::any_of(chords, [&](const KeyChord& chord) {
    const u16 index = static_cast<u16>(chord.key);
    const u8 want = std::to_underlying(chord.modifiers);
    if (want != 0 && want != (live & static_cast<u8>(~ModifierOf(chord.key)))) {
      return false;
    }
    return index < 256 && key_down[index];
  });
}

u8 VirtualKeyToHIDUsage(VirtualKey vk_enum) {
  const u32 vk = static_cast<u32>(vk_enum);
  if (vk >= 'A' && vk <= 'Z') {
    return static_cast<u8>(vk - 'A' + 0x04);
  }
  if (vk >= '1' && vk <= '9') {
    return static_cast<u8>(vk - '1' + 0x1E);
  }
  if (vk >= static_cast<u32>(VirtualKey::kF1) && vk <= static_cast<u32>(VirtualKey::kF12)) {
    return static_cast<u8>(vk - static_cast<u32>(VirtualKey::kF1) + 0x3A);
  }
  if (vk >= static_cast<u32>(VirtualKey::kF13) && vk <= static_cast<u32>(VirtualKey::kF24)) {
    return static_cast<u8>(vk - static_cast<u32>(VirtualKey::kF13) + 0x68);
  }
  if (vk >= static_cast<u32>(VirtualKey::kNumpad1) &&
      vk <= static_cast<u32>(VirtualKey::kNumpad9)) {
    return static_cast<u8>(vk - static_cast<u32>(VirtualKey::kNumpad1) + 0x59);
  }
  if (vk >= static_cast<u32>(VirtualKey::kLShift) && vk <= static_cast<u32>(VirtualKey::kLMenu)) {
    return static_cast<u8>(vk - static_cast<u32>(VirtualKey::kLShift) + 0xE1);
  }
  switch (vk_enum) {
    case VirtualKey::k0:
      return 0x27;
    case VirtualKey::kReturn:
      return 0x28;
    case VirtualKey::kEscape:
      return 0x29;
    case VirtualKey::kBack:
      return 0x2A;
    case VirtualKey::kTab:
      return 0x2B;
    case VirtualKey::kSpace:
      return 0x2C;
    case VirtualKey::kOemMinus:
      return 0x2D;
    case VirtualKey::kOemPlus:
      return 0x2E;
    case VirtualKey::kOem4:
      return 0x2F;
    case VirtualKey::kOem6:
      return 0x30;
    case VirtualKey::kOem5:
      return 0x31;
    case VirtualKey::kOem1:
      return 0x33;
    case VirtualKey::kOem7:
      return 0x34;
    case VirtualKey::kOem3:
      return 0x35;
    case VirtualKey::kOemComma:
      return 0x36;
    case VirtualKey::kOemPeriod:
      return 0x37;
    case VirtualKey::kOem2:
      return 0x38;
    case VirtualKey::kCapital:
      return 0x39;
    case VirtualKey::kSnapshot:
      return 0x46;
    case VirtualKey::kScroll:
      return 0x47;
    case VirtualKey::kPause:
      return 0x48;
    case VirtualKey::kInsert:
      return 0x49;
    case VirtualKey::kHome:
      return 0x4A;
    case VirtualKey::kPrior:
      return 0x4B;
    case VirtualKey::kDelete:
      return 0x4C;
    case VirtualKey::kEnd:
      return 0x4D;
    case VirtualKey::kNext:
      return 0x4E;
    case VirtualKey::kRight:
      return 0x4F;
    case VirtualKey::kLeft:
      return 0x50;
    case VirtualKey::kDown:
      return 0x51;
    case VirtualKey::kUp:
      return 0x52;
    case VirtualKey::kNumLock:
      return 0x53;
    case VirtualKey::kDivide:
      return 0x54;
    case VirtualKey::kMultiply:
      return 0x55;
    case VirtualKey::kSubtract:
      return 0x56;
    case VirtualKey::kAdd:
      return 0x57;
    case VirtualKey::kNumpad0:
      return 0x62;
    case VirtualKey::kDecimal:
      return 0x63;
    case VirtualKey::kApps:
      return 0x65;
    default:
      return 0x00;
  }
}

constexpr std::array<std::pair<size_t, u16>, 15> kButtonBinds = {{
    {kBindA, rex::hid::kPadA},
    {kBindB, rex::hid::kPadB},
    {kBindX, rex::hid::kPadX},
    {kBindY, rex::hid::kPadY},
    {kBindLeftShoulder, rex::hid::kPadLeftShoulder},
    {kBindRightShoulder, rex::hid::kPadRightShoulder},
    {kBindLStickPress, rex::hid::kPadLeftThumb},
    {kBindRStickPress, rex::hid::kPadRightThumb},
    {kBindBack, rex::hid::kPadBack},
    {kBindStart, rex::hid::kPadStart},
    {kBindGuide, rex::hid::kPadGuide},
    {kBindDPadUp, rex::hid::kPadDPadUp},
    {kBindDPadDown, rex::hid::kPadDPadDown},
    {kBindDPadLeft, rex::hid::kPadDPadLeft},
    {kBindDPadRight, rex::hid::kPadDPadRight},
}};

Error NotConnected() {
  return Error(ErrorCategory::kNotFound, "keyboard and mouse emulation is off");
}

}  // namespace

KeyboardMousePad::KeyboardMousePad(rex::hid::InputSettings& settings, hid::IBindingSet& bindings,
                                   const std::atomic<bool>& focused)
    : settings_(settings), bindings_(bindings), focused_(focused) {
  RefreshBinds();
}

KeyboardMousePad::~KeyboardMousePad() = default;

void KeyboardMousePad::RefreshBinds() {
  for (const std::string& message : bindings_.TakeParseErrors()) {
    REXHID_WARN("{}, the binding keeps its previous keys", message);
  }
  const u32 generation = bindings_.GetGeneration();
  if (generation == bind_generation_) {
    return;
  }
  bind_generation_ = generation;
  std::array<std::vector<KeyChord>, kBindCount> fresh;
  for (size_t i = 0; i < kBindCount; ++i) {
    for (const InputSource& source : bindings_.GetSources(i)) {
      if (source.type == InputSourceType::kKey) {
        fresh[i].push_back({static_cast<VirtualKey>(source.code), source.modifiers});
      }
    }
  }
  std::lock_guard lock(mutex_);
  binds_ = std::move(fresh);
}

bool KeyboardMousePad::IsEnabled() const {
  return settings_.mnk_mode.Get() || settings_.mnk_passthrough.Get();
}

bool KeyboardMousePad::IsPassthrough() const {
  return settings_.mnk_passthrough.Get();
}

u64 KeyboardMousePad::GetDeviceRevision() const {
  const u32 mode = (IsEnabled() ? 1u : 0u) | (IsPassthrough() ? 2u : 0u);
  if (listed_mode_.exchange(mode, std::memory_order_relaxed) != mode) {
    revision_.fetch_add(1, std::memory_order_relaxed);
  }
  return revision_.load(std::memory_order_relaxed);
}

void KeyboardMousePad::EnumerateDevices(std::vector<rex::hid::PadDevice>& out) {
  if (!IsEnabled()) {
    return;
  }
  rex::hid::PadDevice device;
  device.id = kKeyboardMouseDevice;
  device.name = IsPassthrough() ? "Keyboard" : "Keyboard and Mouse";
  out.push_back(std::move(device));
}

Result<rex::hid::PadCapabilities> KeyboardMousePad::GetDeviceCapabilities(
    rex::hid::PadDeviceID id) {
  if (!IsEnabled() || id != kKeyboardMouseDevice) {
    return std::unexpected(NotConnected());
  }
  if (IsPassthrough()) {
    rex::hid::PadCapabilities caps;
    caps.subtype = kSubtypeUSBKeyboard;
    return caps;
  }
  return MakeFullPadCapabilities();
}

bool KeyboardMousePad::IsPressed(size_t index) const {
  // Battlefield 1943 Reborn patch (bf_mnk.h): the bind source's keys for it, if it gives any.
  if (const rex::hid::bf::BindSource source = g_bind_source.load(std::memory_order_relaxed)) {
    std::string keys;
    if (source(kKeyBindDescs[index].name, keys)) {
      return IsBindPressed(held_, SourceChords(index, keys));
    }
  }
  return IsBindPressed(held_, binds_[index]);
}

const std::vector<KeyChord>& KeyboardMousePad::SourceChords(size_t index, const std::string& keys) const {
  auto& [text, chords] = source_chords_[index];
  if (text != keys || (chords.empty() && !keys.empty())) {
    text = keys;
    chords.clear();
    std::string_view rest = keys;
    while (!rest.empty()) {
      const size_t comma = rest.find(',');
      std::string_view item = rest.substr(0, comma);
      rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
      while (!item.empty() && item.front() == ' ') item.remove_prefix(1);
      while (!item.empty() && item.back() == ' ') item.remove_suffix(1);
      if (item.empty()) {
        continue;
      }
      if (auto source = rex::ParseInputSource(item); source && source->type == InputSourceType::kKey) {
        chords.push_back({static_cast<VirtualKey>(source->code), source->modifiers});
      }
    }
  }
  return chords;
}

Result<rex::hid::PadState> KeyboardMousePad::GetDeviceState(rex::hid::PadDeviceID id) {
  if (!IsEnabled() || id != kKeyboardMouseDevice) {
    return std::unexpected(NotConnected());
  }
  if (IsPassthrough()) {
    return Err<rex::hid::PadState>(ErrorCategory::kNotFound,
                                   "passthrough keeps the user free for a pad");
  }

  const bool focused = focused_.load(std::memory_order_relaxed);
  // Battlefield 1943 Reborn patch (bf_mnk.h): the mouse's look turned off by the title leaves the pointer free; the
  // tests' keys count without the window's focus.
  const bool look = g_mouse_look_active.load(std::memory_order_relaxed);
  pointer_lock_.store(settings_.mnk_mouse.Get() && focused && look, std::memory_order_relaxed);
  const bool tests = g_test_keys_held.load(std::memory_order_relaxed) > 0;
  if (!focused && !tests) {
    ClearLastKeys();  // (Battlefield 1943 Reborn patch: nothing of the keys' in this read, so none reported either)
    {
      std::lock_guard held_lock(g_held_mutex);  // (and none held for KeysHeld)
      std::memset(g_held, 0, sizeof(g_held));
    }
    g_held_bind_buttons.store(0, std::memory_order_relaxed);
    return rex::hid::PadState{};
  }

  std::lock_guard guard(mutex_);
  {
    std::lock_guard test_lock(g_test_keys_mutex);
    for (size_t k = 0; k < 256; ++k) {
      held_[k] = (focused && key_down_[k]) || g_test_keys[k];
    }
  }

  rex::hid::PadState state;
  u16 buttons = 0;
  for (const auto& [index, bit] : kButtonBinds) {
    if (IsPressed(index)) {
      buttons |= bit;
    }
  }

  i32 lx = 0;
  i32 ly = 0;
  i32 rx = 0;
  i32 ry = 0;
  if (IsPressed(kBindLStickLeft)) {
    lx -= INT16_MAX;
  }
  if (IsPressed(kBindLStickRight)) {
    lx += INT16_MAX;
  }
  if (IsPressed(kBindLStickUp)) {
    ly += INT16_MAX;
  }
  if (IsPressed(kBindLStickDown)) {
    ly -= INT16_MAX;
  }
  if (IsPressed(kBindRStickLeft)) {
    rx -= INT16_MAX;
  }
  if (IsPressed(kBindRStickRight)) {
    rx += INT16_MAX;
  }
  if (IsPressed(kBindRStickUp)) {
    ry += INT16_MAX;
  }
  if (IsPressed(kBindRStickDown)) {
    ry -= INT16_MAX;
  }

  // Battlefield 1943 Reborn patch (bf_mnk.h): the keys' own contribution, before the mouse's.
  const bool key_axes = lx || ly || rx || ry || IsPressed(kBindLeftTrigger) || IsPressed(kBindRightTrigger);
  const i32 key_lx = lx, key_ly = ly;
  if (settings_.mnk_mouse.Get() && look) {
    const f64 sensitivity = settings_.mnk_sensitivity.Get();
    rx += static_cast<i32>(static_cast<f64>(mouse_dx_) * sensitivity * kMouseBaseScale);
    ry += static_cast<i32>(static_cast<f64>(-mouse_dy_) * sensitivity * kMouseBaseScale);
  }
  mouse_dx_ = 0.0f;
  mouse_dy_ = 0.0f;

  auto clamp16 = [](i32 value) {
    return static_cast<i16>(
        std::clamp(value, static_cast<i32>(INT16_MIN), static_cast<i32>(INT16_MAX)));
  };
  state.buttons = buttons;
  state.left_trigger = IsPressed(kBindLeftTrigger) ? 0xFF : 0;
  state.right_trigger = IsPressed(kBindRightTrigger) ? 0xFF : 0;
  state.thumb_lx = clamp16(lx);
  state.thumb_ly = clamp16(ly);
  state.thumb_rx = clamp16(rx);
  state.thumb_ry = clamp16(ry);
  // Battlefield 1943 Reborn patch (bf_mnk.h): the keys held now for KeysHeld, and the buttons their binds press; with
  // the feed off the pad gets nothing of the keys' or the mouse's (the title writes them as its own actions).
  {
    std::lock_guard held_lock(g_held_mutex);
    std::memcpy(g_held, held_, sizeof(g_held));
  }
  g_held_bind_buttons.store(buttons, std::memory_order_relaxed);
  if (!g_pad_feed.load(std::memory_order_relaxed)) {
    ClearLastKeys();
    return rex::hid::PadState{};
  }
  // Battlefield 1943 Reborn patch (bf_mnk.h): what the keys gave, for the title's own menus.
  g_last_key_buttons.store(buttons, std::memory_order_relaxed);
  g_last_key_axes.store(key_axes, std::memory_order_relaxed);
  g_last_key_triggers.store(u32(state.left_trigger) | (u32(state.right_trigger) << 8), std::memory_order_relaxed);
  g_last_key_left_stick.store(PackPair(clamp16(key_lx), clamp16(key_ly)), std::memory_order_relaxed);
  g_last_key_right_stick.store(PackPair(state.thumb_rx, state.thumb_ry), std::memory_order_relaxed);
  return state;
}

u16 KeyboardMousePad::TakeDevicePresses(rex::hid::PadDeviceID id) {
  if (!IsEnabled() || IsPassthrough() || id != kKeyboardMouseDevice) {
    return 0;
  }
  std::lock_guard lock(mutex_);
  return std::exchange(pressed_, u16{0});
}

Result<void> KeyboardMousePad::SetDeviceVibration(rex::hid::PadDeviceID id,
                                                  const rex::hid::PadVibration&) {
  if (!IsEnabled() || id != kKeyboardMouseDevice) {
    return std::unexpected(NotConnected());
  }
  return {};
}

Result<rex::hid::PadKeystroke> KeyboardMousePad::TakeKeystroke() {
  if (!IsEnabled() || !IsPassthrough()) {
    return std::unexpected(NotConnected());
  }
  std::lock_guard lock(mutex_);
  if (queue_.empty()) {
    return Err<rex::hid::PadKeystroke>(ErrorCategory::kNotFound, "no keystroke is queued");
  }
  rex::hid::PadKeystroke keystroke = queue_.front();
  queue_.pop_front();
  return keystroke;
}

void KeyboardMousePad::OnEvent(InputEvent& event) {
  RefreshBinds();
  switch (event.type) {
    case InputEvent::Type::kKeyDown:
      OnKey(event, true);
      break;
    case InputEvent::Type::kKeyUp:
      OnKey(event, false);
      break;
    case InputEvent::Type::kKeyChar:
      OnChar(event);
      break;
    case InputEvent::Type::kButtonDown:
      OnButton(event, true);
      break;
    case InputEvent::Type::kButtonUp:
      OnButton(event, false);
      break;
    case InputEvent::Type::kMotion:
      OnMotion(event);
      break;
    case InputEvent::Type::kFocusLost:
      OnFocusLost();
      break;
    default:
      break;
  }
}

void KeyboardMousePad::PushKeystroke(const rex::hid::PadKeystroke& keystroke) {
  if (queue_.size() >= kMaxQueuedKeystrokes) {
    queue_.pop_front();
  }
  queue_.push_back(keystroke);
}

void KeyboardMousePad::SetKeyState(u16 key, bool down) {
  if (key < 256) {
    key_down_[key] = down;
  }
}

// Battlefield 1943 Reborn patch (29 Nov 2026, SDK v0.12): v0.12's press latch uses the same modifier rule as
// IsBindPressed above (a bind with no modifier latches whatever modifiers are held), not upstream's exact match.
// It latches the SDK's own binds_ only, not the game's bind source (bf_mnk.h, which IsPressed asks): nothing calls
// TakePadPresses today. Before anything does, latch the keys here and resolve them through the source at the read
// (the source is the game's, and is not asked from the UI thread).
void KeyboardMousePad::LatchPresses(u16 key) {
  const u8 live = std::to_underlying(HeldModifiers(key_down_));
  for (const auto& [index, bit] : kButtonBinds) {
    if (std::ranges::any_of(binds_[index], [&](const KeyChord& chord) {
          const u8 want = std::to_underlying(chord.modifiers);
          return static_cast<u16>(chord.key) == key &&
                 (want == 0 || want == (live & static_cast<u8>(~ModifierOf(chord.key))));
        })) {
      pressed_ = static_cast<u16>(pressed_ | bit);
    }
  }
}

void KeyboardMousePad::OnKey(const InputEvent& event, bool down) {
  if (!IsEnabled() || (down && !focused_.load(std::memory_order_relaxed))) {
    return;
  }
  std::lock_guard lock(mutex_);
  if (IsPassthrough()) {
    rex::hid::PadKeystroke keystroke;
    keystroke.virtual_key = static_cast<u16>(event.key);
    keystroke.hid_code = VirtualKeyToHIDUsage(event.key);
    u16 flags = down ? kKeystrokeKeyDown : kKeystrokeKeyUp;
    if (down && event.repeat) {
      flags |= kKeystrokeRepeat;
    }
    if (HasFlags(event.modifiers, KeyModifiers::kShift)) {
      flags |= kKeystrokeShift;
    }
    if (HasFlags(event.modifiers, KeyModifiers::kCtrl)) {
      flags |= kKeystrokeCtrl;
    }
    if (HasFlags(event.modifiers, KeyModifiers::kAlt)) {
      flags |= kKeystrokeAlt;
    }
    keystroke.flags = flags;
    PushKeystroke(keystroke);
    return;
  }
  SetKeyState(static_cast<u16>(event.key), down);
  if (down && !event.repeat) {
    LatchPresses(static_cast<u16>(event.key));
  }
}

void KeyboardMousePad::OnChar(const InputEvent& event) {
  if (!IsEnabled() || !IsPassthrough()) {
    return;
  }
  std::lock_guard lock(mutex_);
  if (queue_.empty()) {
    return;
  }
  rex::hid::PadKeystroke& last = queue_.back();
  if (!(last.flags & kKeystrokeKeyDown) || last.unicode != 0) {
    return;
  }
  last.unicode = static_cast<u16>(event.character);
  last.flags = static_cast<u16>(last.flags | kKeystrokeValidUnicode);
}

void KeyboardMousePad::OnButton(const InputEvent& event, bool down) {
  if (!IsEnabled() || (down && !focused_.load(std::memory_order_relaxed))) {
    return;
  }
  std::lock_guard lock(mutex_);
  VirtualKey key = VirtualKey::kNone;
  switch (event.button) {
    case MouseButton::kLeft:
      key = VirtualKey::kLButton;
      break;
    case MouseButton::kRight:
      key = VirtualKey::kRButton;
      break;
    case MouseButton::kMiddle:
      key = VirtualKey::kMButton;
      break;
    case MouseButton::kX1:
      key = VirtualKey::kXButton1;
      break;
    case MouseButton::kX2:
      key = VirtualKey::kXButton2;
      break;
    case MouseButton::kNone:
      return;
  }
  SetKeyState(std::to_underlying(key), down);
  if (down && !IsPassthrough()) {
    LatchPresses(std::to_underlying(key));
  }
}

void KeyboardMousePad::OnMotion(const InputEvent& event) {
  if (!IsEnabled() || !focused_.load(std::memory_order_relaxed)) {
    return;
  }
  std::lock_guard lock(mutex_);
  mouse_dx_ += event.dx;
  mouse_dy_ += event.dy;
}

void KeyboardMousePad::OnFocusLost() {
  pointer_lock_.store(false, std::memory_order_relaxed);
  std::lock_guard lock(mutex_);
  std::memset(key_down_, 0, sizeof(key_down_));
  pressed_ = 0;
  mouse_dx_ = 0.0f;
  mouse_dy_ = 0.0f;
}

}  // namespace rex::hid::detail

namespace rex::hid::bf {

void SetMouseLookActive(bool active) { detail::g_mouse_look_active.store(active, std::memory_order_relaxed); }
bool IsMouseLookActive() { return detail::g_mouse_look_active.load(std::memory_order_relaxed); }
uint16_t LastKeyButtons() { return uint16_t(detail::g_last_key_buttons.load(std::memory_order_relaxed)); }
bool LastKeyAxes() { return detail::g_last_key_axes.load(std::memory_order_relaxed); }
uint8_t LastKeyTrigger(bool right) {
  return uint8_t(detail::g_last_key_triggers.load(std::memory_order_relaxed) >> (right ? 8 : 0));
}
int16_t LastKeyLeftStick(bool y) {
  return int16_t(uint16_t(detail::g_last_key_left_stick.load(std::memory_order_relaxed) >> (y ? 16 : 0)));
}
int16_t LastKeyRightStick(bool y) {
  return int16_t(uint16_t(detail::g_last_key_right_stick.load(std::memory_order_relaxed) >> (y ? 16 : 0)));
}
}  // namespace rex::hid::bf

namespace rex::hid::detail {
// Battlefield 1943 Reborn patch: a test holds keys (SetTestKey), which count without the window's focus.
bool TestKeysHeld() { return g_test_keys_held.load(std::memory_order_relaxed) > 0; }
// Battlefield 1943 Reborn patch: what the keys gave (bf::LastKey*) set to nothing, for a read whose keyboard state the
// title does not get (no focus, or InputSystem's ReadRawLocked leaving it out). The title takes the keys' part back out
// of the pad it got (its vehicle keys, its stick remapping): a stale value took it from a pad that never had it, and a
// held key turned a vehicle's stick full the other way (0.4.8.2).
void ClearLastKeys() {
  g_last_key_buttons.store(0, std::memory_order_relaxed);
  g_last_key_axes.store(false, std::memory_order_relaxed);
  g_last_key_triggers.store(0, std::memory_order_relaxed);
  g_last_key_left_stick.store(0, std::memory_order_relaxed);
  g_last_key_right_stick.store(0, std::memory_order_relaxed);
}
}  // namespace rex::hid::detail

namespace rex::hid::bf {
void SetTestKey(uint16_t virtual_key, bool down) {
  if (virtual_key >= 256) {
    return;
  }
  std::lock_guard lock(detail::g_test_keys_mutex);
  if (detail::g_test_keys[virtual_key] == down) {
    return;
  }
  detail::g_test_keys[virtual_key] = down;
  detail::g_test_keys_held.fetch_add(down ? 1 : -1, std::memory_order_relaxed);
}
void SetBindSource(BindSource source) { detail::g_bind_source.store(source, std::memory_order_relaxed); }

void SetPadFeed(bool feed) { detail::g_pad_feed.store(feed, std::memory_order_relaxed); }
bool PadFeed() { return detail::g_pad_feed.load(std::memory_order_relaxed); }
uint16_t HeldBindButtons() { return uint16_t(detail::g_held_bind_buttons.load(std::memory_order_relaxed)); }
bool KeysHeld(std::string_view keys) {
  if (keys.empty()) {
    return false;
  }
  std::lock_guard lock(detail::g_held_mutex);
  auto found = detail::g_held_chords.find(std::string(keys));
  if (found == detail::g_held_chords.end()) {
    if (detail::g_held_chords.size() > 4096) {
      detail::g_held_chords.clear();  // texts typed one key at a time in a menu: keep it bounded
    }
    std::vector<KeyChord> chords;
    std::string_view rest = keys;
    while (!rest.empty()) {
      const size_t comma = rest.find(',');
      std::string_view item = rest.substr(0, comma);
      rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
      while (!item.empty() && item.front() == ' ') item.remove_prefix(1);
      while (!item.empty() && item.back() == ' ') item.remove_suffix(1);
      if (item.empty()) {
        continue;
      }
      if (auto source = rex::ParseInputSource(item); source && source->type == InputSourceType::kKey) {
        chords.push_back({static_cast<VirtualKey>(source->code), source->modifiers});
      }
    }
    found = detail::g_held_chords.emplace(std::string(keys), std::move(chords)).first;
  }
  return detail::IsBindPressed(detail::g_held, found->second);
}

}  // namespace rex::hid::bf
