// A custom map's file (the map editor, map_editor.cpp; built into a level by custom_maps.cpp): <id>.bfmap, TOML. It
// holds only our own placements and settings: which of the game's objects go where (by the game's own names for
// them), the flags, spawns and vehicles, the map's name and rules. Never game data: every player's game builds the
// level from its own game files.
#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace bf1943::maps {

constexpr int kFormat = 1;

// Fields of the game's own data changed from the template's (custom_maps.h PropDefs: which fields, their kinds): the
// field's name and its value as text ("12.5", "3", "true"). Kept in the order set; written as a TOML inline table.
using Props = std::vector<std::pair<std::string, std::string>>;
std::string PropValue(const Props& p, const std::string& field);  // empty: not changed
void SetPropValue(Props& p, const std::string& field, const std::string& value);  // empty value: back to the template's

// The editor's own notes on a placed thing (its scene outliner): a name of the person's, the folder it is listed in,
// hidden in the editor's view, locked against picking and moving, and a group (unit: every one of its folder that is a
// unit too is picked, moved and turned as one; Ctrl G in the editor). Never read by the level build: the game makes the
// thing the same whatever they say. Written only when set. Names and folders: letters, digits, spaces and _ - . up to
// kMaxLabel.
constexpr size_t kMaxLabel = 48;
struct EditorMeta {
  std::string label, group;
  bool hidden = false, locked = false, unit = false;
  // The record's own keys this version does not know (a hand edit, another tool): kept as TOML lines and written back.
  std::string kept;
  bool Empty() const { return label.empty() && group.empty() && !hidden && !locked && !unit && kept.empty(); }
};

// An object of the game's: its blueprint (the game's own partition name, "objects/objects/box_medium/box_medium"),
// where it stands and how it is turned (yaw, pitch, roll in degrees).
struct Object {
  std::string type;
  std::array<double, 3> pos{};
  std::array<double, 3> rot{};
  EditorMeta meta;
  // Its look (25 Nov): empty, as the game's template instance has it; "default", the blueprint's own; or one of the
  // shader sets the levels place the blueprint with (catalogue CatalogItem::looks), a reference in its own folder.
  std::string look;
};

// A vehicle spawner: one of the game's spawners (its kind is the spawner's catalogue name, "corsair" ...), which
// spawns and respawns its vehicle.
struct Vehicle {
  std::string type;
  std::array<double, 3> pos{};
  std::array<double, 3> rot{};
  std::string team = "neutral";  // "us", "japan", "neutral" (the flag's owner when it belongs to a flag)
  std::string flag;              // the flag it belongs to (its owner's team takes it), or empty
  double respawn = 0;            // seconds; 0: the game's own for that spawner
  Props props;                   // the spawner's fields changed (custom_maps.h VehicleProps)
  EditorMeta meta;
};

struct Spawn {
  std::array<double, 3> pos{};
  double yaw = 0;
};

// A capture flag: its place, the place name players read (one of the game's own names, OUTPOST ...), who holds it at
// the start, its soldier spawns.
struct Flag {
  std::string letter;  // "A"...
  std::string name;    // the game's text key for its name ("CQ_MP_BASE_CANAL_OUTPOST")
  std::array<double, 3> pos{};
  double radius = 20;
  std::string owner = "neutral";  // "us", "japan", "neutral"
  bool base = false;               // a team's base: never changes hands
  // Soldiers may spawn at it while their team holds it (false: a flag to take and hold, never a spawn point;
  // TekRantGaming, 25 Nov 2026: "it would be nice to be able to disable spawning at that flag").
  bool spawning = true;
  std::vector<Spawn> spawns;
  Props props;                     // the capture point's fields changed (custom_maps.h FlagProps)
  // The editor's own, never in the file: where the flag stood when its spawns were last placed round it (NaN: not
  // yet known). A flag moved by any of the editor's ways carries its spawns (map_editor.cpp FollowFlags).
  std::array<double, 3> spawns_at{std::nan(""), 0, 0};
};

