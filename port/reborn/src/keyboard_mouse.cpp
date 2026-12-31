// The keyboard and mouse as a controller, with Reborn 0.4.8's binds and rules (NOTICE.md).
//
// A bind is a list like "Q,Shift+W". One with modifiers in front needs exactly those. One without fires whatever
// is held, since Shift sprints while W walks. A modifier's name is a key of its own, but not after another one
// ("Ctrl+Shift" is no bind), as in SDK 0.12.

#include <bf/reborn/keybinds.h>
#include <bf/reborn/keyboard_mouse.h>
#include <bf/reborn/log_sink.h>
#include <bf/reborn/settings.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

REXCVAR_DEFINE_BOOL(mnk_mode, true, "Input", "Enable keyboard/mouse controller emulation");
REXCVAR_DEFINE_BOOL(mnk_mouse, true, "Input",
                    "Use the mouse for the right stick. Off: the right stick comes from the keys only");
REXCVAR_DEFINE_DOUBLE(mnk_sensitivity, 1.0, "Input", "Mouse sensitivity for right stick").range(0.0, 10.0);

#define BF_KEYBIND(name, keys, what) REXCVAR_DEFINE_STRING(name, keys, "Input/Keybinds/Controller", what)
BF_KEYBIND(keybind_a, "Space", "A button: jump (vehicles: change seat)");
BF_KEYBIND(keybind_b, "E", "B button: enter, use, pick up (vehicles: exit)");
BF_KEYBIND(keybind_x, "R", "X button: reload");
BF_KEYBIND(keybind_y, "F", "Y button: draw knife");
BF_KEYBIND(keybind_left_trigger, "RMB", "Left trigger: zoom");
BF_KEYBIND(keybind_right_trigger, "LMB", "Right trigger: fire");
BF_KEYBIND(keybind_left_shoulder, "G", "Left shoulder: grenade, explosives (vehicles: brake)");
BF_KEYBIND(keybind_right_shoulder, "Q", "Right shoulder: toggle weapon (vehicles: secondary fire)");
BF_KEYBIND(keybind_lstick_up, "W", "Left stick up");
BF_KEYBIND(keybind_lstick_down, "S", "Left stick down");
BF_KEYBIND(keybind_lstick_left, "A", "Left stick left");
BF_KEYBIND(keybind_lstick_right, "D", "Left stick right");
BF_KEYBIND(keybind_lstick_press, "Shift", "Left stick press: sprint");
BF_KEYBIND(keybind_rstick_up, "I", "Right stick up");
BF_KEYBIND(keybind_rstick_down, "K", "Right stick down");
BF_KEYBIND(keybind_rstick_left, "J", "Right stick left");
BF_KEYBIND(keybind_rstick_right, "L", "Right stick right");
BF_KEYBIND(keybind_rstick_press, "C,Control", "Right stick press: crouch");
BF_KEYBIND(keybind_dpad_up, "Up,V", "D pad up (vehicles: camera)");
BF_KEYBIND(keybind_dpad_down, "Down", "D pad down");
BF_KEYBIND(keybind_dpad_left, "Left", "D pad left");
BF_KEYBIND(keybind_dpad_right, "Right", "D pad right");
BF_KEYBIND(keybind_back, "Tab", "Back button: command (tap), score (hold)");
BF_KEYBIND(keybind_start, "Return", "Start button: game menu");
BF_KEYBIND(keybind_guide, "", "Guide button");
#undef BF_KEYBIND

