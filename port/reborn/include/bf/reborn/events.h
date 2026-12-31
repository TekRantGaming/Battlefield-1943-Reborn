// The window's events and who listens to them.
#pragma once

#include <cstdint>
#include <filesystem>
#include <utility>

#include "virtual_key.h"

namespace rex::ui
{

class Window;

class UIEvent
{
public:
    // SDK 0.12's kinds, for Reborn's listeners on the UI system (bf/reborn/ui_system.h). The window's own
    // listeners get kNone.
    enum class Type
    {
        kNone,
        kClosing, // the window closes, after the close was accepted
        kClose,   // the player asked to close it: the close button, Alt F4 or the system's quit
        kResize,
        kFocus,
        kMinimized,
        kRestored,
        kDpiChanged,
    };

    explicit UIEvent(Window *target = nullptr, Type type = Type::kNone) : target_(target), type_(type) {}
    virtual ~UIEvent() = default;
    Window *target() const { return target_; }
    Type GetType() const { return type_; }

private:
    Window *target_;
    Type type_;
};

class UISetupEvent : public UIEvent
{
public:
    explicit UISetupEvent(Window *target = nullptr, bool initial = false) : UIEvent(target), initial_(initial) {}
    bool is_initial_setup() const { return initial_; }

private:
    bool initial_;
};

class FileDropEvent : public UIEvent
{
public:
    FileDropEvent(Window *target, std::filesystem::path file) : UIEvent(target), file_(std::move(file)) {}
    const std::filesystem::path &filename() const { return file_; }

private:
    std::filesystem::path file_;
};

class KeyEvent : public UIEvent
{
public:
    // prev_state is true for a key that was down already (a repeat).
    KeyEvent(Window *target, VirtualKey key, int repeat_count, bool prev_state, bool shift, bool ctrl, bool alt,
             bool super)
        : UIEvent(target), key_(key), repeat_count_(repeat_count), prev_state_(prev_state), shift_(shift), ctrl_(ctrl),
          alt_(alt), super_(super)
    {
    }

    bool is_handled() const { return handled_; }
    void set_handled(bool value) { handled_ = value; }
    VirtualKey virtual_key() const { return key_; }
    int repeat_count() const { return repeat_count_; }
    bool prev_state() const { return prev_state_; }
    bool is_shift_pressed() const { return shift_; }
    bool is_ctrl_pressed() const { return ctrl_; }
    bool is_alt_pressed() const { return alt_; }
    bool is_super_pressed() const { return super_; }

private:
    VirtualKey key_;
    int repeat_count_;
    bool prev_state_;
    bool shift_;
    bool ctrl_;
    bool alt_;
    bool super_;
    bool handled_ = false;
};

class MouseEvent : public UIEvent
{
public:
    enum class Button
    {
        kNone,
        kLeft,
        kRight,
        kMiddle,
        kX1,
        kX2,
    };

    static constexpr std::uint32_t kScrollPerDetent = 120;

    // x and y are physical pixels. dx and dy are the motion, also while the pointer is locked.
    MouseEvent(Window *target, Button button, std::int32_t x, std::int32_t y, std::int32_t scroll_x = 0,
               std::int32_t scroll_y = 0, float dx = 0.0f, float dy = 0.0f)
        : UIEvent(target), button_(button), x_(x), y_(y), scroll_x_(scroll_x), scroll_y_(scroll_y), dx_(dx), dy_(dy)
    {
    }

    bool is_handled() const { return handled_; }
    void set_handled(bool value) { handled_ = value; }
    Button button() const { return button_; }
    std::int32_t x() const { return x_; }
    std::int32_t y() const { return y_; }
    std::int32_t scroll_x() const { return scroll_x_; }
    std::int32_t scroll_y() const { return scroll_y_; }
    float dx() const { return dx_; }
    float dy() const { return dy_; }

private:
    Button button_;
    std::int32_t x_;
    std::int32_t y_;
    std::int32_t scroll_x_;
    std::int32_t scroll_y_;
    float dx_;
    float dy_;
    bool handled_ = false;
};

class WindowListener
{
public:
    virtual ~WindowListener() = default;

    virtual void OnOpened(UISetupEvent &) {}
    virtual void OnClosing(UIEvent &) {}
    virtual bool OnCloseRequested(UIEvent &) { return true; } // false keeps the window open
    virtual void OnMinimized(UIEvent &) {}
    virtual void OnRestored(UIEvent &) {}
    virtual void OnDpiChanged(UISetupEvent &) {}
    virtual void OnResize(UISetupEvent &) {}
    virtual void OnGotFocus(UISetupEvent &) {}
    virtual void OnLostFocus(UISetupEvent &) {}
    virtual void OnFileDrop(FileDropEvent &) {}
};

class WindowInputListener
{
public:
    virtual ~WindowInputListener() = default;

    virtual void OnKeyDown(KeyEvent &) {}
    virtual void OnKeyUp(KeyEvent &) {}
    virtual void OnKeyChar(KeyEvent &) {}
    virtual void OnMouseDown(MouseEvent &) {}
    virtual void OnMouseMove(MouseEvent &) {}
    virtual void OnMouseUp(MouseEvent &) {}
    virtual void OnMouseWheel(MouseEvent &) {}
};

} // namespace rex::ui
