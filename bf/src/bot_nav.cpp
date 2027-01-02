// The bots' navigation mesh: see bot_nav.h. Recast & Detour (recastnavigation 1.6.0, zlib licence) do the work; this
// file feeds Recast columns of solid spans (rcAddSpan, no triangles: we have no level geometry, only what the game's
// ray test finds) and keeps the level's mesh for the bots' routes.
// Built with DT_POLYREF64 (more than 4,096 tiles on a large level) and DT_VIRTUAL_QUERYFILTER (the bots' own costs).
#include "bot_nav.h"

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <unordered_map>

#include "DetourCommon.h"
#include "DetourNavMesh.h"
#include "DetourNavMeshBuilder.h"
#include "DetourNavMeshQuery.h"
#include "Recast.h"

#if !defined(DT_POLYREF64) || !defined(DT_VIRTUAL_QUERYFILTER)
#error "bot_nav.cpp and recastnavigation must be built with DT_POLYREF64 and DT_VIRTUAL_QUERYFILTER"
#endif

namespace bf1943::botnav {
namespace {

using Clock = std::chrono::steady_clock;
constexpr uint32_t kMagic = 0x4D4E4642;  // "BFNM"
constexpr uint32_t kVersion = 2;  // 2: Config gained max_slope_deg and steep_deg (2 Dec 2026); older meshes are refused, the grid serves
constexpr int kMaxPolysPerTile = 1 << 15;
constexpr uint16_t kFlagWalk = 1;

std::atomic<float> g_fence_cost{4.0f};  // (ours: FenceCost)
float AreaCost(uint8_t area) {
  switch (area) {
    case kAreaFence: return g_fence_cost.load(std::memory_order_relaxed);   // through a fence (a swing first) only when the way round is much longer
    case kAreaWater: return 10.0f;  // swimming: slow, no shooting (as the grid's kSwimCost)
    case kAreaSteep: return 3.0f;   // a steep hillside: a soldier slides on it
    default: return 1.0f;
  }
}

// A spot the routes keep off (Block): its place, and the polygons it touches (found when it was set: a penalty on the
// polygons the search enters, since a check of an A* edge's midpoint missed most spots, review of 1 Dec 2026).
struct BlockSpot {
  float x, y, z, r;
  Clock::time_point until;
  std::vector<dtPolyRef> polys;
};

// The players' server's mesh, its query and the blocked spots (the server's tick only; the mutex for the level change).
std::mutex g_mutex;
dtNavMesh* g_nav = nullptr;
dtNavMeshQuery* g_query = nullptr;
std::string g_desc;
std::vector<BlockSpot> g_blocks;
std::unordered_map<dtPolyRef, Clock::time_point> g_blocked;  // every blocked spot's polygons -> until (the latest)
// Ours (Tight): gaps soldiers were held in, by squares of 8 m.
struct TightSpot {
  float x, y, z;
  int times;
};
std::unordered_map<int64_t, std::vector<TightSpot>> g_tight;
int64_t TightKey(int x, int z) { return (int64_t(x) << 32) ^ uint32_t(z); }
int TightCell(float v) { return int(std::floor(v / 8.0f)); }
float TightCost(const float* a, const float* b) {
  const int x0 = TightCell(std::min(a[0], b[0]) - 0.6f), x1 = TightCell(std::max(a[0], b[0]) + 0.6f);
  const int z0 = TightCell(std::min(a[2], b[2]) - 0.6f), z1 = TightCell(std::max(a[2], b[2]) + 0.6f);
  if ((x1 - x0 + 1) * (z1 - z0 + 1) > 36) return 0.0f;
  float c = 0.0f;
  for (int z = z0; z <= z1; ++z)
    for (int x = x0; x <= x1; ++x) {
      const auto it = g_tight.find(TightKey(x, z));
      if (it == g_tight.end()) continue;
      for (const TightSpot& t : it->second) {
        const float dx = b[0] - a[0], dz = b[2] - a[2], len2 = dx * dx + dz * dz;
        const float k = len2 > 1e-6f ? std::clamp(((t.x - a[0]) * dx + (t.z - a[2]) * dz) / len2, 0.0f, 1.0f) : 0.0f;
        const float ox = a[0] + dx * k - t.x, oz = a[2] + dz * k - t.z;
        if (ox * ox + oz * oz < 0.36f && std::fabs(a[1] + (b[1] - a[1]) * k - t.y) < 2.0f) c += t.times > 1 ? 60.0f : 12.0f;
      }
    }
  return c;
}
void RebuildBlocked() {
  g_blocked.clear();
  for (const BlockSpot& b : g_blocks)
    for (dtPolyRef r : b.polys) {
      auto& until = g_blocked[r];
      until = std::max(until, b.until);
    }
}

class Filter : public dtQueryFilter {
 public:
  const CostFn* cost = nullptr;
  Clock::time_point now = Clock::now();  // (once a search, not once an edge)
  float getCost(const float* pa, const float* pb, const dtPolyRef, const dtMeshTile*, const dtPoly*, const dtPolyRef cur_ref,
                const dtMeshTile*, const dtPoly* cur_poly, const dtPolyRef, const dtMeshTile*,
                const dtPoly*) const override {
    float c = dtVdist(pa, pb) * AreaCost(cur_poly->getArea());
    if (!g_blocked.empty()) {
      const auto it = g_blocked.find(cur_ref);
      if (it != g_blocked.end() && now < it->second) c *= 50.0f;  // (dear, not shut: the only way still goes through)
    }
    if (cost && *cost) c *= std::max(0.05f, (*cost)(pa, pb));
    if (!g_tight.empty()) c += TightCost(pa, pb);
    return c;
  }
};

uint8_t AreaOf(const dtNavMesh* nav, dtPolyRef ref) {
  const dtMeshTile* tile = nullptr;
  const dtPoly* poly = nullptr;
  if (!ref || dtStatusFailed(nav->getTileAndPolyByRef(ref, &tile, &poly)) || !poly) return 0;
  return poly->getArea();
}

}  // namespace

// ---- Builder ---------------------------------------------------------------------------------------------------

struct Builder::Impl {
  Config cfg;
  float orig[2] = {0, 0};
  int tiles_x = 0, tiles_z = 0, added = 0, polys = 0;
  long long steep = 0;  // ground columns found too steep (AddTile)
  dtNavMesh* nav = nullptr;
  ~Impl() {
    if (nav) dtFreeNavMesh(nav);
  }
};

Builder::Builder() : impl_(new Impl) {}
Builder::~Builder() { delete impl_; }

bool Builder::Begin(const float min_xz[2], const float max_xz[2], const Config& cfg) {
  Impl& m = *impl_;
  m.cfg = cfg;
  if (m.nav) dtFreeNavMesh(m.nav), m.nav = nullptr;
  m.added = m.polys = 0;
  const float tw = cfg.tile * cfg.cs;
  if (!(max_xz[0] > min_xz[0]) || !(max_xz[1] > min_xz[1]) || tw <= 0) return false;
  m.orig[0] = min_xz[0], m.orig[1] = min_xz[1];
  m.tiles_x = int(std::ceil((max_xz[0] - min_xz[0]) / tw));
  m.tiles_z = int(std::ceil((max_xz[1] - min_xz[1]) / tw));
  if (m.tiles_x * m.tiles_z > (1 << 16)) return false;
  m.nav = dtAllocNavMesh();
  if (!m.nav) return false;
  dtNavMeshParams p{};
  p.orig[0] = m.orig[0], p.orig[1] = 0, p.orig[2] = m.orig[1];
  p.tileWidth = tw, p.tileHeight = tw;
  p.maxTiles = m.tiles_x * m.tiles_z;
  p.maxPolys = kMaxPolysPerTile;
  return dtStatusSucceed(m.nav->init(&p));
}

int Builder::Tiles() const { return impl_->tiles_x * impl_->tiles_z; }
int Builder::TilesAdded() const { return impl_->added; }
int Builder::Polys() const { return impl_->polys; }
long long Builder::SteepColumns() const { return impl_->steep; }

void Builder::TileColumns(int i, float* x0, float* z0, int* w, int* h) const {
  const Impl& m = *impl_;
  const int tx = i % std::max(1, m.tiles_x), tz = i / std::max(1, m.tiles_x);
  *x0 = m.orig[0] + (float(tx * m.cfg.tile - m.cfg.border) + 0.5f) * m.cfg.cs;
  *z0 = m.orig[1] + (float(tz * m.cfg.tile - m.cfg.border) + 0.5f) * m.cfg.cs;
  *w = *h = m.cfg.tile + 2 * m.cfg.border;
}

bool Builder::AddTile(int i, const std::vector<Column>& columns, std::string* log) {
  Impl& m = *impl_;
  const Config& c = m.cfg;
  const int tx = i % std::max(1, m.tiles_x), tz = i / std::max(1, m.tiles_x);
  const int w = c.tile + 2 * c.border, h = w;
  if (!m.nav || int(columns.size()) != w * h) {
    if (log) *log = "no mesh begun, or the wrong number of columns";
    return false;
  }
  float ymin = 1e9f, ymax = -1e9f;
  bool ground = false;
  for (const Column& col : columns)
    for (const Span& s : col) {
      ymin = std::min(ymin, s.lo), ymax = std::max(ymax, s.hi);
      ground = ground || s.area != 0;
    }
  if (!ground) return true;  // (sea, or nothing: no tile)
  float bmin[3] = {m.orig[0] + float(tx * c.tile - c.border) * c.cs, ymin - 1.0f, m.orig[1] + float(tz * c.tile - c.border) * c.cs};
  float bmax[3] = {bmin[0] + float(w) * c.cs, ymax + c.agent_height + 1.0f, bmin[2] + float(h) * c.cs};
  rcContext ctx(false);
  rcHeightfield* hf = rcAllocHeightfield();
  rcCompactHeightfield* chf = nullptr;
  rcContourSet* cset = nullptr;
  rcPolyMesh* pmesh = nullptr;
  rcPolyMeshDetail* dmesh = nullptr;
  unsigned char* data = nullptr;
  int data_size = 0;
  auto fail = [&](const char* why) {
    if (log) *log = why;
    rcFreeHeightField(hf), rcFreeCompactHeightfield(chf), rcFreeContourSet(cset), rcFreePolyMesh(pmesh);
    rcFreePolyMeshDetail(dmesh);
    if (data) dtFree(data);
    return false;
  };
  if (!hf || !rcCreateHeightfield(&ctx, *hf, w, h, bmin, bmax, c.cs, c.ch)) return fail("heightfield");
  // Too steep to stand on (2 Dec 2026): the columns' tops give no triangles for Recast's slope test, and its climb
  // (0.55 m a 0.2 m column) alone let routes go down 70 degree rock (f17_guadalcanal_mesh: bots routed over the hill
  // by Guadalcanal's Japanese base slid down the cliff into the strip behind its fence and stuck there). The slope is
  // measured along the ground, up to 1 m each way, as far as each next column is within a step of the last (a drop
  // or a wall ends it: a platform's edge is not a slope); over max_slope it is no ground.
  const float max_rise = std::tan(c.max_slope_deg * 3.14159265f / 180.0f), steep_rise = std::tan(c.steep_deg * 3.14159265f / 180.0f);
  auto span_near = [&](int x, int z, float y) -> const Span* {  // (the ground in column x, z within a step of y)
    if (x < 0 || z < 0 || x >= w || z >= h) return nullptr;
    const Span* best = nullptr;
    float bd = c.agent_climb + 0.001f;
    for (const Span& o : columns[size_t(z) * size_t(w) + size_t(x)])
      if (o.area != 0 && std::fabs(o.hi - y) < bd) bd = std::fabs(o.hi - y), best = &o;
    return best;
  };
  // Ours: steeper than 45.5 degrees for only 0.8 m, and nobody gets up it (2 of 53,000 stretches that bots walked). Not in Config: the
  // map files hold that struct as it is.
  const float climb_rise = std::tan(std::min(45.5f, c.max_slope_deg) * 3.14159265f / 180.0f);
  auto along = [&](int x, int z, int dx, int dz, float y, int* steps, int most = 5) {  // (the ground's height k columns along)
    float at = y;
    *steps = 0;
    for (int k = 1; k <= most; ++k) {
      const Span* n = span_near(x + dx * k, z + dz * k, at);
      if (!n) break;
      at = n->hi, *steps = k;
    }
    return at;
  };
  int steep = 0;
  for (int z = 0; z < h; ++z)
    for (int x = 0; x < w; ++x)
      for (const Span& s : columns[size_t(z) * size_t(w) + size_t(x)]) {
        uint8_t area = s.area;
        if (area != 0 && area != kAreaWater) {
          float g2 = 0, near2 = 0;
          for (int axis = 0; axis < 2; ++axis) {
            int kp = 0, km = 0;
            const float yp = along(x, z, axis == 0, axis == 1, s.hi, &kp), ym = along(x, z, -(axis == 0), -(axis == 1), s.hi, &km);
            if (kp + km >= 2) {
              const float g = (yp - ym) / (float(kp + km) * c.cs);
              g2 += g * g;
            }
            // Ours: the slope close by, 0.4 m to either side.
            const float yq = along(x, z, axis == 0, axis == 1, s.hi, &kp, 2), yn = along(x, z, -(axis == 0), -(axis == 1), s.hi, &km, 2);
            if (kp + km == 4) near2 += (yq - yn) * (yq - yn) / (16.0f * c.cs * c.cs);
          }
          if (g2 > max_rise * max_rise || near2 > climb_rise * climb_rise) area = 0, ++steep;
          else if (g2 > steep_rise * steep_rise && area == kAreaGround) area = kAreaSteep;
        }
        int lo = int(std::floor((s.lo - bmin[1]) / c.ch)), hi = int(std::ceil((s.hi - bmin[1]) / c.ch));
        lo = std::clamp(lo, 0, RC_SPAN_MAX_HEIGHT - 1), hi = std::clamp(hi, lo + 1, RC_SPAN_MAX_HEIGHT);
        if (!rcAddSpan(&ctx, *hf, x, z, uint16_t(lo), uint16_t(hi), area, 1)) return fail("span");
      }
  m.steep += steep;
  const int height_vx = int(std::ceil(c.agent_height / c.ch)), climb_vx = int(std::floor(c.agent_climb / c.ch));
  const int radius_vx = int(std::ceil(c.agent_radius / c.cs));
  rcFilterLowHangingWalkableObstacles(&ctx, climb_vx, *hf);
  rcFilterLedgeSpans(&ctx, height_vx, climb_vx, *hf);
  rcFilterWalkableLowHeightSpans(&ctx, height_vx, *hf);
  chf = rcAllocCompactHeightfield();
  if (!chf || !rcBuildCompactHeightfield(&ctx, height_vx, climb_vx, *hf, *chf)) return fail("compact heightfield");
  if (!rcErodeWalkableArea(&ctx, radius_vx, *chf)) return fail("erode");
  if (!rcBuildDistanceField(&ctx, *chf)) return fail("distance field");
  if (!rcBuildRegions(&ctx, *chf, c.border, 16, 400)) return fail("regions");
  cset = rcAllocContourSet();
  if (!cset || !rcBuildContours(&ctx, *chf, 1.3f, int(12.0f / c.cs), *cset)) return fail("contours");
  if (cset->nconts == 0) {
    rcFreeHeightField(hf), rcFreeCompactHeightfield(chf), rcFreeContourSet(cset);
    return true;  // (nothing a soldier stands on here)
  }
  pmesh = rcAllocPolyMesh();
  if (!pmesh || !rcBuildPolyMesh(&ctx, *cset, 6, *pmesh)) return fail("polygon mesh");
  dmesh = rcAllocPolyMeshDetail();
  if (!dmesh || !rcBuildPolyMeshDetail(&ctx, *pmesh, *chf, c.cs * 6.0f, c.ch, *dmesh)) return fail("detail mesh");
  if (pmesh->npolys == 0) {
    rcFreeHeightField(hf), rcFreeCompactHeightfield(chf), rcFreeContourSet(cset), rcFreePolyMesh(pmesh);
    rcFreePolyMeshDetail(dmesh);
    return true;
  }
  if (pmesh->nverts >= 0xffff) return fail("too many vertices in a tile");
  for (int p = 0; p < pmesh->npolys; ++p) pmesh->flags[p] = pmesh->areas[p] != RC_NULL_AREA ? kFlagWalk : 0;
  dtNavMeshCreateParams params{};
  params.verts = pmesh->verts, params.vertCount = pmesh->nverts;
  params.polys = pmesh->polys, params.polyAreas = pmesh->areas, params.polyFlags = pmesh->flags;
  params.polyCount = pmesh->npolys, params.nvp = pmesh->nvp;
  params.detailMeshes = dmesh->meshes, params.detailVerts = dmesh->verts, params.detailVertsCount = dmesh->nverts;
  params.detailTris = dmesh->tris, params.detailTriCount = dmesh->ntris;
  params.walkableHeight = c.agent_height, params.walkableRadius = c.agent_radius, params.walkableClimb = c.agent_climb;
  params.tileX = tx, params.tileY = tz, params.tileLayer = 0;
  rcVcopy(params.bmin, pmesh->bmin), rcVcopy(params.bmax, pmesh->bmax);
  params.cs = c.cs, params.ch = c.ch;
  params.buildBvTree = true;
  if (!dtCreateNavMeshData(&params, &data, &data_size)) return fail("tile data");
  if (dtStatusFailed(m.nav->addTile(data, data_size, DT_TILE_FREE_DATA, 0, nullptr))) return fail("add tile");
  data = nullptr;  // (the mesh owns it now)
  ++m.added, m.polys += pmesh->npolys;
  rcFreeHeightField(hf), rcFreeCompactHeightfield(chf), rcFreeContourSet(cset), rcFreePolyMesh(pmesh);
  rcFreePolyMeshDetail(dmesh);
  return true;
}

namespace {
void Put(std::ofstream& f, const void* p, size_t n) { f.write(static_cast<const char*>(p), std::streamsize(n)); }
template <typename T>
void PutV(std::ofstream& f, const T& v) { Put(f, &v, sizeof(v)); }
template <typename T>
bool GetV(std::ifstream& f, T* v) { return bool(f.read(reinterpret_cast<char*>(v), sizeof(T))); }
}  // namespace

bool Builder::Save(const std::string& path, const std::string& map) const {
  const Impl& m = *impl_;
  if (!m.nav) return false;
  std::error_code ec;
  std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
  const std::string tmp = path + ".new";
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    PutV(f, kMagic), PutV(f, kVersion);
    PutV(f, m.cfg);
    const uint32_t name_len = uint32_t(std::min<size_t>(map.size(), 255));
    PutV(f, name_len), Put(f, map.data(), name_len);
    PutV(f, *m.nav->getParams());
    uint32_t count = 0;
    for (int t = 0; t < m.nav->getMaxTiles(); ++t) {
      const dtMeshTile* tile = const_cast<const dtNavMesh*>(m.nav)->getTile(t);
      if (tile && tile->header && tile->dataSize) ++count;
    }
    PutV(f, count);
    for (int t = 0; t < m.nav->getMaxTiles(); ++t) {
      const dtMeshTile* tile = const_cast<const dtNavMesh*>(m.nav)->getTile(t);
      if (!tile || !tile->header || !tile->dataSize) continue;
      PutV(f, uint32_t(tile->dataSize));
      Put(f, tile->data, size_t(tile->dataSize));
    }
    if (!f) return false;
  }
  std::filesystem::rename(tmp, path, ec);
  return !ec;
}

