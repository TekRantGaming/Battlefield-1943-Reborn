// The log of the runtime, and the macros the generated pch and the hook macros write to.
#pragma once

#include <initializer_list>
#include <string_view>
#include <type_traits>

#include "host.h"
#include "platform.h"

namespace bf::runtime
{

struct LogArgument
{
    enum Kind
    {
        kUnsigned,
        kSigned,
        kText,
    };

    Kind kind;
    u64 bits = 0;
    std::string_view text;

    LogArgument(std::string_view value) : kind(kText), text(value) {}
    LogArgument(const char *value) : kind(kText), text(value) {}

    template <typename T>
        requires std::is_integral_v<T>
    LogArgument(T value) : kind(std::is_signed_v<T> ? kSigned : kUnsigned), bits(static_cast<u64>(value))
    {
    }
};

bool log_enabled(LogLevel level);

// Puts the arguments at the braces of format. A spec may have x or X, # for 0x, and a width with zeros.
void log_message(LogLevel level, std::string_view format, std::initializer_list<LogArgument> arguments);

template <typename... Args>
inline void write_log(LogLevel level, std::string_view format, const Args &...arguments)
{
    if (log_enabled(level))
        log_message(level, format, {LogArgument(arguments)...});
}

} // namespace bf::runtime

#define REXCPU_DEBUG(...) ::bf::runtime::write_log(::bf::runtime::LogLevel::debug, __VA_ARGS__)
#define REXCPU_WARN(...) ::bf::runtime::write_log(::bf::runtime::LogLevel::warn, __VA_ARGS__)
#define REXKRNL_WARN(...) ::bf::runtime::write_log(::bf::runtime::LogLevel::warn, __VA_ARGS__)
