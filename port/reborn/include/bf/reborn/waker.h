// A call into the system that may stand, made by a thread of its own for threads that may not.
//
// The drawing thread asks the window's thread for the overlay once a frame, and the game's thread for the controllers.
// To wake that thread is a message of Windows (PostMessageW), and Windows held the thread that sent it for 187 to 328 ms
// in five runs of 25 and 26 December 2026 (docs/r2d/core.md, "The long stops"). The game stood with it.
#pragma once

#include <chrono>
#include <functional>
#include <memory>

namespace bf::reborn
{

class Waker
{
public:
    // `call` is made on the thread `name`. It may still run when the Waker is gone, so it holds what it needs.
    // With `own_thread` false, or on a PC that gives no more threads, ask() makes the call itself.
    Waker(const char *name, std::function<void()> call, bool own_thread = true);
    ~Waker(); // end() without patience
    Waker(const Waker &) = delete;
    Waker &operator=(const Waker &) = delete;

    // Any thread, and it does not stand: one call at least begins after this. Asks that come before it begins share it.
    void ask();
    // No call begins any more. False: one still stands after `patience`, and its thread is left to the program's end.
    bool end(std::chrono::milliseconds patience);

private:
    struct Shared;
    std::shared_ptr<Shared> shared_;
};

} // namespace bf::reborn
