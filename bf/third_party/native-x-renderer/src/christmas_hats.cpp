// NativeXRenderer - D421: Santa's hats on the soldiers' heads (docs/CHRISTMAS-EVENT.md piece 7).
//
// Each draw of a soldier's head (its colour texture, christmas_look.h kXmasHeadUS or kXmasHeadJP) and of a soldier's
// kit (helmet, pack and belts: kXmasKitUS; the Japanese scout's cap: kXmasKitJP) gives a spot: its own vertices, read
// from the game's memory (half floats) and put in the world by their bones as its vertex shader does (bone rows the
// constants c[17 + step * bone] and the two after, the step a whole number in c255, four bones a vertex blended by
// their weights), its top, and the band a little under it where a brim would go (its middle and width). Then, before
// the Christmas models' draw (christmas_models.h), a hat (bf/data/christmas/santa_hat.glb, tools/xmas_models.py) on
// each head: on its kit's top when that is just over the head (a helmet), else on the head (a cap, hair); sized to the
// band, upright, its front the way the face looks (of the head bone's two level axes, the one the head's vertices lean
// along: the face; the other, side to side, is even). Red for the Americans (Santa's), green for the Japanese (the
// elves'). Nothing of this runs while the event is off.
//
// D427 (TekRantGaming's playtest of 0.4.8.10-test1, 10 Dec 2026: "The hats on top of players' heads seem problematic.
// Disable them for now"): all of it behind one switch, native_x_renderer_christmas_hats, off by default. Off, no head or
// kit draw is read (draw.cpp XmasNote), no hat is placed and no head's camera is added to the models' draw.

#include "christmas_look.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/logging.h>

#include "DeviceContext.h"
#include "christmas_models.h"
#include "terrain.h"

REXCVAR_DEFINE_BOOL(native_x_renderer_christmas_hats, false, "NativeXRenderer",
                    "D421/D427: Santa hats on the soldiers while the Christmas event is on (off by default since the "
                    "10 Dec 2026 playtest)");

