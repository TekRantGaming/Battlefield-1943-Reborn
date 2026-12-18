/**
 * @file        ui/display_mode.h (Battlefield 1943 Reborn: our v0.10 SDK patch, in the game since the v0.11 port)
 * @brief       Fullscreen display modes (exclusive fullscreen at a chosen resolution)
 *
 * @copyright   Copyright (c) 2026 Tom Clay <tomc@tctechstuff.com>
 *              All rights reserved.
 *
 * @license     BSD 3-Clause License
 *              See LICENSE file in the project root for full license text.
 */

#pragma once

#include <string>
#include <vector>

namespace rex::ui {

class Window;

// A display mode, in pixels.
struct DisplayMode {
  int width = 0;
  int height = 0;
  float refresh_rate = 0.0f;  // Hz (0: unknown)
};

// A display: its name, its mode on the desktop and whether it's the primary one.
struct DisplayInfo {
  std::string name;
  DisplayMode desktop;
  bool primary = false;
};

// Every display, in the order the monitor cvar counts them (monitor = index + 1). Call on the UI thread.
std::vector<DisplayInfo> GetDisplays();

// The fullscreen display modes of a display, largest first (then the highest refresh rate), each
// size and rate once. `monitor` is 1-based in the order the monitor cvar uses; 0 is the display
// `window` is on (the primary display without a window). Call on the UI thread.
std::vector<DisplayMode> GetFullscreenDisplayModes(int monitor, const Window* window);

// The display's mode on the desktop (width 0 when unknown). `monitor` as for GetFullscreenDisplayModes.
// Call on the UI thread.
DisplayMode GetDesktopDisplayMode(int monitor, const Window* window);

// The desktop of `monitor` (as GetDesktopDisplayMode; 0: the primary display) in pixels and its content scale (the
// desktop's scaling, 1.0 at 100%), also before the SDK has started SDL's video (the game reads its settings before the
// window is made): SDL's video is started for the question and stopped again when it was not running. False when no
// display answers. Recommended settings (game_menu.cpp StartPicture), the one start that applies them.
bool DesktopPixelsAnyTime(int monitor, int* width, int* height, float* content_scale);
DisplayMode GetCurrentDisplayMode(int monitor, const Window* window);

// Sets the mode `window` uses whenever it is fullscreen. With a size, the closest mode the display
// has to width x height at refresh_rate (0: any), as exclusive fullscreen; with width 0, borderless
// at the desktop's resolution (the default). Applies at once when the window is fullscreen. Returns
// false when the mode could not be set (the window then stays borderless); `chosen` gets the mode
// that was set. `monitor` as for GetFullscreenDisplayModes. Call on the UI thread.
bool SetFullscreenDisplayMode(Window* window, int monitor, int width, int height, float refresh_rate,
                              DisplayMode* chosen = nullptr);

// Puts the last exclusive mode SetFullscreenDisplayMode set back on the window (nothing after a borderless one).
// SDK v0.11+: a change of ui.fullscreen makes the SDK's UI driver apply its own fullscreen mode (ui.fullscreen_exclusive,
// off: borderless), over the one set here. Window::SetFullscreen calls it after the SDK's apply. On the UI thread.
void ReapplyFullscreenDisplayMode(Window* window);

// Logs the window's fullscreen state and mode (developer builds' checks of the above).
void LogFullscreenDisplayMode(Window* window);

}  // namespace rex::ui
