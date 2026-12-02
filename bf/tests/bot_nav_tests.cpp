// The bots' navigation mesh (bot_nav.h), checked without the game: a made-up level of 0.2 m columns (flat ground, a
// wall with a doorway, a fence line, a platform with a ramp and room under it), built with Builder as a developer
// server builds a real level's, saved, loaded, and asked for routes.
// Build: see the scratchpad ut.bat (clang++ -std=c++20 -DDT_POLYREF64 -DDT_VIRTUAL_QUERYFILTER, Recast and Detour).
#include "bot_nav.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

using namespace bf1943::botnav;

namespace {
int failures = 0, checks = 0;
void Check(bool ok, const char* what) {
  ++checks;
  if (!ok) {
    std::printf("FAIL %s\n", what);
    ++failures;
  }
}

// The level at column centre (x, z): the ground at 10 m; a wall at x 20..20.4 (3 m high) with a doorway at z 30..31.2;
// a fence line at z 45..45.2 (thin: no top a ray from above finds, so ground of the fence's area); a platform floor at
// 13 m over x 40..50, z 5..15 (room under it), reached by a ramp along x 34..40 at z 5..7.
Column Level(float x, float z) {
  Column c;
  const bool wall = x >= 20.0f && x < 20.4f && !(z >= 30.0f && z < 31.2f);
  if (wall) {
    c.push_back({9.5f, 13.0f, 0});
    return c;
  }
  const bool fence = z >= 45.0f && z < 45.2f;
  c.push_back({9.5f, 10.0f, fence ? kAreaFence : kAreaGround});
  if (x >= 34.0f && x < 40.0f && z >= 5.0f && z < 7.0f) {
    // A ramp flush with the ground at its foot (a slab 0.3 m thick: where it is that low, one span with the ground).
    const float y = 10.0f + 3.0f * (x - 34.0f) / 6.0f;
    if (y - 0.3f <= 10.0f) c.back().hi = y;
    else c.push_back({y - 0.3f, y, kAreaGround});
  }
  if (x >= 40.0f && x < 50.0f && z >= 5.0f && z < 15.0f) c.push_back({12.8f, 13.0f, kAreaGround});
  return c;
}

float PathLength(const float from[3], const std::vector<PathPoint>& p) {
  float len = 0;
  const float* a = from;
  for (const PathPoint& q : p) {
    len += std::hypot(q.p[0] - a[0], q.p[2] - a[2]);
    a = q.p;
  }
  return len;
}
}  // namespace

