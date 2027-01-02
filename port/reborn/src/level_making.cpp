// How a level of ours is made once and no more (level_making.h).
#include <bf/reborn/game_files.h>
#include <bf/reborn/level_making.h>
#include <bf/reborn/log.h>
#include <bf/reborn/player_file.h>
#include <bf/reborn/settings.h>
#include <bf/reborn/whole_files.h>

#include "platform/core/quiet_thread.h"

#include <xxhash.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <new>
#include <system_error>
#include <thread>
#include <utility>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

REXCVAR_DEFINE_STRING(levels_from, "", "Runtime",
                      "Another folder of made levels: a level that is there is taken from it, and one that is made here goes there too");

namespace bf::reborn::level_making
{

namespace fs = std::filesystem;
using namespace std::chrono_literals;

std::optional<std::uint64_t> testing::room;
std::chrono::milliseconds testing::patience = 100s; // less than a server may stand still (bf_server_hang_seconds)

// One level while it is made, by all threads that work at it.
struct Active
{
    std::string folder;
    fs::path game;
    std::atomic<int> part{0};
    std::atomic<bool> shown{false}, elsewhere{false}, awaited{false};
    std::mutex lock; // for what follows
    std::map<std::string, std::uint64_t> sums;
    std::function<void(int)> tell; // the other programs that wait
#if defined(_WIN32)
    std::vector<HANDLE> quiet;
    ~Active()
    {
        for (const HANDLE thread : quiet)
            CloseHandle(thread);
    }
#endif
};

namespace
{

constexpr const char *kGround = "terrain-00.fbrb", *kMaking = "making";
// A level with its ground, its picture and what is written beside it takes 60 to 95 MB. Nobody's disk is filled to its end for that.
constexpr std::uint64_t kRoom = std::uint64_t(300) << 20;
constexpr auto kLookAgain = 50ms;
constexpr auto kMemoryAgain = 60s;
constexpr auto kLeftBehind = 10min;

std::string utf8(const fs::path &path)
{
    const std::u8string text = path.generic_u8string();
    return {text.begin(), text.end()};
}

fs::path whole_name(const fs::path &path)
{
    std::error_code error;
    const fs::path whole = fs::absolute(path, error).lexically_normal();
    return error ? path.lexically_normal() : whole;
}

fs::path behind(fs::path file, const char *end)
{
    file += end;
    return file;
}

// What this run knows of a level.
struct Known
{
    std::mutex making; // one thread at a time makes it, and the others wait
    // The rest is under All::lock. What it was had with, and what it failed with: with other files of the game it is tried again.
    std::string good, failed;
    Trouble trouble;
    std::chrono::steady_clock::time_point failed_at{};
    std::uint32_t sum = 0;
    std::uint64_t size = 0, ground = 0;
    std::shared_ptr<Active> active;
};

struct All
{
    std::mutex lock;
    std::map<fs::path, std::shared_ptr<Known>> levels;
    std::vector<std::shared_ptr<Active>> made; // now
    std::vector<std::pair<fs::path, Kept>> kept; // the oldest first
    std::atomic<std::size_t> many_kept{0};       // of them: nearly always none, and every reader asks
    Disk disk = Disk::good;
    std::atomic<bool> serves{false};
};
All &all()
{
    static All &one = *new All; // a thread that makes ahead may outlive everything
    return one;
}

thread_local Pace g_pace;

std::shared_ptr<Known> known_of(const fs::path &archive)
{
    const std::lock_guard hold(all().lock);
    std::shared_ptr<Known> &known = all().levels[whole_name(archive)];
    if (!known)
        known = std::make_shared<Known>();
    return known;
}

// ---- threads that stay behind the others ----

void step_behind()
{
#if defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
#else
    thread_local bool done = false;
    if (!std::exchange(done, true))
        bf::step_back(10);
#endif
}

// This thread works at the level and stays behind, until somebody waits for it.
void quietly(Active &level)
{
    if (level.awaited)
        return;
    step_behind();
#if defined(_WIN32)
    HANDLE thread = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &thread, THREAD_SET_LIMITED_INFORMATION | THREAD_SET_INFORMATION, FALSE, 0))
        return;
    const std::lock_guard hold(level.lock);
    level.quiet.push_back(thread);
    if (level.awaited) // it came to that just now
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
#endif
}

