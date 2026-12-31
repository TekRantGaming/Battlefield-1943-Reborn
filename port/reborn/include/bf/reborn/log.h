// Reborn's log: REXLOG_* with std::format's format strings, checked by the compiler. Reborn 0.4.8.7 has no fmt
// library: its src/compat/fmt maps fmt::format onto std::format (task T-0243). The runtime's own lines
// (bf/runtime/log.h) come to the same log.
#pragma once

#include <format>
#include <string_view>
#include <utility>

#include <bf/runtime/log.h>

#include "log_sink.h"

// The category of a file's lines, by SDK 0.12's names. A file of the layer defines its own before every include.
#ifndef BF_REBORN_LOG_CATEGORY
#define BF_REBORN_LOG_CATEGORY "core"
#endif

namespace bf::reborn
{

template <typename... Args>
void log_format(LogLevel level, const char *category, std::format_string<Args...> format, Args &&...arguments) noexcept
{
    try
    {
        log_line(level, category, std::format(format, std::forward<Args>(arguments)...));
    }
    catch (...)
    {
        log_line(LogLevel::error, category, "a log line could not be formatted");
    }
}

} // namespace bf::reborn

#define BF_REBORN_LOG(level, ...)                                                                          \
    do                                                                                                     \
    {                                                                                                      \
        if (::bf::reborn::log_wants(::bf::reborn::LogLevel::level))                                        \
            ::bf::reborn::log_format(::bf::reborn::LogLevel::level, BF_REBORN_LOG_CATEGORY, __VA_ARGS__);  \
    } while (0)

#define REXLOG_TRACE(...) BF_REBORN_LOG(trace, __VA_ARGS__)
#define REXLOG_DEBUG(...) BF_REBORN_LOG(debug, __VA_ARGS__)
#define REXLOG_INFO(...) BF_REBORN_LOG(info, __VA_ARGS__)
#define REXLOG_WARN(...) BF_REBORN_LOG(warn, __VA_ARGS__)
#define REXLOG_ERROR(...) BF_REBORN_LOG(error, __VA_ARGS__)
#define REXLOG_CRITICAL(...) BF_REBORN_LOG(critical, __VA_ARGS__)