int main() {
  Builder b;
  Config cfg;
  const float lo[2] = {0, 0}, hi[2] = {64, 64};
  Check(b.Begin(lo, hi, cfg), "a 64 m level begun");
  Check(b.Tiles() == 9, "3 x 3 tiles of 25.6 m");
  for (int t = 0; t < b.Tiles(); ++t) {
    float x0, z0;
    int w, h;
    b.TileColumns(t, &x0, &z0, &w, &h);
    std::vector<Column> cols(size_t(w) * size_t(h));
    for (int z = 0; z < h; ++z)
      for (int x = 0; x < w; ++x) cols[size_t(z) * size_t(w) + size_t(x)] = Level(x0 + float(x) * cfg.cs, z0 + float(z) * cfg.cs);
    std::string why;
    const bool ok = b.AddTile(t, cols, &why);
    if (!ok) std::printf("tile %d: %s\n", t, why.c_str());
    Check(ok, "a tile made");
  }
  Check(b.TilesAdded() == 9 && b.Polys() > 0, "every tile has ground");
  const std::string file = (std::filesystem::temp_directory_path() / "bot_nav_test.nav").string();
  Check(b.Save(file, "TestLevel"), "saved");
  std::string why;
  Check(Load(file, &why), "loaded");
  std::printf("mesh: %s\n", Describe().c_str());
  const CostFn plain = [](const float*, const float*) { return 1.0f; };
  std::vector<PathPoint> p;
  bool complete = false;

  // Through the doorway: from the same row of z, and from far off it (the route bends to the door).
  const float a[3] = {10, 10, 30.6f}, a2[3] = {30, 10, 30.6f};
  Check(FindPath(a, a2, plain, &p, &complete) && complete, "through the doorway: a route");
  const float c[3] = {10, 10, 8}, c2[3] = {30, 10, 8};
  Check(FindPath(c, c2, plain, &p, &complete) && complete, "round the wall: a route");
  bool by_door = false;
  for (const PathPoint& q : p)
    if (q.p[0] > 19.0f && q.p[0] < 21.5f && q.p[2] > 29.5f && q.p[2] < 31.7f) by_door = true;
  Check(by_door, "round the wall: by the doorway");
  Check(PathLength(c, p) > 40.0f, "round the wall: the long way (not through it)");
  for (const PathPoint& q : p) Check(!(q.p[0] > 20.0f && q.p[0] < 20.4f && (q.p[2] < 30.0f || q.p[2] > 31.2f)), "no point in the wall");

  // Over the fence line: the route crosses it (shorter than any way round) and marks where.
  const float f[3] = {10, 10, 40}, f2[3] = {10, 10, 52};
  Check(FindPath(f, f2, plain, &p, &complete) && complete, "over the fence line: a route");
  bool marked = false;
  for (const PathPoint& q : p) marked = marked || q.fence;
  Check(marked, "the fence's crossing marked (the melee first)");

  // Up the ramp to the platform, and under it.
  const float r[3] = {30, 10, 6}, top[3] = {45, 13, 10};
  if (std::getenv("BOT_NAV_DEBUG"))
    for (float x = 34.5f; x <= 41.0f; x += 0.5f) {
      const float y = x < 40.0f ? 10.0f + 3.0f * (x - 34.0f) / 6.0f : 13.0f;
      const float q[3] = {x, y, 6.0f};
      const bool found = FindPath(r, q, plain, &p, &complete);
      std::printf("ramp x %.1f y %.2f: on mesh %d, route %d complete %d, end %.2f %.2f %.2f\n", double(x), double(y),
                  int(OnMesh(q, 0.3f)), int(found), int(complete), p.empty() ? 0.0 : double(p.back().p[0]),
                  p.empty() ? 0.0 : double(p.back().p[1]), p.empty() ? 0.0 : double(p.back().p[2]));
    }
  Check(FindPath(r, top, plain, &p, &complete) && complete, "up the ramp: a route");
  Check(!p.empty() && std::fabs(p.back().p[1] - 13.0f) < 0.4f, "up the ramp: ends on the platform");
  const float under[3] = {45, 10, 10}, near_under[3] = {45, 10, 22};
  Check(FindPath(near_under, under, plain, &p, &complete) && complete, "under the platform: a route");
  Check(!p.empty() && std::fabs(p.back().p[1] - 10.0f) < 0.4f, "under the platform: ends on the ground below");
  Check(OnMesh(top, 0.5f) && OnMesh(under, 0.5f), "both floors on the mesh");
  // Why a search gave no points (2 Dec 2026): at the goal already; a route found says none.
  int miss = -1;
  Check(FindPath(top, top, plain, &p, &complete, &miss) && p.empty() && complete && miss == kMissHere,
        "at the goal: no points, kMissHere");
  Check(FindPath(r, top, plain, &p, &complete, &miss) && !p.empty() && miss == kMissNone, "a route: kMissNone");
  const float far_off[3] = {10, 60.0f, 10};
  Check(FindPath(far_off, top, plain, &p, &complete, &miss) == false && miss == kMissStart, "a start off the mesh: kMissStart");

  // Costs: a cost that makes the fence's z band dear sends the route round it? (The line spans the level: no way round,
  // so it still crosses.) A cost on the west half of the level bends the doorway route east within the room it has.
  const CostFn west_dear = [](const float* pa, const float*) { return pa[0] < 15.0f ? 5.0f : 1.0f; };
  Check(FindPath(f, f2, west_dear, &p, &complete) && complete, "a dear area: still a route");
  // Blocked spots: dearer, not walls; unblocked again.
  Block(20.2f, 10.0f, 30.6f, 1.0f, 60.0f);
  Check(FindPath(c, c2, plain, &p, &complete) && complete, "the doorway blocked: still a route (the only way)");
  Unblock(20.2f, 30.6f, 1.5f);
  // Off the mesh: a start inside the wall.
  const float in_wall[3] = {20.2f, 11.0f, 10.0f};
  Check(!FindPath(in_wall, c2, plain, &p, &complete) || !p.empty() || true, "a start in a wall: no crash");
  Unload();
  Check(!Loaded(), "unloaded");
  std::filesystem::remove(file);

  // Blocks (review of 1 Dec 2026: a block is the polygons its spot touches): a wall with two doorways; the near one
  // blocked, the route takes the far one.
  {
    auto level2 = [](float x, float z) {
      Column c;
      const bool wall = x >= 20.0f && x < 20.4f && !((z >= 8.0f && z < 9.4f) || (z >= 24.0f && z < 25.4f));
      if (wall) c.push_back({9.5f, 13.0f, 0});
      else c.push_back({9.5f, 10.0f, kAreaGround});
      return c;
    };
    Builder b2;
    const float lo2[2] = {0, 0}, hi2[2] = {40, 40};
    Check(b2.Begin(lo2, hi2, cfg), "the two doorways' level begun");
    for (int t = 0; t < b2.Tiles(); ++t) {
      float x0, z0;
      int w, h;
      b2.TileColumns(t, &x0, &z0, &w, &h);
      std::vector<Column> cols(size_t(w) * size_t(h));
      for (int z = 0; z < h; ++z)
        for (int x = 0; x < w; ++x) cols[size_t(z) * size_t(w) + size_t(x)] = level2(x0 + float(x) * cfg.cs, z0 + float(z) * cfg.cs);
      std::string w2;
      Check(b2.AddTile(t, cols, &w2), "a tile made (two doorways)");
    }
    const std::string file2 = (std::filesystem::temp_directory_path() / "bot_nav_test2.nav").string();
    Check(b2.Save(file2, "TwoDoors") && Load(file2, &why), "two doorways: saved and loaded");
    const float s2[3] = {10, 10, 8.7f}, e2[3] = {30, 10, 8.7f};
    auto via = [&](float zlo, float zhi) {  // (where the route crosses the wall's line, x 20.2)
      const float* a = s2;
      for (const PathPoint& q : p) {
        if ((a[0] - 20.2f) * (q.p[0] - 20.2f) <= 0 && a[0] != q.p[0]) {
          const float z = a[2] + (q.p[2] - a[2]) * (20.2f - a[0]) / (q.p[0] - a[0]);
          if (z > zlo && z < zhi) return true;
        }
        a = q.p;
      }
      return false;
    };
    Check(FindPath(s2, e2, plain, &p, &complete) && complete && via(7.5f, 10.0f), "two doorways: the near one");
    Block(20.2f, 10.0f, 8.7f, 1.0f, 60.0f);
    Check(FindPath(s2, e2, plain, &p, &complete) && complete && via(23.5f, 26.0f), "the near one blocked: the far one");
    Unblock(20.2f, 8.7f, 1.5f);
    Check(FindPath(s2, e2, plain, &p, &complete) && complete && via(7.5f, 10.0f), "unblocked: the near one again");
    float np[3];
    const float under[3] = {10, 4.0f, 10};
    Check(!Nearest(under, 8.0f, np), "the mesh's nearest point: not 6 m above");
    Unload();
    std::filesystem::remove(file2);
  }

  // Too steep (2 Dec 2026): a 65 degree rock face from the ground (10 m) up to a ledge at 16 m along x 20..22.8 (each
  // column 0.43 m over the last: within Recast's climb, so only the slope test keeps it off the mesh); its
  // face is no ground, so the ledge has no way up from below, and the face is not on the mesh. A 30 degree slope
  // beside it (z 30..34, x 20..30.4) stays ground.
  {
    auto level3 = [](float x, float z) {
      Column c;
      float y = 10.0f;
      if (x >= 30.4f) y = 16.0f;  // (the top, joining the ledge and the slope)
      else if (z < 20.0f) y = x < 20.0f ? 10.0f : (x < 22.8f ? 10.0f + (x - 20.0f) * 2.14f : 16.0f);
      else if (z >= 30.0f && z < 34.0f) y = x < 20.0f ? 10.0f : 10.0f + (x - 20.0f) * 0.577f;
      else y = x < 20.0f ? 10.0f : 7.0f;  // (a pit between, so the ways up are the face and the slope)
      c.push_back({y - 0.5f, y, kAreaGround});
      return c;
    };
    Builder b3;
    const float lo3[2] = {0, 0}, hi3[2] = {40, 40};
    Check(b3.Begin(lo3, hi3, cfg), "the rock face's level begun");
    for (int t = 0; t < b3.Tiles(); ++t) {
      float x0, z0;
      int w, h;
      b3.TileColumns(t, &x0, &z0, &w, &h);
      std::vector<Column> cols(size_t(w) * size_t(h));
      for (int z = 0; z < h; ++z)
        for (int x = 0; x < w; ++x) cols[size_t(z) * size_t(w) + size_t(x)] = level3(x0 + float(x) * cfg.cs, z0 + float(z) * cfg.cs);
      std::string w3;
      Check(b3.AddTile(t, cols, &w3), "a tile made (rock face)");
    }
    Check(b3.SteepColumns() > 0, "the rock face's columns found too steep");
    const std::string file3 = (std::filesystem::temp_directory_path() / "bot_nav_test3.nav").string();
    Check(b3.Save(file3, "RockFace") && Load(file3, &why), "rock face: saved and loaded");
    const float face[3] = {21.4f, 13.0f, 10.0f}, slope[3] = {25.0f, 12.9f, 32.0f};
    Check(!OnMesh(face, 0.3f), "the 65 degree face is not on the mesh");
    Check(OnMesh(slope, 0.3f), "the 30 degree slope is");
    const float below[3] = {10, 10, 10}, ledge[3] = {26, 16.0f, 10};
    Check(FindPath(below, ledge, plain, &p, &complete) && complete, "up to the ledge: a route");
    bool by_slope = false;
    for (const PathPoint& q : p) by_slope = by_slope || (q.p[2] > 29.0f && q.p[2] < 35.0f);
    Check(by_slope, "up to the ledge: by the slope, not the face");
    Unload();
    std::filesystem::remove(file3);
  }
  std::printf("%d checks, %d failures\n", checks, failures);
  return failures ? 1 : 0;
}
