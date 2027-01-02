// The ways for tanks (docs/r2d/bots.md). A part of Reborn's bots.cpp, inside its namespace field, before Build.
//
// A tank drove straight for its flag, round what its rays met 10 m ahead, and rays do not meet water: on Wake Island every
// match lost two to four tanks in the lagoon. The thread that works out the soldiers' ways to the flags works out the tanks'
// too, over the same cells: dry ground, level enough and with room to both sides; where players drove is the best ground.
constexpr float kTankFar = 60000.0f;

// Where tanks were held (something the cells do not know): dear ground for all of them until the level ends. The server's thread.
// In Rush a place that holds a tank for the second time is gone round in a wider arc, 8 m from it: what stands there is larger than
// the spot that the first one hung at (a hut and its fence, a jetty's end).
std::vector<std::array<float, 3>> tank_held;
bool tank_held_new = false;

void TankHeld(const float at[3], float yaw) {
  std::array<float, 3> p = {at[0] - std::sin(yaw) * 3.0f, at[2] + std::cos(yaw) * 3.0f, 4.0f};
  if (fresh::rushing::On())
    for (const auto& h : tank_held)
      if (std::hypot(h[0] - p[0], h[1] - p[1]) < 12.0f) p[2] = 8.0f;
  for (auto& h : tank_held)
    if (std::hypot(h[0] - p[0], h[1] - p[1]) < 2.0f) {
      if (h[2] < p[2]) h[2] = p[2], tank_held_new = true;
      return;
    }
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

// The Isle of Arran is all hills, and its roads are known. Tanks went straight for their flag there, up slopes of 27 to 32 degrees, and
// stuck on them. So on that map alone ground is dearer from 18 degrees on and nearly closed from 28 on, and a road costs half of
// level ground: that is how people drive. (Its paths are for men on foot.)
const std::vector<std::array<float, 5>>& ArranRoads() {  // from x, z to x, z, half its width
  static const std::vector<std::array<float, 5>> roads = [] {
    std::vector<std::array<float, 5>> o;
    std::istringstream text(
#include <bf/reborn/game/arran/19-roads.inc>
    );
    for (std::string line; std::getline(text, line);) {
      std::istringstream l(line);
      std::string word, kind;
      float wide = 0, x = 0, z = 0, px = 0, pz = 0;
      if (!(l >> word >> kind >> wide) || word != "road" || kind == "path") continue;
      for (bool first = true; l >> x >> z; first = false, px = x, pz = z)
        if (!first) o.push_back({px, pz, x, z, wide / 2});
    }
    return o;
  }();
  return roads;
}

void Hills(const Snapshot& s, std::vector<uint8_t>& cost, const std::vector<uint8_t>* room) {
  const auto cell = [&](int x, int z) { return size_t(z) * size_t(s.w) + size_t(x); };
  // How much the ground rises a metre in one direction, over the four cells round this one.
  const auto rise = [&](int x, int z, int dx, int dz) {
    int a = 0, b = 0;
    for (const int k : {1, 2}) {
      const int mx = x - dx * k, mz = z - dz * k, nx = x + dx * k, nz = z + dz * k;
      if (a == k - 1 && mx >= 0 && mz >= 0 && mx < s.w && mz < s.h && s.kind[cell(mx, mz)] == 1) a = k;
      if (b == k - 1 && nx >= 0 && nz >= 0 && nx < s.w && nz < s.h && s.kind[cell(nx, nz)] == 1) b = k;
    }
    return a + b ? (s.y[cell(x + dx * b, z + dz * b)] - s.y[cell(x - dx * a, z - dz * a)]) / (kCell * float(a + b)) : 0.0f;
  };
  for (int z = 0; z < s.h; ++z)
    for (int x = 0; x < s.w; ++x) {
      uint8_t& c = cost[cell(x, z)];
      if (!c) continue;
      const float steep = std::hypot(rise(x, z, 1, 0), rise(x, z, 0, 1));
      if (steep > 0.53f) c = std::max<uint8_t>(c, 120);
      else if (steep > 0.325f) c = uint8_t(std::min(120, c + int((steep - 0.325f) * 120.0f)));
    }
  for (const auto& r : ArranRoads()) {
    const float dx = r[2] - r[0], dz = r[3] - r[1], square = std::max(0.01f, dx * dx + dz * dz), wide = r[4] + 0.4f;
    for (int z = std::max(0, CellOf(std::min(r[1], r[3]) - wide) - s.z0); z <= std::min(s.h - 1, CellOf(std::max(r[1], r[3]) + wide) - s.z0); ++z)
      for (int x = std::max(0, CellOf(std::min(r[0], r[2]) - wide) - s.x0); x <= std::min(s.w - 1, CellOf(std::max(r[0], r[2]) + wide) - s.x0); ++x) {
        const float px = CellCenter(x + s.x0) - r[0], pz = CellCenter(z + s.z0) - r[1], along = std::clamp((px * dx + pz * dz) / square, 0.0f, 1.0f);
        const size_t i = cell(x, z);
        if (std::hypot(px - dx * along, pz - dz * along) > wide || s.kind[i] != 1 || s.y[i] < s.water - 0.6f) continue;
        // (What stands on it stays dear. Where walls or a drop close it on both sides, a gate or a bridge, it is open all the same.)
        if (const int free = room ? (*room)[i] : 1; free == 1 || (free == 0 && !cost[i])) cost[i] = 2;
      }
  }
}

// Japan's camp in the glen has its planes on a floor below the road. A tank that took the bend above them too wide slid down onto that
// floor and drove on along it (2 of 10 drives), and one of them hit the plane that stood there. So the ground 9 m to both sides of each
// plane's run, from 12 m behind it to 160 m ahead, is closed for the bots' tanks. Players drive where they like.
const std::vector<std::array<float, 4>>& ArranRuns() {  // from x, z to x, z
  static const std::vector<std::array<float, 4>> runs = [] {
    std::vector<std::array<float, 4>> o;
    std::istringstream text(
#include <bf/reborn/game/arran/conquest.inc>
    );
    bool camp = false;
    for (std::string line; std::getline(text, line);) {
      std::istringstream l(line);
      std::string word, side, kind;
      float x = 0, z = 0, heading = 0;
      if (!(l >> word)) continue;
      if (word == "flag") camp = false;
      if (word == "home") camp = (l >> side >> kind) && kind == "land";
      if (word != "plane" || !camp || !(l >> x >> z >> heading)) continue;
      const float east = std::sin(heading * 0.0174533f), south = std::cos(heading * 0.0174533f);
      o.push_back({x - east * 12.0f, z - south * 12.0f, x + east * 160.0f, z + south * 160.0f});
    }
    return o;
  }();
  return runs;
}

void Runs(const Snapshot& s, std::vector<uint8_t>& cost) {
  constexpr float kWide = 9.0f;
  for (const auto& r : ArranRuns()) {
    const float dx = r[2] - r[0], dz = r[3] - r[1], square = std::max(0.01f, dx * dx + dz * dz);
    for (int z = std::max(0, CellOf(std::min(r[1], r[3]) - kWide) - s.z0); z <= std::min(s.h - 1, CellOf(std::max(r[1], r[3]) + kWide) - s.z0); ++z)
      for (int x = std::max(0, CellOf(std::min(r[0], r[2]) - kWide) - s.x0); x <= std::min(s.w - 1, CellOf(std::max(r[0], r[2]) + kWide) - s.x0); ++x) {
        const float px = CellCenter(x + s.x0) - r[0], pz = CellCenter(z + s.z0) - r[1], along = std::clamp((px * dx + pz * dz) / square, 0.0f, 1.0f);
        uint8_t& c = cost[size_t(z) * size_t(s.w) + size_t(x)];
        if (c && std::hypot(px - dx * along, pz - dz * along) <= kWide) c = 200;
      }
  }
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
  const std::vector<uint8_t>* const room = TankRoom(s, cost, gen);
  if (room)
    for (size_t i = 0; i < n; ++i)
      if (cost[i] && (*room)[i] > 1) cost[i] = uint8_t(std::min(200, (*room)[i] == 3 ? 140 : cost[i] + 24));
  const bool arran = MapFileName(out.map) == "Isle_of_Arran";
  if (arran) Hills(s, cost, room);
  for (const auto& c : s.driven) {
    const int x = c.first - s.x0, z = c.second - s.z0;
    if (x < 0 || z < 0 || x >= w || z >= h) continue;
    const size_t i = size_t(z) * size_t(w) + size_t(x);
    if (s.kind[i] == 1 && s.y[i] >= s.water - 0.6f) cost[i] = cost[i] ? uint8_t(std::max(3, std::min<int>(cost[i], 28))) - (cost[i] <= 4 ? 1 : 0) : 6;
  }
  if (arran) Runs(s, cost);
  for (const auto& p : s.held) {
    const int r = int(p[2] / kCell);
    for (int dz = -r; dz <= r; ++dz)
      for (int dx = -r; dx <= r; ++dx) {
        const int x = CellOf(p[0]) - s.x0 + dx, z = CellOf(p[1]) - s.z0 + dz;
        if (dx * dx + dz * dz > r * r + 1 || x < 0 || z < 0 || x >= w || z >= h) continue;
        if (uint8_t& c = cost[size_t(z) * size_t(w) + size_t(x)]) c = 200;
      }
  }
  out.tank_cost = cost, out.places = s.flags;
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

// How much higher than itself a tank looks 10 m ahead in the direction `yaw`: on the Isle of Arran its eyes follow the ground that the
// walking map knows. (They looked level. From 11 degrees on the road itself was something in the way, and the tank turned off it.)
float TankRise(const float at[3], float yaw) {
  std::shared_ptr<const Fields> f;
  {
    std::lock_guard lock(mutex);
    f = ready;
  }
  if (!f || MapFileName(f->map) != "Isle_of_Arran") return 0.0f;
  const auto ground = [&](float d) {
    const int x = CellOf(at[0] - std::sin(yaw) * d) - f->x0, z = CellOf(at[2] + std::cos(yaw) * d) - f->z0;
    const size_t i = size_t(z) * size_t(f->w) + size_t(x);
    return x < 0 || z < 0 || x >= f->w || z >= f->h || f->kind[i] != 1 ? -1e6f : f->y[i];
  };
  const float here = ground(0);
  if (here < -1e5f) return 0.0f;
  float last = here, over = -1e6f;
  for (float d = 2.0f; d < 11.0f; d += 2.0f) {
    const float y = ground(d);
    if (std::fabs(y - last) > 1.3f) break;  // a wall, a house, a drop: for these it looks
    last = y, over = std::max(over, (y - here - 0.7f) * 10.0f / d);  // (and over a hump on the way there)
  }
  return std::max(last - here, over);
}

// The gate of the castle and the two bridges on the Isle of Arran are little wider than a tank, and the ways run over squares of 2 m: tanks
// came 2 to 5 m beside the middle, met the pier and closed the gate for everybody (of 61 that came to it 13 got through). There a tank keeps
// to the middle line, goes round nothing, and stops only behind the way through.
struct Lane {
  float x, z, ux, uz, half, before, behind;  // its middle, its direction, half its length, how far before it a tank takes its line and how far behind it it keeps it
};
const std::vector<Lane>& ArranLanes() {
  static const std::vector<Lane> lanes = [] {
    std::vector<Lane> o;
    std::istringstream text(
#include <bf/reborn/game/arran/3-castle.inc>
#include <bf/reborn/game/arran/4-plain.inc>
#include <bf/reborn/game/arran/5-rosa.inc>
    );
    for (std::string line; std::getline(text, line);) {
      std::istringstream l(line);
      std::string word, what;
      float x = 0, z = 0, turn = 0;
      if (!(l >> word >> what >> x >> z >> turn) || word != "put") continue;
      const float s = std::sin(turn * 0.0174533f), c = std::cos(turn * 0.0174533f);
      if (what == "gatehouse") o.push_back({x, z, s, c, 3.0f, 12.0f, 9.0f});
      if (what == "bridge_stone") o.push_back({x, z, c, -s, 16.6f, 14.0f, 5.0f});
      if (what == "com_bridge_t07") o.push_back({x, z, c, -s, 13.5f, 14.0f, 5.0f});
    }
    return o;
  }();
  return lanes;
}

bool Arran() {
  std::lock_guard lock(mutex);
  return ready && MapFileName(ready->map) == "Isle_of_Arran";
}

// Does the way of a tank at `at` to `to` lead through one of them? 0: no. 1: yes, and `point` is where it drives to, on the middle line.
// 2: it is at the mouth or in it. 3: it has come through and has the place behind it to clear.
int TankLane(const float at[3], const float to[3], float point[3]) {
  if (!Arran()) return 0;
  for (const Lane& l : ArranLanes()) {
    const float dx = at[0] - l.x, dz = at[2] - l.z, tx = to[0] - l.x, tz = to[2] - l.z;
    float s = dx * l.ux + dz * l.uz, t = tx * l.ux + tz * l.uz;
    const float side = dx * l.uz - dz * l.ux, end = tx * l.uz - tz * l.ux, way = t > s ? 1.0f : -1.0f;
    s *= way, t *= way;  // (it drives to where these grow)
    if (std::fabs(side) > (std::fabs(s) < l.half ? 3.5f : 9.0f) || s < -l.half - l.before || s > l.half + l.behind) continue;
    if (s < -l.half && (t < -l.half - 2.0f || std::fabs(end) > 4.0f + std::max(0.0f, t - l.half))) continue;  // it goes by
    // 7 m ahead. As long as it is beside the line and before the mouth: to the mouth.
    const float p = s < -l.half && std::fabs(side) > 1.0f ? std::clamp(-l.half - 1.0f, s + 1.5f, s + 7.0f) : s + 7.0f;
    point[0] = l.x + l.ux * p * way, point[1] = at[1], point[2] = l.z + l.uz * p * way;
    return s > l.half + 2.5f ? 3 : s > -l.half - 4.0f && std::fabs(side) < 4.0f ? 2 : 1;
  }
  return 0;
}

// Which of the ways leads to a place; -1: none does.
int PlaceOf(const float at[3]) {
  std::shared_ptr<const Fields> f;
  {
    std::lock_guard lock(mutex);
    f = ready;
  }
  for (size_t i = 0; f && i < f->places.size() && i < f->tank.size(); ++i)
    if (std::hypot(f->places[i][0] - at[0], f->places[i][2] - at[2]) < 1.0f) return int(i);
  return -1;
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
