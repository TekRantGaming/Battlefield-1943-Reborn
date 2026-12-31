// The log: a small formatter and the sink.

#include "bf/runtime/log.h"

#include <atomic>
#include <cstdio>
#include <string>

namespace bf::runtime
{
namespace
{

std::atomic<LogSink> g_sink{nullptr};
std::atomic<LogLevel> g_lowest{LogLevel::info};

void append(std::string &out, const LogArgument &argument, std::string_view spec)
{
    if (argument.kind == LogArgument::kText)
    {
        out.append(argument.text);
        return;
    }
    bool prefix = false;
    unsigned base = 10;
    const char *digits = "0123456789abcdef";
    std::size_t width = 0;
    for (const char c : spec)
    {
        if (c == '#')
            prefix = true;
        else if (c >= '0' && c <= '9')
            width = width * 10 + static_cast<std::size_t>(c - '0');
        else if (c == 'x')
            base = 16;
        else if (c == 'X')
        {
            base = 16;
            digits = "0123456789ABCDEF";
        }
    }
    const bool negative = argument.kind == LogArgument::kSigned && static_cast<i64>(argument.bits) < 0;
    u64 value = negative ? 0 - argument.bits : argument.bits;
    char text[32];
    std::size_t at = sizeof(text);
    do
    {
        text[--at] = digits[value % base];
        value /= base;
    } while (value);
    if (negative)
        out += '-';
    if (prefix && base == 16)
        out += "0x";
    for (std::size_t n = sizeof(text) - at; n < width; ++n)
        out += '0';
    out.append(text + at, sizeof(text) - at);
}

} // namespace

void set_log_sink(LogSink sink)
{
    g_sink.store(sink, std::memory_order_release);
}

void set_log_level(LogLevel lowest)
{
    g_lowest.store(lowest, std::memory_order_relaxed);
}

bool log_enabled(LogLevel level)
{
    return level >= g_lowest.load(std::memory_order_relaxed);
}

void log_message(LogLevel level, std::string_view format, std::initializer_list<LogArgument> arguments)
{
    std::string out;
    auto next = arguments.begin();
    std::size_t at = 0;
    while (next != arguments.end())
    {
        const std::size_t open = format.find('{', at);
        if (open == std::string_view::npos)
            break;
        const std::size_t close = format.find('}', open);
        if (close == std::string_view::npos)
            break;
        out.append(format.substr(at, open - at));
        append(out, *next++, format.substr(open + 1, close - open - 1));
        at = close + 1;
    }
    out.append(format.substr(at));

    if (const LogSink sink = g_sink.load(std::memory_order_acquire))
        sink(level, out.data(), out.size());
    else
        std::fprintf(stderr, "%s\n", out.c_str());
}

} // namespace bf::runtime
