// Frames decoded before they are due, by a thread beside the mixer's.
//
// The mixer's thread has a tick of a few milliseconds, and many sounds at once can fill it: at the end of a round on
// Guadalcanal it ran up to 92% of the time on a ROG Ally, a quarter of that in the decoder. The Xbox 360 decoded on a chip
// of its own. Here, as soon as a sound plays a frame, its next one is handed over, about 10 ms before it is due.
//
// The samples are the same: a sound's frames are decoded one after the other as before, with the same rounding, and only
// frames that will be asked for. And nobody waits for the thread to wake up: a frame that it has not begun when it is due is
// decoded by the one who asks.
#pragma once

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "frame_decoder.h"

namespace bf::audio::sounds {

// A frame that waits in `decoder`'s input, or has been decoded. It belongs to one stream of a sound. The memory of a job
// is never given back, so the thread may look at one whose sound has ended.
struct FrameJob {
    enum State : int { kNone, kWaiting, kRunning, kDone };
    std::atomic<int> state{kNone};
    FrameDecoder *decoder = nullptr;
    std::uint32_t size = 0, channels = 0;
    unsigned rounding = 0;  // how the asking thread's processor rounds
    bool good = false;      // it was a frame
    int shown = 0;          // which of the two holds the frame that is played; the other takes the next one
    std::array<std::array<std::array<std::uint32_t, kFrameSamples>, 2>, 2> samples;

    // Decodes the frame into the samples that are not shown.
    void run();
};

class FramesAhead {
public:
    // `begin` is called in the thread first: its name and its priority. Null: nothing.
    explicit FramesAhead(void (*begin)());
    ~FramesAhead();
    FramesAhead(const FramesAhead &) = delete;
    FramesAhead &operator=(const FramesAhead &) = delete;

    // The job's frame is wanted soon. Until finish() nobody else may touch the job or its decoder.
    void hand_over(FrameJob &job);
    // The frame is there when this returns.
    static void finish(FrameJob &job);
    // The frame is not wanted any more. True: it had been decoded all the same.
    static bool drop(FrameJob &job);

private:
    void work();

    std::mutex mutex_;
    std::condition_variable wake_;
    std::vector<FrameJob *> jobs_;
    bool sleeps_ = false, ends_ = false;
    void (*begin_)();
    struct Thread;
    std::unique_ptr<Thread> thread_;
};

// Jobs wait here between two sounds.
FrameJob *take_job();
void give_back(FrameJob *job);

}  // namespace bf::audio::sounds
