// The ways for tanks (docs/r2d/bots.md). A part of Reborn's bots.cpp, inside its namespace field, before Build.
//
// A tank drove straight for its flag, round what its rays met 10 m ahead, and rays do not meet water: on Wake Island every
// match lost two to four tanks in the lagoon. The thread that works out the soldiers' ways to the flags works out the tanks'
// too, over the same cells: dry ground, level enough and with room to both sides; where players drove is the best ground.
constexpr float kTankFar = 60000.0f;

// Where tanks were held (something the cells do not know): dear ground for all of them until the level ends. The server's thread.
std::vector<std::array<float, 2>> tank_held;
bool tank_held_new = false;

void TankHeld(const float at[3], float yaw) {
  const std::array<float, 2> p = {at[0] - std::sin(yaw) * 3.0f, at[2] + std::cos(yaw) * 3.0f};
  for (const auto& h : tank_held)
    if (std::hypot(h[0] - p[0], h[1] - p[1]) < 2.0f) return;
  if (tank_held.size() < 200) tank_held.push_back(p), tank_held_new = true;
}

// What the walking map knows of each cell (0 not asked, 1 room for a tank, 2 something within a tank's half width, 3 in its middle).
// Asked once a level, on the thread that works out the ways.
const std::vector<uint8_t>* TankRoom(const Snapshot& s, const std::vector<uint8_t>& cost, int gen) {
  static std::vector<uint8_t> room;
  static int of = -1, x0 = 0, z0 = 0, w = 0, h = 0;
  if (!botnav::Loaded()) return nullptr;
  if (of != gen || x0 != s.x0 || z0 != s.z0 || w != s.w || h != s.h) room.assign(cost.size(), 0), of = gen, x0 = s.x0, z0 = s.z0, w = s.w, h = s.h;
  for (size_t i = 0; i < cost.size(); ++i) {
    if (!cost[i] || room[i]) continue;
    if ((i & 1023) == 0 && generation.load() != gen) return nullptr;
    const float x = CellCenter(int(i % size_t(w)) + x0), z = CellCenter(int(i / size_t(w)) + z0);
    const auto on = [&](float dx, float dz) {
      const float p[3] = {x + dx, s.y[i], z + dz};
      return botnav::OnMesh(p, 0.1f);
    };
    room[i] = !on(0, 0) ? 3 : on(1.1f, 0) && on(-1.1f, 0) && on(0, 1.1f) && on(0, -1.1f) ? 1 : 2;
  }
  return &room;
}

void TankFields(const Snapshot& s, Fields& out, int gen) {
  const int w = s.w, h = s.h;
  const size_t n = size_t(w) * size_t(h);
  std::vector<uint8_t> cost(n, 0);  // quarters; 0: no ground for a tank
  for (int z = 1; z + 1 < h; ++z)
    for (int x = 1; x + 1 < w; ++x) {
      const size_t i = size_t(z) * size_t(w) + size_t(x);
      if (s.kind[i] != 1 || s.y[i] < s.water - 0.6f) continue;
      int shut = 0;
      for (int d = 0; d < 8; ++d) {
        const size_t m = size_t(z + kDz[d]) * size_t(w) + size_t(x + kDx[d]);
        if (s.kind[m] != 1 || !(s.open[i] & (1 << d)) || std::fabs(s.y[m] - s.y[i]) > (d < 4 ? 1.3f : 1.8f)) ++shut;
      }
      if (shut > 4) continue;
      cost[i] = uint8_t(4 + shut * 8 + (s.y[i] < s.water - 0.1f ? 12 : 0));
    }
  if (const std::vector<uint8_t>* room = TankRoom(s, cost, gen))
    for (size_t i = 0; i < n; ++i)
      if (cost[i] && (*room)[i] > 1) cost[i] = uint8_t(std::min(200, (*room)[i] == 3 ? 140 : cost[i] + 24));
  for (const auto& c : s.driven) {
    const int x = c.first - s.x0, z = c.second - s.z0;
    if (x < 0 || z < 0 || x >= w || z >= h) continue;
    const size_t i = size_t(z) * size_t(w) + size_t(x);
    if (s.kind[i] == 1 && s.y[i] >= s.water - 0.6f) cost[i] = cost[i] ? uint8_t(std::max(3, std::min<int>(cost[i], 28))) - (cost[i] <= 4 ? 1 : 0) : 6;
  }
  for (const auto& p : s.held)
    for (int dz = -2; dz <= 2; ++dz)
      for (int dx = -2; dx <= 2; ++dx) {
        const int x = CellOf(p[0]) - s.x0 + dx, z = CellOf(p[1]) - s.z0 + dz;
        if (dx * dx + dz * dz > 5 || x < 0 || z < 0 || x >= w || z >= h) continue;
        if (uint8_t& c = cost[size_t(z) * size_t(w) + size_t(x)]) c = 200;
      }
  out.tank_cost = cost;
  for (const auto& f : s.flags) {
    std::vector<float> dist(n, kTankFar);
    using Item = std::pair<float, uint32_t>;
    std::priority_queue<Item, std::vector<Item>, std::greater<Item>> open;
    for (const float r : {10.0f, 25.0f}) {
      const int cr = int(std::ceil(r / kCell)), fx = CellOf(f[0]) - s.x0, fz = CellOf(f[2]) - s.z0;
      for (int dz = -cr; dz <= cr; ++dz)
        for (int dx = -cr; dx <= cr; ++dx) {
          const int x = fx + dx, z = fz + dz;
          if (x < 0 || z < 0 || x >= w || z >= h || float(dx * dx + dz * dz) * kCell * kCell > r * r) continue;
          const uint32_t i = uint32_t(z) * uint32_t(w) + uint32_t(x);
          if (cost[i]) dist[i] = 0, open.push({0.0f, i});
        }
      if (!open.empty()) break;
    }
    while (!open.empty()) {
      if (generation.load() != gen) return;
      const auto [d0, i] = open.top();
      open.pop();
      if (d0 > dist[i]) continue;
      const int x = int(i % uint32_t(w)), z = int(i / uint32_t(w));
      for (int d = 0; d < 8; ++d) {
        const int mx = x + kDx[d], mz = z + kDz[d];
        if (mx < 0 || mz < 0 || mx >= w || mz >= h) continue;
        const uint32_t m = uint32_t(mz) * uint32_t(w) + uint32_t(mx);
        if (!cost[m] || std::fabs(s.y[m] - s.y[i]) > 2.0f) continue;
        const float c = d0 + StepLen(d) * 0.125f * float(cost[m] + cost[i]);
        if (c < dist[m]) dist[m] = c, open.push({c, m});
      }
    }
    std::vector<uint16_t> kept(n);
    for (size_t i = 0; i < n; ++i) kept[i] = uint16_t(std::min(dist[i] * 4.0f, 65535.0f));
    out.tank.push_back(std::move(kept));
  }
}

