// Frames decoded before they are due. See frames_ahead.h.
#include "frames_ahead.h"

#include <thread>

#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

#include "game_samples.h"

namespace bf::audio::sounds {

namespace {

unsigned rounding()
{
#if defined(__x86_64__) || defined(_M_X64)
    return _mm_getcsr() & ~0x3Fu;  // without what the last sums have noted there
#else
    return 0;
#endif
}

void set_rounding(unsigned value)
{
#if defined(__x86_64__) || defined(_M_X64)
    if (rounding() != value)
        _mm_setcsr(value);
#else
    (void)value;
#endif
}

struct Idle {
    std::mutex mutex;
    std::vector<FrameJob *> jobs;
};

Idle &idle()
{
    static Idle *all = new Idle;  // never destroyed: a sound may end while the program does
    return *all;
}

}  // namespace

void FrameJob::run()
{
    auto &to = samples[std::size_t(shown ^ 1)];
    const float *planes[2] = {};
    good = decoder->decode(size, planes);
    for (std::uint32_t c = 0; c < channels; ++c) {
        if (good)
            to_game_samples(planes[c], to[c].data());
        else
            to[c].fill(0);
    }
}

struct FramesAhead::Thread {
    std::thread thread;
};

FramesAhead::FramesAhead(void (*begin)()) : begin_(begin), thread_(std::make_unique<Thread>())
{
    jobs_.reserve(256);
    thread_->thread = std::thread([this] { work(); });
}

FramesAhead::~FramesAhead()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ends_ = true;
    }
    wake_.notify_one();
    thread_->thread.join();
}

void FramesAhead::hand_over(FrameJob &job)
{
    job.rounding = rounding();
    job.state.store(FrameJob::kWaiting, std::memory_order_release);
    bool wake = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        jobs_.push_back(&job);
        wake = sleeps_;
        sleeps_ = false;
    }
    if (wake)
        wake_.notify_one();
}

void FramesAhead::finish(FrameJob &job)
{
    int state = FrameJob::kWaiting;
    if (job.state.compare_exchange_strong(state, FrameJob::kRunning, std::memory_order_acquire)) {
        job.run();
        job.state.store(FrameJob::kNone, std::memory_order_relaxed);
        return;
    }
    // The thread is at it: a few microseconds.
    for (int turn = 0; job.state.load(std::memory_order_acquire) != FrameJob::kDone; ++turn) {
#if defined(__x86_64__) || defined(_M_X64)
        if (turn < 2000) {
            _mm_pause();
            continue;
        }
#endif
        std::this_thread::yield();
    }
    job.state.store(FrameJob::kNone, std::memory_order_relaxed);
}

bool FramesAhead::drop(FrameJob &job)
{
    int state = FrameJob::kWaiting;
    if (job.state.compare_exchange_strong(state, FrameJob::kNone, std::memory_order_acquire))
        return false;
    finish(job);
    return true;
}

void FramesAhead::work()
{
    if (begin_)
        begin_();
    std::vector<FrameJob *> mine;
    mine.reserve(256);
    std::unique_lock<std::mutex> lock(mutex_);
    while (!ends_) {
        if (jobs_.empty()) {
            sleeps_ = true;
            wake_.wait(lock, [this] { return ends_ || !jobs_.empty(); });
            sleeps_ = false;
            continue;
        }
        mine.swap(jobs_);
        lock.unlock();
        for (FrameJob *job : mine) {
            int state = FrameJob::kWaiting;
            if (!job->state.compare_exchange_strong(state, FrameJob::kRunning, std::memory_order_acquire))
                continue;  // the mixer was faster, or the sound has ended
            set_rounding(job->rounding);
            job->run();
            job->state.store(FrameJob::kDone, std::memory_order_release);
        }
        mine.clear();
        lock.lock();
    }
}

FrameJob *take_job()
{
    Idle &all = idle();
    {
        std::lock_guard<std::mutex> lock(all.mutex);
        if (!all.jobs.empty()) {
            FrameJob *job = all.jobs.back();
            all.jobs.pop_back();
            return job;
        }
    }
    return new FrameJob;
}

void give_back(FrameJob *job)
{
    Idle &all = idle();
    std::lock_guard<std::mutex> lock(all.mutex);
    all.jobs.push_back(job);
}

}  // namespace bf::audio::sounds