void hurry_on(Known &known)
{
    std::shared_ptr<Active> level;
    {
        const std::lock_guard hold(all().lock);
        level = known.active;
    }
    if (!level || level->awaited.exchange(true))
        return;
#if defined(_WIN32)
    const std::lock_guard hold(level->lock);
    for (const HANDLE thread : level->quiet)
        SetThreadPriority(thread, THREAD_PRIORITY_NORMAL);
#endif
}

// ---- a file that one program at a time has ----

// The end of a program lets go of it, however it ends. It stays there, a few bytes: who would take it away could take it from under another one.
class Held
{
  public:
    enum class Got
    {
        yes,
        others,
        nobody, // nothing can be held there: no folder, no right to write, a disk without such a thing
    };

    Held() = default;
    Held(const Held &) = delete;
    Held &operator=(const Held &) = delete;
    ~Held() { let_go(); }

    Got take(const fs::path &file)
    {
        let_go();
#if defined(_WIN32)
        // Others may read it, and nobody else may write: this same call of another program fails.
        const HANDLE file_now = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file_now == INVALID_HANDLE_VALUE)
            return GetLastError() == ERROR_SHARING_VIOLATION ? Got::others : Got::nobody;
        file_ = file_now;
#else
        const int file_now = open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
        if (file_now < 0)
            return Got::nobody;
        if (flock(file_now, LOCK_EX | LOCK_NB) != 0)
        {
            const bool others = errno == EWOULDBLOCK || errno == EINTR;
            close(file_now);
            return others ? Got::others : Got::nobody;
        }
        file_ = file_now;
#endif
        return Got::yes;
    }

    // For whoever waits: how far it is.
    void say(int part)
    {
        const char text[2] = {char('0' + part), '\n'};
#if defined(_WIN32)
        DWORD done = 0;
        if (file_ != INVALID_HANDLE_VALUE && SetFilePointer(file_, 0, nullptr, FILE_BEGIN) != INVALID_SET_FILE_POINTER)
            WriteFile(file_, text, sizeof(text), &done, nullptr);
#else
        if (file_ >= 0 && pwrite(file_, text, sizeof(text), 0) < 0)
            return;
#endif
    }

    void let_go()
    {
#if defined(_WIN32)
        if (file_ != INVALID_HANDLE_VALUE)
            CloseHandle(std::exchange(file_, INVALID_HANDLE_VALUE));
#else
        if (file_ >= 0)
            close(std::exchange(file_, -1)); // the lock goes with it
#endif
    }

  private:
#if defined(_WIN32)
    HANDLE file_ = INVALID_HANDLE_VALUE;
#else
    int file_ = -1;
#endif
};

// Waits until it is ours. True: somebody else had it, so there may be a level now. `turn`: it is only one quiet maker's turn
// among several, for which nobody waits whose level is asked for.
bool take_after_others(Held &held, const fs::path &file, Active &level, bool turn)
{
    const auto until = std::chrono::steady_clock::now() + testing::patience;
    bool waited = false;
    while (held.take(file) == Held::Got::others)
    {
        if (!waited && !turn)
            REXLOG_INFO("levels: {} is made by another program now: this one waits for it", level.folder);
        waited = true;
        if (turn && level.awaited)
            break;
        if (std::chrono::steady_clock::now() > until)
        {
            REXLOG_WARN("levels: {}: the other program is not done after {} s: this one goes on by itself", level.folder,
                        std::chrono::duration_cast<std::chrono::seconds>(testing::patience).count());
            break;
        }
        note_making(); // the load does not stand (game_files.h)
        if (!turn)
        {
            level.elsewhere = level.shown = true;
            std::ifstream in(file);
            if (int part = 0; in >> part)
                level.part = std::clamp(part, 0, kParts - 1);
        }
        std::this_thread::sleep_for(kLookAgain);
    }
    level.elsewhere = false;
    return waited;
}

// ---- what a level was made of ----

std::string stamp_of(const Level &level)
{
    std::string out = level.recipe;
    std::replace(out.begin(), out.end(), '\n', ' ');
    for (const std::string &file : level.from)
    {
        // Its size and the time of its last change: another file of the same size has another time.
        std::error_code no_size, no_time;
        const std::uint64_t size = fs::file_size(level.game / file, no_size);
        const auto when = fs::last_write_time(level.game / file, no_time);
        out += std::format(" {} {}@{}", file, no_size ? 0 : size, no_time ? 0 : static_cast<long long>(when.time_since_epoch().count()));
    }
    return out;
}

