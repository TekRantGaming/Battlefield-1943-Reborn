// The thread "BF Present" (docs/app-render.md, "The threads"): it shows each picture and takes the swap chain's next one,
// so that the thread that draws begins the next frame at once. The driver's present alone needs most of a millisecond
// of processor time. Pictures may stand with it: at most as many as frames are in flight.
#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>

#include "waited_number.h"

namespace bf::render::present
{
class Presenter;
}

namespace bf::app::render
{

class ShowThread
{
public:
    ShowThread() = default;
    ShowThread(const ShowThread &) = delete;
    ShowThread &operator=(const ShowThread &) = delete;
    ~ShowThread() { stop(); }

    void start(bf::render::present::Presenter &presenter);
    void stop(); // after the picture that it has
    bool running() const { return thread_.joinable(); }

    // The drawing thread's. The picture that the presenter was given last (Presenter::submitted), of the frame of this
    // number, is shown.
    void show(std::uint64_t number);
    // Whether the next frame can take a picture of the swap chain (Presenter::ready_within). The driver's present can
    // stand for a second and more on a PC whose graphics card other programs fill, so the game's frames wait
    // `patience` at most.
    bool ready_within(std::chrono::milliseconds patience);
    // Whether every picture is shown.
    bool finish_within(std::chrono::milliseconds patience);
    void finish();
    // The longest time between two pictures since the last call, in milliseconds.
    double longest_gap() { return double(gap_us_.exchange(0)) / 1000.0; }

private:
    void run();
    void through(std::uint64_t done);

    bf::render::present::Presenter *presenter_ = nullptr;
    std::thread thread_;
    static constexpr std::size_t kStand = 4; // more than frames are ever in flight
    std::uint64_t numbers_[kStand] = {};
    WaitedNumber asked_;                  // pictures handed over
    std::atomic<std::uint64_t> shown_{0}; // the ones that are through
    std::atomic<bool> stop_{false};
    std::atomic<std::uint64_t> gap_us_{0};
    std::mutex lock_; // for the wait of finish_within
    std::condition_variable through_;
};

} // namespace bf::app::render
