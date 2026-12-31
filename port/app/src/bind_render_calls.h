// When the driver's calls have a thread of their own (port/renderer/backend/calls.h).
//
// That thread helps while the drawing thread is what the next picture waits for. While the frame limit or V-Sync holds every
// frame anyway it brings nothing, and on four cores it makes the input 0.4 to 1.3 ms older. So it rests then.
//
// For a test alone (BF_RENDER_CALLS=2). In its one match, on eight cores, it was even at a limit and worse without one: it took the
// wait of a late begin for a limit's. That is mended, and no match has run with it since. So the thread is used always with six
// cores or more, and never with fewer (docs/r2d/core.md, "The driver's calls on a thread of their own").
#pragma once
#include <algorithm>
#include <cstdint>

namespace bf::app::render
{

class CallThreadNeed
{
public:
    // Once a frame: which part of it was a wait for the limit or the screen, from 0 to 1. Whether the thread is wanted.
    // It goes to rest after 120 frames that were held and is back after 8 that were not. A few between the others change nothing.
    bool frame(double held)
    {
        if (held >= kHeld)
            level_ = std::min(level_ + 1, kRest);
        else if (held < kFree)
            level_ = std::max(level_ - kRest / kBack, 0);
        if (level_ == kRest)
            wanted_ = false;
        else if (level_ == 0)
            wanted_ = true;
        return wanted_;
    }

    static constexpr double kHeld = 0.15, kFree = 0.05;
    static constexpr int kRest = 120, kBack = 8;

private:
    int level_ = 0;
    bool wanted_ = true;
};

} // namespace bf::app::render
