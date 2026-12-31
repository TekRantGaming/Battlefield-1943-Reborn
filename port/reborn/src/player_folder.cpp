#include <bf/reborn/log.h>
#include <bf/reborn/player_folder.h>

#include <cstdlib>
#include <ctime>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <shlobj.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace bf::reborn
{
namespace
{

namespace fs = std::filesystem;

constexpr const char *kSettings = "bf1943-settings.txt"; // a folder with it is the folder of a player
constexpr const char *kComing = ".coming";               // files on their way here

std::string shown(const fs::path &file)
{
    const std::u8string text = file.u8string();
    return {text.begin(), text.end()};
}

// A file goes there and away again: no attribute and no list of rights says as surely who may write.
bool can_write(const fs::path &folder)
{
    std::error_code ignored;
    fs::create_directories(folder, ignored);
#if defined(_WIN32)
    const fs::path probe = folder / (L".may-write-" + std::to_wstring(GetCurrentProcessId()));
    const HANDLE file =
        CreateFileW(probe.c_str(), GENERIC_WRITE | DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    CloseHandle(file);
    return true;
#else
    const fs::path probe = folder / (".may-write-" + std::to_string(getpid()));
    const int file = open(probe.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (file < 0)
        return false;
    close(file);
    unlink(probe.c_str());
    return true;
#endif
}

// The environment first: a test gives a folder of its own.
fs::path account_folder()
{
    fs::path base;
#if defined(_WIN32)
    if (const wchar_t *given = _wgetenv(L"LOCALAPPDATA"); given && *given)
        base = given;
    else if (wchar_t known[MAX_PATH]; SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, known) == S_OK)
        base = known;
#else
    if (const char *given = std::getenv("XDG_DATA_HOME"); given && *given == '/')
        base = given;
    else if (const char *home = std::getenv("HOME"); home && *home == '/')
        base = fs::path(home) / ".local" / "share";
#endif
    return base.empty() ? base : base / "BF1943 Reborn" / "user";
}

// When the settings there were written last, 0 without any. A copy keeps the time.
long long written(const fs::path &folder)
{
    std::error_code error;
    const auto at = fs::last_write_time(folder / kSettings, error);
    return error ? 0 : static_cast<long long>(at.time_since_epoch().count());
}

// The number that a player gets at their first start; every copy of their files has it.
std::string player_of(const fs::path &folder)
{
    std::ifstream in(folder / kSettings, std::ios::binary);
    for (std::string line; std::getline(in, line);)
        if (line.rfind("player_id", 0) == 0)
        {
            const auto equals = line.find('=');
            const auto first = line.find_first_not_of(" \t", equals == std::string::npos ? equals : equals + 1);
            const auto last = line.find_last_not_of(" \t\r");
            return first == std::string::npos ? std::string() : line.substr(first, last + 1 - first);
        }
    return {};
}

// What goes along: not what is made again (the caches), nor what is of that place (the logs, what was set aside there).
bool goes_along(const fs::path &name)
{
    return name != "cache" && name != "logs" && name != "crashes" && name.extension() != ".log" && name != kComing &&
           shown(name).rfind("before ", 0) != 0;
}

// The settings must come, and there must be room. Any other file that cannot be read is left out: better than a player
// who begins anew.
void copy_all(const fs::path &from, const fs::path &to, std::error_code &error)
{
    std::error_code ignored;
    if (fs::is_directory(from, ignored))
    {
        fs::create_directory(to, error);
        std::error_code failed;
        for (auto it = fs::directory_iterator(from, failed); !failed && it != fs::directory_iterator(); it.increment(failed))
            if (!error && goes_along(it->path().filename()))
                copy_all(it->path(), to / it->path().filename(), error);
        return;
    }
    std::error_code failed;
    if (fs::copy_file(from, to, failed))
    {
        fs::permissions(to, fs::perms::owner_write, fs::perm_options::add, ignored);
        if (const auto time = fs::last_write_time(from, ignored); !ignored)
            fs::last_write_time(to, time, ignored);
        return;
    }
    if (from.filename() == kSettings || failed == std::errc::no_space_on_device)
        error = failed;
    else
        REXLOG_WARN("BF setup: {} left out: {}", shown(from), failed.message());
}

// All that the player has in the one folder takes the place of what is in the other. First it is copied beside it, whole;
// then what was there goes into a folder "before <time>", and nothing of it is deleted. The settings go first and come
// last, so a stop in the middle leaves a folder without settings, and the next start begins again. The folder that it
// comes from stays as it is.
bool take_along(const fs::path &from, const fs::path &to)
{
    std::error_code error, ignored;
    const fs::path coming = to / kComing;
    fs::remove_all(coming, ignored);
    copy_all(from, coming, error);
    if (error)
    {
        REXLOG_WARN("BF setup: the player's files of {} not taken along to {}: {}", shown(from), shown(to), error.message());
        fs::remove_all(coming, ignored);
        return false;
    }
    char when[32] = "";
    const std::time_t now = std::time(nullptr);
    std::strftime(when, sizeof when, "before %Y-%m-%d %H.%M.%S", std::localtime(&now));
    fs::path aside = to / when;
    for (int n = 2; fs::exists(aside, ignored); ++n)
        aside = to / (std::string(when) + " " + std::to_string(n));

    std::vector<std::pair<fs::path, fs::path>> moved;
    const auto move = [&](const fs::path &one, const fs::path &there) {
        if (error)
            return;
        fs::rename(one, there, error);
        if (!error)
            moved.emplace_back(one, there);
    };
    const auto names = [](const fs::path &folder) {
        std::error_code failed;
        std::vector<fs::path> found;
        for (const auto &entry : fs::directory_iterator(folder, failed))
            if (const fs::path name = entry.path().filename(); goes_along(name) && name != kSettings)
                found.push_back(name);
        return found;
    };
    const std::vector<fs::path> here = names(to);
    const bool settings = fs::exists(to / kSettings, ignored);
    if (settings || !here.empty())
        fs::create_directory(aside, error);
    if (settings)
        move(to / kSettings, aside / kSettings);
    for (const fs::path &name : here)
        move(to / name, aside / name);
    for (const fs::path &name : names(coming))
        move(coming / name, to / name);
    move(coming / kSettings, to / kSettings);
    if (error)
    {
        REXLOG_WARN("BF setup: the player's files of {} not taken along to {}: {}", shown(from), shown(to), error.message());
        for (auto it = moved.rbegin(); it != moved.rend(); ++it)
            fs::rename(it->second, it->first, ignored);
    }
    fs::remove_all(coming, ignored);
    fs::remove(aside, ignored); // only when it is empty
    if (error)
        return false;
    if (settings || !here.empty())
        REXLOG_INFO("BF setup: the player's files of {} taken along to {}; what was there is in {}", shown(from), shown(to),
                    shown(aside));
    else
        REXLOG_INFO("BF setup: the player's files of {} taken along to {}", shown(from), shown(to));
    return true;
}

// Which states of the one folder have been looked at for the other, beside the account's folder: "<1: of the program's
// folder> <its time> <the program's folder>". So nothing is taken along twice, and files that the player threw away stay
// away.
class Seen
{
  public:
    explicit Seen(const fs::path &account) : file_(account.parent_path() / "taken-along.txt")
    {
        std::ifstream in(file_, std::ios::binary);
        for (std::string line; std::getline(in, line);)
            if (!line.empty())
                lines_.push_back(line);
    }
    bool has(bool of_program, const fs::path &program, long long time) const
    {
        for (const std::string &line : lines_)
            if (line == start(of_program) + std::to_string(time) + " " + shown(program))
                return true;
        return false;
    }
    void add(bool of_program, const fs::path &program, long long time)
    {
        const std::string tail = " " + shown(program);
        std::erase_if(lines_, [&](const std::string &line) {
            return line.rfind(start(of_program), 0) == 0 && line.ends_with(tail) &&
                   line.find(' ', 2) == line.size() - tail.size();
        });
        lines_.push_back(start(of_program) + std::to_string(time) + tail);
        std::ofstream out(file_, std::ios::binary | std::ios::trunc);
        for (const std::string &line : lines_)
            out << line << '\n';
    }

  private:
    static std::string start(bool of_program)
    {
        return of_program ? "1 " : "2 ";
    }
    fs::path file_;
    std::vector<std::string> lines_;
};

// The player's files are to be in `to`, and `from` is the other of the two folders. The newer state of the same player
// wins. Of another player's files, those beside the program do: somebody put them there.
void bring(const fs::path &from, const fs::path &to, bool from_program)
{
    const long long theirs = written(from);
    if (!theirs)
        return;
    const fs::path &program = from_program ? from : to;
    Seen seen(from_program ? to : from);
    if (seen.has(from_program, program, theirs))
        return;
    const long long ours = written(to);
    const std::string one = player_of(from), other = player_of(to);
    const bool same = one.empty() || other.empty() || one == other;
    if ((!ours || (same ? theirs > ours : from_program)) && !take_along(from, to))
        return; // the next start tries again
    seen.add(from_program, program, theirs);
}

} // namespace

fs::path player_folder(const fs::path &beside, const fs::path &account)
{
    const bool other = !account.empty() && account != beside;
    std::error_code ignored;
    if (can_write(beside))
    {
        if (other && fs::exists(account, ignored))
            bring(account, beside, false);
        return beside;
    }
    if (!other || !can_write(account))
    {
        REXLOG_WARN("BF setup: nothing can be written in {}: settings, career and shaders last until the game ends",
                    shown(beside));
        return beside;
    }
    REXLOG_WARN("BF setup: nothing can be written in {}, so the player's folder is {}", shown(beside), shown(account));
    bring(beside, account, true);
    return account;
}

fs::path player_folder(const fs::path &beside)
{
    return player_folder(beside, account_folder());
}

} // namespace bf::reborn