namespace native_x_renderer {

bool ChristmasHatsOn() { return REXCVAR_GET(native_x_renderer_christmas_hats); }

ChristmasModels& XmasModels();

namespace {

// How the hat sits (NXR_XMAS_HAT=<down>,<scale>,<front sign> for tests): its brim's bottom this far under the head's
// top (metres), its size times the head's own, and the front turned round (-1).
struct HatPlace {
  float down = 0.07f, scale = 1.0f, front_sign = 1.0f;
};

const HatPlace& Place() {
  static const HatPlace place = [] {
    HatPlace p;
    if (const char* v = std::getenv("NXR_XMAS_HAT"); v && *v) {
      std::sscanf(v, "%f,%f,%f", &p.down, &p.scale, &p.front_sign);
      REXLOG_INFO("[native_x_renderer] Christmas hats (D421): NXR_XMAS_HAT down {} scale {} front sign {}", p.down,
                  p.scale, p.front_sign);
    }
    return p;
  }();
  return place;
}

uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
float BeFloat(const uint8_t* p) {
  const uint32_t v = Be32(p);
  float f;
  std::memcpy(&f, &v, 4);
  return f;
}

float Half(const uint8_t* p) {
  const uint16_t h = uint16_t(p[0] << 8 | p[1]);
  const int exponent = (h >> 10) & 0x1F, mantissa = h & 0x3FF;
  const float sign = (h & 0x8000) ? -1.0f : 1.0f;
  if (exponent == 0) return sign * std::ldexp(float(mantissa), -24);
  if (exponent == 31) return sign * 65504.0f;
  return sign * std::ldexp(float(mantissa | 0x400), exponent - 25);
}

// What a head's or a kit's draw gave: where a hat would sit on it.
struct Spot {
  float top[3];        // the mesh's highest point
  float mid[2];        // the middle of its band under the top (x, z), where the brim goes
  float brim, wide;    // that band's height and how far it reaches from its middle
  float front[2];      // a head's: the way the face looks (x, z)
  uint32_t vertices;   // how many of its vertices were read
  uint8_t kind;        // christmas_look.h: a head's kind or a kit's
};

// Whether two spots are the same head's (or kit's): a mesh drawn in parts, or twice.
bool Same(const Spot& a, const Spot& b) {
  return std::hypot(a.top[0] - b.top[0], a.top[2] - b.top[2]) < 0.15f && std::abs(a.top[1] - b.top[1]) < 0.3f;
}

// Into `into`, a spot unless it is one there already (then the one read from more vertices kept).
void Keep(std::vector<Spot>& into, const Spot& spot) {
  for (Spot& o : into)
    if (Same(o, spot)) {
      if (spot.vertices > o.vertices) o = spot;
      return;
    }
  into.push_back(spot);
}

struct Frame {
  uint64_t frame = ~0ull;
  std::vector<Spot> heads, kits;
  uint32_t draws = 0;
  uint32_t why[8] = {};  // (tests: where the draws without a spot stopped)
};

Frame g_now, g_ready;  // this frame's spots; the last whole frame's
const bool g_tell = std::getenv("NXR_XMAS_HAT_LOG") != nullptr;  // (tests: a line every 120 frames)

// The depth partitions the heads were drawn in (ChristmasHatCameras), by their viewport's depth range.
struct Camera {
  TerrainFrame::Partition part;
  uint8_t depth_func = 0;
  uint64_t frame = 0;
};
std::array<Camera, 4> g_cameras;
uint32_t g_camera_told = 0;
int g_hat_model = -2;  // (the hat's model, XmasModels().Find)
// Present Run (the game's docs/CHRISTMAS-PRESENTS.md): the soldiers' heads read for the carried presents' places, while
// the mode draws one (ChristmasWantHeads, each frame it has a carrier), though the hats stay off. Only the spots are
// read; no hat is placed and no camera added unless the hats' switch is on.
std::atomic<int64_t> g_heads_wanted_until{0};
int64_t NowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace

bool ChristmasHeadsWanted() { return ChristmasHatsOn() || NowMs() < g_heads_wanted_until.load(std::memory_order_relaxed); }
void ChristmasWantHeads() { g_heads_wanted_until.store(NowMs() + 1500, std::memory_order_relaxed); }

bool ChristmasHeadNear(const float at[3], float reach, float top[3], float front[2]) {
  // This frame's heads first (drawn already), then the last whole frame's; the nearest within `reach` (level), its
  // top within 3 m up or down.
  const Spot* best = nullptr;
  float best_d = reach;
  for (const Frame* f : {&g_now, &g_ready})
    for (const Spot& s : f->heads) {
      if (std::abs(s.top[1] - at[1]) > 3.0f) continue;
      const float d = std::hypot(s.top[0] - at[0], s.top[2] - at[2]);
      if (d < best_d) best_d = d, best = &s;
    }
  if (!best) return false;
  std::memcpy(top, best->top, sizeof(best->top));
  front[0] = best->front[0], front[1] = best->front[1];
  return true;
}

namespace {


// A head's draw's camera: its view-projection c12 to c15 (clip = row . (place, 1)) if it takes the head's top into
// the view (w over 5 cm, x and y within 1.5 w, z within its depth range), kept by its viewport's depth range.
void KeepCamera(const XmasHeadDraw& d, const float top[3], uint64_t frame) {
  if (!d.viewport || !d.scissor || !d.ndc_scale || !d.ndc_offset) return;
  const float* vp = d.constants + 12 * 4;
  float clip[4];
  for (int r = 0; r < 4; ++r)
    clip[r] = vp[r * 4] * top[0] + vp[r * 4 + 1] * top[1] + vp[r * 4 + 2] * top[2] + vp[r * 4 + 3];
  const bool ok = clip[3] > 0.05f && std::abs(clip[0]) < 1.5f * clip[3] && std::abs(clip[1]) < 1.5f * clip[3] &&
                  clip[2] > -0.05f * clip[3] && clip[2] < 1.05f * clip[3];
  if (g_tell && g_camera_told < 8) {
    ++g_camera_told;
    REXLOG_INFO(
        "[native_x_renderer] Christmas hats (D421): a head's camera c12 to c15: clip {:.2f} {:.2f} {:.3f} {:.2f}, "
        "depth range {:.4f} to {:.4f}: {}",
        clip[0], clip[1], clip[2], clip[3], d.viewport->MinDepth, d.viewport->MaxDepth, ok ? "kept" : "not the view");
  }
  if (!ok) return;
  Camera* slot = nullptr;
  for (Camera& c : g_cameras)
    if (c.frame && std::abs(c.part.viewport.MinDepth - d.viewport->MinDepth) < 1e-4f &&
        std::abs(c.part.viewport.MaxDepth - d.viewport->MaxDepth) < 1e-4f)
      slot = &c;
  if (!slot)
    for (Camera& c : g_cameras)
      if (!slot || c.frame < slot->frame) slot = &c;  // (a free one, else the oldest)
  std::memcpy(slot->part.wvp, vp, sizeof(slot->part.wvp));
  slot->part.viewport = *d.viewport;
  slot->part.scissor = *d.scissor;
  for (int i = 0; i < 3; ++i) slot->part.ndc_scale[i] = d.ndc_scale[i], slot->part.ndc_offset[i] = d.ndc_offset[i];
  slot->part.draws = 1;
  slot->depth_func = d.depth_func;
  slot->frame = frame;
}

}  // namespace

void ChristmasHatOnHead(const XmasHeadDraw& d, uint8_t kind, uint64_t frame) {
  Frame& now = g_now;
  if (now.frame != frame) {
    g_ready = std::move(now);
    now = Frame{};
    now.frame = frame;
  }
  ++now.draws;
  if (!d.constants || !d.vertices || d.stride < 12 || d.position < 0 || d.bone < 0 || d.vertex_count == 0)
    return void(++now.why[1]);
  // The bone step (registers a bone takes, 3): somewhere in c255, as the shader has it (the characters' shaders hold
  // 0, 1, 3, 1 / 255 there, 4BF28BAC2F1E7508 and its kin, or 1 / 255, 3, 0, 0, D0B98DFD00C25CEB and its; the guns'
  // its x): the first whole number from 2 to 8 there.
  const float* c = d.constants;
  const float* c255 = c + 255 * 4;
  float step = 0.0f;
  for (int k = 0; k < 4 && step == 0.0f; ++k)
    if (c255[k] > 1.5f && c255[k] < 8.5f && std::abs(c255[k] - std::round(c255[k])) < 1e-3f) step = std::round(c255[k]);
  if (step == 0.0f) return void(++now.why[2]);
  // The vertices the draw uses.
  uint32_t lo = 0, hi = d.vertex_count - 1;
  if (d.indices && d.index_count) {
    lo = UINT32_MAX, hi = 0;
    const uint32_t n = std::min<uint32_t>(d.index_count, 60000);
    for (uint32_t i = 0; i < n; ++i) {
      const uint32_t v = d.index_32 ? Be32(d.indices + size_t(i) * 4)
                                    : uint32_t(d.indices[size_t(i) * 2]) << 8 | d.indices[size_t(i) * 2 + 1];
      lo = std::min(lo, v), hi = std::max(hi, v);
    }
    if (lo > hi || hi >= d.vertex_count) return void(++now.why[3]);
  }
  const uint32_t every = std::max<uint32_t>(1, (hi - lo + 1) / 1000);  // (about a thousand of them: the top within a cm)
  // Each vertex in the world by its bones, blended by their weights as the shader does (the first bone the word's
  // last byte); the mesh's top, and the bone most of them are on (a head's: the head's).
  struct Seen {
    float p[3];
    uint8_t bone;
  };
  static std::vector<Seen> seen;
  seen.clear();
  uint32_t count[256] = {};
  float top[3] = {0.0f, -1e30f, 0.0f};
  for (uint32_t v = lo; v <= hi; v += every) {
    const uint8_t* at = d.vertices + size_t(v) * d.stride;
    const uint8_t* pos = at + d.position;
    const float x = d.position_half ? Half(pos) : BeFloat(pos), y = d.position_half ? Half(pos + 2) : BeFloat(pos + 4),
                z = d.position_half ? Half(pos + 4) : BeFloat(pos + 8);
    Seen s{};
    uint8_t bone = at[d.bone + 3];
    float most = -1.0f, sum = 0.0f;
    bool bad = false;
    for (int b = 0; b < (d.weight >= 0 ? 4 : 1); ++b) {
      const float w = d.weight >= 0 ? float(at[d.weight + 3 - b]) / 255.0f : 1.0f;
      if (w <= 0.0f) continue;
      const uint8_t index = at[d.bone + 3 - b];
      const int first = 17 + int(std::lround(step * float(index)));
      if (first + 2 >= 255) {
        bad = true;
        break;
      }
      const float* r = c + first * 4;
      for (int k = 0; k < 3; ++k) s.p[k] += w * (r[k * 4] * x + r[k * 4 + 1] * y + r[k * 4 + 2] * z + r[k * 4 + 3]);
      sum += w;
      if (w > most) most = w, bone = index;
    }
    if (bad || sum < 0.5f) continue;
    if (!std::isfinite(s.p[0]) || !std::isfinite(s.p[1]) || !std::isfinite(s.p[2])) continue;
    s.bone = bone;
    seen.push_back(s);
    ++count[bone];
    if (s.p[1] > top[1]) std::memcpy(top, s.p, sizeof(top));
  }
  if (seen.size() < 16) return void(++now.why[4]);
  Spot spot{};
  std::memcpy(spot.top, top, sizeof(top));
  spot.kind = kind;
  spot.vertices = uint32_t(seen.size());
  // The band a little under the top (the brim's place): its vertices near the top (within 0.25 m, not a kit's far
  // parts) round their middle; with too few there, the top itself and a head's width.
  const HatPlace& place = Place();
  spot.brim = top[1] - place.down;
  float n = 0.0f;
  spot.mid[0] = spot.mid[1] = 0.0f;
  auto in_band = [&](const Seen& s) {
    return s.p[1] > spot.brim - 0.03f && s.p[1] < spot.brim + 0.03f &&
           std::hypot(s.p[0] - top[0], s.p[2] - top[2]) < 0.25f;
  };
  for (const Seen& s : seen)
    if (in_band(s)) spot.mid[0] += s.p[0], spot.mid[1] += s.p[2], n += 1.0f;
  if (n >= 4.0f) {
    spot.mid[0] /= n, spot.mid[1] /= n;
    spot.wide = 0.0f;
    for (const Seen& s : seen)
      if (in_band(s)) spot.wide = std::max(spot.wide, std::hypot(s.p[0] - spot.mid[0], s.p[2] - spot.mid[1]));
  } else {
    ++now.why[5];
    spot.mid[0] = top[0], spot.mid[1] = top[2], spot.wide = 0.105f;
  }
  if (ChristmasHeadKind(kind)) {
    KeepCamera(d, top, frame);
    // The front: of the head bone's axes, the two nearest level; the one the head's vertices lean along.
    int head = 0;
    for (int b = 1; b < 256; ++b)
      if (count[b] > count[head]) head = b;
    const float* r = c + (17 + int(std::lround(step * float(head)))) * 4;
    const float origin[3] = {r[3], r[7], r[11]};
    int axes[3] = {0, 1, 2};
    std::sort(axes, axes + 3, [&](int a, int b) { return std::abs(r[4 + a]) < std::abs(r[4 + b]); });
    float best = 0.0f;
    spot.front[0] = 0.0f, spot.front[1] = 1.0f;
    for (int k = 0; k < 2; ++k) {
      float ax = r[axes[k]], az = r[8 + axes[k]];
      const float len = std::hypot(ax, az);
      if (len < 0.3f) continue;
      ax /= len, az /= len;
      float lean = 0.0f, m = 0.0f;
      for (const Seen& s : seen)
        if (s.bone == head) lean += (s.p[0] - origin[0]) * ax + (s.p[2] - origin[2]) * az, m += 1.0f;
      lean /= std::max(m, 1.0f);
      if (std::abs(lean) > std::abs(best)) best = lean, spot.front[0] = ax, spot.front[1] = az;
    }
    const float sign = (best < 0.0f ? -1.0f : 1.0f) * place.front_sign;
    spot.front[0] *= sign, spot.front[1] *= sign;
    Keep(now.heads, spot);
  } else {
    Keep(now.kits, spot);
  }
}

void ChristmasHatsAdd(uint64_t frame) {
  if (!ChristmasHatsOn()) return;  // D427
  // This frame's spots (the heads drawn before the models' draw), and the last whole frame's for the heads not drawn
  // yet.
  static Frame f;
  f = Frame{};
  if (g_now.frame == frame) f = g_now;
  if (g_ready.frame + 2 >= frame) {
    auto add_new = [](std::vector<Spot>& into, const std::vector<Spot>& from) {  // (a head drawn now keeps its own)
      const size_t drawn = into.size();
      for (const Spot& s : from)
        if (std::none_of(into.begin(), into.begin() + drawn, [&](const Spot& o) { return Same(o, s); }))
          into.push_back(s);
    };
    add_new(f.heads, g_ready.heads);
    add_new(f.kits, g_ready.kits);
  }
  if (f.heads.empty()) return;
  int& hat = g_hat_model;
  if (hat == -2) hat = XmasModels().Find("santa_hat.glb");
  if (hat < 0 || !XmasModels().Ready(hat)) return;
  const HatPlace& place = Place();
  static const float kElfGreen[3] = {0.07f, 0.30f, 0.10f};
  uint32_t on_helmets = 0, placed = 0;
  for (const Spot& head : f.heads) {
    if (placed >= 64) break;
    // A kit (a helmet's, a cap's) over this head: the hat on it instead (its top above the head's, within a hand).
    const Spot* on = &head;
    for (const Spot& kit : f.kits)
      if (std::hypot(kit.top[0] - head.mid[0], kit.top[2] - head.mid[1]) < 0.2f && kit.top[1] > head.top[1] + 0.005f &&
          kit.top[1] < head.top[1] + 0.25f && (on == &head || kit.top[1] > on->top[1]))
        on = &kit;
    on_helmets += on != &head;
    const float scale = std::clamp(on->wide / 0.105f, 0.85f, 1.7f) * place.scale;
    const float side[2] = {head.front[1], -head.front[0]};  // (side = up x front: the model's x, y, z)
    const float rows[12] = {side[0] * scale, 0.0f, head.front[0] * scale, on->mid[0],
                            0.0f,            scale, 0.0f,                 on->brim,
                            side[1] * scale, 0.0f, head.front[1] * scale, on->mid[1]};
    if (head.kind == kXmasHeadJP)
      XmasModels().Add(hat, rows, kElfGreen, kTintRedTo);
    else
      XmasModels().Add(hat, rows);
    ++placed;
  }
  static uint64_t told = 0;
  static int said = 0;
  if (said < 3 || (g_tell && frame >= told + 120)) {
    ++said, told = frame;
    if (g_tell)  // (tests: the first heads' spots)
      for (size_t i = 0; i < f.heads.size() && i < 4; ++i)
        REXLOG_INFO(
            "[native_x_renderer] Christmas hats (D421): head {} kind {} top ({:.2f}, {:.2f}, {:.2f}) brim {:.2f} "
            "wide {:.3f} from {} vertices",
            i, int(f.heads[i].kind), f.heads[i].top[0], f.heads[i].top[1], f.heads[i].top[2], f.heads[i].brim,
            f.heads[i].wide, f.heads[i].vertices);
    REXLOG_INFO("[native_x_renderer] Christmas hats (D421): frame {} (this {} frame's spots): {} hats ({} on a helmet or "
                "cap); {} head and kit draws, {} heads, {} kits; stopped at {} {} {} {} {} {} {}", frame,
                g_now.frame == frame ? "and the last" : "the last", placed, on_helmets, f.draws, f.heads.size(), f.kits.size(),
                f.why[0], f.why[1], f.why[2], f.why[3], f.why[4], f.why[5], f.why[6]);
  }
}

void ChristmasHatCameras(TerrainFrame* t, uint64_t now) {
  if (!ChristmasHatsOn()) return;  // D427
  if (g_now.heads.empty() && g_ready.heads.empty()) return;
  for (const Camera& c : g_cameras) {
    if (!c.frame || c.frame + 2 < now || t->partition_count >= t->partitions.size()) continue;
    bool have = false;
    for (uint32_t p = 0; p < t->partition_count; ++p)
      have |= std::abs(t->partitions[p].viewport.MinDepth - c.part.viewport.MinDepth) < 1e-4f &&
              std::abs(t->partitions[p].viewport.MaxDepth - c.part.viewport.MaxDepth) < 1e-4f;
    // (and only the main view's: the size of the terrain's viewport, where it has one; not a reflection's or a scope's)
    if (t->partition_count && (std::abs(t->partitions[0].viewport.Width - c.part.viewport.Width) > 0.5f ||
                               std::abs(t->partitions[0].viewport.Height - c.part.viewport.Height) > 0.5f))
      have = true;
    if (have) continue;
    if (g_hat_model < 0) return;
    if (!t->partition_count) t->depth_func = c.depth_func;
    t->partitions[t->partition_count] = c.part;
    t->partitions[t->partition_count++].only_model = g_hat_model;  // (the hats alone: the rest keep the terrain's)
    t->valid = true;
  }
}

}  // namespace native_x_renderer