// ---- The players' server --------------------------------------------------------------------------------------

void Unload() {
  std::lock_guard lock(g_mutex);
  if (g_query) dtFreeNavMeshQuery(g_query), g_query = nullptr;
  if (g_nav) dtFreeNavMesh(g_nav), g_nav = nullptr;
  g_desc.clear();
  g_blocks.clear(), g_blocked.clear(), g_tight.clear();
}

// A tile's size as its header's counts lay it out (dtCreateNavMeshData's layout, which addTile trusts): a damaged or
// cut file whose counts do not match its size is refused (review of 1 Dec 2026).
size_t TileSize(const dtMeshHeader& h) {
  if (h.vertCount < 0 || h.polyCount < 0 || h.maxLinkCount < 0 || h.detailMeshCount < 0 || h.detailVertCount < 0 ||
      h.detailTriCount < 0 || h.bvNodeCount < 0 || h.offMeshConCount < 0)
    return 0;
  return size_t(dtAlign4(sizeof(dtMeshHeader))) + size_t(dtAlign4(int(sizeof(float)) * 3 * h.vertCount)) +
         size_t(dtAlign4(int(sizeof(dtPoly)) * h.polyCount)) + size_t(dtAlign4(int(sizeof(dtLink)) * h.maxLinkCount)) +
         size_t(dtAlign4(int(sizeof(dtPolyDetail)) * h.detailMeshCount)) +
         size_t(dtAlign4(int(sizeof(float)) * 3 * h.detailVertCount)) + size_t(dtAlign4(4 * h.detailTriCount)) +
         size_t(dtAlign4(int(sizeof(dtBVNode)) * h.bvNodeCount)) +
         size_t(dtAlign4(int(sizeof(dtOffMeshConnection)) * h.offMeshConCount));
}

