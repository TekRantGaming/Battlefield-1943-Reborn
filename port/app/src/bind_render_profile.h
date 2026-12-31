// The sampling profile (bind_render_profile.cpp).
#pragma once

#include <thread>

namespace bf::app::render
{

// When a measurement begins that the environment asks for, with BF_RENDER_PROFILE or BF_RENDER_TIMELINE. "<from>,<seconds>"
// counts from the program's first frame, "m<from>,<seconds>" from the first one of the first match, however long the menu and
// the load took: the game gives the pictures of both from its main thread, and those of a match from its render thread.
class MeasurementStart
{
public:
    // At each frame, on the thread that gives it. True once, at the frame that the seconds count from.
    bool counts(const char *wanted);
    double from = 0.0, seconds = 0.0;

private:
    std::thread::id first_;
    bool over_ = false;
};

// At each present, on the drawing thread. Does nothing unless BF_RENDER_PROFILE is set.
void profile_frame();

// At each tick of a dedicated server, on the thread that runs them. Does nothing unless BF_SERVER_PROFILE is set.
void profile_tick();

} // namespace bf::app::render
