#include <bf/reborn/log.h>
#include <bf/reborn/player_file.h>

#include "platform/core/thread_name.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <system_error>
#include <thread>
#include <utility>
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
#include <fcntl.h>
#include <unistd.h>
#endif

namespace bf::reborn
{

std::size_t testing::disk_room = SIZE_MAX;
std::chrono::milliseconds testing::disk_takes{0};
std::vector<std::filesystem::path> *testing::on_disk = nullptr;

namespace
{

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr auto kAskAgain = std::chrono::milliseconds(20);
constexpr auto kReadPatience = std::chrono::seconds(2);
constexpr auto kPutPatience = std::chrono::seconds(2);

// path::string throws for letters outside the system's code page where the program's own (UTF-8) does not count: Windows 10
// before 1903, and programs without our manifest.
std::string shown(const fs::path &file)
{
    const std::u8string text = file.u8string();
    return {text.begin(), text.end()};
}

bool read_whole(const fs::path &file, std::string &text)
{
    std::ifstream in(file, std::ios::binary);
    if (!in)
        return false;
    std::string got;
    char part[4096];
    while (in.read(part, sizeof(part)) || in.gcount())
        got.append(part, static_cast<std::size_t>(in.gcount()));
    if (in.bad())
        return false;
    text = std::move(got);
    return true;
}

// Writes all of it, and says whether the disk took it.
bool put(std::ostream &out, std::string_view text)
{
    const std::size_t fits = std::min(text.size(), testing::disk_room);
    out.write(text.data(), static_cast<std::streamsize>(fits));
    out.flush();
    return bool(out) && fits == text.size();
}

// A file, or on Linux a folder too.
bool flush(const fs::path &file)
{
    if (testing::disk_takes.count())
        std::this_thread::sleep_for(testing::disk_takes);
#if defined(_WIN32)
    const HANDLE handle =
        CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return false;
    const bool there = FlushFileBuffers(handle) != FALSE;
    CloseHandle(handle);
    return there;
#else
    const int handle = open(file.c_str(), O_RDONLY);
    if (handle < 0)
        return false;
    const bool there = fsync(handle) == 0;
    close(handle);
    return there;
#endif
}

} // namespace

bool to_the_disk(const std::filesystem::path &file)
{
    if (testing::on_disk)
        testing::on_disk->push_back(file);
    return flush(file);
}

void name_to_the_disk(const std::filesystem::path &file)
{
    if (testing::on_disk)
        testing::on_disk->push_back(file);
#if defined(_WIN32)
    flush(file);
#else
    flush(file.has_parent_path() ? file.parent_path() : std::filesystem::path("."));
#endif
}

namespace
{

// The old way, for a folder where nothing can be made or a file that no other may replace: over the old text, which is cut
// off behind the new one only when all of that is there.
bool write_over(const fs::path &file, std::string_view text)
{
    std::error_code error;
    std::fstream out(file, std::ios::binary | std::ios::in | std::ios::out);
    if (!out)
        out.open(file, std::ios::binary | std::ios::out);
    if (!out || !put(out, text))
        return false;
    out.close();
    fs::resize_file(file, text.size(), error);
    to_the_disk(file);
    return !error;
}

// In one step. Windows' own rename refuses a file that anybody has open, a scanner or a copy to the cloud, also when they
// let it be replaced. The one with the rules of POSIX, since Windows 10 of 2016 and on NTFS, takes it.
bool put_once(const fs::path &fresh, const fs::path &file, std::error_code &error)
{
#if defined(_WIN32)
    const HANDLE handle =
        CreateFileW(fresh.c_str(), DELETE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle != INVALID_HANDLE_VALUE)
    {
        const std::wstring name = fs::absolute(file, error).wstring();
        std::vector<std::uint64_t> bytes((sizeof(FILE_RENAME_INFO) + name.size() * sizeof(wchar_t)) / 8 + 1);
        FILE_RENAME_INFO &info = *reinterpret_cast<FILE_RENAME_INFO *>(bytes.data());
        info.Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;
        info.FileNameLength = static_cast<DWORD>(name.size() * sizeof(wchar_t));
        std::copy(name.begin(), name.end(), info.FileName);
        const bool good =
            SetFileInformationByHandle(handle, FileRenameInfoEx, &info, static_cast<DWORD>(bytes.size() * 8)) != 0;
        CloseHandle(handle);
        if (good)
        {
            error.clear();
            return true;
        }
    }
#endif
    fs::rename(fresh, file, error);
    return !error;
}

} // namespace

bool put_in_place(const fs::path &fresh, const fs::path &file, std::error_code &error)
{
    for (const auto until = Clock::now() + kPutPatience;;)
    {
        if (put_once(fresh, file, error))
            return true;
        // With nothing to put there, or with a folder in its place, no waiting helps.
        std::error_code none;
        if (Clock::now() > until || !fs::is_regular_file(fresh, none) || fs::is_directory(file, none))
            return false;
        std::this_thread::sleep_for(kAskAgain);
    }
}

unsigned own_process()
{
#if defined(_WIN32)
    return GetCurrentProcessId();
#else
    return static_cast<unsigned>(getpid());
#endif
}

namespace
{

bool write_beside(const fs::path &file, std::string_view text, bool &full, std::error_code &error)
{
    fs::path fresh = file;
    fresh += ".new";
    {
        std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
        if (!out)
        {
            error = std::make_error_code(std::errc::permission_denied);
            return false;
        }
        const bool good = put(out, text);
        out.close();
        if (!good || !out)
        {
            full = true;
            error = std::make_error_code(std::errc::no_space_on_device);
        }
        else
            to_the_disk(fresh);
    }
    if (!full && put_in_place(fresh, file, error))
        return true;
    std::error_code ignored;
    fs::remove(fresh, ignored);
    return false;
}

// The line ends of a text file of the C library.
std::string as_text_file(std::string_view text)
{
#if defined(_WIN32)
    std::string lines;
    lines.reserve(text.size() + text.size() / 16);
    for (const char c : text)
    {
        if (c == '\n')
            lines += '\r';
        lines += c;
    }
    return lines;
#else
    return std::string(text);
#endif
}

bool write_now(const fs::path &file, std::string_view text)
{
    static std::mutex one_at_a_time;
    const std::lock_guard lock(one_at_a_time);
    bool full = false;
    std::error_code error;
    if (write_beside(file, text, full, error) || (!full && write_over(file, text)))
        return true;
    static std::atomic<bool> told{false};
    if (!told.exchange(true))
        REXLOG_WARN("{} could not be written ({}): what was changed is lost at the end of this run", shown(file),
                    error.message());
    return false;
}

// What was saved and is not on the disk yet. Never freed: its thread runs until the process ends.
struct Waiting
{
    struct Text
    {
        std::string text;
        std::uint64_t number = 0; // of this text
        std::uint64_t since = 0;  // which the file waits
    };
    std::timed_mutex mutex;
    std::condition_variable_any written;
    std::map<fs::path, Text> files; // each with its newest text
    std::uint64_t count = 0;
    bool runs = false;
};

Waiting &waiting()
{
    static Waiting &made = *new Waiting;
    return made;
}

// One name for a file, however it was asked for.
fs::path whole_name(const fs::path &file)
{
    std::error_code error;
    const fs::path whole = fs::absolute(file, error).lexically_normal();
    return error ? file : whole;
}

void save_bytes(const fs::path &file, std::string text);

// Zeros are what a power cut leaves. No text of ours is empty or has one.
bool holds_text(std::string_view text)
{
    return !text.empty() && text.find('\0') == std::string_view::npos;
}

// `text` as it was read from the disk. The copy is made once in a run, of what the run before left.
void with_the_copy(const fs::path &file, std::string &text)
{
    fs::path copy = file;
    copy += ".before";
    std::string old;
    if (!holds_text(text))
    {
        if (!read_whole(copy, old) || !holds_text(old))
            return;
        REXLOG_WARN("{} holds no text any more: what it was at the start before counts, from {}", shown(file), shown(copy));
        text = old;
        save_bytes(file, std::move(old));
        return;
    }
    static std::mutex one_at_a_time;
    static std::set<fs::path> &kept = *new std::set<fs::path>; // like the waiting ones, never freed
    {
        const std::lock_guard lock(one_at_a_time);
        if (!kept.insert(whole_name(file)).second)
            return;
    }
    if (!read_whole(copy, old) || old != text)
        save_bytes(copy, text);
}

void write_waiting()
{
    bf::name_this_thread("BF Player file");
    Waiting &all = waiting();
    std::unique_lock lock(all.mutex);
    while (!all.files.empty())
    {
        // The one that waits longest: a setting that changes with every frame keeps no other file from its turn.
        const auto next = std::min_element(all.files.begin(), all.files.end(), [](const auto &a, const auto &b) {
            return a.second.since < b.second.since;
        });
        const fs::path file = next->first;
        const Waiting::Text now = next->second;
        lock.unlock();
        write_now(file, now.text);
        lock.lock();
        const auto at = all.files.find(file);
        if (at == all.files.end())
            continue;
        if (at->second.number == now.number)
            all.files.erase(at);
        else
            at->second.since = ++all.count; // changed meanwhile: once more, behind the others
    }
    all.runs = false;
    all.written.notify_all();
}

} // namespace

PlayerFile read_player_file(const fs::path &file, std::string &text)
{
    {
        Waiting &all = waiting();
        const std::lock_guard lock(all.mutex);
        if (const auto at = all.files.find(whole_name(file)); at != all.files.end())
        {
            text = at->second.text;
            return PlayerFile::read;
        }
    }
    static std::atomic<bool> waited{false};
    text.clear();
    const auto until = Clock::now() + (waited ? std::chrono::seconds(0) : kReadPatience);
    for (;;)
    {
        if (read_whole(file, text))
        {
            with_the_copy(file, text);
            return PlayerFile::read;
        }
        std::error_code error;
        if (fs::status(file, error).type() == fs::file_type::not_found)
            return PlayerFile::missing;
        if (Clock::now() >= until)
            break;
        std::this_thread::sleep_for(kAskAgain);
    }
    if (!waited.exchange(true))
        REXLOG_WARN("{} is there and cannot be read: another program holds it. It is not written over in this run",
                    shown(file));
    return PlayerFile::held;
}

bool write_player_file(const fs::path &file, std::string_view text)
{
    return write_now(file, as_text_file(text));
}

namespace
{

void save_bytes(const fs::path &file, std::string text)
{
    Waiting &all = waiting();
    const std::lock_guard lock(all.mutex);
    Waiting::Text &one = all.files[whole_name(file)];
    one.text = std::move(text);
    one.number = ++all.count;
    if (!one.since)
        one.since = one.number;
    if (std::exchange(all.runs, true))
        return;
    try
    {
        std::thread(write_waiting).detach();
    }
    catch (const std::system_error &)
    {
        // No thread to be had, so here and now. What waits is what was just saved: the thread left nothing behind.
        all.runs = false;
        for (const auto &[each, last] : all.files)
            write_now(each, last.text);
        all.files.clear();
    }
}

} // namespace

void save_player_file(const fs::path &file, std::string_view text)
{
    save_bytes(file, as_text_file(text));
}

bool finish_player_files(std::chrono::milliseconds patience)
{
    Waiting &all = waiting();
    const auto until = Clock::now() + patience;
    std::unique_lock lock(all.mutex, until);
    return lock && all.written.wait_until(lock, until, [&] { return all.files.empty(); });
}

} // namespace bf::reborn
