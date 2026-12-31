// The keyboard and mouse as a controller.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>

#include "input.h"
#include "window.h"

namespace rex::input::mnk
{

void SetMouseLookActive(bool active);
bool IsMouseLookActive();

// What the keys gave at the last read, so a menu can leave them out of the pad it reads.
std::uint16_t LastKeyButtons();
bool LastKeyAxes();
std::uint8_t LastKeyTrigger(bool right);
std::int16_t LastKeyLeftStick(bool y);
std::int16_t LastKeyRightStick(bool y); // the keys and the mouse

// Reborn's own use of the keys (its mnk_actions.cpp, since 0.4.8.9). With the feed off the keys and the mouse give the
// pad nothing: a state with nothing pressed, and all of the above 0. On at the start.
void SetPadFeed(bool feed);
bool PadFeed();
// The buttons whose binds the held keys press at the last read, given to the pad or not.
std::uint16_t HeldBindButtons();
// Whether any key of a bind's text ("W,Up", "Shift+F", "LMB") was held at the last read, by the binds' own rules. The
// wheel is never held.
//
// A press that was over before the game looked counts too, as held for 34 ms, a tick of the game at its slowest, and
// until it was asked for here or given to the pad, 120 ms at most: a tap on a touch pad, a click over a remote desktop
// or of an aid for the hands comes and goes in the same moment, and a slow PC makes few frames. BF_KEY_TAPS=0: such a
// press is lost, as in the original.
bool KeysHeld(std::string_view keys);

// Tests: a key held with or without focus.
void SetTestKey(std::uint16_t virtual_key, bool down);
// The keys of a keybind_* setting at each read, given its name and its own value.
using BindSource = std::string (*)(std::string_view name, const std::string &own);
void SetBindSource(BindSource source);

class MnkInputDriver final : public InputDriver, public ui::WindowInputListener, public ui::WindowListener
{
public:
    MnkInputDriver(ui::Window *window, std::size_t z_order) : InputDriver(window, z_order) {}
    ~MnkInputDriver() override;

    X_STATUS Setup() override { return X_STATUS_SUCCESS; }
    std::uint64_t DeviceRevision() override;
    void EnumerateDevices(std::vector<DeviceInfo> &out) override;
    X_RESULT GetDeviceState(DeviceId id, X_INPUT_STATE *out) override;
    X_RESULT GetDeviceCapabilities(DeviceId id, std::uint32_t flags, X_INPUT_CAPABILITIES *out) override;
    X_RESULT SetDeviceVibration(DeviceId id, X_INPUT_VIBRATION *vibration) override;
    X_RESULT GetDeviceKeystroke(DeviceId id, std::uint32_t flags, X_INPUT_KEYSTROKE *out) override;
    void OnWindowAvailable(ui::Window *window) override;

    void OnKeyDown(ui::KeyEvent &event) override;
    void OnKeyUp(ui::KeyEvent &event) override;
    void OnMouseDown(ui::MouseEvent &event) override;
    void OnMouseMove(ui::MouseEvent &event) override;
    void OnMouseUp(ui::MouseEvent &event) override;
    void OnClosing(ui::UIEvent &event) override;
    void OnGotFocus(ui::UISetupEvent &event) override;
    void OnLostFocus(ui::UISetupEvent &event) override;

private:
    void detach();
    void queue_capture(bool wanted);
    void apply_capture();
    void release_capture();

    void press(std::size_t key, bool down);

    std::mutex mutex_;
    ui::Window *attached_ = nullptr;
    bool keys_[256] = {};
    std::uint32_t presses_[256] = {};                            // how often each key was pressed
    std::chrono::steady_clock::time_point pressed_at_[256] = {}; // the last time, in this turn of the window
    std::atomic<bool> focused_{true}; // until a window says it has none
    float mouse_dx_ = 0.0f;
    float mouse_dy_ = 0.0f;
    std::int32_t last_x_ = 0;
    std::int32_t last_y_ = 0;
    std::uint32_t packet_ = 0;
    std::atomic<bool> capture_wanted_{false};
    std::atomic<bool> capture_queued_{false};
    bool captured_ = false;
    std::atomic<bool> relative_{false};
    ui::Window::CursorVisibility cursor_before_ = ui::Window::CursorVisibility::kVisible;
};

} // namespace rex::input::mnk

namespace bf::reborn
{

// A touch pad and a wheel without notches send a notch (ui::MouseEvent::kScrollPerDetent) in many small steps, and each
// step counted as a whole notch for the game. This adds the steps of one turn up: 1 when a notch upwards is full, -1
// downwards, else 0. A rest of 300 ms or a turn back begins anew. A step of one notch or more counts at once, and once.
class WheelNotches
{
public:
    int add(std::int32_t step, std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());

private:
    std::int32_t turned_ = 0;
    std::chrono::steady_clock::time_point last_{};
};

} // namespace bf::reborn
