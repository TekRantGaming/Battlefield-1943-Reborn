// Custom maps: a map file (map_file.h) built into a level from the player's own game files (TekRantGaming, 17 Nov
// 2026: "an application that I can use to place objects into the world, to edit maps, to create new maps ... things
// that I place in the world keep their original properties. For example, a box that can break needs to be a breakable
// box. An explosive canister needs to explode when I shoot it.").
//
// A custom map is the level Levels/Custom_<id>, the folder custom_<id> (level_variants.cpp answers its opens): its
// reduced-level-00.fbrb is built here into the user's cache, every other file (terrain, sky, map pictures, voice
// overs) is its base level's. The build:
//   - the base level's main partition (levels/<base>.dbx) renamed to the new level;
//   - each placed object a copy of an instance one of the four levels already places (Entity.ReferenceObjectData: the
//     game's own blueprint, with its physics, damage, destruction and effects), moved and turned. An object the game
//     numbers for its destruction (Enumeration, its network id) gets a new number past the base level's own, so a
//     breakable box breaks and an explosive drum explodes on every player's game the same;
//   - what a placed object needs that the base level lacks (its partitions, meshes, textures, shaders, physics
//     materials) brought from the level whose instance it copies;
//   - the files the engine finds by the level's name (its shaders, sound map, emitter textures, description) under the
//     new name.
// Deterministic: the same map file and game files give the same bytes on every PC (Windows and Linux).

#include "custom_maps.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <deque>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include <cctype>

#include <fmt/format.h>
#include <xxhash.h>  // ours
#include <bf/reborn/air_levels.h>   // ours
#include <bf/reborn/arran_layout.h>  // ours: the Isle of Arran
#include <bf/reborn/game/arran_land.h>  // ours: its land, and the program's one copy of it
#include <bf/reborn/game/large_objects.h>  // ours: Large Conquest's level
#include <bf/reborn/game_files.h>  // ours: whole_game_file
#include <bf/reborn/large_conquest.h>
#include <bf/reborn/sides.h>  // ours: the British and the Germans
#include <bf/reborn/level_making.h>  // ours
#include <bf/reborn/game/map_picture.h>  // ours
#include <bf/reborn/rush_sound.h>  // ours: what Rush's stations sound like
#include <bf/reborn/rush_layout.h>  // ours
#include <bf/reborn/rush_station.h>  // ours: the M-COM Stations
#include <bf/reborn/whole_files.h>  // ours: note_level
#include <rex/cvar.h>
#include <rex/logging.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "ground_paint.h"
#include "level_build.h"
#include "map_transfer.h"
#include "world_sync.h"
#include "lang.h"  // the players' reasons, in their language (TR)

namespace bf1943 { const char* BfVersion(); }  // pipeline_upload.cpp

REXCVAR_DECLARE(bool, server);
REXCVAR_DEFINE_STRING(bf_maps_dir, "", "BF1943",
                      "A folder of custom maps (.bfmap) looked in first, before the user's maps and the game's own");

namespace fs = std::filesystem;

namespace bf1943::maps {
// A capture point's vehicle spawners (below, with LevelFlags).
std::vector<std::string> FlagVehicles(lvl::Partition& p, const std::string& cp);
namespace {

using namespace bf1943::lvl;
constexpr int kRecipe = 18;  // 18: the level's flags without spawning; 17: flags without spawning; 16: the level's emitters under its own folder; 15: a kind's map limit raised to its spawners (14: the level's own emitter system). bump when the built archive changes: archives of an older recipe are built again

std::mutex g_mutex;
fs::path g_game, g_user, g_exe_dir;
std::string g_loaded;  // "id hash" of the custom map built for the level loaded last

fs::path LevelsDir() { return g_game / "dist" / "xenon" / "levels"; }

// What a placed object of a level is: the blueprint's partition from its ReferencedObject
// ("objects/objects/box_medium/box_medium/<id>" -> "objects/objects/box_medium/box_medium").
std::string BlueprintOf(const Node& n) {
  const std::string r = RefOf(n, "ReferencedObject");
  const size_t b = r.rfind('/');
  return b == std::string::npos ? std::string() : r.substr(0, b);
}

bool Excluded(const std::string& key) {
  // The forest's trees (palm trees, acacia, beech): the game places them through its forest system, never alone; a lone
  // placed tree crashed the game as soon as any other object stood in the level (runs bis_p12, bis_p13, bis_pbox, me70):
  // a static model's setup (sub_823DC4C8) picks the mesh's level of detail entry by distance (sub_8258AD30), a tree
  // mesh's entries are of a kind it makes nothing for, and it then writes through that missing part (stw r3,96(r31)).
  // The forest's own trees stand in its CompositeHavokAsset (ForestEntity_HavokAsset: a Transforms array of every
  // tree's parts, and its baked Havok file): adding one there is the way, not yet done.
  for (const char* no : {"skydome", "weather/", "invisible", "/wakes/", "godray", "lcvp_shell", "/vegetation/trees/"})
    if (key.find(no) != std::string::npos) return true;
  return false;
}

// A thing's kind, by what it is (its folder and name in the game's files); breaking and exploding are shown beside it
// and filtered on their own. Explosive is the kind of small things that explode (drums, gas cylinders); a building or a
// wreck that explodes keeps its own kind.
std::string CategoryOf(const std::string& key, bool breakable, bool explosive) {
  (void)breakable;
  auto has = [&](const char* s) { return key.find(s) != std::string::npos; };
  if (key.rfind("sound/", 0) == 0) return "Ambient sounds";
  if (has("effects/") || key.rfind("fx/", 0) == 0 || has("houseeffects")) return "Effects";
  if (has("_wreck") || has("/architecture/beach/wreck_")) return "Wrecks";
  if (has("/gameplay/flag") || has("flagpole")) return "Flags and poles";
  if (has("aircraftcarrier")) return "Ships";
  if (has("/trenches/") || has("sandbag") || has("hedgehog") || has("dragonteeth") || has("razorwire") || has("trenchwall"))
    return "Defences";
  if (has("/military/") || has("bunker") || has("pillbox") || has("guardtower") || has("watchtower")) return "Military";
  if (has("/architecture/") || has("shed_") || has("watertower") || has("stonebridge")) return "Buildings";
  if (has("fence") || has("wall")) return "Fences and walls";
  if (has("jetty") || has("harbour") || has("boat_house") || has("bouy") || has("buoy") || has("rowing_boat"))
    return "Docks and water";
  if (has("lamppost") || has("/wires/") || has("antenna") || has("radar") || has("bomb_lamp") || has("speakerhorn"))
    return "Lights and wires";
  if (has("vegetation") || has("boulder") || has("cliff")) return "Nature";
  if (explosive || has("explosive")) return "Explosive";
  return "Props";
}

// A thing's name as people read it, from the game's own name for it: "oildrumexplosive_t01v01_br_dy" -> "explosive oil
// drum", "bsfx_amb_object_bunker" -> "bunker (sound)". The asset makers' version marks (t01, v01, br, dy) go.
std::string NameOf(const std::string& key) {
  static const std::pair<const char*, const char*> kWords[] = {
      {"oildrumexplosive", "explosive oil drum"}, {"oildrumempty", "empty oil drum"}, {"pileplanks", "plank pile"},
      {"barriersandbagcorner", "sandbag corner"}, {"barriersandbagend", "sandbag end"}, {"barriersandbag", "sandbag wall"},
      {"fencecattle", "cattle fence"}, {"fencecattleend", "cattle fence end"}, {"gascylinder", "gas cylinder"},
      {"propanetank", "propane tank"}, {"watertower", "water tower"}, {"guardtower", "guard tower"},
      {"beachhouse", "beach house"}, {"laddermetal", "metal ladder"}, {"airtowerladder", "air tower ladder"},
      {"lighthouseladder", "lighthouse ladder"}, {"airtower", "air tower"}, {"radarbunker", "radar bunker"},
      {"repairplatform", "repair platform"}, {"storeroom", "storeroom"}, {"mil", "military"}, {"ind", "industry"},
      {"com", ""}, {"jettysmall", "small jetty"}, {"jettybig", "big jetty"}, {"bouy", "buoy"}, {"buoylarge", "large buoy"},
      {"boat", "boat"}, {"rowing", "rowing"}, {"gardenchair", "garden chair"}, {"gardentable", "garden table"},
      {"speakerhorn", "loudspeaker"}, {"wallwooden", "wooden wall"}, {"woodwall", "wooden wall"},
      {"trenchwall", "trench wall"}, {"razorwire", "razor wire"}, {"metalfence", "metal fence"},
      {"fencemetalbarbwire", "barbed wire fence"}, {"dragonteeth", "dragon's teeth"}, {"heattank", "heat tank"},
      {"mp", ""}, {"flagpole", "flagpole"}, {"poleground", "stilts"}, {"stoneground", "stone foundation"},
      {"lamppost", "lamp post"}, {"godray", "god rays"}, {"poslight", "position light"}, {"smokepillarsoft", "smoke pillar"},
      {"heavyfire", "heavy fire"}, {"simplefire", "fire"}, {"ambient", ""}, {"effect", ""}, {"fx", ""},
      {"waterlapfx", "water lapping"}, {"flagpolefx", "flagpole"}, {"woodenbridge", "wooden bridge"},
      {"smallroom", "small room"}, {"iwojima", "Iwo Jima"}, {"vehicle", "vehicle"}, {"carrier", "carrier"},
      {"jap", "Japanese"}, {"us", "US"}, {"m4", "M4"}, {"type97", "Type 97"}, {"chiha", "Chi Ha"}, {"aa", "AA"}};
  const std::string last = key.substr(key.rfind('/') + 1);
  static const std::map<std::string, std::string> kWhole = {
      {"fencecattle_00deg", "cattle fence, straight"}, {"fencecattle_05deg", "cattle fence, 5 degree bend"},
      {"fencecattle_10deg", "cattle fence, 10 degree bend"}, {"fencecattle_15deg", "cattle fence, 15 degree bend"},
      {"mebush_01", "bush"}, {"pillboxbunker", "pillbox"}, {"flag_us_1943", "US flag"}, {"flag_jpn", "Japanese flag"},
      {"flag_neutral", "neutral flag"}, {"bend_90", "trench bend, 90 degrees"}, {"bend_22_5", "trench bend, 22.5 degrees"},
      {"curved_90", "trench curve, 90 degrees"}, {"straight_18m", "trench, straight 18 m"}, {"t_cross", "trench T junction"},
      {"ground_boards", "trench floor boards"}, {"aa_nest", "AA nest"}, {"kurogane_wreck", "Kurogane jeep wreck"},
      {"lcvp-landingcraft_wreck", "landing boat wreck"}, {"m4-sherman_wreck", "Sherman tank wreck"},
      {"type97-chiha_wreck", "Chi Ha tank wreck"}, {"willys-mb_wreck", "Willys jeep wreck"},
      {"zero_fighter_wreck", "Zero plane wreck"}, {"aa_bofors_wreck", "anti aircraft gun wreck"},
      {"us_corsair_wreck", "Corsair plane wreck"}, {"ru_hmg_kord_wreck", "machine gun wreck"},
      {"cruiseplatform_wreck", "gun platform wreck"}, {"ind_vehicle_shed_t01v01", "vehicle shed"},
      {"box_medium", "medium box"}, {"box_medium_dark_e", "medium box, dark"}, {"one_t01", "number 1"},
      {"two_t01", "number 2"}, {"three_t01", "number 3"}, {"eight_t01", "number 8"}, {"s_metalfence_01", "metal fence"},
      {"shed_objectset_threewall_t01v01", "shed, three walls"}, {"houseeffects_fire_t01", "house fire"},
      {"houseeffect_fire_t02_small", "house fire, small"}, {"houseeffects_fog_t01", "house fog"},
      {"houseeffects_smoke_t01", "house smoke"}, {"effect_poslight_big", "position light, big"},
      {"dragonteeth_merged", "dragon's teeth, a row"}, {"gascylinder_large", "gas cylinder, large"},
      {"gascylinder_small", "gas cylinder, small"}, {"big_radar_dish", "radar dish, big"},
      {"stonebridge", "stone bridge"}, {"effect_ambient_fog_large", "fog, large"},
      {"effect_ambient_fog_medium", "fog, medium"}, {"effect_ambient_fog_small", "fog, small"},
      {"wire_13m", "wire, 13 m"}, {"wire_8m", "wire, 8 m"}, {"mp_flagpole_small", "flagpole, small"},
      {"mil_bunker_t01v01", "military bunker"}, {"mil_watchtower_t01v01", "watchtower"}};
  if (auto it = kWhole.find(last); it != kWhole.end()) return it->second;
  const bool sound = key.rfind("sound/", 0) == 0;
  std::vector<std::string> words;
  size_t at = 0;
  while (at <= last.size()) {
    const size_t e = std::min(last.find('_', at), last.size());
    std::string w = last.substr(at, e - at);
    at = e + 1;
    if (w.empty()) continue;
    // Version marks: t01, v01, t01v01, br, dy, s (a size), lod, bsfx and amb (sounds), object, static, 01.
    const bool mark = w == "br" || w == "dy" || w == "bsfx" || w == "amb" || w == "object" || w == "static" ||
                      w == "objectset" || w == "world" || w == "special" ||
                      (w.size() >= 2 && (w[0] == 't' || w[0] == 'v') && std::isdigit(static_cast<unsigned char>(w[1]))) ||
                      std::all_of(w.begin(), w.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); });
    if (mark) continue;
    for (const auto& [from, to] : kWords)
      if (w == from) {
        w = to;
        break;
      }
    if (!w.empty()) words.push_back(w);
  }
  std::string s;
  for (const std::string& w : words) s += (s.empty() ? "" : " ") + w;
  if (s.empty()) s = last;
  // A size mark last (fx_simplefire_m): as a word.
  for (const auto& [mark, word] : {std::pair{" s", ", small"}, std::pair{" m", ", medium"}, std::pair{" l", ", large"}})
    if (s.size() > 2 && s.compare(s.size() - 2, 2, mark) == 0) {
      s = s.substr(0, s.size() - 2) + word;
      break;
    }
  // "wreck" last word stays; sounds say so.
  if (sound) s += " (sound)";
  return s;
}

// The four levels' main partitions, read once (the catalogue and every build use them).
struct LevelData {
  std::string folder;
  Archive archive;
  Partition level;
  bool ok = false;
};
struct Levels {
  std::vector<std::unique_ptr<LevelData>> list;
  Archive common;  // its names only, until LoadCommonData
  bool common_data = false;
  std::deque<Node> made;  // the templates made from blueprints no level places (Template points into it)
  bool ok = false;
};
void LoadCommonData(Levels& lv) {
  if (lv.common_data) return;
  lv.common_data = lv.common.Load(LevelsDir() / "levels-common-00.fbrb", true);
}
// Loaded for a build or the catalogue; a build changes its base level's copy, so each build loads its own.
// The levels are read at once, each on a thread of its own. `only`: this one alone, for a map that takes nothing from others
// (ours: or two, with a space between them).
std::unique_ptr<Levels> LoadLevels(bool common_names = true, const std::string& only = {}) {
  auto out = std::make_unique<Levels>();
  const fs::path dir = LevelsDir();
  std::vector<std::thread> readers;
  for (const BaseLevel& b : BaseLevels()) {
    if (!only.empty() && (" " + only + " ").find(" " + std::string(b.folder) + " ") == std::string::npos) continue;
    out->list.push_back(std::make_unique<LevelData>());
    out->list.back()->folder = b.folder;
    auto read = [&dir, d = out->list.back().get()] {
      try {
        d->ok = d->archive.Load(dir / d->folder / "reduced-level-00.fbrb") &&
                d->level.Load(d->archive.Bytes("levels/" + d->folder + ".dbx")) && d->level.level;
      } catch (const std::exception&) {  // no memory: the level counts as not read
      }
    };
    if (only.empty()) readers.emplace_back(read);
    else read();  // on this thread, whose priority it keeps
  }
  for (std::thread& r : readers) r.join();
  for (const auto& d : out->list)
    if (!d->ok) REXLOG_WARN("BF custom maps: the level {} could not be read", d->folder);
  out->ok = !common_names || out->common.Load(LevelsDir() / "levels-common-00.fbrb", false);
  return out;
}
LevelData* LevelNamed(Levels& lv, const std::string& folder) {
  for (auto& d : lv.list)
    if (d->folder == folder && d->ok) return d.get();
  return nullptr;
}

// The template of each blueprint: the instance placed by `prefer` if it places one, else by the first level (Wake
// Island, Guadalcanal, Iwo Jima, Coral Sea) that does; else one made from the blueprint itself (AddMade).
struct Template {
  const Node* node = nullptr;
  LevelData* level = nullptr;  // the level whose archive has what it needs; null: the common archive (always loaded)
  int count = 0;               // how many the four levels place
  bool made = false;           // made from the blueprint (no level places it singly)
};
std::map<std::string, Template> Templates(Levels& lv, const std::string& prefer) {
  std::map<std::string, Template> t;
  auto take = [&](LevelData& d) {
    for (Node* i : d.level.OfType("Entity.ReferenceObjectData")) {
      const std::string bp = BlueprintOf(*i);
      if (bp.empty()) continue;
      Template& x = t[bp];
      if (!x.node) x.node = i, x.level = &d;
    }
  };
  if (LevelData* p = LevelNamed(lv, prefer)) take(*p);
  for (auto& d : lv.list)
    if (d->ok && d->folder != prefer) take(*d);
  for (auto& d : lv.list)
    if (d->ok)
      for (Node* i : d->level.OfType("Entity.ReferenceObjectData"))
        if (auto it = t.find(BlueprintOf(*i)); it != t.end()) it->second.count++;
  return t;
}

