#include <bf/reborn/cache_keeper.h>
#include <bf/reborn/cache_list.h>
#include <bf/reborn/log.h>
#include <bf/reborn/player_file.h>

#include "platform/core/thread_name.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace bf::reborn
{

std::string testing::pc_start;
std::uint64_t testing::cache_room = 0;

namespace
{

namespace fs = std::filesystem;

constexpr const char *kNote = "bf1943-on-disk.txt"; // it is written over, so a name that nobody else gives a file
constexpr const char *kBefore = "bf1943-before";
constexpr std::uint64_t kSpareRoom = 200'000'000; // for all else that a start writes
constexpr auto kEvery = std::chrono::seconds(30);
constexpr auto kBusy = std::chrono::seconds(1);

struct File
{
    std::uint64_t size = 0;
    std::int64_t changed = 0;
    bool operator==(const File &) const = default;
};
using Files = std::map<std::u8string, File>; // by the path inside of the cache, with '/'

struct Note
{
    std::string start;  // of the PC, in which it was written
    bool ended = false; // the run came to its end, and everything there was in the list
    bool old = false;   // files are there from before there were notes
    Files files;
    bool read = false;
};

struct Keeper
{
    std::mutex lock;
    std::condition_variable wake, done;
    fs::path cache;
    bool (*busy)() = nullptr;
    bool runs = false, ends = false;
    std::atomic<bool> old{false}; // files are there from before there were notes, and they had no turn yet
    bool aside = false;           // they have it now
    bool told_old = false;        // what the note says of it; the thread's own
    bool falls = false, asked = false, good = false; // for tests
    std::uint64_t looks = 0;
    std::size_t taken = 0, others = 0;
    bool fell = false;          // the run before
    fs::file_time_type noted{}; // when it wrote its last note
    Files known; // the thread's own while it runs
};

// Never destroyed: the program may end while the thread waits for the disk.
Keeper &keeper()
{
    static Keeper *const made = new Keeper;
    return *made;
}

std::string pc_start()
{
    return testing::pc_start.empty() ? testing::this_pc_start() : testing::pc_start;
}

std::string_view bytes_of(const std::u8string &name)
{
    return {reinterpret_cast<const char *>(name.data()), name.size()};
}

// The files of the list that can be made again. It looks into the list's folders alone, never below them, so a cache that
// is set to a folder full of other things costs nothing. The size and the time are the folder's own words: a read for each
// folder and none for a file. `others`: how many files lie there that are not ours.
Files files_of(const fs::path &cache, std::size_t *others = nullptr)
{
    Files found;
    std::set<std::string_view> seen;
    for (const CacheKind &kind : cache_kinds())
    {
        if (!seen.insert(kind.folder).second)
            continue;
        std::error_code error;
        fs::directory_iterator at(cache / kind.folder, fs::directory_options::skip_permission_denied, error), end;
        for (; !error && at != end; at.increment(error))
        {
            std::error_code ignored;
            if (at->is_symlink(ignored) || !at->is_regular_file(ignored))
                continue;
            if (kind.folder.empty() && at->path().stem() == fs::path(kNote).stem())
                continue; // the note, and one that is just being written
            std::u8string name(kind.folder.begin(), kind.folder.end());
            if (!name.empty())
                name += u8'/';
            // Ours have plain letters. Other names are not even turned into another writing: Windows allows some that cannot.
            const fs::path file_name = at->path().filename();
            const bool plain = std::ranges::all_of(file_name.native(), [](auto c) { return c > 0 && c < 0x80; });
            if (plain)
                for (const auto c : file_name.native())
                    name += static_cast<char8_t>(c);
            const CacheKind *const ours = plain ? cache_kind(bytes_of(name)) : nullptr;
            if (!ours && others)
                ++*others;
            if (!ours || ours->again.empty())
                continue;
            File file;
            file.size = at->file_size(ignored);
            file.changed = at->last_write_time(ignored).time_since_epoch().count();
            if (!ignored)
                found.emplace(std::move(name), file);
        }
    }
    return found;
}

Note read_note(const fs::path &cache)
{
    Note note;
    std::ifstream in(cache / kNote, std::ios::binary);
    std::string text(std::istreambuf_iterator<char>(in), {});
    // The last line says that all of it is there.
    if (!text.ends_with("end\n") && !text.ends_with("end\r\n"))
        return note;
    std::string_view rest = text;
    const auto line = [&rest] {
        const std::size_t end = rest.find('\n');
        std::string_view one = rest.substr(0, end);
        rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
        if (one.ends_with('\r'))
            one.remove_suffix(1);
        return one;
    };
    note.start = line();
    const std::string_view state = line();
    note.ended = state.starts_with("ended");
    note.old = state.ends_with(" old");
    while (!rest.empty())
    {
        const std::string_view one = line();
        const std::size_t first = one.find('\t'), second = one.find('\t', first + 1);
        if (first == std::string_view::npos || second == std::string_view::npos)
            continue;
        File file;
        std::from_chars(one.data(), one.data() + first, file.size);
        std::from_chars(one.data() + first + 1, one.data() + second, file.changed);
        note.files.emplace(std::u8string(one.begin() + second + 1, one.end()), file);
    }
    note.read = true;
    return note;
}

bool write_note(const fs::path &cache, const Files &files, bool ended)
{
    keeper().told_old = keeper().old;
    std::string text = pc_start() + (ended ? "\nended" : "\nruns") + (keeper().told_old ? " old\n" : "\n");
    for (const auto &[name, file] : files)
    {
        text += std::to_string(file.size) + '\t' + std::to_string(file.changed) + '\t';
        text.append(name.begin(), name.end());
        text += '\n';
    }
    return write_player_file(cache / kNote, text + "end\n");
}

bool begins_with(const fs::path &file, std::string_view word)
{
    std::string there(word.size(), '\0');
    std::ifstream in(file, std::ios::binary);
    return in.read(there.data(), static_cast<std::streamsize>(there.size())) && there == word;
}

// The store of the shaders sees a broken end by itself, and the next start fills it up. But one that is zeros from its
// first byte is an empty one to it, while the marks beside it say that the program's own set is in there: the game would meet
// each pipeline for the first time in play, until the next update. Without the file everything is made anew, behind the page
// for it.
void drop_empty_store(const fs::path &cache)
{
    const fs::path store = cache / "renderer" / "5841097E.pipelines";
    if (std::error_code error; begins_with(store, std::string(16, '\0')) && fs::remove(store, error))
        REXLOG_WARN("cache: the shaders' store was full of zeros; it is made again");
}

// The first and the last bytes of a PNG: a file that a dead PC left has zeros at its end, or everywhere.
bool whole_png(const fs::path &file)
{
    std::ifstream in(file, std::ios::binary);
    char first[4] = {}, last[8] = {};
    return in.read(first, 4) && std::string_view(first, 4) == "\x89PNG" && in.seekg(-8, std::ios::end) && in.read(last, 8) &&
           std::string_view(last, 4) == "IEND";
}

// What stepped aside: the new one counts where there is one. Only files of the list are ever in there, so nothing else is
// looked for, and a folder goes when it is empty.
void settle_old_files(const fs::path &cache)
{
    const fs::path before = cache / kBefore;
    std::error_code error;
    if (!fs::exists(before, error))
        return;
    std::size_t anew = 0, back = 0;
    for (const auto &[name, file] : files_of(before))
    {
        const fs::path old = before / fs::path(name), now = cache / fs::path(name);
        if (fs::exists(now, error))
            anew += fs::remove(old, error);
        else
        {
            fs::create_directories(now.parent_path(), error);
            fs::rename(old, now, error);
            back += !error;
        }
    }
    for (const CacheKind &kind : cache_kinds())
        if (!kind.folder.empty())
            fs::remove(before / kind.folder, error);
    fs::remove(before / "extracted", error);
    fs::remove(before, error);
    REXLOG_INFO("cache: {} files of an earlier version were made anew, {} came back", anew, back);
}

// Brings what is new to the disk and writes the note, if there is something new or the run ends.
bool look(const fs::path &cache, Files &known, bool ends)
{
    const Files now = files_of(cache);
    std::vector<Files::const_iterator> fresh;
    Files safe;
    for (auto at = now.begin(); at != now.end(); ++at)
    {
        if (const auto before = known.find(at->first); before != known.end() && before->second == at->second)
            safe.insert(*at);
        else
            fresh.push_back(at);
    }
    if (fresh.empty() && safe.size() == known.size() && !ends && keeper().told_old == keeper().old)
        return true;
    // In the order in which they were made: a mark that says of other files that they are there was made after them. When one
    // cannot be brought to the disk, nothing that is younger counts, so a mark never stands alone.
    std::stable_sort(fresh.begin(), fresh.end(),
                     [](const auto &a, const auto &b) { return a->second.changed < b->second.changed; });
    const auto began = std::chrono::steady_clock::now();
    std::uint64_t bytes = 0;
    bool all = true;
    for (const auto &one : fresh)
    {
        const fs::path file = cache / fs::path(one->first);
        std::error_code error;
        if (!to_the_disk(file))
        {
            const fs::file_status status = fs::status(file, error);
            if (status.type() == fs::file_type::not_found)
                continue; // it was there for a moment
            // Windows brings no file to the disk that nobody may write to, and nobody has for a while.
            if ((status.permissions() & fs::perms::owner_write) != fs::perms::none)
            {
                all = false;
                break;
            }
        }
        safe.insert(*one);
        bytes += one->second.size;
    }
    const bool written = write_note(cache, safe, ends && all);
    known = std::move(safe);
    if (!fresh.empty())
        REXLOG_INFO("cache: {} new files, {:.1f} MB, are on the disk after {} ms{}", fresh.size(), double(bytes) / 1e6,
                    std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count(),
                    all && written ? "" : ", but not all of them");
    return all && written;
}

void run()
{
    name_this_thread("BF Cache keeper");
    behind_the_game(true);
    Keeper &k = keeper();
    // Before anything new is made: from here on this run has an end to come to.
    write_note(k.cache, k.known, false);
    std::unique_lock<std::mutex> hold(k.lock);
    auto next = std::chrono::steady_clock::now() + kEvery;
    for (;;)
    {
        k.wake.wait_until(hold, next, [&] { return k.ends || k.falls || k.asked; });
        const bool ends = k.ends;
        k.asked = false;
        if (k.falls)
            break;
        hold.unlock();
        if (!ends && k.busy && k.busy())
        {
            next = std::chrono::steady_clock::now() + kBusy;
            hold.lock();
            continue;
        }
        if (ends)
            behind_the_game(false);
        const bool good = look(k.cache, k.known, ends);
        next = std::chrono::steady_clock::now() + kEvery;
        hold.lock();
        k.good = good;
        ++k.looks;
        k.done.notify_all();
        if (ends)
            break;
    }
    k.runs = false;
    k.done.notify_all();
}

} // namespace

// Windows counts its starts, and the time of the start is beside it, for a PC where nobody counts. A clock that is changed
// moves that time, and then this looks like another start: the safe side. A PC that went to sleep, or that Windows' fast
// start woke, goes on with the same start: what was in memory is there again.
std::string testing::this_pc_start()
{
#if defined(_WIN32)
    DWORD count = 0, size = sizeof(count);
    if (RegGetValueW(HKEY_LOCAL_MACHINE,
                     L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Memory Management\\PrefetchParameters", L"BootId",
                     RRF_RT_REG_DWORD, nullptr, &count, &size) != ERROR_SUCCESS)
        count = 0;
    const auto now = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch());
    return std::to_string(count) + ' ' + std::to_string(now.count() - static_cast<long long>(GetTickCount64() / 1000));
#else
    std::ifstream in("/proc/sys/kernel/random/boot_id");
    std::string text;
    std::getline(in, text);
    return text;
#endif
}

