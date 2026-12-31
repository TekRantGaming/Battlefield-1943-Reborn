// The window and the event loop on SDL3, and the monitors' modes.
#if defined(BF_REBORN_LAYER)

#define BF_REBORN_LOG_CATEGORY "ui" // SDK 0.12's

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <bf/reborn/display_mode.h>
#include <bf/reborn/linux_window.h>
#include <bf/reborn/log.h>
#include <bf/reborn/message_box.h>
#include <bf/reborn/pointer.h>
#include <bf/reborn/resting_menu.h>
#include <bf/reborn/scripted_run.h>
#include <bf/reborn/settings.h>
#include <bf/reborn/shortcut_keys.h>
#include <bf/reborn/split_screen.h>
#include <bf/reborn/window_sdl.h>

#include "platform/screens/row.h"
#include "platform/split/screen.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>
#include <utility>

REXCVAR_DEFINE_INT32(window_width, 0, "UI/Window", "Startup window width in logical pixels (0 = the app's)")
    .range(0, 8192)
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_INT32(window_height, 0, "UI/Window", "Startup window height in logical pixels (0 = the app's)")
    .range(0, 8192)
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(fullscreen, true, "UI/Window", "Start the window in fullscreen mode");
REXCVAR_DEFINE_BOOL(typing_aid_shortcuts, false, "UI/Window",
                    "Leave Windows' shortcuts for Sticky Keys, Filter Keys and Toggle Keys on while the game has the "
                    "keyboard: five taps on Shift, the sprint key, bring their question up over the game");
REXCVAR_DEFINE_INT32(monitor, 0, "UI/Window", "Monitor to display on (0 = default, 1 = the first, 2 = the second)")
    .range(0, 16)
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_BOOL(monitors_across, false, "UI/Window",
                    "One borderless picture across the monitors that stand beside each other, menus on the middle one");
REXCVAR_DEFINE_STRING(video_driver, "", "UI/Window", "SDL video driver, such as wayland or x11")
    .lifecycle(rex::cvar::Lifecycle::kRequiresRestart);
REXCVAR_DEFINE_STRING(window_start, "normal", "UI", "How the window first appears: normal, hidden or background");

REXCVAR_DECLARE(std::int32_t, video_mode_width);
REXCVAR_DECLARE(std::int32_t, video_mode_height);
REXCVAR_DECLARE(std::string, resolution);

