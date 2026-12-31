// The overlay's frame on its way from the window's thread, which makes it, to the thread that draws, which takes it:
// one at a time. The thread that draws waits for it a moment at most. The window's thread may be in a message of the
// system, in a call of the renderer or without a processor for a second and more, and the game stood with it
// (docs/app-render.md, "The long stops"); the last frame is then drawn once more.
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace bf::app::render
{

enum class OverlayBuilt
{
    kNone, // nothing to draw
    kNew,  // a new frame
    kLate, // the window's thread still makes it
};

template <class Frame>
class OverlayHand
{
public:
    // The thread that draws: true when a frame may be asked for now. The caller then has `made` called on the window's
    // thread, or calls `none` when that cannot be.
    bool ask()
    {
        int state = kNothing;
        return state_.compare_exchange_strong(state, kMaking);
    }
    void none() { state_.store(kNothing); }

    // The window's thread, once for each `ask` that was true. Null: there is nothing to draw.
    void made(Frame *frame)
    {
        {
            std::lock_guard<std::mutex> hold(lock_);
            frame_ = frame;
            state_.store(kMade);
        }
        signal_.notify_all();
    }

    // The thread that draws. kNew: `frame` is the new one, and it is this thread's until its next `ask`.
    OverlayBuilt take(Frame *&frame, std::chrono::milliseconds patience)
    {
        frame = nullptr;
        if (state_.load() == kNothing)
            return OverlayBuilt::kNone;
        if (state_.load() != kMade)
        {
            std::unique_lock<std::mutex> hold(lock_);
            if (!signal_.wait_for(hold, patience, [this] { return state_.load() == kMade; }))
                return OverlayBuilt::kLate;
        }
        frame = frame_;
        state_.store(kNothing);
        return frame ? OverlayBuilt::kNew : OverlayBuilt::kNone;
    }

private:
    enum : int
    {
        kNothing,
        kMaking,
        kMade
    };
    std::atomic<int> state_{kNothing};
    std::mutex lock_;
    std::condition_variable signal_;
    Frame *frame_ = nullptr;
};

} // namespace bf::app::render
