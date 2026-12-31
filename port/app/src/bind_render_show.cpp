// The thread that shows the pictures (bind_render_show.h).
#include "bind_render_show.h"

#include "bind_render_feel.h"
#include "bind_render_load.h"
#include "bind_render_times.h"
#include "bind_render_watch.h"
#include "renderer/features/api/api.h"
#include "renderer/features/present/src/presenter.h"
#include "renderer/sync/src/thread_name.h"

namespace bf::app::render
{

void ShowThread::start(bf::render::present::Presenter &presenter)
{
    presenter_ = &presenter;
    stop_.store(false);
    thread_ = std::thread([this] { run(); });
}

void ShowThread::stop()
{
    if (!thread_.joinable())
        return;
    stop_.store(true);
    asked_.add_one(); // no picture
    thread_.join();
}

void ShowThread::show(std::uint64_t number)
{
    const std::uint64_t next = asked_.load(std::memory_order_relaxed) + 1;
    numbers_[next % kStand] = number;
    asked_.store(next);
}

bool ShowThread::ready_within(std::chrono::milliseconds patience)
{
    if (!running() || presenter_->ready_within(std::chrono::milliseconds(0)))
        return true;
    InPhase in(Phase::kShown);
    return presenter_->ready_within(patience);
}

bool ShowThread::finish_within(std::chrono::milliseconds patience)
{
    if (!running())
        return true;
    const std::uint64_t asked = asked_.load(std::memory_order_relaxed);
    if (shown_.load() == asked)
        return true;
    InPhase in(Phase::kShown);
    std::unique_lock<std::mutex> hold(lock_);
    return through_.wait_for(hold, patience, [&] { return shown_.load() == asked; });
}

void ShowThread::finish()
{
    while (!finish_within(std::chrono::hours(1)))
    {
    }
}

void ShowThread::run()
{
    bf::name_this_thread("BF Present");
    std::uint64_t done = shown_.load();
    std::chrono::steady_clock::time_point last{};
    for (;;)
    {
        std::uint64_t asked = asked_.load(std::memory_order_acquire);
        while (asked == done)
        {
            asked_.wait(asked);
            asked = asked_.load(std::memory_order_acquire);
        }
        ++done;
        if (done == asked && stop_.load())
            break;
        const std::uint64_t number = numbers_[done % kStand];
        watch_picture(number);
        feel_shown(number, presenter_->show());
        watch_picture(0);
        const auto now = std::chrono::steady_clock::now();
        if (last.time_since_epoch().count())
        {
            const auto gap = std::uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(now - last).count());
            for (std::uint64_t old = gap_us_.load(); old < gap && !gap_us_.compare_exchange_weak(old, gap);)
            {
            }
        }
        last = now;
        bf::render::api::note_frame_shown();
        show_frame_ended(number);
        through(done);
        note_load(); // nobody waits for this thread now
    }
    through(done); // nobody waits for a thread that is gone
}

void ShowThread::through(std::uint64_t done)
{
    {
        std::lock_guard<std::mutex> hold(lock_);
        shown_.store(done);
    }
    through_.notify_all();
}

} // namespace bf::app::render
