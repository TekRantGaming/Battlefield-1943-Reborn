#include <bf/reborn/cache_list.h>

#include <algorithm>

namespace bf::reborn
{

namespace
{

constexpr CacheKind game(std::string_view folder, std::string_view names, std::string_view what)
{
    return {folder, names, what, "out of the installed game", CacheRenewal::kAside};
}

constexpr CacheKind web(std::string_view folder, std::string_view names, std::string_view what)
{
    return {folder, names, what, "fetched again when its page is open", CacheRenewal::kNone};
}

constexpr CacheKind by_itself(std::string_view folder, std::string_view names, std::string_view what)
{
    return {folder, names, what, "", CacheRenewal::kNone};
}

// The makers are in Reborn's own code: a new picture there wants its name here, or a power cut can leave it broken.
constexpr CacheKind kKinds[] = {
    // bf_font.cpp BfFontPrepare
    game("",
     "bf_font_normal_large.bin bf_font_headline_large.bin bf_font_headline_medium.bin bf_font_normal_medium.bin "
     "bf_font_list_header.bin bf_font_list_item.bin bf_font_normal_small.bin bf_font_headnumbers.bin",
     "letters"),
    // achievement_toast.cpp
    {"extracted/achievements", "#.png catalog.txt", "achievements' pictures", "out of the installed game while it runs",
     CacheRenewal::kIfBroken},
    // shader_prep.cpp ExtractGameArt
    game("extracted/maps", "wake.png iwo.png guadalcanal.png coral.png", "maps' pictures"),
    game("extracted/minimap", "wake_island_s.png iwo_jima_s.png guadal_canal.png coral_sea.png icons-#.png", "small maps"),
    game("extracted/music", "menu.wav", "menu music"),
    game("extracted/sounds", "back.wav forward.wav scroll.wav tick.wav achievement-#.wav", "menu sounds"),
    game("extracted/startup", "card#.png esrb.png trg.png intro.wav logos.wav", "start cards"),
    // shader_prep.cpp ExtractMenuArt. ready.txt is made last and says that all of them are there.
    game("extracted/menu",
     "ready.txt career_text.tsv award_op#.png award_p#.png award_pq#.png award_s#.png award_sq#.png rank_#.png dogtag_#.png "
     "xhair_#.png xhair_atlas.png backdrop.png brush_a.png brush_b.png brush_c.png brush_bar.png brush_block_a.png "
     "brush_block_b.png brush_line.png brush_small.png class_infantry.png class_rifleman.png class_scout.png compass.png "
     "corsair.png flag_jp.png flag_us.png glyph_a.png glyph_b.png glyph_x.png glyph_y.png glyph_lb.png glyph_rb.png "
     "glyph_lt.png glyph_rt.png glyph_refresh.png hud_bar_away.png hud_bar_home.png hud_fill_blue.png hud_fill_red.png "
     "hud_fill_white.png hud_flag_jp.png hud_flag_us.png hud_wrench.png icon_boat.png icon_boat_w.png icon_jeep.png "
     "icon_jeep_w.png icon_plane.png icon_plane_w.png icon_tank.png icon_tank_w.png logo.png minimap_ring.png pad_ps#.png "
     "pad_xbox.png paper.png polaroid.png portrait_ijn_a.png portrait_ijn_b.png portrait_ijn_c.png portrait_us_infantry.png "
     "portrait_us_rifleman.png portrait_us_scout.png world_arrow.png world_corners.png world_diamond.png "
     "world_flag_blue.png world_flag_blue_small.png world_flag_red.png world_flag_red_small.png world_flag_white.png "
     "world_flag_white_small.png world_repair.png world_tag_fill.png world_tag_frame.png zero.png",
     "menu pictures"),
    // game_music.cpp MenuMusicFile
    {"christmas", "holiday_mayhem-#.wav", "Christmas music", "out of the program's data folder", CacheRenewal::kAway},
    // game_menu_launcher.inc kFeatured and kProjects, each with the note of projects_art.cpp
    web("projects",
     "king-kong-recompiled.img king-kong-recompiled.src point-blank-recompiled.img point-blank-recompiled.src "
     "simpsons-wrestling-recompiled.img simpsons-wrestling-recompiled.src earthworm-jim-hd-recompiled.img "
     "earthworm-jim-hd-recompiled.src outpost-kaloki-x-recompiled.img outpost-kaloki-x-recompiled.src sms-launcher.img "
     "sms-launcher.src digdug-native.img digdug-native.src south-park-tenormans-revenge-recompiled.img "
     "south-park-tenormans-revenge-recompiled.src south-park-tower-defense-recompiled.img "
     "south-park-tower-defense-recompiled.src avp-evolution-pc-edition.img avp-evolution-pc-edition.src "
     "cartoon-network-racing-recompiled.img cartoon-network-racing-recompiled.src muppet-racemania-recompiled.img "
     "muppet-racemania-recompiled.src angry-birds-re-hatched-collection.img angry-birds-re-hatched-collection.src "
     "whopping-recompilation-collection.img whopping-recompilation-collection.src Trials-ReVolution-Collection.img "
     "Trials-ReVolution-Collection.src",
     "projects' pictures"),
    // news.cpp PictureFile
    web("news", "pic_%.img", "news pictures"),
    // game_menu_tutorial.inc TutorialFetch
    web("tutorial", "logo.jpg thumb.jpg", "tutorial's pictures"),

    // The watch over the graphics card's layers must know after a power cut what the last start came to.
    by_itself("", "pictures.txt", "the start's watch"),
    // What does not name this version makes the shaders anew (update.cpp).
    by_itself("", "shaders-version.txt", "the shaders' version"),
    // Read again from the network at each start, and left out when it does not read (news.cpp).
    by_itself("news", "feed.json", "the news"),
};

bool fits(std::string_view name, std::string_view wanted)
{
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    while (!wanted.empty())
    {
        const char c = wanted.front();
        wanted.remove_prefix(1);
        if (c == '#')
        {
            const std::size_t count = std::find_if_not(name.begin(), name.end(), digit) - name.begin();
            if (!count)
                return false;
            name.remove_prefix(count);
        }
        else if (c == '%')
        {
            if (name.size() < 16 || !std::all_of(name.begin(), name.begin() + 16,
                                                 [&](char one) { return digit(one) || (one >= 'a' && one <= 'f'); }))
                return false;
            name.remove_prefix(16);
        }
        else if (name.empty() || name.front() != c)
            return false;
        else
            name.remove_prefix(1);
    }
    return name.empty();
}

} // namespace

std::span<const CacheKind> cache_kinds()
{
    return kKinds;
}

const CacheKind *cache_kind(std::string_view path)
{
    const std::size_t slash = path.rfind('/');
    const std::string_view folder = path.substr(0, slash == std::string_view::npos ? 0 : slash);
    const std::string_view name = path.substr(slash == std::string_view::npos ? 0 : slash + 1);
    for (const CacheKind &kind : kKinds)
    {
        if (kind.folder != folder)
            continue;
        std::string_view rest = kind.names;
        while (!rest.empty())
        {
            const std::size_t end = std::min(rest.find(' '), rest.size());
            if (fits(name, rest.substr(0, end)))
                return &kind;
            rest.remove_prefix(std::min(end + 1, rest.size()));
        }
    }
    return nullptr;
}

} // namespace bf::reborn
