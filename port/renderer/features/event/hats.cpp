// SPDX-License-Identifier: MIT OR Apache-2.0
// See hats.h. From NativeXRenderer christmas_hats.cpp (MIT, LICENSE-NativeXRenderer beside this file). One thread, the
// one that draws.
//
// Each draw of a soldier's head and of a soldier's kit gives a spot: its own vertices, read from the game's memory and
// put in the world by their bones as its vertex shader does (bone rows the constants c[17 + step * bone] and the two
// after, the step a whole number in c255, four bones a vertex blended by their weights), its top, and the band a little
// under it where a brim would go. A hat goes on each head: on its kit's top when that is just over the head (a helmet),
// else on the head; sized to the band, upright, its front the way the face looks. Red for the Americans, green for the
// Japanese.
#include "hats.h"

#include <emmintrin.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <utility>
#include <vector>

#include <rex/cvar.h>

#include "models.h"

REXCVAR_DECLARE(bool, native_x_renderer_christmas_hats);  // port/renderer/features/api/settings.cpp, off by default

namespace bf::render::event {

bool ChristmasHatsOn() { return REXCVAR_GET(native_x_renderer_christmas_hats); }

namespace {

// Where a vertex has its bones and their weights (-1: the first bone's alone), its position at 0 in half floats or in
// floats, for each vertex shader of the game whose bones begin at c17. The original finds it in the shader's microcode;
// this table is made of it (test/head_layouts.py). Its log of a Present Run match names three that draw soldiers.
struct Layout {
  uint64_t hash;
  uint8_t stride, bone;
  int8_t weight;
  bool half;
};
constexpr Layout kLayouts[] = {
#include "head_layouts.inc"
};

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
      REXLOG_INFO("event: Christmas hats (D421): NXR_XMAS_HAT down {} scale {} front sign {}", p.down,
                  p.scale, p.front_sign);
    }
    return p;
  }();
  return place;
}

uint32_t Be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
float BeFloat(const uint8_t* p) { return std::bit_cast<float>(Be32(p)); }
float Half(const uint8_t* p) {
  const uint32_t h = uint32_t(p[0]) << 8 | p[1], sign = (h & 0x8000) << 16, exponent = h >> 10 & 31, mantissa = h & 0x3FF;
  if (exponent == 0) return std::bit_cast<float>(sign | std::bit_cast<uint32_t>(float(mantissa) * 0x1p-24f));
  if (exponent == 31) return sign ? -65504.0f : 65504.0f;
  return std::bit_cast<float>(sign | (exponent + 112) << 23 | mantissa << 13);
}

// Whether hypot(x, z) < reach. (The root is taken only where the squares are too near to tell.)
bool Within(float x, float z, float reach) {
  const double square = double(x) * x + double(z) * z, limit = double(reach) * reach;
  return square < limit * (1.0 - 1e-6) || (square < limit * (1.0 + 1e-6) && std::hypot(x, z) < reach);
}

// The least and the most of a draw's indices, as the shader sees them.
void Span(const HeadDraw& d, uint32_t& low, uint32_t& high) {
  const uint32_t n = std::min<uint32_t>(d.index_count, 60000);
  uint32_t i = 0;
  low = UINT32_MAX, high = 0;
  if (!d.index_32 && n >= 8) {  // eight at a time; the flipped sign lets the signed compare order them
    const __m128i flip = _mm_set1_epi16(-0x8000);
    __m128i least = _mm_set1_epi16(0x7FFF), most = flip;
    for (; i + 8 <= n; i += 8) {
      const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(d.indices + size_t(i) * 2));
      const __m128i x = _mm_xor_si128(_mm_or_si128(_mm_slli_epi16(v, 8), _mm_srli_epi16(v, 8)), flip);
      least = _mm_min_epi16(least, x), most = _mm_max_epi16(most, x);
    }
    uint16_t a[8], b[8];
    _mm_storeu_si128(reinterpret_cast<__m128i*>(a), _mm_xor_si128(least, flip));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(b), _mm_xor_si128(most, flip));
    low = *std::min_element(a, a + 8), high = *std::max_element(b, b + 8);
  }
  for (; i < n; ++i) {
    const uint32_t v = d.index_32 ? Be32(d.indices + size_t(i) * 4)
                                  : uint32_t(d.indices[size_t(i) * 2]) << 8 | d.indices[size_t(i) * 2 + 1];
    low = std::min(low, v), high = std::max(high, v);
  }
  low += d.index_offset, high += d.index_offset;
}