// Every other placeable thing in the game's archives: object blueprints the levels only place inside their grouped
// static models, or not at all (sandbags, cattle fences, razor wire, boulders, palm trees, every vehicle's wreck...),
// ambient effects (fires, smoke, fog, clouds, flies, position lights) and ambient sounds. Each gets a template made
// from a level's own placed instance with its blueprint swapped (the game makes any blueprint from such an instance).
const char* const kMadePrefixes[] = {"objects/", "effects/gameplay/", "effects/firesmoke/", "fx/firesmoke/",
                                     "sound/beach_sfx/ambiences/"};
void AddMade(Levels& lv, std::map<std::string, Template>& t, const std::string& prefer, bool with_common) {
  // The instance every made one starts from: a plain placed object of the preferred level (Wake Island's otherwise).
  const Node* model = nullptr;
  for (const std::string& f : {prefer, std::string("wake_island_s")})
    if (LevelData* d = LevelNamed(lv, f); d && !model)
      for (Node* i : d->level.OfType("Entity.ReferenceObjectData"))
        if (!model && BlueprintOf(*i).find("box_medium/box_medium") != std::string::npos) model = i;
  if (!model) return;
  auto scan = [&](const Archive& a, LevelData* owner) {
    for (const Entry& e : a.entries) {
      const std::string n = Lower(e.name);
      if (n.size() < 5 || n.compare(n.size() - 4, 4, ".dbx") != 0) continue;
      bool wanted = false;
      for (const char* pre : kMadePrefixes) wanted = wanted || n.rfind(pre, 0) == 0;
      if (!wanted || n.find("/tests/") != std::string::npos) continue;
      const std::string key = n.substr(0, n.size() - 4);
      if (t.count(key) || Excluded(key)) continue;
      // Only a partition whose own name repeats its folder's is a blueprint: ".../sandbag_1/sandbag_1" (its meshes and
      // physics are "..._mesh", "..._havok").
      if (key.find("_mesh") != std::string::npos || key.find("_havok") != std::string::npos) continue;
      std::vector<Node> roots;
      if (!ParseDbx(a.Bytes(e), roots) || roots.empty()) continue;
      const std::string primary = Lower(AttrOr(roots[0], "primaryInstance"));
      std::string type, effect_asset;
      bool dynamic = false;
      for (const Node& c : roots[0].children) {
        if (Lower(AttrOr(c, "guid")) == primary) type = AttrOr(c, "type");
        dynamic = dynamic || AttrOr(c, "type") == "GameSharedResources.DynamicModelEntityData";
        if (AttrOr(c, "type") == "Entity.EffectAsset") effect_asset = Lower(AttrOr(c, "guid"));
      }
      const bool object = type == "Entity.ObjectBlueprint" && key.rfind("objects/", 0) == 0;
      const bool effect = type == "Entity.EffectEntityData" && key.rfind("objects/", 0) != 0;
#if defined(BF_DEV_TOOLS)
      // Developer aid: with BF_DEV_CATALOG_DUMP, what the scan leaves out (and its kind) beside the dump.
      if (const char* dump = std::getenv("BF_DEV_CATALOG_DUMP"); dump && *dump && (!(object || effect) ||
                                                                                 (effect && effect_asset.empty())))
        std::ofstream(std::string(dump) + ".skipped", std::ios::app) << key << "\t" << type << "\n";
#endif
      if (!object && !effect) continue;
      if (effect && effect_asset.empty()) continue;
      Node n2 = *model;
      // An object is placed by its blueprint; an effect by its EffectAsset (as Wake Island places its flies), not by the
      // partition's primary EffectEntityData (that crashed the load, run bis_c).
      SetRef(n2, "ReferencedObject", key + "/" + (effect ? effect_asset : primary));
      // As the levels number theirs: dynamic props and effects 0 (an effect numbered crashed the load, run bis_c), the
      // rest numbered (renumbered when placed).
      SetInt(n2, "Enumeration", dynamic || effect ? 0 : 1);
      SetText(n2, "Name", "");
      lv.made.push_back(std::move(n2));
      Template& x = t[key];
      x.node = &lv.made.back(), x.level = owner, x.made = true;
    }
  };
  if (LevelData* p = LevelNamed(lv, prefer)) scan(p->archive, p);
  for (auto& d : lv.list)
    if (d->ok && d->folder != prefer) scan(d->archive, d.get());
  if (with_common) {
    LoadCommonData(lv);
    if (lv.common_data) scan(lv.common, nullptr);
  }
}

// ---- vehicle spawners: their kind from the vehicles they spawn (each team's, or the one), the template the instance
// with no event links (a carrier boat's spawner is linked to its hold and sound) placed by the preferred level first.
std::string VehicleName(const std::string& ref) {  // ".../willys-mb/<id>" -> "willys-mb"
  const size_t b = ref.rfind('/');
  if (b == std::string::npos || b == 0) return {};
  const size_t a = ref.rfind('/', b - 1);
  return ref.substr(a == std::string::npos ? 0 : a + 1, b - (a == std::string::npos ? 0 : a + 1));
}
std::string VehicleKey(const Node& s) {
  std::string us, jp, one;
  if (const Node* list = s.Field("Vehicles"))
    for (const Node& c : list->children) {
      const std::string v = VehicleName(RefOf(c, "Vehicle")), team = TextOf(c, "Team");
      (team == "Team1" ? us : team == "Team2" ? jp : one) = v;
    }
  if (us.empty() && jp.empty() && one.empty()) return VehicleName(RefOf(s, "Vehicle"));
  if (!us.empty() && !jp.empty()) return us == jp ? us : us + "+" + jp;
  return !us.empty() ? us : !jp.empty() ? jp : one;
}
struct VehicleShown {
  const char* key;
  const char* name;
};
// Only these (the air raid bunkers are a whole set of linked entities, not one spawner).
constexpr VehicleShown kVehicles[] = {
    {"willys-mb+kurogane", "jeep (Willys for the US, Kurogane for Japan)"},
    {"m4-sherman+type97-chiha", "tank (Sherman for the US, Chi Ha for Japan)"},
    {"corsair+zero_fighter", "plane (Corsair for the US, Zero for Japan)"},
    {"lcvp-landingcraft", "landing boat"},
    {"willys-mb", "Willys jeep"},
    {"kurogane", "Kurogane jeep"},
    {"m4-sherman", "Sherman tank"},
    {"type97-chiha", "Chi Ha tank"},
    {"corsair", "Corsair plane"},
    {"zero_fighter", "Zero plane"},
    {"aa_bofors", "anti aircraft gun"},
    {"30cal_tripod", "machine gun on a tripod"},
    {"30cal_windowmount", "machine gun in a window"},
};
std::map<std::string, Template> VehicleTemplates(Levels& lv, const std::string& prefer) {
  std::map<std::string, Template> t;
  auto take = [&](LevelData& d) {
    std::unordered_set<std::string> linked;
    for (const Node& c : d.level.Connections()) linked.insert(RefOf(c, "Source")), linked.insert(RefOf(c, "Target"));
    for (Node* i : d.level.OfType("VehicleSpawnEntityData")) {
      if (linked.count(IdOf(*i))) continue;
      Template& x = t[VehicleKey(*i)];
      if (!x.node) x.node = i, x.level = &d;
      x.count++;
    }
  };
  if (LevelData* p = LevelNamed(lv, prefer)) take(*p);
  for (auto& d : lv.list)
    if (d->ok && d->folder != prefer) take(*d);
  return t;
}

// Renames a base level's file for the custom level: "levels/wake_island_s/shaders.dbx" -> "levels/custom_x/shaders.dbx"
// (the case of the first letter kept).
std::string Renamed(std::string name, const std::string& base, const std::string& folder) {
  const std::string lower = Lower(name);
  const size_t at = lower.find(base);
  if (at == std::string::npos) return name;
  std::string to = folder;
  if (std::isupper(static_cast<unsigned char>(name[at]))) to[0] = char(std::toupper(static_cast<unsigned char>(to[0])));
  return name.replace(at, base.size(), to);
}

// ---- the game's own fields a map may change
const PropDef kVehicleProps[] = {
    {"SpawnDelay", "Respawn after (s)", 'f', 1, 600, "Seconds before a new vehicle comes after the last is gone"},
    {"InitializedSpawnDelay", "First spawn after (s)", 'f', 0, 600, "Seconds before the first vehicle of the round"},
    {"SpawnVehicleFromBeginning", "Spawns at the start", 'b', 0, 1, "A vehicle stands there when the round starts"},
    {"AutoSpawn", "Spawns by itself", 'b', 0, 1, "Respawns without being told to by a flag or a trigger"},
    {"MaxVehicles", "Vehicles at once", 'i', 1, 8, "How many of this spawner's vehicles can be out at once"},
    {"MaxVehiclesPerMap", "Of this kind on the map", 'i', 1, 64,
     "How many vehicles of this kind the whole map allows at once. Left as the game's, it is raised to\n"
     "every spawner of this kind the map places plus the game's own number (5 for jeeps and tanks)"},
    {"Immortal", "Cannot be destroyed", 'b', 0, 1, "Its vehicles take no damage"},
    {"TimeUntilAbandoned", "Abandoned after (s)", 'f', 0, 600,
     "Seconds an empty vehicle may stand away from its spawner before it counts as abandoned"},
    {"TimeUntilAbandonedIsDestroyed", "Abandoned destroyed after (s)", 'f', 0, 600,
     "Seconds an abandoned vehicle lasts before it is destroyed (and the spawner makes a new one)"},
    {"KeepAliveRadius", "Keep alive radius (m)", 'f', 0, 500, "Within this of a player an empty vehicle is never abandoned"},
    {"ApplyDamageToAbandondedVehicles", "Damage abandoned vehicles", 'b', 0, 1, "An abandoned vehicle burns down"},
    {"WreckDuration", "Wreck stays (s)", 'f', 0, 600, "Seconds a destroyed vehicle's wreck stays"},
    {"RespawnRange", "Respawn range (m)", 'f', 0, 100, "How near the spawner a new vehicle may appear"},
    {"SpawnAreaRadius", "Spawn area radius (m)", 'f', 0, 50, "The area kept clear for a new vehicle"},
    {"DestroyVehiclesOnDisable", "Destroy when disabled", 'b', 0, 1, "Its vehicles go when the spawner is switched off"},
};
const PropDef kFlagProps[] = {
    {"TimeToGetControl", "Seconds to capture", 'i', 1, 120, "How long one soldier takes to raise the flag"},
    {"TimeToLoseControl", "Seconds to lose", 'i', 1, 120, "How long one enemy takes to lower it"},
    {"MinNrToTakeControl", "Soldiers needed", 'i', 1, 24, "How many soldiers it takes to start a capture"},
    {"MaxCaptureMultiplier", "Most soldiers that speed it", 'i', 1, 24, "Up to this many soldiers capture faster"},
    {"AddedMultiplierPerPlayer", "Speed per extra soldier", 'f', 0, 4, "How much faster each extra soldier makes it"},
    {"ReturnMultiplier", "Return speed", 'f', 0, 10, "How fast a half taken flag goes back when nobody is in it"},
    {"AreaValueTeam1", "Value to the US", 'i', 0, 1000, "How much holding it counts for the US (the ticket bleed)"},
    {"AreaValueTeam2", "Value to Japan", 'i', 0, 1000, "How much holding it counts for Japan (the ticket bleed)"},
    {"EnemyTicketLossWhenCaptured", "Enemy tickets lost on capture", 'i', 0, 500, "Tickets the losing team loses"},
    {"SeesawCapturing", "Seesaw capturing", 'b', 0, 1, "The flag goes down before it goes up for the other team"},
    {"HoistFlag", "Hoist the flag", 'b', 0, 1, "The flag climbs its pole as it is taken"},
    {"LoseControlWhenNotClose", "Lost when nobody holds it", 'b', 0, 1, "Goes neutral when its team leaves it"},
    {"IntruderWarning", "Warn the owners", 'b', 0, 1, "Its owners are told when it is being captured"},
    {"ShowOnMinimap", "On the minimap", 'b', 0, 1, "Shown on the minimap"},
    {"IsVisible", "Visible", 'b', 0, 1, "Its pole and flag are drawn"},
};
const PropDef kTicketProps[] = {
    {"TicketLossPerMin", "Tickets lost a minute", 'i', 0, 600, "The bleed while the other team holds more flags"},
    {"TicketLossWhenLostAllBases", "Tickets lost a minute with no flags", 'i', 0, 600,
     "The bleed while the team holds no flag at all"},
    {"TicketLossPerMinPointCountScale", "Bleed scale (%)", 'i', 0, 1000, "The bleed's scale by how many flags are held"},
    {"TicketLossStart", "Bleed starts at (%)", 'i', 0, 100, "The share of flags the other team must hold to bleed"},
    {"HaltTicketLossOnEqualPointCount", "No bleed when equal", 'b', 0, 1, "No team bleeds while both hold as many flags"},
};
const PropDef* FindProp(const PropDef* defs, size_t n, const std::string& field) {
  for (size_t i = 0; i < n; ++i)
    if (field == defs[i].field) return &defs[i];
  return nullptr;
}
// Writes a map's changed fields into an instance, each as the game stores that field.
template <size_t N>
void ApplyProps(Node& n, const Props& props, const PropDef (&defs)[N]) {
  for (const auto& [field, value] : props) {
    const PropDef* d = FindProp(defs, N, field);
    const Node* f = d ? Field(n, d->field) : nullptr;
    if (!f) continue;
    // Only into a field of the shape its row says (a row whose type was wrong would have rewritten the game's field
    // as another kind of value: level data the game reads wrongly).
    const bool fits = d->kind == 'b' ? f->kind == 6 && f->bytes.size() == 1
                                     : f->kind == 7 && f->array_size == 4 && f->bytes.size() == 4;
    if (!fits) {
      REXLOG_WARN("BF custom maps: the field {} is not stored as its row expects (kind {}, {} bytes): left as it is",
                  d->field, int(f->kind), f->bytes.size());
      continue;
    }
    if (d->kind == 'b') {
      // (anything but these was written as false: "yes", "2", "TRUE")
      if (value == "true" || value == "1") SetByte(n, d->field, true);
      else if (value == "false" || value == "0") SetByte(n, d->field, false);
      continue;
    }
    // A plain decimal number, all of it (junk read as 0 became the low end; hex read as huge): else the game's own.
    double v = 0;
    if (!PropNumber(value, v)) continue;  // "nan" or "inf" (a quoted value) too
    if (d->kind == 'i') SetInt(n, d->field, int32_t(std::clamp(v, d->lo, d->hi)));
    else SetFloat(n, d->field, float(std::clamp(v, d->lo, d->hi)));
  }
}
// An instance's value of each field, as text.
template <size_t N>
std::map<std::string, std::string> ReadProps(const Node& n, const PropDef (&defs)[N]) {
  std::map<std::string, std::string> out;
  for (const PropDef& d : defs) {
    const Node* f = n.Field(d.field);
    if (!f) continue;
    if (d.kind == 'b') {
      out[d.field] = !f->bytes.empty() && f->bytes[0] ? "true" : "false";
    } else if (d.kind == 'i') {
      int32_t v = 0;
      if (f->Int(v)) out[d.field] = std::to_string(v);
    } else {
      float v = 0;
      if (f->Float(v)) out[d.field] = fmt::format("{:g}", v);
    }
  }
  return out;
}