// A point about 18 m along a tank's way from `pos` to the flag; false: no way known. `length` is what is left of it.
bool TankWay(int flag, const float pos[3], float out[3], float* length) {
  std::shared_ptr<const Fields> f;
  {
    std::lock_guard lock(mutex);
    f = ready;
  }
  if (!f || flag < 0 || size_t(flag) >= f->tank.size()) return false;
  const std::vector<uint16_t>& dist = f->tank[size_t(flag)];
  const auto at = [&](int x, int z) -> int64_t {
    x -= f->x0, z -= f->z0;
    return x < 0 || z < 0 || x >= f->w || z >= f->h ? -1 : int64_t(z) * f->w + x;
  };
  // From its cell, or the nearest one with a way within 16 m.
  int cx = CellOf(pos[0]), cz = CellOf(pos[2]);
  int64_t cur = at(cx, cz);
  if (cur < 0 || dist[size_t(cur)] == 65535) {
    int best = INT32_MAX, bx = 0, bz = 0;
    for (int dz = -8; dz <= 8; ++dz)
      for (int dx = -8; dx <= 8; ++dx) {
        const int64_t m = at(cx + dx, cz + dz);
        if (m >= 0 && dist[size_t(m)] != 65535 && dx * dx + dz * dz < best) best = dx * dx + dz * dz, bx = cx + dx, bz = cz + dz;
      }
    if (best == INT32_MAX) return false;
    cx = bx, cz = bz, cur = at(cx, cz);
    if (best > 9) {  // back onto it first
      out[0] = CellCenter(cx), out[1] = f->y[size_t(cur)], out[2] = CellCenter(cz);
      if (length) *length = float(dist[size_t(cur)]) * 0.25f;
      return true;
    }
  }
  if (length) *length = float(dist[size_t(cur)]) * 0.25f;
  // The furthest of the next nine cells with cheap ground on the straight line to it: no corner is cut across what the way goes round.
  int px = cx, pz = cz;
  int64_t point = cur;
  const auto open = [&](int x, int z) {
    const float tx = CellCenter(x) - pos[0], tz = CellCenter(z) - pos[2], len = std::hypot(tx, tz);
    for (float d = 2.0f; d < len; d += 1.0f) {
      const int64_t m = at(CellOf(pos[0] + tx * d / len), CellOf(pos[2] + tz * d / len));
      if (m < 0 || !f->tank_cost[size_t(m)] || f->tank_cost[size_t(m)] > 27) return false;
    }
    return true;
  };
  for (int step = 0; step < 9 && dist[size_t(cur)]; ++step) {
    int64_t next = -1;
    uint16_t best = dist[size_t(cur)];
    int nx = cx, nz = cz;
    for (int d = 0; d < 8; ++d) {
      const int64_t m = at(cx + kDx[d], cz + kDz[d]);
      if (m < 0 || dist[size_t(m)] >= best) continue;
      best = dist[size_t(m)], next = m, nx = cx + kDx[d], nz = cz + kDz[d];
    }
    if (next < 0) break;
    cur = next, cx = nx, cz = nz;
    if (step < 3 || open(cx, cz)) px = cx, pz = cz, point = cur;
  }
  out[0] = CellCenter(px), out[1] = f->y[size_t(point)], out[2] = CellCenter(pz);
  return true;
}
