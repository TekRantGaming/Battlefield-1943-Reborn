// What Reborn's menus draw of Rush: the marks of its stations and the ground that is closed to one's side, on the pause map
// (game/rush_ui.inc draws them).
#pragma once

#include <array>
#include <string>
#include <string_view>
#include <vector>

#include <imgui.h>

#include <bf/reborn/rush.h>

namespace bf1943::lang
{
std::string T(const std::string &english);  // lang.h
}

namespace bf::reborn::rush
{

// The islands have their place in the menus' lists already; a map that is none of them (the sea map) is added behind them.
constexpr bool island_title(std::string_view t) { return t == "Wake Island" || t == "Guadalcanal" || t == "Iwo Jima"; }
inline constexpr int kSeaMaps = [] {
    int n = 0;
    for (const Map &m : kMaps) n += !island_title(m.title);
    return n;
}();

// A list of the menus (keys or titles) with those maps' own word behind it.
template <size_t N>
constexpr std::array<const char *, N + kSeaMaps> with_sea_maps(const char *const (&old)[N], const char *const Map::*word)
{
    std::array<const char *, N + kSeaMaps> out{};
    size_t at = 0;
    for (; at < N; ++at)
        out[at] = old[at];
    for (const Map &m : kMaps)
        if (!island_title(m.title))
            out[at++] = m.*word;
    return out;
}

// Who attacks on a map of this mode, by its title in the server lists: 1 the US, 2 Japan, 0: none of its maps.
constexpr int attackers_on(std::string_view title)
{
    for (const Map &m : kMaps)
        if (title == m.title)
            return m.attackers;
    return 0;
}

// A map as a host says it ("Daybreak on Coral Sea (Air Superiority)", "Gilbert Islands (Rush)"), in the player's own language.
inline std::string map_said(const std::string &said)
{
    using bf1943::lang::T;
    std::string map = said, hour, mode;
    for (const std::string_view h : {"Night Ops", "Daybreak", "Daytime (Classic)"})
        if (map.starts_with(std::string(h) + " on "))
            hour = T(std::string(h)) + " \xC2\xB7 ", map.erase(0, h.size() + 4);
    for (const std::string_view m : {"Rush", "Capture the Flag", "Air Superiority", "Large Conquest"})
        if (const std::string behind = " (" + std::string(m) + ")"; map.ends_with(behind))
            mode = " (" + T(std::string(m)) + ")", map.resize(map.size() - behind.size());
    return hour + T(map) + mode;
}

inline constexpr ImU32 kClosedGround = IM_COL32(8, 10, 12, 135);

// The mark of a station with its middle at `c`, `r` from there to its edge.
void DrawStationMark(ImDrawList *d, ImVec2 c, float r, const MapStation &s);

// Everything between `a` and `b` that lies outside of the shape `edge` goes dark, and the shape gets a line.
void ShadeOutside(ImDrawList *d, ImVec2 a, ImVec2 b, const std::vector<ImVec2> &edge, float line);

// The plate over the headline of the game's end of round screen: who has won, and what comes now. False: another mode's round, or
// none that has ended.
bool draw_end(ImGuiIO &io);
float near_map();                      // the deploy screen's map: the share of the island's picture that its frame shows, 0: the game's own
bool out_of_reach(float x, float z);   // ... and what stands there where nobody can go in this base
// Between the two rounds the same map loads again: what its loading card says then ("" for any other).
std::string second_round_words(const std::string &folder);
std::string redeploy_words(); // the pause menu's note beside Redeploy

} // namespace bf::reborn::rush