struct ReadMesh {
  dtNavMesh* nav = nullptr;
  dtNavMeshQuery* query = nullptr;
  std::string desc;
  ~ReadMesh() {
    if (query) dtFreeNavMeshQuery(query);
    if (nav) dtFreeNavMesh(nav);
  }
};
namespace {

bool ReadInto(const std::string& path, std::string* why, ReadMesh& out) {
  std::ifstream f(path, std::ios::binary);
  auto no = [&](const char* w) {
    if (why) *why = w;
    return false;
  };
  if (!f) return no("no file");
  uint32_t magic = 0, version = 0, name_len = 0, count = 0;
  Config cfg;
  dtNavMeshParams params{};
  if (!GetV(f, &magic) || magic != kMagic || !GetV(f, &version) || version != kVersion) return no("not a navigation mesh of this version");
  if (!GetV(f, &cfg) || !GetV(f, &name_len) || name_len > 255) return no("a damaged header");
  std::string map(name_len, '\0');
  if (!f.read(map.data(), name_len) || !GetV(f, &params) || !GetV(f, &count)) return no("a damaged header");
  if (params.maxTiles <= 0 || params.maxTiles > (1 << 16) || int(count) > params.maxTiles) return no("a damaged header");
  if (!(params.tileWidth > 0 && params.tileWidth < 1e4f) || !(params.tileHeight > 0 && params.tileHeight < 1e4f) ||
      !std::isfinite(params.orig[0]) || !std::isfinite(params.orig[1]) || !std::isfinite(params.orig[2]))
    return no("a damaged header");
  dtNavMesh* nav = dtAllocNavMesh();
  if (!nav || dtStatusFailed(nav->init(&params))) {
    if (nav) dtFreeNavMesh(nav);
    return no("the mesh could not be made");
  }
  int polys = 0;
  for (uint32_t t = 0; t < count; ++t) {
    uint32_t size = 0;
    if (!GetV(f, &size) || size == 0 || size > (64u << 20)) {
      dtFreeNavMesh(nav);
      return no("a damaged tile");
    }
    unsigned char* data = static_cast<unsigned char*>(dtAlloc(size, DT_ALLOC_PERM));
    if (!data || !f.read(reinterpret_cast<char*>(data), size)) {
      if (data) dtFree(data);
      dtFreeNavMesh(nav);
      return no("a damaged tile");
    }
    const dtMeshHeader* header = reinterpret_cast<const dtMeshHeader*>(data);
    if (size < sizeof(dtMeshHeader) || header->magic != DT_NAVMESH_MAGIC || header->version != DT_NAVMESH_VERSION ||
        TileSize(*header) != size ||
        dtStatusFailed(nav->addTile(data, int(size), DT_TILE_FREE_DATA, 0, nullptr))) {
      dtFree(data);
      dtFreeNavMesh(nav);
      return no("a damaged tile");
    }
    polys += header->polyCount;
  }
  dtNavMeshQuery* query = dtAllocNavMeshQuery();
  if (!query || dtStatusFailed(query->init(nav, 16384))) {  // (bounds a search: about 2 ms at worst. Ours: 8192 did not reach over Wake Island)
    if (query) dtFreeNavMeshQuery(query);
    dtFreeNavMesh(nav);
    return no("the query could not be made");
  }
  out.nav = nav, out.query = query;
  char text[200];
  std::snprintf(text, sizeof(text), "%s: %u tiles, %d polygons, %.1f m columns", map.c_str(), count, polys, double(cfg.cs));
  out.desc = text;
  return true;
}

}  // namespace

