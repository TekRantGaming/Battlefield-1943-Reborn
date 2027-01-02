// Custom maps (the map editor's, map_editor.cpp): a map file (map_file.h) built into a level from the player's own
// game files (custom_maps.cpp), answered as a level variant (level_variants.cpp): Levels/Custom_<id>.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "level_variants.h"
#include "map_file.h"
#include "terrain_shape.h"

namespace bf1943::lvl { struct Partition; struct OutEntry; struct Archive; }  // level_build.h

namespace bf1943::maps {

// One of the game's objects the editor can place, from what the four levels place.
struct CatalogItem {
  std::string key;       // the blueprint's partition, lower case ("objects/objects/box_medium/box_medium")
  std::string name;      // shown: "box medium"
  std::string category;  // shown: Buildings, Military, Defences, Fences and walls, Props, Explosive, Docks and water,
                         // Lights and wires, Nature, Wrecks, Flags and poles, Effects, Ambient sounds, Ships
  std::string source;    // the level whose instance is the template (wake_island_s ...)
  bool breakable = false;  // its blueprint has health states (whole, broken): it breaks
  bool explosive = false;  // its blueprint has an explosion
  int placed = 0;  // how many the four levels place
  bool made = false;  // no level places it singly: made from its blueprint (custom_maps.cpp AddMade)
  // Its mesh's bounding box, from the game's mesh set (min x y z, max x y z, metres, the object's own axes).
  bool has_box = false;
  std::array<float, 6> box{};
  // Its materials as the game has them (read only): its mesh's surface shaders (partition names), its physics
  // material, and its looks: the other shader sets the game's levels place it with (MeshShaderSet references), which a
  // placed object may take (map_file.h Object::look).
  std::vector<std::string> shaders;
  std::string physics_material;
  std::vector<std::string> looks;
  std::vector<std::string> look_levels;  // the level each look is placed in (its shaders and textures come from there)
  // Its shape for the editor's preview of a placement (custom_maps.cpp MeshShape): one level of detail's triangles,
  // positions in the object's own axes, three indices a triangle. Empty: the box alone.
  std::vector<std::array<float, 3>> shape;
  std::vector<uint16_t> shape_tris;
};

// The folders a map file is looked for in: bf_maps_dir, the user's maps, the game's own (shipped) maps.
void SetCustomMapRoots(const std::filesystem::path& game, const std::filesystem::path& user);
std::filesystem::path UserMapsDir();
std::filesystem::path GameDataDir();
std::filesystem::path UserDataDir();  // the game's files (input\pkg in a dev checkout)
std::filesystem::path FindMapFile(const std::string& id);  // empty: none
std::vector<Map> ListMaps();                                // every map found, by id (the first folder's wins)

// The catalogue (built from the player's level archives the first time, a few seconds; empty if they cannot be read).
const std::vector<CatalogItem>& Catalog();
// The vehicle spawners the four levels place, by kind (key "willys-mb", "willys-mb+kurogane": the US vehicle, then
// Japan's, the team that holds it taking its own; category "Vehicles").
const std::vector<CatalogItem>& VehicleCatalog();
const CatalogItem* FindVehicleKind(const std::string& key);
// Every soldier spawn point of a level (its spawns and the places beside them): position and the way it faces
// (x, y, z, forward x, forward z). Tests place objects in front of each.
std::vector<std::array<double, 5>> SpawnPoints(const std::string& level_folder);
// How many lettered flags (capture points a team can lose; not the bases) a level has: the game letters a map's added
// flags after them (Guadalcanal's A to E, then F).
int LetteredFlags(const std::string& level_folder);
// The base level's own capture points: the lettered flags and the teams' bases, with what moves with one.
struct BaseFlag {
  std::string id;                                // its instance id (lower case)
  std::string cp_name;                           // its own name in the level (MP_XX_South_Base)
  std::string place;                             // its place name (LocationName, a text key)
  std::string owner;                             // "us", "japan" or "neutral" at the start
  bool base = false;                             // a team's base (never changes hands)
  double radius = 20;                            // its capture radius (CaptureRadius) in metres
  std::array<double, 3> pos{};
  std::vector<std::array<double, 3>> spawns;     // its soldier spawns
  std::vector<std::array<double, 3>> vehicles;   // its vehicle spawners (through its team filters)
  std::map<std::string, std::string> props;      // its properties as the level has them (kFlagProps)
};
const std::vector<BaseFlag>& LevelFlags(const std::string& level_folder);
// The base level's playable area (its combat area's boundary), its points in order round it.
const std::vector<std::array<double, 3>>& CombatArea(const std::string& level_folder);

// The base level's own objects (the editor shows them, and a map may move, turn or remove each): its instance id, its
// blueprint (the catalogue's key), where it stands and how it is turned (yaw, pitch, roll in degrees).
struct BaseObject {
  std::string id;
  std::string key;
  std::array<double, 3> pos{};
  std::array<double, 3> rot{};
  std::string vehicle;                         // a vehicle spawner: its kind (VehicleCatalog's key); else empty
  std::map<std::string, std::string> props;    // a vehicle spawner's properties as the level has them
  std::string flag_place;                      // a vehicle spawner one of its flags owns: that flag's place name
};
const std::vector<BaseObject>& BaseObjects(const std::string& base_folder);
// Yaw, pitch and roll (degrees, level_build.h TfEuler's) of a transform's rows.
std::array<double, 3> AnglesOf(const std::array<double, 16>& m);

// The game's own fields a map may change, by kind (the editor's Properties): the field as the game names it, what the
// editor shows, its kind ('f' a decimal number, 'i' a whole number, 'b' yes or no: written as the game stores it, a
// float in a whole number's field breaks it), a range, and a line of help.
struct PropDef {
  const char* field;
  const char* label;
  char kind;
  double lo, hi;
  const char* help;
};
// A Property's text as the build reads a number: a plain decimal, all of it, finite, at most 32 characters (anything
// else: the game's own value is left).
bool PropNumber(const std::string& value, double& out);
const std::vector<PropDef>& VehicleProps();  // a vehicle spawner's (VehicleSpawnEntityData)
const std::vector<PropDef>& FlagProps();     // a flag's (CapturePointEntityData)
const std::vector<PropDef>& TicketProps();   // a team's ticket counter's (TicketCounterEntityData)
// The game's own value of each field (text, as PropValue gives): a vehicle kind's spawner, a flag (Wake Island's, the
// flags' template), a base level's team ("us", "japan").
std::map<std::string, std::string> VehicleDefaults(const std::string& kind);
std::map<std::string, std::string> FlagDefaults();
std::map<std::string, std::string> TicketDefaults(const std::string& base, const std::string& team);

// The place names the four levels' flags use (the game's own text keys, CQ_MP_BASE_...).
const std::vector<std::string>& PlaceNames();
const CatalogItem* FindCatalogItem(const std::string& key);

// Levels/Custom_<id> and its folder custom_<id>.
std::string LevelOf(const std::string& id);
std::string FolderOf(const std::string& id);
// A map's second name, custom_<id>__e (Levels/Custom_<id>__e): the editor's builds load the map under its two names in
// turn, since a server told to load the level it already plays keeps that level's files (the new build unseen).
std::string IdOfFolder(const std::string& folder);  // custom_<id> or custom_<id>__e: <id>; else ""
std::string LevelOfFolder(const std::string& folder);
// The folder an editor build of map `id` loads, the level now loaded being `current_folder`.
std::string ReloadFolderOf(const std::string& id, const std::string& current_folder);
// For a level variant folder "custom_<id>": its variant (build reads the map file), or null.
const LevelVariant* CustomMapVariant(const std::string& folder);
// A built-in level variant's reduced-level-00.fbrb (`out`, in its folder <cache>\levels\<variant>\) that is the base
// level unchanged under the variant's own name (LevelVariants()' level): Wake Island Frozen (xmas_frozen.cpp), whose
// difference is its terrain.
// `edit` may change any of the base level's own entries on the way (its lower case name, its bytes): Wake Island
// Frozen's ice friction in the level's materials.
using EntryEdit = std::function<void(const std::string& name, std::vector<uint8_t>& bytes)>;
// Ours: `change` may change the level itself, with another of the four at hand to take from (bf/reborn/game/air_levels.inc).
struct LevelChange {
  const char* from;  // that other level's folder
  // The level, the other one, the space of the new ids, and what brings a partition of the other level; false: it failed.
  std::function<bool(lvl::Partition& level, lvl::Partition& other, const std::string& space, const std::function<void(const std::string&)>& bring)> run;
  // One of the archive's entries on its way (its lower case name, its bytes), with the other level's entries to look into.
  std::function<void(const std::string& name, std::vector<uint8_t>& bytes, const std::function<std::vector<uint8_t>(const std::string&)>& other)> entry;
  // The level once Reborn's builder has put the map's flags, vehicles and objects into it (bf/reborn/game/rush_level.inc).
  std::function<bool(lvl::Partition& level, const std::string& space)> after = {};
  // All of the archive's entries as they are about to be written, the level's folder in lower case, and what gives the game's
  // common files with their data (bf/reborn/rush_station.h).
  std::function<bool(std::vector<lvl::OutEntry>& entries, const std::string& folder, const std::function<const lvl::Archive&()>& common)> finish = {};
  // The base's level before anything else is done to it: another one can be put in its place (bf/reborn/game/rush_level.inc).
  std::function<bool(lvl::Archive& archive, lvl::Partition& level)> first = {};
  bool pieces = false;  // its archive is packed side by side (lvl::WriteArchive)
};
bool BuildRenamedLevel(const std::string& base_folder, const std::filesystem::path& out, const EntryEdit& edit = {}, const LevelChange* change = nullptr);
// Ours: Air Superiority on the islands, for LevelVariants().
std::vector<LevelVariant> AirLevels();
// Ours: Large Conquest, the three islands in one sea (bf/reborn/game/large_conquest.inc).
std::vector<LevelVariant> LargeLevels();
// Ours: Rush on each of its maps (bf/reborn/game/rush_level.inc).
std::vector<LevelVariant> RushLevels();
// Ours: the Isle of Arran in Conquest and Large Conquest (bf/reborn/game/arran_level.inc).
std::vector<LevelVariant> ArranLevels();
// Builds the level archive for map `id` now (the editor's Build); false with the reason.
bool BuildNow(const std::string& id, std::string* why, const std::string& folder = "");
// The level loaded last was built from map `id`'s file with this hash ("" when no custom map is loaded).
std::string LoadedMapId();
// A custom map a joined server plays that this player's game could not have or build: a stand in level loaded in its
// place so the load completes, and the game must leave the match (game_menu.cpp). Its id and the reason in plain
// words (a sentence or two for the player's notice), taken once; id empty: none.
struct MissingMapNote {
  std::string id, reason;
  std::string folder;  // ours: a level of our own that this PC could not make: the id is its folder too, and there is no reason
};
MissingMapNote TakeMissingMap();
// Ours: a level of our own could not be made. Another of the game's levels stands in for it under its name, in memory alone, so that
// the load completes: the game's loader ends the program on a level that is not there. TakeMissingMap says it then, and a player's
// game leaves the match. The folder of the level that stands in, whose other files have to go with it. Empty: none of the
// game's levels is whole.
std::string StandInFor(const LevelVariant& level, const std::string& reason);
// Ours: the pause menu's picture out of a level of our own that is finished.
bool DrawFromLevel(const std::filesystem::path& archive, const std::filesystem::path& picture);

}  // namespace bf1943::maps
