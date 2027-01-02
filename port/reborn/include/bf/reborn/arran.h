// The Isle of Arran (docs/r2d/arran.md): a map of our own for Conquest, Large Conquest and Rush. Its names alone in here; where
// everything of the two Conquests goes is in arran_layout.h, and Rush's row is in rush_layout.h (kMaps).
//
// All three have one title, as the game's own islands have one in each of their modes. By the title go the bots' walking map, the
// pictures, Discord and the server list.
#pragma once

#include <cstdint>
#include <string_view>

namespace bf::reborn::arran
{

inline constexpr const char *kTitle = "Isle of Arran";    // as players read it
inline constexpr const char *kBase = "wake_island_s";     // whose sky, rules and shared pictures it has
inline constexpr const char *kPictures = "arran";         // its key in the menus: the loading pictures are maps/arran-day.jpg and so on
inline constexpr const char *kRushFolder = "isle_of_arran_rush";
inline constexpr const char *kNeedsVersion = "0.4.9.2";   // the first version that has the map, in any mode (server/manager.py says the same)

// All that somebody can stand on or walk into, as a sum: the heights, and what the texts and the models put there. The bots' walking map is made
// of it (arran_land.h; scripts/r2d/bot_maps.py writes the sum beside the map). 0: it could not be worked out.
std::uint32_t walk_sum();

// A way to play Conquest on it. `tickets`: each team's, in the level; a server raises them with its size (match_rules.cpp).
struct Way
{
    const char *folder, *level, *key, *mode; // the level's folder, the name a server loads, its key in a rotation, the mode's word there
    int players, tickets;
};
inline constexpr Way kWays[] = {
    {"isle_of_arran", "Levels/Isle_of_Arran", "arran", "conquest", 32, 130},
    {"isle_of_arran_large", "Levels/Isle_of_Arran_large", "arran-large", "large", 64, 260},
};
inline constexpr const Way &kConquest = kWays[0], &kLarge = kWays[1];

namespace detail
{
constexpr bool same(std::string_view a, std::string_view b) // whatever the case of the letters
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
    {
        const auto low = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
        if (low(a[i]) != low(b[i]))
            return false;
    }
    return true;
}
} // namespace detail

constexpr const Way *way_of(std::string_view folder) // one of the two Conquests, or nullptr
{
    for (const Way &w : kWays)
        if (detail::same(folder, w.folder))
            return &w;
    return nullptr;
}
constexpr const Way *way_of_level(std::string_view level)
{
    for (const Way &w : kWays)
        if (detail::same(level, w.level))
            return &w;
    return nullptr;
}
constexpr const Way *way_of_key(std::string_view key)
{
    for (const Way &w : kWays)
        if (key == w.key)
            return &w;
    return nullptr;
}
constexpr bool is_large(std::string_view folder) { return detail::same(folder, kLarge.folder); }
constexpr bool is_folder(std::string_view folder) { return way_of(folder) || detail::same(folder, kRushFolder); } // in any of its modes

} // namespace bf::reborn::arran
