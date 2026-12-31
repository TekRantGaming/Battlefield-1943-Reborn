// The settings' registry.
//
// The rules are the old cvar system's (ReXGlue, see NOTICE.md), since saved settings, scripts and command lines
// depend on them:
// - a source never writes over a higher one: default, config file, environment, command line, program
// - a value for a setting that does not exist yet waits for it
// - the range and the allowed values hold for the config file and the program, not for the command line or the
//   environment
// command_line.cpp has the rules of the command line.

#include <bf/reborn/log_sink.h>
#include <bf/reborn/settings.h>

#include "command_line.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <memory>
#include <mutex>

namespace rex::cvar
{
namespace
{

struct Pending
{
    std::optional<std::string> config;
    std::optional<std::string> command_line;
};

struct Registry
{
    std::recursive_mutex mutex;
    std::map<std::string, std::unique_ptr<FlagEntry>, std::less<>> entries;
    std::map<std::string, Pending, std::less<>> pending;
    std::map<std::string, std::vector<ChangeCallback>, std::less<>> callbacks;
    std::vector<std::string> unparsed;
    std::vector<IdleOption> idle; // the last command line's, in its order
    bool started = false;
};

// Never freed: settings of other files take themselves out at exit.
Registry &registry()
{
    static Registry *all = new Registry;
    return *all;
}

void warn(const std::string &text)
{
    if (bf::reborn::log_wants(bf::reborn::LogLevel::warn))
        bf::reborn::log_line(bf::reborn::LogLevel::warn, "core", text);
}

FlagEntry *find(Registry &all, std::string_view name)
{
    const auto found = all.entries.find(name);
    return found == all.entries.end() ? nullptr : found->second.get();
}

bool apply_unchecked(FlagEntry &entry, std::string_view value, Source source)
{
    if (source < entry.source || !entry.setter(value))
        return false;
    entry.source = source;
    return true;
}

bool allowed_value(const FlagEntry &entry, std::string_view value)
{
    const Constraints &limits = entry.constraints;
    if ((limits.min || limits.max) && entry.type != FlagType::String && entry.type != FlagType::Boolean)
    {
        double number = 0;
        if (entry.type == FlagType::Double)
        {
            if (!ParseValue(value, number))
                return false;
        }
        else
        {
            std::int64_t whole = 0;
            if (!ParseValue(value, whole))
                return false;
            number = static_cast<double>(whole);
        }
        if ((limits.min && number < *limits.min) || (limits.max && number > *limits.max))
        {
            warn("Flag '" + entry.name + "': value " + std::string(value) + " is out of range");
            return false;
        }
    }
    if (!limits.allowed_values.empty() &&
        std::find(limits.allowed_values.begin(), limits.allowed_values.end(), value) == limits.allowed_values.end())
    {
        warn("Flag '" + entry.name + "': '" + std::string(value) + "' not in allowed values");
        return false;
    }
    return true;
}

enum class Applied
{
    kYes,
    kKeptOut,
    kRefused,
};

Applied set_from(std::string_view name, std::string_view value, Source source)
{
    Registry &all = registry();
    std::lock_guard lock(all.mutex);
    FlagEntry *entry = find(all, name);
    if (!entry)
        return Applied::kRefused;
    if (source < entry->source)
        return Applied::kKeptOut;
    if (!allowed_value(*entry, value) || !entry->setter(value))
        return Applied::kRefused;
    entry->source = source;
    if (const auto found = all.callbacks.find(name); found != all.callbacks.end())
    {
        const std::vector<ChangeCallback> calls = found->second;
        for (const ChangeCallback &call : calls)
            call(name, value);
    }
    return Applied::kYes;
}

std::optional<std::string> environment_value(const std::string &name)
{
    std::string variable = "REX_";
    for (const char c : name)
        variable += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (const char *value = std::getenv(variable.c_str()))
        return std::string(value);
    return std::nullopt;
}

} // namespace

bool RegisterFlag(FlagEntry entry)
{
    Registry &all = registry();
    std::lock_guard lock(all.mutex);
    if (find(all, entry.name))
    {
        warn("cvar: duplicate registration of '" + entry.name + "'; second registration ignored");
        return false;
    }
    const std::string name = entry.name;
    FlagEntry &kept = *(all.entries[name] = std::make_unique<FlagEntry>(std::move(entry)));
    if (!all.started)
        return true;

    // A late setting takes what waited for it, the lowest source first.
    const auto waited = all.pending.find(name);
    if (waited != all.pending.end() && waited->second.config)
        apply_unchecked(kept, *waited->second.config, Source::kConfig);
    if (const auto value = environment_value(name))
        apply_unchecked(kept, *value, Source::kEnvironment);
    if (waited != all.pending.end())
    {
        if (waited->second.command_line)
            apply_unchecked(kept, *waited->second.command_line, Source::kCommandLine);
        all.pending.erase(waited);
    }
    return true;
}

void UnregisterFlag(std::string_view name)
{
    Registry &all = registry();
    std::lock_guard lock(all.mutex);
    if (const auto found = all.entries.find(name); found != all.entries.end())
        all.entries.erase(found);
    if (const auto found = all.callbacks.find(name); found != all.callbacks.end())
        all.callbacks.erase(found);
}

bool SetFlagByName(std::string_view name, std::string_view value)
{
    return set_from(name, value, Source::kRuntime) == Applied::kYes;
}

bool SetFlagFromCommandLine(std::string_view name, std::string_view value)
{
    return set_from(name, value, Source::kCommandLine) != Applied::kRefused;
}

bool SetFlagAtTitle(std::string_view name, std::string_view value)
{
    return set_from(name, value, Source::kTitle) != Applied::kRefused;
}

Source GetFlagSource(std::string_view name)
{
    Registry &all = registry();
    std::lock_guard lock(all.mutex);
    const FlagEntry *entry = find(all, name);
    return entry ? entry->source : Source::kDefault;
}

std::string GetFlagByName(std::string_view name)
{
    Registry &all = registry();
    std::lock_guard lock(all.mutex);
    const FlagEntry *entry = find(all, name);
    return entry ? entry->getter() : std::string();
}

const FlagEntry *GetFlagInfo(std::string_view name)
{
    Registry &all = registry();
    std::lock_guard lock(all.mutex);
    return find(all, name);
}

std::vector<std::string> ListFlags()
{
    Registry &all = registry();
    std::lock_guard lock(all.mutex);
    std::vector<std::string> out;
    out.reserve(all.entries.size());
    for (const auto &[name, entry] : all.entries)
        out.push_back(name); // the map keeps them sorted
    return out;
}

std::vector<std::string> ListFlagsByCategory(std::string_view category)
{
    Registry &all = registry();
    std::lock_guard lock(all.mutex);
    std::vector<std::string> out;
    for (const auto &[name, entry] : all.entries)
    {
        if (entry->category == category)
            out.push_back(name);
    }
    return out;
}

bool HasNonDefaultValue(std::string_view name)
{
    Registry &all = registry();
    std::lock_guard lock(all.mutex);
    const FlagEntry *entry = find(all, name);
    return entry && entry->getter() != entry->default_value;
}

bool SetProgramDefault(std::string_view name, std::string_view value)
{
    Registry &all = registry();
    std::lock_guard lock(all.mutex);
    FlagEntry *entry = find(all, name);
    if (!entry)
        return false;
    if (entry->source == Source::kDefault && !entry->setter(value))
        return false;
    entry->default_value = value;
    return true;
}

void RegisterChangeCallback(std::string_view name, ChangeCallback callback)
{
    Registry &all = registry();
    std::lock_guard lock(all.mutex);
    all.callbacks[std::string(name)].push_back(std::move(callback));
}

std::vector<std::string> Init(int argc, char **argv)
{
    Registry &all = registry();
    std::lock_guard lock(all.mutex);
    std::vector<std::string> words;
    for (int i = 1; i < argc; ++i)
        words.emplace_back(argv[i]);
    const bf::reborn::CommandLine line =
        bf::reborn::read_command_line(words, [&all](std::string_view name) {
            const FlagEntry *entry = find(all, name);
            if (!entry)
                return bf::reborn::Option::none;
            return entry->type == FlagType::Boolean ? bf::reborn::Option::flag : bf::reborn::Option::value;
        });
    if (!line.error.empty())
        warn("cvar: command line refused: " + line.error);
    all.idle.clear();
    for (const auto &[name, value] : line.values)
        if (FlagEntry *entry = find(all, name))
            if (!apply_unchecked(*entry, value, Source::kCommandLine) && entry->source <= Source::kCommandLine)
                all.idle.push_back({name, value, "--" + name + "=" + value, true});

    std::vector<std::string> positional;
    for (const std::string &word : line.rest)
    {
        std::string_view view(word);
        if (!view.starts_with("--"))
        {
            positional.push_back(word);
            continue;
        }
        // It waits for a setting that comes later. "--name value" cannot be told from a positional word.
        view.remove_prefix(2);
        std::string value = "true";
        if (const std::size_t equals = view.find('='); equals != std::string_view::npos)
        {
            value = view.substr(equals + 1);
            view = view.substr(0, equals);
        }
        else if (view.starts_with("no-"))
        {
            view.remove_prefix(3);
            value = "false";
        }
        all.pending[std::string(view)].command_line = value;
        all.idle.push_back({std::string(view), value, word, false});
    }
    all.started = true;
    all.unparsed = positional;
    return positional;
}

std::vector<std::string> UnparsedArgs()
{
    Registry &all = registry();
    std::lock_guard lock(all.mutex);
    return all.unparsed;
}

std::vector<IdleOption> IdleOptions()
{
    Registry &all = registry();
    std::lock_guard lock(all.mutex);
    std::vector<IdleOption> out;
    for (const IdleOption &option : all.idle)
        if (option.refused || all.pending.contains(option.name))
            out.push_back(option);
    return out;
}

void FinalizeInit()
{
    Registry &all = registry();
    std::lock_guard lock(all.mutex);
    // As Reborn 0.4.8.7's own registry: a command line value may still wait for a setting registered later, so only
    // the config file's are named here. The program's start judges what is left of the command line (title_app.cpp).
    for (const auto &[name, waiting] : all.pending)
        if (waiting.config)
            warn("Config: unknown cvar '" + name + "'");
}

void ApplyEnvironment()
{
    Registry &all = registry();
    std::lock_guard lock(all.mutex);
    for (auto &[name, entry] : all.entries)
        if (const auto value = environment_value(name))
            if (!apply_unchecked(*entry, *value, Source::kEnvironment) && entry->source <= Source::kEnvironment)
                warn("Env: cannot read the value of " + name);
}

void ApplyConfigValue(const std::string &name, const std::string &value)
{
    Registry &all = registry();
    std::lock_guard lock(all.mutex);
    if (!find(all, name))
    {
        all.pending[name].config = value;
        return;
    }
    if (set_from(name, value, Source::kConfig) == Applied::kRefused)
        warn("Config: invalid value for cvar '" + name + "'");
}

FlagRegistrar::FlagRegistrar(FlagEntry entry)
{
    std::string name = entry.name;
    if (RegisterFlag(std::move(entry)))
        name_ = std::move(name);
}

FlagRegistrar::~FlagRegistrar()
{
    if (!name_.empty())
        UnregisterFlag(name_);
}

void FlagRegistrar::change(const std::function<void(FlagEntry &)> &what)
{
    if (name_.empty())
        return;
    Registry &all = registry();
    std::lock_guard lock(all.mutex);
    if (FlagEntry *entry = find(all, name_))
        what(*entry);
}

FlagRegistrar &&FlagRegistrar::range(double low, double high) &&
{
    change([=](FlagEntry &entry) {
        entry.constraints.min = low;
        entry.constraints.max = high;
    });
    return std::move(*this);
}

FlagRegistrar &&FlagRegistrar::allowed(std::initializer_list<std::string> values) &&
{
    const std::vector<std::string> kept(values);
    change([&](FlagEntry &entry) { entry.constraints.allowed_values = kept; });
    return std::move(*this);
}

FlagRegistrar &&FlagRegistrar::lifecycle(Lifecycle value) &&
{
    change([=](FlagEntry &entry) { entry.lifecycle = value; });
    return std::move(*this);
}

FlagRegistrar &&FlagRegistrar::debug_only() &&
{
    change([](FlagEntry &entry) { entry.is_debug_only = true; });
    return std::move(*this);
}

} // namespace rex::cvar