bool testing::same_pc_start(const std::string &a, const std::string &b)
{
    constexpr long long kTolerance = 120; // seconds: the clock is set right by the network now and then
    if (a.empty() || b.empty())
        return false;
    const std::size_t x = a.find(' '), y = b.find(' ');
    if (x == std::string::npos || y == std::string::npos)
        return a == b;
    return a.compare(0, x, b, 0, y) == 0 &&
           std::llabs(std::strtoll(a.c_str() + x, nullptr, 10) - std::strtoll(b.c_str() + y, nullptr, 10)) <= kTolerance;
}

void keep_cache(const fs::path &cache, bool (*busy)())
{
    Keeper &k = keeper();
    k.taken = k.others = 0;
    k.fell = false;
    std::error_code error;
    if (cache.empty())
        return;
    fs::create_directories(cache, error);
    drop_empty_store(cache);
    Note note = read_note(cache);
    k.noted = fs::last_write_time(cache / kNote, error);
    k.fell = !note.ended && !error;
    if (!note.read && !fs::exists(cache / kNote, error))
    {
        // The first start with this. What is there comes from an earlier version, and nobody knows more of it.
        note.files = files_of(cache);
        note.old = !note.files.empty();
    }
    else if (!note.read || (!note.ended && !testing::same_pc_start(note.start, pc_start())))
    {
        std::map<const CacheKind *, std::size_t> kinds;
        for (const auto &[name, file] : files_of(cache, &k.others))
        {
            if (const auto known = note.files.find(name); known != note.files.end() && known->second == file)
                continue;
            if (fs::remove(cache / fs::path(name), error))
                ++k.taken, ++kinds[cache_kind(bytes_of(name))];
            else
                REXLOG_WARN("cache: a file that may not be whole could not be taken away: {}", error.message());
        }
        if (k.taken)
            REXLOG_WARN("cache: the PC went off before {} files of it were on the disk; they are made again", k.taken);
        for (const auto &[kind, count] : kinds)
            REXLOG_INFO("cache: {} of the {}, {}", count, kind->what, kind->again);
        if (k.others) // no names: the log may go to somebody
            REXLOG_INFO("cache: {} files in its folders are not the program's own; they stay as they are", k.others);
    }
    settle_old_files(cache); // of a start that ended while they were made
    const std::lock_guard<std::mutex> hold(k.lock);
    if (k.runs)
        return;
    k.cache = cache;
    k.old = note.old;
    k.aside = false;
    k.busy = busy;
    k.known = std::move(note.files);
    k.ends = k.falls = k.asked = false;
    try
    {
        std::thread(run).detach();
        k.runs = true;
    }
    catch (const std::system_error &)
    {
        REXLOG_WARN("cache: no thread to be had for it");
    }
}