namespace rex::ui
{
namespace
{

VirtualKey key_after(VirtualKey first, int by)
{
    return static_cast<VirtualKey>(static_cast<int>(first) + by);
}

VirtualKey translate(SDL_Scancode code)
{
    if (code >= SDL_SCANCODE_A && code <= SDL_SCANCODE_Z)
        return key_after(VirtualKey::kA, code - SDL_SCANCODE_A);
    if (code >= SDL_SCANCODE_1 && code <= SDL_SCANCODE_9)
        return key_after(VirtualKey::k1, code - SDL_SCANCODE_1);
    if (code >= SDL_SCANCODE_F1 && code <= SDL_SCANCODE_F12)
        return key_after(VirtualKey::kF1, code - SDL_SCANCODE_F1);
    if (code >= SDL_SCANCODE_F13 && code <= SDL_SCANCODE_F24)
        return key_after(VirtualKey::kF13, code - SDL_SCANCODE_F13);
    if (code >= SDL_SCANCODE_KP_1 && code <= SDL_SCANCODE_KP_9)
        return key_after(VirtualKey::kNumpad1, code - SDL_SCANCODE_KP_1);
    switch (code)
    {
    case SDL_SCANCODE_0: return VirtualKey::k0;
    case SDL_SCANCODE_KP_0: return VirtualKey::kNumpad0;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER: return VirtualKey::kReturn;
    case SDL_SCANCODE_ESCAPE: return VirtualKey::kEscape;
    case SDL_SCANCODE_BACKSPACE: return VirtualKey::kBack;
    case SDL_SCANCODE_TAB: return VirtualKey::kTab;
    case SDL_SCANCODE_SPACE: return VirtualKey::kSpace;
    case SDL_SCANCODE_LEFT: return VirtualKey::kLeft;
    case SDL_SCANCODE_UP: return VirtualKey::kUp;
    case SDL_SCANCODE_RIGHT: return VirtualKey::kRight;
    case SDL_SCANCODE_DOWN: return VirtualKey::kDown;
    case SDL_SCANCODE_PAGEUP: return VirtualKey::kPrior;
    case SDL_SCANCODE_PAGEDOWN: return VirtualKey::kNext;
    case SDL_SCANCODE_HOME: return VirtualKey::kHome;
    case SDL_SCANCODE_END: return VirtualKey::kEnd;
    case SDL_SCANCODE_INSERT: return VirtualKey::kInsert;
    case SDL_SCANCODE_DELETE: return VirtualKey::kDelete;
    case SDL_SCANCODE_LSHIFT:
    case SDL_SCANCODE_RSHIFT: return VirtualKey::kShift;
    case SDL_SCANCODE_LCTRL:
    case SDL_SCANCODE_RCTRL: return VirtualKey::kControl;
    case SDL_SCANCODE_LALT:
    case SDL_SCANCODE_RALT: return VirtualKey::kMenu;
    case SDL_SCANCODE_LGUI: return VirtualKey::kLWin;
    case SDL_SCANCODE_RGUI: return VirtualKey::kRWin;
    case SDL_SCANCODE_APPLICATION: return VirtualKey::kApps;
    case SDL_SCANCODE_CAPSLOCK: return VirtualKey::kCapital;
    case SDL_SCANCODE_PAUSE: return VirtualKey::kPause;
    case SDL_SCANCODE_PRINTSCREEN: return VirtualKey::kSnapshot;
    case SDL_SCANCODE_SCROLLLOCK: return VirtualKey::kScroll;
    case SDL_SCANCODE_NUMLOCKCLEAR: return VirtualKey::kNumLock;
    case SDL_SCANCODE_KP_MULTIPLY: return VirtualKey::kMultiply;
    case SDL_SCANCODE_KP_PLUS: return VirtualKey::kAdd;
    case SDL_SCANCODE_KP_MINUS: return VirtualKey::kSubtract;
    case SDL_SCANCODE_KP_PERIOD: return VirtualKey::kDecimal;
    case SDL_SCANCODE_KP_DIVIDE: return VirtualKey::kDivide;
    case SDL_SCANCODE_SEMICOLON: return VirtualKey::kOem1;
    case SDL_SCANCODE_EQUALS: return VirtualKey::kOemPlus;
    case SDL_SCANCODE_COMMA: return VirtualKey::kOemComma;
    case SDL_SCANCODE_MINUS: return VirtualKey::kOemMinus;
    case SDL_SCANCODE_PERIOD: return VirtualKey::kOemPeriod;
    case SDL_SCANCODE_SLASH: return VirtualKey::kOem2;
    case SDL_SCANCODE_GRAVE: return VirtualKey::kOem3;
    case SDL_SCANCODE_LEFTBRACKET: return VirtualKey::kOem4;
    case SDL_SCANCODE_BACKSLASH: return VirtualKey::kOem5;
    case SDL_SCANCODE_RIGHTBRACKET: return VirtualKey::kOem6;
    case SDL_SCANCODE_APOSTROPHE: return VirtualKey::kOem7;
    default: return VirtualKey::kNone;
    }
}

MouseEvent::Button translate_button(Uint8 button)
{
    switch (button)
    {
    case SDL_BUTTON_LEFT: return MouseEvent::Button::kLeft;
    case SDL_BUTTON_RIGHT: return MouseEvent::Button::kRight;
    case SDL_BUTTON_MIDDLE: return MouseEvent::Button::kMiddle;
    case SDL_BUTTON_X1: return MouseEvent::Button::kX1;
    case SDL_BUTTON_X2: return MouseEvent::Button::kX2;
    default: return MouseEvent::Button::kNone;
    }
}

// The next code point of UTF-8. 0 ends it.
std::uint32_t next_code_point(const char *&at)
{
    const auto lead = static_cast<unsigned char>(*at);
    if (!lead)
        return 0;
    ++at;
    const int more = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : lead >= 0xC0 ? 1 : 0;
    std::uint32_t value = more == 3 ? lead & 0x07u : more == 2 ? lead & 0x0Fu : more == 1 ? lead & 0x1Fu : lead;
    for (int i = 0; i < more && *at; ++i)
        value = value << 6 | (static_cast<unsigned char>(*at++) & 0x3Fu);
    return value;
}

// 720p, 1080p, 1440p, 4k or <width>x<height>.
bool preset_size(const std::string &text, std::int32_t &width, std::int32_t &height)
{
    struct Preset
    {
        const char *name;
        std::int32_t width;
        std::int32_t height;
    };
    for (const Preset &preset : {Preset{"720p", 1280, 720}, Preset{"1080p", 1920, 1080}, Preset{"1440p", 2560, 1440},
                                 Preset{"4k", 3840, 2160}})
    {
        if (text == preset.name)
        {
            width = preset.width;
            height = preset.height;
            return true;
        }
    }
    const std::size_t by = text.find('x');
    if (by == std::string::npos)
        return false;
    return cvar::ParseValue(std::string_view(text).substr(0, by), width) &&
           cvar::ParseValue(std::string_view(text).substr(by + 1), height) && width > 0 && height > 0;
}

std::uint32_t start_size(bool is_width, std::uint32_t wanted)
{
    const std::int32_t own = is_width ? REXCVAR_GET(window_width) : REXCVAR_GET(window_height);
    if (own > 0)
        return static_cast<std::uint32_t>(own);
    const char *mode = is_width ? "video_mode_width" : "video_mode_height";
    if (cvar::HasNonDefaultValue(mode))
    {
        const std::int32_t value = is_width ? REXCVAR_GET(video_mode_width) : REXCVAR_GET(video_mode_height);
        if (value > 0)
            return static_cast<std::uint32_t>(std::min(value, 8192));
    }
    std::int32_t width = 0, height = 0;
    if (preset_size(REXCVAR_GET(resolution), width, height))
        return static_cast<std::uint32_t>(std::min(is_width ? width : height, 8192));
    return wanted;
}

SDL_Window *sdl_of(const Window *window)
{
    const auto *sdl = dynamic_cast<const WindowSDL *>(window);
    return sdl ? sdl->sdl_window() : nullptr;
}

DisplayInfo display_under(SDL_Window *window); // the one that the window's middle, or its menus, are on; number 0: none

std::vector<DisplayInfo> made_up_displays()
{
#if defined(BF_DEV_TOOLS)
    static const char *const text = std::getenv("BF_DEV_SCREENS");
    static const auto begun = std::chrono::steady_clock::now();
    if (text && *text)
        return ParseMadeUpDisplays(text, std::chrono::duration<double>(std::chrono::steady_clock::now() - begun).count());
#endif
    return {};
}

SDL_DisplayID display_for(int monitor, SDL_Window *window)
{
    SDL_DisplayID display = 0;
    if (monitor <= 0 && window && bf::screens::spread())
        monitor = display_under(window).number;
    if (monitor > 0)
    {
        int count = 0;
        if (SDL_DisplayID *all = SDL_GetDisplays(&count))
        {
            if (monitor <= count)
                display = all[monitor - 1];
            SDL_free(all);
        }
    }
    if (!display && window)
        display = SDL_GetDisplayForWindow(window);
    return display ? display : SDL_GetPrimaryDisplay();
}

// SDL's sizes are points where the density is above 1.
DisplayMode in_pixels(const SDL_DisplayMode &mode)
{
    const float density = mode.pixel_density > 0.0f ? mode.pixel_density : 1.0f;
    return {static_cast<int>(std::lround(static_cast<float>(mode.w) * density)),
            static_cast<int>(std::lround(static_cast<float>(mode.h) * density)), mode.refresh_rate};
}

// The content scale of the display a new window opens on: the monitor setting's, else the primary one's.
float start_scale(int monitor)
{
    return DisplayOf(monitor, nullptr).scale;
}

#if !defined(_WIN32)
// The program's one window. Nothing takes it apart at the end, so a thread that still shows a picture may ask it.
bf::reborn::LinuxWindow g_native;
bf::reborn::SurfaceSize g_size;

std::uint64_t pixels(int width, int height)
{
    return width > 0 && height > 0 ? std::uint64_t(width) << 32 | std::uint32_t(height) : 0;
}

// The X server that SDL draws on: SDL opens $DISPLAY too. The connection is the renderer's alone, so SDL's loop holds up
// no present, and a present that fails on a window which is just gone is no error of Xlib's, which ends the program for
// one. It stays open until the program ends, as the renderer's device does.
void *renderer_connection()
{
    static void *const made = []() -> void * {
        void *const library = dlopen("libxcb.so.1", RTLD_NOW | RTLD_LOCAL);
        const auto connect =
            reinterpret_cast<void *(*)(const char *, int *)>(library ? dlsym(library, "xcb_connect") : nullptr);
        const auto fault =
            reinterpret_cast<int (*)(void *)>(library ? dlsym(library, "xcb_connection_has_error") : nullptr);
        void *const connection = connect && fault ? connect(nullptr, nullptr) : nullptr;
        if (connection && fault(connection) == 0)
            return connection;
        REXLOG_ERROR("The renderer gets no connection to the X server ({})",
                     library ? "it refuses one" : "libxcb.so.1 is missing");
        return nullptr;
    }();
    return made;
}

// What SDL made the window with. Its display stays null with a driver that shows nothing.
void look_up(SDL_Window *window, bf::reborn::LinuxWindow &out)
{
    const SDL_PropertiesID facts = SDL_GetWindowProperties(window);
    out.id = SDL_GetWindowID(window);
    out.surface = SDL_GetPointerProperty(facts, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
    out.window = static_cast<std::uint32_t>(SDL_GetNumberProperty(facts, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
    out.display = out.surface  ? SDL_GetPointerProperty(facts, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr)
                  : out.window ? renderer_connection()
                               : nullptr;
}
#endif

// The program ends by its own handlers, so SDL takes no signal. With no driver named SDL takes its own order: on Linux
// Wayland where the compositor paces the frames of a graphics card (fifo-v1), and X11 before it elsewhere.
bool start_video()
{
    const std::string driver = REXCVAR_GET(video_driver);
    if (!driver.empty())
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, driver.c_str());
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    return SDL_InitSubSystem(SDL_INIT_VIDEO);
}

} // namespace

std::vector<DisplayInfo> ParseMadeUpDisplays(std::string_view text, double seconds)
{
    // "list|20:list|40:list": the last one whose time has come.
    std::string_view now = text.substr(0, text.find('|'));
    for (std::size_t bar = text.find('|'); bar != std::string_view::npos; bar = text.find('|', bar + 1))
    {
        std::string_view later = text.substr(bar + 1);
        later = later.substr(0, later.find('|'));
        const std::size_t colon = later.find(':');
        double from = 0.0;
        if (colon == std::string_view::npos || !cvar::ParseValue(later.substr(0, colon), from))
            return {};
        if (seconds >= from)
            now = later.substr(colon + 1);
    }
    std::vector<DisplayInfo> out;
    while (!now.empty())
    {
        std::string_view one = now.substr(0, now.find(';'));
        now = one.size() == now.size() ? std::string_view{} : now.substr(one.size() + 1);
        if (one.empty())
            continue;
        DisplayInfo info;
        info.made_up = true;
        info.number = static_cast<int>(out.size()) + 1;
        info.name = "Made up " + std::to_string(info.number);
        info.desktop.refresh_rate = 60.0f;
        if (one.front() == '!')
        {
            info.primary = true;
            one.remove_prefix(1);
        }
        const auto after = [&one](char mark, float &value) {
            const std::size_t at = one.find(mark);
            if (at == std::string_view::npos)
                return true;
            const std::string_view word = one.substr(at + 1, one.find_first_of("@*", at + 1) - at - 1);
            double read = 0.0;
            if (!cvar::ParseValue(word, read) || read <= 0.0)
                return false;
            value = static_cast<float>(read);
            return true;
        };
        if (!after('@', info.desktop.refresh_rate) || !after('*', info.scale))
            return {};
        one = one.substr(0, one.find_first_of("@*"));
        for (int *const part : {&info.x, &info.y, &info.width, &info.height})
        {
            const std::string_view word = one.substr(0, one.find(','));
            std::int32_t value = 0;
            if (!cvar::ParseValue(word, value))
                return {};
            *part = value;
            one = word.size() == one.size() ? std::string_view{} : one.substr(word.size() + 1);
        }
        if (!one.empty() || info.width <= 0 || info.height <= 0)
            return {};
        info.desktop.width = info.width;
        info.desktop.height = info.height;
        out.push_back(std::move(info));
    }
    if (!out.empty() && std::none_of(out.begin(), out.end(), [](const DisplayInfo &info) { return info.primary; }))
        out.front().primary = true;
    return out;
}

bool MadeUpDisplays()
{
    return !made_up_displays().empty();
}

std::vector<DisplayInfo> GetDisplays()
{
    std::vector<DisplayInfo> out = made_up_displays();
    if (!out.empty())
        return out;
    int count = 0;
    SDL_DisplayID *all = SDL_GetDisplays(&count);
    if (!all)
        return out;
    const SDL_DisplayID primary = SDL_GetPrimaryDisplay();
    for (int i = 0; i < count; ++i)
    {
        DisplayInfo info;
        info.number = i + 1;
        if (const char *name = SDL_GetDisplayName(all[i]))
            info.name = name;
        if (const SDL_DisplayMode *mode = SDL_GetDesktopDisplayMode(all[i]))
            info.desktop = in_pixels(*mode);
        if (SDL_Rect place{}; SDL_GetDisplayBounds(all[i], &place))
        {
            info.x = place.x;
            info.y = place.y;
            info.width = place.w;
            info.height = place.h;
        }
        if (const float scale = SDL_GetDisplayContentScale(all[i]); scale > 0.0f)
            info.scale = scale;
        info.primary = all[i] == primary;
        out.push_back(std::move(info));
    }
    SDL_free(all);
    return out;
}

DisplayInfo DisplayOf(int monitor, const Window *window)
{
    const std::vector<DisplayInfo> all = GetDisplays();
    if (all.empty())
        return {};
    if (monitor > 0 && monitor <= static_cast<int>(all.size()))
        return all[static_cast<std::size_t>(monitor) - 1];
    if (SDL_Window *const sdl = sdl_of(window))
        if (const DisplayInfo under = display_under(sdl); under.number)
            return under;
    const auto primary = std::find_if(all.begin(), all.end(), [](const DisplayInfo &info) { return info.primary; });
    return primary == all.end() ? all.front() : *primary;
}

namespace
{

DisplayInfo display_under(SDL_Window *window)
{
    int x = 0, y = 0, width = 0, height = 0;
    if (!SDL_GetWindowPosition(window, &x, &y) || !SDL_GetWindowSize(window, &width, &height))
        return {};
    // Over a row of monitors the one with the menus counts.
    const bf::screens::Spread spread = bf::screens::spread();
    int middle_x = spread ? spread.menu_x + spread.menu_width / 2 : width / 2, middle_y = height / 2;
    bf::reborn::split_screen::main_monitor({x, y, width, height}, middle_x, middle_y);
    x += middle_x;
    y += middle_y;
    for (const DisplayInfo &info : GetDisplays())
    {
        if (x >= info.x && x < info.x + info.width && y >= info.y && y < info.y + info.height)
            return info;
    }
    return {};
}

} // namespace

bf::screens::Row RowOfDisplays(int monitor)
{
    bf::screens::Row row;
#if !defined(_WIN32)
    // A program places no window there, and a window as wide as several monitors is made as small as one.
    if (const char *const driver = SDL_GetCurrentVideoDriver(); driver && std::strcmp(driver, "wayland") == 0)
    {
        row.why = bf::screens::Row::Why::kSystem;
        return row;
    }
#endif
    const std::vector<DisplayInfo> all = GetDisplays();
    std::vector<bf::screens::Screen> places;
    for (const DisplayInfo &info : all)
        places.push_back({info.x, info.y, info.width, info.height});
    // Without a wish the primary one, not where the window happens to be: the row must not depend on that.
    return bf::screens::row_of(places, DisplayOf(monitor, nullptr).number - 1);
}

void ShowOn(Window *window, int monitor, bool across)
{
    REXCVAR_SET(monitor, monitor);
    REXCVAR_SET(monitors_across, across);
    if (auto *const sdl = dynamic_cast<WindowSDL *>(window); sdl && sdl->sdl_window())
        sdl->go_to_display();
}

bool CoverPlace(SDL_Window *window, int x, int y, int width, int height)
{
    const bool done = SDL_SetWindowFullscreen(window, false) && SDL_SetWindowBordered(window, false) &&
                      SDL_SetWindowPosition(window, x, y) && SDL_SetWindowSize(window, width, height);
    if (!done)
        REXLOG_WARN("The window does not go to {},{} with {}x{}: {}", x, y, width, height, SDL_GetError());
    return done;
}

bool MayCoverScreen(std::string_view window_start)
{
    return window_start != "hidden" && window_start != "background";
}

int ListedFullscreenMode(const std::vector<DisplayMode> &modes, int width, int height, float refresh_rate)
{
    int found = -1;
    float nearest = 0.0f;
    for (int i = 0; i < static_cast<int>(modes.size()); ++i)
    {
        const DisplayMode &here = modes[static_cast<std::size_t>(i)];
        if (here.width != width || here.height != height)
            continue;
        const float off = refresh_rate > 0.0f ? std::fabs(here.refresh_rate - refresh_rate) : -here.refresh_rate;
        if (found < 0 || off < nearest)
        {
            found = i;
            nearest = off;
        }
    }
    return found;
}

std::unique_ptr<Window> Window::Create(WindowedAppContext &app_context, std::string_view title, std::uint32_t width,
                                       std::uint32_t height)
{
    return std::make_unique<WindowSDL>(app_context, title, start_size(true, width), start_size(false, height));
}

WindowSDL::~WindowSDL()
{
    close_impl();
}

bool WindowSDL::open_impl()
{
    auto &app = static_cast<SDLWindowedAppContext &>(app_context());
    // SDL takes physical pixels on Windows and X11. The scale is the display's own, not rounded to a DPI first.
    const float scale = start_scale(REXCVAR_GET(monitor));
    window_ = SDL_CreateWindow(GetTitle().c_str(), to_physical(desired_width(), scale),
                               to_physical(desired_height(), scale),
                               SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN);
    if (!window_)
    {
        REXLOG_ERROR("SDL_CreateWindow failed: {}", SDL_GetError());
        return false;
    }
    id_ = SDL_GetWindowID(window_);
    app.add(id_, this);
#if !defined(_WIN32)
    look_up(window_, g_native);
#endif

    // Onto its monitor before fullscreen, which SDL resolves against where the window is.
    if (const int wanted = REXCVAR_GET(monitor); wanted > 0 || MadeUpDisplays())
    {
        const DisplayInfo place = DisplayOf(wanted, nullptr);
        if (wanted > 0 && place.number != wanted)
            REXLOG_WARN("monitor cvar is {} but only {} display(s) present; using default", wanted, GetDisplays().size());
        int width = 0, height = 0;
        SDL_GetWindowSize(window_, &width, &height);
        SDL_SetWindowPosition(window_, place.x + (place.width - width) / 2, place.y + (place.height - height) / 2);
    }
    if (IsFullscreen())
        cover_screen(); // borderless at the desktop's size without a chosen mode
    apply_text_input();
    apply_cursor();

    const std::string start = REXCVAR_GET(window_start);
    if (start == "hidden")
    {
        REXLOG_INFO("Window kept hidden (window_start)");
    }
    else if (start == "background")
    {
        // Behind everything before it shows and again after, and never activated.
        SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
#if defined(_WIN32)
        const auto handle = static_cast<HWND>(GetNativeWindowHandle());
        constexpr UINT kBehind = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
        if (handle)
            SetWindowPos(handle, HWND_BOTTOM, 0, 0, 0, 0, kBehind);
#endif
        SDL_ShowWindow(window_);
#if defined(_WIN32)
        if (handle)
            SetWindowPos(handle, HWND_BOTTOM, 0, 0, 0, 0, kBehind);
#endif
    }
    else
    {
        SDL_ShowWindow(window_);
    }

    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(window_, &width, &height);
    tell_renderer();
    size_is(width, height);
    if (SDL_GetWindowFlags(window_) & SDL_WINDOW_INPUT_FOCUS)
        on_focus(true);
    return true;
}

void WindowSDL::close_impl()
{
    if (!window_)
        return;
    static_cast<SDLWindowedAppContext &>(app_context()).remove(id_);
#if !defined(_WIN32)
    g_native.pixels = 0;
    g_native.id = 0;
    g_native.display = nullptr;
#endif
    SDL_DestroyWindow(window_);
    window_ = nullptr;
    id_ = 0;
}

void WindowSDL::tell_renderer([[maybe_unused]] const SDL_Event *event)
{
#if !defined(_WIN32)
    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(window_, &width, &height);
    const bool changed = event && event->type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED;
    const std::uint64_t now =
        g_size.now(pixels(width, height), changed ? pixels(event->window.data1, event->window.data2) : 0);
    const bool seen =
        !(SDL_GetWindowFlags(window_) & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED));
    g_native.pixels = seen ? now : 0;
#endif
}

void *WindowSDL::GetNativeWindowHandle() const
{
#if defined(_WIN32)
    if (window_)
        return SDL_GetPointerProperty(SDL_GetWindowProperties(window_), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
    return nullptr;
#else
    return g_native.display ? &g_native : nullptr;
#endif
}

bool WindowSDL::SetRelativeMouseMode(bool on)
{
    if (!window_)
        return false;
    if (bf::reborn::split_screen::hold_mouse(on))
        return on;
    if (!SDL_SetWindowRelativeMouseMode(window_, on))
    {
        REXLOG_WARN("SDL_SetWindowRelativeMouseMode({}) failed: {}", on, SDL_GetError());
        return false;
    }
    return on;
}

bool WindowSDL::WarpMouseToCenter(std::int32_t &x, std::int32_t &y)
{
    if (!window_)
        return false;
    if (!bf::reborn::split_screen::keys_mine() || bf::reborn::split_screen::second())
        return false;
    int width = 0, height = 0;
    SDL_GetWindowSize(window_, &width, &height);
    if (bf::reborn::split_screen::first()) // its part of the window
    {
        width = static_cast<int>(static_cast<float>(GetActualPhysicalWidth()) / density());
        height = static_cast<int>(static_cast<float>(GetActualPhysicalHeight()) / density());
    }
    if (width <= 0 || height <= 0)
        return false;
    const float middle_x = across_ ? (static_cast<float>(menu_x_) + static_cast<float>(GetActualPhysicalWidth()) * 0.5f) / density()
                                   : static_cast<float>(menu_x_) / density() + static_cast<float>(width) * 0.5f;
    const float middle_y = static_cast<float>(menu_y_) / density() + static_cast<float>(height) * 0.5f;
    SDL_WarpMouseInWindow(window_, middle_x, middle_y);
    // A compositor may drop the warp, and SDL says nothing then.
    float now_x = 0.0f, now_y = 0.0f;
    SDL_GetMouseState(&now_x, &now_y);
    if (std::fabs(now_x - middle_x) > 1.0f || std::fabs(now_y - middle_y) > 1.0f)
        return false;
    x = static_cast<std::int32_t>(middle_x * density()) - menu_x_;
    y = static_cast<std::int32_t>(middle_y * density()) - menu_y_;
    return true;
}

float WindowSDL::density() const
{
    const float value = window_ ? SDL_GetWindowPixelDensity(window_) : 1.0f;
    return value > 0.0f ? value : 1.0f;
}

std::uint32_t WindowSDL::latest_dpi() const
{
    const float scale = !window_    ? SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay())
                        : across_   ? DisplayOf(0, this).scale
                                    : SDL_GetWindowDisplayScale(window_);
    if (scale <= 0.0f)
        return GetMediumDpi();
    return static_cast<std::uint32_t>(scale * static_cast<float>(GetMediumDpi()) + 0.5f);
}

void WindowSDL::apply_title()
{
    if (window_)
        SDL_SetWindowTitle(window_, GetTitle().c_str());
}

// Where a borderless window has to lie by its place: over the row of monitors, or over a made up one. Without a width:
// nowhere, SDL's full screen does it.
SDL_Rect WindowSDL::place_wanted(bf::screens::Spread &spread) const
{
    spread = {};
    if (SDL_Rect place; bf::reborn::split_screen::cover(place)) // a monitor for each player
        return place;
    if (REXCVAR_GET(monitors_across) && bf::split::role() == bf::split::Role::kAlone && !SDL_GetWindowFullscreenMode(window_))
    {
        if (const bf::screens::Row row = RowOfDisplays(REXCVAR_GET(monitor)); row.why == bf::screens::Row::Why::kFits)
        {
            spread = row.spread;
            return {row.window.x, row.window.y, row.window.width, row.window.height};
        }
    }
    if (!MadeUpDisplays())
        return {};
    const DisplayInfo place = DisplayOf(REXCVAR_GET(monitor), this);
    return {place.x, place.y, place.width, place.height};
}

void WindowSDL::cover_screen()
{
    if (!MadeUpDisplays() && !MayCoverScreen(REXCVAR_GET(window_start)))
    {
        REXLOG_INFO("Window kept in its window: this run started it {}, so no full screen", REXCVAR_GET(window_start));
        return;
    }
    bf::screens::Spread spread;
    const SDL_Rect place = place_wanted(spread);
    const bool full = (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0;
    if (place.w > 0)
    {
        if (full)
        {
            SDL_SetWindowFullscreen(window_, false);
            SDL_SyncWindow(window_);
        }
        if (!placed_)
        {
            SDL_GetWindowPosition(window_, &before_.x, &before_.y);
            SDL_GetWindowSize(window_, &before_.w, &before_.h);
        }
        spread_ = spread;
        placed_ = CoverPlace(window_, place.x, place.y, place.w, place.h) || placed_;
        if (spread)
            REXLOG_INFO("Window: across the monitors, {}x{} at {},{}, the menus {} wide from {} on, the picture {} wide", place.w,
                        place.h, place.x, place.y, spread.menu_width, spread.menu_x, spread.picture_width);
    }
    else
    {
        spread_ = {};
        back_from_place();
        // SDL's full screen goes to the monitor that the window is on.
        const DisplayInfo to = DisplayOf(REXCVAR_GET(monitor), this);
        if (REXCVAR_GET(monitor) > 0 && to.number && to.number != display_under(window_).number)
        {
            if (full)
            {
                SDL_SetWindowFullscreen(window_, false);
                SDL_SyncWindow(window_);
            }
            centre_on(to);
        }
        SDL_SetWindowFullscreen(window_, true);
    }
    size_again();
}

void WindowSDL::back_from_place()
{
    if (!std::exchange(placed_, false))
        return;
    SDL_SetWindowBordered(window_, true);
    SDL_SetWindowSize(window_, before_.w, before_.h);
    SDL_SetWindowPosition(window_, before_.x, before_.y);
}

void WindowSDL::centre_on(const DisplayInfo &display)
{
    int width = 0, height = 0;
    SDL_GetWindowSize(window_, &width, &height);
    SDL_SetWindowPosition(window_, display.x + (display.width - width) / 2, display.y + std::max(0, (display.height - height) / 2));
}

void WindowSDL::size_again()
{
    int width = 0, height = 0;
    if (SDL_GetWindowSizeInPixels(window_, &width, &height) && width > 0 && height > 0)
        size_is(width, height);
}

void WindowSDL::go_to_display()
{
    bf::screens::shape_again();
    if (IsFullscreen())
        return cover_screen();
    const DisplayInfo to = DisplayOf(REXCVAR_GET(monitor), this);
    if (REXCVAR_GET(monitor) > 0 && to.number && to.number != display_under(window_).number)
        centre_on(to);
}

// A split screen's match has begun or ended, or its players have other monitors.
void WindowSDL::cover_again()
{
    if (!window_)
        return;
    if (SDL_Rect place; bf::reborn::split_screen::cover(place))
        return cover_screen();
    apply_fullscreen();
}

// A monitor came, went or changed. The window goes where the settings say, if it is not there: SDL has put it somewhere already.
void WindowSDL::displays_changed()
{
    bf::reborn::split_screen::monitors_changed();
    if (!window_ || (!MadeUpDisplays() && !MayCoverScreen(REXCVAR_GET(window_start))))
        return;
    const std::vector<DisplayInfo> all = GetDisplays();
    if (all.empty())
        return; // the last one went. It may come back
    for (const DisplayInfo &info : all)
        REXLOG_INFO("Monitors now: {} '{}' {}x{} at {},{}, {} Hz, scale {}{}", info.number, info.name, info.width, info.height, info.x,
                    info.y, info.desktop.refresh_rate, info.scale, info.primary ? ", the primary one" : "");
    if (SDL_Rect place; bf::reborn::split_screen::cover(place))
        return; // the next pass brings it to the monitors that are left
    if (!IsFullscreen())
    {
        if (!display_under(window_).number)
            centre_on(DisplayOf(REXCVAR_GET(monitor), nullptr));
        return;
    }
    bf::screens::Spread spread;
    SDL_Rect place = place_wanted(spread), now{};
    if (!place.w)
    {
        const DisplayInfo to = DisplayOf(REXCVAR_GET(monitor), this);
        place = {to.x, to.y, to.width, to.height};
    }
    SDL_GetWindowPosition(window_, &now.x, &now.y);
    SDL_GetWindowSize(window_, &now.w, &now.h);
    if (now.x == place.x && now.y == place.y && now.w == place.w && now.h == place.h && spread == spread_)
        return;
    REXLOG_INFO("Window: the monitors changed, from {}x{} at {},{} to {}x{} at {},{}", now.w, now.h, now.x, now.y, place.w, place.h,
                place.x, place.y);
    go_to_display();
}

void WindowSDL::apply_fullscreen()
{
    if (!window_)
        return;
    if (IsFullscreen())
        return cover_screen();
    SDL_SetWindowFullscreen(window_, false);
    spread_ = {};
    back_from_place();
    size_again();
}

void WindowSDL::apply_text_input()
{
    if (!window_ || bf::reborn::split_screen::take_text(IsTextInputActive()))
        return;
    if (IsTextInputActive())
        SDL_StartTextInput(window_);
    else
        SDL_StopTextInput(window_);
}

void WindowSDL::apply_cursor()
{
    pointer_away_ = bf::reborn::pointer::away();
    const bool hidden = GetCursorVisibility() == CursorVisibility::kHidden || pointer_away_;
    if (bf::reborn::split_screen::show_cursor(!hidden))
        return;
    if (hidden)
        SDL_HideCursor();
    else
        SDL_ShowCursor();
}

void WindowSDL::follow_pointer()
{
    if (window_ && pointer_away_ != bf::reborn::pointer::away())
    {
        apply_cursor();
        REXLOG_INFO("Window: the mouse's arrow {}", pointer_away_ ? "is away, a controller is used" : "is back");
    }
}

void WindowSDL::apply_capture(bool on)
{
    SDL_CaptureMouse(on);
}

void WindowSDL::apply_focus(bool on)
{
    // A test's window, and a test of the game (Reborn's tools/run_game.ps1), leave the settings of the PC alone.
    static const bool scripted = bf::reborn::scripted_run();
    if (scripted || !MayCoverScreen(REXCVAR_GET(window_start)))
        return;
    bf::reborn::ShortcutKeys &keys = bf::reborn::shortcut_keys();
    if (on && !REXCVAR_GET(typing_aid_shortcuts))
        return keys.rest();
    if (on)
        keys.take_over();
    keys.back();
}

namespace
{

// Whether somebody is at the PC. A mouse that lies still sends a way of nothing now and then.
bool by_a_hand(const SDL_Event &event)
{
    switch (event.type)
    {
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_RESTORED:
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_WHEEL:
    case SDL_EVENT_DROP_FILE: return true;
    case SDL_EVENT_MOUSE_MOTION: return event.motion.xrel != 0 || event.motion.yrel != 0;
    default: return false;
    }
}

} // namespace

// In a split screen the game goes by its own part of the window, and over several monitors by the one with the menus: the
// picture alone knows of the others (port/app).
void WindowSDL::size_is(int width, int height)
{
    const bool alone = bf::split::role() == bf::split::Role::kAlone;
    across_ = alone && spread_ && spread_.width == width && spread_.height == height;
    bf::screens::set_spread(across_ ? spread_ : bf::screens::Spread{});
    menu_x_ = across_ ? spread_.menu_x : 0, menu_y_ = 0;
    if (across_)
        return on_size(static_cast<std::uint32_t>(spread_.menu_width), static_cast<std::uint32_t>(height));
    const bf::split::Part own =
        bf::split::own_part(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
    const bool begins = bf::split::role() == bf::split::Role::kFirst;
    menu_x_ = begins ? own.x : 0, menu_y_ = begins ? own.y : 0;
    on_size(own.width, own.height);
}

void WindowSDL::handle(const SDL_Event &event)
{
    if (bf::reborn::split_screen::take(event, window_))
        return;
    if (by_a_hand(event))
        bf::reborn::resting_menu::touched();
    if (event.type == SDL_EVENT_MOUSE_MOTION)
        bf::reborn::pointer::mouse_moved(event.motion.xrel, event.motion.yrel);
    else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_WHEEL)
        bf::reborn::pointer::mouse_used();
    if (event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST)
        tell_renderer(&event);
    switch (event.type)
    {
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        size_is(event.window.data1, event.window.data2);
        return;
    case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED: on_dpi(); return;
    case SDL_EVENT_WINDOW_FOCUS_GAINED: on_focus(true); return;
    case SDL_EVENT_WINDOW_FOCUS_LOST: on_focus(false); return;
    case SDL_EVENT_WINDOW_MINIMIZED: on_minimized(true); return;
    case SDL_EVENT_WINDOW_RESTORED: on_minimized(false); return;
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED: on_close_request(); return;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
    {
        const VirtualKey key = translate(event.key.scancode);
        if (key == VirtualKey::kNone)
            return;
        const SDL_Keymod held = event.key.mod;
        KeyEvent out(this, key, 1, event.key.repeat, (held & SDL_KMOD_SHIFT) != 0, (held & SDL_KMOD_CTRL) != 0,
                     (held & SDL_KMOD_ALT) != 0, (held & SDL_KMOD_GUI) != 0);
        on_key(out, event.type == SDL_EVENT_KEY_DOWN);
        return;
    }
    case SDL_EVENT_TEXT_INPUT:
    {
        // One event for each code point, with it in the key's place, as WM_CHAR.
        const char *at = event.text.text;
        if (!at)
            return;
        while (const std::uint32_t point = next_code_point(at))
        {
            // An emoji has no 16 bit place: cut to one it would be another letter. The original drops it too.
            if (point > 0xFFFF)
                continue;
            KeyEvent out(this, static_cast<VirtualKey>(point), 1, false, false, false, false, false);
            on_char(out);
        }
        return;
    }
    case SDL_EVENT_MOUSE_MOTION:
    {
        const float scale = density();
        MouseEvent out(this, MouseEvent::Button::kNone, static_cast<std::int32_t>(event.motion.x * scale) - menu_x_,
                       static_cast<std::int32_t>(event.motion.y * scale) - menu_y_, 0, 0, event.motion.xrel * scale,
                       event.motion.yrel * scale);
        on_mouse_move(out);
        return;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    {
        const float scale = density();
        MouseEvent out(this, translate_button(event.button.button),
                       static_cast<std::int32_t>(event.button.x * scale) - menu_x_,
                       static_cast<std::int32_t>(event.button.y * scale) - menu_y_);
        if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)
            on_mouse_down(out);
        else
            on_mouse_up(out);
        return;
    }
    case SDL_EVENT_MOUSE_WHEEL:
    {
        const float scale = density();
        const auto detent = static_cast<float>(MouseEvent::kScrollPerDetent);
        MouseEvent out(this, MouseEvent::Button::kNone, static_cast<std::int32_t>(event.wheel.mouse_x * scale) - menu_x_,
                       static_cast<std::int32_t>(event.wheel.mouse_y * scale) - menu_y_,
                       static_cast<std::int32_t>(event.wheel.x * detent),
                       static_cast<std::int32_t>(event.wheel.y * detent));
        on_mouse_wheel(out);
        return;
    }
    case SDL_EVENT_DROP_FILE:
    {
        if (!event.drop.data)
            return;
        FileDropEvent out(this, std::filesystem::path(event.drop.data));
        on_file_drop(out);
        return;
    }
    default: return;
    }
}

SDLWindowedAppContext::~SDLWindowedAppContext()
{
    finish_calls();
    // A wake that stands in Windows is in SDL too: SDL then stays as it is, and the program ends with both.
    if (waker_ && !waker_->end(std::chrono::seconds(1)))
        REXLOG_WARN("A message to the window still stands in the system at the window's end");
    else if (SDL_WasInit(SDL_INIT_VIDEO))
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

namespace
{

// BF_DEV_HELD_WAKE=<ms>[/<ms>] (tests): the message that wakes the window's thread stands so long, once in each so many
// ms (2000 when it says none), as Windows held it (waker.h).
void as_a_held_message()
{
    struct Held
    {
        int ms = 0, every = 2000;
    };
    static const Held held = [] {
        Held out;
        if (const char *const text = std::getenv("BF_DEV_HELD_WAKE"))
        {
            out.ms = std::atoi(text);
            if (const char *const slash = std::strchr(text, '/'))
                out.every = std::atoi(slash + 1);
        }
        return out;
    }();
    static std::atomic<std::int64_t> next{0};
    if (held.ms <= 0)
        return;
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now().time_since_epoch()).count();
    if (auto due = next.load(); now >= due && next.compare_exchange_strong(due, now + held.every))
        std::this_thread::sleep_for(std::chrono::milliseconds(held.ms));
}

} // namespace

bool SDLWindowedAppContext::Initialize()
{
    if (!start_video())
    {
        REXLOG_ERROR("SDL_InitSubSystem(SDL_INIT_VIDEO) failed: {}", SDL_GetError());
        return false;
    }
    const char *used = SDL_GetCurrentVideoDriver();
    REXLOG_INFO("SDL video driver: {}", used ? used : "unknown");
    wake_event_ = SDL_RegisterEvents(1);
    if (!wake_event_)
    {
        REXLOG_ERROR("SDL_RegisterEvents failed: {}", SDL_GetError());
        return false;
    }
    // BF_WINDOW_WAKER=0: each thread wakes the window's thread itself. So it is on Linux without the switch, there the wake is a
    // few bytes for the screen's server on a socket and no call into a system that holds a lock for all windows.
#if defined(_WIN32)
    bool own = true;
#else
    bool own = false;
#endif
    if (const char *const text = std::getenv("BF_WINDOW_WAKER"))
        own = *text != '0';
    waker_ = std::make_unique<bf::reborn::Waker>(
        "BF Window wake",
        [type = wake_event_] {
            as_a_held_message();
            SDL_Event event{};
            event.type = type;
            SDL_PushEvent(&event);
        },
        own);
    return true;
}

void SDLWindowedAppContext::add(SDL_WindowID id, WindowSDL *window)
{
    windows_[id] = window;
}

void SDLWindowedAppContext::remove(SDL_WindowID id)
{
    windows_.erase(id);
}

WindowSDL *SDLWindowedAppContext::find(SDL_WindowID id) const
{
    const auto found = windows_.find(id);
    return found == windows_.end() ? nullptr : found->second;
}

void SDLWindowedAppContext::wake_loop()
{
    if (waker_)
        waker_->ask();
    {
        std::lock_guard lock(headless_mutex_);
        if (!headless_)
            return;
        woken_ = true;
    }
    headless_wake_.notify_one();
}

void SDLWindowedAppContext::RunFrame(int timeout_ms)
{
    SDL_Event event;
    if (!windows_.empty())
    {
        bf::reborn::split_screen::pass(windows_.begin()->second->sdl_window());
        if (bf::reborn::split_screen::cover_changed())
            windows_.begin()->second->cover_again();
    }
    const char *driver = SDL_GetCurrentVideoDriver();
    if (driver && (SDL_strcmp(driver, "offscreen") == 0 || SDL_strcmp(driver, "dummy") == 0))
    {
        // With no display SDL's wait spins (it woke a server 800 times a second), so the frame sleeps on the wake.
        std::unique_lock lock(headless_mutex_);
        headless_ = true;
        headless_wake_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this] { return woken_; });
        woken_ = false;
    }
    else if (SDL_WaitEventTimeout(&event, timeout_ms))
    {
        process(event);
    }
    while (SDL_PollEvent(&event))
        process(event);
    look_at_displays();
    for (const auto &[id, window] : windows_)
        window->follow_pointer();
    // Also without the wake's event: when that stands, the calls are late by one pass and never lost.
    ExecutePendingFunctionsFromUIThread();
}

// A change of the monitors comes as several events, and the system moves windows meanwhile: the last one counts, and half a
// second after it.
void SDLWindowedAppContext::look_at_displays()
{
    const auto now = std::chrono::steady_clock::now();
    if (MadeUpDisplays())
    {
        const std::size_t count = GetDisplays().size();
        if (made_up_count_ && count != made_up_count_)
            displays_changed_ = now;
        made_up_count_ = count;
    }
    if (displays_changed_ == std::chrono::steady_clock::time_point{} || now - displays_changed_ < std::chrono::milliseconds(500))
        return;
    displays_changed_ = {};
    for (const auto &[id, window] : windows_)
        window->displays_changed();
}

void SDLWindowedAppContext::process(const SDL_Event &event)
{
    if (event.type == SDL_EVENT_DISPLAY_ADDED || event.type == SDL_EVENT_DISPLAY_REMOVED || event.type == SDL_EVENT_DISPLAY_MOVED ||
        event.type == SDL_EVENT_DISPLAY_DESKTOP_MODE_CHANGED)
    {
        displays_changed_ = std::chrono::steady_clock::now();
        return;
    }
    if (event.type == wake_event_)
    {
        ExecutePendingFunctionsFromUIThread();
        return;
    }
    if (event.type == SDL_EVENT_QUIT)
    {
        // The way of the close button, so that the listeners end the game first.
        std::vector<SDL_WindowID> ids;
        for (const auto &[id, window] : windows_)
            ids.push_back(id);
        for (const SDL_WindowID id : ids)
        {
            if (WindowSDL *window = find(id))
            {
                SDL_Event close{};
                close.type = SDL_EVENT_WINDOW_CLOSE_REQUESTED;
                close.window.windowID = id;
                window->handle(close);
            }
        }
        return;
    }
    SDL_WindowID id = 0;
    switch (event.type)
    {
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP: id = event.key.windowID; break;
    case SDL_EVENT_TEXT_INPUT: id = event.text.windowID; break;
    case SDL_EVENT_MOUSE_MOTION: id = event.motion.windowID; break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: id = event.button.windowID; break;
    case SDL_EVENT_MOUSE_WHEEL: id = event.wheel.windowID; break;
    case SDL_EVENT_DROP_FILE: id = event.drop.windowID; break;
    default:
        if (event.type < SDL_EVENT_WINDOW_FIRST || event.type > SDL_EVENT_WINDOW_LAST)
            return;
        id = event.window.windowID;
        break;
    }
    if (WindowSDL *window = find(id))
        window->handle(event);
}

std::vector<DisplayMode> GetFullscreenDisplayModes(int monitor, const Window *window)
{
    if (MadeUpDisplays())
        return {DisplayOf(monitor, window).desktop};
    std::vector<DisplayMode> out;
    int count = 0;
    SDL_DisplayMode **all = SDL_GetFullscreenDisplayModes(display_for(monitor, sdl_of(window)), &count);
    if (!all)
        return out;
    for (int i = 0; i < count; ++i)
    {
        const DisplayMode mode = in_pixels(*all[i]);
        // SDL lists a size and rate again for each pixel format.
        const bool seen = std::any_of(out.begin(), out.end(), [&](const DisplayMode &other) {
            return other.width == mode.width && other.height == mode.height &&
                   std::fabs(other.refresh_rate - mode.refresh_rate) < 0.01f;
        });
        if (!seen)
            out.push_back(mode);
    }
    SDL_free(all);
    return out;
}

DisplayMode GetDesktopDisplayMode(int monitor, const Window *window)
{
    if (MadeUpDisplays())
        return DisplayOf(monitor, window).desktop;
    const SDL_DisplayMode *mode = SDL_GetDesktopDisplayMode(display_for(monitor, sdl_of(window)));
    return mode ? in_pixels(*mode) : DisplayMode{};
}

bool DesktopPixelsAnyTime(int monitor, int *width, int *height, float *content_scale)
{
    *width = *height = 0;
    if (content_scale)
        *content_scale = 1.0f;
    const bool running = SDL_WasInit(SDL_INIT_VIDEO) != 0;
    if (!running && !start_video())
        return false;
    const DisplayMode desktop = GetDesktopDisplayMode(monitor, nullptr);
    *width = desktop.width;
    *height = desktop.height;
    if (content_scale)
        *content_scale = start_scale(monitor);
    if (!running)
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    return *width > 0 && *height > 0;
}

DisplayMode GetCurrentDisplayMode(int monitor, const Window *window)
{
    if (MadeUpDisplays())
        return DisplayOf(monitor, window).desktop;
    const SDL_DisplayMode *mode = SDL_GetCurrentDisplayMode(display_for(monitor, sdl_of(window)));
    return mode ? in_pixels(*mode) : DisplayMode{};
}

bool SetFullscreenDisplayMode(Window *window, int monitor, int width, int height, float refresh_rate,
                              DisplayMode *chosen)
{
    SDL_Window *sdl = sdl_of(window);
    if (!sdl)
    {
        REXLOG_WARN("Fullscreen mode: the window is not open");
        return false;
    }
    if (MadeUpDisplays())
    {
        if (chosen)
            *chosen = DisplayOf(monitor, window).desktop;
        return true;
    }
    if (width <= 0 || height <= 0)
    {
        SDL_SetWindowFullscreenMode(sdl, nullptr);
        return true;
    }
    const SDL_DisplayID display = display_for(monitor, sdl);
    SDL_DisplayMode mode{};
    bool listed = false;
    int count = 0;
    if (SDL_DisplayMode **all = SDL_GetFullscreenDisplayModes(display, &count))
    {
        // A listed mode is taken by its own pixels: the desktop's density is not always the modes'.
        std::vector<DisplayMode> here;
        here.reserve(static_cast<std::size_t>(count));
        for (int i = 0; i < count; ++i)
            here.push_back(in_pixels(*all[i]));
        if (const int i = ListedFullscreenMode(here, width, height, refresh_rate); i >= 0)
        {
            mode = *all[i];
            listed = true;
        }
        SDL_free(all);
    }
    if (!listed)
    {
        const SDL_DisplayMode *desktop = SDL_GetDesktopDisplayMode(display);
        const float scale = desktop && desktop->pixel_density > 0.0f ? desktop->pixel_density : 1.0f;
        if (!SDL_GetClosestFullscreenDisplayMode(display, static_cast<int>(std::lround(static_cast<float>(width) / scale)),
                                                 static_cast<int>(std::lround(static_cast<float>(height) / scale)),
                                                 refresh_rate, true, &mode))
        {
            REXLOG_WARN("Fullscreen mode {}x{}: the display has no such mode ({})", width, height, SDL_GetError());
            SDL_SetWindowFullscreenMode(sdl, nullptr);
            return false;
        }
    }
    if (!SDL_SetWindowFullscreenMode(sdl, &mode))
    {
        REXLOG_WARN("Fullscreen mode {}x{}: {}", width, height, SDL_GetError());
        SDL_SetWindowFullscreenMode(sdl, nullptr);
        return false;
    }
    if (chosen)
        *chosen = in_pixels(mode);
    return true;
}

} // namespace rex::ui