// The first line of the file beside a level says what it was made of, the second has its sum. The level is good for nothing
// without the right one.
bool stamped(const fs::path &archive, const std::string &stamp, std::uint32_t &sum)
{
    std::ifstream in(behind(archive, ".stamp"), std::ios::binary);
    std::string first, second;
    if (!std::getline(in, first))
        return false;
    if (first.ends_with('\r'))
        first.pop_back();
    if (first != stamp)
        return false;
    sum = std::getline(in, second) ? static_cast<std::uint32_t>(std::strtoul(second.c_str(), nullptr, 16)) : 0;
    return true;
}

bool write_stamp(const fs::path &archive, const std::string &stamp, std::uint32_t sum)
{
    return write_player_file(behind(archive, ".stamp"), std::format("{}\n{:08x}\n", stamp, sum));
}

std::uint32_t sum_of(const Level &level, Active &made)
{
    const std::lock_guard hold(made.lock);
    std::uint64_t sum = XXH3_64bits(level.recipe.data(), level.recipe.size());
    for (const auto &[name, one] : made.sums)
    {
        sum = XXH3_64bits_withSeed(name.data(), name.size(), sum);
        sum = XXH3_64bits_withSeed(&one, sizeof(one), sum);
    }
    const auto out = static_cast<std::uint32_t>(sum ^ sum >> 32);
    return out ? out : 1; // none is for "not known"
}

bool has(const std::vector<fs::path> &list, const fs::path &file)
{
    return std::find(list.begin(), list.end(), file.lexically_normal()) != list.end();
}

Disk room_in(const fs::path &folder, std::uint64_t wanted)
{
    std::error_code error;
    fs::create_directories(folder, error);
    if (!fs::is_directory(folder, error))
        return Disk::refuses;
    std::uint64_t room = testing::room ? *testing::room : fs::space(folder, error).available;
#if defined(BF_DEV_TOOLS)
    if (const char *megabytes = std::getenv("BF_DEV_ROOM_FOR_LEVELS")) // a disk that is nearly full, without one (rush_levels.py)
        room = std::min<std::uint64_t>(room, std::strtoull(megabytes, nullptr, 10) << 20);
#endif
    return !error && room < wanted ? Disk::full : Disk::good;
}

void take_away(const Level &level)
{
    std::error_code ignored;
    fs::remove(behind(level.archive, ".stamp"), ignored);
    fs::remove(level.archive, ignored);
    if (level.ground)
        fs::remove(level.archive.parent_path() / kGround, ignored);
    forget(level.archive), forget(level.archive.parent_path() / kGround);
}

void good(const Level &level, Known &known, const std::string &stamp, std::uint32_t sum)
{
    std::error_code error;
    const auto size_of = [&](const fs::path &file) {
        const Kept in_memory = kept(file);
        const std::uint64_t size = in_memory ? in_memory->size() : fs::file_size(file, error);
        return in_memory || !error ? size : 0;
    };
    const std::uint64_t size = size_of(level.archive), ground = level.ground ? size_of(level.archive.parent_path() / kGround) : 0;
    const std::lock_guard hold(all().lock);
    known.good = stamp, known.sum = sum, known.size = size, known.ground = ground;
    known.failed.clear(), known.trouble = {};
}

// As it was had in this run: nobody took it away or cut it meanwhile. No look into it.
bool still_there(const fs::path &archive, std::uint64_t size, std::uint64_t ground)
{
    const auto as_was = [](const fs::path &file, std::uint64_t was) {
        if (const Kept in_memory = kept(file))
            return in_memory->size() == was;
        std::error_code error;
        return fs::is_regular_file(file, error) && fs::file_size(file, error) == was && !error;
    };
    return size && as_was(archive, size) && (!ground || as_was(archive.parent_path() / kGround, ground));
}

// The picture for the pause menu's map is broken, or was never written: it alone is made. A level is good without one.
void draw_again(const Level &level)
{
    std::error_code ignored;
    fs::remove(level.picture, ignored);
    fs::create_directories(level.picture.parent_path(), ignored);
    bool drawn = false;
    try
    {
        drawn = level.draw && level.draw() && fs::is_regular_file(level.picture, ignored);
    }
    catch (const std::exception &e)
    {
        REXLOG_WARN("levels: {}: its picture: {}", utf8(level.archive.parent_path().filename()), e.what());
    }
    REXLOG_INFO("levels: {}: the pause menu's picture was {}", utf8(level.archive.parent_path().filename()), drawn ? "made anew" : "broken, and none could be made");
    if (drawn)
        note_level(level.archive, {level.picture});
}

