// The bots' navigation mesh (bots2-0486, 1 Dec 2026): Recast & Detour (recastnavigation 1.6.0, zlib licence,
// bf/third_party/recastnavigation) on the soldiers' ground, in place of the 2 m grid for soldiers on foot where a map
// has one.
//
// TekRantGaming, 1 Dec 2026: "Pathfinding on our bots is still rather poor ... Still quite often found bots stuck in
// certain locations". The study (bot-research-0486) found the 2 m grid's limits behind most of it: one ray per 2 m step
// misses doorways off a cell's centre line and treats a wall's or a fence's top as a step, one height per cell has no
// room for a building's upper floor. A navigation mesh made from 0.2 m columns of the level has the doorways, the floors
// and the soldier's width, and answers a route across Wake with a few hundred polygons instead of 30,000 cells, with
// no rays at run time.
//
// We have no level source: the mesh is made from the level as the game's own ray test sees it. A developer server
// (BF_BOT_NAVBUILD=1, bots.cpp NavBuildTick) samples every 0.2 m column of the play area with rays (the floors from
// above, thin walls and fences across), hands each tile's columns to Builder::AddTile here (Recast's voxel pipeline from
// rcAddSpan on), and saves the mesh as data/bots/navmesh/<map>.nav. Players' servers only load it (Load) and ask it for
// paths (FindPath). A map without the file keeps the grid.
//
// Fences: a thin, low obstacle across a column (a fence, a railing) is not a wall in the mesh but ground of its own area
// (kAreaFence): routes may cross it at a cost, and the point where a route enters it is marked (PathPoint::fence) so the
// bot swings its melee there before pushing on (bots.cpp). A fence that does not break is blocked for the level (Block).
//
// This file needs no game memory: bf/tests/bot_nav_tests.cpp builds a mesh from made-up columns and checks the routes.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace bf1943::botnav {

// Area ids (Recast's 0..63; 0 is no ground).
constexpr uint8_t kAreaGround = 1, kAreaFence = 2, kAreaWater = 3;
// Ground over Config::steep_deg (2 Dec 2026): walkable, but routes keep off it where there is a way round (three times
// the cost): soldiers crossing a steep hillside slide down it (Guadalcanal's Japanese base: the route over the hill
// ran across 32 to 42 degree polygons, and bots slid into the strip behind the fence at its foot).
constexpr uint8_t kAreaSteep = 4;

// The build's settings (the soldier and the voxels).
struct Config {
  float cs = 0.2f;              // metres: a column's side
  float ch = 0.1f;              // metres: a voxel's height
  float agent_height = 1.8f;    // a standing soldier
  float agent_radius = 0.4f;    // kept this far from walls (a 1 m doorway leaves a 0.2 m way through its middle)
  float agent_climb = 0.55f;    // a step up without a jump (bot_brain.h kClimb)
  float max_slope_deg = 50.0f;  // steeper ground is not stood on (a soldier slides down it)
  float steep_deg = 30.0f;      // steeper ground is kAreaSteep
  int tile = 128;               // columns a tile's side (25.6 m)
  int border = 4;               // columns round a tile sampled with it (radius and a margin)
};

// A solid piece of a column (metres): from lo to hi, the area of its top (0: not ground to stand on, a wall's top or
// a roof's underside).
struct Span {
  float lo = 0, hi = 0;
  uint8_t area = 0;
};
using Column = std::vector<Span>;

// The mesh being made (a developer server's NavBuildTick, or a test).
class Builder {
 public:
  Builder();
  ~Builder();
  Builder(const Builder&) = delete;
  Builder& operator=(const Builder&) = delete;
  // The area to cover (x and z bounds, metres) and the settings: false when the area is empty or too large.
  bool Begin(const float min_xz[2], const float max_xz[2], const Config& cfg);
  int Tiles() const;
  // Tile i's columns to sample, with its border: the first column's centre (x0, z0), its size (w x h columns).
  void TileColumns(int i, float* x0, float* z0, int* w, int* h) const;
  // Tile i made from its columns (w * h, row by row along x, z increasing): false when Recast failed (why in *log);
  // a tile with no ground makes no tile (true, nothing added).
  bool AddTile(int i, const std::vector<Column>& columns, std::string* log);
  int TilesAdded() const;
  int Polys() const;
  long long SteepColumns() const;  // ground columns left out as too steep (Config::max_slope_deg)
  // The mesh to its file (data/bots/navmesh/<map>.nav), a written file then renamed: false on failure.
  bool Save(const std::string& path, const std::string& map) const;