// At Windows this counts for the disk too. At the run's end somebody waits for the thread, so it goes back to the others'
// place; Linux lets nobody go back up, and does not need it: only the processor is shared by this there.
void behind_the_game(bool behind)
{
#if defined(_WIN32)
    SetThreadPriority(GetCurrentThread(), behind ? THREAD_MODE_BACKGROUND_BEGIN : THREAD_MODE_BACKGROUND_END);
#else
    if (behind)
        setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 10);
#endif
}

void note_lent_cache(const fs::path &cache)
{
    if (std::error_code error; !fs::exists(cache / kNote, error) && !write_player_file(cache / kNote, pc_start() + "\nended\nend\n"))
        REXLOG_WARN("cache: no note for the files that were lent; they are made anew");
}

bool keepers_own(const fs::path &name) { return name == kNote || name == kBefore; }

bool program_fell() { return keeper().fell; }

bool program_crashed(const fs::path &reports)
{
    std::error_code error;
    if (keeper().fell)
        for (fs::directory_iterator at(reports, error), end; !error && at != end; at.increment(error))
        {
            const fs::path name = at->path().filename(); // crash-20261226-131612.txt, crash_report.cpp
            std::error_code unknown;
            if (name.extension() == ".txt" && name.native().starts_with(fs::path("crash-").native()) &&
                at->last_write_time(unknown) >= keeper().noted && !unknown)
                return true;
        }
    return false;
}

