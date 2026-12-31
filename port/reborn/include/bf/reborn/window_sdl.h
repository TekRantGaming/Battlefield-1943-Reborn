// The window on SDL3, and its event loop.
#pragma once

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string_view>
#include <vector>

#include <SDL3/SDL.h>

#include "display_mode.h"
#include "waker.h"
#include "window.h"

#include "platform/screens/row.h"

namespace rex::ui
{

// A logical size (96 DPI) in physical pixels, rounded up as SDK 0.10 and 0.12 do: no zero size and no gap at the
// edge. This is SDK 0.12's formula, with the float scale taken to double and the same small subtraction, so a
// product that is exact is not rounded up. Here and not in window_sdl.cpp so the layer test checks it (T-0266).
inline int to_physical(std::uint32_t logical, float scale)
{
    return static_cast<int>(std::ceil(static_cast<double>(logical) * scale - 1e-6));
}

// Whether this run's window may cover the screen (borderless or a full screen mode). A test starts it hidden or in the
// background (window_start), and such a window stays a window whatever a setting or a press in the menu asks: the
// screen is someone else's meanwhile.
bool MayCoverScreen(std::string_view window_start);

// Of a display's listed full screen modes (physical pixels), the one of that size with the nearest refresh rate, the
// highest when none is asked for. -1: none of that size.
int ListedFullscreenMode(const std::vector<DisplayMode> &modes, int width, int height, float refresh_rate);

// Lays a window without a frame over that place of the desktop (DisplayInfo's x, y, width, height), by its place alone: no
// full screen of SDL's, so the place may be a part of a monitor or several of them. False with SDL's word in the log.
bool CoverPlace(SDL_Window *window, int x, int y, int width, int height);

class WindowSDL;

class SDLWindowedAppContext final : public WindowedAppContext
{
public:
    ~SDLWindowedAppContext() override;

    bool Initialize();
    // One pass of the loop (title_app.cpp): waits up to timeout_ms for an event or a call, then handles every event and
    // every call there is.
    void RunFrame(int timeout_ms);
    void add(SDL_WindowID id, WindowSDL *window);
    void remove(SDL_WindowID id);

protected:
    void wake_loop() override;

private:
    void process(const SDL_Event &event);
    void look_at_displays();
    WindowSDL *find(SDL_WindowID id) const;

    Uint32 wake_event_ = 0;
    std::unique_ptr<bf::reborn::Waker> waker_; // sends wake_event_, which can stand in Windows
    std::map<SDL_WindowID, WindowSDL *> windows_;
    // With no display SDL's wait spins, so the loop sleeps on this.
    std::mutex headless_mutex_;
    std::condition_variable headless_wake_;
    std::chrono::steady_clock::time_point displays_changed_{};
    std::size_t made_up_count_ = 0; // monitors of BF_DEV_SCREENS
    bool headless_ = false;
    bool woken_ = false;
};

class WindowSDL final : public Window
{
public:
    WindowSDL(WindowedAppContext &app_context, std::string_view title, std::uint32_t width, std::uint32_t height)
        : Window(app_context, title, width, height)
    {
    }
    ~WindowSDL() override;

    SDL_Window *sdl_window() const override { return window_; } // null while closed
    void *GetNativeWindowHandle() const override;
    bool SetRelativeMouseMode(bool on) override;
    bool WarpMouseToCenter(std::int32_t &x, std::int32_t &y) override;

    void handle(const SDL_Event &event); // called by the loop
    void go_to_display();                // the monitors that the settings name now
    void displays_changed();
    void cover_again();
    void follow_pointer();               // and this, once a pass: the arrow while a controller is used (pointer.h)

protected:
    bool open_impl() override;
    void close_impl() override;
    std::uint32_t latest_dpi() const override;
    void apply_title() override;
    void apply_fullscreen() override;
    void apply_text_input() override;
    void apply_cursor() override;
    void apply_focus(bool on) override;
    void apply_capture(bool on) override;
    void cover_screen(); // fullscreen on, unless a test's window (MayCoverScreen)

private:
    float density() const;
    SDL_Rect place_wanted(bf::screens::Spread &spread) const;
    void back_from_place();
    void centre_on(const DisplayInfo &display);
    void size_again();
    void size_is(int width, int height); // of the whole window, in pixels
    void tell_renderer(const SDL_Event *event = nullptr); // Linux: the size into linux_window.h's record

    SDL_Window *window_ = nullptr;
    SDL_WindowID id_ = 0;
    bool pointer_away_ = false; // as the cursor stands now
    bool placed_ = false;       // it covers a monitor by its place (CoverPlace)
    SDL_Rect before_{};         // the window's own place before that
    bf::screens::Spread spread_; // over a row of monitors, once the window has that size
    bool across_ = false;        // the same, in force
    int menu_x_ = 0, menu_y_ = 0; // where the menus begin in the window, in pixels
};

} // namespace rex::ui
