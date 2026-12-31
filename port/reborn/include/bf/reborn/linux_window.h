// What our renderer needs of the window on Linux, where a window is more than one handle. GetNativeWindowHandle
// (window_sdl.cpp) gives a pointer to this, as it gives the HWND on Windows.
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

struct SDL_Window;

namespace bf::reborn
{

struct LinuxWindow
{
    void *display = nullptr;  // Wayland: SDL's wl_display. X11: an xcb_connection_t that is the renderer's alone
    void *surface = nullptr;  // Wayland: the wl_surface. Null with X11
    std::uint32_t window = 0; // X11: the window's number. 0 with Wayland
    std::atomic<std::uint32_t> id{0}; // SDL's own number of it, 0 while it is closed
    // Its size now, the width in the upper half, 0 while nothing of it can be seen: whoever shows a picture asks, on any
    // thread. A window that nobody sees gets no picture, as on Windows, where a minimized one has no client area: with
    // Wayland the present would wait until somebody sees it.
    std::atomic<std::uint64_t> pixels{0};
};

// With X11 the window's surface has a size of its own, and the picture always has that one. What SDL gives can be an
// older one: under XWayland, on a desktop with a scale, it lost the last change when a full screen mode came
// (NativeXRenderer's D159: three starts of nine on a ROG Ally). The menus were then laid out for a window that is gone.
// Sizes are as in LinuxWindow::pixels.
class SurfaceSize
{
public:
    // Whoever shows a picture, at each: the size it asked for, and the one it got. True once for each pair that stays
    // like that for a while. The window's own news is on its way much sooner.
    bool other(std::uint64_t asked, std::uint64_t got, std::chrono::steady_clock::time_point now)
    {
        if (asked == got || asked != asked_ || got != got_)
        {
            asked_ = asked;
            got_ = got;
            since_ = now;
            told_ = false;
            return false;
        }
        return !told_ && now - since_ >= std::chrono::milliseconds(250) && (told_ = true);
    }

    // The window's thread: the size it goes by. `sdl` is what SDL gives now, and `event`, unless 0, the size in an event
    // that says it changed: SDL's own has the same one, and the one of surface_has that of the surface. That one holds
    // for as long as SDL stays with its old size.
    std::uint64_t now(std::uint64_t sdl, std::uint64_t event = 0)
    {
        if (event)
        {
            surface_ = event;
            old_ = event == sdl ? 0 : sdl;
        }
        else if (sdl != old_)
            old_ = 0;
        return old_ ? surface_ : sdl;
    }

private:
    std::uint64_t asked_ = 0, got_ = 0;
    std::chrono::steady_clock::time_point since_{};
    bool told_ = false;
    std::uint64_t surface_ = 0, old_ = 0;
};

// Tells the window that its surface has this size (SurfaceSize::other). Any thread.
void surface_has(const LinuxWindow &window, std::uint64_t pixels);

// The size that the window goes by at the renderer's start. With Wayland full screen comes with the desktop's answer, so
// SDL waits for that, a moment at most. With X11 the size is there as a rule, and no answer ever came on Plasma. But SDL
// still has the small window's size when the game starts right behind the window, as at a first start (gamescope,
// 26 Dec 2026: drawn at 1280 x 720 on a screen of 1920 x 1080). So with X11 it hears the news of the window until that
// has the size of the mode that was asked for, 0.1 s at most. SDL's own wait could take 5 s while a screen changes its
// mode. The window's thread.
std::uint64_t settled_size(SDL_Window *window);

} // namespace bf::reborn
