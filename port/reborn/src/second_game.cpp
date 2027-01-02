// What a second game of ours is started with (second_game.h).
#if defined(BF_REBORN_LAYER)

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <shellapi.h>
#else
#include <unistd.h>
#endif

#include "second_game.h"

#include <bf/reborn/cache_keeper.h>
#include <bf/reborn/settings.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <string_view>

REXCVAR_DECLARE(std::string, user_data_root);

namespace bf::reborn::second_game
{

namespace fs = std::filesystem;
using namespace std::chrono_literals;

std::string variable(const char *name)
{
    const char *const value = std::getenv(name);
    return value ? value : "";
}

std::string utf8(const fs::path &path)
{
    const std::u8string text = path.u8string();
    return {text.begin(), text.end()};
}

// This program's own command line.
static std::vector<std::string> own_words()
{
    std::vector<std::string> out;
#if defined(_WIN32)
    int count = 0;
    if (wchar_t **const words = CommandLineToArgvW(GetCommandLineW(), &count))
    {
        for (int i = 1; i < count; ++i)
            out.push_back(utf8(fs::path(words[i])));
        LocalFree(words);
    }
#else
    std::ifstream file("/proc/self/cmdline", std::ios::binary);
    std::string word;
    for (bool first = true; std::getline(file, word, '\0'); first = false)
        if (!first)
            out.push_back(word);
#endif
    return out;
}

std::vector<std::string> words()
{
    std::vector<std::string> out;
    for (const std::string &word : own_words())
    {
        const std::string_view name = std::string_view(word).substr(0, word.find('='));
        static constexpr std::array kOwn{"--user_data_root", "--cache_root",    "--log_file",         "--fullscreen", "--window_start",
                                         "--window_width",   "--window_height", "--bf_dev_auto_direct", "--monitor",    "--levels_from"};
        if (std::find(kOwn.begin(), kOwn.end(), name) == kOwn.end())
            out.push_back(word);
    }
    return out;
}

std::vector<std::string> hidden_words(const fs::path &folder)
{
    // The levels that a PC makes for itself are made once, and the first game's folder has them for all (level_making.h).
    return {"--user_data_root=" + utf8(folder), "--cache_root=" + utf8(folder / "cache"), "--log_file=" + utf8(folder / "bf1943.log"),
            "--levels_from=" + utf8(fs::path(REXCVAR_GET(user_data_root)) / "cache" / "levels"),
            "--fullscreen=false", "--window_start=hidden", "--window_width=640", "--window_height=360"};
}

bool drops(const std::string &name)
{
    static constexpr std::array kBoth{"BF_DEV_SCRIPTED", "BF_DEV_NO_OPEN", "BF_LOOPBACK_ONLY", "BF_LOOPBACK_ADDR",
                                      "BF_DEV_MIC_FILE", "BF_NEWS_NO_VIDEO", "BF_CRASH_MEMORY", "BF_SPLIT_PADS"};
    return name.starts_with("BF_") && std::find(kBoth.begin(), kBoth.end(), name) == kBoth.end();
}

std::vector<std::pair<std::string, std::string>> told_by_test(std::string_view prefix)
{
    std::vector<std::pair<std::string, std::string>> out;
#if defined(_WIN32)
    char **const all = _environ;
#else
    char **const all = environ;
#endif
    for (int i = 0; all && all[i]; ++i)
    {
        const std::string_view line = all[i];
        if (const std::size_t at = line.find('='); line.starts_with(prefix) && at != std::string_view::npos)
            out.emplace_back("BF_" + std::string(line.substr(prefix.size(), at - prefix.size())), std::string(line.substr(at + 1)));
    }
    return out;
}

// ---- its folder ----

// The first game's pictures, sounds and fonts are taken as they are. What a game goes on writing is a copy, made anew when the
// first game's has grown.
static void lend(const fs::path &from, const fs::path &to, bool copy)
{
    std::error_code error;
    if (fs::exists(to, error) && (!copy || fs::file_size(to, error) >= fs::file_size(from, error)))
        return;
    fs::create_directories(to.parent_path(), error);
    if (!copy)
    {
        fs::create_hard_link(from, to, error);
        if (!error)
            return;
    }
    fs::copy_file(from, to, fs::copy_options::overwrite_existing, error);
}

// What a game unpacks once and only reads from then on.
static constexpr std::array kUnpacked{"extracted", "projects", "christmas", "levels"};

// Whether the first game's unpacked files are whole. At the very first start, and at the first one after an update, it works
// at them for some seconds, and a second game that starts meanwhile would make all of them once more.
bool unpacked(const fs::path &cache)
{
    static const auto kSince = std::chrono::steady_clock::now(); // the first look, soon after the program's start
    const auto age = std::chrono::steady_clock::now() - kSince;
    if (age < 3s)
        return false;
    if (age > 30s)
        return true;
    std::error_code error;
    if (!fs::exists(cache / kUnpacked[0], error))
        return false;
    const auto rest = fs::file_time_type::clock::now() - 4s;
    for (const char *part : kUnpacked)
        for (fs::recursive_directory_iterator at(cache / part, fs::directory_options::skip_permission_denied, error), end; !error && at != end;
             at.increment(error))
            if (std::error_code none; at->is_regular_file(none) && at->last_write_time(none) > rest)
                return false;
    return true;
}

void lend_cache(const fs::path &from, const fs::path &to)
{
    std::error_code error;
    for (fs::recursive_directory_iterator at(from, fs::directory_options::skip_permission_denied, error), end; at != end;
         at.increment(error))
    {
        if (error)
            return;
        std::error_code ours;
        if (!at->is_regular_file(ours))
            continue;
        const fs::path name = fs::relative(at->path(), from, ours);
        if (ours || name.empty())
            continue;
        if (keepers_own(*name.begin()))
            continue;
        if (name.extension() == ".tmp" || name.filename() == "making")
            continue; // a file that is written now, and the one that only the maker of a level has (level_making.h)
        const std::string part = utf8(*name.begin());
        lend(at->path(), to / name, std::find(kUnpacked.begin(), kUnpacked.end(), part) == kUnpacked.end());
    }
}

Lines read_lines(const fs::path &file)
{
    Lines out;
    std::ifstream in(file, std::ios::binary);
    for (std::string line; std::getline(in, line);)
    {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.pop_back();
        const std::size_t at = line.find(" = ");
        if (at != std::string::npos && line[0] != '#')
            out[line.substr(0, at)] = line.substr(at + 3);
        else if (line.ends_with(" =") && line[0] != '#')
            out[line.substr(0, line.size() - 2)] = "";
    }
    return out;
}

bool who_line(std::string_view key)
{
    return key.starts_with("player_") || key.starts_with("career_") || key.starts_with("account_") || key == "clan_tag";
}

void write_lines(const fs::path &file, const Lines &lines)
{
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << "# Battlefield 1943 PC settings (our menu)\n";
    for (const auto &[key, value] : lines)
        out << key << " = " << value << '\n';
}

} // namespace bf::reborn::second_game
#endif