namespace rex::input::mnk
{
namespace
{

using ui::VirtualKey;

constexpr DeviceId kDevice = static_cast<DeviceId>(0x4D4E4B00);
constexpr std::uint8_t kShiftHeld = 1;
constexpr std::uint8_t kControlHeld = 2;
constexpr std::uint8_t kAltHeld = 4;
constexpr double kMouseScale = 200.0;
constexpr std::size_t kMaxTexts = 4096; // binding texts kept parsed: a menu's field gives one for each key typed
constexpr std::chrono::milliseconds kShortestPress{34}; // a tick of the game at 30 Hz, the slowest it has
constexpr std::chrono::milliseconds kLongestTap{120};   // as Reborn holds a notch of the wheel

// One key of a bind, with the modifiers in front of it.
struct Chord
{
    std::uint8_t key;
    std::uint8_t modifiers;
};

std::atomic<bool> g_mouse_look{true};
std::atomic<std::uint16_t> g_buttons{0};
std::atomic<bool> g_axes{false};
std::atomic<std::uint32_t> g_triggers{0}; // left in the low byte, right in the next
std::atomic<std::uint32_t> g_left{0};     // x in the low half, y in the high
std::atomic<std::uint32_t> g_right{0};
std::atomic<BindSource> g_source{nullptr};
// The keys that a test's script holds, with their presses counted like those of the window's keys.
struct TestKeys
{
    bool held[256] = {};
    std::uint32_t presses[256] = {};
    std::chrono::steady_clock::time_point pressed_at[256] = {};
    std::chrono::steady_clock::time_point last{}; // the last press of any
    int count = 0;
};
std::mutex g_test_mutex;
TestKeys g_test;
std::atomic<bool> g_feed{true};
std::atomic<std::uint16_t> g_held_buttons{0};
std::mutex g_held_mutex; // guards g_held and g_texts
bool g_held[256] = {};   // the keys held at the last read
std::unordered_map<std::string, std::vector<Chord>> g_texts;

std::size_t index_of(VirtualKey key)
{
    return static_cast<std::size_t>(key);
}

std::uint8_t held_modifiers(const bool (&keys)[256])
{
    return static_cast<std::uint8_t>((keys[index_of(VirtualKey::kShift)] ? kShiftHeld : 0) |
                                     (keys[index_of(VirtualKey::kControl)] ? kControlHeld : 0) |
                                     (keys[index_of(VirtualKey::kMenu)] ? kAltHeld : 0));
}

// A bind's own key among the modifiers, or 0.
std::uint8_t modifier_of(VirtualKey key)
{
    return key == VirtualKey::kShift     ? kShiftHeld
           : key == VirtualKey::kControl ? kControlHeld
           : key == VirtualKey::kMenu    ? kAltHeld
                                         : 0;
}

// False for a word that names no key: an unknown name, the wheel, or only modifiers.
bool parse_chord(std::string_view token, Chord &out)
{
    std::uint8_t wanted = 0;
    for (;;)
    {
        const std::size_t plus = token.find('+');
        if (plus == std::string_view::npos || plus == 0)
            break;
        const std::string_view head = token.substr(0, plus);
        if (head == "Shift")
            wanted |= kShiftHeld;
        else if (head == "Ctrl" || head == "Control")
            wanted |= kControlHeld;
        else if (head == "Alt")
            wanted |= kAltHeld;
        else
            break;
        token.remove_prefix(plus + 1);
    }
    const VirtualKey key = ui::ParseVirtualKey(token);
    if (key == VirtualKey::kNone || index_of(key) >= 256 || (wanted && modifier_of(key)))
        return false;
    out = {static_cast<std::uint8_t>(index_of(key)), wanted};
    return true;
}

std::vector<Chord> parse_list(std::string_view rest)
{
    std::vector<Chord> out;
    while (!rest.empty())
    {
        const std::size_t comma = rest.find(',');
        std::string_view token = rest.substr(0, comma);
        rest = comma == std::string_view::npos ? std::string_view() : rest.substr(comma + 1);
        while (!token.empty() && token.front() == ' ')
            token.remove_prefix(1);
        while (!token.empty() && token.back() == ' ')
            token.remove_suffix(1);
        Chord chord;
        if (!token.empty() && parse_chord(token, chord))
            out.push_back(chord);
    }
    return out;
}

bool any_pressed(const bool (&keys)[256], const std::vector<Chord> &chords)
{
    const std::uint8_t held = held_modifiers(keys);
    for (const Chord &chord : chords)
    {
        if ((!chord.modifiers || chord.modifiers == held) && keys[chord.key])
            return true;
    }
    return false;
}

// Under g_held_mutex.
const std::vector<Chord> &chords_of(std::string_view text)
{
    const auto found = g_texts.find(std::string(text));
    if (found != g_texts.end())
        return found->second;
    if (g_texts.size() >= kMaxTexts)
        g_texts.clear();
    return g_texts.emplace(std::string(text), parse_list(text)).first->second;
}

// Presses are counted for each key. These are the numbers at the last read, and of those that somebody has seen. Under
// g_held_mutex.
std::uint32_t g_read_presses[256] = {};
std::uint32_t g_seen_presses[256] = {};

bool taps_count()
{
    static const bool on = [] {
        const char *const text = std::getenv("BF_KEY_TAPS");
        return !text || std::strcmp(text, "0") != 0;
    }();
    return on;
}

bool bind_pressed(const bool (&keys)[256], const char *name, const std::string &own)
{
    const BindSource source = g_source.load(std::memory_order_relaxed);
    const std::string list = source ? source(name, own) : own;
    std::lock_guard lock(g_held_mutex);
    return any_pressed(keys, chords_of(list));
}

void clear_last_keys()
{
    g_buttons.store(0, std::memory_order_relaxed);
    g_axes.store(false, std::memory_order_relaxed);
    g_triggers.store(0, std::memory_order_relaxed);
    g_left.store(0, std::memory_order_relaxed);
    g_right.store(0, std::memory_order_relaxed);
}

std::uint32_t packed(std::int16_t x, std::int16_t y)
{
    return static_cast<std::uint16_t>(x) | static_cast<std::uint32_t>(static_cast<std::uint16_t>(y)) << 16;
}

std::int16_t half(std::uint32_t value, bool high)
{
    return static_cast<std::int16_t>(static_cast<std::uint16_t>(value >> (high ? 16 : 0)));
}

std::int16_t clamp16(std::int32_t value)
{
    return static_cast<std::int16_t>(std::clamp<std::int32_t>(value, -32768, 32767));
}

VirtualKey button_key(ui::MouseEvent::Button button)
{
    switch (button)
    {
    case ui::MouseEvent::Button::kLeft: return VirtualKey::kLButton;
    case ui::MouseEvent::Button::kRight: return VirtualKey::kRButton;
    case ui::MouseEvent::Button::kMiddle: return VirtualKey::kMButton;
    case ui::MouseEvent::Button::kX1: return VirtualKey::kXButton1;
    case ui::MouseEvent::Button::kX2: return VirtualKey::kXButton2;
    case ui::MouseEvent::Button::kNone: break;
    }
    return VirtualKey::kNone;
}

bool enabled()
{
    return REXCVAR_GET(mnk_mode);
}

} // namespace

void SetMouseLookActive(bool active)
{
    g_mouse_look.store(active, std::memory_order_relaxed);
}

bool IsMouseLookActive()
{
    return g_mouse_look.load(std::memory_order_relaxed);
}

std::uint16_t LastKeyButtons()
{
    return g_buttons.load(std::memory_order_relaxed);
}

bool LastKeyAxes()
{
    return g_axes.load(std::memory_order_relaxed);
}

std::uint8_t LastKeyTrigger(bool right)
{
    return static_cast<std::uint8_t>(g_triggers.load(std::memory_order_relaxed) >> (right ? 8 : 0));
}

std::int16_t LastKeyLeftStick(bool y)
{
    return half(g_left.load(std::memory_order_relaxed), y);
}

std::int16_t LastKeyRightStick(bool y)
{
    return half(g_right.load(std::memory_order_relaxed), y);
}

void SetPadFeed(bool feed)
{
    g_feed.store(feed, std::memory_order_relaxed);
}

bool PadFeed()
{
    return g_feed.load(std::memory_order_relaxed);
}

std::uint16_t HeldBindButtons()
{
    return g_held_buttons.load(std::memory_order_relaxed);
}

bool KeysHeld(std::string_view keys)
{
    if (keys.empty())
        return false;
    std::lock_guard lock(g_held_mutex);
    const std::vector<Chord> &chords = chords_of(keys);
    if (!any_pressed(g_held, chords))
        return false;
    for (const Chord &chord : chords)
        g_seen_presses[chord.key] = g_read_presses[chord.key];
    return true;
}

void SetTestKey(std::uint16_t virtual_key, bool down)
{
    if (virtual_key >= 256)
        return;
    std::lock_guard lock(g_test_mutex);
    if (g_test.held[virtual_key] == down)
        return;
    g_test.held[virtual_key] = down;
    g_test.count += down ? 1 : -1;
    if (!down)
        return;
    ++g_test.presses[virtual_key];
    g_test.last = g_test.pressed_at[virtual_key] = std::chrono::steady_clock::now();
}

void SetBindSource(BindSource source)
{
    g_source.store(source, std::memory_order_relaxed);
}

MnkInputDriver::~MnkInputDriver()
{
    detach();
}

void MnkInputDriver::OnWindowAvailable(ui::Window *window)
{
    if (!window)
        return;
    {
        std::lock_guard lock(mutex_);
        attached_ = window;
    }
    window->AddInputListener(this, window_z_order());
    window->AddListener(this);
}

void MnkInputDriver::detach()
{
    ui::Window *window = attached_;
    if (!window)
        return;
    window->app_context().CallInUIThreadSynchronous([this, window] {
        if (capture_queued_.load(std::memory_order_relaxed))
            window->app_context().ExecutePendingFunctionsFromUIThread();
        release_capture();
        {
            std::lock_guard lock(mutex_);
            attached_ = nullptr;
        }
        window->RemoveInputListener(this);
        window->RemoveListener(this);
    });
}

void MnkInputDriver::OnClosing(ui::UIEvent &)
{
    detach();
}

std::uint64_t MnkInputDriver::DeviceRevision()
{
    return enabled() ? 2 : 1;
}

void MnkInputDriver::EnumerateDevices(std::vector<DeviceInfo> &out)
{
    if (!enabled())
        return; // no device at all, so it takes no user
    DeviceInfo info;
    info.id = kDevice;
    info.name = "Keyboard and Mouse";
    info.synthetic = true;
    out.push_back(std::move(info));
}

X_RESULT MnkInputDriver::GetDeviceCapabilities(DeviceId id, std::uint32_t, X_INPUT_CAPABILITIES *out)
{
    if (!enabled() || id != kDevice)
        return X_ERROR_DEVICE_NOT_CONNECTED;
    if (out)
    {
        *out = {};
        out->type = XINPUT_DEVTYPE_GAMEPAD;
        out->sub_type = 1;
        out->gamepad.buttons = 0xFFFF;
        out->gamepad.left_trigger = out->gamepad.right_trigger = 0xFF;
        out->gamepad.thumb_lx = out->gamepad.thumb_ly = 0x7FFF;
        out->gamepad.thumb_rx = out->gamepad.thumb_ry = 0x7FFF;
        out->vibration.left_motor_speed = out->vibration.right_motor_speed = 0xFFFF;
    }
    return X_ERROR_SUCCESS;
}

X_RESULT MnkInputDriver::GetDeviceState(DeviceId id, X_INPUT_STATE *out)
{
    if (!enabled() || id != kDevice)
        return X_ERROR_DEVICE_NOT_CONNECTED;

    // Only with mouse look: else the keyboard alone would hide and lock the pointer.
    queue_capture(REXCVAR_GET(mnk_mouse) && IsMouseLookActive() && focused_ && is_active());

    const auto now = std::chrono::steady_clock::now();
    TestKeys scripted;
    {
        std::lock_guard lock(g_test_mutex);
        scripted = g_test;
    }
    if (!is_active() || (!focused_ && scripted.count == 0 && now - scripted.last >= kLongestTap))
    {
        clear_last_keys();
        g_held_buttons.store(0, std::memory_order_relaxed);
        {
            std::lock_guard lock(g_held_mutex);
            std::memset(g_held, 0, sizeof(g_held));
        }
        if (out)
        {
            *out = {};
            out->packet_number = packet_;
        }
        return X_ERROR_SUCCESS;
    }

    std::lock_guard lock(mutex_);
    bool keys[256];
    std::uint32_t presses[256];
    for (int i = 0; i < 256; ++i)
    {
        keys[i] = (focused_ && keys_[i]) || scripted.held[i];
        presses[i] = presses_[i] + scripted.presses[i];
    }
    if (taps_count())
    {
        std::lock_guard held(g_held_mutex);
        for (int i = 0; i < 256; ++i)
        {
            const auto age = now - std::max(focused_ ? pressed_at_[i] : scripted.pressed_at[i], scripted.pressed_at[i]);
            if (age < kShortestPress || (age < kLongestTap && presses[i] != g_seen_presses[i]))
                keys[i] = true;
        }
    }

#define BF_PRESSED(name) bind_pressed(keys, #name, REXCVAR_GET(name))
    std::uint16_t buttons = 0;
    if (BF_PRESSED(keybind_a))
        buttons |= X_INPUT_GAMEPAD_A;
    if (BF_PRESSED(keybind_b))
        buttons |= X_INPUT_GAMEPAD_B;
    if (BF_PRESSED(keybind_x))
        buttons |= X_INPUT_GAMEPAD_X;
    if (BF_PRESSED(keybind_y))
        buttons |= X_INPUT_GAMEPAD_Y;
    if (BF_PRESSED(keybind_left_shoulder))
        buttons |= X_INPUT_GAMEPAD_LEFT_SHOULDER;
    if (BF_PRESSED(keybind_right_shoulder))
        buttons |= X_INPUT_GAMEPAD_RIGHT_SHOULDER;
    if (BF_PRESSED(keybind_lstick_press))
        buttons |= X_INPUT_GAMEPAD_LEFT_THUMB;
    if (BF_PRESSED(keybind_rstick_press))
        buttons |= X_INPUT_GAMEPAD_RIGHT_THUMB;
    if (BF_PRESSED(keybind_back))
        buttons |= X_INPUT_GAMEPAD_BACK;
    if (BF_PRESSED(keybind_start))
        buttons |= X_INPUT_GAMEPAD_START;
    if (BF_PRESSED(keybind_guide))
        buttons |= X_INPUT_GAMEPAD_GUIDE;
    if (BF_PRESSED(keybind_dpad_up))
        buttons |= X_INPUT_GAMEPAD_DPAD_UP;
    if (BF_PRESSED(keybind_dpad_down))
        buttons |= X_INPUT_GAMEPAD_DPAD_DOWN;
    if (BF_PRESSED(keybind_dpad_left))
        buttons |= X_INPUT_GAMEPAD_DPAD_LEFT;
    if (BF_PRESSED(keybind_dpad_right))
        buttons |= X_INPUT_GAMEPAD_DPAD_RIGHT;
    const std::uint8_t lt = BF_PRESSED(keybind_left_trigger) ? 0xFF : 0;
    const std::uint8_t rt = BF_PRESSED(keybind_right_trigger) ? 0xFF : 0;
    std::int32_t lx = 0, ly = 0, rx = 0, ry = 0;
    if (BF_PRESSED(keybind_lstick_left))
        lx -= 32767;
    if (BF_PRESSED(keybind_lstick_right))
        lx += 32767;
    if (BF_PRESSED(keybind_lstick_up))
        ly += 32767;
    if (BF_PRESSED(keybind_lstick_down))
        ly -= 32767;
    if (BF_PRESSED(keybind_rstick_left))
        rx -= 32767;
    if (BF_PRESSED(keybind_rstick_right))
        rx += 32767;
    if (BF_PRESSED(keybind_rstick_up))
        ry += 32767;
    if (BF_PRESSED(keybind_rstick_down))
        ry -= 32767;
#undef BF_PRESSED

    g_held_buttons.store(buttons, std::memory_order_relaxed);
    {
        std::lock_guard held(g_held_mutex);
        std::memcpy(g_held, keys, sizeof(g_held));
        std::memcpy(g_read_presses, presses, sizeof(g_read_presses));
        if (out && PadFeed())
            std::memcpy(g_seen_presses, presses, sizeof(g_seen_presses));
    }
    if (!PadFeed())
    {
        // The game takes the keys itself (KeysHeld). The mouse's motion goes too, so that the feed's return does not
        // jump the camera.
        clear_last_keys();
        mouse_dx_ = mouse_dy_ = 0.0f;
        ++packet_;
        if (out)
        {
            *out = {};
            out->packet_number = packet_;
        }
        return X_ERROR_SUCCESS;
    }
    g_buttons.store(buttons, std::memory_order_relaxed);
    g_axes.store(lx || ly || rx || ry || lt || rt, std::memory_order_relaxed);
    g_triggers.store(lt | static_cast<std::uint32_t>(rt) << 8, std::memory_order_relaxed);
    g_left.store(packed(clamp16(lx), clamp16(ly)), std::memory_order_relaxed);

    if (REXCVAR_GET(mnk_mouse) && IsMouseLookActive())
    {
        const double speed = REXCVAR_GET(mnk_sensitivity);
        rx += static_cast<std::int32_t>(static_cast<double>(mouse_dx_) * speed * kMouseScale);
        ry += static_cast<std::int32_t>(static_cast<double>(-mouse_dy_) * speed * kMouseScale);
    }
    // Taken also with the mouse off, so that turning it on does not jump the camera.
    mouse_dx_ = mouse_dy_ = 0.0f;
    g_right.store(packed(clamp16(rx), clamp16(ry)), std::memory_order_relaxed);

    ++packet_;
    if (out)
    {
        out->packet_number = packet_;
        out->gamepad.buttons = buttons;
        out->gamepad.left_trigger = lt;
        out->gamepad.right_trigger = rt;
        out->gamepad.thumb_lx = clamp16(lx);
        out->gamepad.thumb_ly = clamp16(ly);
        out->gamepad.thumb_rx = clamp16(rx);
        out->gamepad.thumb_ry = clamp16(ry);
    }
    return X_ERROR_SUCCESS;
}

X_RESULT MnkInputDriver::SetDeviceVibration(DeviceId id, X_INPUT_VIBRATION *)
{
    return enabled() && id == kDevice ? X_ERROR_SUCCESS : X_ERROR_DEVICE_NOT_CONNECTED;
}

X_RESULT MnkInputDriver::GetDeviceKeystroke(DeviceId id, std::uint32_t, X_INPUT_KEYSTROKE *)
{
    // The old driver had a queue that nothing filled, so it never had a keystroke either.
    return enabled() && id == kDevice ? X_ERROR_EMPTY : X_ERROR_DEVICE_NOT_CONNECTED;
}

void MnkInputDriver::queue_capture(bool wanted)
{
    capture_wanted_.store(wanted, std::memory_order_relaxed);
    if (capture_queued_.exchange(true))
        return;
    ui::Window *window;
    {
        std::lock_guard lock(mutex_);
        window = attached_;
    }
    if (!window)
    {
        capture_queued_.store(false, std::memory_order_relaxed);
        return;
    }
    const bool queued = window->app_context().CallInUIThreadDeferred([this] {
        capture_queued_.store(false, std::memory_order_relaxed);
        apply_capture();
    });
    if (!queued)
        capture_queued_.store(false, std::memory_order_relaxed);
}

void MnkInputDriver::apply_capture()
{
    ui::Window *window = attached_;
    if (!window)
        return;
    const bool wanted = capture_wanted_.load(std::memory_order_relaxed);
    if (wanted == captured_)
        return;
    if (!wanted)
    {
        release_capture();
        return;
    }
    captured_ = true;
    cursor_before_ = window->GetCursorVisibility();
    window->SetCursorVisibility(ui::Window::CursorVisibility::kHidden);
    window->CaptureMouse();
    relative_ = window->SetRelativeMouseMode(true);
    if (!relative_)
        bf::reborn::log_line(bf::reborn::LogLevel::warn, "core",
                             "Pointer lock unavailable, mouse look falls back to recentering the cursor");
    std::lock_guard lock(mutex_);
    mouse_dx_ = mouse_dy_ = 0.0f; // no jump at the start
}

void MnkInputDriver::release_capture()
{
    ui::Window *window = attached_;
    if (!window || !captured_)
        return;
    captured_ = false;
    window->SetCursorVisibility(cursor_before_);
    window->SetRelativeMouseMode(false);
    relative_ = false;
    window->ReleaseMouse();
}

void MnkInputDriver::press(std::size_t key, bool down)
{
    std::lock_guard lock(mutex_);
    if (down && !keys_[key])
    {
        ++presses_[key];
        pressed_at_[key] = std::chrono::steady_clock::now();
    }
    keys_[key] = down;
}

void MnkInputDriver::OnKeyDown(ui::KeyEvent &event)
{
    if (!enabled() || !focused_ || index_of(event.virtual_key()) >= 256)
        return;
    press(index_of(event.virtual_key()), true);
}

void MnkInputDriver::OnKeyUp(ui::KeyEvent &event)
{
    if (!enabled() || index_of(event.virtual_key()) >= 256)
        return;
    press(index_of(event.virtual_key()), false);
}

void MnkInputDriver::OnMouseDown(ui::MouseEvent &event)
{
    if (!enabled() || !focused_)
        return;
    if (const VirtualKey key = button_key(event.button()); key != VirtualKey::kNone)
        press(index_of(key), true);
}

void MnkInputDriver::OnMouseUp(ui::MouseEvent &event)
{
    if (!enabled())
        return;
    if (const VirtualKey key = button_key(event.button()); key != VirtualKey::kNone)
        press(index_of(key), false);
}

void MnkInputDriver::OnMouseMove(ui::MouseEvent &event)
{
    if (!enabled() || !focused_)
        return;
    {
        std::lock_guard lock(mutex_);
        if (relative_)
        {
            mouse_dx_ += event.dx();
            mouse_dy_ += event.dy();
        }
        else
        {
            mouse_dx_ += static_cast<float>(event.x() - last_x_);
            mouse_dy_ += static_cast<float>(event.y() - last_y_);
        }
    }
    last_x_ = event.x();
    last_y_ = event.y();

    // Without a lock the pointer is brought back once it is well off the middle.
    ui::Window *window = attached_;
    if (!window || !captured_ || relative_)
        return;
    const auto width = static_cast<std::int32_t>(window->GetActualPhysicalWidth());
    const auto height = static_cast<std::int32_t>(window->GetActualPhysicalHeight());
    if (width <= 0 || height <= 0)
        return;
    if (std::abs(event.x() - width / 2) < width / 4 && std::abs(event.y() - height / 2) < height / 4)
        return;
    std::int32_t x = 0, y = 0;
    if (window->WarpMouseToCenter(x, y))
    {
        last_x_ = x;
        last_y_ = y;
    }
}

void MnkInputDriver::OnGotFocus(ui::UISetupEvent &)
{
    focused_ = true;
}

void MnkInputDriver::OnLostFocus(ui::UISetupEvent &)
{
    focused_ = false;
    capture_wanted_.store(false, std::memory_order_relaxed); // a call on the way must not take it back
    {
        std::lock_guard lock(mutex_);
        std::memset(keys_, 0, sizeof(keys_));
        std::fill(std::begin(pressed_at_), std::end(pressed_at_), std::chrono::steady_clock::time_point{});
        mouse_dx_ = mouse_dy_ = 0.0f;
    }
    release_capture();
}

} // namespace rex::input::mnk

namespace bf::reborn
{

int WheelNotches::add(std::int32_t step, std::chrono::steady_clock::time_point now)
{
    constexpr auto kNotch = static_cast<std::int32_t>(rex::ui::MouseEvent::kScrollPerDetent);
    if (now - last_ > std::chrono::milliseconds(300) || (step > 0) != (turned_ > 0))
        turned_ = 0;
    last_ = now;
    turned_ += std::clamp(step, -100 * kNotch, 100 * kNotch);
    const std::int32_t notches = turned_ / kNotch;
    turned_ %= kNotch;
    return notches > 0 ? 1 : notches < 0 ? -1 : 0;
}

} // namespace bf::reborn