void renew_cache(const fs::path &game)
{
    Keeper &k = keeper();
    fs::path cache;
    {
        const std::lock_guard<std::mutex> hold(k.lock);
        if (!k.old || k.aside || k.cache.empty())
            return;
        cache = k.cache;
    }
    const Files files = files_of(cache);
    std::uint64_t bytes = 0;
    for (const auto &[name, file] : files)
        bytes += file.size;
    std::error_code error;
    // The game's program and the two archives that nearly all of it is made of.
    const fs::path archives = game / "dist" / "xenon";
    if (!begins_with(game / "default.xex", "XEX2") || !begins_with(archives / "build_overlay-00.fbrb", "FbRB") ||
        !begins_with(archives / "menu" / "main" / "mainmenu-00.fbrb", "FbRB"))
    {
        REXLOG_WARN("cache: what an earlier version made of the game stays, for the game's files cannot be read");
        return;
    }
    const std::uint64_t room = testing::cache_room ? testing::cache_room : fs::space(cache, error).available;
    if (error || room < bytes + kSpareRoom)
    {
        REXLOG_WARN("cache: what an earlier version made of the game stays, the disk has {} MB left", room / 1'000'000);
        return;
    }
    std::size_t aside = 0, away = 0;
    for (const auto &[name, file] : files)
    {
        const fs::path old = cache / fs::path(name), to = cache / kBefore / fs::path(name);
        switch (cache_kind(bytes_of(name))->renewal)
        {
        case CacheRenewal::kNone:
            break;
        case CacheRenewal::kAside:
            fs::create_directories(to.parent_path(), error);
            fs::rename(old, to, error);
            aside += !error;
            break;
        case CacheRenewal::kAway:
            away += fs::remove(old, error);
            break;
        case CacheRenewal::kIfBroken:
            if (old.extension() == ".png" && !whole_png(old))
                away += fs::remove(old, error);
            break;
        }
    }
    REXLOG_INFO("cache: {} files that an earlier version made are made anew, once", aside + away);
    const std::lock_guard<std::mutex> hold(k.lock);
    k.aside = true;
}

