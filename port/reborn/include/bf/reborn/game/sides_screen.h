// The two sides on the Isle of Arran (docs/r2d/sides.md): the flags at the posts, and what the game's own screen shows of the sides.
// Ours stands in data/sides/screen.pack (make_screen.py); the folds of the cloth are those of the flag nobody holds.
#pragma once

#include <algorithm>
#include <cctype>
#include <charconv>
#include <functional>

#include "sides_picture.h"
#include "sides_portraits.h"
#include "sides_voices.h"

#include "../../../../data/sides/screen.h" // its text changes with the pack, so this is compiled again
BF_SIDES_PACK(screen, BF_SIDES_SCREEN_MADE)

namespace bf::reborn::sides::screen
{

inline std::string word() { return std::string("3 ") + BF_SIDES_SCREEN_MADE; }

inline const Pack &ours()
{
    static const Pack pack(bf_sides_screen_pack, bf_sides_screen_pack_end);
    return pack;
}

// The two flags in the shared file, as cloth: our colours, lit as the white flag is.
inline void common(Files &files)
{
    const Picture white = read_picture(files.read("textures/street_objects/flag_neutral_c.res"));
    std::vector<float> light(std::size_t(white.w) * std::size_t(white.h));
    double sum = 0;
    for (std::size_t k = 0; k < light.size(); ++k)
        light[k] = float(white.rgba[k * 4] + white.rgba[k * 4 + 1] + white.rgba[k * 4 + 2]), sum += light[k];
    const float mean = float(sum / double(light.size()));
    need(mean > 1, "the white flag is black");
    for (float &l : light) l = std::pow(l / mean, 1.6f);

    const auto made = [&](const char *name, const std::string &file) {
        const Map flag(ours()[name]);
        Picture p = white;
        for (int y = 0; y < p.h; ++y)
            for (int x = 0; x < p.w; ++x)
                for (int c = 0; c < 3; ++c)
                    p.at(x, y)[c] = std::uint8_t(std::clamp(flag.at((float(x) + .5f) / float(p.w), (float(y) + .5f) / float(p.h), c) * light[std::size_t(y * p.w + x)] + .5f, 0.f, 255.f));
        return write_picture(files.read(file), std::move(p));
    };
    const std::string us = "textures/street_objects/flag_us_1943_c.res", jp = "textures/street_objects/flag_jpn_c.res";
    Bytes british = made("post/british", us), german = made("post/german", jp);
    files.put(us, std::move(british)), files.put(jp, std::move(german));
}

// The pictures of an atlas that are ours, each at its place. Form 9: plain colours, alpha first. The others: as sides_picture.h has them.
inline void onto(Files &files, const std::string &part, const std::string &file, int w, int h)
{
    struct One
    {
        int x, y;
        Map picture;
    };
    std::vector<One> all;
    for (const auto &[name, bytes] : ours().all())
    {
        if (!name.starts_with(part + "/")) continue;
        One one{0, 0, Map(bytes)};
        const char *at = name.data() + part.size() + 1, *end = name.data() + name.size();
        const auto first = std::from_chars(at, end, one.x);
        need(first.ec == std::errc() && first.ptr != end, name + " has no place");
        need(std::from_chars(first.ptr + 1, end, one.y).ec == std::errc(), name + " has no place");
        need(one.picture.channels == 4 && one.x + one.picture.w <= w && one.y + one.picture.h <= h, name + " does not fit");
        all.push_back(one);
    }
    if (all.empty()) return;
    Bytes b = files.read(file);
    need(b.size() > 92 && int(be32(&b[16])) == w && int(be32(&b[20])) == h, file + " is not as known");
    const bool plain = be32(&b[8]) == 9;
    Picture p;
    if (plain) need(b.size() >= 92 + std::size_t((w + 31) & ~31) * std::size_t((h + 31) & ~31) * 4, file + " is too short");
    else p = read_picture(b);
    for (const One &one : all)
        for (int y = 0; y < one.picture.h; ++y)
            for (int x = 0; x < one.picture.w; ++x)
            {
                const std::uint8_t *from = one.picture.data + std::size_t(y * one.picture.w + x) * 4;
                if (!plain) { std::memcpy(p.at(one.x + x, one.y + y), from, 4); continue; }
                std::uint8_t *to = &b[92 + picture::tiled(one.x + x, one.y + y, w, 4) * 4];
                to[0] = from[3], to[1] = from[0], to[2] = from[1], to[3] = from[2];
            }
    files.put(file, plain ? std::move(b) : write_picture(files.read(file), std::move(p)));
}

inline void screen(Files &files)
{
    onto(files, "hud", "menu/hud_root_cq_textures_xenon/atlas0.res", 512, 512); // ticket bar, kill messages, seats
    onto(files, "board", "menu/igm_mp_cq_textures_xenon/atlas0.res", 512, 256); // scoreboard
}

// The soldiers of the kit choice, all six or none. `common` gives the shared file as it is on the island.
//
// They stand in a film library, igm_comp_images, and the main menu has the same library under the same name. What the game has read once
// it keeps, so whoever came through the menu saw the old soldiers. So the island has a copy of the library under a name of its own, as
// long as the old one, and the film that shows the kit choice (igm_mp_cq) asks for that one.
inline constexpr std::string_view kLibrary = "igm_comp_images", kOurs = "igm_comp_island";
static_assert(kLibrary.size() == kOurs.size());

inline int renamed(Bytes &b) // how often the library is named in it
{
    int n = 0;
    const auto same = [](std::uint8_t a, char c) { return std::tolower(a) == c; };
    for (auto at = b.begin(); (at = std::search(at, b.end(), kLibrary.begin(), kLibrary.end(), same)) != b.end(); at += std::ptrdiff_t(kOurs.size()), ++n)
        std::copy(kOurs.begin(), kOurs.end(), at);
    return n;
}

// Every id in the text of a .dbx becomes another one, the same for the same: 8-4-4-4-12 signs, the first of them changed.
inline void new_ids(Bytes &b)
{
    for (std::size_t k = 0; k + 36 <= b.size(); ++k)
    {
        bool id = true;
        for (std::size_t i = 0; i < 36 && id; ++i) id = i == 8 || i == 13 || i == 18 || i == 23 ? b[k + i] == '-' : std::isxdigit(b[k + i]) != 0;
        if (!id) continue;
        const int c = b[k], value = c <= '9' ? c - '0' : std::tolower(c) - 'a' + 10;
        b[k] = std::uint8_t((std::isupper(c) ? "0123456789ABCDEF" : "0123456789abcdef")[value ^ 1]);
        k += 35;
    }
}

inline void kits(Files &files, const std::function<Files &()> &common)
{
    const std::string kits = "menu/igm_comp_images_textures_xenon/atlas0.res", film = "menu/igm_mp_cq.res";
    Picture all = read_picture(files.read(kits));
    need(all.w == 512 && all.h == 1024, kits + " is not as known");
    Files &shared = common();
    for (const portraits::Who &who : portraits::kAll)
    {
        const Picture one = portraits::soldier(who, portraits::Stand(ours()["stand/" + std::to_string(who.x) + "," + std::to_string(who.y)]), shared);
        for (int y = 0; y < who.h; ++y) std::memcpy(all.at(who.x, who.y + y), one.at(0, y), std::size_t(who.w) * 4);
    }
    Bytes sheet = write_picture(files.read(kits), std::move(all));

    for (const char *end : {".dbx", ".res", "_textures_xenon/atlas0.dbx", "_textures_xenon/atlas_meta.dbx", "_textures_xenon/atlas0.res"})
    {
        const std::string old = "menu/" + std::string(kLibrary) + end, type = files.type(old);
        Bytes b = old == kits ? std::move(sheet) : files.read(old);
        if (old != kits) renamed(b);
        if (old.ends_with(".dbx")) new_ids(b);
        files.add((old.ends_with(".res") ? "Menu/" : "menu/") + std::string(kOurs) + (old == kits ? "_textures_Xenon/atlas0.res" : end), type, std::move(b));
    }
    Bytes b = files.read(film);
    need(renamed(b) > 0, film + " does not ask for the soldiers");
    files.put(film, std::move(b));
}

// The recordings' heads in the level's file of one language, 52 bytes each: German and English beside the player's own. The sound itself
// lies with all the others and is read when it is spoken. `others`: the files of German and of English.
inline void voices(Files &own, std::vector<Files> &others)
{
    need(others.size() == 2, "the voices need the German and the English file");
    std::vector<std::pair<std::string, Bytes>> new_ones;
    for (std::size_t k = 0; k < 2; ++k)
        for (const char *line : kLines)
            for (int take = 1;; ++take)
            {
                const std::string name = std::string("Sound/VO/") + (k ? "EN" : "DE") + "/MP/Beach_MP_US/BVOX_US_" + line + "_0" + std::to_string(take) + "_wave.res", low = bf1943::lvl::Lower(name);
                if (!others[k].has(low))
                {
                    need(take > 1, name + " is missing");
                    break;
                }
                if (!own.has(low)) new_ones.emplace_back(name, others[k].read(low));
            }
    for (auto &[name, bytes] : new_ones) own.add(name, "Wave", std::move(bytes));
}

} // namespace bf::reborn::sides::screen
