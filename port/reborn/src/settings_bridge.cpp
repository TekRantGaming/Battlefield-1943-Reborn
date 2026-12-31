// Reborn 0.4.8.7's settings bridge on our one registry (bf/reborn/settings.h). Its compat/cvar_bridge.cpp, which
// the build leaves out (compat_files.tsv), passes the names its own registry does not hold to SDK 0.12's settings.
// Here every name is in the one registry, under its SDK 0.10 name. An SDK 0.12 name (Reborn's app asks for
// gpu.driver) is read through the settings registry's table (settings_registry.h).

#include <bf/reborn/settings.h>
#include <bf/reborn/settings_registry.h>

namespace rex::cvar::bridge
{

std::string_view NewName(std::string_view old_name)
{
    return old_name;
}

bool Set(std::string_view old_name, std::string_view value)
{
    // SDK 0.12 sets an SDK setting below the config file, the environment and the command line until the title
    // launches. Only compat/cvar.cpp calls this, for names it does not hold, and the build leaves it out.
    return SetFlagByName(SettingsRegistry::OurName(old_name), value);
}

void SetTitleLaunched()
{
    // SetFlagByName already writes at the runtime's level, before and after the launch.
}

std::optional<std::string> Get(std::string_view old_name)
{
    const std::string_view name = SettingsRegistry::OurName(old_name);
    if (!GetFlagInfo(name))
        return std::nullopt;
    return GetFlagByName(name);
}

std::optional<std::string> Default(std::string_view old_name)
{
    const FlagEntry *entry = GetFlagInfo(SettingsRegistry::OurName(old_name));
    if (!entry)
        return std::nullopt;
    return entry->default_value;
}

std::optional<std::string> DefaultOf(std::string_view name)
{
    return Default(name);
}

} // namespace rex::cvar::bridge
