// The achievements' catalog and the player's unlock file, <user>/achievements/<title id>.toml:
//     [unlocked.<id>]
//     filetime = <the Windows file time>
#if defined(BF_REBORN_LAYER)

#define BF_REBORN_LOG_CATEGORY "system" // SDK 0.12's

#include <bf/reborn/achievements.h>
#include <bf/reborn/log.h>
#include <bf/reborn/player_file.h>

#include <toml++/toml.hpp>

#include <algorithm>
#include <chrono>

namespace rex::system
{
namespace
{

constexpr std::uint64_t kUnixEpochAsFileTime = 116444736000000000ULL;

std::uint64_t file_time_now()
{
    using namespace std::chrono;
    const auto since = duration_cast<duration<std::int64_t, std::ratio<1, 10000000>>>(
        system_clock::now().time_since_epoch());
    return static_cast<std::uint64_t>(since.count()) + kUnixEpochAsFileTime;
}

} // namespace

bool AchievementManager::RegisterAchievement(AchievementInfo info)
{
    if (!info.id)
    {
        REXLOG_WARN("Achievement store: refusing achievement with ID 0");
        return false;
    }
    std::lock_guard lock(mutex_);
    const auto found = std::find_if(achievements_.begin(), achievements_.end(),
                                    [&](const AchievementInfo &one) { return one.id == info.id; });
    if (found != achievements_.end())
        *found = std::move(info);
    else
        achievements_.push_back(std::move(info));
    return true;
}

void AchievementManager::ReplaceAchievements(std::vector<AchievementInfo> achievements)
{
    {
        std::lock_guard lock(mutex_);
        achievements_.clear();
    }
    for (AchievementInfo &info : achievements)
        RegisterAchievement(std::move(info));
}

std::vector<AchievementInfo> AchievementManager::ListAchievements() const
{
    std::lock_guard lock(mutex_);
    return achievements_;
}

AchievementUnlockResult AchievementManager::UnlockAchievement(std::uint32_t id, AchievementNotification notification)
{
    AchievementEvent event;
    {
        std::lock_guard lock(mutex_);
        const auto found = std::find_if(achievements_.begin(), achievements_.end(),
                                        [&](const AchievementInfo &one) { return one.id == id; });
        if (found == achievements_.end())
            return AchievementUnlockResult::kUnknownAchievement;
        const auto [entry, added] = unlocked_.emplace(id, file_time_now());
        if (!added)
            return AchievementUnlockResult::kAlreadyUnlocked;
        event = {*found, entry->second};
    }
    REXLOG_INFO("Achievement unlocked: {:08X}", id);
    SaveUnlockState();
    if (notification == AchievementNotification::kShow)
        dispatch(notification_callbacks_, event);
    return AchievementUnlockResult::kUnlocked;
}

bool AchievementManager::IsUnlocked(std::uint32_t id) const
{
    std::lock_guard lock(mutex_);
    return unlocked_.contains(id);
}

UnlockTime AchievementManager::GetUnlockTime(std::uint32_t id) const
{
    std::lock_guard lock(mutex_);
    const auto found = unlocked_.find(id);
    if (found == unlocked_.end())
        return {};
    return {found->second};
}

AchievementListenerHandle AchievementManager::RegisterNotificationCallback(AchievementCallback callback)
{
    if (!callback)
        return 0;
    std::lock_guard lock(mutex_);
    notification_callbacks_.emplace(next_handle_, std::move(callback));
    return next_handle_++;
}

void AchievementManager::UnregisterCallback(AchievementListenerHandle handle)
{
    std::lock_guard lock(mutex_);
    notification_callbacks_.erase(handle);
}

void AchievementManager::SetUnlockSavePath(std::filesystem::path path)
{
    std::lock_guard lock(mutex_);
    save_path_ = std::move(path);
    held_ = false;
    unlocked_.clear();
}

void AchievementManager::LoadUnlockState()
{
    std::filesystem::path path;
    {
        std::lock_guard lock(mutex_);
        path = save_path_;
    }
    if (path.empty())
        return;
    std::string text;
    const bf::reborn::PlayerFile file = bf::reborn::read_player_file(path, text);
    {
        std::lock_guard lock(mutex_);
        held_ = file == bf::reborn::PlayerFile::held;
    }
    if (file != bf::reborn::PlayerFile::read)
        return;
    bool old_format = false;
    try
    {
        const toml::table table = toml::parse(text);
        std::lock_guard lock(mutex_);
        if (const toml::table *rows = table["unlocked"].as_table())
        {
            for (const auto &[key, value] : *rows)
            {
                const auto id = static_cast<std::uint32_t>(std::stoul(std::string(key.str())));
                std::uint64_t time = 0;
                if (const toml::table *row = value.as_table())
                    time = static_cast<std::uint64_t>((*row)["filetime"].value_or<std::int64_t>(0));
                unlocked_.emplace(id, time ? time : file_time_now());
            }
        }
        else if (const toml::array *ids = table["unlocked"].as_array())
        {
            // The older file: a list of ids without times.
            old_format = true;
            for (const auto &node : *ids)
                if (const auto id = node.value<std::int64_t>(); id && *id)
                    unlocked_.emplace(static_cast<std::uint32_t>(*id), file_time_now());
        }
    }
    catch (const std::exception &failure)
    {
        REXLOG_WARN("Failed to parse unlock save {}: {}", path.string(), failure.what());
        return;
    }
    if (old_format)
        SaveUnlockState();
}

void AchievementManager::SaveUnlockState() const
{
    std::lock_guard saving(save_mutex_);
    std::filesystem::path path;
    std::string content = "# Achievement unlock state, kept by Battlefield 1943 Reborn\n\n";
    {
        std::lock_guard lock(mutex_);
        if (held_)
            return;
        path = save_path_;
        for (const auto &[id, time] : unlocked_)
            content += std::format("[unlocked.{}]\nfiletime = {}\n\n", id, time);
    }
    if (path.empty())
        return;
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    bf::reborn::save_player_file(path, content);
}

void AchievementManager::dispatch(const Callbacks &callbacks, const AchievementEvent &event) const
{
    std::vector<AchievementCallback> calls;
    {
        std::lock_guard lock(mutex_);
        for (const auto &[handle, call] : callbacks)
            calls.push_back(call);
    }
    for (const AchievementCallback &call : calls)
        call(event);
}

} // namespace rex::system

#endif