std::shared_ptr<ReadMesh> Read(const std::string& path, std::string* why) {
  auto m = std::make_shared<ReadMesh>();
  if (!ReadInto(path, why, *m)) return nullptr;
  return m;
}

void Use(const std::shared_ptr<ReadMesh>& mesh) {
  Unload();
  if (!mesh) return;
  std::lock_guard lock(g_mutex);
  g_nav = mesh->nav, g_query = mesh->query, g_desc = mesh->desc;
  mesh->nav = nullptr, mesh->query = nullptr;  // (the mesh is ours now: not freed with it)
}

// Ours.
void Draw(const ReadMesh& mesh, float x0, float z0, float step, int w, int h, uint8_t* kind, float* y, bool high) {
  const dtNavMesh* nav = mesh.nav;
  for (int t = 0; nav && t < nav->getMaxTiles(); ++t) {
    const dtMeshTile* tile = nav->getTile(t);
    if (!tile || !tile->header) continue;
    for (int i = 0; i < tile->header->polyCount; ++i) {
      const dtPoly& p = tile->polys[i];
      if (p.getType() != DT_POLYTYPE_GROUND || p.vertCount < 3) continue;
      const bool water = p.getArea() == kAreaWater;
      const auto at = [&](int v) { return &tile->verts[p.verts[v] * 3]; };
      float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
      for (int v = 0; v < p.vertCount; ++v)
        for (int k = 0; k < 2; ++k) lo[k] = std::min(lo[k], at(v)[k * 2]), hi[k] = std::max(hi[k], at(v)[k * 2]);
      const int ax = std::max(0, int(std::ceil((lo[0] - x0) / step - 0.5f))), bx = std::min(w - 1, int(std::floor((hi[0] - x0) / step - 0.5f)));
      const int az = std::max(0, int(std::ceil((lo[1] - z0) / step - 0.5f))), bz = std::min(h - 1, int(std::floor((hi[1] - z0) / step - 0.5f)));
      for (int z = az; z <= bz; ++z)
        for (int x = ax; x <= bx; ++x) {
          const float px = x0 + (float(x) + 0.5f) * step, pz = z0 + (float(z) + 0.5f) * step;
          // In one of its triangles from the first corner: the height there.
          for (int v = 2; v < p.vertCount; ++v) {
            const float *a = at(0), *b = at(v - 1), *c = at(v);
            const float d = (b[2] - c[2]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[2] - c[2]);
            if (std::fabs(d) < 1e-6f) continue;
            const float u = ((b[2] - c[2]) * (px - c[0]) + (c[0] - b[0]) * (pz - c[2])) / d, s = ((c[2] - a[2]) * (px - c[0]) + (a[0] - c[0]) * (pz - c[2])) / d;
            if (u < -1e-4f || s < -1e-4f || u + s > 1.0001f) continue;
            const size_t k = size_t(z) * size_t(w) + size_t(x);
            const float height = u * a[1] + s * b[1] + (1.0f - u - s) * c[1];
            if (water) {
              if (!kind[k]) kind[k] = 3, y[k] = height;
            } else if (kind[k] != 1 || (high ? height > y[k] : height < y[k])) {
              kind[k] = 1, y[k] = height;
            }
            break;
          }
        }
    }
  }
}

