// When the screen that the window is on refreshes, as the system tells it: for a graphics driver that does not say when a
// picture is on the screen (bind_render_begin.h). Windows alone. On Linux Mesa's drivers say it.
#pragma once

#include <memory>

namespace bf::app::render
{

class ScreenRefresh
{
public:
    explicit ScreenRefresh(void *window); // HWND
    ~ScreenRefresh();
    ScreenRefresh(const ScreenRefresh &) = delete;
    ScreenRefresh &operator=(const ScreenRefresh &) = delete;

    // Waits for the next refresh. False: the system has no word of this screen now, or the screen sleeps. One thread.
    bool next();

private:
    struct Screen;
    std::unique_ptr<Screen> screen_;
};

} // namespace bf::app::render