// The first and the last vertex that a draw uses. False: some that it does not have.
bool Used(const HeadDraw& d, uint32_t& low, uint32_t& high) {
  low = 0, high = d.vertex_count - 1;
  if (d.indices && d.index_count) Span(d, low, high);
  return low <= high && high < d.vertex_count;
}

// The bone step (registers a bone takes, 3): somewhere in c255, as the shader has it (the characters' shaders hold
// 0, 1, 3, 1 / 255 there, 4BF28BAC2F1E7508 and its kin, or 1 / 255, 3, 0, 0, D0B98DFD00C25CEB and its; the guns'
// its x): the first whole number from 2 to 8 there. 0: none.
int BoneStep(const float* constants) {
  const float* const c255 = constants + 255 * 4;
  for (int k = 0; k < 4; ++k)
    if (c255[k] > 1.5f && c255[k] < 8.5f && std::abs(c255[k] - std::round(c255[k])) < 1e-3f) return int(std::round(c255[k]));
  return 0;
}

// The vertices of a soldier's draw in the world, by his bones, blended by their weights as the shader does (the first
// bone the word's last byte). A bone's three rows are turned into columns when a vertex first asks for it: so a vertex is
// three products side by side, in the order of the sums that the original takes one after the other, and the same to the
// bit.
class Skin {
 public:
  Skin(const HeadDraw& draw, int step) : d_(draw), step_(step), parts_(draw.weight >= 0 ? 4 : 1) {}
  // Where the vertex is, and the bone that most of it is on. False: a vertex that does not count.
  bool place(uint32_t vertex, __m128& place, uint32_t& bone) {
    static constexpr std::array<float, 256> kParts = [] {
      std::array<float, 256> of{};
      for (int i = 0; i < 256; ++i) of[size_t(i)] = float(i) / 255.0f;
      return of;
    }();
    const uint8_t* const at = d_.vertices + size_t(vertex) * d_.stride;
    const uint8_t* const pos = at + d_.position;
    const __m128 x = _mm_set1_ps(d_.position_half ? Half(pos) : BeFloat(pos));
    const __m128 y = _mm_set1_ps(d_.position_half ? Half(pos + 2) : BeFloat(pos + 4));
    const __m128 z = _mm_set1_ps(d_.position_half ? Half(pos + 4) : BeFloat(pos + 8));
    place = _mm_setzero_ps();
    bone = at[d_.bone + 3];
    float most = -1.0f, sum = 0.0f;
    for (int b = 0; b < parts_; ++b) {
      const float w = d_.weight >= 0 ? kParts[at[d_.weight + 3 - b]] : 1.0f;
      if (w <= 0.0f) continue;
      const uint32_t index = at[d_.bone + 3 - b];
      Bone& m = bones_[index];
      if (!made_[index]) {
        const int first = 17 + step_ * int(index);
        if (first + 2 >= 255) return false;
        const float* const r = d_.constants + first * 4;
        m.x = _mm_loadu_ps(r), m.y = _mm_loadu_ps(r + 4), m.z = _mm_loadu_ps(r + 8), m.at = _mm_setzero_ps();
        _MM_TRANSPOSE4_PS(m.x, m.y, m.z, m.at);
        made_[index] = true;
      }
      const __m128 moved = _mm_add_ps(_mm_add_ps(_mm_add_ps(_mm_mul_ps(m.x, x), _mm_mul_ps(m.y, y)), _mm_mul_ps(m.z, z)), m.at);
      place = _mm_add_ps(place, _mm_mul_ps(_mm_set1_ps(w), moved));
      sum += w;
      if (w > most) most = w, bone = index;
    }
    return sum >= 0.5f && (_mm_movemask_ps(_mm_cmpeq_ps(_mm_sub_ps(place, place), _mm_setzero_ps())) & 7) == 7;  // (finite)
  }

 private:
  struct Bone {
    __m128 x, y, z, at;
  };
  const HeadDraw& d_;
  const int step_, parts_;
  bool made_[256] = {};
  Bone bones_[256];
};