// A stroke of terrain shaping, applied in order to the base level's ground when the map is built: "raise" and
// "lower" by amount metres at the middle, "flatten" towards pos's height (amount 0 to 1, how far), "smooth" (amount 0 to
// 1); a soft edge out to radius.
struct Stroke {
  std::string shape = "raise";
  std::array<double, 3> pos{};
  double radius = 10, amount = 2;
  // 0 to 0.95: the share of the radius at full strength before the soft edge (0: soft all the way). "level" (a flat
  // pad with a short ramp: flatten with a hard edge) and "noise" (rough ground, amount metres up and down) since 25 Nov.
  double hardness = 0;
  bool square = false;  // the brush square, not round (25 Nov); "erode" (thermal erosion, amount 0 to 1) since 25 Nov
};

// Ground paint (25 Nov): a dab of the brush on the level's grass layer, laid when the level is built (ground_paint.h).
// "dirt" takes the grass away so the level's earth shows; "grass" brings it back (or lays it where there was none).
// In order: a later dab over an earlier one wins. Up to kMaxPaint dabs.
constexpr size_t kMaxPaint = 20000;
// layer: "dirt" or "grass" (the brushes that pick the level's own layers), or one surface layer by name ("sand",
// "dirtyard", "concrete", "grass" with erase) painted on, or taken away with erase. strength: how far the mask
// goes (1: all the way).
bool PaintLayerKnown(const std::string& layer);
struct GroundPaint {
  std::string layer = "dirt";
  std::array<double, 2> pos{};  // x z
  double radius = 3;            // 0.5 to 100 m
  double hardness = 0.5;        // as a stroke's: 0 to 0.95
  double strength = 1;          // 0.05 to 1
  bool erase = false;           // the layer taken away instead of laid
};

// One of the base level's own flags changed (found by its capture point's id): moved (its marker, soldier spawns,
// capture area and vehicle spawners with it), its place name, who holds it at the start, its properties.
struct LevelFlag {
  std::string id;                 // the capture point's instance id in the level (lower case)
  bool moved = false;
  std::array<double, 3> pos{};    // where it stands (when moved)
  std::string name;               // its place name (the game's text key); empty: the level's
  std::string owner;              // "us", "japan" or "neutral"; empty: the level's
  Props props;                    // changed properties (kFlagProps), as a flag's
  // Soldiers may spawn at it while their team holds it (false: its soldier spawn taken away, its vehicles kept; a flag
  // only to take and hold. TekRantGaming, 3 Dec 2026, a tanks map: "you can capture the flags, but you cannot spawn at
  // the flags. You can only spawn at your headquarters").
  bool spawning = true;
};

// One of the base level's own objects moved or turned (its instance id, as the level names it).
struct Moved {
  std::string id;
  std::array<double, 3> pos{};
  std::array<double, 3> rot{};
  Props props;  // a vehicle spawner's changed properties (kVehicleProps)
};

// The map's own world, its clock and weather (as a match's host keeps them: world_sync.h Settings): set, the match's
// host takes it when it loads the map (gm_host.cpp; a server's own world settings otherwise). Written only when set.
struct World {
  bool set = false;
  bool day_night = false;  // the light follows the clock
  double hour = 16, day_minutes = 0, cloud_cover = 0.35, cloud_rate = 0.33, weather = 0, fog = 0, ground_fog = 0,
         wind = 0.3, cloud_height = 450;
};

// A heightmap imported into the map (the editor's Terrain tab, from a greyscale PNG): size x size heights over the base
// level's whole ground (its corners on the heightfield's), in the heightfield's own scale (0 to 65535 from the level's
// lowest to highest; the editor's Export writes the same), laid over the level's ground by blend (0: the level's, 1:
// the import's) before the strokes. Kept in the map file itself (players' games get only the map file): rows of
// differences, deflated, base64. Empty: none.
constexpr int kHeightmapMin = 16, kHeightmapMax = 1024;
struct Heightmap {
  int size = 0;
  double blend = 1;
  // size x size, rows in z, cells in x; shared (never changed once made): the editor's undo steps copy the map.
  std::shared_ptr<const std::vector<uint16_t>> h;
  bool Empty() const { return size == 0 || !h; }
};
std::string HeightmapText(const Heightmap& hm);                     // the data string as the file keeps it
bool HeightmapFromText(const std::string& text, int size, Heightmap& out);  // false: not one

