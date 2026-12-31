// The monitors and their modes for exclusive fullscreen. Called on the UI thread.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "../../../../platform/screens/row.h" // Reborn's own files have no path to port/

namespace rex::ui
{

class Window;

struct DisplayMode
{
    int width = 0; // pixels
    int height = 0;
    float refresh_rate = 0.0f; // 0 when unknown
};

struct DisplayInfo
{
    std::string name;
    DisplayMode desktop;
    bool primary = false;
    int number = 0; // as the setting `monitor` counts: from 1, in SDL's order
    // Where it lies on the desktop, as SDL places windows: pixels on Windows and X11, the compositor's points on Wayland.
    int x = 0, y = 0, width = 0, height = 0;
    float scale = 1.0f;   // its scaling, 1.0 at 100 percent
    bool made_up = false; // of BF_DEV_SCREENS
};

// The PC's monitors, asked anew each time. This is the one place that lists them.
//
// In builds with BF_DEV_TOOLS BF_DEV_SCREENS="x,y,w,h;x,y,w,h" stands in for the real ones, for tests on a hidden desktop:
// "x,y,w,h[@Hz][*scale]" for each, the first is the primary one or the one that begins with "!". "list|20:list" is a second
// list after 20 seconds, as when a monitor is unplugged. A window then covers a monitor by its place, SDL's full screen is
// not used.
std::vector<DisplayInfo> GetDisplays();
bool MadeUpDisplays();
// That monitor. 0, or one that is not there: the window's monitor, or the primary one without a window.
DisplayInfo DisplayOf(int monitor, const Window *window);
// The monitors beside that one, for one picture across all of them.
bf::screens::Row RowOfDisplays(int monitor);
// The player's choice, at once: the window goes there as it is, in its frame, borderless or in full screen. `across` counts
// for a borderless one, where a row is (RowOfDisplays).
void ShowOn(Window *window, int monitor, bool across);
// Of BF_DEV_SCREENS' words, `seconds` after the start. Empty when they are wrong.
std::vector<DisplayInfo> ParseMadeUpDisplays(std::string_view text, double seconds);

// monitor counts from 1 in SDL's order. 0 is the window's monitor, or the primary one without a window.
std::vector<DisplayMode> GetFullscreenDisplayModes(int monitor, const Window *window);
DisplayMode GetDesktopDisplayMode(int monitor, const Window *window);
// The desktop in pixels and its scaling (1.0 at 100 percent), also before the window's start: SDL's video is started for
// the question then and stopped again. False when no display answers.
bool DesktopPixelsAnyTime(int monitor, int *width, int *height, float *content_scale);
DisplayMode GetCurrentDisplayMode(int monitor, const Window *window);
// The mode the window takes whenever it is fullscreen. A width of 0 is borderless at the desktop's size.
bool SetFullscreenDisplayMode(Window *window, int monitor, int width, int height, float refresh_rate,
                              DisplayMode *chosen = nullptr);

} // namespace rex::ui
