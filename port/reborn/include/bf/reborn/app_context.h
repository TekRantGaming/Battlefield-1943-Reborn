// The UI thread and the calls other threads send to it.
#pragma once

#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace rex::ui
{

class WindowedAppContext
{
public:
    WindowedAppContext() : ui_thread_(std::this_thread::get_id()) {}
    virtual ~WindowedAppContext();
    WindowedAppContext(const WindowedAppContext &) = delete;
    WindowedAppContext &operator=(const WindowedAppContext &) = delete;

    bool IsInUIThread() const { return std::this_thread::get_id() == ui_thread_; }

    // Each gives false when the context goes and the call will never run.
    bool CallInUIThreadDeferred(std::function<void()> function);
    bool CallInUIThread(std::function<void()> function);
    bool CallInUIThreadSynchronous(std::function<void()> function);

    void ExecutePendingFunctionsFromUIThread();

protected:
    virtual void wake_loop() {}
    // For a subclass's destructor, before it takes down what the calls use.
    void finish_calls() { run_pending(true); }

private:
    void run_pending(bool final);

    const std::thread::id ui_thread_;
    std::mutex mutex_;
    std::deque<std::function<void()>> pending_;
    bool accepting_ = true;
};

} // namespace rex::ui