bool Load(const std::string& path, std::string* why) {
  const auto mesh = Read(path, why);
  if (!mesh) {
    Unload();
    return false;
  }
  Use(mesh);
  return true;
}

bool Loaded() {
  std::lock_guard lock(g_mutex);
  return g_nav != nullptr;
}

int WaterToGround(const std::function<bool(float x, float z)>& ground) {
  std::lock_guard lock(g_mutex);
  if (!g_nav) return 0;
  int changed = 0;
  const dtNavMesh* mesh = g_nav;
  for (int t = 0; t < mesh->getMaxTiles(); ++t) {
    const dtMeshTile* tile = mesh->getTile(t);
    if (!tile || !tile->header) continue;
    const dtPolyRef base = mesh->getPolyRefBase(tile);
    for (int i = 0; i < tile->header->polyCount; ++i) {
      const dtPoly& p = tile->polys[i];
      if (p.getArea() != kAreaWater || p.getType() != DT_POLYTYPE_GROUND || !p.vertCount) continue;
      float x = 0, z = 0;
      for (int v = 0; v < p.vertCount; ++v) x += tile->verts[p.verts[v] * 3], z += tile->verts[p.verts[v] * 3 + 2];
      x /= float(p.vertCount), z /= float(p.vertCount);
      if (ground(x, z) && dtStatusSucceed(g_nav->setPolyArea(base | dtPolyRef(i), kAreaGround))) ++changed;
    }
  }
  return changed;
}