struct Map {
  int format = kFormat;
  std::string id;           // lower case letters, digits and _: its level is Levels/Custom_<id>
  std::string name;         // as players read it
  std::string description;
  std::string author;
  std::string base;         // the level it starts from: wake_island_s, guadal_canal, iwo_jima_s, coral_sea
  std::string mode = "conquest";
  int tickets_us = 0, tickets_japan = 0;  // 0: the base level's
  Props rules_us, rules_japan;            // each team's ticket counter's fields changed (custom_maps.h TicketProps)
  bool keep_base_objects = true;          // false: the base's own objects gone (its props, buildings, man made clutter)
  bool keep_base_flags = true;            // false: the base's lettered flags gone, with their spawns and vehicles
  bool keep_base_trees = true;            // false: the base's forest gone (all its trees)
  bool keep_base_bushes = true;           // false: the base's undergrowth gone (its middlegrowth groups)
  bool keep_base_rocks = true;            // false: the base's rocks and boulders gone (its rigid model group)
  std::vector<std::string> removed;       // the base level's objects taken away (their instance ids)
  std::vector<Moved> moved;               // the base level's objects moved or turned
  // The playable area's boundary (the combat area: outside it a soldier or vehicle has seconds to come back), its
  // points in order round it; empty: the base level's own.
  std::vector<std::array<double, 3>> area;
  std::vector<LevelFlag> level_flags;     // the base level's own flags changed
  std::vector<Stroke> terrain;            // terrain shaping, in order
  Heightmap heightmap;                    // an imported heightmap under the strokes (empty: none)
  std::vector<GroundPaint> paint;         // the ground's grass layer painted, in order
  std::vector<Object> objects;
  std::vector<Vehicle> vehicles;
  std::vector<Flag> flags;
  // The editor's camera when last saved (where it opens again).
  std::array<double, 3> camera{};
  std::array<double, 2> camera_angles{};
  // The editor's camera bookmarks (Ctrl 1 to 5 store, 1 to 5 fly back): x y z yaw pitch; all zeros: none.
  std::array<std::array<double, 5>, 5> views{};
  World world;
  // Top level keys this version does not know (a hand edit, another tool), kept as the file had them and written back
  // on save, so nothing is lost: plain keys (written in the top part) and tables (written last), as TOML text.
  std::string kept_keys, kept_tables;
};

// What a map may hold. Load refuses a file beyond it, so a map a server hands to players' games can never make their
// build of the level hang or misbehave: every number finite and within kMaxCoordinate metres, at most kMaxFlags flags
// of its own (one a letter), kMaxSpawnsPerFlag spawns a flag, kMaxAreaPoints area points, kMaxPlaced placed objects
// and vehicle spawners, and terrain shaping within
// kTerrainWorkMax (TerrainWork: each stroke's radius squared, its radius held to 1..500 m, a smooth counted four times;
// the limit is a thousand of the editor's biggest brush, 200 m, or half a million strokes of 10 m).
constexpr double kMaxCoordinate = 100000;
constexpr size_t kMaxFlags = 26, kMaxSpawnsPerFlag = 64, kMaxAreaPoints = 1000;
// Placed objects and vehicle spawners together: 2000 boulders in view crashed every player's game (a write through a
// null pointer in sub_826D4528, or a tree walk over a node gone, runs me150, me154, me157); 1750 in view played on
// (me158), with Wake Island's own objects kept. 1500 leaves room for a level's own.
constexpr size_t kMaxPlaced = 1500;
// The level's own flags and objects a map may change (map_file.cpp Unsound): far above any level's count.
constexpr size_t kMaxLevelFlags = 64, kMaxLevelObjects = 20000;
constexpr double kTerrainWorkMax = 5e7;
double TerrainWork(const std::vector<Stroke>& strokes);
std::string Unsound(const Map& map);  // empty: within what a map may hold; else why not, as people read it
// The map's numbers the editor sets brought into the ranges Unsound takes (the world, terrain strokes, paint dabs, the
// heightmap's blend, flags' capture radius; non numbers to the nearest end): how many were changed. A value typed past
// a slider's end can then never make a map that will not save.
size_t Clamp(Map& map);

bool ValidId(const std::string& id);
bool Load(const std::filesystem::path& path, Map& out, std::string* why = nullptr);
bool Save(const std::filesystem::path& path, const Map& map, std::string* why = nullptr);
std::string ToText(const Map& map);  // the file's text
// The file's SHA-256 (lower case hex), the map's identity with its id; empty when it cannot be read.
std::string FileHash(const std::filesystem::path& path);

}  // namespace bf1943::maps
