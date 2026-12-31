// What the program itself puts into its cache, by name. The cache's folder is a setting, and anybody may lay a file into
// it, so nothing is ever taken away there because of where it lies: only what this list names, and only because the list
// says how it is made again.
#pragma once

#include <span>
#include <string_view>

namespace bf::reborn
{

// What the one time does with them when all that an older version left is made anew (cache_keeper.h, renew_cache).
enum class CacheRenewal
{
    kNone,     // it stays: it comes from the network, or looks after itself
    kAside,    // the program makes it at every start where it is missing: the old one waits aside until the new one is there
    kAway,     // the program makes it out of its own files in a few seconds, whenever it is wanted
    kIfBroken, // only the running game can make it: it goes when it is not a whole picture
};

struct CacheKind
{
    std::string_view folder; // inside of the cache, "" for the cache itself
    std::string_view names;  // with a space between them; # is one digit or more, % are 16 hexadecimal digits
    std::string_view what;
    std::string_view again; // how it is made again; empty: its reader sees by itself that it is broken, so it stays
    CacheRenewal renewal;
};

std::span<const CacheKind> cache_kinds();

// Which kind a file is by its path inside of the cache, with '/'. Null: it is not ours, or it looks after itself in a
// folder of its own (the shaders, the maps that are built, a server's ranks and maps, what the driver and Edge keep).
const CacheKind *cache_kind(std::string_view path);

} // namespace bf::reborn