std::string Describe() {
  std::lock_guard lock(g_mutex);
  return g_desc;
}

bool FindPath(const float start[3], const float end[3], const CostFn& cost, std::vector<PathPoint>* out, bool* complete,
              int* miss) {
  std::lock_guard lock(g_mutex);
  out->clear();
  *complete = false;
  int dummy = 0;
  int& why = miss ? *miss : dummy;
  why = kMissStart;
  if (!g_nav || !g_query) return false;
  Filter filter;
  filter.cost = &cost;
  filter.setIncludeFlags(kFlagWalk);
  const float near_ext[3] = {1.5f, 3.0f, 1.5f};
  dtPolyRef sref = 0, eref = 0;
  float sp[3], ep[3];
  if (dtStatusFailed(g_query->findNearestPoly(start, near_ext, &filter, &sref, sp)) || !sref) return false;
  // The goal may lie off the mesh (a flag's pole, a spot on a roof): the polygon nearest it, looked for further out.
  const float goal_ext[3] = {6.0f, 8.0f, 6.0f};
  if (dtStatusFailed(g_query->findNearestPoly(end, goal_ext, &filter, &eref, ep)) || !eref) {
    const float far_ext[3] = {20.0f, 20.0f, 20.0f};
    if (dtStatusFailed(g_query->findNearestPoly(end, far_ext, &filter, &eref, ep)) || !eref) {
      why = kMissEnd;
      return true;  // (no way)
    }
  }
  why = kMissRoute;
  constexpr int kMaxPolys = 1024, kMaxStraight = 256;
  static dtPolyRef polys[kMaxPolys];
  int npolys = 0;
  g_query->findPath(sref, eref, sp, ep, &filter, polys, &npolys, kMaxPolys);
  if (npolys <= 0) return true;
  float target[3];
  dtVcopy(target, ep);
  *complete = polys[npolys - 1] == eref;
  if (!*complete) g_query->closestPointOnPoly(polys[npolys - 1], ep, target, nullptr);
  static float verts[kMaxStraight * 3];
  static unsigned char flags[kMaxStraight];
  static dtPolyRef refs[kMaxStraight];
  int nstraight = 0;
  g_query->findStraightPath(sp, target, polys, npolys, verts, flags, refs, &nstraight, kMaxStraight,
                            DT_STRAIGHTPATH_AREA_CROSSINGS);
  for (int i = 1; i < nstraight; ++i) {
    PathPoint pt;
    dtVcopy(pt.p, &verts[i * 3]);
    pt.fence = i + 1 < nstraight && AreaOf(g_nav, refs[i]) == kAreaFence;
    out->push_back(pt);
  }
  // (No point past the start: at the goal when the route reaches it, else as near it as the mesh gets.)
  why = out->empty() ? (*complete ? kMissHere : kMissRoute) : kMissNone;
  return true;
}