// ---- the build
std::string RoadDecalFrom(const Map& m);  // below: the level a road decal is taken from (Coral Sea's trails)
// BuildRenamedLevel's change to the base level's entries, on the thread building it (null: none).
thread_local const EntryEdit* g_entry_edit = nullptr;
thread_local const LevelChange* g_level_change = nullptr;  // ours: and to the level itself
struct Changes {  // ours: both for one build, however it ends: the next map on this thread is another one
  Changes(const EntryEdit* edit, const LevelChange* change) { g_entry_edit = edit, g_level_change = change; }
  ~Changes() { g_entry_edit = nullptr, g_level_change = nullptr; }
};
bool Build(const Map& m, const fs::path& out) {
  const auto start = std::chrono::steady_clock::now();
  const BaseLevel* base = FindBaseLevel(m.base);
  if (!base) {
    REXLOG_ERROR("BF custom maps: {} starts from \"{}\", which is not one of the four levels", m.id, m.base);
    return false;
  }
  bf::reborn::level_making::part(bf::reborn::level_making::Part::reading);  // ours: for the page that waits
  // Only what a map places comes from another level: Wake Island Frozen has nothing from the other three.
  const bool alone = g_level_change || m.objects.empty() && m.vehicles.empty() && m.flags.empty() && RoadDecalFrom(m).empty();
  auto lv = LoadLevels(true, !alone ? std::string() : g_level_change ? std::string(base->folder) + " " + g_level_change->from : std::string(base->folder));
  LevelData* bl = LevelNamed(*lv, base->folder);
  if (!bl || !lv->ok) {
    REXLOG_ERROR("BF custom maps: the game's level archives could not be read");
    return false;
  }
  if (g_level_change && g_level_change->first && !g_level_change->first(bl->archive, bl->level)) return false;  // ours
  bf::reborn::level_making::part(bf::reborn::level_making::Part::bases);  // ours
  // Its folder: custom_<id>, or the map's second name (IdOfFolder); the level's names and ids follow it.
  const std::string folder = Lower(out.parent_path().filename().string()), space = folder, base_folder = base->folder;
  std::string level_name = LevelOfFolder(folder), level_id = "Custom_" + folder.substr(7);
  // A built-in level variant built as its base level renamed (BuildRenamedLevel: Wake Island Frozen, xmas_frozen.cpp):
  // the level's own name ("Levels/Wake_island_frozen").
  if (folder.rfind("custom_", 0) != 0)
    for (const LevelVariant& v : LevelVariants())
      if (folder == v.folder) level_name = v.level, level_id = std::string(v.level).substr(7);
  std::unordered_set<std::string> have;
  for (const auto& [n, i] : bl->archive.by) have.insert(n);
  for (const auto& [n, i] : lv->common.by) have.insert(n);
  Partition& P = bl->level;
  auto templates = Templates(*lv, base->folder);
  {
    // Objects no level places singly: made from their blueprints; the common archive read only if one is there alone.
    bool missing_any = false;
    for (const Object& o : m.objects) missing_any = missing_any || !templates.count(Lower(o.type));
    if (missing_any) {
      AddMade(*lv, templates, base->folder, false);
      bool still = false;
      for (const Object& o : m.objects) still = still || !templates.count(Lower(o.type));
      if (still) AddMade(*lv, templates, base->folder, true);
    }
  }

  // The level's own name.
  SetAttr(*P.part, "guid", Upper(Guid(space, "partition")));
  SetAttr(*P.level, "id", level_id);
  SetText(*P.level, "Name", level_name);

  // Tickets.
  for (Node* t : P.OfType("TicketCounterEntityData")) {
    const std::string team = TextOf(*t, "TeamId");
    const int n = team == "Team1" ? m.tickets_us : team == "Team2" ? m.tickets_japan : 0;
    if (n > 0) SetInt(*t, "InitialTicketCount", n);
    if (team == "Team1") ApplyProps(*t, m.rules_us, kTicketProps);
    if (team == "Team2") ApplyProps(*t, m.rules_japan, kTicketProps);
  }

  // The base's objects taken away.
  {
    std::unordered_set<std::string> gone;
    for (const std::string& r : m.removed) {
      gone.insert(Lower(r));
      // A level flag removed: its marker, soldier spawns and the places beside them with it.
      if (Node* cp = P.Get(Lower(r)); cp && AttrOr(*cp, "type").find("CapturePointEntityData") != std::string::npos) {
        if (const std::string mm = RefOf(*cp, "MapMarker"); !mm.empty() && mm != "null") gone.insert(mm);
        if (const Node* sp = cp->Field("Spawners"))
          for (const Node& it : sp->children) {
            const std::string s = Lower(AttrOr(it, "ref"));
            gone.insert(s);
            if (Node* sn = P.Get(s))
              if (const Node* alts = sn->Field("AlternativeSpawnPoints"))
                for (const Node& al : alts->children) gone.insert(Lower(AttrOr(al, "ref")));
          }
      }
    }
    if (!m.keep_base_objects) {
      // The ground only: the level's placed objects (not its sky, weather, carriers or the carriers' boat holds) and its
      // grouped man made clutter (StaticModelGroupEntityData: sandbag walls, fences, razor wire; the group's baked
      // physics goes with it). Its rocks, bushes and trees (rigid, middlegrowth and forest groups) stay: the ground's.
      for (Node* i : P.OfType("Entity.ReferenceObjectData")) {
        const std::string bp = BlueprintOf(*i);
        if (bp.find("skydome") == std::string::npos && bp.find("weather/") == std::string::npos &&
            bp.find("aircraftcarrier") == std::string::npos && bp.find("invisible_boat_wall") == std::string::npos)
          gone.insert(IdOf(*i));
      }
      for (Node* i : P.OfType("StaticModelGroupEntityData")) gone.insert(IdOf(*i));
    }
    // The ground's own growth and stones, each a group of the level's (with its baked physics): its forest (every tree),
    // its undergrowth (bushes, ferns, grass tufts) and its rocks.
    if (!m.keep_base_trees)
      for (Node* i : P.OfType("ForestEntityData")) gone.insert(IdOf(*i));
    if (!m.keep_base_bushes)
      for (Node* i : P.OfType("MiddlegrowthModelGroupEntityData")) gone.insert(IdOf(*i));
    if (!m.keep_base_rocks)
      for (Node* i : P.OfType("RigidModelGroupEntityData")) gone.insert(IdOf(*i));
    if (!m.keep_base_flags) {
      // Its lettered flags (a team's base never changes hands and stays: both teams spawn there), each with its marker,
      // its soldier spawns and the places beside them, its vehicle spawners.
      for (Node* cp : P.OfType("CapturePointEntityData")) {
        const Node* locked = cp->Field("UnableToChangeTeam");
        if (locked && !locked->bytes.empty() && locked->bytes[0]) continue;
        gone.insert(IdOf(*cp));
        if (const std::string mm = RefOf(*cp, "MapMarker"); !mm.empty() && mm != "null") gone.insert(mm);
        if (const Node* sp = cp->Field("Spawners"))
          for (const Node& it : sp->children) {
            const std::string s = Lower(AttrOr(it, "ref"));
            gone.insert(s);
            if (Node* sn = P.Get(s))
              if (const Node* alts = sn->Field("AlternativeSpawnPoints"))
                for (const Node& a : alts->children) gone.insert(Lower(AttrOr(a, "ref")));
          }
      }
    }
    // The level's flags without spawning (LevelFlag::spawning off; TekRantGaming, 3 Dec 2026, a tanks map: "you can
    // capture the flags, but you cannot spawn at the flags"): their soldier spawns and the places beside them taken
    // away and out of the flag's list, so the deploy screen never offers them; their vehicle spawners stay. Never a
    // team's base: its soldier spawn is the team's only one.
    for (const LevelFlag& lf : m.level_flags) {
      if (lf.spawning) continue;
      Node* cp = P.Get(Lower(lf.id));
      if (!cp || AttrOr(*cp, "type").find("CapturePointEntityData") == std::string::npos) continue;
      const Node* locked = cp->Field("UnableToChangeTeam");
      if (locked && !locked->bytes.empty() && locked->bytes[0]) {
        REXLOG_WARN("BF custom maps: {}: {} is a team's base: its soldiers still spawn there", m.id, TextOf(*cp, "Name"));
        continue;
      }
      std::vector<std::string> kept;
      size_t taken = 0;
      if (const Node* sp = cp->Field("Spawners"))
        for (const Node& it : sp->children) {
          const std::string s = Lower(AttrOr(it, "ref"));
          const Node* sn = P.Get(s);
          if (!sn || AttrOr(*sn, "type").find("SoldierSpawnEntityData") == std::string::npos) {
            kept.push_back(s);
            continue;
          }
          gone.insert(s), ++taken;
          if (const Node* alts = sn->Field("AlternativeSpawnPoints"))
            for (const Node& a : alts->children) gone.insert(Lower(AttrOr(a, "ref")));
        }
      SetItems(*cp, "Spawners", kept);
      REXLOG_INFO("BF custom maps: {}: no spawning at {}: {} soldier spawns taken away, {} vehicle spawners kept", m.id,
                  TextOf(*cp, "Name"), taken, kept.size());
    }
    if (!gone.empty()) {
      auto& objs = Field(*P.level, "Objects")->children;
      objs.erase(std::remove_if(objs.begin(), objs.end(), [&](const Node& it) { return gone.count(Lower(AttrOr(it, "ref"))) > 0; }),
                 objs.end());
      // The level's event links from or to what is gone (a flag's messages, a carrier boat's hold): gone too.
      auto& conns = P.Connections();
      const size_t before = conns.size();
      conns.erase(std::remove_if(conns.begin(), conns.end(), [&](const Node& c) {
                    return gone.count(RefOf(c, "Source")) > 0 || gone.count(RefOf(c, "Target")) > 0;
                  }),
                  conns.end());
      REXLOG_INFO("BF custom maps: {}: {} of the base's things taken away, {} event links with them", m.id, gone.size(),
                  before - conns.size());
    }
  }

  // The base level's own flags changed: place name, owner, properties; moved with their marker, soldier spawns (and the
  // places beside them), capture area and vehicle spawners.
  for (const LevelFlag& lf : m.level_flags) {
    Node* cp = P.Get(Lower(lf.id));
    if (!cp || AttrOr(*cp, "type").find("CapturePointEntityData") == std::string::npos) {
      REXLOG_WARN("BF custom maps: {}: the level has no flag {}: its changes left out", m.id, lf.id);
      continue;
    }
    if (!lf.name.empty()) SetText(*cp, "LocationName", lf.name), SetText(*cp, "ControlPointName", lf.name);
    if (!lf.owner.empty())
      SetText(*cp, "InitialOwnerTeam", lf.owner == "us" ? "Team1" : lf.owner == "japan" ? "Team2" : "TeamNeutral");
    ApplyProps(*cp, lf.props, kFlagProps);
    if (!lf.moved) continue;
    const Tf was = GetTf(*cp);
    const double d[3] = {lf.pos[0] - was[12], lf.pos[1] - was[13], lf.pos[2] - was[14]};
    std::unordered_set<std::string> shifted;
    auto shift = [&](const std::string& id) {
      Node* n = P.Get(Lower(id));
      if (!n || !shifted.insert(Lower(id)).second) return;
      Tf t = GetTf(*n);
      t[12] += d[0], t[13] += d[1], t[14] += d[2];
      SetTf(*n, t);
    };
    shift(lf.id);
    if (const std::string mm = RefOf(*cp, "MapMarker"); !mm.empty() && mm != "null") shift(mm);
    if (const Node* sp = cp->Field("Spawners"))
      for (const Node& it : sp->children) {
        const std::string s = Lower(AttrOr(it, "ref"));
        shift(s);
        if (Node* sn = P.Get(s))
          if (const Node* alts = sn->Field("AlternativeSpawnPoints"))
            for (const Node& al : alts->children) shift(Lower(AttrOr(al, "ref")));
      }
    // Its capture area: every one of its Geometry's shapes (each a box, Entity.AabbGeometryEntityData, or a ring of
    // points by Next). Not only the first (TekRantGaming, 4 Dec 2026, his tanks map: "the E flag isn't capturable ...
    // the actual hitbox for the capture mechanism still exists in the original location"): Guadalcanal's E, the
    // Japanese bunker, has two boxes, and its second stayed at the old bunker.
    size_t shapes = 0;
    if (const Node* geo = cp->Field("Geometry"))
      for (const Node& g : geo->children) {
        const std::string first = Lower(AttrOr(g, "ref"));
        std::string at = first;
        ++shapes;
        for (int k = 0; k < 500 && !at.empty() && at != "null"; ++k) {
          shift(at);
          Node* pt = P.Get(at);
          at = pt ? RefOf(*pt, "Next") : std::string();
          if (at == first) break;
        }
      }
    for (const std::string& v : FlagVehicles(P, Lower(lf.id))) shift(v);
    REXLOG_INFO("BF custom maps: {}: the level's flag {} moved {:.1f} m with {} of its things ({} capture shapes)", m.id,
                TextOf(*cp, "Name"), std::hypot(d[0], d[2]), shifted.size() - 1, shapes);
  }

  // The map's own playable area: a ring of new boundary points (the level's first point copied for each), the combat
  // area's geometry pointed at it. The planes' wider area (SurroundingGeometry) stays the level's. Not on Coral Sea:
  // everyone spawns in planes outside its soldiers' area, and an area of the map's own left no one a place to spawn
  // (me367b, me404): the level's is kept.
  if (m.area.size() >= 3 && Lower(m.base) == "coral_sea")
    REXLOG_WARN("BF custom maps: {}: Coral Sea keeps the level's playable area: the map's own is left out", m.id);
  if (m.area.size() >= 3 && Lower(m.base) != "coral_sea") {
    Node* ca = nullptr;
    for (Node* i : P.OfType("CombatAreaTriggerEntityData")) ca = ca ? ca : i;
    const Node* geo = ca ? ca->Field("Geometry") : nullptr;
    const Node* model = geo && !geo->children.empty() ? P.Get(Lower(AttrOr(geo->children[0], "ref"))) : nullptr;
    if (model) {
      const Node templ = *model;
      const size_t n = m.area.size();
      std::vector<std::string> ids;
      for (size_t i = 0; i < n; ++i) ids.push_back(Lower(Guid(space, "area/" + std::to_string(i))));
      for (size_t i = 0; i < n; ++i) {
        Node pt = templ;
        SetAttr(pt, "guid", Upper(ids[i]));
        SetTf(pt, TfEuler(m.area[i][0], m.area[i][1], m.area[i][2], 0, 0, 0));
        SetRef(pt, "Next", ids[(i + 1) % n]);
        SetRef(pt, "Previous", ids[(i + n - 1) % n]);
        if (Field(pt, "Waypoint")) SetRef(pt, "Waypoint", "null");
        P.Add(std::move(pt), false);
      }
      SetItems(*ca, "Geometry", {ids[0]});
      REXLOG_INFO("BF custom maps: {}: its own playable area ({} points)", m.id, n);
    } else {
      REXLOG_WARN("BF custom maps: {}: the base level has no combat area to give the map's own", m.id);
    }
  }

  // The base's objects moved or turned.
  for (const Moved& mv : m.moved)
    if (Node* n = P.Get(mv.id)) {
      SetTf(*n, TfEuler(mv.pos[0], mv.pos[1], mv.pos[2], mv.rot[0], mv.rot[1], mv.rot[2]));
      if (!mv.props.empty() && AttrOr(*n, "type").find("VehicleSpawnEntityData") != std::string::npos)
        ApplyProps(*n, mv.props, kVehicleProps);
    }

  // Destruction numbers past the base level's own.
  int32_t next_enum = 0;
  for (Node* i : P.OfType("Entity.ReferenceObjectData")) {
    int32_t e = 0;
    if (IntOf(*i, "Enumeration", e)) next_enum = std::max(next_enum, e);
  }
  // Right after the level's own (20000 and up crashed the load when two such objects stood together, runs bis_p12,
  // bis_p13: the game keeps its numbered objects in a table sized by the numbers). Each numbered object takes two
  // numbers, its own and the next (the four levels number theirs 2 apart: 1014 of Wake Island's 1033 gaps, the rest
  // 1 at a break): numbered one apart, a placed object took the last one's second number and was never made (a
  // placed hangar stood invisible, run me178; with its own number it stood, me187).
  next_enum = next_enum + 2;

  // The placed objects.
  std::map<std::string, std::set<std::string>> needs;  // source level -> partitions it must bring
  std::map<std::string, std::vector<std::string>> flag_vehicles;  // a flag's letter -> its vehicle spawners
  // Made objects' blueprints and the archive that has them: their partitions go on the level's preload list (its
  // LevelReferencedAssetsData): a level loads only what that list names, and an object of the common archive no level
  // lists crashed the load (run bis_a).
  std::vector<std::pair<const Archive*, std::string>> preload;
  int index = 0, missing = 0;
  for (const Object& o : m.objects) {
    auto it = templates.find(Lower(o.type));
    if (it == templates.end() || Excluded(it->first)) {
      ++missing;
      REXLOG_WARN("BF custom maps: {}: no level places \"{}\": left out", m.id, o.type);
      continue;
    }
    Node n = *it->second.node;
    SetAttr(n, "guid", Upper(Guid(space, "object/" + std::to_string(index++))));
    SetTf(n, TfEuler(o.pos[0], o.pos[1], o.pos[2], o.rot[0], o.rot[1], o.rot[2]));
    int32_t e = 0;
#if defined(BF_DEV_TOOLS)
    static const bool keep_enum = [] {
      const char* v = std::getenv("BF_DEV_KEEP_ENUM");
      return v && *v == '1';
    }();
#else
    constexpr bool keep_enum = false;
#endif
    if (IntOf(n, "Enumeration", e) && e != 0 && !keep_enum) SetInt(n, "Enumeration", next_enum), next_enum += 2;
    // Nothing of its old level's own instances (an object set, a shader set) comes along.
    if (Node* sets = Field(n, "ObjectSets")) sets->children.clear();
    if (Field(n, "IsInObjectSet")) SetByte(n, "IsInObjectSet", false);
    for (const char* f : {"MeshShaderSet", "PhysicsMaterialSet"}) {
      const std::string r = RefOf(n, f);
      if (!r.empty() && r != "null" && r.find('/') == std::string::npos) SetRef(n, f, "null");
    }
    // Its look: the blueprint's own ("default"), or one of the shader sets the levels place it with.
    if (o.look == "default") SetRef(n, "MeshShaderSet", "null");
    else if (const CatalogItem* li = FindCatalogItem(o.type);
             !o.look.empty() && li && std::find(li->looks.begin(), li->looks.end(), o.look) != li->looks.end()) {
      // (A look the object does not have is left as the game places it: the Check says so.)
      SetRef(n, "MeshShaderSet", o.look);
      // A look placed in another level: that level's closure of the blueprint comes too (its shaders' textures; a
      // Guadalcanal look on Wake drew nothing without them, me273).
      if (const CatalogItem* ci = FindCatalogItem(o.type))
        for (size_t k = 0; k < ci->looks.size() && k < ci->look_levels.size(); ++k)
          if (ci->looks[k] == o.look && ci->look_levels[k] != base_folder) needs[ci->look_levels[k]].insert(BlueprintOf(n));
    }
    const std::string bp = BlueprintOf(n);
    // From another level: its whole closure is followed (what the base lacks of it is brought, even when the base has
    // the blueprint's own partition).
    if (it->second.level && it->second.level->folder != base_folder) needs[it->second.level->folder].insert(bp);
    if (it->second.made) preload.emplace_back(it->second.level ? &it->second.level->archive : &lv->common, bp);
    P.Add(std::move(n));
  }

  // The vehicle spawners: each the game's own spawner of that kind, its team the one given (the US Team1, Japan
  // Team2; neutral: the spawner's own), its respawn time if given.
  {
    auto vt = VehicleTemplates(*lv, base->folder);
    int vi = 0;
    // How many of a kind the map allows at once (MaxVehiclesPerMap: 5 for the game's own jeeps and tanks): when the
    // map sets none for a kind, its spawners allow their own number plus every spawner of that kind the map places, so
    // each spawns (TekRantGaming, 25 Nov 2026, a map of 45 tank spawners: "not all of them seem to spawn"). The own
    // number still covers the level's spawners of that kind; a number the map sets is kept.
    std::map<std::string, int> per_kind;
    std::set<std::string> kind_set;
    for (const Vehicle& v : m.vehicles) {
      ++per_kind[Lower(v.type)];
      if (double n = 0; PropNumber(PropValue(v.props, "MaxVehiclesPerMap"), n)) kind_set.insert(Lower(v.type));  // (junk: as unset)
    }
    for (const Vehicle& v : m.vehicles) {
      auto it = vt.find(Lower(v.type));
      if (it == vt.end()) {
        ++missing;
        REXLOG_WARN("BF custom maps: {}: no level has a \"{}\" vehicle spawner: left out", m.id, v.type);
        continue;
      }
      Node n = *it->second.node;
      SetAttr(n, "guid", Upper(Guid(space, "vehicle/" + std::to_string(vi))));
      SetText(n, "Name", "Custom_VS" + std::to_string(vi++));
      SetTf(n, TfEuler(v.pos[0], v.pos[1], v.pos[2], v.rot[0], v.rot[1], v.rot[2]));
      if (v.team == "us") SetText(n, "Team", "Team1");
      else if (v.team == "japan") SetText(n, "Team", "Team2");
      if (v.respawn > 0) SetFloat(n, "SpawnDelay", float(std::clamp(v.respawn, 1.0, 600.0)));  // (as the Properties' row)
      ApplyProps(n, v.props, kVehicleProps);
      if (!kind_set.count(Lower(v.type)))
        if (const Node* f = Field(n, "MaxVehiclesPerMap")) {
          int32_t own = 0;
          if (f->Int(own) && own > 0 && per_kind[Lower(v.type)] > 0)
            SetInt(n, "MaxVehiclesPerMap", std::min<int32_t>(64, own + per_kind[Lower(v.type)]));
        }
      std::function<void(const Node&)> refs = [&](const Node& x) {
        if (const std::string* r = x.Attr("ref"); r && r->find('/') != std::string::npos) {
          const std::string part = Lower(r->substr(0, r->rfind('/')));
          if (it->second.level->folder != base_folder) needs[it->second.level->folder].insert(part);
        }
        for (const Node& k : x.children) refs(k);
      };
      refs(n);
      if (!v.flag.empty()) flag_vehicles[v.flag].push_back(IdOf(n));
      P.Add(std::move(n));
    }
  }

  if (g_level_change) {  // ours
    LevelData* other = LevelNamed(*lv, g_level_change->from);
    std::map<std::string, bool> asked;  // (all that a partition stands for is brought, but only what the base does not have)
    if (!other || !g_level_change->run(P, other->level, space, [&](const std::string& part) {
          auto [it, first] = asked.try_emplace(part, false);
          if (first && !Closure(other->archive, have, {part}).empty()) needs[other->folder].insert(part);
        }))
      return false;
  }

  // The flags: each a copy of Wake Island's North Village (its capture point, marker, soldier spawn and the places
  // beside it, the messages of who took it); its vehicles those placed with it.
  if (!m.flags.empty()) {
    LevelData* wake = LevelNamed(*lv, "wake_island_s");
    Partition* W = wake ? &wake->level : nullptr;
    auto need = [&](const char* prefix) {
      Node* n = W ? W->FindPrefix(prefix) : nullptr;
      if (!n) throw std::runtime_error(prefix);
      return *n;
    };
    try {
      const Node w_cp = need("bc931d35"), w_ss = need("4e4d1e98"), w_alt = need("404fecb9"), w_mm = need("c0a74629"),
                 w_tf2 = need("dced12dc"), w_tf1 = need("191482c1"), w_m_axcap = need("2f5fac26"),
                 w_m_your2 = need("28afd888"), w_m_alcap = need("e8471570"), w_m_your1 = need("a1bf8ebc");
      // What the templates refer to in other partitions (the marker's and the spawn's data) comes from Wake Island.
      std::function<void(const Node&)> refs = [&](const Node& x) {
        if (const std::string* r = x.Attr("ref"); r && r->find('/') != std::string::npos) {
          const std::string part = Lower(r->substr(0, r->rfind('/')));
          if (base_folder != "wake_island_s") needs["wake_island_s"].insert(part);
        }
        for (const Node& k : x.children) refs(k);
      };
      for (const Node* t : {&w_cp, &w_ss, &w_alt, &w_mm, &w_tf2, &w_tf1, &w_m_axcap, &w_m_your2, &w_m_alcap, &w_m_your1})
        refs(*t);
      const Node conn_t = P.Connections().at(0);
      auto connect = [&](const std::string& src, const char* sev, const std::string& dst, const char* tev) {
        Node c = conn_t;
        SetRef(c, "Source", src), SetRef(c, "Target", dst);
        Field(c, "SourceEvent")->children.at(0).text = sev;
        Field(c, "TargetEvent")->children.at(0).text = tev;
        P.Connections().push_back(std::move(c));
      };
      int32_t idx = 0;
      for (Node* cp : P.OfType("CapturePointEntityData")) {
        int32_t i = 0;
        if (IntOf(*cp, "Index", i)) idx = std::max(idx, i);
      }
      int fi = 0;
      for (const Flag& fl : m.flags) {
        const std::string L = "flag" + std::to_string(fi++) + "/";
        const double x = fl.pos[0], y = fl.pos[1], z = fl.pos[2];
        const std::string key = fl.name.empty() ? std::string("CQ_MP_BASE_CANAL_OUTPOST") : fl.name;
        Node cp = w_cp;
        SetAttr(cp, "guid", Upper(Guid(space, L + "cp")));
        Field(cp, "Geometry")->children.clear();
        SetText(cp, "Name", "Custom_" + fl.letter);
        SetTf(cp, TfAt(x, y, z));
        SetText(cp, "LocationName", key), SetText(cp, "ControlPointName", key);
        SetText(cp, "InitialOwnerTeam", fl.owner == "us" ? "Team1" : fl.owner == "japan" ? "Team2" : "TeamNeutral");
        SetFloat(cp, "CaptureRadius", float(fl.radius));
        SetInt(cp, "Index", ++idx);
        SetByte(cp, "UnableToChangeTeam", fl.base);
        SetByte(cp, "IsVisible", true), SetByte(cp, "ShowOnMinimap", true);
        ApplyProps(cp, fl.props, kFlagProps);
        const std::string cpg = IdOf(cp);
        Node mm = w_mm;
        SetAttr(mm, "guid", Upper(Guid(space, L + "marker")));
        SetText(mm, "Sid", key);
        SetTf(mm, TfAt(x, y + 7.4, z));
        const std::string mmg = IdOf(mm);
        P.Add(std::move(mm));
        SetRef(cp, "MapMarker", mmg);
        std::vector<std::string> spawners;
        std::vector<Spawn> spawns = fl.spawns;
        if (spawns.empty()) spawns.push_back({{x + 4, y, z + 4}, 0});
        // No spawning at it (Flag::spawning off): no soldier spawn at all, so the deploy screen never offers it; its
        // vehicle spawners stay.
        if (!fl.spawning) spawns.clear();
        std::vector<std::string> alts;
        for (size_t k = 1; k < spawns.size(); ++k) {
          Node al = w_alt;
          SetAttr(al, "guid", Upper(Guid(space, L + "alt" + std::to_string(k))));
          SetTf(al, TfEuler(spawns[k].pos[0], spawns[k].pos[1], spawns[k].pos[2], spawns[k].yaw, 0, 0));
          alts.push_back(IdOf(al));
          P.Add(std::move(al));
        }
        if (!spawns.empty()) {
          Node ss = w_ss;
          SetAttr(ss, "guid", Upper(Guid(space, L + "spawn")));
          SetText(ss, "Name", "Custom_" + fl.letter + "_SS01"), SetText(ss, "LocationNameSid", key);
          SetTf(ss, TfEuler(spawns[0].pos[0], spawns[0].pos[1], spawns[0].pos[2], spawns[0].yaw, 0, 0));
          SetItems(ss, "AlternativeSpawnPoints", alts);
          spawners.push_back(IdOf(ss));
          P.Add(std::move(ss));
        }
        for (const std::string& vg : flag_vehicles[fl.letter]) spawners.push_back(vg);
        SetItems(cp, "Spawners", spawners);
        P.Add(std::move(cp));
        connect(cpg, "OnLost", mmg, "BlinkMarker");
        connect(cpg, "OnFlagInTop", mmg, "StopBlinkMarker");
        struct Team {
          const char* n;
          const Node *filter, *m0, *m1;
        };
        for (const Team& t : {Team{"2", &w_tf2, &w_m_axcap, &w_m_your2}, Team{"1", &w_tf1, &w_m_alcap, &w_m_your1}}) {
          Node tf = *t.filter;
          SetAttr(tf, "guid", Upper(Guid(space, L + "filter" + t.n)));
          const std::string tfg = IdOf(tf);
          P.Add(std::move(tf));
          connect(cpg, "OnCaptured", tfg, "Impulse");
          int j = 0;
          for (const Node* msg : {t.m0, t.m1}) {
            Node mc = *msg;
            SetAttr(mc, "guid", Upper(Guid(space, L + "msg" + t.n + std::to_string(j++))));
            SetText(mc, "SecondMessageSid", key);
            const std::string mg = IdOf(mc);
            P.Add(std::move(mc));
            connect(tfg, "OnImpulse", mg, "SendMessage");
          }
        }
      }
    } catch (const std::exception& e) {
      REXLOG_ERROR("BF custom maps: {}: the flags could not be made (Wake Island's {} not found)", m.id, e.what());
      return false;
    }
  }
  if (g_level_change && g_level_change->after && !g_level_change->after(P, space)) return false;  // ours

  // ---- the archive: the base level's entries, our level, what the objects need from the other levels.
  std::vector<OutEntry> entries;
  const std::string base_part = "levels/" + base_folder + ".dbx";
  const std::string materials = "levels/" + base_folder + "/materials_xenon.dbx";
  std::vector<std::string> sources;  // the other levels objects come from, in the four's order
  // The road decal's level (Coral Sea's trails: Wake Island's dirt road): its shaders, and its terrain and road
  // textures as roots of what is brought from it.
  const std::string road_from = RoadDecalFrom(m);
  if (!road_from.empty()) needs[road_from];
  for (const BaseLevel& b : BaseLevels())
    if (needs.count(b.folder) && b.folder != base_folder) sources.push_back(b.folder);
  std::map<std::string, std::vector<std::string>> material_refs;
  size_t moved_emitters = 0;
  for (const Entry& e : bl->archive.entries) {
    const std::string n = Lower(e.name);
    if (n == base_part) {
      entries.push_back({"levels/" + folder + ".dbx", e.type, WriteDbx(P.roots)});
      continue;
    }
    std::vector<uint8_t> b = bl->archive.Bytes(e);
    if (n == "levels/" + base_folder + "/levelreferencedassetsdata.dbx" && !preload.empty()) {
      Partition ra;
      Node* list = ra.Load(b) && !ra.part->children.empty() ? Field(ra.part->children[0], "ReferencedAssets") : nullptr;
      if (list) {
        std::unordered_set<std::string> listed;
        for (const Node& it : list->children) listed.insert(Lower(it.text));
        size_t added = 0;
        for (const auto& [arc, part] : preload)
          for (const std::string& name : Closure(*arc, {}, {part})) {
            if (name.size() < 5 || name.compare(name.size() - 4, 4, ".dbx") != 0) continue;
            const std::string stem = name.substr(0, name.size() - 4);
            if (!listed.insert(stem).second) continue;
            const Entry* src = arc->Find(name);
            Node item;
            item.tag = "item", item.kind = 2;
            item.text = src ? src->name.substr(0, src->name.size() - 4) : stem;
            list->children.push_back(std::move(item));
            ++added;
          }
        b = WriteDbx(ra.roots);
        REXLOG_INFO("BF custom maps: {}: {} partitions added to the level's preload list", m.id, added);
      }
    }
    if (n == materials) {
      for (const std::string& s : sources) {
        std::vector<uint8_t> merged;
        if (!MergeMaterials(b, LevelNamed(*lv, s)->archive.Bytes("levels/" + s + "/materials_xenon.dbx"), merged,
                            material_refs[s])) {
          REXLOG_ERROR("BF custom maps: {}: the physics materials of {} could not be merged", m.id, s);
          return false;
        }
        b = std::move(merged);
      }
    }
    if (g_entry_edit) (*g_entry_edit)(n, b);
    if (g_level_change && g_level_change->entry)  // ours
      g_level_change->entry(n, b, [&](const std::string& name) { return LevelNamed(*lv, g_level_change->from)->archive.Bytes(name); });
    // The level's own emitters (levels/<level>/emitters/..., fx/..., and objects/... where a plant's emitter is): every
    // muzzle flash, tracer, impact, explosion and debris effect. The engine finds each by the current level's folder
    // and the emitter's own name (FX/Weapons/MuzzleFlashes/..., as the preload list names them), so under the base's
    // folder a custom level had none (TekRantGaming, 25 Nov 2026: "no tank cannon or bullets show and when you break
    // stuff they just brake"; runs me218 against me219, plain Guadalcanal: no muzzle flash in 7 s against many). Moved,
    // not copied: nothing names them by their folder, and two copies would share their ids.
    const std::string own = "levels/" + base_folder + "/";
    if (n.rfind(own + "emitters/", 0) == 0 || n.rfind(own + "fx/", 0) == 0 || n.rfind(own + "objects/", 0) == 0) {
      entries.push_back({Renamed(e.name, base_folder, folder), e.type, std::move(b)});
      ++moved_emitters;
      continue;
    }
    entries.push_back({e.name, e.type, std::move(b)});
  }
  REXLOG_INFO("BF custom maps: {}: {} of the level's emitters under its own name", m.id, moved_emitters);
  // The level's shaders: the base's, and a group of each source level's for what came from there.
  {
    const Entry* e = bl->archive.Find("levels/" + base_folder + "/shaders.dbx");
    Partition sh;
    if (!e || !sh.Load(bl->archive.Bytes(*e))) {
      REXLOG_ERROR("BF custom maps: {}: the base level's shaders could not be read", m.id);
      return false;
    }
    SetAttr(*sh.part, "guid", Upper(Guid(space, "shaders")));
    Node& coll = sh.part->children.at(0);
    Node* groups = Field(coll, "Groups");
    for (const std::string& s : sources) {
      LevelData* sl = LevelNamed(*lv, s);
      Partition ssh;
      if (!ssh.Load(sl->archive.Bytes("levels/" + s + "/shaders.dbx"))) continue;
      Node* sg = Field(ssh.part->children.at(0), "Groups");
      if (!sg || sg->children.empty()) continue;
      groups->children.push_back(sg->children.at(0));
      const std::string single = "levels/" + s + "/shaders/single.res";
      if (const Entry* se = sl->archive.Find(single); se && !have.count(single)) {
        entries.push_back({se->name, se->type, sl->archive.Bytes(*se)});
        have.insert(single);
      }
    }
    entries.push_back({Renamed(e->name, base_folder, folder), e->type, WriteDbx(sh.roots)});
  }
  // The files the engine finds by the level's name.
  for (const char* f : {"animationsoundmap.dbx", "emittertexturealpha.dbx", "emittertexturenormals.dbx",
                        "emittertexturealpha.res", "emittertexturenormals.res"}) {
    const Entry* e = bl->archive.Find("levels/" + base_folder + "/" + f);
    if (!e) continue;
    entries.push_back({Renamed(e->name, base_folder, folder), e->type, bl->archive.Bytes(*e)});
  }
  // The level's particle system: an asset the engine finds by the level's name (Levels/<Name>/EmitterSystem), with the
  // physics debris of every destruction (bricks, boards, beams). Left under the base level's name, a custom level had
  // none: no muzzle flash, tracer, impact or explosion, and things broke without their debris (TekRantGaming, 25 Nov
  // 2026: "no tank cannon or bullets show and when you break stuff they just brake its not animated"). Its own copy
  // under the new name, with ids of its own beside the base's (which stays for anything that names it).
  {
    const Entry* e = bl->archive.Find("levels/" + base_folder + "/emittersystem.dbx");
    Partition es;
    if (!e || !es.Load(bl->archive.Bytes(*e))) {
      REXLOG_ERROR("BF custom maps: {}: the base level's emitter system could not be read", m.id);
      return false;
    }
    const std::string id = Upper(Guid(space, "emittersystem"));
    SetAttr(*es.part, "guid", id), SetAttr(*es.part, "primaryInstance", id);
    Node& sys = es.part->children.at(0);
    SetAttr(sys, "guid", id);
    SetText(sys, "Name", level_name + "/EmitterSystem");
    entries.push_back({Renamed(e->name, base_folder, folder), e->type, WriteDbx(es.roots)});
  }
  {
    const Entry* e = bl->archive.Find("levels/" + base_folder + "_description.dbx");
    Partition d;
    if (!e || !d.Load(bl->archive.Bytes(*e))) {
      REXLOG_ERROR("BF custom maps: {}: the base level's description could not be read", m.id);
      return false;
    }
    const std::string id = Upper(Guid(space, "description"));
    SetAttr(*d.part, "guid", id), SetAttr(*d.part, "primaryInstance", id);
    Node& desc = d.part->children.at(0);
    SetAttr(desc, "guid", id), SetAttr(desc, "id", level_id + "_description");
    SetText(desc, "Name", level_name + "_description");
    SetText(desc, "LevelName", level_name);
    entries.push_back({"levels/" + folder + "_description.dbx", e->type, WriteDbx(d.roots)});
  }
  // What the objects need from each source level, with that level's object textures not here yet (its shader database
  // names some no partition refers to).
  for (const OutEntry& e : entries) have.insert(Lower(e.name));
  size_t brought = 0;
  for (const std::string& s : sources) {
    LevelData* sl = LevelNamed(*lv, s);
    std::vector<std::string> roots(needs[s].begin(), needs[s].end());
    roots.insert(roots.end(), material_refs[s].begin(), material_refs[s].end());
    std::vector<std::string> need = Closure(sl->archive, have, roots);
    std::unordered_set<std::string> got(need.begin(), need.end());
    // The road decal's level: its terrain and road textures (the decal's shader draws with them; no partition names
    // them, so the closure does not find them).
    if (s == road_from)
      for (const Entry& e : sl->archive.entries) {
        const std::string n = Lower(e.name);
        if ((n.rfind("terrains/" + s + "/textures/", 0) == 0 || n.rfind("textures/terrain/roads/", 0) == 0) && !have.count(n) &&
            !got.count(n))
          need.push_back(n), got.insert(n);
      }
    for (const Entry& e : sl->archive.entries) {
      const std::string n = Lower(e.name);
      if (e.type != "XenonTexture" || n.rfind("textures/", 0) != 0 || have.count(n) || got.count(n)) continue;
      if (n.rfind("textures/sky/", 0) == 0 || n.rfind("textures/ui/", 0) == 0 || n.rfind("textures/terrain/", 0) == 0) continue;
      need.push_back(n), got.insert(n);
    }
    std::sort(need.begin(), need.end());
    for (const std::string& n : need) {
      const Entry* e = sl->archive.Find(n);
      entries.push_back({e->name, e->type, sl->archive.Bytes(*e)});
      have.insert(n);
    }
    brought += need.size();
  }
  if (g_level_change && g_level_change->finish &&  // ours
      !g_level_change->finish(entries, folder, [&]() -> const Archive& { LoadCommonData(*lv); return lv->common; }))
    return false;
  bf::reborn::level_making::part(bf::reborn::level_making::Part::packing);  // ours
  if (!WriteArchive(out, entries, g_level_change && g_level_change->pieces)) {
    REXLOG_ERROR("BF custom maps: {} could not be written", out.string());
    return false;
  }
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
  REXLOG_INFO("BF custom maps: built {} from {} ({} objects and vehicles{}, {} entries, {} from other levels) in {} ms", m.id,
              base_folder, m.objects.size() + m.vehicles.size() - size_t(missing),
              missing ? fmt::format(", {} left out", missing) : "",
              entries.size(), brought, ms.count());
  return true;
}

