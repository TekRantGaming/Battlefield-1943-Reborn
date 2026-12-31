// SDK 0.12's log categories and logger as Reborn 0.4.8.7's app uses them (REXLOG_CATEGORY, REXLOG_TABLE,
// rex::GetLogger().AddCategories). Task T-0243.
//
// A category added here gets its setting log.categories.<name>: the lowest level its lines are written from, empty for
// the log's own. The game's debug text (DbgPrint) is the category "title", as in SDK 0.12: Reborn sets it to warn, so
// a player's log does not have that text.
#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <string_view>

#include "result.h"

namespace rex::log
{

struct LogCategory
{
    constexpr LogCategory(const char *name_, const char * /*description*/) : name(name_) {}
    const char *name;
};

namespace detail
{
template <typename... Categories>
constexpr std::array<const LogCategory *, sizeof...(Categories)> BuildTable(const Categories &...categories)
{
    return {&categories...};
}
} // namespace detail

} // namespace rex::log

#define REXLOG_CATEGORY(name, description)                                                                 \
    namespace rex::log                                                                                     \
    {                                                                                                      \
    inline constinit ::rex::log::LogCategory name{#name, description};                                     \
    }

#define REXLOG_TABLE(table, ...)                                                                           \
    namespace rex::log                                                                                     \
    {                                                                                                      \
    inline constexpr auto table = ::rex::log::detail::BuildTable(__VA_ARGS__);                             \
    }

namespace rex
{

class Logger
{
public:
    // Each category's setting log.categories.<name>. A name added twice is refused (an error).
    Result<void> AddCategories(std::span<const log::LogCategory *const> categories);
    template <std::size_t N>
    Result<void> AddCategories(const std::array<const log::LogCategory *, N> &table)
    {
        return AddCategories(std::span<const log::LogCategory *const>(table.data(), N));
    }
};

Logger &GetLogger();

} // namespace rex