bool OnMesh(const float p[3], float r) {
  std::lock_guard lock(g_mutex);
  if (!g_nav || !g_query) return false;
  dtQueryFilter filter;
  filter.setIncludeFlags(kFlagWalk);
  const float ext[3] = {r, 2.0f, r};
  dtPolyRef ref = 0;
  float np[3];
  if (dtStatusFailed(g_query->findNearestPoly(p, ext, &filter, &ref, np)) || !ref) return false;
  const float dx = np[0] - p[0], dz = np[2] - p[2];
  return dx * dx + dz * dz <= r * r;
}

void FenceCost(float a_metre) { g_fence_cost = a_metre; }

// Ours: a ray's steps, counted. From a place right on the border between two pieces of the mesh Detour's raycast can go to and fro
// between them without an end. The server then stood still for good, and with it a match against bots on a player's own PC
// (1 January 2027: three of six servers on the Isle of Arran within a quarter of an hour; other maps have such places, fewer).
struct Counted : dtQueryFilter {
  mutable int left = 1024;  // (a ray of 100 m takes some 30)
  bool passFilter(const dtPolyRef ref, const dtMeshTile* tile, const dtPoly* poly) const override {
    return left-- > 0 && dtQueryFilter::passFilter(ref, tile, poly);
  }
};

