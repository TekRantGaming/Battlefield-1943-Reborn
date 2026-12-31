// SDK 0.12's title runtime as Reborn 0.4.8.7's app uses it in OnTitleLaunch (rex::kernel::TitleRuntime), on our
// kernel state. Task T-0243.
#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

#include "achievements.h"
#include "file_system.h"
#include "log_category.h"
#include "result.h"

namespace rex::system
{
class KernelState;
} // namespace rex::system

namespace rex::xam
{

using AchievementEvent = ::rex::system::AchievementEvent;

// SDK 0.12's view of the achievements: a registration is a guard that takes itself back.
class AchievementManager
{
public:
    explicit AchievementManager(system::AchievementManager &achievements) : achievements_(achievements) {}

    ScopeGuard RegisterNotificationCallback(std::function<void(const AchievementEvent &)> callback)
    {
        const system::AchievementListenerHandle handle =
            achievements_.RegisterNotificationCallback(std::move(callback));
        system::AchievementManager *achievements = &achievements_;
        return ScopeGuard([achievements, handle] { achievements->UnregisterCallback(handle); });
    }

    system::AchievementManager &achievements() const { return achievements_; }

private:
    system::AchievementManager &achievements_;
};

} // namespace rex::xam

namespace rex::kernel
{

// The guest's debug text. The category is kept for the log's header; our platform layer logs the text itself.
class DebugOutput
{
public:
    void SetCategory(const log::LogCategory &category) { category_ = &category; }
    const log::LogCategory *category() const { return category_; }

private:
    const log::LogCategory *category_ = nullptr;
};

// The loaded title, between its load and its start (title_app.cpp makes it).
class TitleRuntime
{
public:
    explicit TitleRuntime(system::KernelState &kernel);
    TitleRuntime(const TitleRuntime &) = delete;
    TitleRuntime &operator=(const TitleRuntime &) = delete;

    system::KernelState &kernel_state() const { return kernel_; }
    DebugOutput &GetDebugOutput() { return debug_output_; }
    xam::AchievementManager &GetAchievementManager() { return achievements_; }
    filesystem::IFileSystem &GetFileSystem() { return files_; }

    // Called once the title is attached and before the guest starts (SDK 0.12 with Reborn's patch): at once if it
    // already is. The guard takes the call back if it has not run.
    ScopeGuard OnTitleAttached(std::function<void()> callback);
    // title_app.cpp, before the guest's main thread starts.
    void NoteAttached();

private:
    struct Waiting
    {
        std::uint64_t id;
        std::function<void()> callback;
    };

    system::KernelState &kernel_;
    DebugOutput debug_output_;
    xam::AchievementManager achievements_;
    filesystem::IFileSystem files_;
    std::mutex mutex_;
    std::vector<Waiting> waiting_;
    std::uint64_t next_id_ = 1;
    bool attached_ = false;
};

// The loaded title from any thread. Null before the load and from the first step of the app's shutdown.
TitleRuntime *GetProcessRuntime();
void SetProcessRuntime(TitleRuntime *runtime); // title_app.cpp

} // namespace rex::kernel
