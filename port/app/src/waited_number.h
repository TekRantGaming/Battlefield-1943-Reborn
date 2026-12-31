// A number that one thread raises and another sleeps on.
//
// std::atomic<uint64_t>::wait is dear on Linux. GNU's library has 16 places for all numbers of 8 bytes in the program, so
// a notify wakes the sleepers of other numbers with it, and it asks the system each time as long as one sleeps there. The
// place of the drawing thread's calls played is raised some thousand times a second in a match, and the threads that hear
// of the card and show the picture woke up each time for nothing (docs/r2d/layer.md, "Threads that woke for nothing").
// Here a number has a bell of its own, of 4 bytes, on which the system sleeps itself, and nobody rings it when none sleeps.
#pragma once

#include <atomic>
#include <cstdint>

namespace bf::app
{

class WaitedNumber
{
public:
    WaitedNumber() = default;
    WaitedNumber(const WaitedNumber &) = delete;
    WaitedNumber &operator=(const WaitedNumber &) = delete;

    std::uint64_t load(std::memory_order order = std::memory_order_seq_cst) const { return number_.load(order); }

    // One thread alone raises the number, or its owner sees to the order.
    void store(std::uint64_t number)
    {
        number_.store(number); // in one order with the count of sleepers: either it is seen here, or the number there
        wake();
    }
    void add_one()
    {
        number_.fetch_add(1);
        wake();
    }

    // Everybody who sleeps looks again, whether the number is another one or not.
    void wake()
    {
        if (!sleepers_.load())
            return;
        bell_.fetch_add(1);
        bell_.notify_all();
    }

    // Sleeps while the number is `seen`. May come back sooner: the caller looks again.
    void wait(std::uint64_t seen)
    {
        wait(seen, [] { return true; });
    }
    // And only while `more()` says so. Who ends that calls wake() behind it. The look has to be in here, behind the count
    // of the sleepers: a caller that looked before and lies down behind the wake would sleep for good.
    template <typename More> void wait(std::uint64_t seen, const More &more)
    {
        sleepers_.fetch_add(1);
        const std::uint32_t rung = bell_.load(); // before the look at the number, so that no ring behind it is missed
        if (number_.load() == seen && more())
            bell_.wait(rung);
        sleepers_.fetch_sub(1);
    }

private:
    std::atomic<std::uint64_t> number_{0};
    std::atomic<std::uint32_t> sleepers_{0}, bell_{0};
};

} // namespace bf::app