std::string StampOf(const fs::path& map_file) {
  std::string stamp = "recipe " + std::to_string(kRecipe) + " map " + FileHash(map_file);
  for (const BaseLevel& b : BaseLevels()) {
    // its level and terrain files, by size and time (a game update that keeps a size changes the time)
    for (const char* f : {"reduced-level-00.fbrb", "terrain-00.fbrb"}) {
      std::error_code ec;
      const fs::path path = LevelsDir() / b.folder / f;
      const auto size = fs::file_size(path, ec);
      const auto when = ec ? 0 : fs::last_write_time(path, ec).time_since_epoch().count();
      stamp += std::string(" ") + b.folder + "/" + f + " " + std::to_string(ec ? 0 : size) + "@" + std::to_string(when);
    }
  }
  stamp += " game " + std::string(bf1943::BfVersion());  // (the build code changes with the game)
  return stamp;
}

MissingMapNote g_missing;  // the last custom map a joined server plays that this game could not have, and why
std::map<std::string, std::string> g_fetch_why;  // by map id: why the joined server's map could not be had (last ask)

// Old versions of a map fetched from servers: the four newest kept per map (a server that goes back to one needs no
// new download), the rest deleted, so a map changed often does not fill the disk.
void PruneMapCache(const std::string& id, const fs::path& keep) {
  std::error_code ec;
  std::vector<std::pair<fs::file_time_type, fs::path>> had;
  for (fs::directory_iterator it(keep.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
    const fs::path& path = it->path();
    const std::string name = path.filename().string();
    // <id>-<16 hex>.bfmap (and <that>.<n>.<t>.part left by a stopped game)
    const bool part = name.size() > 5 && name.compare(name.size() - 5, 5, ".part") == 0;
    const size_t bf = name.find(".bfmap");
    const std::string base = part && bf != std::string::npos ? name.substr(0, bf + 6) : name;
    if (base.size() != id.size() + 1 + 16 + 6 || base.compare(0, id.size() + 1, id + "-") != 0 ||
        base.compare(base.size() - 6, 6, ".bfmap") != 0 || path == keep)
      continue;
    std::error_code e2;
    if (part) {
      // only one an hour old (another build may be writing a newer one now)
      const auto when = fs::last_write_time(path, e2);
      if (!e2 && fs::file_time_type::clock::now() - when > std::chrono::hours(1)) fs::remove(path, e2);
      continue;
    }
    had.emplace_back(fs::last_write_time(path, e2), path);
  }
  std::sort(had.begin(), had.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  for (size_t i = 3; i < had.size(); ++i) {  // three old ones beside the one kept
    std::error_code e2;
    fs::remove(had[i].second, e2);
  }
}

// The map file a level is built from. A player's game in a match: the joined server's version of the map (its
// SHA-256, asked from the server's host): this game's own copy when it is the same, else the server's file, fetched
// once into the cache (cache\maps\<id>-<hash>.bfmap) and checked. A server, or a match whose host does not answer
// about maps (an older server): the map file found here.
fs::path ResolveMapFile(const std::string& id) {
  const fs::path local = FindMapFile(id);
  const std::string host = REXCVAR_GET(server) ? std::string() : world::JoinedHost();
  auto note_why = [&](const std::string& why) {
    std::lock_guard lock(g_mutex);
    g_fetch_why[id] = why;
  };
  if (host.empty()) {
    if (local.empty()) note_why("this game does not have it, and the match's host is not known");
    return local;
  }
  // Maps come only from a Reborn (official) server's host (world_sync.h JoinedReborn; TekRantGaming, 4 Dec 2026): a
  // community server or a Custom Match plays a custom map only when this game has it already.
  if (!world::JoinedReborn()) {
    if (local.empty()) note_why("this game does not have it, and only the official Reborn servers send maps");
    return local;
  }
  std::string sha, why;
  std::vector<uint8_t> file;
  if (!FetchMap(host, id, false, sha, file, &why)) {
    REXLOG_WARN("BF custom maps: {}: {}; this game's own copy is used{}", id, why, local.empty() ? " (it has none)" : "");
    if (local.empty()) note_why(why);
    return local;
  }
  if (!local.empty() && FileHash(local) == sha) return local;
  fs::path cached;
  {
    std::lock_guard lock(g_mutex);
    cached = g_user / "cache" / "maps" / (id + "-" + sha.substr(0, 16) + ".bfmap");
  }
  if (FileHash(cached) == sha) return cached;
  REXLOG_INFO("BF custom maps: {}: {} the server's version; getting it from {}", id,
              local.empty() ? "this game does not have it:" : "this game's copy differs from", host);
  if (!FetchMap(host, id, true, sha, file, &why)) {
    REXLOG_ERROR("BF custom maps: {}: the map could not be had from the server: {}", id, why);
    note_why(why);
    return {};
  }
  std::error_code ec;
  fs::create_directories(cached.parent_path(), ec);
  // Written whole under a name of its own, then put in place (a short file on a full disk was returned and loaded,
  // then refused as damaged at the next ask); the copy in memory is the checked one.
  static std::atomic<uint32_t> part_n{0};  // (two builds fetching one map at once wrote one .part)
  fs::path tmp = cached;
  tmp += "." + std::to_string(part_n.fetch_add(1)) + "." + std::to_string(
      std::chrono::steady_clock::now().time_since_epoch().count() & 0xFFFFFF) + ".part";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(file.data()), std::streamsize(file.size()));
    f.flush();
  }
  if (fs::file_size(tmp, ec) != file.size() || ec) {
    fs::remove(tmp, ec);
    REXLOG_ERROR("BF custom maps: {}: the server's map could not be saved in {}", id, cached.parent_path().string());
    note_why("this PC could not save the map (is the disk full?)");
    return {};
  }
  fs::rename(tmp, cached, ec);
  if (ec) {
    fs::remove(tmp, ec);
    note_why("this PC could not save the map");
    return {};
  }
  PruneMapCache(id, cached);
  REXLOG_INFO("BF custom maps: {}: got it from the server ({} bytes, SHA-256 {})", id, file.size(), sha.substr(0, 16));
  return cached;
}

