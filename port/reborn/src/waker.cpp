// A call into the system that may stand, on a thread of its own.
#include <bf/reborn/waker.h>

#include "platform/core/thread_name.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

namespace bf::reborn
{

struct Waker::Shared
{
    std::function<void()> call;
    std::atomic<std::uint32_t> asked{0}; // of 4 bytes: the system sleeps on it itself
    std::atomic<bool> ends{false};
    std::mutex lock;
    std::condition_variable gone;
    bool threaded = false, through = false;

    void run()
    {
        for (;;)
        {
            asked.wait(0);
            asked.store(0); // before the call: who asks while it stands gets another one behind it
            if (ends.load()) // behind the store: it may have taken away what end() asked
                break;
            call();
        }
        {
            std::lock_guard hold(lock);
            through = true;
        }
        gone.notify_all();
    }
};

Waker::Waker(const char *name, std::function<void()> call, bool own_thread) : shared_(std::make_shared<Shared>())
{
    shared_->call = std::move(call);
    if (!own_thread)
        return;
    try
    {
        std::thread([shared = shared_, name] {
            bf::name_this_thread(name);
            shared->run();
        }).detach(); // nobody may wait for it without an end: it can sit in the very call that stands
        shared_->threaded = true;
    }
    catch (const std::system_error &)
    {
    }
}

Waker::~Waker()
{
    end(std::chrono::milliseconds(0));
}

void Waker::ask()
{
    if (shared_->ends.load())
        return;
    if (!shared_->threaded)
        shared_->call();
    else if (!shared_->asked.exchange(1))
        shared_->asked.notify_one();
}

bool Waker::end(std::chrono::milliseconds patience)
{
    shared_->ends.store(true);
    if (!shared_->threaded)
        return true;
    shared_->asked.store(1);
    shared_->asked.notify_one();
    std::unique_lock hold(shared_->lock);
    return shared_->gone.wait_for(hold, patience, [this] { return shared_->through; });
}

} // namespace bf::reborn
