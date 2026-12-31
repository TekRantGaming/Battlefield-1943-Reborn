// The achievements: the catalog from the game's own title data and Reborn's, and what the player unlocked.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace rex::system
{

struct AchievementInfo
{
    std::uint32_t id = 0;
    std::string label;
    std::string description;
    std::string unachieved_description;
    std::string icon_path;
    std::uint32_t image_id = 0;
    std::uint32_t gamerscore = 0;
    std::uint32_t flags = 0;
};

// When an achievement was unlocked. SDK 0.10 gave the time with 0 for none, and Reborn 0.4.8's code and our app
// read it so; SDK 0.12 gives an optional, and Reborn 0.4.8.7 reads it so (value_or). This answers both.
struct UnlockTime
{
    std::optional<std::uint64_t> time;

    operator std::uint64_t() const { return time.value_or(0); }
    std::uint64_t value_or(std::uint64_t other) const { return time.value_or(other); }
};

struct AchievementEvent
{
    AchievementInfo achievement;
    std::uint64_t unlocked_at_filetime = 0;
};

enum class AchievementNotification
{
    kShow,
    kSuppress,
};

enum class AchievementUnlockResult
{
    kUnlocked,
    kAlreadyUnlocked,
    kUnknownAchievement,
};

using AchievementListenerHandle = std::uint64_t;
using AchievementCallback = std::function<void(const AchievementEvent &)>;

class AchievementManager
{
public:
    bool RegisterAchievement(AchievementInfo info); // adds, or replaces the one with the same id
    void ReplaceAchievements(std::vector<AchievementInfo> achievements);
    std::vector<AchievementInfo> ListAchievements() const;

    AchievementUnlockResult UnlockAchievement(
        std::uint32_t id, AchievementNotification notification = AchievementNotification::kSuppress);
    bool IsUnlocked(std::uint32_t id) const;
    UnlockTime GetUnlockTime(std::uint32_t id) const;

    AchievementListenerHandle RegisterNotificationCallback(AchievementCallback callback);
    void UnregisterCallback(AchievementListenerHandle handle);

    void SetUnlockSavePath(std::filesystem::path path);
    void LoadUnlockState();
    void SaveUnlockState() const;

private:
    using Callbacks = std::unordered_map<AchievementListenerHandle, AchievementCallback>;

    void dispatch(const Callbacks &callbacks, const AchievementEvent &event) const;

    mutable std::mutex mutex_;
    mutable std::mutex save_mutex_;
    std::vector<AchievementInfo> achievements_;
    std::unordered_map<std::uint32_t, std::uint64_t> unlocked_;
    std::filesystem::path save_path_;
    bool held_ = false; // the file is there and could not be read: what is in it is not written over
    Callbacks notification_callbacks_;
    AchievementListenerHandle next_handle_ = 1;
};

} // namespace rex::system