// The file of map `id` for the level being loaded, resolved once for a load (a level's files are opened one after
// another; the first, its menus' archive, comes before its main one): asked of the joined server again after 20 s or
// when the match's host changes.
fs::path ResolveCached(const std::string& id) {
  struct Resolved {
    fs::path path;
    std::string host;
    std::chrono::steady_clock::time_point at{};
  };
  static std::mutex mutex;
  static std::map<std::string, Resolved> known;
  const std::string host = REXCVAR_GET(server) ? std::string() : world::JoinedHost();
  const auto now = std::chrono::steady_clock::now();
  {
    std::lock_guard lock(mutex);
    auto it = known.find(id);
    // A map that could not be had is asked for again after 5 s (each ask can wait seconds for an answer).
    if (it != known.end() && it->second.host == host &&
        now - it->second.at < std::chrono::seconds(it->second.path.empty() ? 5 : 20))
      return it->second.path;
  }
  const fs::path path = ResolveMapFile(id);
  std::lock_guard lock(mutex);
  known[id] = {path, host, now};
  return path;
}

// The map's own terrain archive (terrain-00.fbrb beside its level archive; level_variants.cpp answers the level's
// terrain with it): the base level's, its heightfield shaped by the map's strokes. None for a map without strokes.
// A map on a level with no road decals of its own (Coral Sea) whose ground paint lays dirt: the level its trails take
// the dirt road from (Wake Island), else empty. Its shader (in that level's shader database) and the textures it draws
// with come along in the level build (Build: that level made a source, its terrain and road textures brought).
std::string RoadDecalFrom(const Map& m) {
  if (Lower(m.base) != "coral_sea") return {};
  for (const GroundPaint& p : m.paint)
    if (p.layer == "dirt" && !p.erase) return "wake_island_s";
  return {};
}
bool BuildTerrain(const Map& m, const fs::path& out) {
  std::error_code ec;
  if (m.terrain.empty() && m.heightmap.Empty() && m.paint.empty()) {
    fs::remove(out, ec);
    return true;
  }
  const auto start = std::chrono::steady_clock::now();
  Archive a;
  if (!a.Load(LevelsDir() / m.base / "terrain-00.fbrb")) {
    REXLOG_ERROR("BF custom maps: {}: the base level's terrain could not be read", m.id);
    return false;
  }
  std::vector<OutEntry> entries;
  bool shaped = false;
  double box[4] = {}, gy0 = 0, gy1 = 0;  // the heightfield's ground: x0 z0 x1 z1, lowest and highest
  std::vector<uint16_t> ground_h;          // its heights as built (for the paint's trails)
  double water = std::nan("");             // the level's water height (its .Water.Mesh.res): no trail decal under it
  for (const Entry& e : a.entries) {
    std::vector<uint8_t> b = a.Bytes(e);
    const std::string n = Lower(e.name);
    if (n.size() > 15 && n.compare(n.size() - 15, 15, ".water.mesh.res") == 0 && b.size() >= 20 &&
        (b[4] | b[5] | b[6] | b[7]) != 0) {
      // Version, vertex count, then each vertex's x, y, z (big endian floats): the first's y (shader_prep.cpp's reading).
      const uint32_t u = uint32_t(b[12]) << 24 | uint32_t(b[13]) << 16 | uint32_t(b[14]) << 8 | b[15];
      float f;
      std::memcpy(&f, &u, 4);
      if (std::isfinite(f)) water = f;
    }
    if (n.size() > 20 && n.compare(n.size() - 20, 20, ".heightfield-000.res") == 0 && b.size() >= kHeightsAt + 2048ull * 2048 * 2) {
      auto be = [&](size_t at) {
        const uint32_t u = uint32_t(b[at]) << 24 | uint32_t(b[at + 1]) << 16 | uint32_t(b[at + 2]) << 8 | b[at + 3];
        float f;
        std::memcpy(&f, &u, 4);
        return double(f);
      };
      box[0] = be(0), box[1] = be(8), box[2] = be(12), box[3] = be(20), gy0 = be(4), gy1 = be(16);
      shaped = true;
      if (m.terrain.empty() && m.heightmap.Empty()) {
        ground_h.resize(size_t(2048) * 2048);
        for (size_t i = 0; i < ground_h.size(); ++i) ground_h[i] = HeightAt(b, i);
        entries.push_back({e.name, e.type, std::move(b)});
        continue;
      }
      const int side = 2048;
      std::vector<uint16_t> h(size_t(side) * side);
      for (size_t i = 0; i < h.size(); ++i) h[i] = HeightAt(b, i);
      const std::vector<uint16_t> before = h;
      ShapeGround(h, side, be(0), be(8), be(12), be(20), be(4), be(16), m.heightmap, m.terrain);
      if (!m.paint.empty()) ground_h = h;
      // Developer test aid: BF_DEV_TERRAIN_PARTS=heights (the summaries left as the game has them) or summaries (the
      // heights left), to see which part the game draws from where.
#if defined(BF_DEV_TOOLS)
      const char* parts_env = std::getenv("BF_DEV_TERRAIN_PARTS");
      const std::string parts = parts_env ? parts_env : "";
#else
      const std::string parts;
#endif
      if (parts != "summaries")
        for (size_t i = 0; i < h.size(); ++i) SetHeightAt(b, i, h[i]);
      if (parts != "heights" && !ShapeSummaries(b, before, h, side))
        REXLOG_WARN("BF custom maps: {}: the terrain's coarse heights not as expected: the ground far off unchanged", m.id);
      if (!parts.empty()) REXLOG_WARN("BF custom maps: {}: BF_DEV_TERRAIN_PARTS={}", m.id, parts);
    }
    entries.push_back({e.name, e.type, std::move(b)});
  }
  std::string painted;
  if (shaped && !m.paint.empty()) {
    // The ground's paint (ground_paint.h): its grass layer's mask atlas and patch records, left as the level has them
    // when they are not as decoded.
    std::vector<uint8_t>*atlas = nullptr, *visual = nullptr;
    for (OutEntry& e : entries) {
      const std::string n = Lower(e.name);
      if (n.size() > 17 && n.compare(n.size() - 17, 17, "masktileatlas.res") == 0) atlas = &e.bytes;
      if (n.size() > 11 && n.compare(n.size() - 11, 11, ".visual.res") == 0) visual = &e.bytes;
    }
    if (!atlas || !visual) {
      REXLOG_WARN("BF custom maps: {}: the level's terrain has no grass layer to paint: no ground paint", m.id);
    } else {
      const std::vector<uint8_t> a0 = *atlas, v0 = *visual;
      const ground_paint::Result r = ground_paint::Paint(*atlas, *visual, m.paint, box[0], box[1], box[2], box[3]);
      if (!r.ok) {
        *atlas = a0, *visual = v0;
        REXLOG_WARN("BF custom maps: {}: no ground paint ({})", m.id, r.why);
      } else {
        painted = fmt::format(", {} paint dabs over {} blocks of the ground ({}; {} patches reached without that layer, "
                              "{} blocks without a free tile, {} tiles merged{})",
                              m.paint.size(), r.blocks, r.layers, r.patches_without, r.skipped,
                              r.merged, r.grown ? std::string(", the atlas made full height") : std::string());
      }
      // Dirt trails also as the level's road decals (the masks are drawn only near the camera).
      if (ground_h.size() == size_t(2048) * 2048) {
        auto ground = [&](double x, double z) {
          const double fx = (x - box[0]) / (box[2] - box[0]) * 2047, fz = (z - box[1]) / (box[3] - box[1]) * 2047;
          if (!(fx >= 0 && fz >= 0 && fx <= 2047 && fz <= 2047)) return std::nan("");
          const int ix = std::min(int(fx), 2046), iz = std::min(int(fz), 2046);
          const double tx = fx - ix, tz = fz - iz;
          auto at = [&](int x, int z) { return double(ground_h[size_t(z) * 2048 + x]); };
          const double v = (at(ix, iz) * (1 - tx) + at(ix + 1, iz) * tx) * (1 - tz) + (at(ix, iz + 1) * (1 - tx) + at(ix + 1, iz + 1) * tx) * tz;
          const double y = gy0 + v / 65535.0 * (gy1 - gy0);
          // Under the water, none (the beaches the game shows lie up to about 2.5 m under its water mesh: Coral Sea 59 to
          // 61.5 m, me303e).
          return !std::isnan(water) && y < water - 2.5 ? std::nan("") : y;
        };
        int tris = 0, flip = -1;
        std::string why;
        // A level with no decals of its own (Coral Sea): Wake Island's dirt road seeded into it (the level build brings
        // its shader and textures, BringsRoadFrom).
        if (const std::string from = RoadDecalFrom(m); !from.empty()) {
          Archive w;
          std::string seed_why;
          if (w.Load(LevelsDir() / from / "terrain-00.fbrb")) {
            for (const Entry& e : w.entries)
              if (Lower(e.name).size() > 11 && Lower(e.name).rfind(".visual.res") == Lower(e.name).size() - 11) {
                if (!ground_paint::SeedRoadDecal(*visual, w.Bytes(e), flip, seed_why))
                  REXLOG_INFO("BF custom maps: {}: no road decal from {} ({})", m.id, from, seed_why);
                break;
              }
          }
        }
        if (ground_paint::AddTrailDecals(*visual, m.paint, ground, tris, why, flip)) painted += fmt::format(", trails of {} decal triangles", tris);
        else REXLOG_INFO("BF custom maps: {}: no trail decals ({})", m.id, why);
      }
    }
  }
  if (!shaped || !WriteArchive(out, entries)) {
    REXLOG_ERROR("BF custom maps: {}: the terrain could not be shaped", m.id);
    return false;
  }
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
  REXLOG_INFO("BF custom maps: {}: its terrain shaped by {}{} strokes{} in {} ms", m.id,
              m.heightmap.Empty() ? std::string() : fmt::format("an imported heightmap ({0}x{0}, blend {1:.2f}) and ",
                                                                m.heightmap.size, m.heightmap.blend),
              m.terrain.size(), painted, ms.count());
  return true;
}