std::string bf::reborn::box_drivers(std::string_view driver, bool x11)
{
    if (driver == "x11")
        return "x11";
    if (driver == "wayland")
        return x11 ? "wayland,x11" : "wayland";
    return {};
}

bool bf::reborn::can_show_a_box()
{
    if (bf::reborn::split_screen::second())
        return false; // it has no window, and the first game says that it ended
#if defined(__linux__)
    using namespace rex::ui;
    if (!SDL_WasInit(SDL_INIT_VIDEO) && !start_video())
        return false;
    const char *driver = SDL_GetCurrentVideoDriver(), *x11 = std::getenv("DISPLAY");
    const std::string drivers = box_drivers(driver ? driver : "", x11 && *x11);
    return !drivers.empty() && SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, drivers.c_str(), SDL_HINT_OVERRIDE);
#else
    return true;
#endif
}

#if !defined(_WIN32)
void bf::reborn::surface_has(const LinuxWindow &window, std::uint64_t pixels)
{
    SDL_Event event{};
    event.type = SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED;
    event.window.windowID = window.id;
    event.window.data1 = Sint32(pixels >> 32);
    event.window.data2 = Sint32(pixels);
    if (event.window.windowID && !SDL_PushEvent(&event))
        REXLOG_WARN("The window does not hear the size of its surface: {}", SDL_GetError());
}

