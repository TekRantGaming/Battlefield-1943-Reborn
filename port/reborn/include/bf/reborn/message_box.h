// Whether a message box can be seen: asked before SDL is told to show one (Reborn's start_failure.cpp and gpu_lost.cpp).
#pragma once

#include <string>
#include <string_view>

namespace bf::reborn
{

// Linux: which of SDL's video drivers may show the box, as SDL_HINT_VIDEO_DRIVER takes them, when `driver` is the one that
// runs. Empty when nobody would see it. With Wayland the box is a helper of the desktop's (zenity), and where that is not
// installed one of X11's, for which there must be an X11: without it SDL writes into the window that it did not get.
std::string box_drivers(std::string_view driver, bool x11);

// True when there is a screen for it, and SDL knows the way from then on. Always true on Windows and on a Mac. The window's
// thread, or before there is one.
bool can_show_a_box();

} // namespace bf::reborn