// From an earlier run, or just taken from another folder: with the right stamp, and with every byte as it was made.
bool standing(const Level &level, const std::string &stamp, Known &known)
{
    std::uint32_t sum = 0;
    if (!stamped(level.archive, stamp, sum))
        return false;
    const std::optional<Looked> looked = look_at_level(level.archive);
    const fs::path ground = level.archive.parent_path() / kGround;
    const auto whole = [&](const fs::path &file) { return has(looked->named, file) && !has(looked->broken, file); };
    if (!looked || !whole(level.archive) || (level.ground && !whole(ground)))
    {
        REXLOG_WARN("levels: {} is not as it was made: it is made anew", utf8(level.archive.parent_path().filename()));
        return false;
    }
    if (!level.picture.empty() && !whole(level.picture))
        draw_again(level);
    good(level, known, stamp, sum);
    return true;
}

// ---- from one folder of levels to another ----

bool second_name(const fs::path &from, const fs::path &to)
{
    std::error_code error;
    fs::create_directories(to.parent_path(), error);
    fs::remove(to, error);
    fs::create_hard_link(from, to, error);
    if (!error)
        return true;
    // Another disk, or one that knows no second names: a copy.
    const std::uint64_t size = fs::file_size(from, error);
    if (error || room_in(to.parent_path(), kRoom) != Disk::good)
        return false;
    const fs::path fresh = behind(to, ".copy.tmp");
    if (fs::copy_file(from, fresh, fs::copy_options::overwrite_existing, error) && fs::file_size(fresh, error) == size && put_in_place(fresh, to, error))
        return true;
    fs::remove(fresh, error);
    return false;
}

// All that belongs to the level, the stamp last. False: it is not there with this stamp, or not whole, or cannot be taken.
bool lend(const Level &level, const std::string &stamp, const fs::path &from, const fs::path &to)
{
    const fs::path levels = level.archive.parent_path().parent_path(), folder = level.archive.parent_path().filename();
    const fs::path name = folder / level.archive.filename();
    std::uint32_t sum = 0;
    if (!stamped(from / name, stamp, sum) || !level_whole(from / name))
        return false;
    std::error_code error;
    fs::remove(behind(to / name, ".stamp"), error);
    std::vector<fs::path> files{name, behind(name, ".whole")};
    if (level.ground)
        files.push_back(folder / kGround);
    if (!level.picture.empty())
        files.push_back(level.picture.lexically_relative(levels));
    for (const fs::path &file : files)
    {
        const fs::path there = (from / file).lexically_normal();
        if (!fs::exists(there, error) && !level.picture.empty() && file == files.back())
            continue; // it could not be drawn there. A level is good without it
        if (!second_name(there, (to / file).lexically_normal()))
            return false;
    }
    return write_stamp(to / name, stamp, sum);
}

// ---- and now it is made ----

Trouble trouble_from(const Level &level, std::string said, bool no_memory)
{
    try
    {
        for (const std::string &file : level.from)
            if (!whole_game_file(level.game / file))
                return {Reason::game_file, file, std::move(said)};
    }
    catch (const std::bad_alloc &)
    {
        no_memory = true;
    }
    return {no_memory ? Reason::memory : Reason::other, {}, std::move(said)};
}

Trouble run(const Level &level)
{
    std::string said;
    bool no_memory = false;
    try
    {
        if (level.make())
            return {};
        said = "its maker gave up, see above";
    }
    catch (const std::bad_alloc &)
    {
        said = "there is no memory left", no_memory = true;
    }
    catch (const std::exception &e)
    {
        said = e.what();
    }
    catch (...)
    {
        said = "something was thrown that says nothing";
    }
    return trouble_from(level, std::move(said), no_memory);
}

