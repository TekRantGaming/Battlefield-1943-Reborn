// capture_points.h's level tags (3 Dec 2026: the last level's flag in the next one's list).
//   clang++ -std=c++20 -I bf/src bf/tests/capture_tag_tests.cpp -o /tmp/ctt && /tmp/ctt
#include <cassert>
#include <cstdio>
#include "capture_points.h"
using namespace bf1943;
int main() {
  assert(PointLevelTag("CQ_MP_BASE_IWO_LIGHT") == "CQ_MP_BASE_IWO");
  assert(PointLevelTag("CQ_MP_BASE_WAKE_NORTH_BASE") == "CQ_MP_BASE_WAKE");
  assert(PointLevelTag("CQ_MP_BASE") == "" && PointLevelTag("") == "");
  // Iwo's four and Wake's leftover airfield: Iwo's tag; the carriers (fixed) do not vote.
  assert(LevelTagOfMost({{"CQ_MP_BASE_WAKE_AIRFIELD", true}, {"CQ_MP_BASE_IWO_LIGHT", true}, {"CQ_MP_BASE_IWO_HUT", true},
                         {"CQ_MP_BASE_IWO_MOUNTAIN", true}, {"CQ_MP_BASE_IWO_BUNKERS", true},
                         {"CQ_MP_BASE_ALLIED_CARRIER", false}, {"CQ_MP_BASE_AXIS_CARRIER", false}}) == "CQ_MP_BASE_IWO");
  assert(LevelTagOfMost({}) == "" && LevelTagOfMost({{"CQ_MP_BASE_AXIS_CARRIER", false}}) == "");
  std::puts("capture tag checks passed");
}
