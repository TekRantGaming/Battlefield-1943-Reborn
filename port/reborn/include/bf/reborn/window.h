// A window: its state and who hears its events. window_sdl.h is the one on SDL3.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "app_context.h"
#include "events.h"

struct SDL_Window;

namespace rex::ui
{

class Window
{
public:
    enum class CursorVisibility
    {
        kVisible,
        kHidden,
    };

    static std::unique_ptr<Window> Create(WindowedAppContext &app_context, std::string_view title, std::uint32_t width,
                                          std::uint32_t height); // window_sdl.cpp

    Window(WindowedAppContext &app_context, std::string_view title, std::uint32_t width, std::uint32_t height)
        : app_context_(app_context), title_(title), width_(width), height_(height)
    {
    }
    virtual ~Window() = default;
    Window(const Window &) = delete;
    Window &operator=(const Window &) = delete;

    WindowedAppContext &app_context() const { return app_context_; }
    // The SDL window under it, null while closed or for a window not on SDL. Reborn 0.4.8.7 reads it
    // (compat/display_mode.cpp, game_menu.cpp's test mouse buttons).
    virtual SDL_Window *sdl_window() const { return nullptr; }

    bool Open();
    bool IsOpen() const { return open_; }

    void AddListener(WindowListener *listener);
    void RemoveListener(WindowListener *listener);
    // The higher layer hears first. In one layer, the later one first. A handled event goes no further.
    void AddInputListener(WindowInputListener *listener, std::size_t z_order);
    void RemoveInputListener(WindowInputListener *listener);

    const std::string &GetTitle() const { return title_; }
    void SetTitle(std::string_view title);
    bool IsFullscreen() const { return fullscreen_; }
    void SetFullscreen(bool on);

    std::uint32_t GetMediumDpi() const { return 96; }
    std::uint32_t GetDpi() const;
    std::uint32_t GetActualPhysicalWidth() const { return pixel_width_; }
    std::uint32_t GetActualPhysicalHeight() const { return pixel_height_; }

    bool IsTextInputActive() const { return text_input_; }
    void SetTextInputActive(bool on);
    CursorVisibility GetCursorVisibility() const { return cursor_; }
    void SetCursorVisibility(CursorVisibility value);
    // Counted: the mouse is free again when every capture has its release.
    void CaptureMouse();
    void ReleaseMouse();

    virtual void *GetNativeWindowHandle() const { return nullptr; }
    virtual bool SetRelativeMouseMode(bool) { return false; }
    virtual bool WarpMouseToCenter(std::int32_t &, std::int32_t &) { return false; }

protected:
    virtual bool open_impl() = 0;
    virtual void close_impl() = 0;
    virtual std::uint32_t latest_dpi() const { return GetMediumDpi(); }
    virtual void apply_title() {}
    virtual void apply_fullscreen() {}
    virtual void apply_text_input() {}
    virtual void apply_cursor() {}
    virtual void apply_capture(bool) {}
    virtual void apply_focus(bool) {} // the window has the keyboard, or has it no more

    std::uint32_t desired_width() const { return width_; }
    std::uint32_t desired_height() const { return height_; }

    // What the platform reports.
    void on_size(std::uint32_t width, std::uint32_t height);
    void on_focus(bool focused);
    void on_dpi();
    void on_minimized(bool minimized);
    void on_close_request();
    void on_key(KeyEvent &event, bool down);
    void on_char(KeyEvent &event);
    void on_mouse_down(MouseEvent &event);
    void on_mouse_up(MouseEvent &event);
    void on_mouse_move(MouseEvent &event);
    void on_mouse_wheel(MouseEvent &event);
    void on_file_drop(FileDropEvent &event);

private:
    struct InputEntry
    {
        std::size_t z_order;
        WindowInputListener *listener;
    };

    void close();
    template <typename Event, typename Method>
    void send(Event &event, Method method);
    template <typename Event, typename Method>
    void send_input(Event &event, Method method);

    WindowedAppContext &app_context_;
    std::string title_;
    std::uint32_t width_;
    std::uint32_t height_;
    std::uint32_t pixel_width_ = 0;
    std::uint32_t pixel_height_ = 0;
    bool open_ = false;
    bool fullscreen_ = false;
    bool focused_ = false;
    bool text_input_ = false;
    CursorVisibility cursor_ = CursorVisibility::kVisible;
    int captures_ = 0;
    std::vector<WindowListener *> listeners_;
    std::vector<InputEntry> input_listeners_; // in the order they hear an event
};

} // namespace rex::ui
