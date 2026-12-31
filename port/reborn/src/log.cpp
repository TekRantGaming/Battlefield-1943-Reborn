// The log. A line reads
//     2026-12-22 12:00:00.123 I core       t1234 text
// as SDK 0.12 of Reborn 0.4.8.12 writes it (its setting log.pattern), which Reborn's diagnostics, its report and its
// test scripts read.
// - The console, the program's standard output where it has one, gets every line as it is.
// - The file gets every line through Reborn's filter. With a filter, or with the setting log_file_writer_thread, a
//   thread of the log filters and writes, so the thread that logged waits neither for the filter nor for the disk.
//   Without them a line of info or higher is on the disk when the call returns.
// - The lines of the start are kept until the file opens and are the first in it.
// - The file moves on to .1, .2 and so on at its size limit.

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <share.h>
#else
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include <bf/reborn/log_sink.h>
#include <bf/runtime/host.h>

#include "platform/core/thread_name.h"

#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace bf::reborn
{
using rex::LogFileFilter;

namespace
{

const char *const kNames[] = {"trace", "debug", "info", "warning", "error", "critical", "off"};
constexpr char kLetters[] = {'T', 'D', 'I', 'W', 'E', 'C', '-'};

// SDK 0.12's limits (logger.h, logger.cpp).
constexpr std::size_t kKeptLines = 65536;     // of the start, until the file opens
constexpr std::size_t kWaitingLines = 100000; // for the thread that writes
constexpr std::chrono::seconds kFlushTime{2};

std::atomic<LogLevel> g_level{LogLevel::info};
std::atomic<bool> g_console{true};

// The file, for one thread at a time.
struct File
{
    std::filesystem::path path;
    std::FILE *file = nullptr;
    long long size = 0;
    long long max_bytes = 0;
    int max_files = 0;

    void write(std::string line);
    void rotate();
};

// A line that waits for the thread that writes. `console`: its copy on the standard output is still to be made.
struct Waiting
{
    std::string text;
    LogLevel level = LogLevel::info;
    bool console = false;
};

struct State
{
    std::mutex mutex;
    LogFileFilter filter; // set before the file opens, as SDK 0.12 asks
    File file;            // the writer's while there is one, else of whoever holds the mutex
    bool open = false;

    std::deque<std::string> kept; // the lines of the start
    std::uint64_t discarded = 0;

    // The thread that writes, and the lines that wait for it. Counts tell a caller when its lines are in the file.
    std::thread writer;
    bool stop = false;
    std::atomic<bool> writing{false}; // the file is the writer's. Set with the mutex held
    std::deque<Waiting> waiting;
    std::uint64_t taken_in = 0;
    std::uint64_t written = 0;
    std::uint64_t left_out = 0;
    std::condition_variable more;
    std::condition_variable done;

    std::map<std::string, LogLevel, std::less<>> categories; // those with a level of their own
};

// Never freed: the last lines come while the process leaves.
State &state()
{
    static State *one = new State;
    return *one;
}

unsigned long thread_number()
{
#if defined(_WIN32)
    thread_local const unsigned long number = GetCurrentThreadId();
#else
    thread_local const unsigned long number = static_cast<unsigned long>(syscall(SYS_gettid));
#endif
    return number;
}

std::string time_text()
{
    const auto now = std::chrono::system_clock::now();
    const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    const int ms = static_cast<int>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &seconds);
#else
    localtime_r(&seconds, &local);
#endif
    char day[40];
    const std::size_t length = std::strftime(day, sizeof(day), "%Y-%m-%d %H:%M:%S", &local);
    char fraction[16];
    std::snprintf(fraction, sizeof(fraction), ".%03d", ms);
    return std::string(day, length) + fraction;
}

std::FILE *open_file(const std::filesystem::path &path)
{
#if defined(_WIN32)
    return _wfsopen(path.c_str(), L"ab", _SH_DENYNO);
#else
    return std::fopen(path.c_str(), "ab");
#endif
}

std::filesystem::path numbered(const std::filesystem::path &path, int number)
{
    if (!number)
        return path;
    std::filesystem::path out = path.parent_path() / path.stem();
    out += "." + std::to_string(number);
    out += path.extension();
    return out;
}

void File::rotate()
{
    std::fclose(file);
    std::error_code ignored;
    for (int number = max_files; number > 0; --number)
    {
        const std::filesystem::path from = numbered(path, number - 1);
        if (std::filesystem::exists(from, ignored))
            std::filesystem::rename(from, numbered(path, number), ignored);
    }
    file = open_file(path);
    size = 0;
}

void File::write(std::string line)
{
#if defined(_WIN32)
    line += "\r\n";
#else
    line += "\n";
#endif
    const auto bytes = static_cast<long long>(line.size());
    if (size > 0 && max_bytes > 0 && size + bytes > max_bytes)
        rotate();
    if (!file)
        return;
    std::fwrite(line.data(), 1, line.size(), file);
    size += bytes;
}

std::filesystem::path next_free_name(const LogConfig &config)
{
    std::error_code ignored;
    const std::filesystem::path folder = config.folder.empty() ? std::filesystem::path("logs") : config.folder;
    std::filesystem::create_directories(folder, ignored);
    const std::string prefix = std::string(config.app) + "_";
    int highest = 0;
    for (const auto &entry : std::filesystem::directory_iterator(folder, ignored))
    {
        const std::string stem = entry.path().stem().string();
        if (!stem.starts_with(prefix))
            continue;
        int number = 0;
        const char *first = stem.data() + prefix.size();
        const auto [end, error] = std::from_chars(first, stem.data() + stem.size(), number);
        if (error == std::errc() && end == stem.data() + stem.size() && number > highest)
            highest = number;
    }
    char tail[32];
    std::snprintf(tail, sizeof(tail), "%03d.log", highest + 1);
    return folder / (prefix + tail);
}

// SDK 0.12's limits of what the filter sees at a time (logger.cpp, QueuedFileSink, of Reborn 0.4.8.7).
constexpr std::size_t kMaxPiece = 4096;
constexpr std::size_t kMaxLine = 65536;

std::string filtered_piece(const LogFileFilter &filter, const std::string &text)
{
    try
    {
        return filter(text);
    }
    catch (...)
    {
        return "[a log line left out: the privacy filter could not read it]";
    }
}

// The line as the file gets it: through the filter, a long one a line of it at a time, as SDK 0.12 writes it.
std::string filtered(const LogFileFilter &filter, const std::string &line)
{
    if (!filter)
        return line;
    if (line.size() <= kMaxPiece)
        return filtered_piece(filter, line);
    std::string out;
    for (std::size_t at = 0; at < line.size();)
    {
        if (out.size() >= kMaxLine)
        {
            out += " [... " + std::to_string(line.size() - at) + " more characters cut]";
            break;
        }
        std::size_t end = line.find('\n', at);
        const bool last = end == std::string::npos;
        if (last)
            end = line.size();
        const std::size_t length = end - at;
        out += filtered_piece(filter, line.substr(at, length < kMaxPiece ? length : kMaxPiece));
        if (length > kMaxPiece)
            out += " [... " + std::to_string(length - kMaxPiece) + " more characters cut]";
        if (!last)
            out += '\n';
        at = end + 1;
    }
    return out;
}

// The start of a line, up to its text.
std::string head_of(LogLevel level, std::string_view category)
{
    std::string out = time_text();
    out += ' ';
    out += kLetters[static_cast<int>(level)];
    out += ' ';
    out += category;
    if (category.size() < 10)
        out.append(10 - category.size(), ' ');
    return out + " t" + std::to_string(thread_number()) + " ";
}

// The standard output, when the program was given one: a program with a window has none unless its caller took it.
bool console_there()
{
#if defined(_WIN32)
    static const bool there = _fileno(stdout) >= 0;
    return there;
#else
    return true;
#endif
}

void console_line(LogLevel level, const std::string &line)
{
    if (!g_console.load(std::memory_order_relaxed) || !console_there())
        return;
    const std::string whole = line + "\n";
    std::fwrite(whole.data(), 1, whole.size(), stdout);
    // A caller that reads the output sees a line at the latest with the next one a second later.
    static std::atomic<long long> last{0};
    const long long now =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (level >= LogLevel::warn || last.exchange(now, std::memory_order_relaxed) != now)
        std::fflush(stdout);
}

// The thread that writes the file, and the copy on the standard output: a caller that reads it slowly must not hold up
// the thread that logs (a run's script on a busy PC held the drawing thread for 140 ms once a second). Ends when the
// file closes, with every line written.
void write_lines()
{
    bf::name_this_thread("BF Log");
    State &log = state();
    std::deque<Waiting> batch;
    std::unique_lock lock(log.mutex);
    const LogFileFilter filter = log.filter;
    for (;;)
    {
        log.more.wait(lock, [&] { return log.stop || !log.waiting.empty(); });
        batch.swap(log.waiting);
        const std::uint64_t left_out = std::exchange(log.left_out, 0);
        const bool stop = log.stop && batch.empty();
        log.writing.store(true, std::memory_order_relaxed);
        lock.unlock();
        for (const Waiting &line : batch)
        {
            if (line.console)
                console_line(line.level, line.text);
            log.file.write(filtered(filter, line.text));
        }
        if (left_out)
            log.file.write("[log writer] " + std::to_string(left_out) +
                           " lines left out: the log was written faster than the disk took it");
        if (log.file.file)
            std::fflush(log.file.file);
        log.writing.store(false, std::memory_order_release);
        lock.lock();
        log.written += batch.size();
        batch.clear();
        log.done.notify_all();
        if (stop)
            return;
    }
}

// The line to the file, or to the lines kept for it. With the mutex held. `console`: with its copy on the standard
// output, which only the thread that writes makes here.
void file_line(State &log, LogLevel level, std::string line, bool console = false)
{
    if (!log.open)
    {
        log.kept.push_back(std::move(line));
        if (log.kept.size() > kKeptLines)
        {
            log.kept.pop_front();
            ++log.discarded;
        }
        return;
    }
    if (log.writer.joinable())
    {
        if (log.waiting.size() >= kWaitingLines)
        {
            ++log.left_out;
            return;
        }
        log.waiting.push_back({std::move(line), level, console});
        ++log.taken_in;
        log.more.notify_one();
        return;
    }
    log.file.write(filtered(log.filter, line));
    if (level >= LogLevel::info && log.file.file)
        std::fflush(log.file.file);
}

// Waits until every line so far is in the file. The mutex is only tried, since a thread that crashed may hold it. On a PC that
// is full the writer may get no turn in that time. Then the caller writes what waits, unless the writer stands in the middle of a
// line: a program that dies must not lose the lines that say why. Their copy on the standard output is left out, for nobody may
// read it.
bool drain(std::chrono::milliseconds timeout)
{
    if (console_there())
        std::fflush(stdout);
    State &log = state();
    const auto until = std::chrono::steady_clock::now() + timeout;
    while (!log.mutex.try_lock())
    {
        if (std::chrono::steady_clock::now() >= until)
            return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::unique_lock lock(log.mutex, std::adopt_lock);
    if (!log.writer.joinable())
    {
        if (log.file.file)
            std::fflush(log.file.file);
        return true;
    }
    const std::uint64_t wanted = log.taken_in;
    log.more.notify_one();
    if (log.done.wait_until(lock, until, [&] { return log.written >= wanted; }))
        return true;
    if (log.writing.load(std::memory_order_acquire))
        return false;
    for (const Waiting &line : std::exchange(log.waiting, {}))
    {
        log.file.write(filtered(log.filter, line.text));
        ++log.written;
    }
    if (log.file.file)
        std::fflush(log.file.file);
    return true;
}

// The game's own debug text comes through the runtime's log with this start. SDK 0.12 has a category for it.
constexpr std::string_view kTitleText = "DbgPrint: ";

void runtime_line(bf::runtime::LogLevel level, const char *text, std::uint64_t length)
{
    LogLevel ours = LogLevel::critical;
    switch (level)
    {
    case bf::runtime::LogLevel::debug: ours = LogLevel::debug; break;
    case bf::runtime::LogLevel::info: ours = LogLevel::info; break;
    case bf::runtime::LogLevel::warn: ours = LogLevel::warn; break;
    case bf::runtime::LogLevel::error: ours = LogLevel::error; break;
    case bf::runtime::LogLevel::fatal: break;
    }
    const std::string_view line(text, static_cast<std::size_t>(length));
    const char *category = line.starts_with(kTitleText) ? "title" : "cpu";
    if (log_wants(ours, category))
        log_line(ours, category, line);
}

const bool g_runtime_sink = [] {
    bf::runtime::set_log_sink(runtime_line);
    return true;
}();

} // namespace

bool log_wants(LogLevel level)
{
    return level >= g_level.load(std::memory_order_relaxed);
}

bool log_wants(LogLevel level, std::string_view category)
{
    State &log = state();
    std::lock_guard lock(log.mutex);
    const auto own = log.categories.find(category);
    return level >= (own == log.categories.end() ? g_level.load(std::memory_order_relaxed) : own->second);
}

void set_log_level(LogLevel level)
{
    g_level.store(level, std::memory_order_relaxed);
    const bf::runtime::LogLevel lowest = level <= LogLevel::debug   ? bf::runtime::LogLevel::debug
                                         : level == LogLevel::info  ? bf::runtime::LogLevel::info
                                         : level == LogLevel::warn  ? bf::runtime::LogLevel::warn
                                         : level == LogLevel::error ? bf::runtime::LogLevel::error
                                                                    : bf::runtime::LogLevel::fatal;
    bf::runtime::set_log_level(lowest);
}

void set_category_level(std::string_view category, LogLevel level)
{
    State &log = state();
    std::lock_guard lock(log.mutex);
    log.categories.insert_or_assign(std::string(category), level);
}

void clear_category_level(std::string_view category)
{
    State &log = state();
    std::lock_guard lock(log.mutex);
    if (const auto own = log.categories.find(category); own != log.categories.end())
        log.categories.erase(own);
}

bool parse_log_level(std::string_view text, LogLevel &out)
{
    for (int i = 0; i <= static_cast<int>(LogLevel::off); ++i)
    {
        if (text == kNames[i] || (i == static_cast<int>(LogLevel::warn) && text == "warn"))
        {
            out = static_cast<LogLevel>(i);
            return true;
        }
    }
    return false;
}

void log_line(LogLevel level, const char *category, std::string_view text) noexcept
{
    try
    {
        std::string line = head_of(level, category);
        line.append(text);
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r'))
            line.pop_back();
#if defined(_WIN32)
        if (IsDebuggerPresent())
            OutputDebugStringA((line + "\n").c_str());
#endif
        State &log = state();
        std::unique_lock lock(log.mutex);
        const bool writer = log.open && log.writer.joinable();
        if (!writer)
        {
            lock.unlock();
            console_line(level, line);
            lock.lock();
        }
        file_line(log, level, std::move(line), writer);
    }
    catch (...)
    {
    }
}

bool log_open(const LogConfig &config)
{
    log_close();
    std::error_code error;
    const std::filesystem::path path = config.file.empty() ? next_free_name(config) : config.file;
    if (path.has_parent_path())
        std::filesystem::create_directories(path.parent_path(), error);
    set_log_level(config.level);
    g_console.store(config.console, std::memory_order_relaxed);
    State &log = state();
    std::lock_guard lock(log.mutex);
    log.file = File{};
    log.file.file = open_file(path);
    if (!log.file.file)
        return false;
    log.file.path = path;
    const std::uintmax_t size = std::filesystem::file_size(path, error);
    log.file.size = error ? 0 : static_cast<long long>(size);
    log.file.max_bytes = config.max_bytes;
    log.file.max_files = config.max_files;
    if (log.filter || config.writer_thread)
    {
        static const bool at_exit = std::atexit(log_close) == 0;
        (void)at_exit;
        log.stop = false;
        log.writer = std::thread(write_lines);
    }
    log.open = true;
    if (log.discarded)
        file_line(log, LogLevel::warn,
                  head_of(LogLevel::warn, "core") + std::to_string(std::exchange(log.discarded, 0)) +
                      " earlier lines were discarded because the log buffer filled");
    std::deque<std::string> kept;
    kept.swap(log.kept);
    for (std::string &line : kept)
        file_line(log, LogLevel::info, std::move(line));
    return true;
}

void log_close()
{
    State &log = state();
    std::thread writer;
    {
        std::lock_guard lock(log.mutex);
        log.open = false;
        log.stop = true;
        writer = std::move(log.writer);
    }
    log.more.notify_all();
    if (writer.joinable())
        writer.join();
    std::lock_guard lock(log.mutex);
    if (log.file.file)
        std::fclose(log.file.file);
    log.file.file = nullptr;
}

} // namespace bf::reborn

void rex::SetLogFileFilter(LogFileFilter filter)
{
    bf::reborn::State &log = bf::reborn::state();
    std::lock_guard lock(log.mutex);
    log.filter = std::move(filter);
}

bool rex::DrainLogFile(std::chrono::milliseconds timeout)
{
    return bf::reborn::drain(timeout);
}

void rex::FlushLogging()
{
    bf::reborn::drain(bf::reborn::kFlushTime);
}
