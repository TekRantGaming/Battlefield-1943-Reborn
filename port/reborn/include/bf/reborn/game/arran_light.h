// The late afternoon over the Isle of Arran (docs/r2d/arran.md): the sky and the sea's colour as on Iwo Jima, its light with a sun that
// stands twice as high, and the sounds of the place, in a level that begins as Wake Island's. All of it is taken out of the player's
// own game files while the level is made.
#pragma once

#include "own_things.h"

#include <string_view>

namespace bf::reborn::large::arran::light
{

inline constexpr int kRecipe = 1; // counts up whenever this file makes something else

// The weather of our own is a copy of Iwo Jima's. There the sun stands 8.5 degrees high: flat ground gets a seventh of its light, and a
// soldier who looks into the west has it in his eyes. Ours is the one of the pictures that this map was agreed on, at 17 degrees, and a
// little less yellow. It stands where it stood, since its glow is painted into the sky. The light from below is stronger than there and
// the eye opens further in the dark: nobody shall lie unseen in the corner of a room or against the sun.
inline constexpr double kSunHeight = 17, kEyeOpens = 3;
// Smoke, mist and glass grow thinner with the distance and are gone at this many metres. The islands have 750 to 800: half of a column would
// be left at the far end of the bay, and nothing of the mist on the mountain, seen from the town.
inline constexpr double kSmokeSeen = 2500;
inline constexpr std::array<float, 3> kSunlight{.92f, .74f, .44f}, kSkylight{.58f, .58f, .56f}, kFromBelow{.30f, .27f, .20f};

inline constexpr const char *kSpace = "arran light", *kList = "Weather/Arran/WeatherSystem_Arran", *kState = "Weather/Arran/States/Afternoon";

// The sounds of the place. The game has one for a whole island and one for each ground under the player. Iwo Jima's ground sings with the
// insects of a warm night, Guadalcanal's with the birds of its forest. Here it is Iwo Jima's wind over all of the island, Wake Island's
// wind in the grass on land and its surf on the beach. The river has a place of its own, as Guadalcanal's wreck has: its water is heard
// up to kRiverHeard metres from its banks. Its line goes from the sea up into Glen Rosa.
inline constexpr const char *kSounds = "Levels/Arran/Arran_Ambient_Sounds", *kGroundSound = "sound/beach_sfx/ambiences/material_ambients/";
inline constexpr const char *kGrass = "bsfx_amb_wake_material_grass_01/6e099f8c-adde-44b8-9a21-868773bdd6c6", *kSurf = "bsfx_amb_wake_sandybeach_01/2079dd3d-4436-49b3-bc76-f89b4b9e5739",
                             *kWaves = "bsfx_amb_wake_material_water_01/80ab419f-8775-4ae7-bfcf-cda025da9136";
inline constexpr std::array<std::array<double, 2>, 9> kRiver{{{290, 346}, {230, 352}, {187, 340}, {128, 294}, {86, 209}, {52, 175}, {22, 163}, {-85, 149}, {-128, 129}}};
inline constexpr double kRiverWide = 20, kRiverHeard = 20;

// A strip along the river as the game has the outline of an area: points that name each other. The first one's id.
inline std::string along_river(lvl::Partition &P, const Node &pattern, const std::string &label, double side)
{
    std::vector<std::array<double, 2>> ring(kRiver.size() * 2);
    for (size_t k = 0; k < kRiver.size(); ++k)
    {
        const auto &a = kRiver[k ? k - 1 : 0], &b = kRiver[std::min(k + 1, kRiver.size() - 1)], &p = kRiver[k];
        const double x = b[0] - a[0], z = b[1] - a[1], l = std::hypot(x, z);
        ring[k] = {p[0] - z / l * side, p[1] + x / l * side}, ring[ring.size() - 1 - k] = {p[0] + z / l * side, p[1] - x / l * side};
    }
    const auto id = [&](size_t k) { return lvl::Guid(kSpace, label + " " + std::to_string(k % ring.size())); };
    for (size_t k = 0; k < ring.size(); ++k)
    {
        Node n = pattern;
        lvl::SetAttr(n, "guid", lvl::Upper(id(k))), lvl::SetTf(n, lvl::TfAt(ring[k][0], kWater - 3, ring[k][1])), lvl::SetFloat(n, "Height", float(13 + side - kRiverWide / 2));
        own::set_ref(n, "Next", id(k + 1)), own::set_ref(n, "Previous", id(k + ring.size() - 1)), own::set_ref(n, "Waypoint", "null");
        P.Add(std::move(n), false);
    }
    return id(0);
}

// What the level's own list names: the dome that the sky is painted on, the sounds of the place, and the list of weathers. `asks` gets
// what has to come from Iwo Jima's files beside that: the sky that its sea mirrors.
inline void level(lvl::Partition &P, std::unordered_set<std::string> &asks)
{
    int domes = 0;
    for (Node *n : P.OfType("ReferenceObjectData"))
        if (lvl::RefOf(*n, "ReferencedObject").rfind("objects/beach_objects/skydome/skydome/", 0) == 0)
        {   // as it stands over its own island: not turned, its foot 15.9 m over the sea
            lvl::SetRef(*n, "ReferencedObject", "objects/beach_objects/skydome/ij_skydome/313cc205-404f-4cd5-b3a9-787e188b8e5d");
            lvl::SetTf(*n, lvl::TfAt(0, kWater + 15.87, 0)), ++domes;
        }
    const std::vector<Node *> weather = P.OfType("WeatherSystemEntityData");
    need(domes == 1 && weather.size() == 1, "the level's sky is not as known");
    own::set_ref(*weather[0], "WeatherSystem", lvl::Lower(kList) + "/" + lvl::Guid(kSpace, "list/WeatherSystemData 1"));
    own::set_ref(*P.level, "AmbientSounds", lvl::Lower(kSounds) + "/" + lvl::Guid(kSpace, "sounds/AmbientSoundsAsset 1"));
    asks.insert({"sound/beach_sfx/ambiences/global_ambients/bsfx_amb_iwojima_global", "textures/sky/sky_beach_iwojima"});

    // The river, after the pattern of the hum over a carrier.
    const std::vector<Node *> hums = P.OfType("SoundAreaEntityData"), corners = P.OfType("AreaGeometryEntityData");
    need(!hums.empty() && !corners.empty(), "the level's areas of sound are not as known");
    Node river = *hums[0];
    const Node corner = *corners[0];
    lvl::SetAttr(river, "guid", lvl::Upper(lvl::Guid(kSpace, "river"))), lvl::SetTf(river, lvl::TfAt(kRiver[4][0], kWater, kRiver[4][1]));
    lvl::SetItems(river, "Geometry", {along_river(P, corner, "river inside", kRiverWide / 2)}), lvl::SetItems(river, "OuterGeometry", {along_river(P, corner, "river outside", kRiverWide / 2 + kRiverHeard)});
    own::set_ref(river, "Sound", std::string(kGroundSound) + kWaves);
    own::field(river, "MinY"), own::field(river, "FadeWidth"), lvl::SetFloat(river, "MinY", float(kWater - 3)), lvl::SetFloat(river, "FadeWidth", float(kRiverHeard));
    P.Add(std::move(river));
}

// The level's other files, the last step: our weather, which of its list the level has, and the tint of the small clouds round the island.
inline void files(std::vector<lvl::OutEntry> &entries, const lvl::Archive &iwo, const lvl::Archive &common)
{
    constexpr int kIwoJima = 1; // its place in the game's list of five weathers, and ours in our list
    const std::string from = "weather/wake_island/", states = from + "states/iwo_jima";
    std::vector<lvl::OutEntry> made;
    const auto take = [&](const std::string &file, const char *label) { return own::Copy(common.Bytes(file + ".dbx"), kSpace, label); };
    const auto give = [&](own::Copy &c, const char *kind, const std::string &name) {
        Node &n = c.one(kind);
        lvl::SetAttr(n, "id", own::last(name)), own::set_text(n, "Name", name);
        made.push_back({lvl::Lower(name) + ".dbx", "<non-resource>", c.write()});
        return lvl::Lower(name) + "/" + c.first();
    };
    const auto colour = [](Node &n, const char *field, const std::array<float, 3> &v) {
        Bytes &b = own::field(n, field).bytes;
        need(b.size() >= 12, "a light of the game's is not as known");
        for (size_t k = 0; k < 3; ++k) setf(&b[4 * k], v[k]);
    };
    own::Copy sun = take(states + "/iwo_jima_sun", "sun"), day = take(states + "/iwo_jima_outdoorlight", "light"), eye = take(states + "/iwo_jima_postprocess", "eye"), state = take(states, "state"), list = take(from + "weathersystem_wake", "list");
    const auto number = [](Node &n, const char *field, double v) { own::field(n, field), lvl::SetFloat(n, field, float(v)); };
    number(sun.one("DynamicSunData"), "Phi", 90 + kSunHeight), number(eye.one("DynamicPostProcessData"), "MaxExposure", kEyeOpens);
    number(state.one("WeatherSystemState"), "FadeTransparentEnd", kSmokeSeen);
    Node &lit = day.one("DynamicOutdoorLightData");
    colour(lit, "KeyColor", kSunlight), colour(lit, "TopColor", kSkylight), colour(lit, "BottomColor", kFromBelow);
    own::set_ref(state.one("WeatherSystemState"), "Sun", give(sun, "DynamicSunData", std::string(kState) + "/Afternoon_Sun"));
    own::set_ref(state.one("WeatherSystemState"), "OutdoorLight", give(day, "DynamicOutdoorLightData", std::string(kState) + "/Afternoon_OutdoorLight"));
    own::set_ref(state.one("WeatherSystemState"), "PostProcess", give(eye, "DynamicPostProcessData", std::string(kState) + "/Afternoon_PostProcess"));
    std::vector<Node> &all = own::field(list.one("WeatherSystemData"), "States").children;
    need(all.size() > size_t(kIwoJima) && lvl::Lower(lvl::AttrOr(all[kIwoJima], "ref")).rfind(states + "/", 0) == 0, "the game's weathers are not as known");
    lvl::SetAttr(all[kIwoJima], "ref", give(state, "WeatherSystemState", kState));
    give(list, "WeatherSystemData", kList);
    made.push_back({std::string(kList) + ".res", "WeatherSystem", common.Bytes(from + "weathersystem_wake.res")});
    need(!made.back().bytes.empty(), "the game's weathers are not as known");

    // The sounds: Iwo Jima's list, other sounds for its grounds.
    own::Copy sounds(iwo.Bytes("levels/iwo_jima_s/iwo_jima_ambient_sounds.dbx"), kSpace, "sounds");
    int grounds = 0;
    for (Node &g : own::field(sounds.one("AmbientSoundsAsset"), "MaterialSounds").children)
    {
        const std::string on = lvl::TextOf(g, "MaterialName");
        if (on.rfind("Water", 0) != 0) own::set_ref(g, "Sound", std::string(kGroundSound) + (on == "Sand" ? kSurf : kGrass)), ++grounds;
    }
    need(grounds == 5, "Iwo Jima's sounds are not as known");
    for (Node &n : sounds.roots[0].children) if (own::kind(n) == "SoundTemplate") own::set_text(n, "Name", kSounds);
    give(sounds, "AmbientSoundsAsset", kSounds);

    int settings = 0, clouds = 0;
    for (lvl::OutEntry &e : entries)
    {
        const std::string n = lvl::Lower(e.name);
        const bool weather = n.rfind(from + "weathersettings_", 0) == 0;
        if (!weather && !n.ends_with("/emitters/gameplay/emitter_clouds_01.dbx")) continue;
        std::vector<Node> mine, its;
        need(lvl::ParseDbx(e.bytes, mine) && !mine.empty() && !mine[0].children.empty(), "a file of the level's light could not be read");
        if (weather) own::set_int(mine[0].children[0], "ActiveState", kIwoJima), ++settings;
        else
        {
            need(lvl::ParseDbx(iwo.Bytes("levels/iwo_jima_s/emitters/gameplay/emitter_clouds_02.dbx"), its) && !its.empty(), "Iwo Jima's clouds could not be read");
            const auto tint = [](std::vector<Node> &in) -> Node * { for (Node &q : in[0].children) if (own::kind(q) == "UpdateColorData") return &q; return nullptr; };
            Node *const to = tint(mine), *const of = tint(its);
            need(to && of, "the small clouds are not as known");
            for (const char *f : {"DefaultValues", "Color"}) own::field(*to, f).bytes = own::field(*of, f).bytes;
            ++clouds;
        }
        e.bytes = lvl::WriteDbx(mine);
    }
    need(settings == 1 && clouds == 1, "the level's weather is not as known");
    own::put_in(entries, std::move(made), {});
}

// The sea's file, which lies with the ground: its material by name. The four seas of the game are one program with other numbers.
inline Bytes sea(const lvl::Archive &wake)
{
    Bytes b;
    for (const lvl::Entry &e : wake.entries)
        if (lvl::Lower(e.name).ends_with(".water.res")) b = wake.Bytes(e);
    constexpr std::string_view was = "Terrains/Wake_island_s/Shaders/Wake_Water", now = "Terrains/Iwo_Jima_s/Shaders/Iwo_Jima_Water";
    const auto at = std::search(b.begin(), b.end(), was.begin(), was.end());
    need(at != b.end(), "the sea's file is not as known");
    b.insert(b.erase(at, at + ptrdiff_t(was.size())), now.begin(), now.end());
    return b;
}

} // namespace bf::reborn::large::arran::light
