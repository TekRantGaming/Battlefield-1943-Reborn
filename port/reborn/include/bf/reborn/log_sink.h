// Where the log's lines go. log.cpp has the file's format, which Reborn's report reads.
#pragma once

#include <chrono>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace bf::reborn
{

enum class LogLevel
{
    trace,
    debug,
    info,
    warn,
    error,
    critical,
    off,
};

struct LogConfig
{
    std::filesystem::path file; // empty: the next free <folder>/<app>_NNN.log
    std::filesystem::path folder;
    std::string_view app;
    LogLevel level = LogLevel::info;
    long long max_bytes = 5 * 1024 * 1024;
    int max_files = 20;
    bool writer_thread = false; // the file is written on a thread of the log. Always so with a filter
    bool console = true;        // the lines go to the standard output too, unfiltered
};

bool log_wants(LogLevel level);
// A category with a level of its own (set_category_level) follows that one, any other the log's.
bool log_wants(LogLevel level, std::string_view category);
void set_log_level(LogLevel level);
void set_category_level(std::string_view category, LogLevel level);
void clear_category_level(std::string_view category);
bool parse_log_level(std::string_view text, LogLevel &out);
void log_line(LogLevel level, const char *category, std::string_view text) noexcept;
bool log_open(const LogConfig &config);
void log_close();

} // namespace bf::reborn

namespace rex
{
void FlushLogging();

// SDK 0.12's names (Reborn 0.4.8.7). Reborn sets a filter that every line of the log file passes through before
// it is written (its privacy filter: diagnostics.cpp). It must not log. As in SDK 0.12 (K13 of docs/move-0487.md)
// the filter sees at most 4096 characters at a time: a longer line is filtered a line of it at a time, each cut at
// 4096 characters, the whole at 65536. It runs on the thread that writes the file, never on the one that logged.
using LogFileFilter = std::function<std::string(const std::string &)>;
void SetLogFileFilter(LogFileFilter filter);

// Waits until every line logged so far is in the file. Takes the log's lock only when it is free, so a thread that
// crashed holding it does not hold the crash report. False when the time ran out.
bool DrainLogFile(std::chrono::milliseconds timeout);

namespace log
{
inline void Flush() { FlushLogging(); }
} // namespace log
} // namespace rex
