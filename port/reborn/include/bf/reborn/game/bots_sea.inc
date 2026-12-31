// Ours, in bots.cpp: the bots of Large Conquest (large_conquest.h), whose islands lie apart in one sea.
//
// What they know of each island they know there too: the ground, the steps and what was learned from players are carried to
// where the island lies now (whole quarters of a turn, so cell goes to cell and step to step). What the walking map says of a
// place decides: ground of an old carrier that is open water here is left out.
//
// The chart is worked out from the walking map when the level's files are read, on their thread: which body of land a place
// belongs to, and where a landing boat has room. A bot whose flag lies on another body of land takes a boat there, whenever that
// is, and the boat's way leads round the islands and rocks to the shore that is nearest to the flag, water and walk together.
namespace sea {

constexpr int kSide = 1024, kHalf = kSide / 2;  // cells of 2 m, over the whole map
constexpr int kBoat = 4, kBoats = kSide / kBoat; // a boat's cells: 8 m

struct Chart {
  std::vector<uint8_t> kind;     // 0 neither, 1 ground, 3 open water
  std::vector<float> y;          // the ground's height
  std::vector<uint16_t> land;    // which body of land, 0: at sea. The shallows round it belong to it.
  std::vector<uint8_t> room;     // a boat's cell: 0 closed, 1 open beside something, 2 open
  int lands = 0;
  double ms = 0;
  struct Landing { int cell; float walk; float shore[3]; };  // a boat's cell, and the walk from the shore beside it
  std::map<int, std::vector<Landing>> landings;              // by flag, worked out when first asked for
};
std::shared_ptr<Chart> chart;  // the level's; none on every other map

bool Is(const std::string& map) { return MapFileName(map) == "Large_Conquest"; }
bool On() { return chart != nullptr; }
int64_t At(int cx, int cz) {
  cx += kHalf, cz += kHalf;
  return cx < 0 || cz < 0 || cx >= kSide || cz >= kSide ? -1 : int64_t(cz) * kSide + cx;
}
int64_t At(uint64_t cell) { return At(CellX(cell), CellZ(cell)); }

std::shared_ptr<Chart> MakeChart(const botnav::ReadMesh& mesh) {
  const auto t0 = Clock::now();
  auto c = std::make_shared<Chart>();
  const size_t n = size_t(kSide) * kSide;
  c->kind.assign(n, 0), c->y.assign(n, 0.0f), c->land.assign(n, 0);
  botnav::Draw(mesh, -float(kSide), -float(kSide), kCell, kSide, kSide, c->kind.data(), c->y.data());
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
  return c;
}

// Which body of land a place is on: 0 far out at sea.
int Land(const float p[3]) {
  if (!chart) return 0;
  const int cx = CellOf(p[0]), cz = CellOf(p[2]);
  if (const int64_t i = At(cx, cz); i >= 0 && chart->land[size_t(i)]) return chart->land[size_t(i)];
  int best = INT_MAX, id = 0;
  for (int dz = -8; dz <= 8; ++dz)
    for (int dx = -8; dx <= 8; ++dx)
      if (const int64_t i = At(cx + dx, cz + dz); i >= 0 && chart->land[size_t(i)] && dx * dx + dz * dz < best)
        best = dx * dx + dz * dz, id = chart->land[size_t(i)];
  return id;
}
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

// The shores from which a flag can be walked to, each at its boat's cell with the shortest walk there.
const std::vector<Chart::Landing>& Landings(int flag, const float pos[3]) {
  if (const auto it = chart->landings.find(flag); it != chart->landings.end()) return it->second;
  auto& out = chart->landings[flag];
  const uint16_t id = uint16_t(Land(pos));
  if (!id) return out;
  std::unordered_map<int, float> walk;
  using Item = std::pair<float, int>;
  std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
  for (int r = 0; r <= 8 && open.empty(); ++r)
    for (int dz = -r; dz <= r; ++dz)
      for (int dx = -r; dx <= r; ++dx)
        if (const int64_t i = At(CellOf(pos[0]) + dx, CellOf(pos[2]) + dz); i >= 0 && std::max(std::abs(dx), std::abs(dz)) == r && chart->kind[size_t(i)] == 1)
          walk[int(i)] = 0.0f, open.push({0.0f, int(i)});
  std::unordered_map<int, Chart::Landing> best;
  while (!open.empty()) {
    const auto [d, i] = open.top();
    open.pop();
    if (d > walk[i]) continue;
    const int x = i % kSide, z = i / kSide;
    if (chart->y[size_t(i)] < nav.water + 1.0f)  // a shore: the boat's cells within 14 m
      for (int bz = std::max(0, (z - 7) / kBoat); bz <= std::min(kBoats - 1, (z + 7) / kBoat); ++bz)
        for (int bx = std::max(0, (x - 7) / kBoat); bx <= std::min(kBoats - 1, (x + 7) / kBoat); ++bx) {
          const int b = bz * kBoats + bx;
          if (!chart->room[size_t(b)]) continue;
          const float px = CellCenter(x - kHalf), pz = CellCenter(z - kHalf);
          const float by = std::hypot(px - (float(bx) + 0.5f) * 8.0f + float(kSide), pz - (float(bz) + 0.5f) * 8.0f + float(kSide));
          if (const auto it = best.find(b); it == best.end() || d + by < it->second.walk)
            best[b] = {b, d + by, {px, chart->y[size_t(i)], pz}};
        }
    for (int k = 0; k < 8; ++k) {
      const int mx = x + kDx[k], mz = z + kDz[k];
      if (mx < 0 || mz < 0 || mx >= kSide || mz >= kSide) continue;
      const int m = mz * kSide + mx;
      if (chart->kind[size_t(m)] != 1 || std::fabs(chart->y[size_t(m)] - chart->y[size_t(i)]) > 1.6f * (k < 4 ? 1.0f : 1.4f)) continue;
      const float c = d + (k < 4 ? kCell : kCell * 1.41421f);
      if (const auto it = walk.find(m); it == walk.end() || c < it->second) walk[m] = c, open.push({c, m});
    }
  }
  for (const auto& [b, l] : best) out.push_back(l);
  return out;
}

// A boat's way to the shore nearest to a flag, its last point on the land. Empty: none.
std::vector<std::array<float, 3>> Route(const float from[3], int flag, const float to[3]) {
  const auto& shores = Landings(flag, to);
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
  constexpr float kWalk = 1.8f;  // a metre on foot against one in the boat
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
    if (const auto it = shore.find(i); it != shore.end() && d + it->second->walk * kWalk < best) best = d + it->second->walk * kWalk, end = it->second;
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
bool JoinLearned(const std::filesystem::path& dir, const Chart* chart, Learned& out) {
  bool any = false;
  for (int i = 0; i < bf::reborn::large::kIslands; ++i) {
    Learned one;
    if (ReadLearned(dir / (std::string(kNames[i]) + ".txt"), one)) Join(out, one, i, chart), any = true;
  }
  return any;
}
GridPart JoinGrids(const std::filesystem::path& dir, const Chart* chart) {
  GridPart out;
  std::unordered_set<uint64_t> had;
  for (int i = 0; i < bf::reborn::large::kIslands; ++i) {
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
  if (out.recs.empty()) return out;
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
