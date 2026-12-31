// The config file (bf1943.toml). A table's keys get its name and an underscore in front.
#if defined(BF_REBORN_LAYER)

#include <bf/reborn/log.h>
#include <bf/reborn/settings.h>

#include <toml++/toml.hpp>

namespace rex::cvar
{
namespace
{

void apply_table(const toml::table &table, const std::string &prefix)
{
    for (const auto &[key, value] : table)
    {
        const std::string name = prefix.empty() ? std::string(key.str()) : prefix + "_" + std::string(key.str());
        if (const toml::table *inner = value.as_table())
            apply_table(*inner, name);
        else if (const auto *truth = value.as_boolean())
            ApplyConfigValue(name, truth->get() ? "true" : "false");
        else if (const auto *whole = value.as_integer())
            ApplyConfigValue(name, std::to_string(whole->get()));
        else if (const auto *number = value.as_floating_point())
            ApplyConfigValue(name, std::to_string(number->get()));
        else if (const auto *text = value.as_string())
            ApplyConfigValue(name, text->get());
        else
            REXLOG_WARN("Config: unsupported type for key '{}'", name);
    }
}

} // namespace

void LoadConfig(const std::filesystem::path &path)
{
    std::error_code error;
    if (!std::filesystem::exists(path, error))
        return;
    try
    {
        apply_table(toml::parse_file(path.string()), {});
    }
    catch (const std::exception &failure)
    {
        REXLOG_ERROR("Failed to parse config {}: {}", path.string(), failure.what());
    }
}

} // namespace rex::cvar

#endif