// What a head's or a kit's draw gave: where a hat would sit on it.
struct Spot {
  float top[3];        // the mesh's highest point
  float mid[2];        // the middle of its band under the top (x, z), where the brim goes
  float brim, wide;    // that band's height and how far it reaches from its middle
  float front[2];      // a head's: the way the face looks (x, z)
  uint32_t vertices;   // how many of its vertices were read
  uint8_t kind;        // hats.h: a head's kind or a kit's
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

// A head drawn while only a carried present wants one (ChristmasWantHeads): what its draw had, read when a place near it
// is asked for, as most never are.
struct Waiting {
  HeadDraw draw;                  // (its vertices and constants are those below)
  std::vector<uint8_t> vertices;  // the ones it used
  float constants[256 * 4];
  float about[3][3];  // where some of them are
  bool anywhere;      // (one of them does not count, so nobody knows)
  uint8_t kind;
  bool read, found;
  Spot spot;  // what was read
};
struct Later {
  std::vector<Waiting> all;  // (kept for the next frame's: `count` of them are this one's)
  size_t count = 0;
};
Later g_later, g_later_ready;  // of g_now and of g_ready
constexpr float kHead = 2.5f;  // no two vertices of one head are further apart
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

bool HeadLayout(uint64_t vertex_hash, HeadDraw& out) {
  for (const Layout& l : kLayouts) {
    if (l.hash != vertex_hash) continue;
    out.stride = l.stride, out.position = 0, out.bone = l.bone, out.weight = l.weight, out.position_half = l.half;
    return true;
  }
  if (g_tell) {  // (tests: a soldier drawn by a shader without bones, or by one that the table lacks)
    static std::vector<uint64_t> told;
    if (told.size() < 8 && std::find(told.begin(), told.end(), vertex_hash) == told.end()) {
      told.push_back(vertex_hash);
      REXLOG_INFO("event: Christmas hats (D421): a head or a kit drawn by {:016X}, which has no bones here", vertex_hash);
    }
  }
  return false;
}

namespace {
bool Read(const HeadDraw& d, uint8_t kind, Frame& now, Spot& spot);

// The heads that wait and may be within `reach` of the place, read.
void ReadNear(const float at[3], float reach) {
  const std::pair<Later*, Frame*> lists[] = {{&g_later, &g_now}, {&g_later_ready, &g_ready}};
  for (const auto& [later, frame] : lists) {
    const std::span<Waiting> all(later->all.data(), later->count);
    bool more = false;
    for (Waiting& w : all) {
      if (w.read || (!w.anywhere && std::none_of(w.about, w.about + 3, [&](const float (&p)[3]) {
            return std::abs(p[1] - at[1]) < 3.0f + kHead && Within(p[0] - at[0], p[2] - at[2], reach + kHead);
          })))
        continue;
      w.read = more = true;
      w.draw.vertices = w.vertices.data(), w.draw.constants = w.constants;
      w.found = Read(w.draw, w.kind, *frame, w.spot);
    }
    if (!more) continue;
    frame->heads.clear();  // (in the order of the draws again: of two that are the same head's it says which is kept)
    for (const Waiting& w : all)
      if (w.read && w.found) Keep(frame->heads, w.spot);
  }
}
}  // namespace

bool ChristmasHeadNear(const float at[3], float reach, float top[3], float front[2]) {
  ReadNear(at, reach);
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
  static int told = 0;
  if (told < 3) {
    ++told;
    REXLOG_INFO("event: Christmas heads (D421): a carried present on the head {:.2f} m from the carrier's place", best_d);
  }
  std::memcpy(top, best->top, sizeof(best->top));
  front[0] = best->front[0], front[1] = best->front[1];
  return true;
}

namespace {

// A head's draw's camera: its view-projection c12 to c15 (clip = row . (place, 1)) if it takes the head's top into
// the view (w over 5 cm, x and y within 1.5 w, z within its depth range), kept by its viewport's depth range.
void KeepCamera(const HeadDraw& d, const float top[3], uint64_t frame) {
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
        "event: Christmas hats (D421): a head's camera c12 to c15: clip {:.2f} {:.2f} {:.3f} {:.2f}, "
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
  slot->depth_func = d.depth_func;
  slot->frame = frame;
}

bool Whole(const HeadDraw& d) {
  return d.constants && d.vertices && d.stride >= 12 && d.position >= 0 && d.bone >= 0 && d.vertex_count != 0;
}

bool IsHead(uint8_t kind) { return kind == kHeadUS || kind == kHeadJP; }

// Keeps a head's draw to be read when somebody asks for a head near it. (A copy: the game may do as it likes with its
// memory once the draw is made.)
void ReadLater(const HeadDraw& d, uint8_t kind) {
  const int step = Whole(d) ? BoneStep(d.constants) : 0;
  uint32_t low, high;
  if (!IsHead(kind) || !step || !Used(d, low, high)) return;  // (nothing that Read would find)
  if (g_later.count == g_later.all.size()) g_later.all.emplace_back();
  Waiting& w = g_later.all[g_later.count++];
  Skin skin(d, step);
  w.anywhere = false;
  for (uint32_t i = 0; i < 3; ++i) {
    __m128 place = _mm_setzero_ps();
    uint32_t bone;
    w.anywhere |= !skin.place(low + (high - low) / 2 * i, place, bone);
    float at[4];
    _mm_storeu_ps(at, place);
    std::copy(at, at + 3, w.about[i]);
  }
  w.draw = d;
  w.vertices.assign(d.vertices + size_t(low) * d.stride, d.vertices + size_t(high + 1) * d.stride);
  w.draw.vertex_count = high - low + 1, w.draw.indices = nullptr;
  w.draw.viewport = nullptr;  // (its camera is for the hats)
  std::memcpy(w.constants, d.constants, sizeof(w.constants));
  w.kind = kind, w.read = w.found = false;
}

// A draw's vertices read into a spot. False: none, and `now` says why.
bool Read(const HeadDraw& d, uint8_t kind, Frame& now, Spot& spot) {
  const auto none = [&](int why) { return ++now.why[why], false; };
  if (!Whole(d)) return none(1);
  const float* const c = d.constants;
  const int step = BoneStep(c);
  if (!step) return none(2);
  uint32_t lo, hi;
  if (!Used(d, lo, hi)) return none(3);
  const uint32_t every = std::max<uint32_t>(1, (hi - lo + 1) / 1000);  // (about a thousand of them: the top within a cm)
  // Each vertex in the world; the mesh's top, and the bone most of them are on (a head's: the head's).
  struct Seen {
    float p[3];
    uint32_t bone;
  };
  static std::array<Seen, 2000> seen;  // (every is chosen for 1,999 at most)
  uint32_t count[256] = {};
  size_t seen_count = 0;
  float top[3] = {0.0f, -1e30f, 0.0f};
  Skin skin(d, step);
  for (uint32_t v = lo; v <= hi; v += every) {
    __m128 place;
    uint32_t bone;
    if (!skin.place(v, place, bone)) continue;
    Seen& s = seen[seen_count++];
    _mm_storeu_ps(s.p, place);
    s.bone = bone;
    ++count[bone];
    if (s.p[1] > top[1]) std::memcpy(top, s.p, sizeof(top));
  }
  if (seen_count < 16) return none(4);
  const std::span<const Seen> all(seen.data(), seen_count);
  spot = {};
  std::memcpy(spot.top, top, sizeof(top));
  spot.kind = kind;
  spot.vertices = uint32_t(seen_count);
  // The band a little under the top (the brim's place): its vertices near the top (within 0.25 m, not a kit's far
  // parts) round their middle; with too few there, the top itself and a head's width.
  const HatPlace& place = Place();
  spot.brim = top[1] - place.down;
  float n = 0.0f;
  spot.mid[0] = spot.mid[1] = 0.0f;
  static std::array<uint32_t, 2000> band;
  size_t band_count = 0;
  const float low = spot.brim - 0.03f, high = spot.brim + 0.03f;
  for (const Seen& s : all)
    if (s.p[1] > low && s.p[1] < high && Within(s.p[0] - top[0], s.p[2] - top[2], 0.25f))
      spot.mid[0] += s.p[0], spot.mid[1] += s.p[2], n += 1.0f, band[band_count++] = uint32_t(&s - all.data());
  if (n >= 4.0f) {
    spot.mid[0] /= n, spot.mid[1] /= n;
    spot.wide = 0.0f;
    double most = 0.0;  // (squares: the root only of one that can be the farthest)
    for (size_t i = 0; i < band_count; ++i) {
      const Seen& s = all[band[i]];
      const float dx = s.p[0] - spot.mid[0], dz = s.p[2] - spot.mid[1];
      const double square = double(dx) * dx + double(dz) * dz;
      if (square < most * (1.0 - 1e-6)) continue;
      most = std::max(most, square);
      spot.wide = std::max(spot.wide, std::hypot(dx, dz));
    }
  } else {
    ++now.why[5];
    spot.mid[0] = top[0], spot.mid[1] = top[2], spot.wide = 0.105f;
  }
  if (IsHead(kind)) {
    KeepCamera(d, top, now.frame);
    // The front: of the head bone's axes, the two nearest level; the one the head's vertices lean along.
    int head = 0;
    for (int b = 1; b < 256; ++b)
      if (count[b] > count[head]) head = b;
    const float* r = c + (17 + step * head) * 4;
    const float origin[3] = {r[3], r[7], r[11]};
    int axes[3] = {0, 1, 2};
    std::sort(axes, axes + 3, [&](int a, int b) { return std::abs(r[4 + a]) < std::abs(r[4 + b]); });
    float best = 0.0f, ax[2], az[2], len[2], lean[2] = {}, m = 0.0f;
    spot.front[0] = 0.0f, spot.front[1] = 1.0f;
    for (int k = 0; k < 2; ++k) {
      ax[k] = r[axes[k]], az[k] = r[8 + axes[k]], len[k] = std::hypot(ax[k], az[k]);
      if (!(len[k] < 0.3f)) ax[k] /= len[k], az[k] /= len[k];
    }
    for (const Seen& s : all) {
      if (s.bone != uint32_t(head)) continue;
      const float dx = s.p[0] - origin[0], dz = s.p[2] - origin[2];
      lean[0] += dx * ax[0] + dz * az[0], lean[1] += dx * ax[1] + dz * az[1], m += 1.0f;
    }
    for (int k = 0; k < 2; ++k) {
      if (len[k] < 0.3f) continue;
      lean[k] /= std::max(m, 1.0f);
      if (std::abs(lean[k]) > std::abs(best)) best = lean[k], spot.front[0] = ax[k], spot.front[1] = az[k];
    }
    const float sign = (best < 0.0f ? -1.0f : 1.0f) * place.front_sign;
    spot.front[0] *= sign, spot.front[1] *= sign;
  }
  return true;
}

}  // namespace

void ChristmasHatOnHead(const HeadDraw& d, uint8_t kind, uint64_t frame) {
  if (g_now.frame != frame) {
    g_ready = std::move(g_now);
    g_now = Frame{};
    g_now.frame = frame;
    std::swap(g_later, g_later_ready);
    g_later.count = 0;
  }
  ++g_now.draws;
  if (!ChristmasHatsOn()) return ReadLater(d, kind);
  if (Spot spot; Read(d, kind, g_now, spot)) Keep(IsHead(kind) ? g_now.heads : g_now.kits, spot);
}

void ChristmasHatsAdd(ChristmasModels& models, uint64_t frame) {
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
  if (hat == -2) hat = models.Find("santa_hat.glb");
  if (hat < 0 || !models.Ready(hat)) return;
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
    if (head.kind == kHeadJP)
      models.Add(hat, rows, kElfGreen, kTintRedTo);
    else
      models.Add(hat, rows);
    ++placed;
  }
  static uint64_t told = 0;
  static int said = 0;
  if (said < 3 || (g_tell && frame >= told + 120)) {
    ++said, told = frame;
    if (g_tell)  // (tests: the first heads' spots)
      for (size_t i = 0; i < f.heads.size() && i < 4; ++i)
        REXLOG_INFO(
            "event: Christmas hats (D421): head {} kind {} top ({:.2f}, {:.2f}, {:.2f}) brim {:.2f} "
            "wide {:.3f} from {} vertices",
            i, int(f.heads[i].kind), f.heads[i].top[0], f.heads[i].top[1], f.heads[i].top[2], f.heads[i].brim,
            f.heads[i].wide, f.heads[i].vertices);
    REXLOG_INFO("event: Christmas hats (D421): frame {} (this {} frame's spots): {} hats ({} on a helmet or "
                "cap); {} head and kit draws, {} heads, {} kits; stopped at {} {} {} {} {} {} {}", frame,
                g_now.frame == frame ? "and the last" : "the last", placed, on_helmets, f.draws, f.heads.size(), f.kits.size(),
                f.why[0], f.why[1], f.why[2], f.why[3], f.why[4], f.why[5], f.why[6]);
  }
}

void ChristmasHatCameras(TerrainFrame& out, uint64_t now) {
  TerrainFrame* const t = &out;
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

}  // namespace bf::render::event
