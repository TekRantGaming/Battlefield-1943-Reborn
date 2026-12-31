// The UI thread's queue.

#include <bf/reborn/app_context.h>

#include <future>
#include <memory>

namespace rex::ui
{

WindowedAppContext::~WindowedAppContext()
{
    run_pending(true);
}

bool WindowedAppContext::CallInUIThreadDeferred(std::function<void()> function)
{
    {
        std::lock_guard lock(mutex_);
        if (!accepting_)
            return false;
        pending_.push_back(std::move(function));
    }
    wake_loop();
    return true;
}

bool WindowedAppContext::CallInUIThread(std::function<void()> function)
{
    if (!IsInUIThread())
        return CallInUIThreadDeferred(std::move(function));
    function();
    return true;
}

bool WindowedAppContext::CallInUIThreadSynchronous(std::function<void()> function)
{
    if (IsInUIThread())
    {
        function();
        return true;
    }
    auto done = std::make_shared<std::promise<void>>();
    std::future<void> finished = done->get_future();
    if (!CallInUIThreadDeferred([&function, done] {
            function();
            done->set_value();
        }))
        return false;
    finished.wait();
    return true;
}

void WindowedAppContext::ExecutePendingFunctionsFromUIThread()
{
    run_pending(false);
}

void WindowedAppContext::run_pending(bool final)
{
    std::unique_lock lock(mutex_);
    while (!pending_.empty())
    {
        // Out of the queue first: a call may run this again.
        std::function<void()> next = std::move(pending_.front());
        pending_.pop_front();
        lock.unlock();
        next();
        lock.lock();
    }
    if (final)
        accepting_ = false;
}

} // namespace rex::ui