Trouble make(const Level &level, const std::string &stamp, Known &known, Active &active)
{
    const fs::path folder = level.archive.parent_path(), ground = folder / kGround;
    std::error_code error;
    // Only the stamp goes before. The level is replaced at the end, in one step: another program may read it.
    fs::remove(behind(level.archive, ".stamp"), error);
    forget(level.archive), forget(ground);
    if (!level.picture.empty())
        fs::create_directories(level.picture.parent_path(), error);
    Disk found = room_in(folder, kRoom);
    if (found != Disk::good && g_pace.disk_only)
        return {Reason::disk, {}, found == Disk::full ? "less than 300 MB are free" : "there is no such folder"};
    const auto say = [&found] {
        const std::lock_guard hold(all().lock);
        all().disk = found;
    };
    say(); // the page that waits says it meanwhile
    for (int once_more = 0;; ++once_more)
    {
        Trouble trouble;
        {
            std::optional<InMemory> memory;
            if (found != Disk::good && serves())
                memory.emplace();
            trouble = run(level);
        }
        if (trouble)
        {
            take_away(level);
            if (g_pace.disk_only && trouble.reason == Reason::other)
                trouble.reason = Reason::disk; // perhaps: who asks for it later finds out
            return trouble;
        }
        if (kept(level.archive) || (level.ground && kept(ground)))
        {
            // Not on the disk, all of it or a part: no stamp, so that the next run makes it anew.
            if (found == Disk::good)
                found = room_in(folder, kRoom) == Disk::full ? Disk::full : Disk::refuses;
            REXLOG_WARN("levels: {} could not be kept on the disk ({}): it is played out of memory, and made again in the next run", active.folder,
                        found == Disk::full ? "it is full" : "nothing can be written into " + utf8(folder));
            break;
        }
        // Whoever makes a file says what it is (whole_files.h). One that cannot be read back is not whole.
        std::vector<fs::path> others;
        if (!level.picture.empty() && fs::is_regular_file(level.picture, error))
            others.push_back(level.picture);
        if (note_level(level.archive, others))
        {
            if (!write_stamp(level.archive, stamp, sum_of(level, active)))
                REXLOG_WARN("levels: {} has no stamp: the next run makes it anew", active.folder);
            found = Disk::good;
            break;
        }
        if (once_more || !serves())
        {
            take_away(level);
            return {g_pace.disk_only ? Reason::disk : Reason::other, {}, "what was written is not whole on the disk"};
        }
        REXLOG_WARN("levels: {} is not whole on the disk after it was written: once more, for the memory", active.folder);
        found = Disk::refuses;
    }
    say();
    good(level, known, stamp, sum_of(level, active));
    return {};
}

} // namespace

std::string words(const Trouble &trouble)
{
    switch (trouble.reason)
    {
    case Reason::none:
        return {};
    case Reason::game_file:
        return std::format("A file of your game is missing or damaged: {}.", trouble.file);
    case Reason::memory:
        return "Your PC does not have enough free memory for this map.";
    case Reason::disk:
        return "The disk is full, or your game cannot write into its folder.";
    case Reason::other:
        break;
    }
    return "Your game could not build the map from its game files.";
}

std::string packed(const Trouble &trouble)
{
    return std::format("{} {}", static_cast<int>(trouble.reason), trouble.file);
}

Trouble unpacked(const std::string &text)
{
    const int reason = std::atoi(text.c_str());
    if (reason <= 0 || reason > static_cast<int>(Reason::other))
        return {};
    const std::size_t space = text.find(' ');
    return {static_cast<Reason>(reason), space == std::string::npos ? std::string() : text.substr(space + 1), {}};
}

