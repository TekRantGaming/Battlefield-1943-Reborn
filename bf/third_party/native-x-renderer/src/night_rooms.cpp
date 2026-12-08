// NativeXRenderer - the night rooms (D222; night_rooms.h): TekRantGaming and contributors' code, under this project's
// LICENSE (MIT, Copyright (c) 2026 Gustavo Garcia). Moved here from sky.cpp unchanged (layout plan step 7), called
// at its old place in Sky::Fog through WeatherSphere's extension points (Fill's kFogPass; WantsPass: the fog pass
// drawn for the rooms alone). The shaders get the same constants as before.

#include "night_rooms.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>

#include <rex/logging.h>

#include <native_x_renderer/native_x_renderer.h>  // NightRoom
#include "sky.h"
#include "sky_block.h"
#include "weathersphere/extension.h"

namespace native_x_renderer {

// D222: the rooms the fog pass lights at most (kCommon's rooms[192]: six vec4 each).
constexpr uint32_t kMaxRooms = 32;
constexpr uint32_t kRoomRows = 6;
static_assert(kMaxRooms * kRoomRows == 192, "kCommon's rooms[] holds six vec4 a room");
static_assert(offsetof(::WsSkyConstants, rooms) == 3936 && offsetof(::WsSkyConstants, room_info) == 7008 &&
                  offsetof(::WsSkyConstants, room_depth) == 7024,
              "the rooms' fields at their places in the sky block's ext_2 slot");

// D222: the nearest rooms in view into the fog pass's constants: each its world to its space, its half size and lift
// (1 + (lift - 1) times the amount), and the part of the view (0 to 1) its box can show in. A box that reaches behind
// the eye covers the whole view. Returns how many.
static uint32_t PackRooms(const Sky::Inputs& in, SkyConstantBlock& k) {
  if (!in.rooms || !in.room_count || in.room_amount <= 0.001f || !in.width || !in.height ||
      std::abs(in.to_ndc[0]) < 1e-6f || std::abs(in.to_ndc[1]) < 1e-6f)
    return 0;
  struct Near {
    float d2;
    uint32_t i;
    float rect[4];
  };
  std::vector<Near> near;
  near.reserve(in.room_count);
  constexpr float kReach = 250.0f;  // metres: farther rooms are a few pixels, and their light is not missed
  for (uint32_t i = 0; i < in.room_count; ++i) {
    const NightRoom& r = in.rooms[i];
    const float dx = r.centre[0] - in.eye[0], dy = r.centre[1] - in.eye[1], dz = r.centre[2] - in.eye[2];
    const float d2 = dx * dx + dy * dy + dz * dz;
    if (d2 > kReach * kReach) continue;
    // Its eight corners (a little outside its faces, where its light can still be) on the view. The room's own space
    // to the world: the rows of to_local are a rotation's (its columns the world's axes in the room's space).
    float rect[4] = {1e9f, 1e9f, -1e9f, -1e9f};
    bool behind = false;
    for (int c = 0; c < 8 && !behind; ++c) {
      const float l[3] = {(c & 1 ? 1.0f : -1.0f) * (r.half[0] + 0.3f), (c & 2 ? 1.0f : -1.0f) * (r.half[1] + 0.3f),
                          (c & 4 ? 1.0f : -1.0f) * (r.half[2] + 0.3f)};
      float d[3];
      for (int a = 0; a < 3; ++a) d[a] = r.centre[a] + r.to_local[0][a] * l[0] + r.to_local[1][a] * l[1] + r.to_local[2][a] * l[2] - in.eye[a];
      float clip[3];
      for (int row = 0; row < 3; ++row) clip[row] = in.forward[row][0] * d[0] + in.forward[row][1] * d[1] + in.forward[row][2] * d[2];
      if (clip[2] < 0.05f) {
        behind = true;
        break;
      }
      const float u = (clip[0] / clip[2] - in.to_ndc[2]) / in.to_ndc[0], v = (clip[1] / clip[2] - in.to_ndc[3]) / in.to_ndc[1];
      rect[0] = std::min(rect[0], u), rect[1] = std::min(rect[1], v), rect[2] = std::max(rect[2], u), rect[3] = std::max(rect[3], v);
    }
    if (behind) rect[0] = rect[1] = -1.0f, rect[2] = rect[3] = 2.0f;
    if (rect[2] < 0.0f || rect[3] < 0.0f || rect[0] > 1.0f || rect[1] > 1.0f) continue;  // out of view
    near.push_back({d2, i, {rect[0], rect[1], rect[2], rect[3]}});
  }
  if (near.size() > kMaxRooms) {
    std::partial_sort(near.begin(), near.begin() + kMaxRooms, near.end(), [](const Near& a, const Near& b) { return a.d2 < b.d2; });
    near.resize(kMaxRooms);
  }
  uint32_t n = 0;
  for (const Near& e : near) {
    const NightRoom& r = in.rooms[e.i];
    float (*out)[4] = k.rooms + n * kRoomRows;
    for (int a = 0; a < 3; ++a) std::memcpy(out[a], r.to_local[a], sizeof(float) * 4);
    out[3][0] = r.half[0], out[3][1] = r.half[1], out[3][2] = r.half[2];
    out[3][3] = 1.0f + (std::max(r.lift, 1.0f) - 1.0f) * in.room_amount;
    std::memcpy(out[4], e.rect, sizeof(e.rect));
    out[5][0] = r.slope[0], out[5][1] = r.slope[1], out[5][2] = out[5][3] = 0.0f;
    ++n;
  }
  return n;
}

namespace {

class NightRoomsLit final : public ws::Extension {
 public:
  const char* Name() const override { return "night rooms"; }
  const char* Credit() const override { return "TekRantGaming and contributors (LICENSE, MIT)"; }
  uint32_t Slots() const override { return 1u << 1; }  // ext_2
  void Fill(ws::FillPoint point, const ws::FillContext& ctx, void* block, size_t size) override {
    if (point != ws::FillPoint::kFogPass || size != sizeof(SkyConstantBlock) || !ctx.frame) return;
    SkyConstantBlock& k = *static_cast<SkyConstantBlock*>(block);
    const Sky::Inputs& in = *static_cast<const Sky::Inputs*>(ctx.frame);
    k.room_info[0] = float(PackRooms(in, k));  // D222
    k.room_info[1] = in.room_debug ? 1.0f : 0.0f;
    k.room_info[2] = Sky::FogWanted(in) ? 0.0f : 1.0f;  // drawn for the rooms alone
    for (int i = 0; i < 3; ++i) k.room_depth[i] = in.room_depth[i];
    {
      static uint64_t said_at = 0;
      if (ctx.pass >= said_at + 3600) {
        said_at = ctx.pass;
        REXLOG_INFO("[native_x_renderer] night rooms (D222): {} of {} lit in view, amount {:.2f}", int(k.room_info[0]),
                    in.room_count, in.room_amount);
      }
    }
  }
  // The fog pass drawn for the rooms when there is no fog, weather or rain.
  bool WantsPass(ws::Pass pass, const void* block, size_t size) const override {
    return pass == ws::Pass::kFog && size == sizeof(SkyConstantBlock) &&
           !(static_cast<const SkyConstantBlock*>(block)->room_info[0] < 0.5f);
  }
};

}  // namespace

ws::Extension* NightRoomsExtension() {
  static NightRoomsLit rooms;
  return &rooms;
}

}  // namespace native_x_renderer
