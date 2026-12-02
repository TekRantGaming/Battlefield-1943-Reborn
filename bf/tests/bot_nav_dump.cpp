// A level's navigation mesh as text, for its picture (developers; tools: scratchpad navpic.py): one line a polygon,
// "area n x y z x y z ...". Usage: bot_nav_dump <file.nav> > polys.txt
// Or a route over it: bot_nav_dump <file.nav> <x> <y> <z> <to x> <to y> <to z> (its points, fence crossings marked).
#include "bot_nav.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  std::string why;
  if (!bf1943::botnav::Load(argv[1], &why)) {
    std::fprintf(stderr, "not loaded: %s\n", why.c_str());
    return 1;
  }
  std::fprintf(stderr, "%s\n", bf1943::botnav::Describe().c_str());
  if (argc >= 8) {
    const float a[3] = {float(std::atof(argv[2])), float(std::atof(argv[3])), float(std::atof(argv[4]))};
    const float b[3] = {float(std::atof(argv[5])), float(std::atof(argv[6])), float(std::atof(argv[7]))};
    std::vector<bf1943::botnav::PathPoint> p;
    bool complete = false;
    const auto t0 = std::chrono::steady_clock::now();
    bool on = false;
    for (int r = 0; r < 20; ++r) on = bf1943::botnav::FindPath(a, b, [](const float*, const float*) { return 1.0f; }, &p, &complete);
    std::printf("%.3f ms a route (20 runs)\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 20);
    std::printf("start on the mesh %d, complete %d, %zu points\n", int(on), int(complete), p.size());
    for (const auto& q : p) std::printf("%.2f %.2f %.2f%s\n", double(q.p[0]), double(q.p[1]), double(q.p[2]), q.fence ? " fence" : "");
    return 0;
  }
  bf1943::botnav::ForEachPoly([](uint8_t area, int n, const float* v) {
    std::printf("%d %d", int(area), n);
    for (int k = 0; k < n * 3; ++k) std::printf(" %.2f", double(v[k]));
    std::printf("\n");
  });
  return 0;
}