bool have(const Level &level)
{
    const std::string stamp = stamp_of(level);
    const std::shared_ptr<Known> known = known_of(level.archive);
    std::unique_lock one(known->making, std::try_to_lock);
    if (!one)
    {
        if (!g_pace.quiet)
            hurry_on(*known);
        one.lock();
    }
    {
        std::unique_lock hold(all().lock);
        // The game asks twice for each file, and a file that is broken stays so. Memory may be there again a minute later.
        if (known->failed == stamp && (known->trouble.reason != Reason::memory || std::chrono::steady_clock::now() - known->failed_at < kMemoryAgain))
            return false;
        const std::uint64_t size = known->size, ground = known->ground;
        const bool was_good = known->good == stamp;
        hold.unlock();
        if (was_good && still_there(level.archive, size, ground))
            return true;
        hold.lock();
        known->good.clear(), known->failed.clear();
    }

    const auto active = std::make_shared<Active>();
    active->folder = utf8(level.archive.parent_path().filename());
    active->game = whole_name(level.game);
    active->awaited = !g_pace.quiet;
    struct Shown
    {
        std::shared_ptr<Active> level;
        std::shared_ptr<Known> known;
        std::shared_ptr<Active> before;
        ~Shown()
        {
            g_pace.level = std::move(before);
            {
                const std::lock_guard hold(all().lock);
                std::erase(all().made, level);
                known->active.reset();
            }
            if (g_pace.quiet)
                step_behind(); // when it was hurried on
        }
    } shown{active, known, std::exchange(g_pace.level, active)};
    {
        const std::lock_guard hold(all().lock);
        all().made.push_back(active);
        known->active = active;
    }
    if (g_pace.quiet)
        quietly(*active);

    if (standing(level, stamp, *known))
        return true;

    const fs::path folder = level.archive.parent_path(), levels = folder.parent_path();
    std::error_code error;
    fs::create_directories(folder, error);
    const fs::path shared = lender();
    const bool lends = !shared.empty() && whole_name(shared) != whole_name(levels);
    // A maker whom nobody waits for takes its turn among all of them first: one level takes a gigabyte of memory while it is made.
    // Then one maker at a time for this level: its own folder, then the one that is shared, in this order everywhere.
    Held turn, own, theirs;
    if (g_pace.quiet)
        take_after_others(turn, (lends ? shared : levels) / kMaking, *active, true);
    if (take_after_others(own, folder / kMaking, *active, false) && standing(level, stamp, *known))
        return true;
    if (lends)
    {
        fs::create_directories(shared / folder.filename(), error);
        take_after_others(theirs, shared / folder.filename() / kMaking, *active, false);
        if (lend(level, stamp, shared, levels) && standing(level, stamp, *known))
        {
            REXLOG_INFO("levels: {} was made before: taken from {}", active->folder, utf8(shared));
            return true;
        }
    }
    {
        const std::lock_guard hold(active->lock);
        active->tell = [&own, &theirs](int part) { own.say(part), theirs.say(part); };
        active->tell(0);
    }
    active->part = 0, active->shown = true;

    const auto began = std::chrono::steady_clock::now();
    Trouble trouble;
    try
    {
        trouble = make(level, stamp, *known, *active);
    }
    catch (const std::exception &e) // its own small things, with no memory for them
    {
        trouble = {Reason::memory, {}, e.what()};
    }
    const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
    {
        const std::lock_guard hold(active->lock);
        active->tell = nullptr;
    }
    if (trouble.reason == Reason::disk)
    {
        REXLOG_WARN("levels: {} is not made ahead: {}. It is made when somebody plays it", active->folder, trouble.said);
        return false;
    }
    if (trouble)
    {
        REXLOG_ERROR("levels: {} cannot be had: {} ({})", active->folder, words(trouble), trouble.said);
        const std::lock_guard hold(all().lock);
        known->failed = stamp, known->trouble = trouble, known->failed_at = std::chrono::steady_clock::now();
        return false;
    }
    REXLOG_INFO("levels: {} made in {} ms", active->folder, took);
    if (lends && !kept(level.archive) && lend(level, stamp, levels, shared))
        REXLOG_INFO("levels: {} is in {} too now", active->folder, utf8(shared));
    return true;
}

Trouble trouble_of(const fs::path &archive)
{
    const std::shared_ptr<Known> known = known_of(archive);
    const std::lock_guard hold(all().lock);
    return known->trouble;
}

bool ready(const fs::path &archive)
{
    const std::shared_ptr<Known> known = known_of(archive);
    std::uint64_t size = 0, ground = 0;
    {
        const std::lock_guard hold(all().lock);
        if (known->good.empty())
            return false;
        size = known->size, ground = known->ground;
    }
    return still_there(archive, size, ground);
}

std::uint32_t sum_of(const fs::path &archive)
{
    const std::shared_ptr<Known> known = known_of(archive);
    const std::lock_guard hold(all().lock);
    return known->good.empty() ? 0 : known->sum;
}