// A player's game whose custom map cannot be had or built (no copy here and the server's host does not give it, or
// the map is refused here): the level's archive is a stand in, its base level under the map's name (a load of a level
// whose archive is missing ends in a crash: run me152; the base level's own archive in its place does too, since the
// game looks in it for the level's main partition by the map's name), so the load completes; game_menu.cpp then
// leaves the match at once (LeaveWhenLoaded) and says why (TakeMissingMap). `base` is the level CustomMapVariant
// answered the level's other files with. Never kept as the map's build: its stamp is removed.
bool BuildStandIn(const std::string& id, const std::string& base, const fs::path& out, const std::string& reason) {
  {
    std::lock_guard lock(g_mutex);
    g_missing = {id, reason};
    g_loaded.clear();
  }
  if (REXCVAR_GET(server))
    REXLOG_ERROR("BF custom maps: {}: this server cannot play it ({}): its base level ({}) without the map's changes is "
                 "played this round in its place",
                 id, reason, base);
  else
    REXLOG_ERROR("BF custom maps: {}: this game cannot play it ({}): a stand in ({}) loads, and the game leaves the match",
                 id, reason, base);
  std::error_code ec;
  fs::path stamp_file = out;
  stamp_file += ".stamp";
  fs::remove(stamp_file, ec);
  Map m;
  m.id = id, m.name = id, m.base = base;
  fs::create_directories(out.parent_path(), ec);
  if (!Build(m, out) || !BuildTerrain(m, out.parent_path() / "terrain-00.fbrb")) {
    REXLOG_ERROR("BF custom maps: {}: the stand in could not be built either", id);
    return false;
  }
  return true;
}

// The build of a custom map's level: the folder's name gives the map (out is <cache>\custom_<id>\...). `stand_in`: a
// level load's (a player's game loads a stand in when it cannot have the map); the editor's Build fails instead.
bool BuildMapLevel(const fs::path& out, bool stand_in) {
  const std::string folder = Lower(out.parent_path().filename().string());
  const std::string id = IdOfFolder(folder);
  if (id.empty()) return false;
  const fs::path file = ResolveCached(id);
  // A level load that cannot have the map, read it or build it loads a stand in: a player's game then leaves the
  // match; a server plays the stand in for the round (a failed load crashed the server in the game's level code: a map
  // in a rotation cut short or deleted took the server down, me340). The editor's Build fails instead.
  if (file.empty()) {
    REXLOG_ERROR("BF custom maps: the map {} is not on this PC (no {}.bfmap) and the server could not give it", id, id);
    if (!stand_in) return false;
    std::string why;
    {
      std::lock_guard lock(g_mutex);
      auto it = g_fetch_why.find(id);
      why = it != g_fetch_why.end() ? it->second : "the server's host did not answer";
    }
    REXLOG_ERROR("BF custom maps: {}: {}", id, why);  // (the technical why for the log; the player's words are plain)
    const bool not_reborn = !REXCVAR_GET(server) && !world::JoinedHost().empty() && !world::JoinedReborn();
    return BuildStandIn(id, "wake_island_s", out,
                        not_reborn ? TR("Your game does not have this map, and only the official Reborn servers send maps.")
                                   : TR("Your game does not have this map and could not get it from the server."));
  }
  const std::string stamp = StampOf(file);
  fs::path stamp_file = out;
  stamp_file += ".stamp";
  {
    std::ifstream in(stamp_file);
    std::string had((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::error_code ec;
    if (had == stamp && fs::exists(out, ec)) {
      std::lock_guard lock(g_mutex);
      g_loaded = id;
      return true;
    }
  }
  Map m;
  std::string why;
  if (!Load(file, m, &why)) {
    REXLOG_ERROR("BF custom maps: {}: {}", file.string(), why);
    // The parser's own words are for the log above; the player's are plain.
    return stand_in && BuildStandIn(id, "wake_island_s", out,
                                  TR("Your game could not read the map file. It may be damaged, or made by a newer "
                                     "version of the game."));
  }
  // The base CustomMapVariant gave the level's other files (the map's own when it is one of the four).
  const std::string base = FindBaseLevel(m.base) ? m.base : "wake_island_s";
  if (m.id != id) {
    REXLOG_ERROR("BF custom maps: {} says its id is {}, not {}", file.string(), m.id, id);
    return stand_in && BuildStandIn(id, base, out, TRF("The map file your game has under this name is for another map ({}).", m.id));
  }
  {
    std::error_code ec;
    fs::remove(stamp_file, ec);  // the files change now: no stamp until they are whole again
  }
  if (!Build(m, out) || !BuildTerrain(m, out.parent_path() / "terrain-00.fbrb"))
    return stand_in && BuildStandIn(id, base, out, TR("Your game could not build the map from its game files."));
  // Ours: what the archives are, for whoever opens them (level_variants.cpp). What the disk did not take is in memory now: no stamp
  // then, for what lies there is an older one.
  if (!bf::reborn::level_making::kept(out) && !bf::reborn::level_making::kept(out.parent_path() / "terrain-00.fbrb") && bf::reborn::note_level(out))
    std::ofstream(stamp_file, std::ios::trunc) << stamp;
  std::lock_guard lock(g_mutex);
  g_loaded = id;
  return true;
}

// level_variants.cpp's build for a custom map, at a level load.
bool BuildVariant(const fs::path& game, const fs::path& out) {
  (void)game;
  return BuildMapLevel(out, true);
}

}  // namespace

void SetCustomMapRoots(const fs::path& game, const fs::path& user) {
  std::lock_guard lock(g_mutex);
  g_game = game, g_user = user;
#if defined(_WIN32)
  // The game's own maps sit beside the executable (a release's maps folder).
  wchar_t exe[1024] = {};
  GetModuleFileNameW(nullptr, exe, 1024);
  g_exe_dir = fs::path(exe).parent_path();
#else
  std::error_code ec;
  g_exe_dir = fs::read_symlink("/proc/self/exe", ec).parent_path();
#endif
}

// Where the editor saves: bf_maps_dir when set (the editor's own server reads the same folder), else the user's maps.
fs::path UserMapsDir() {
  if (!REXCVAR_GET(bf_maps_dir).empty()) return fs::path(REXCVAR_GET(bf_maps_dir));
  std::lock_guard lock(g_mutex);
  return g_user / "maps";
}

fs::path UserDataDir() {
  std::lock_guard lock(g_mutex);
  return g_user;
}
fs::path GameDataDir() {
  std::lock_guard lock(g_mutex);
  return g_game;
}

fs::path FindMapFile(const std::string& id) {
  if (!ValidId(id)) return {};
  std::vector<fs::path> dirs;
  if (!REXCVAR_GET(bf_maps_dir).empty()) dirs.push_back(fs::path(REXCVAR_GET(bf_maps_dir)));
  {
    std::lock_guard lock(g_mutex);
    dirs.push_back(g_user / "maps");
    dirs.push_back(g_exe_dir / "maps");
  }
  for (const fs::path& d : dirs) {
    std::error_code ec;
    const fs::path p = d / (id + ".bfmap");
    if (fs::is_regular_file(p, ec)) return p;
  }
  return {};
}

std::vector<Map> ListMaps() {
  std::vector<fs::path> dirs;
  if (!REXCVAR_GET(bf_maps_dir).empty()) dirs.push_back(fs::path(REXCVAR_GET(bf_maps_dir)));
  {
    std::lock_guard lock(g_mutex);
    dirs.push_back(g_user / "maps");
    dirs.push_back(g_exe_dir / "maps");
  }
  std::map<std::string, Map> by;
  for (const fs::path& d : dirs) {
    std::error_code ec;
    for (fs::directory_iterator it(d, ec), end; !ec && it != end; it.increment(ec)) {
      if (it->path().extension() != ".bfmap") continue;
      if (it->path().stem().extension() == ".autosave") continue;  // the editor's autosaves (<id>.autosave.bfmap)
      Map m;
      if (Load(it->path(), m) && !by.count(m.id)) by[m.id] = std::move(m);
    }
  }
  std::vector<Map> out;
  for (auto& [id, m] : by) out.push_back(std::move(m));
  return out;
}

// A mesh set's bounding box (decoded 18 Nov 2026 from the game's RigidMeshSet, CompositeMeshSet and SkinnedMeshSet
// resources: after the set's names, each ending in a zero byte, six big endian floats, min x y z then max x y z; the
// first such six that form a box, 2 cm to 500 m a side). 107 of Wake Island's 112 object mesh sets have one (the rest:
// house effects, the sky dome, a particle); the hangar 40 x 11.6 x 26.4 m, a Sherman 2.7 x 2.2 x 5.9 m, a sandbag
// 1.1 x 0.2 x 0.6 m.
bool MeshBox(const std::vector<uint8_t>& d, std::array<float, 6>& out) {
  auto be = [&](size_t i) {
    const uint32_t w = uint32_t(d[i]) << 24 | uint32_t(d[i + 1]) << 16 | uint32_t(d[i + 2]) << 8 | d[i + 3];
    float f;
    std::memcpy(&f, &w, 4);
    return f;
  };
  for (size_t i = 1; i + 24 <= d.size(); ++i) {
    if (d[i - 1] != 0) continue;
    std::array<float, 6> v;
    bool ok = true;
    for (int k = 0; k < 6 && ok; ++k) v[size_t(k)] = be(i + size_t(k) * 4), ok = std::isfinite(v[size_t(k)]) && std::fabs(v[size_t(k)]) < 1000;
    if (!ok) continue;
    bool box = true;
    for (int k = 0; k < 3; ++k) {
      const float size = v[size_t(k) + 3] - v[size_t(k)];
      box = box && size > 0.02f && size < 500;
    }
    if (box) return out = v, true;
  }
  return false;
}

// A mesh's shape, for the editor's live preview of what is placed (TekRantGaming, 25 Nov 2026: "it would be nice to
// be able to see a live preview of the object i am about to place"). Decoded 25 Nov 2026 from the game's MeshData
// resources (<mesh>_lod<N>_data.res): records of a name "lod<N>|<part>" and four big endian words (triangles,
// vertices, the first index, the vertices' byte offset) and a byte (a vertex's size); then the vertices of every
// record and after them the indices (big endian 16 bit, from 0 in each record). A vertex starts with its position as
// three half floats. Each level of detail has a "_ZOnly" record: the whole shape in one, positions only (BarrierSandbag
// lod0: 920 triangles, 812 + 108 of its two others; its vertices span the mesh set's box exactly). That record, or
// else every record. False when the data does not read so.
float HalfFloat(uint16_t h) {
  const uint32_t s = uint32_t(h & 0x8000) << 16, e = (h >> 10) & 0x1F, m = h & 0x3FF;
  uint32_t w;
  if (e == 0) {
    if (m == 0) {
      w = s;
    } else {  // subnormal
      uint32_t mm = m, ee = 113;
      while (!(mm & 0x400)) mm <<= 1, --ee;
      w = s | (ee << 23) | ((mm & 0x3FF) << 13);
    }
  } else if (e == 31) {
    w = s | 0x7F800000 | (m << 13);
  } else {
    w = s | ((e + 112) << 23) | (m << 13);
  }
  float f;
  std::memcpy(&f, &w, 4);
  return f;
}
bool MeshShape(const std::vector<uint8_t>& d, std::vector<std::array<float, 3>>& verts, std::vector<uint16_t>& tris) {
  struct Rec {
    bool zonly;
    uint32_t tris, verts, first, offset, stride;
  };
  auto be32 = [&](size_t i) {
    return uint32_t(d[i]) << 24 | uint32_t(d[i + 1]) << 16 | uint32_t(d[i + 2]) << 8 | d[i + 3];
  };
  std::vector<Rec> recs;
  for (size_t i = 0; i + 5 < d.size() && recs.size() < 64; ++i) {
    if (d[i] != 'l' || d[i + 1] != 'o' || d[i + 2] != 'd' || !std::isdigit(d[i + 3]) || d[i + 4] != '|') continue;
    size_t z = i;
    while (z < d.size() && d[z] != 0) ++z;
    if (z + 17 >= d.size()) return false;
    const std::string name(reinterpret_cast<const char*>(d.data() + i), z - i);
    recs.push_back({name.size() > 6 && name.compare(name.size() - 6, 6, "_ZOnly") == 0, be32(z + 1), be32(z + 5),
                    be32(z + 9), be32(z + 13), d[z + 17]});
    i = z + 17;
  }
  if (recs.empty()) return false;
  uint64_t vb = 0, ib = 0;
  for (const Rec& r : recs) {
    if (r.stride < 6 || r.verts > 65536 || r.tris > 200000) return false;
    vb = std::max<uint64_t>(vb, uint64_t(r.offset) + uint64_t(r.verts) * r.stride);
    ib = std::max<uint64_t>(ib, (uint64_t(r.first) + uint64_t(r.tris) * 3) * 2);
  }
  if (vb + ib > d.size()) return false;
  const size_t start = d.size() - size_t(vb) - size_t(ib);
  std::vector<Rec> use;
  for (const Rec& r : recs)
    if (r.zonly) use = {r};
  if (use.empty()) use = recs;
  verts.clear(), tris.clear();
  for (const Rec& r : use) {
    const size_t base = verts.size();
    if (base + r.verts > 65535) return false;
    for (uint32_t v = 0; v < r.verts; ++v) {
      const size_t o = start + r.offset + size_t(v) * r.stride;
      std::array<float, 3> p;
      for (int k = 0; k < 3; ++k) p[size_t(k)] = HalfFloat(uint16_t(d[o + size_t(k) * 2] << 8 | d[o + size_t(k) * 2 + 1]));
      if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) return false;
      verts.push_back(p);
    }
    for (uint32_t t = 0; t < r.tris * 3; ++t) {
      const size_t o = start + size_t(vb) + (size_t(r.first) + t) * 2;
      const uint16_t ix = uint16_t(d[o] << 8 | d[o + 1]);
      if (ix >= r.verts) return false;
      tris.push_back(uint16_t(base + ix));
    }
  }
  return !tris.empty();
}

