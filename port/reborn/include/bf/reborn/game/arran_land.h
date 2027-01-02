// The Isle of Arran as the makers of levels know it (docs/r2d/arran.md): its land and what stands on it, for each way of playing.
// The level is made like that of the Gilbert Islands: Sea sea(from, arran::layout(play)), build_ground(sea, ..), make_level(sea, ..).
#pragma once

#include "arran_chart.h"
#include "arran_colour.h"
#include "arran_ground.h"
#include "arran_models.h"
#include "arran_plants.h"
#include "arran_slim.h"
#include "arran_war.h"

#include <bf/reborn/arran_layout.h>

#include <algorithm>
#include <array>
#include <sstream>
#include <string>
#include <vector>

namespace bf::reborn::large::arran
{

enum class Play { conquest, large, rush };

inline std::vector<uint16_t> heights() { return shared_pack()->heights; }
inline void last_files(std::vector<bf1943::lvl::OutEntry> &entries, const bf1943::lvl::Archive &common) { plants::grow(entries, common), put_tracks(entries); }
inline constexpr OwnLand kLand{heights, build_ground, colour_programs, paint_picture, plants::names, last_files, light::level, light::files, draw_chart};

// What stands on the land, in the words of the other seas (large_layout.h).
inline constexpr std::array<std::array<const char *, 2>, 36> kTexts{{
    {"0-sea",
#include "arran/0-sea.inc"
    },
    {"1-trenches",
#include "arran/1-trenches.inc"
    },
    {"2-brodick",
#include "arran/2-brodick.inc"
    },
    {"3-castle",
#include "arran/3-castle.inc"
    },
    {"4-plain",
#include "arran/4-plain.inc"
    },
    {"5-rosa",
#include "arran/5-rosa.inc"
    },
    {"6-battery",
#include "arran/6-battery.inc"
    },
    {"7-wood",
#include "arran/7-wood.inc"
    },
    {"8-string",
#include "arran/8-string.inc"
    },
    {"9-moor",
#include "arran/9-moor.inc"
    },
    {"10-lamlash",
#include "arran/10-lamlash.inc"
    },
    {"11-corrie",
#include "arran/11-corrie.inc"
    },
    {"12-lochranza",
#include "arran/12-lochranza.inc"
    },
    {"13-roadside",
#include "arran/13-roadside.inc"
    },
    {"14-beachhead",
#include "arran/14-beachhead.inc"
    },
    {"15-pens",
#include "arran/15-pens.inc"
    },
    {"16-wrecks",
#include "arran/16-wrecks.inc"
    },
    {"17-glens",
#include "arran/17-glens.inc"
    },
    {"17-ways",
#include "arran/17-ways.inc"
    },
    {"18-docks",
#include "arran/18-docks.inc"
    },
    {"18-open",
#include "arran/18-open.inc"
    },
    {"19-roads",
#include "arran/19-roads.inc"
    },
    {"20-trees-1",
#include "arran/20-trees-1.inc"
    },
    {"20-trees-2",
#include "arran/20-trees-2.inc"
    },
    {"20-trees-3",
#include "arran/20-trees-3.inc"
    },
    {"21-bushes-1",
#include "arran/21-bushes-1.inc"
    },
    {"21-bushes-2",
#include "arran/21-bushes-2.inc"
    },
    {"22-stones",
#include "arran/22-stones.inc"
    },
    {"23-ivy",
#include "arran/23-ivy.inc"
    },
    {"24-reeds",
#include "arran/24-reeds.inc"
    },
    {"25-telegraph",
#include "arran/25-telegraph.inc"
    },
    {"26-burns",
#include "arran/26-burns.inc"
    },
    {"26-culvert",
#include "arran/26-culvert.inc"
    },
    {"27-rooms",
#include "arran/27-rooms.inc"
    },
    {"28-camp",
#include "arran/28-camp.inc"
    },
    {"29-fences",
#include "arran/29-fences.inc"
    },
}};
inline Layout make_layout(Play)
{
    Layout l;
    l.alone = true, l.land = &kLand;
    for (const auto &f : kTexts) l.read(f[0], f[1]);
    l.leave_out();
    return l;
}
inline const Layout &layout(Play play)
{
    static const std::array<Layout, 3> all{make_layout(Play::conquest), make_layout(Play::large), make_layout(Play::rush)};
    return all[size_t(play)];
}

// The flags of the Conquests and the stations of Rush, out of the same texts: one ground for all three.
inline constexpr const char *kRushText =
#include "rush/5-arran.inc"
    ;
inline std::vector<std::array<double, 3>> open_places()
{
    std::vector<std::array<double, 3>> all;
    for (const bf::reborn::arran::Way &way : bf::reborn::arran::kWays)
    {
        const bf::reborn::arran::Plan plan = bf::reborn::arran::read_plan(way, bf::reborn::arran::plan_text(way));
        for (const bf::reborn::arran::Flag &f : plan.flags)
            if (const std::array<double, 3> one{f.at.x, f.at.z, f.radius + 16}; std::find(all.begin(), all.end(), one) == all.end()) all.push_back(one);
    }
    std::istringstream text(kRushText);
    for (std::string line, word; std::getline(text, line);)
    {
        std::istringstream w(line);
        double x = 0, y = 0, z = 0;
        if (w >> word && (word == "a" || word == "b") && w >> x >> y >> z) all.push_back({x, z, 32});
    }
    return all;
}

inline constexpr int kGroundRecipe = 16; // counts up whenever the makers of the ground give something else from the same land and texts
// All that a level of it is made of, for its recipe: what is not in here can change without anybody's level being made again.
inline std::string stamp(Play play)
{
    std::string open = " open";
    for (const auto &q : open_places()) for (const double v : q) open += " " + std::to_string(v);
    return "models " + models::word() + " plants " + plants::word() + " arran " + std::to_string(kGroundRecipe) + " things " + std::to_string(own::kRecipe) + " war " + std::to_string(war::kRecipe) +
           " light " + std::to_string(light::kRecipe) + " chart " + std::to_string(kChartRecipe) + " slim " + std::to_string(slim::kRecipe) + open + " " + Pack::word() + " " + layout(play).text;
}
// The game's files that it reads beside those of the Gilbert Islands.
inline std::vector<std::string> files() { return {}; }

#if defined(BF_DEV_TOOLS) || defined(BF_LEVEL_TOOL)
inline const bool kOnOffer = (Layout::other_land() = [](const std::string &name) -> const Layout * { return name == "arran" ? &layout(Play::rush) : nullptr; }, true);
#endif

} // namespace bf::reborn::large::arran

#if !defined(BF_ARRAN_PACK_ELSEWHERE) // once in a program, where the pack is
std::uint32_t bf::reborn::arran::walk_sum()
{
    std::uint64_t h = 0xCBF29CE484222325;
    const auto add = [&](std::uint8_t c) { h = (h ^ c) * 0x100000001B3; };
    try
    {
        for (const std::uint16_t v : large::arran::shared_pack()->heights) add(std::uint8_t(v)), add(std::uint8_t(v >> 8));
        std::istringstream lines(large::arran::layout(large::arran::Play::rush).text);
        for (std::string line, word; std::getline(lines, line);) // without the notes, as a level's recipe has it
            for (std::istringstream words(line.substr(0, line.find('#'))); words >> word; add(' ')) for (const char c : word) add(std::uint8_t(c));
        for (const char c : large::arran::models::word()) add(std::uint8_t(c));
    }
    catch (const std::exception &) { return 0; }
    const auto sum = std::uint32_t(h ^ h >> 32);
    return sum ? sum : 1;
}
#endif
