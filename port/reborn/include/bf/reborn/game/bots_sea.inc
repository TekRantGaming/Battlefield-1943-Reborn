// Ours, in bots.cpp: the bots of Large Conquest (large_conquest.h), whose islands lie apart in one sea.
//
// What they know of each island they know there too: the ground, the steps and what was learned from players are carried to
// where the island lies now (whole quarters of a turn, so cell goes to cell and step to step). What the walking map says of a
// place decides: ground of an old carrier that is open water here is left out.
//
// The chart is worked out from the walking map when the level's files are read, on their thread: which body of land a place
// belongs to, and where a landing boat has room. A bot whose flag lies on another body of land takes a boat there, whenever that
// is, and the boat's way leads round the islands and rocks to the shore that is nearest to the flag, water and walk together.
//
// Rush's sea map (rush_layout.h) is the small islands alone, nearer to each other. It has its chart as well; of the three islands
// there is nothing to know there, and a bot goes over the sea to the station of its job (bots_rush.inc). The Isle of Arran (arran.h) is
// one body of land with a chart for the boats from the carriers, and for the river.
std::vector<std::filesystem::path> NavMeshPlaces(const std::string& map, const std::filesystem::path& bots_dir);
namespace sea {

constexpr int kSide = 1024, kHalf = kSide / 2;  // cells of 2 m, over the whole map
constexpr int kBoat = 4, kBoats = kSide / kBoat; // a boat's cells: 8 m
constexpr int kPlace = 1000;                     // the goal of a way that is no flag: no flag's number reaches it

struct Chart {
  std::vector<uint8_t> kind;     // 0 neither, 1 ground, 3 open water
  std::vector<float> y;          // the ground's height
  std::vector<uint16_t> land;    // which body of land, 0: at sea. The shallows round it belong to it.
  std::vector<uint8_t> room;     // a boat's cell: 0 closed, 1 open beside something, 2 open
  int lands = 0;
  double ms = 0;
  struct Landing { int cell; float walk; float shore[3]; };  // a boat's cell, and the walk from the shore beside it
  std::map<int, std::vector<Landing>> landings[2];           // of flags and of any other places, by their cell (Landings)
};
std::shared_ptr<Chart> chart;  // the level's; none on every other map

bool Own(const std::string& map) { return MapFileName(map) == "Gilbert_Islands" || MapFileName(map) == "Isle_of_Arran"; }  // nothing of the three islands in it
bool Is(const std::string& map) { return MapFileName(map) == "Large_Conquest" || Own(map); }
bool On() { return chart != nullptr; }
int64_t At(int cx, int cz) {
  cx += kHalf, cz += kHalf;
  return cx < 0 || cz < 0 || cx >= kSide || cz >= kSide ? -1 : int64_t(cz) * kSide + cx;
}
int64_t At(uint64_t cell) { return At(CellX(cell), CellZ(cell)); }

// Where two floors lie above each other the picture of the walking map has the lower one. At a bridge that is the bank under its end:
// the deck began 4 m over the ground, and no tank crossed the stone bridge of the Isle of Arran, which carries the road from Brodick to
// the castle. So the cells of that island's two bridges have their deck's height.
void Decks(const botnav::ReadMesh& mesh, std::vector<uint8_t>& kind, std::vector<float>& y) {
  std::vector<uint8_t> high(kind.size(), 0);
  std::vector<float> top(y.size(), 0.0f);
  botnav::Draw(mesh, -float(kSide), -float(kSide), kCell, kSide, kSide, high.data(), top.data(), true);
  std::istringstream text(
#include <bf/reborn/game/arran/4-plain.inc>
#include <bf/reborn/game/arran/5-rosa.inc>
  );
  for (std::string line; std::getline(text, line);) {
    std::istringstream l(line);
    std::string word, what;
    float bx = 0, bz = 0, turn = 0;
    if (!(l >> word >> what >> bx >> bz >> turn) || word != "put" || what.find("bridge") == std::string::npos) continue;
    const float half = (what == "bridge_stone" ? 16.6f : 20.7f) + 1.0f, s = std::sin(turn * 0.0174533f), c = std::cos(turn * 0.0174533f);
    for (int z = CellOf(bz - half); z <= CellOf(bz + half); ++z)
      for (int x = CellOf(bx - half); x <= CellOf(bx + half); ++x) {
        const float dx = CellCenter(x) - bx, dz = CellCenter(z) - bz;
        const size_t i = size_t(z + kHalf) * kSide + size_t(x + kHalf);
        if (std::fabs(dx * c - dz * s) < half && std::fabs(dx * s + dz * c) < 4.0f && high[i] == 1) kind[i] = 1, y[i] = top[i];
      }
  }
}

void ShoresAhead(Chart& c, float water);
void CheckMesh(const std::string& map);

std::shared_ptr<Chart> MakeChart(const botnav::ReadMesh& mesh, const std::string& map) {
  const auto t0 = Clock::now();
  auto c = std::make_shared<Chart>();
  const size_t n = size_t(kSide) * kSide;
  c->kind.assign(n, 0), c->y.assign(n, 0.0f), c->land.assign(n, 0);
  botnav::Draw(mesh, -float(kSide), -float(kSide), kCell, kSide, kSide, c->kind.data(), c->y.data());
  if (MapFileName(map) == "Isle_of_Arran") Decks(mesh, c->kind, c->y);
  // How far a cell is from ground, up to 8 m: that close it belongs to the land.
  std::vector<uint8_t> off(n, 255);
  std::vector<int> now, then;
  for (size_t i = 0; i < n; ++i)
    if (c->kind[i] == 1) off[i] = 0, now.push_back(int(i));
  for (uint8_t d = 1; d <= 4; ++d, now.swap(then)) {
    then.clear();
    for (int i : now)
      for (int k = 0; k < 4; ++k) {
        const int x = i % kSide + kDx[k], z = i / kSide + kDz[k];
        if (x < 0 || z < 0 || x >= kSide || z >= kSide) continue;
        const int m = z * kSide + x;
        if (off[size_t(m)] == 255) off[size_t(m)] = d, then.push_back(m);
      }
  }
  for (size_t i = 0; i < n; ++i) {
    if (off[i] == 255 || c->land[i]) continue;
    const uint16_t id = uint16_t(++c->lands);
    now.assign(1, int(i)), c->land[i] = id;
    while (!now.empty()) {
      const int at = now.back();
      now.pop_back();
      for (int k = 0; k < 8; ++k) {
        const int x = at % kSide + kDx[k], z = at / kSide + kDz[k];
        if (x < 0 || z < 0 || x >= kSide || z >= kSide) continue;
        const int m = z * kSide + x;
        if (off[size_t(m)] != 255 && !c->land[size_t(m)]) c->land[size_t(m)] = id, now.push_back(m);
      }
    }
  }
  // A boat's cell is open where all of it is water of a boat's depth; dearer beside one that is not.
  c->room.assign(size_t(kBoats) * kBoats, 0);
  for (int z = 0; z < kBoats; ++z)
    for (int x = 0; x < kBoats; ++x) {
      bool open = true;
      for (int k = 0; k < kBoat * kBoat && open; ++k)
        open = c->kind[size_t(z * kBoat + k / kBoat) * kSide + size_t(x * kBoat + k % kBoat)] == 3;
      c->room[size_t(z) * kBoats + size_t(x)] = open ? 2 : 0;
    }
  for (int z = 0; z < kBoats; ++z)
    for (int x = 0; x < kBoats; ++x)
      if (uint8_t& r = c->room[size_t(z) * kBoats + size_t(x)]; r)
        for (int k = 0; k < 8; ++k) {
          const int mx = x + kDx[k], mz = z + kDz[k];
          if (mx >= 0 && mz >= 0 && mx < kBoats && mz < kBoats && !c->room[size_t(mz) * kBoats + size_t(mx)]) r = 1;
        }
  c->ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
  if (MapFileName(map) == "Isle_of_Arran") ShoresAhead(*c, KnownWater(MapFileName(map))), CheckMesh(map);
  return c;
}

// Which body of land a place is on: 0 far out at sea.
int Land(const Chart& c, const float p[3]) {
  const int cx = CellOf(p[0]), cz = CellOf(p[2]);
  if (const int64_t i = At(cx, cz); i >= 0 && c.land[size_t(i)]) return c.land[size_t(i)];
  int best = INT_MAX, id = 0;
  for (int dz = -8; dz <= 8; ++dz)
    for (int dx = -8; dx <= 8; ++dx)
      if (const int64_t i = At(cx + dx, cz + dz); i >= 0 && c.land[size_t(i)] && dx * dx + dz * dz < best)
        best = dx * dx + dz * dz, id = c.land[size_t(i)];
  return id;
}
int Land(const float p[3]) { return chart ? Land(*chart, p) : 0; }
// Whether the way from one place to the other leads over the open sea.
bool Between(const float a[3], const float b[3]) {
  if (!chart) return false;
  const int to = Land(b);
  return to && Land(a) != to;
}
// What a flag over the sea counts more than its distance: first the island a bot is on. A bot without a boat stays there.
float Far(const float from[3], const float flag[3], bool no_boat = false) {
  return !chart || !Between(from, flag) ? 0.0f : no_boat ? 5000.0f : 300.0f;
}

// Whether rocks lie on the straight way from a boat's cell to a place on the shore: two cells of nothing in it are one.
bool Rocks(const Chart& c, float ax, float az, float bx, float bz) {
  int none = 0;
  const int n = std::max(1, int(std::hypot(bx - ax, bz - az) / kCell));
  for (int k = 0; k <= n; ++k)
    if (const int64_t i = At(CellOf(ax + (bx - ax) * float(k) / float(n)), CellOf(az + (bz - az) * float(k) / float(n))); i >= 0) none += c.kind[size_t(i)] == 0;
  return none > 1;
}

// The shores from which a place can be walked to, each at its boat's cell with the shortest walk there: all of them, and those with no rocks
// before them. One walk over the land gives both; a list that nobody wants is nullptr.
void Shores(const Chart& c, const float pos[3], float water, std::vector<Chart::Landing>* all, std::vector<Chart::Landing>* clear) {
  if (!Land(c, pos)) return;
  std::vector<float> walk(size_t(kSide) * kSide, 1e30f);  // (by cell: in a table of hashes the Isle of Arran took 0.4 s)
  using Item = std::pair<float, int>;
  std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
  for (int r = 0; r <= 8 && open.empty(); ++r)
    for (int dz = -r; dz <= r; ++dz)
      for (int dx = -r; dx <= r; ++dx)
        if (const int64_t i = At(CellOf(pos[0]) + dx, CellOf(pos[2]) + dz); i >= 0 && std::max(std::abs(dx), std::abs(dz)) == r && c.kind[size_t(i)] == 1)
          walk[size_t(i)] = 0.0f, open.push({0.0f, int(i)});
  std::unordered_map<int, Chart::Landing> best[2];
  while (!open.empty()) {
    const auto [d, i] = open.top();
    open.pop();
    if (d > walk[size_t(i)]) continue;
    const int x = i % kSide, z = i / kSide;
    if (c.y[size_t(i)] < water + 1.0f)  // a shore: the boat's cells within 14 m
      for (int bz = std::max(0, (z - 7) / kBoat); bz <= std::min(kBoats - 1, (z + 7) / kBoat); ++bz)
        for (int bx = std::max(0, (x - 7) / kBoat); bx <= std::min(kBoats - 1, (x + 7) / kBoat); ++bx) {
          const int b = bz * kBoats + bx;
          if (!c.room[size_t(b)]) continue;
          const float px = CellCenter(x - kHalf), pz = CellCenter(z - kHalf);
          const float mx = (float(bx) + 0.5f) * 8.0f - float(kSide), mz = (float(bz) + 0.5f) * 8.0f - float(kSide), by = std::hypot(px - mx, pz - mz);
          for (int k = 0; k < 2; ++k) {
            if (!(k ? clear : all)) continue;
            if (const auto it = best[k].find(b); it != best[k].end() && d + by >= it->second.walk) continue;
            if (k && Rocks(c, mx, mz, px, pz)) continue;
            best[k][b] = {b, d + by, {px, c.y[size_t(i)], pz}};
          }
        }
    for (int k = 0; k < 8; ++k) {
      const int mx = x + kDx[k], mz = z + kDz[k];
      if (mx < 0 || mz < 0 || mx >= kSide || mz >= kSide) continue;
      const int m = mz * kSide + mx;
      if (c.kind[size_t(m)] != 1 || std::fabs(c.y[size_t(m)] - c.y[size_t(i)]) > 1.6f * (k < 4 ? 1.0f : 1.4f)) continue;
      const float w = d + (k < 4 ? kCell : kCell * 1.41421f);
      if (w < walk[size_t(m)]) walk[size_t(m)] = w, open.push({w, m});
    }
  }
  for (int k = 0; k < 2; ++k)
    if (auto* out = k ? clear : all)
      for (const auto& [b, l] : best[k]) out->push_back(l);
}

// A walking map that is older than the level leads bots into new walls and past new doors, and nothing else tells it. So what it was made of stands
// beside it, as a sum (scripts/r2d/bot_maps.py).
void CheckMesh(const std::string& map) {
  for (std::filesystem::path file : NavMeshPlaces(map, BotsDir())) {
    std::error_code none;
    if (file.empty() || !std::filesystem::exists(file, none)) continue;
    std::ifstream in(file += ".sum");
    uint32_t of = 0;
    if (!(in >> std::hex >> of)) return;
    if (const uint32_t now = bf::reborn::arran::walk_sum(); now && of != now)
      REXLOG_WARN("BF bots: the walking map of {} was made of another state of the level ({:08x}, and this is {:08x}): bots may hang where something has changed", map, of, now);
    return;
  }
}

// A walk over all of the Isle of Arran takes a tenth of a second and more, for which everybody in the match stood still, once for each flag and
// once more for who swims to it. So the places of its modes have their shores before the match begins: on the thread that reads the level's files.
void ShoresAhead(Chart& c, float water) {
  const auto t0 = Clock::now();
  std::vector<std::array<float, 3>> goals;
  if (const auto* plan = bf::reborn::rush::now_played()) {
    for (const auto& base : plan->bases)
      for (const auto& s : base.station) goals.push_back({s.x, s.y, s.z});
  } else {
    // The flags of both Conquests: the map's name is the same, so the chart stays when a server goes from one to the other.
    std::istringstream text(
#include <bf/reborn/game/arran/conquest.inc>
#include <bf/reborn/game/arran/large.inc>
    );
    for (std::string line; std::getline(text, line);) {
      std::istringstream l(line.starts_with("flag ") ? line.substr(line.rfind('"') + 1) : std::string());  // flag "Brodick" 283.5 478.5 20
      if (float x = 0, z = 0; l >> x >> z) goals.push_back({x, 0.0f, z});
    }
  }
  for (const auto& p : goals) {
    const int cell = int(At(CellOf(p[0]), CellOf(p[2])));
    if (cell >= 0 && !c.landings[0].count(cell)) Shores(c, p.data(), water, &c.landings[0][cell], &c.landings[1][cell]);
  }
  REXLOG_INFO("BF bots sea: the shores for {} places worked out ahead in {:.0f} ms", c.landings[0].size(), std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
}

// The shores of a place, as they were worked out ahead or else when it is first asked for: of a flag all of them, for its boats; of any other place
// those with no rocks before them, for a boat or for who swims.
const std::vector<Chart::Landing>& Landings(const float pos[3], bool flag) {
  static const std::vector<Chart::Landing> none;
  const int cell = int(At(CellOf(pos[0]), CellOf(pos[2])));
  if (cell < 0) return none;
  auto& known = chart->landings[flag ? 0 : 1];
  if (const auto it = known.find(cell); it != known.end()) return it->second;
  auto& out = known[cell];
  const auto t0 = Clock::now();
  Shores(*chart, pos, nav.water, flag ? &out : nullptr, flag ? nullptr : &out);
  if (const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count(); ms > 30.0)
    REXLOG_INFO("BF bots sea: the shores for {} at {:.0f}, {:.0f} worked out in {:.0f} ms, in the match: {} places for a boat", flag ? "a flag" : "a place", pos[0], pos[2], ms, out.size());
  return out;
}

// Where other boats lie or are about to land. In the closed corner between two hulls a whole crew got stuck for minutes.
// Kept in Rush and on the Isle of Arran, where every boat for a flag came to the same few metres of beach.
std::vector<std::array<float, 2>> moored;

// Shores on this level that held who swam to them, too steep to get out at (Rush notes them).
std::vector<std::array<float, 2>> steep;
const void* steep_of = nullptr;
void Steep(const float shore[3]) {
  if (steep_of != chart.get()) steep.clear(), steep_of = chart.get();
  if (steep.size() < 64) steep.push_back({shore[0], shore[2]});
}

// A boat's way to the shore nearest to a flag, its last point on the land. Empty: none. `side` other than 0: by the shores on that side of the
// straight way (its sign) and by a stretch of them that it likes (its number), even if it is a little longer, so that not every boat of a landing
// goes to the same beach and lies in the others' way there. Beside a boat that lies there it does not land if there is another place.
std::vector<std::array<float, 3>> Route(const float from[3], int flag, const float to[3], int side = 0) {
  const auto& shores = Landings(to, flag < kPlace);
  if (shores.empty()) return {};
  const auto place = [](int b) { return std::array<float, 3>{(float(b % kBoats) + 0.5f) * 8.0f - float(kSide), nav.water, (float(b / kBoats) + 0.5f) * 8.0f - float(kSide)}; };
  const int fx = int((from[0] + float(kSide)) / 8.0f), fz = int((from[2] + float(kSide)) / 8.0f);
  int start = -1, start_d = INT_MAX;
  for (int dz = -8; dz <= 8; ++dz)
    for (int dx = -8; dx <= 8; ++dx) {
      const int x = fx + dx, z = fz + dz;
      if (x >= 0 && z >= 0 && x < kBoats && z < kBoats && chart->room[size_t(z) * kBoats + size_t(x)] && dx * dx + dz * dz < start_d)
        start_d = dx * dx + dz * dz, start = z * kBoats + x;
    }
  if (start < 0) return {};
  std::unordered_map<int, const Chart::Landing*> shore;
  for (const auto& l : shores) shore[l.cell] = &l;
  const float kWalk = side && flag < kPlace ? 2.6f : 1.8f;  // a metre on foot against one in the boat; more for a flag of the Isle of Arran, whose shores rise
  std::vector<float> dist(chart->room.size(), 1e30f);
  std::vector<int> prev(chart->room.size(), -1);
  using Item = std::pair<float, int>;
  std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
  dist[size_t(start)] = 0, open.push({0.0f, start});
  float best = 1e30f;
  const Chart::Landing* end = nullptr;
  while (!open.empty()) {
    const auto [d, i] = open.top();
    open.pop();
    if (d >= best) break;
    if (d > dist[size_t(i)]) continue;
    if (const auto it = shore.find(i); it != shore.end() && !(side && flag >= kPlace && it->second->walk > 0.7f * Dist2D(from, to))) {  // (not to a beach of this side)
      const float* const s = it->second->shore;
      const bool other = float(side) * ((to[0] - from[0]) * (s[2] - from[2]) - (to[2] - from[2]) * (s[0] - from[0])) < 0;
      uint32_t h = uint32_t(i % kBoats / 2) * 73856093u ^ uint32_t(i / kBoats / 2) * 19349663u ^ uint32_t(std::abs(side)) * 83492791u;
      h = (h ^ h >> 13) * 0x5bd1e995u, h ^= h >> 15;
      float whim = side ? 40.0f * float(h & 1023) / 1023.0f : 0.0f;
      const std::array<float, 3> boat = place(i);
      for (size_t k = 0; side && k < moored.size(); ++k)
        if (std::min(std::hypot(moored[k][0] - s[0], moored[k][1] - s[2]), std::hypot(moored[k][0] - boat[0], moored[k][1] - boat[2])) < 10.0f) whim += 60.0f;
      if (const float c = d + it->second->walk * kWalk + (other ? 45.0f : 0.0f) + whim; c < best) best = c, end = it->second;
    }
    const int x = i % kBoats, z = i / kBoats;
    for (int k = 0; k < 8; ++k) {
      const int mx = x + kDx[k], mz = z + kDz[k];
      if (mx < 0 || mz < 0 || mx >= kBoats || mz >= kBoats) continue;
      const int m = mz * kBoats + mx;
      const uint8_t room = chart->room[size_t(m)];
      if (!room || (k >= 4 && (!chart->room[size_t(z) * kBoats + size_t(mx)] || !chart->room[size_t(mz) * kBoats + size_t(x)]))) continue;
      const float c = d + (k < 4 ? 8.0f : 11.3f) * (room == 1 ? 1.8f : 1.0f);
      if (c < dist[size_t(m)]) dist[size_t(m)] = c, prev[size_t(m)] = i, open.push({c, m});
    }
  }
  if (!end) return {};
  std::vector<int> cells;
  for (int i = end->cell; i >= 0; i = prev[size_t(i)]) cells.push_back(i);
  std::reverse(cells.begin(), cells.end());
  std::vector<std::array<float, 3>> out;
  for (size_t i = 0; i < cells.size(); ++i) {
    const bool turn = i && i + 1 < cells.size() && cells[i + 1] - cells[i] != cells[i] - cells[i - 1];
    const auto p = place(cells[i]);
    if (i + 1 == cells.size() || (turn && (out.empty() || Dist2D(out.back().data(), p.data()) >= 15.0f)) || (!out.empty() && Dist2D(out.back().data(), p.data()) >= 60.0f) ||
        (out.empty() && Dist2D(from, p.data()) >= 30.0f))
      out.push_back(p);
  }
  out.push_back({end->shore[0], end->shore[1], end->shore[2]});
  return out;
}

// The same to any other place.
std::vector<std::array<float, 3>> Route(const float from[3], const float to[3], int side = 0) { return Route(from, kPlace, to, side); }

// Where who swims goes on land for a place: the shore from which it is there soonest. A metre swum takes as long as 2.5 on foot. It swims
// straight on, so another shore is better than one behind rocks or behind a boat that lies there.
bool Ashore(const float from[3], const float to[3], float shore[3]) {
  if (!chart) return false;
  float best = 1e30f;
  for (const Chart::Landing& l : Landings(to, false)) {
    float d = 2.5f * Dist2D(from, l.shore) + l.walk;
    if (d >= best) continue;
    const float x = l.shore[0] - from[0], z = l.shore[2] - from[2], n = std::max(1.0f, x * x + z * z);
    for (const auto& b : moored) {
      const float t = std::clamp(((b[0] - from[0]) * x + (b[1] - from[2]) * z) / n, 0.0f, 1.0f);
      if (std::hypot(from[0] + t * x - b[0], from[2] + t * z - b[1]) < 5.0f) d += 30.0f;
    }
    for (const auto& b : steep)
      if (std::hypot(l.shore[0] - b[0], l.shore[2] - b[1]) < 4.0f) d += 150.0f;
    if (d < best && Rocks(*chart, from[0], from[2], l.shore[0], l.shore[2])) d += 60.0f;
    if (d < best) best = d, std::copy(l.shore, l.shore + 3, shore);
  }
  return best < 1e30f;
}

// Whether who swims has its shore so near that it takes no boat. On the Isle of Arran a crew that had just landed took the next one that lay there.
bool Close(const float from[3], const float to[3]) {
  float shore[3];
  return from[1] < nav.water - 1.0f && Ashore(from, to, shore) && Dist2D(from, shore) < 70.0f;
}

// Whether a boat can go straight from one place to the other with room at both sides.
bool Clear(const float a[3], const float b[3]) {
  if (!chart) return false;
  const float d = Dist2D(a, b);
  for (float t = 0; t < d; t += 4.0f) {
    const int x = int((a[0] + (b[0] - a[0]) * t / d + float(kSide)) / 8.0f), z = int((a[2] + (b[2] - a[2]) * t / d + float(kSide)) / 8.0f);
    if (x < 0 || z < 0 || x >= kBoats || z >= kBoats) return false;
    const uint8_t room = chart->room[size_t(z) * kBoats + size_t(x)];
    if (!room ? t > 12.0f : room == 1 && t > 24.0f) return false;
  }
  return true;
}

// The way's points that are behind the boat or need no turn at: it aims at the farthest it can go straight to. A boat turns
// in a wide circle, so one that had to touch every point went round and round them.
void Ahead(std::vector<std::array<float, 3>>& way, const float at[3]) {
  size_t to = 0;
  for (size_t i = 1; i + 1 < way.size() && i <= 6; ++i)
    if (Clear(at, way[i].data())) to = i;
  if (!to && way.size() > 1 && Dist2D(at, way[0].data()) < 25.0f && (way.size() == 2 || Clear(at, way[1].data()) || Dist2D(at, way[0].data()) < 14.0f)) to = 1;
  way.erase(way.begin(), way.begin() + std::ptrdiff_t(to));
}

// ---- What is known of the islands -----------------------------------------------------------------------------

struct Carry {
  int c = 1, s = 0, x = 0, z = 0, island = 0;
  float up = 0;
  int way[8] = {};
  explicit Carry(int i) : island(i) {
    namespace lay = bf::reborn::large;
    constexpr int C[4] = {1, 0, -1, 0}, S[4] = {0, 1, 0, -1};
    const auto& at = lay::kLayout[size_t(i)];
    c = C[at.turn & 3], s = S[at.turn & 3], x = at.x, z = at.z, up = float(lay::up_of(at));
    for (int d = 0; d < 8; ++d)
      for (int e = 0; e < 8; ++e)
        if (kDx[e] == c * kDx[d] + s * kDz[d] && kDz[e] == c * kDz[d] - s * kDx[d]) way[d] = e;
  }
  uint64_t Cell(int cx, int cz) const {  // by the cells' middles, in whole metres
    const int px = 2 * cx + 1, pz = 2 * cz + 1;
    return CellKey((c * px + s * pz + x - 1) / 2 - ((c * px + s * pz + x - 1) % 2 < 0), (c * pz - s * px + z - 1) / 2 - ((c * pz - s * px + z - 1) % 2 < 0));
  }
  uint64_t Cell(uint64_t k) const { return Cell(CellX(k), CellZ(k)); }
  uint64_t Step(uint64_t k) const {
    const uint64_t to = Cell(StepCellX(k), StepCellZ(k));
    return StepKey(CellX(to), CellZ(to), way[k & 7]);
  }
  uint8_t Steps(uint8_t bits) const {
    uint8_t out = 0;
    for (int d = 0; d < 8; ++d)
      if (bits & (1 << d)) out |= uint8_t(1 << way[d]);
    return out;
  }
};

// Whether the walking map has ground there. Without one the nearest island's middle decides.
bool Ground(const Chart* c, uint64_t cell, int island) {
  const int64_t i = At(cell);
  if (i < 0) return false;
  if (c) return c->kind[size_t(i)] == 1;
  float best = 1e9f;
  int mine = 0;
  for (int k = 0; k < bf::reborn::large::kIslands; ++k)
    if (const float d = std::hypot(CellCenter(CellX(cell)) - float(bf::reborn::large::kLayout[size_t(k)].x), CellCenter(CellZ(cell)) - float(bf::reborn::large::kLayout[size_t(k)].z)); d < best)
      best = d, mine = k;
  return mine == island;
}
constexpr const char* kNames[] = {"Wake_Island", "Guadalcanal", "Iwo_Jima"};  // the shared set's files, in kLayout's order

void Join(Learned& to, const Learned& from, int island, const Chart* chart) {
  const Carry by(island);
  for (const auto& [k, y] : from.walk_y)
    if (const uint64_t at = by.Cell(k); Ground(chart, at, island)) to.walk_y[at] = y + by.up;
  for (const auto& [k, w] : from.step_use) {
    const uint64_t at = by.Step(k);
    if (Ground(chart, CellKey(StepCellX(at), StepCellZ(at)), island)) to.step_use[at] = w;
  }
  const auto cells = [&](std::unordered_map<uint64_t, float>& out, const std::unordered_map<uint64_t, float>& in) {
    for (const auto& [k, w] : in)
      if (const uint64_t at = by.Cell(k); Ground(chart, at, island)) out[at] += w;
  };
  for (int s = 0; s < 2; ++s) cells(to.kills[s], from.kills[s]), cells(to.deaths[s], from.deaths[s]), cells(to.waits[s], from.waits[s]);
  for (const auto& [flag, steps] : from.ways_in) {
    // (Iwo Jima's airfield has Wake Island's name in the game's files, and one of its own here.)
    std::string name = flag;
    for (const auto& f : bf::reborn::large::kFlags)
      if (f.island == island && f.shown && flag == f.name) name = f.shown;
    auto& out = to.ways_in[name];
    for (const auto& [k, w] : steps) out[by.Step(k)] += w;
  }
  for (const auto& [key, v] : from.vehicles) {
    if (key.rfind("LCVP", 0) == 0) continue;  // (the boats have ways of their own here)
    auto& out = to.vehicles[key];
    out.time += v.time, out.kills += v.kills, out.kill_dist += v.kill_dist;
    for (const auto& [k, c] : v.cells)
      if (const uint64_t at = by.Cell(k); Ground(chart, at, island)) out.cells[at].first += c.first + by.up * c.second, out.cells[at].second += c.second;
    cells(out.kills_at, v.kills_at);
  }
}

// The three islands' shared files as this map's.
bool JoinLearned(const std::string& map, const std::filesystem::path& dir, const Chart* chart, Learned& out) {
  bool any = false;
  for (int i = 0; i < bf::reborn::large::kIslands && !Own(map); ++i) {
    Learned one;
    if (ReadLearned(dir / (std::string(kNames[i]) + ".txt"), one)) Join(out, one, i, chart), any = true;
  }
  return any;
}
GridPart JoinGrids(const std::string& map, const std::filesystem::path& dir, const Chart* chart) {
  GridPart out;
  std::unordered_set<uint64_t> had;
  for (int i = 0; i < bf::reborn::large::kIslands && !Own(map); ++i) {
    std::ifstream f(dir / (std::string(kNames[i]) + ".grid"), std::ios::binary);
    const GridPart one = ParseGrid(std::string(std::istreambuf_iterator<char>(f), {}));
    if (!one.ok || one.cells_only) continue;
    const Carry by(i);
    out.recs.reserve(out.recs.size() + one.recs.size() + size_t(kSide) * 200);
    for (const GridRec& r : one.recs) {
      const uint64_t at = by.Cell(r.k);
      if (r.state != 1 || !Ground(chart, at, i) || !had.insert(at).second) continue;
      out.recs.push_back({at, r.y + by.up, r.state, by.Steps(r.open), by.Steps(r.closed)});
    }
  }
  if (out.recs.empty() && !Own(map)) return out;
  // What the walking map has besides, the small islands, the carriers and the docks among it, and the water round the land.
  if (chart)
    for (int z = 0; z < kSide; ++z)
      for (int x = 0; x < kSide; ++x) {
        const size_t i = size_t(z) * kSide + size_t(x);
        const uint64_t k = CellKey(x - kHalf, z - kHalf);
        if (!chart->land[i] || !chart->kind[i] || had.count(k)) continue;
        uint8_t open = 0;
        for (int d = 0; d < 8; ++d) {
          const int mx = x + kDx[d], mz = z + kDz[d];
          if (mx < 0 || mz < 0 || mx >= kSide || mz >= kSide) continue;
          const size_t m = size_t(mz) * kSide + size_t(mx);
          if (chart->kind[m] && (chart->kind[m] == 3 || chart->kind[i] == 3 || std::fabs(chart->y[m] - chart->y[i]) < kMaxStep)) open |= uint8_t(1 << d);
        }
        out.recs.push_back({k, chart->kind[i] == 1 ? chart->y[i] : 214.8f, chart->kind[i], open, 0});
      }
  std::sort(out.recs.begin(), out.recs.end(), [](const GridRec& a, const GridRec& b) { return a.k < b.k; });
  out.ok = true, out.done = 1, out.count = out.recs.size();
  return out;
}

}  // namespace sea
