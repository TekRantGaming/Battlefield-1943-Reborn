// The voices on the Isle of Arran (docs/r2d/sides.md): the Germans speak the game's own German and the British its English, whatever
// the player's language is. The game has the lines of the United States' side in both, each under the same name. Here stand the lines
// that the island uses: all but those of Guadalcanal, Iwo Jima and Wake Island, for which the general ones are spoken.
// Read by sides_screen.h (the recordings' heads) and sides_voices.inc (who says what).
#pragma once

#include <algorithm>
#include <string>
#include <string_view>

namespace bf::reborn::sides
{

inline constexpr const char *kLines[] = { // letter for letter as the recordings have them, behind "BVOX_US_"
    "AaKill", "Avenged", "AwayGrief", "BailedOut", "Cap", "Generic_Lose", "Generic_Win", "Gren", "GrenadeProxim", "GunKill", "HeadShot", "HomeGrief", "KillTank",
    "LaunchRaid", "ManDown", "MapS", "MeleeKill", "MultiKill", "PlaneKill", "RadioSunk", "RaidKill", "Repped", "RoadKill", "SpotBoat", "SpotCar", "SpotInf",
    "SpotPlane", "SpotSniper", "SpotTank", "SquadComFlagDef", "SquadComFlagNME", "SquadComFlagNeu", "SquadReplyFlag", "Sunk", "TickLose", "TickLow", "TickMirror",
    "TnT", "TntKill", "TookBoat", "TookPlane"};

// What is said on the island when the game wants `line` ("BVOX_Jap_AaKill"), and by whom: 1 the British, 2 the Germans. Empty: not one
// of a soldier's lines (the tutorial's), it stays as it is. Never longer than the line was.
inline std::string said_for(std::string_view line, int &by)
{
    const auto low = [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; };
    const auto begins = [&](std::string_view a, std::string_view b) { return a.size() >= b.size() && std::equal(b.begin(), b.end(), a.begin(), [&](char x, char y) { return low(x) == low(y); }); };
    const auto same = [&](std::string_view a, std::string_view b) { return a.size() == b.size() && begins(a, b); };
    const int who = begins(line, "BVOX_US_") ? 1 : begins(line, "BVOX_Jap_") ? 2 : 0;
    if (!who) return {};
    std::string_view rest = line.substr(who == 1 ? 8 : 9);
    for (const char *map : {"Guadalcanal_", "IwoJima_", "WakeIsland_"})
        if (begins(rest, map)) rest = same(rest.substr(std::string_view(map).size()), "Win") ? "Generic_Win" : "Generic_Lose";
    for (const char *known : kLines)
        if (same(rest, known)) return by = who, std::string("BVOX_US_") + known;
    return {};
}

} // namespace bf::reborn::sides
