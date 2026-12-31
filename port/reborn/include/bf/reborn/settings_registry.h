// SDK 0.12's settings registry as Reborn 0.4.8.7's app uses it, on our one registry (settings.h). Task T-0243.
//
// Every setting lives in the one registry. SDK 0.12 names a setting "scope.name" (ui.fullscreen, app.user_root);
// such a name is read through a table to the SDK 0.10 name our registry keeps (fullscreen, user_data_root), or, for
// a setting SDK 0.10 never had, it is the registry's own name (gpu.driver, ui.driver: title_app.cpp).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "result.h"
#include "settings.h"

namespace rex
{

// SDK 0.12's layers, lowest first. Our registry's sources are the same order (settings.h), with the program
// (kRuntime) as SDK 0.12's runtime layer. kLock has no source of ours: nothing locks a setting here.
enum class SettingLayer : std::uint8_t
{
    kDefault,
    kTitle,
    kFile,
    kEnvironment,
    kCommandLine,
    kRuntime,
    kLock,
};

// One setting, by the name our registry keeps.
class SettingBase
{
public:
    explicit SettingBase(std::string name) : name_(std::move(name)) {}

    const std::string &GetName() const { return name_; }
    std::string GetText() const { return cvar::GetFlagByName(name_); }
    SettingLayer GetLayer() const;

private:
    std::string name_;
};

class SettingsRegistry
{
public:
    // The registry's name for an SDK 0.12 name: the table's, else the name itself.
    static std::string_view OurName(std::string_view name);
    // Whether a setting of ours, by its own name, is one of the old runtime's and not one of Reborn's game.
    static bool IsRuntimeSetting(std::string_view ours);

    // An error when there is no such setting. The pointer stays valid to the program's end.
    Result<SettingBase *> Find(std::string_view name) const;
    // At the runtime layer (the program), as SetFlagByName.
    Result<void> SetText(std::string_view name, std::string_view text);
    // kTitle: below the config file, the environment and the command line. kRuntime: the program. Another layer is
    // refused: those come from their own sources (config_file.cpp, the environment, the command line).
    Result<void> SetText(SettingLayer layer, std::string_view name, std::string_view text);
};

SettingsRegistry &GetSettingsRegistry();

} // namespace rex

#define REX_SETTINGS() ::rex::GetSettingsRegistry()
