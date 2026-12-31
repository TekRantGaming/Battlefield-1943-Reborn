// The settings (Reborn's cvars): a registry by name over storage each setting owns.
//
// The macros keep the link names FLAGS_<name>_storage_, so a setting defined in one file is read in another
// as before. settings.cpp has the rules of the sources and their order.
#pragma once

#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rex::cvar
{

enum class FlagType
{
    Boolean,
    Int32,
    Uint32,
    Double,
    String,
};

enum class Lifecycle
{
    kHotReload,
    kInitOnly,
    kRequiresRestart,
};

// Rising priority: a source never writes over a higher one.
enum class Source
{
    kDefault,
    kTitle, // Reborn 0.4.8.7's app before the title launches (SDK 0.12's title layer): below every other source
    kConfig,
    kEnvironment,
    kCommandLine,
    kRuntime,
};

struct Constraints
{
    std::optional<double> min;
    std::optional<double> max;
    std::vector<std::string> allowed_values;
};

struct FlagEntry
{
    std::string name;
    FlagType type = FlagType::String;
    std::string category;
    std::function<bool(std::string_view)> setter;
    std::function<std::string()> getter;
    std::string default_value;
    Lifecycle lifecycle = Lifecycle::kHotReload;
    Constraints constraints;
    bool is_debug_only = false;
    Source source = Source::kDefault;
};

bool RegisterFlag(FlagEntry entry);
void UnregisterFlag(std::string_view name);

bool SetFlagByName(std::string_view name, std::string_view value);
// False only for a refused value. A value that a higher source keeps out gives true.
bool SetFlagFromCommandLine(std::string_view name, std::string_view value);
// At the title layer: a value from the config file, the environment, the command line or the program stays.
// False when there is no such setting or it refused the value; true when a higher source kept its own.
bool SetFlagAtTitle(std::string_view name, std::string_view value);
Source GetFlagSource(std::string_view name);
std::string GetFlagByName(std::string_view name);
// Good until the setting is taken out.
const FlagEntry *GetFlagInfo(std::string_view name);
// Every setting's name, and those of one category (the exact name), sorted. Reborn 0.4.8.7's diagnostics list them.
std::vector<std::string> ListFlags();
std::vector<std::string> ListFlagsByCategory(std::string_view category);
bool HasNonDefaultValue(std::string_view name);
// Gives a setting another default in our program than in Reborn's sources. A value of the config file, the environment
// or the command line stays. False when there is no such setting or it refused the value.
bool SetProgramDefault(std::string_view name, std::string_view value);

using ChangeCallback = std::function<void(std::string_view name, std::string_view value)>;
void RegisterChangeCallback(std::string_view name, ChangeCallback callback);

// The start of the program: the command line, REX_<NAME> of the environment, then the config file.
std::vector<std::string> Init(int argc, char **argv);
// Reborn 0.4.8.7's main: the words of the last Init that named no setting (the positional words; an option for a
// setting not yet registered waits for it instead, so none is passed on).
std::vector<std::string> UnparsedArgs();
// An option of the command line that has set nothing.
struct IdleOption
{
    std::string name; // without the "no-" of a bool's
    std::string value;
    std::string word;     // as it was given
    bool refused = false; // a setting has the name and does not take the value
};
// Those of the last Init in their order, without the ones that a setting registered since then has taken.
std::vector<IdleOption> IdleOptions();
// The config file's values for names no setting took are named in the log.
void FinalizeInit();
void ApplyEnvironment();
void LoadConfig(const std::filesystem::path &path); // config_file.cpp
// A key of the config file. One that no setting has yet waits for it.
void ApplyConfigValue(const std::string &name, const std::string &value);

template <typename T>
bool ParseValue(std::string_view text, T &out)
{
    if constexpr (std::is_same_v<T, bool>)
    {
        out = text == "true" || text == "1" || text == "yes"; // anything else is false
        return true;
    }
    else if constexpr (std::is_same_v<T, std::string>)
    {
        out = std::string(text);
        return true;
    }
    else if constexpr (std::is_same_v<T, double>)
    {
        const std::string copy(text);
        char *end = nullptr;
        const double value = std::strtod(copy.c_str(), &end);
        if (end == copy.c_str() || *end)
            return false;
        out = value;
        return true;
    }
    else
    {
        T value{};
        if (std::from_chars(text.data(), text.data() + text.size(), value).ec != std::errc())
            return false;
        out = value;
        return true;
    }
}

template <typename T>
std::string FormatValue(const T &value)
{
    if constexpr (std::is_same_v<T, bool>)
        return value ? "true" : "false";
    else if constexpr (std::is_same_v<T, std::string>)
        return value;
    else
        return std::to_string(value);
}

template <typename T>
constexpr FlagType TypeOf()
{
    if constexpr (std::is_same_v<T, bool>)
        return FlagType::Boolean;
    else if constexpr (std::is_same_v<T, std::int32_t>)
        return FlagType::Int32;
    else if constexpr (std::is_same_v<T, std::uint32_t>)
        return FlagType::Uint32;
    else if constexpr (std::is_same_v<T, double>)
        return FlagType::Double;
    else
        return FlagType::String;
}

// A value that does not parse gives T{}, as a missing setting does.
template <typename T>
T Query(std::string_view name)
{
    T value{};
    ParseValue(std::string_view(GetFlagByName(name)), value);
    return value;
}

class FlagRegistrar
{
public:
    explicit FlagRegistrar(FlagEntry entry);
    FlagRegistrar(FlagRegistrar &&other) noexcept : name_(std::move(other.name_)) { other.name_.clear(); }
    FlagRegistrar(const FlagRegistrar &) = delete;
    FlagRegistrar &operator=(const FlagRegistrar &) = delete;
    FlagRegistrar &operator=(FlagRegistrar &&) = delete;
    ~FlagRegistrar();

    FlagRegistrar &&range(double low, double high) &&;
    FlagRegistrar &&allowed(std::initializer_list<std::string> values) &&;
    FlagRegistrar &&lifecycle(Lifecycle value) &&;
    FlagRegistrar &&debug_only() &&;

private:
    void change(const std::function<void(FlagEntry &)> &what);

    std::string name_;
};

template <typename T>
FlagRegistrar MakeFlag(const char *name, T &(*storage)(), const T &initial, const char *category)
{
    FlagEntry entry;
    entry.name = name;
    entry.type = TypeOf<T>();
    entry.category = category;
    entry.setter = [storage](std::string_view text) { return ParseValue(text, storage()); };
    entry.getter = [storage] { return FormatValue(storage()); };
    entry.default_value = FormatValue(initial);
    return FlagRegistrar(std::move(entry));
}

} // namespace rex::cvar