 private:
  struct Impl;
  Impl* impl_;
};

// The level's mesh on a players' server.
bool Load(const std::string& path, std::string* why);
// A mesh read from its file but not in use yet (the server optimisation run of 14 Dec 2026: read on the level scan's
// thread, put in use on the tick by Use, which unloads the one before). Freed unused when dropped.
struct ReadMesh;
std::shared_ptr<ReadMesh> Read(const std::string& path, std::string* why);  // null: refused (why says why)
void Use(const std::shared_ptr<ReadMesh>& mesh);
// Ours: the mesh as a picture of w x h places, `step` metres apart, the first one's middle half a step from x0, z0: 1 ground, with
// its height, 3 water (0 stays where there is neither). Of two floors above each other it has the lower one, with `high` the upper.
void Draw(const ReadMesh& mesh, float x0, float z0, float step, int w, int h, uint8_t* kind, float* y, bool high = false);
void Unload();
bool Loaded();
std::string Describe();  // tiles, polygons, the file's map (for the log)
// Wake Island Frozen (xmas_frozen.cpp): the loaded mesh's water polygons whose middle `ground` says is ground (the
// frozen lagoon) walked as ground from now on. Returns how many.
int WaterToGround(const std::function<bool(float x, float z)>& ground);

// A step of a route over the mesh: its point, and whether the route enters a fence's area there.
struct PathPoint {
  float p[3] = {};
  bool fence = false;
};
// A route's cost per metre beyond the length, for a segment a -> b (the bots' learned costs, danger): 1 plain.
using CostFn = std::function<float(const float a[3], const float b[3])>;
// A route from start to end (metres). False: start off the mesh (no polygon within 1.5 m across, 3 m up or down).
// *complete: the route reaches end (else it ends at the reachable point nearest it). The points start after start.
// *miss (when given): why no points came back (kMissNone when some did).
enum Miss { kMissNone = 0, kMissStart, kMissEnd, kMissRoute, kMissHere, kMissKinds };
bool FindPath(const float start[3], const float end[3], const CostFn& cost, std::vector<PathPoint>* out, bool* complete,
              int* miss = nullptr);
// Whether a point is on the mesh (within r across and 2 m up or down).
bool OnMesh(const float p[3], float r);
// Whether a soldier can walk straight from a to b over the mesh, without a wall or a corner between (the decomp's bots).
bool Straight(const float a[3], const float b[3]);
// What a metre of a fence's area costs a route (the decomp's bots). At 4, as it was, a fence 0.2 m thick cost less than a metre of
// the way, and three seconds with the knife, or for good where it was sandbags.
void FenceCost(float a_metre);
// The mesh's nearest point to p within r across (and r up or down): false when there is none.
bool Nearest(const float p[3], float r, float out[3]);

// Places the routes keep off (a fence that would not break, a spot a bot was stuck at) for `seconds`; Unblock removes
// those within r of (x, z) (a fence that broke after all).
void Block(float x, float y, float z, float r, float seconds);
// Ours: a soldier was held here although the mesh is open: a gap too tight for one. Ways through this very spot cost 12 m more from
// then on, 60 m more after the second time, until the level ends. (Block makes whole polygons dear, and a wide one says
// nothing.) How often it was that spot.
int Tight(float x, float y, float z);
void Unblock(float x, float z, float r);

// Every polygon of the loaded mesh (tests and the developers' picture of a level: its area, its corners x y z).
void ForEachPoly(const std::function<void(uint8_t area, int n, const float* verts)>& fn);

}  // namespace bf1943::botnav