Reads::Reads(const fs::path &archive)
{
    if (!g_pace.level)
        return;
    const fs::path name = whole_name(archive).lexically_relative(g_pace.level->game);
    if (name.empty() || *name.begin() == "..")
        return; // a file of ours
    note_making();
    file_ = utf8(name);
    std::transform(file_.begin(), file_.end(), file_.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    level_ = g_pace.level;
}

void Reads::entry(std::string_view name, const std::uint8_t *data, std::size_t size)
{
    // What stands where, and how the ground lies. A picture or a sound may be another one on both sides of a match.
    if (!name.ends_with(".dbx") && !name.ends_with("heightfield-000.res"))
        return;
    sum_ = XXH3_64bits_withSeed(name.data(), name.size(), sum_);
    sum_ = XXH3_64bits_withSeed(data, size, sum_);
}

Reads::~Reads()
{
    if (!level_)
        return;
    const std::lock_guard hold(level_->lock);
    level_->sums[file_] = sum_;
}

Making now()
{
    const std::lock_guard hold(all().lock);
    const Active *found = nullptr;
    for (const std::shared_ptr<Active> &one : all().made)
        if (one->shown && (!found || (one->awaited && !found->awaited)))
            found = one.get();
    if (!found)
        return {};
    return {found->folder, static_cast<Part>(found->part.load()), found->elsewhere, found->awaited};
}

void part(Part part)
{
    if (!g_pace.level)
        return;
    note_making(); // no file of the game is opened meanwhile, and nothing stands (game_files.h)
    Active &level = *g_pace.level;
    level.part = static_cast<int>(part);
    const std::lock_guard hold(level.lock);
    if (level.tell)
        level.tell(static_cast<int>(part));
}

Pace pace()
{
    return g_pace;
}

void keep_pace(const Pace &pace)
{
    g_pace = pace;
    if (pace.quiet && pace.level)
        quietly(*pace.level);
}

Quiet::Quiet(bool disk_only)
{
    g_pace.quiet = true, g_pace.disk_only = disk_only;
    step_behind();
}

Quiet::~Quiet()
{
    g_pace.quiet = g_pace.disk_only = false;
#if defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
#endif
}

void hurry(const fs::path &archive)
{
    hurry_on(*known_of(archive));
}

fs::path lender()
{
    const std::string folder = REXCVAR_GET(levels_from);
    return folder.empty() ? fs::path() : fs::path(std::u8string(folder.begin(), folder.end()));
}

std::optional<Part> made_elsewhere(const fs::path &levels, const std::string &folder)
{
    const fs::path file = levels / folder / kMaking;
#if defined(_WIN32)
    const HANDLE look = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (look != INVALID_HANDLE_VALUE)
    {
        CloseHandle(look);
        return std::nullopt;
    }
    if (GetLastError() != ERROR_SHARING_VIOLATION)
        return std::nullopt;
#else
    const int look = open(file.c_str(), O_RDONLY | O_CLOEXEC);
    if (look < 0)
        return std::nullopt;
    const bool free = flock(look, LOCK_SH | LOCK_NB) == 0;
    close(look);
    if (free)
        return std::nullopt;
#endif
    int part = 0;
    std::ifstream in(file);
    in >> part;
    return static_cast<Part>(std::clamp(part, 0, kParts - 1));
}

Disk disk()
{
    const std::lock_guard hold(all().lock);
    return all().disk;
}

void can_serve() { all().serves = true; }
bool serves() { return all().serves && !g_pace.disk_only; }
bool memory_only() { return g_pace.memory && serves(); }

void keep(const fs::path &file, std::vector<std::uint8_t> bytes)
{
    Kept made = std::make_shared<const std::vector<std::uint8_t>>(std::move(bytes));
    const fs::path name = whole_name(file);
    const std::lock_guard hold(all().lock);
    std::erase_if(all().kept, [&](const auto &one) { return one.first == name; });
    all().kept.emplace_back(name, std::move(made));
    // A level is 60 to 90 MB, and a long evening on a full disk has many. The newest four with their grounds are enough: one that is gone
    // is made again, and the game keeps what it has open.
    while (all().kept.size() > 8)
        all().kept.erase(all().kept.begin());
    all().many_kept = all().kept.size();
}

Kept kept(const fs::path &file)
{
    if (!all().many_kept)
        return nullptr;
    const fs::path name = whole_name(file);
    const std::lock_guard hold(all().lock);
    for (const auto &[path, bytes] : all().kept)
        if (path == name)
            return bytes;
    return nullptr;
}

void forget(const fs::path &file)
{
    if (!all().many_kept)
        return;
    const fs::path name = whole_name(file);
    const std::lock_guard hold(all().lock);
    std::erase_if(all().kept, [&](const auto &one) { return one.first == name; });
    all().many_kept = all().kept.size();
}

InMemory::InMemory() : before_(std::exchange(g_pace.memory, true)) {}
InMemory::~InMemory() { g_pace.memory = before_; }

// ---- what lies on the disk ----

namespace
{

// A level's files by their names: ours are taken away and nothing else, whatever somebody put beside them.
bool is_ours(const std::string &name)
{
    return name.starts_with("reduced-level-00.fbrb") || name.starts_with(kGround) || name == kMaking;
}

bool left_behind(const fs::path &file)
{
    std::error_code error;
    const fs::path end = file.extension();
    if ((end != ".tmp" && end != ".first" && end != ".new") || !fs::is_regular_file(file, error))
        return false;
    const auto when = fs::last_write_time(file, error);
    return !error && fs::file_time_type::clock::now() - when > kLeftBehind;
}

// The files of a level's folder that are ours, then the folder if it is empty.
void take_folder(const fs::path &folder)
{
    std::vector<fs::path> files;
    std::error_code error;
    for (fs::directory_iterator at(folder, error), end; !error && at != end; at.increment(error))
        if (std::error_code none; at->is_regular_file(none) && is_ours(utf8(at->path().filename())))
            files.push_back(at->path());
    // The stamp first: whatever stays is no level any more.
    std::stable_partition(files.begin(), files.end(), [](const fs::path &file) { return file.extension() == ".stamp"; });
    for (const fs::path &file : files)
        fs::remove(file, error);
    fs::remove(folder, error);
}

std::vector<fs::path> folders_in(const fs::path &levels)
{
    std::vector<fs::path> out;
    std::error_code error;
    for (fs::directory_iterator at(levels, error), end; !error && at != end; at.increment(error))
        if (std::error_code none; at->is_directory(none) && !at->is_symlink(none))
            out.push_back(at->path());
    return out;
}

} // namespace

Making others_make(const fs::path &levels)
{
    for (const fs::path &folder : folders_in(levels))
        if (const std::string name = utf8(folder.filename()); const std::optional<Part> part = made_elsewhere(levels, name))
            return {name, *part, true, true};
    return {};
}

void clean(const fs::path &cache, const std::function<bool(const std::string &)> &known)
{
    std::vector<fs::path> looked = folders_in(cache / "levels");
    looked.push_back(cache / "extracted" / "minimap");
    std::uint64_t bytes = 0;
    std::error_code error;
    for (const fs::path &folder : looked)
    {
        std::vector<fs::path> old;
        for (fs::directory_iterator at(folder, error), end; !error && at != end; at.increment(error))
            if (left_behind(at->path()))
                old.push_back(at->path());
        for (const fs::path &file : old)
        {
            const std::uint64_t size = fs::file_size(file, error);
            if (fs::remove(file, error))
                bytes += size;
        }
    }
    if (bytes)
        REXLOG_INFO("levels: {} MB taken away that a program left behind when it ended in the middle of a level", (bytes + 999'999) / 1'000'000);
    looked.pop_back();
    for (const fs::path &folder : looked)
        if (const std::string name = utf8(folder.filename()); !known(name))
        {
            REXLOG_INFO("levels: {} is none of this version's: taken away", name);
            take_folder(folder);
        }
}

std::uint64_t taken(const std::vector<fs::path> &caches)
{
    double bytes = 0;
    for (const fs::path &cache : caches)
        for (const fs::path &folder : folders_in(cache / "levels"))
        {
            std::error_code error;
            for (fs::directory_iterator at(folder, error), end; !error && at != end; at.increment(error))
            {
                std::error_code none;
                if (!at->is_regular_file(none) || !is_ours(utf8(at->path().filename())))
                    continue;
                // Every name of a file has its share of it.
                const std::uint64_t size = fs::file_size(at->path(), none);
                const std::uintmax_t names = fs::hard_link_count(at->path(), none);
                if (!none && names)
                    bytes += double(size) / double(names);
            }
        }
    return static_cast<std::uint64_t>(bytes + 0.5);
}

void clear(const std::vector<fs::path> &caches, const std::string &but)
{
    for (const fs::path &cache : caches)
        for (const fs::path &folder : folders_in(cache / "levels"))
            if (utf8(folder.filename()) != but)
                take_folder(folder);
}

void testing::forget_all()
{
    const std::lock_guard hold(all().lock);
    all().levels.clear(), all().kept.clear(), all().many_kept = 0, all().disk = Disk::good;
}

} // namespace bf::reborn::level_making