#define REXCVAR_DECLARE(type, name) type &FLAGS_##name##_storage_()
#define REXCVAR_GET(name) (FLAGS_##name##_storage_())
#define REXCVAR_SET(name, value) (FLAGS_##name##_storage_() = (value))

// What a setting does stands in the source alone. No page of the program shows it, so the text is not in the program.
#define BF_REBORN_SETTING(type, name, value, category, description)                                        \
    type &FLAGS_##name##_storage_()                                                                        \
    {                                                                                                      \
        static type storage = (value);                                                                     \
        return storage;                                                                                    \
    }                                                                                                      \
    static auto bf_setting_##name =                                                                        \
        ::rex::cvar::MakeFlag<type>(#name, &FLAGS_##name##_storage_, type(value), category)

#define REXCVAR_DEFINE_BOOL(name, value, category, description)                                            \
    BF_REBORN_SETTING(bool, name, value, category, description)
#define REXCVAR_DEFINE_INT32(name, value, category, description)                                           \
    BF_REBORN_SETTING(std::int32_t, name, value, category, description)
#define REXCVAR_DEFINE_UINT32(name, value, category, description)                                          \
    BF_REBORN_SETTING(std::uint32_t, name, value, category, description)
#define REXCVAR_DEFINE_DOUBLE(name, value, category, description)                                          \
    BF_REBORN_SETTING(double, name, value, category, description)
#define REXCVAR_DEFINE_STRING(name, value, category, description)                                          \
    BF_REBORN_SETTING(std::string, name, value, category, description)

// Reborn 0.4.8.7's bridge from its own settings to the SDK's (its compat/cvar_bridge.h, same declarations). SDK 0.12
// keeps its own settings apart under new names; our layer keeps every setting in this one registry under SDK 0.10's
// names, so each call is a call above with the name as it is (settings_bridge.cpp).
namespace rex::cvar::bridge
{
std::string_view NewName(std::string_view old_name);
bool Set(std::string_view old_name, std::string_view value);
void SetTitleLaunched();
std::optional<std::string> Get(std::string_view old_name);
std::optional<std::string> Default(std::string_view old_name);
std::optional<std::string> DefaultOf(std::string_view name);
} // namespace rex::cvar::bridge