bool Straight(const float a[3], const float b[3]) {
  std::lock_guard lock(g_mutex);
  if (!g_nav || !g_query) return false;
  dtQueryFilter filter;
  filter.setIncludeFlags(kFlagWalk);
  const float ext[3] = {0.6f, 2.0f, 0.6f};
  dtPolyRef ref = 0, through[64];
  float from[3], normal[3], t = 0;
  int n = 0;
  if (dtStatusFailed(g_query->findNearestPoly(a, ext, &filter, &ref, from)) || !ref) return false;
  for (int go = 0;; ++go) {
    Counted counted;
    counted.setIncludeFlags(kFlagWalk);
    if (dtStatusFailed(g_query->raycast(ref, from, b, &counted, &t, normal, through, &n, 64))) return false;
    if (counted.left > 0) break;
    // (Ours: once more from 5 cm further on, off the border.)
    const float x = b[0] - from[0], z = b[2] - from[2], far = std::sqrt(x * x + z * z);
    if (go || far < 0.05f) return far < 0.05f;
    const float on[3] = {from[0] + x / far * 0.05f, from[1], from[2] + z / far * 0.05f};
    if (dtStatusFailed(g_query->findNearestPoly(on, ext, &filter, &ref, from)) || !ref) return false;
  }
  if (t > 1.0f) return true;
  // (A wall touched in the last 0.2 m: b is a corner of the mesh itself.)
  const float dx = b[0] - from[0], dz = b[2] - from[2];
  return (1.0f - t) * std::sqrt(dx * dx + dz * dz) < 0.2f;
}

bool Nearest(const float p[3], float r, float out[3]) {
  std::lock_guard lock(g_mutex);
  if (!g_nav || !g_query) return false;
  dtQueryFilter filter;
  filter.setIncludeFlags(kFlagWalk);
  const float ext[3] = {r, 2.0f, r};  // (not a floor over or under it: review of 1 Dec 2026)
  dtPolyRef ref = 0;
  if (dtStatusFailed(g_query->findNearestPoly(p, ext, &filter, &ref, out)) || !ref) return false;
  return std::fabs(out[1] - p[1]) <= 2.0f;
}

int Tight(float x, float y, float z) {
  std::lock_guard lock(g_mutex);
  for (int cz = TightCell(z - 0.8f); cz <= TightCell(z + 0.8f); ++cz)
    for (int cx = TightCell(x - 0.8f); cx <= TightCell(x + 0.8f); ++cx)
      if (const auto it = g_tight.find(TightKey(cx, cz)); it != g_tight.end())
        for (TightSpot& t : it->second)
          if ((t.x - x) * (t.x - x) + (t.z - z) * (t.z - z) < 0.64f && std::fabs(t.y - y) < 2.0f) return ++t.times;
  g_tight[TightKey(TightCell(x), TightCell(z))].push_back({x, y, z, 1});
  return 1;
}

void Block(float x, float y, float z, float r, float seconds) {
  std::lock_guard lock(g_mutex);
  if (!g_nav || !g_query) return;
  const auto now = Clock::now();
  g_blocks.erase(std::remove_if(g_blocks.begin(), g_blocks.end(), [&](const BlockSpot& b) { return now >= b.until; }),
                 g_blocks.end());
  if (g_blocks.size() >= 256)  // (the one due to end soonest goes: the level-long ones stay)
    g_blocks.erase(std::min_element(g_blocks.begin(), g_blocks.end(),
                                    [](const BlockSpot& a, const BlockSpot& b) { return a.until < b.until; }));
  BlockSpot spot{x, y, z, r, now + std::chrono::milliseconds(int64_t(seconds * 1000)), {}};
  dtQueryFilter filter;
  filter.setIncludeFlags(kFlagWalk);
  const float c[3] = {x, y, z}, ext[3] = {r, 2.0f, r};
  dtPolyRef found[16];
  int n = 0;
  g_query->queryPolygons(c, ext, &filter, found, &n, 16);
  spot.polys.assign(found, found + n);
  if (spot.polys.empty()) return;
  g_blocks.push_back(std::move(spot));
  RebuildBlocked();
}

void ForEachPoly(const std::function<void(uint8_t, int, const float*)>& fn) {
  std::lock_guard lock(g_mutex);
  if (!g_nav) return;
  const dtNavMesh* nav = g_nav;
  float v[DT_VERTS_PER_POLYGON * 3];
  for (int t = 0; t < nav->getMaxTiles(); ++t) {
    const dtMeshTile* tile = nav->getTile(t);
    if (!tile || !tile->header) continue;
    for (int p = 0; p < tile->header->polyCount; ++p) {
      const dtPoly& poly = tile->polys[p];
      if (poly.getType() != DT_POLYTYPE_GROUND) continue;
      for (int k = 0; k < poly.vertCount; ++k) dtVcopy(&v[k * 3], &tile->verts[poly.verts[k] * 3]);
      fn(poly.getArea(), poly.vertCount, v);
    }
  }
}

void Unblock(float x, float z, float r) {
  std::lock_guard lock(g_mutex);
  g_blocks.erase(std::remove_if(g_blocks.begin(), g_blocks.end(),
                                [&](const BlockSpot& b) {
                                  const float dx = b.x - x, dz = b.z - z;
                                  return dx * dx + dz * dz < r * r;
                                }),
                 g_blocks.end());
  RebuildBlocked();
}

}  // namespace bf1943::botnav
