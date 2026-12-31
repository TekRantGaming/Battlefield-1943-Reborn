// When the window's screen refreshes (bind_render_refresh.h).
#include "bind_render_refresh.h"

#if defined(_WIN32)
#include <windows.h>
#endif

#include <chrono>
#include <cwchar>
#include <iterator>

#include "platform/screens/row.h"

namespace bf::app::render
{

#if defined(_WIN32)

namespace
{

using Clock = std::chrono::steady_clock;

// The graphics kernel's own calls, which Windows made for the drivers of OpenGL. gdi32.dll has them since Windows Vista,
// d3dkmthk.h of the Windows SDK describes them.
struct OpenByName
{
    WCHAR name[32];
    UINT adapter;
    LUID luid;
    UINT source;
};
struct WaitForBlank
{
    UINT adapter, device, source;
};
struct CloseAdapter
{
    UINT adapter;
};

struct Calls
{
    LONG(WINAPI *open)(OpenByName *) = nullptr;
    LONG(WINAPI *wait)(const WaitForBlank *) = nullptr;
    LONG(WINAPI *close)(const CloseAdapter *) = nullptr;
};

const Calls &calls()
{
    static const Calls all = [] {
        Calls c;
        if (const HMODULE gdi = GetModuleHandleW(L"gdi32.dll"))
        {
            c.open = reinterpret_cast<decltype(c.open)>(GetProcAddress(gdi, "D3DKMTOpenAdapterFromGdiDisplayName"));
            c.wait = reinterpret_cast<decltype(c.wait)>(GetProcAddress(gdi, "D3DKMTWaitForVerticalBlankEvent"));
            c.close = reinterpret_cast<decltype(c.close)>(GetProcAddress(gdi, "D3DKMTCloseAdapter"));
        }
        return c;
    }();
    return all;
}

} // namespace

namespace
{
// The one with the menus, when the window lies over several.
HMONITOR screen_of(HWND window)
{
    RECT at{};
    if (const screens::Spread across = screens::spread(); across && GetWindowRect(window, &at))
        return MonitorFromPoint({at.left + across.menu_x + across.menu_width / 2, (at.top + at.bottom) / 2}, MONITOR_DEFAULTTONEAREST);
    return MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
}
} // namespace

struct ScreenRefresh::Screen
{
    HWND window;
    WCHAR name[32] = {}; // of the screen that the window was on, as \\.\DISPLAY1
    UINT adapter = 0, source = 0;
    Clock::time_point looked{}; // when the window was last asked where it is
    Clock::time_point last{};
    int at_once = 0; // so many refreshes came without any time between them

    bool open(); // the screen that the window is on now
    void close();
};

bool ScreenRefresh::Screen::open()
{
    MONITORINFOEXW about{};
    about.cbSize = sizeof(about);
    if (!GetMonitorInfoW(screen_of(window), &about))
        return false;
    if (adapter && std::wcscmp(name, about.szDevice) == 0)
        return true;
    close();
    OpenByName by{};
    static_assert(sizeof(by.name) == sizeof(about.szDevice) && sizeof(by.name) == sizeof(name));
    std::wmemcpy(by.name, about.szDevice, std::size(by.name));
    const Calls &system = calls();
    if (!system.open || !system.wait || !system.close || system.open(&by) != 0)
        return false;
    adapter = by.adapter;
    source = by.source;
    std::wmemcpy(name, about.szDevice, std::size(name));
    return true;
}

void ScreenRefresh::Screen::close()
{
    if (!adapter)
        return;
    const CloseAdapter it{adapter};
    calls().close(&it);
    adapter = 0;
}

ScreenRefresh::ScreenRefresh(void *window) : screen_(new Screen{static_cast<HWND>(window)}) {}
ScreenRefresh::~ScreenRefresh() { screen_->close(); }

bool ScreenRefresh::next()
{
    constexpr auto kLook = std::chrono::seconds(1);
    constexpr auto kNoTime = std::chrono::milliseconds(1);
    Screen &s = *screen_;
    if (const auto now = Clock::now(); !s.adapter || now - s.looked >= kLook)
    {
        s.looked = now;
        if (!s.open())
            return false;
    }
    const WaitForBlank it{s.adapter, 0, s.source};
    if (calls().wait(&it) != 0)
    {
        s.close(); // the screen went, or its card did
        return false;
    }
    // A screen that sleeps does not hold anybody.
    const auto now = Clock::now();
    s.at_once = now - s.last < kNoTime ? s.at_once + 1 : 0;
    s.last = now;
    return s.at_once < 3;
}

#else

struct ScreenRefresh::Screen
{
};
ScreenRefresh::ScreenRefresh(void *) {}
ScreenRefresh::~ScreenRefresh() = default;
bool ScreenRefresh::next() { return false; }

#endif

} // namespace bf::app::render