const std::vector<CatalogItem>& Catalog() {
  static std::mutex mutex;
  static std::vector<CatalogItem> items;
  static bool built = false;
  std::lock_guard lock(mutex);
  if (built) return items;
  built = true;
  auto lv = LoadLevels(false);
  auto templates = Templates(*lv, "");
  AddMade(*lv, templates, "wake_island_s", true);
  // The looks the levels place each blueprint with (their own MeshShaderSet, a reference into its mesh partition).
  std::map<std::string, std::map<std::string, std::string>> looks_of;  // blueprint -> look -> its level
  for (auto& d : lv->list)
    if (d->ok)
      for (Node* i : d->level.OfType("Entity.ReferenceObjectData")) {
        const std::string ref = Lower(RefOf(*i, "MeshShaderSet"));
        if (ref.find('/') != std::string::npos) looks_of[Lower(BlueprintOf(*i))].emplace(ref, d->folder);
      }
  for (auto& [key, t] : templates) {
    if (Excluded(key) || !t.node) continue;
    CatalogItem c;
    c.key = key;
    c.name = NameOf(key);
    c.made = t.made;
    // What the blueprint itself is made of: health states (whole, broken) make it breakable; an explosion, explosive.
    std::vector<Node> roots;
    const Archive& arc = t.level ? t.level->archive : lv->common;
    if (const Entry* e = arc.Find(key + ".dbx"); e && ParseDbx(arc.Bytes(*e), roots))
      for (const Node& in : roots[0].children) {
        const std::string type = AttrOr(in, "type");
        c.breakable = c.breakable || type == "GameSharedResources.HealthStateData";
        c.explosive = c.explosive || type == "GameSharedResources.ExplosionEntityData";
      }
    // The explosive oil drum explodes through its destruction, without an explosion of its own in the blueprint.
    c.explosive = c.explosive || key.find("explosive") != std::string::npos;
    c.category = CategoryOf(key, c.breakable, c.explosive);
    // Its size: its mesh set (<key>_mesh, or the mesh partition its blueprint refers to).
    {
      std::string mesh = key + "_mesh";
      if (!arc.Find(mesh + ".res"))
        for (const Node& r : roots)
          for (const Node& in : r.children)
            for (const Node& f : in.children) {
              const std::string ref = Lower(AttrOr(f, "ref"));
              if (const size_t at = ref.find("_mesh/"); at != std::string::npos) mesh = ref.substr(0, at + 5);
            }
      std::vector<const Archive*> where{&arc, &lv->common};
      for (auto& d : lv->list)
        if (d->ok) where.push_back(&d->archive);
      for (const Archive* a : where)
        if (const Entry* me = a->Find(mesh + ".res"); me && !c.has_box) c.has_box = MeshBox(a->Bytes(*me), c.box);
      // Its shape for the preview: the most detailed level of detail of at most 1500 triangles (else the least).
      for (const Archive* a : where) {
        if (!c.shape_tris.empty()) break;
        std::vector<std::array<float, 3>> best_v;
        std::vector<uint16_t> best_t;
        for (int lod = 0; lod < 4; ++lod) {
          const Entry* le = a->Find(mesh + "_lod" + std::to_string(lod) + "_data.res");
          if (!le) continue;
          std::vector<std::array<float, 3>> v;
          std::vector<uint16_t> t;
          if (!MeshShape(a->Bytes(*le), v, t)) continue;
          const bool fits = t.size() / 3 <= 1500, best_fits = !best_t.empty() && best_t.size() / 3 <= 1500;
          if (best_t.empty() || (fits && (!best_fits || t.size() > best_t.size())) || (!fits && !best_fits && t.size() < best_t.size()))
            best_v = std::move(v), best_t = std::move(t);
        }
        c.shape = std::move(best_v), c.shape_tris = std::move(best_t);
      }
    }
    c.source = t.level ? t.level->folder : "levels-common";
    c.placed = t.count;
    if (auto lk = looks_of.find(key); lk != looks_of.end())
      for (const auto& [ref, level] : lk->second) c.looks.push_back(ref), c.look_levels.push_back(level);
    // Its surface shaders (the mesh partition's SurfaceShaders) and physics material (its havok partition's parts).
    {
      std::vector<const Archive*> where{&arc, &lv->common};
      for (auto& d : lv->list)
        if (d->ok) where.push_back(&d->archive);
      auto read = [&](const std::string& part, auto&& each) {
        for (const Archive* a : where)
          if (const Entry* e = a->Find(part + ".dbx")) {
            std::vector<Node> rs;
            if (ParseDbx(a->Bytes(*e), rs)) {
              std::function<void(const Node&)> walk = [&](const Node& n) {
                each(n);
                for (const Node& ch : n.children) walk(ch);
              };
              for (const Node& r : rs) walk(r);
            }
            return;
          }
      };
      std::set<std::string> seen;
      read(key + "_mesh", [&](const Node& n) {
        if (AttrOr(n, "name") != "Shader") return;
        std::string ref = Lower(AttrOr(n, "ref"));
        if (const size_t s = ref.rfind('/'); s != std::string::npos) ref = ref.substr(0, s);
        if (!ref.empty() && ref != "null" && seen.insert(ref).second) c.shaders.push_back(ref);
      });
      read(key + "_havok", [&](const Node& n) {
        if (c.physics_material.empty() && AttrOr(n, "name") == "MaterialName") c.physics_material = n.text;
      });
    }
    items.push_back(std::move(c));
  }
  {
    // The numbers in a key, in order ("pileplanks_t03v01_br" -> 3, 1).
    auto numbers = [](const std::string& k) {
      std::vector<int> out;
      for (size_t i = 0; i < k.size();) {
        if (!std::isdigit(static_cast<unsigned char>(k[i]))) {
          ++i;
          continue;
        }
        int v = 0;
        for (; i < k.size() && std::isdigit(static_cast<unsigned char>(k[i])); ++i) v = v * 10 + (k[i] - '0');
        out.push_back(v);
      }
      return out;
    };
    std::map<std::string, std::vector<CatalogItem*>> by_name;
    for (CatalogItem& c : items) by_name[c.name].push_back(&c);
    for (auto& [name, same] : by_name) {
      if (same.size() < 2) continue;
      std::sort(same.begin(), same.end(), [](const CatalogItem* a, const CatalogItem* b) { return a->key < b->key; });
      std::vector<std::vector<int>> nums;
      for (const CatalogItem* c : same) nums.push_back(numbers(c->key));
      // The first place the keys' numbers differ, where every one has a number and no two are the same.
      int at = -1;
      for (size_t k = 0; at < 0 && k < 8; ++k) {
        std::set<int> seen;
        bool ok = true;
        for (const auto& n : nums) ok = ok && k < n.size() && seen.insert(n[k]).second;
        if (ok) at = int(k);
      }
      for (size_t i = 0; i < same.size(); ++i)
        same[i]->name += " " + std::to_string(at >= 0 ? nums[i][size_t(at)] : int(i) + 1);
    }
  }
  // By kind in the editor's order (buildings first, sounds last), then by name with numbers as numbers (boulder 2
  // before boulder 10).
  static const char* kOrder[] = {"Buildings", "Military", "Defences", "Fences and walls", "Props", "Explosive",
                                 "Docks and water", "Lights and wires", "Nature", "Wrecks", "Flags and poles", "Ships",
                                 "Effects", "Ambient sounds"};
  auto rank = [](const std::string& c) {
    for (size_t i = 0; i < std::size(kOrder); ++i)
      if (c == kOrder[i]) return int(i);
    return int(std::size(kOrder));
  };
  auto natural_less = [](const std::string& a, const std::string& b) {
    size_t i = 0, j = 0;
    auto digit = [](char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; };
    while (i < a.size() && j < b.size()) {
      if (digit(a[i]) && digit(b[j])) {
        size_t ie = i, je = j;
        while (ie < a.size() && digit(a[ie])) ++ie;
        while (je < b.size() && digit(b[je])) ++je;
        const long long x = std::stoll(a.substr(i, std::min<size_t>(ie - i, 15)));
        const long long y = std::stoll(b.substr(j, std::min<size_t>(je - j, 15)));
        if (x != y) return x < y;
        i = ie, j = je;
        continue;
      }
      const char ca = char(std::tolower(static_cast<unsigned char>(a[i])));
      const char cb = char(std::tolower(static_cast<unsigned char>(b[j])));
      if (ca != cb) return ca < cb;
      ++i, ++j;
    }
    return a.size() - i < b.size() - j;
  };
  std::sort(items.begin(), items.end(), [&](const CatalogItem& a, const CatalogItem& b) {
    const int ra = rank(a.category), rb = rank(b.category);
    if (ra != rb) return ra < rb;
    if (a.category != b.category) return a.category < b.category;
    return natural_less(a.name, b.name);
  });
  size_t made = 0;
  for (const CatalogItem& c : items) made += c.made;
#if defined(BF_DEV_TOOLS)
  // Developer aid: BF_DEV_CATALOG_DUMP=<file> writes every entry (category, name, key, source, count) to check the
  // categories by eye.
  if (const char* dump = std::getenv("BF_DEV_CATALOG_DUMP"); dump && *dump) {
    std::ofstream o(dump);
    for (const CatalogItem& c : items) {
      o << c.category << '\t' << c.name << '\t' << c.key << '\t' << c.source << '\t' << c.placed
        << (c.breakable ? "\tbreaks" : "") << (c.explosive ? "\texplodes" : "")
        << (c.has_box ? fmt::format("\tbox {:.2f} x {:.2f} x {:.2f}", c.box[3] - c.box[0], c.box[4] - c.box[1],
                                    c.box[5] - c.box[2])
                      : std::string("\tno box"));
      // The template instance's own fields (name=value), to see what a placement could change.
      if (auto it = templates.find(c.key); it != templates.end() && it->second.node)
        for (const Node& f : it->second.node->children) {
          const std::string* nm = f.Attr("name");
          int32_t iv = 0;
          o << '\t' << (nm ? *nm : f.tag) << '='
            << (f.kind == 2              ? f.text
                : f.Int(iv)              ? std::to_string(iv)
                : f.bytes.size() == 1    ? fmt::format("byte {}", int(f.bytes[0]))
                                         : fmt::format("[{} bytes]", f.bytes.size()));
        }
      o << '\n';
    }
    // A few objects' mesh partitions (<key>_mesh) as trees of instance types and fields, to find their sizes.
    std::ofstream mo(std::string(dump) + ".mesh");
    std::function<void(const Node&, int)> tree = [&](const Node& n, int depth) {
      if (depth > 6) return;
      const std::string* nm = n.Attr("name");
      const std::string type = AttrOr(n, "type");
      int32_t iv = 0;
      float fv = 0;
      mo << std::string(size_t(depth) * 2, ' ') << n.tag << (nm ? " " + *nm : "") << (type.empty() ? "" : " [" + type + "]");
      if (n.kind == 2) mo << " = " << n.text.substr(0, 80);
      else if (n.Float(fv) && n.Int(iv)) mo << fmt::format(" = {} / {:g}", iv, fv);
      else if (!n.bytes.empty()) mo << fmt::format(" ({} bytes)", n.bytes.size());
      mo << '\n';
      for (const Node& c : n.children) tree(c, depth + 1);
    };
    // Every level's numbered objects (Enumeration, blueprint), in order: how the game spaces its numbers.
    {
      std::ofstream eo(std::string(dump) + ".enum");
      for (auto& d : lv->list) {
        if (!d->ok) continue;
        std::vector<std::pair<int32_t, std::string>> all;
        for (Node* i : d->level.OfType("Entity.ReferenceObjectData")) {
          int32_t e = 0;
          if (IntOf(*i, "Enumeration", e) && e != 0) all.emplace_back(e, BlueprintOf(*i));
        }
        std::sort(all.begin(), all.end());
        for (const auto& [e, bp] : all) eo << d->folder << '\t' << e << '\t' << bp << '\n';
      }
    }
    // BF_DEV_DUMP_KEYS=<a,b>: those objects' blueprints and template instances too, whole.
    if (const char* keys = std::getenv("BF_DEV_DUMP_KEYS"); keys && *keys) {
      std::stringstream ks(keys);
      std::string want;
      while (std::getline(ks, want, ','))
        for (const CatalogItem& c : items) {
          if (c.key.find(want) == std::string::npos) continue;
          auto it = templates.find(c.key);
          if (it == templates.end() || !it->second.node) continue;
          const Archive& arc = it->second.level ? it->second.level->archive : lv->common;
          mo << "==== template instance of " << c.key << "\n";
          tree(*it->second.node, 0);
          // Every instance the levels place of it (their object set choices, numbers, names).
          for (auto& d : lv->list)
            if (d->ok)
              for (Node* i : d->level.OfType("Entity.ReferenceObjectData"))
                if (BlueprintOf(*i) == c.key) {
                  const Tf at = GetTf(*i);
                  mo << "==== " << d->folder << " instance " << IdOf(*i)
                     << fmt::format(" at {:.1f} {:.1f} {:.1f}", at[12], at[13], at[14]) << "\n";
                  tree(*i, 0);
                  if (const Node* sets = i->Field("ObjectSets"))
                    for (const Node& s : sets->children) mo << "    set ref " << AttrOr(s, "ref") << "\n";
                }
          std::vector<Node> roots;
          if (const Entry* e = arc.Find(c.key + ".dbx"); e && ParseDbx(arc.Bytes(*e), roots) && !roots.empty()) {
            mo << "==== blueprint " << c.key << "\n";
            tree(roots[0], 0);
          }
        }
    }
    int shown = 0;
    for (const CatalogItem& c : items) {
      if (shown >= 4 || c.key.rfind("objects/", 0) != 0) continue;
      auto it = templates.find(c.key);
      const Archive& arc = it != templates.end() && it->second.level ? it->second.level->archive : lv->common;
      const Entry* e = arc.Find(c.key + "_mesh.dbx");
      std::vector<Node> roots;
      if (!e || !ParseDbx(arc.Bytes(*e), roots) || roots.empty()) continue;
      mo << "==== " << c.key << "_mesh\n";
      tree(roots[0], 0);
      ++shown;
    }
  }
#endif
  REXLOG_INFO("BF custom maps: catalogue of {} objects ({} the levels place singly, {} made from their blueprints)",
              items.size(), items.size() - made, made);
  return items;
}

const std::vector<CatalogItem>& VehicleCatalog() {
  static std::mutex mutex;
  static std::vector<CatalogItem> items;
  static bool built = false;
  std::lock_guard lock(mutex);
  if (built) return items;
  built = true;
  auto lv = LoadLevels(false);
  auto vt = VehicleTemplates(*lv, "");
  for (const VehicleShown& s : kVehicles) {
    auto it = vt.find(s.key);
    if (it == vt.end()) continue;
    CatalogItem c;
    c.key = s.key, c.name = s.name, c.category = "Vehicles", c.source = it->second.level->folder;
    c.placed = it->second.count;
    items.push_back(std::move(c));
  }
#if defined(BF_DEV_TOOLS)
  // Developer aid: with BF_DEV_CATALOG_DUMP, every vehicle spawner the levels place, with the event links to and from it
  // (beside the dump, ".spawners"), to see what the catalogue's unlinked templates leave out.
  if (const char* dump = std::getenv("BF_DEV_CATALOG_DUMP"); dump && *dump) {
    std::ofstream o(std::string(dump) + ".spawners");
    for (auto& d : lv->list) {
      if (!d->ok) continue;
      for (Node* i : d->level.OfType("VehicleSpawnEntityData")) {
        const std::string id = IdOf(*i);
        const Tf m = GetTf(*i);
        o << d->folder << '\t' << VehicleKey(*i) << '\t' << id << fmt::format("\t{:.0f} {:.0f} {:.0f}", m[12], m[13], m[14])
          << '\n';
        for (const Node& c : d->level.Connections()) {
          const std::string s = RefOf(c, "Source"), t = RefOf(c, "Target");
          if (s != id && t != id) continue;
          const std::string other = s == id ? t : s;
          const Node* on = d->level.Get(other);
          o << "    " << (s == id ? "to " : "from ") << (on ? AttrOr(*on, "type") : other);
          for (const Node& f : c.children)
            if (const std::string* nm = f.Attr("name"); nm && f.kind == 2) o << ' ' << *nm << '=' << f.text;
          o << '\n';
        }
      }
    }
  }
#endif
  REXLOG_INFO("BF custom maps: {} kinds of vehicle spawner", items.size());
  return items;
}
std::vector<std::array<double, 5>> SpawnPoints(const std::string& level_folder) {
  std::vector<std::array<double, 5>> out;
  Archive a;
  Partition p;
  if (!a.Load(LevelsDir() / level_folder / "reduced-level-00.fbrb") || !p.Load(a.Bytes("levels/" + level_folder + ".dbx")))
    return out;
  for (const char* type : {"SoldierSpawnEntityData", "AlternateSpawnEntityData"})
    for (Node* n : p.OfType(type)) {
      if (AttrOr(*n, "type").find("EndOfRound") != std::string::npos) continue;
      const Tf m = GetTf(*n);
      out.push_back({m[12], m[13], m[14], m[8], m[10]});
    }
  return out;
}

// A capture point's vehicle spawners: what its event links reach (directly or through one team filter) that spawns
// vehicles. The ids, lower case.
std::vector<std::string> FlagVehicles(Partition& p, const std::string& cp) {
  std::vector<std::string> out;
  std::unordered_set<std::string> seen;
  auto targets = [&](const std::string& src) {
    std::vector<std::string> t;
    for (const Node& c : p.Connections())
      if (RefOf(c, "Source") == src) t.push_back(RefOf(c, "Target"));
    return t;
  };
  for (const std::string& t1 : targets(cp)) {
    Node* n1 = p.Get(t1);
    if (!n1) continue;
    const std::string ty = AttrOr(*n1, "type");
    if (ty.find("VehicleSpawnEntityData") != std::string::npos) {
      if (seen.insert(t1).second) out.push_back(t1);
    } else if (ty.find("TeamFilterEntityData") != std::string::npos) {
      for (const std::string& t2 : targets(t1))
        if (Node* n2 = p.Get(t2); n2 && AttrOr(*n2, "type").find("VehicleSpawnEntityData") != std::string::npos)
          if (seen.insert(t2).second) out.push_back(t2);
    }
  }
  return out;
}