void cache_renewed()
{
    Keeper &k = keeper();
    {
        const std::lock_guard<std::mutex> hold(k.lock);
        if (!k.aside)
            return;
        k.aside = false;
    }
    settle_old_files(k.cache);
    k.old = false; // the next look writes it down, or the end does
}

void leave_cache(std::chrono::milliseconds patience)
{
    Keeper &k = keeper();
    std::unique_lock<std::mutex> hold(k.lock);
    if (!k.runs)
        return;
    k.ends = true;
    k.wake.notify_all();
    k.done.wait_for(hold, patience, [&] { return !k.runs; });
}

bool testing::look_at_cache(std::chrono::milliseconds patience)
{
    Keeper &k = keeper();
    std::unique_lock<std::mutex> hold(k.lock);
    const std::uint64_t before = k.looks;
    k.asked = true;
    k.wake.notify_all();
    return k.done.wait_for(hold, patience, [&] { return k.looks != before; }) && k.good;
}

void testing::fall_with_cache()
{
    Keeper &k = keeper();
    std::unique_lock<std::mutex> hold(k.lock);
    k.falls = true;
    k.wake.notify_all();
    k.done.wait(hold, [&] { return !k.runs; });
}

std::size_t testing::taken_away()
{
    return keeper().taken;
}

std::size_t testing::left_alone()
{
    return keeper().others;
}

} // namespace bf::reborn