std::uint64_t bf::reborn::settled_size(SDL_Window *window)
{
    using namespace rex::ui;
    const Uint64 asked = SDL_GetTicks();
    int width = 0, height = 0;
    bool answered = !g_native.surface || SDL_SyncWindow(window); // Wayland
    SDL_GetWindowSizeInPixels(window, &width, &height);
    if (!g_native.surface)
    {
        const SDL_DisplayMode *mode = SDL_GetWindowFullscreenMode(window);
        if (!mode)
            mode = SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(window));
        const int full_width = mode ? int(float(mode->w) * mode->pixel_density) : 0;
        const int full_height = mode ? int(float(mode->h) * mode->pixel_density) : 0;
        while (!(answered = width >= full_width && height >= full_height) && SDL_GetTicks() - asked < 100)
        {
            SDL_Delay(2);
            SDL_PumpEvents();
            SDL_GetWindowSizeInPixels(window, &width, &height);
        }
    }
    const std::uint64_t size = g_size.now(pixels(width, height));
    if (g_native.pixels) // the next picture has it too, before the window's own news of it comes
        g_native.pixels = size;
    REXLOG_INFO("The window is {}x{} at the renderer's start{} ({} ms)", size >> 32, std::uint32_t(size),
                answered ? "" : ", without an answer of the desktop", SDL_GetTicks() - asked);
    return size;
}
#endif

#endif