const std::vector<BaseFlag>& LevelFlags(const std::string& level_folder) {
  static std::mutex mutex;
  static std::map<std::string, std::vector<BaseFlag>> known;
  std::lock_guard lock(mutex);
  if (auto it = known.find(level_folder); it != known.end()) return it->second;
  auto& out = known[level_folder];
  Archive a;
  Partition p;
  if (!a.Load(LevelsDir() / level_folder / "reduced-level-00.fbrb") || !p.Load(a.Bytes("levels/" + level_folder + ".dbx")))
    return out;
  auto at = [](const Node& n) {
    const Tf m = GetTf(n);
    return std::array<double, 3>{m[12], m[13], m[14]};
  };
  for (Node* cp : p.OfType("CapturePointEntityData")) {
    BaseFlag f;
    f.id = IdOf(*cp);
    f.cp_name = TextOf(*cp, "Name");
    f.place = TextOf(*cp, "LocationName");
    const std::string team = TextOf(*cp, "InitialOwnerTeam");
    f.owner = team == "Team1" ? "us" : team == "Team2" ? "japan" : "neutral";
    const Node* locked = cp->Field("UnableToChangeTeam");
    f.base = locked && !locked->bytes.empty() && locked->bytes[0];
    f.pos = at(*cp);
    if (int32_t word = 0; IntOf(*cp, "CaptureRadius", word)) {  // (a float's bits)
      float r = 0;
      std::memcpy(&r, &word, 4);
      if (std::isfinite(r) && r > 0.5f && r < 1000) f.radius = r;
    }
    // Its Spawners hold its soldier spawns and its own vehicle spawners (a team's tanks there spawn while it holds it);
    // more vehicles may hang off its event links (FlagVehicles).
    std::unordered_set<std::string> vehicle_ids;
    if (const Node* sp = cp->Field("Spawners"))
      for (const Node& it : sp->children)
        if (Node* sn = p.Get(Lower(AttrOr(it, "ref")))) {
          if (AttrOr(*sn, "type").find("VehicleSpawnEntityData") != std::string::npos)
            vehicle_ids.insert(IdOf(*sn)), f.vehicles.push_back(at(*sn));
          else
            f.spawns.push_back(at(*sn));
        }
    for (const std::string& v : FlagVehicles(p, f.id))
      if (Node* vn = p.Get(v); vn && vehicle_ids.insert(v).second) f.vehicles.push_back(at(*vn));
    f.props = ReadProps(*cp, kFlagProps);
    out.push_back(std::move(f));
  }
  return out;
}

const std::vector<std::array<double, 3>>& CombatArea(const std::string& level_folder) {
  static std::mutex mutex;
  static std::map<std::string, std::vector<std::array<double, 3>>> known;
  std::lock_guard lock(mutex);
  if (auto it = known.find(level_folder); it != known.end()) return it->second;
  auto& out = known[level_folder];
  Archive a;
  Partition p;
  if (!a.Load(LevelsDir() / level_folder / "reduced-level-00.fbrb") || !p.Load(a.Bytes("levels/" + level_folder + ".dbx")))
    return out;
  for (Node* ca : p.OfType("CombatAreaTriggerEntityData")) {
    const Node* geo = ca->Field("Geometry");
    if (!geo || geo->children.empty()) continue;
    const std::string first = Lower(AttrOr(geo->children[0], "ref"));
    std::string at = first;
    for (int k = 0; k < 2000; ++k) {
      Node* pt = p.Get(at);
      if (!pt) break;
      const Tf m = GetTf(*pt);
      out.push_back({m[12], m[13], m[14]});
      at = RefOf(*pt, "Next");
      if (at.empty() || at == "null" || at == first) break;
    }
    break;
  }
  return out;
}

int LetteredFlags(const std::string& level_folder) {
  static std::mutex mutex;
  static std::map<std::string, int> known;
  std::lock_guard lock(mutex);
  if (auto it = known.find(level_folder); it != known.end()) return it->second;
  Archive a;
  Partition p;
  int n = 0;
  if (a.Load(LevelsDir() / level_folder / "reduced-level-00.fbrb") && p.Load(a.Bytes("levels/" + level_folder + ".dbx")))
    for (Node* cp : p.OfType("CapturePointEntityData")) {
      const Node* f = cp->Field("UnableToChangeTeam");
      if (!(f && !f->bytes.empty() && f->bytes[0])) ++n;
    }
  return known[level_folder] = n;
}


std::array<double, 3> AnglesOf(const std::array<double, 16>& m) {
  // TfEuler's rows: forward (sy cp, sp, cy cp); right turned by the roll about forward.
  const double k = 180.0 / 3.14159265358979323846;
  const double fx = m[8], fy = m[9], fz = m[10];
  const double pitch = std::asin(std::clamp(fy, -1.0, 1.0));
  const double yaw = std::atan2(fx, fz);
  // The right row without roll, and its roll: r = r0 cr + u0 sr, with r0 = (cy, 0, -sy).
  const double r0[3] = {std::cos(yaw), 0, -std::sin(yaw)};
  const double cr = m[0] * r0[0] + m[1] * r0[1] + m[2] * r0[2];
  const double u0[3] = {-std::sin(yaw) * std::sin(pitch), std::cos(pitch), -std::cos(yaw) * std::sin(pitch)};
  const double sr = m[0] * u0[0] + m[1] * u0[1] + m[2] * u0[2];
  return {yaw * k, pitch * k, std::atan2(sr, cr) * k};
}

const std::vector<BaseObject>& BaseObjects(const std::string& base_folder) {
  static std::mutex mutex;
  static std::map<std::string, std::vector<BaseObject>> known;
  std::lock_guard lock(mutex);
  if (auto it = known.find(base_folder); it != known.end()) return it->second;
  auto& out = known[base_folder];
  Archive a;
  Partition p;
  if (!a.Load(LevelsDir() / base_folder / "reduced-level-00.fbrb") || !p.Load(a.Bytes("levels/" + base_folder + ".dbx")) ||
      !p.level)
    return out;
  std::unordered_set<std::string> listed;
  for (const Node& it : Field(*p.level, "Objects")->children) listed.insert(Lower(AttrOr(it, "ref")));
  for (Node* i : p.OfType("Entity.ReferenceObjectData")) {
    const std::string key = BlueprintOf(*i);
    if (key.empty() || Excluded(key) || !listed.count(IdOf(*i))) continue;
    BaseObject b;
    b.id = IdOf(*i), b.key = key;
    const Tf m = GetTf(*i);
    b.pos = {m[12], m[13], m[14]};
    b.rot = AnglesOf(m);
    out.push_back(std::move(b));
  }
  // Its vehicle spawners (the jeeps, tanks, planes, boats and guns it places), to move, remove or change; one a flag
  // lists among its spawners spawns only while a team holds that flag.
  std::map<std::string, std::string> owned_by;
  for (Node* cp : p.OfType("CapturePointEntityData"))
    if (const Node* sp = cp->Field("Spawners"))
      for (const Node& it : sp->children) owned_by[Lower(AttrOr(it, "ref"))] = TextOf(*cp, "LocationName");
  for (Node* i : p.OfType("VehicleSpawnEntityData")) {
    if (!listed.count(IdOf(*i))) continue;
    const std::string kind = VehicleKey(*i);
    if (kind.empty()) continue;
    BaseObject b;
    b.id = IdOf(*i), b.key = "vehicles/" + kind, b.vehicle = kind;
    const Tf m = GetTf(*i);
    b.pos = {m[12], m[13], m[14]};
    b.rot = AnglesOf(m);
    b.props = ReadProps(*i, kVehicleProps);
    if (auto it = owned_by.find(b.id); it != owned_by.end()) b.flag_place = it->second;
    out.push_back(std::move(b));
  }
  REXLOG_INFO("BF custom maps: {} has {} objects of its own a map may move or remove", base_folder, out.size());
  return out;
}

bool PropNumber(const std::string& value, double& out) {
  if (value.empty() || value.size() > 32 || value.find_first_not_of("+-0123456789.eE") != std::string::npos) return false;
  char* end = nullptr;
  const double v = std::strtod(value.c_str(), &end);
  if (!end || *end != '\0' || !std::isfinite(v)) return false;
  out = v;
  return true;
}
const std::vector<PropDef>& VehicleProps() {
  static const std::vector<PropDef> v(std::begin(kVehicleProps), std::end(kVehicleProps));
  return v;
}
const std::vector<PropDef>& FlagProps() {
  static const std::vector<PropDef> v(std::begin(kFlagProps), std::end(kFlagProps));
  return v;
}
const std::vector<PropDef>& TicketProps() {
  static const std::vector<PropDef> v(std::begin(kTicketProps), std::end(kTicketProps));
  return v;
}
// The game's own values, read once from the level archives.
struct Defaults {
  std::map<std::string, std::map<std::string, std::string>> vehicles;  // kind -> field -> value
  std::map<std::string, std::string> flag;
  std::map<std::string, std::map<std::string, std::string>> tickets;  // "<base>/<team>" -> ...
};
const Defaults& GameDefaults() {
  static std::mutex mutex;
  static Defaults d;
  static bool made = false;
  std::lock_guard lock(mutex);
  if (made) return d;
  made = true;
  auto lv = LoadLevels(false);
  for (auto& [kind, t] : VehicleTemplates(*lv, "wake_island_s")) d.vehicles[kind] = ReadProps(*t.node, kVehicleProps);
  if (LevelData* w = LevelNamed(*lv, "wake_island_s"))
    if (Node* cp = w->level.FindPrefix("bc931d35")) d.flag = ReadProps(*cp, kFlagProps);
  for (auto& l : lv->list)
    if (l->ok)
      for (Node* t : l->level.OfType("TicketCounterEntityData")) {
        const std::string team = TextOf(*t, "TeamId");
        d.tickets[l->folder + "/" + (team == "Team1" ? "us" : "japan")] = ReadProps(*t, kTicketProps);
      }
  return d;
}
std::map<std::string, std::string> VehicleDefaults(const std::string& kind) {
  const auto& v = GameDefaults().vehicles;
  auto it = v.find(kind);
  return it == v.end() ? std::map<std::string, std::string>() : it->second;
}
std::map<std::string, std::string> FlagDefaults() { return GameDefaults().flag; }
std::map<std::string, std::string> TicketDefaults(const std::string& base, const std::string& team) {
  const auto& t = GameDefaults().tickets;
  auto it = t.find(base + "/" + team);
  return it == t.end() ? std::map<std::string, std::string>() : it->second;
}

const std::vector<std::string>& PlaceNames() {
  static std::mutex mutex;
  static std::vector<std::string> names;
  std::lock_guard lock(mutex);
  if (!names.empty()) return names;
  std::set<std::string> s = {"CQ_MP_BASE_CANAL_OUTPOST", "CQ_MP_BASE_IWO_HUT", "CQ_MP_BASE_WAKE_SOUTH_BASE",
                             "CQ_MP_BASE_CANAL_HILL", "CQ_MP_BASE_WAKE_BEACH"};
  auto lv = LoadLevels(false);
  for (auto& d : lv->list)
    if (d->ok)
      for (Node* cp : d->level.OfType("CapturePointEntityData")) {
        const std::string k = TextOf(*cp, "LocationName");
        // (Not Coral Sea's Air Superiority point, CQ_MP_AIRSUPERIORITY: a mode's name, not a place; it was the first
        // name a new flag took, me305f.)
        if (k.rfind("CQ_", 0) == 0 && k.find("AIRSUPERIORITY") == std::string::npos) s.insert(k);
      }
  names.assign(s.begin(), s.end());
  return names;
}

const CatalogItem* FindVehicleKind(const std::string& key) {
  for (const CatalogItem& c : VehicleCatalog())
    if (c.key == key) return &c;
  return nullptr;
}

const CatalogItem* FindCatalogItem(const std::string& key) {
  // By key from a table made once (the editor asks for every placed thing's entry each frame).
  static const std::unordered_map<std::string, const CatalogItem*> by_key = [] {
    std::unordered_map<std::string, const CatalogItem*> m;
    for (const CatalogItem& c : Catalog()) m.emplace(c.key, &c);
    return m;
  }();
  if (auto it = by_key.find(key); it != by_key.end()) return it->second;
  return nullptr;
}

std::string LevelOf(const std::string& id) { return "Levels/Custom_" + id; }
std::string FolderOf(const std::string& id) { return "custom_" + id; }
constexpr const char* kSecondName = "__e";
std::string IdOfFolder(const std::string& folder) {
  if (folder.rfind("custom_", 0) != 0) return {};
  std::string id = folder.substr(7);
  if (id.size() > 3 && id.compare(id.size() - 3, 3, kSecondName) == 0) id.resize(id.size() - 3);
  return ValidId(id) ? id : std::string();
}
std::string LevelOfFolder(const std::string& folder) { return "Levels/Custom_" + folder.substr(7); }
std::string ReloadFolderOf(const std::string& id, const std::string& current_folder) {
  return Lower(current_folder) == FolderOf(id) ? FolderOf(id) + kSecondName : FolderOf(id);
}

const LevelVariant* CustomMapVariant(const std::string& folder) {
  if (IdOfFolder(folder).empty()) return nullptr;
  static std::mutex mutex;
  static std::map<std::string, std::unique_ptr<std::pair<LevelVariant, std::array<std::string, 4>>>> made;
  std::lock_guard lock(mutex);
  // Its base level and title from the map file this load uses (the joined server's version, fetched first if this game
  // lacks it): the level's other files (terrain, menus, voice overs) are its base level's.
  const std::string id = IdOfFolder(folder);
  std::string base = "wake_island_s", title = id;
  Map m;
  if (const fs::path f = ResolveCached(id); !f.empty() && Load(f, m)) {
    if (FindBaseLevel(m.base)) base = m.base;
    if (!m.name.empty()) title = m.name;
  }
  // A map whose base or name changed gets a new entry; the old one is kept, never rewritten: a level load may still
  // read its strings through the pointer it was given (a server alternating them freed them under it). A few strings
  // a change, at most one change each time the cache is asked again (20 s).
  static std::vector<std::unique_ptr<std::pair<LevelVariant, std::array<std::string, 4>>>> retired;
  auto& slot = made[folder];
  if (!slot || slot->second[1] != base || slot->second[3] != title) {
    if (slot) retired.push_back(std::move(slot));
    slot = std::make_unique<std::pair<LevelVariant, std::array<std::string, 4>>>();
    slot->second = {folder, base, LevelOfFolder(folder), title};
    slot->first = {slot->second[0].c_str(), slot->second[1].c_str(), slot->second[2].c_str(), slot->second[3].c_str(),
                   BuildVariant};
  }
  return &slot->first;
}

bool BuildNow(const std::string& id, std::string* why, const std::string& folder) {
  fs::path out;
  {
    std::lock_guard lock(g_mutex);
    out = g_user / "cache" / "levels" / (folder.empty() ? FolderOf(id) : folder) / "reduced-level-00.fbrb";
  }
  if (FindMapFile(id).empty()) {
    if (why) *why = "The map " + id + " has no file.";
    return false;
  }
  if (!BuildMapLevel(out, false)) {
    if (why) *why = "The level could not be built (the log says why).";
    return false;
  }
  return true;
}

bool BuildRenamedLevel(const std::string& base_folder, const fs::path& out, const EntryEdit& edit, const LevelChange* change) {
  Map m;
  m.id = m.name = Lower(out.parent_path().filename().string()), m.base = base_folder;
  std::error_code ec;
  fs::create_directories(out.parent_path(), ec);
  const Changes these(edit ? &edit : nullptr, change);
  return Build(m, out);
}

// Ours.
std::string StandInFor(const LevelVariant& level, const std::string& reason) {
  const fs::path archive = VariantArchive(level.folder);
  std::vector<std::string> bases{level.base_folder};
  for (const BaseLevel& b : BaseLevels())
    if (level.base_folder != std::string_view(b.folder)) bases.push_back(b.folder);
  const bf::reborn::level_making::InMemory in_memory;
  for (const std::string& base : bases) {
    // Its ground and its level are read by the game in the same load. The one that is broken may be the reason for all this.
    if (!bf::reborn::whole_game_file(LevelsDir() / base / "reduced-level-00.fbrb") || !bf::reborn::whole_game_file(LevelsDir() / base / "terrain-00.fbrb")) continue;
    bool good = false;
    try {
      good = BuildRenamedLevel(base, archive);
    } catch (const std::exception& e) {
      REXLOG_ERROR("BF level variants: {}: {} cannot stand in for it: {}", level.folder, base, e.what());
    }
    if (!good) continue;
    REXLOG_ERROR("BF level variants: {} cannot be played here ({}): {} stands in for it, so that the load completes{}", level.folder, reason, base,
                 REXCVAR_GET(server) ? "" : ", and the game leaves the match");
    std::lock_guard lock(g_mutex);
    g_missing = {level.folder, {}, level.folder};
    g_loaded.clear();
    return base;
  }
  REXLOG_ERROR("BF level variants: {} cannot be played here ({}), and none of the game's levels is whole", level.folder, reason);
  return {};
}

bool WriteTexturePicture(const std::vector<uint8_t>& res, const fs::path& out);  // ours: shader_prep.cpp
bool DrawFromLevel(const fs::path& archive, const fs::path& picture) {
  Archive level;
  if (!level.Load(archive)) return false;
  for (const Entry& e : level.entries)
    if (const std::string name = Lower(e.name); name.starts_with("textures/ui/minimap/beach/") && name.ends_with(".res"))
      return WriteTexturePicture(level.Bytes(e), picture);
  return false;
}

#include <bf/reborn/game/air_levels.inc>  // ours: Air Superiority on the islands
#include <bf/reborn/game/large_conquest.inc>  // ours: Large Conquest
#include <bf/reborn/game/rush_level.inc>  // ours: Rush
#include <bf/reborn/game/arran_level.inc>  // ours: the Isle of Arran's two Conquests

MissingMapNote TakeMissingMap() {
  std::lock_guard lock(g_mutex);
  MissingMapNote m;
  std::swap(m, g_missing);
  return m;
}

std::string LoadedMapId() {
  std::lock_guard lock(g_mutex);
  return g_loaded;
}

}  // namespace bf1943::maps
