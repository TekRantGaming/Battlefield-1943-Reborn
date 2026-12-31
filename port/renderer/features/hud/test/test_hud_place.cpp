// The HUD's place against NativeXRenderer's own rules (run.py): random frames of a HUD, a menu, a scope and names over
// soldiers, on pictures of many shapes. Every number of each draw's place, viewport, scissor and bars must be the same
// to the bit.
//
// Usage: test_hud_place <seed> <frames>
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <random>
#include <vector>

#include "crosshair.h"
#include "reference.h"

namespace {

using namespace bf::render::features::hud;

struct Random {
  std::mt19937_64 engine;
  uint32_t below(uint32_t n) { return uint32_t(engine() % n); }
  bool chance(double p) { return std::uniform_real_distribution<double>(0, 1)(engine) < p; }
  float real(float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(engine); }
};

uint64_t g_checks = 0, g_failures = 0;

template <typename T>
bool same_bits(const T& a, const T& b) {
  return !std::memcmp(&a, &b, sizeof(T));
}

template <typename T>
void check(const T& ours, const T& theirs, const char* what, uint64_t frame, uint32_t draw) {
  ++g_checks;
  if (same_bits(ours, theirs)) return;
  if (g_failures++ < 20) {
    std::printf("  frame %llu draw %u: %s is %.9g, NativeXRenderer has %.9g\n", (unsigned long long)frame, draw, what,
                double(ours), double(theirs));
  }
}

void check(const Place& a, const Place& b, uint64_t frame, uint32_t draw) {
  check(int(a.mode), int(b.mode), "mode", frame, draw);
  check(a.align, b.align, "align", frame, draw);
  check(a.anchor_x, b.anchor_x, "anchor x", frame, draw);
  check(a.anchor_y, b.anchor_y, "anchor y", frame, draw);
  check(a.lo, b.lo, "lo", frame, draw);
  check(a.hi, b.hi, "hi", frame, draw);
  check(a.y_lo, b.y_lo, "y lo", frame, draw);
  check(a.y_hi, b.y_hi, "y hi", frame, draw);
  check(a.point_x, b.point_x, "point x", frame, draw);
}
void check(const HostView& a, const HostView& b, const char* what, uint64_t frame, uint32_t draw) {
  check(a.x, b.x, what, frame, draw);
  check(a.y, b.y, what, frame, draw);
  check(a.width, b.width, what, frame, draw);
  check(a.height, b.height, what, frame, draw);
}
void check(const HostRect& a, const HostRect& b, const char* what, uint64_t frame, uint32_t draw) {
  check(a.left, b.left, what, frame, draw);
  check(a.top, b.top, what, frame, draw);
  check(a.right, b.right, what, frame, draw);
  check(a.bottom, b.bottom, what, frame, draw);
}
void check(const Placed& a, const Placed& b, uint64_t frame, uint32_t draw) {
  check(a.viewport, b.viewport, "viewport", frame, draw);
  check(a.scissor, b.scissor, "scissor", frame, draw);
  check(a.bars_viewport, b.bars_viewport, "the bars' viewport", frame, draw);
  check(a.bar_count, b.bar_count, "bars", frame, draw);
  for (uint32_t i = 0; i < std::min(a.bar_count, b.bar_count); ++i) check(a.bars[i], b.bars[i], "bar", frame, draw);
}

struct ClipRect {
  float x0, x1, y0, y1;
};

// A draw with the memory it points to.
struct Made {
  Draw draw;
  std::vector<uint8_t> vertices;
  std::vector<float> registers = std::vector<float>(1024, 0.0f);
  bool indexed = false;

  void uses(uint32_t r) { draw.float_bitmap[r >> 6] |= uint64_t(1) << (r & 63); }
  void set(uint32_t r, float x, float y, float z, float w) {
    uses(r);
    const float v[4] = {x, y, z, w};
    std::memcpy(&registers[r * 4], v, sizeof(v));
  }
  void vertex(float x, float y, uint32_t extra_words, Random& random) {
    std::vector<uint32_t> words = {std::bit_cast<uint32_t>(x), std::bit_cast<uint32_t>(y)};
    for (uint32_t i = 0; i < extra_words; ++i) words.push_back(uint32_t(random.engine()));
    for (uint32_t w : words) {
      w = __builtin_bswap32(w);
      const uint8_t* at = reinterpret_cast<const uint8_t*>(&w);
      vertices.insert(vertices.end(), at, at + 4);
    }
    ++draw.count;
  }
  void done() {
    draw.vertices = vertices.empty() ? nullptr : vertices.data();
    draw.size = uint32_t(vertices.size());
    draw.registers = registers.data();
  }
};

void fill_noise(Made& m, uint32_t first, uint32_t count, Random& random) {
  for (uint32_t r = first; r < first + count && r < 256; ++r) {
    const float reach = random.chance(0.5) ? 1.0f : 40.0f;
    m.set(r, random.real(-reach, reach), random.real(-reach, reach), random.real(-1, 1),
          random.chance(0.3) ? 0.0f : random.real(-reach, reach));
  }
}

// A quad that the shader's constants put at `clip`.
Made quad_at(const ClipRect& clip, Random& random) {
  Made m;
  const float lx = random.chance(0.5) ? -1.0f : random.real(-100, 100), ly = random.chance(0.5) ? -1.0f : random.real(-90, 90);
  const float hx = lx == -1.0f ? 1.0f : lx + random.real(1, 300), hy = ly == -1.0f ? 1.0f : ly + random.real(1, 200);
  const uint32_t extra = random.below(3);
  const uint32_t copies = random.chance(0.2) ? 1 + random.below(20) : 1;
  for (uint32_t i = 0; i < copies; ++i) {
    m.vertex(lx, ly, extra, random), m.vertex(hx, ly, extra, random);
    m.vertex(lx, hy, extra, random), m.vertex(hx, hy, extra, random);
  }
  if (random.chance(0.03)) m.vertex(std::numeric_limits<float>::quiet_NaN(), 3.0f, extra, random);
  if (random.chance(0.01)) m.vertex(std::numeric_limits<float>::infinity(), 3.0f, extra, random);
  const float ax = (clip.x1 - clip.x0) / (hx - lx), dx = clip.x0 - ax * lx;
  const float ay = (clip.y0 - clip.y1) / (hy - ly), dy = clip.y1 - ay * ly;
  uint32_t r = random.below(200);
  if (random.chance(0.15)) fill_noise(m, r, 1 + random.below(3), random), r += 4 + random.below(2);
  const float skew = random.chance(0.1) ? random.real(-0.01f, 0.01f) : 0.0f;
  if (random.chance(0.7)) {
    m.set(r, ax, skew, 0, dx);
    m.set(r + 1, 0, ay, 0, dy);
    if (random.chance(0.8)) m.set(r + 2, 0, 0, 1, 0), m.set(r + 3, 0, 0, 0, 1);
  } else {
    // By columns: a row pair that places nothing comes first in it.
    m.set(r, ax, 0, 0, 0);
    m.set(r + 1, skew, ay, 0, 0);
    m.set(r + 2, 0, 0, 1, 0);
    m.set(r + 3, dx, dy, 0, 1);
  }
  if (random.chance(0.4)) fill_noise(m, r + 5, 1 + random.below(6), random);
  return m;
}

const uint64_t kShaders[] = {0xBCFA50F3EA22BAE7ull, 0x1111ull, 0x2222ull, 0x3333ull};

struct Maker {
  Random& random;
  std::vector<reference::Marker> markers;
  ClipRect line{};  // the last glyph of a line of text
  bool in_line = false;
  uint64_t line_shader = 0;
  uint32_t line_sheet = 0;

  ClipRect pixels(float x, float y, float w, float h) {
    return {x / 640.0f - 1.0f, (x + w) / 640.0f - 1.0f, 1.0f - (y + h) / 360.0f, 1.0f - y / 360.0f};
  }

  Made make() {
    Made m;
    if (in_line && random.chance(0.8)) {
      const float w = line.x1 - line.x0;
      line.x0 = line.x1 + random.real(-0.03f, 0.16f), line.x1 = line.x0 + w * random.real(0.5f, 1.5f);
      m = quad_at(line, random);
      m.draw.vertex_hash = line_shader;
      m.draw.sheet_width = m.draw.sheet_height = 512, m.draw.sheet_format = line_sheet;
      return m;
    }
    in_line = false;
    const uint32_t kind = random.below(20);
    ClipRect clip{};
    switch (kind) {
      case 0: clip = {-1, 1, -1, 1}; break;                                              // a backdrop
      case 1: clip = {random.real(-2.5f, -1), random.real(1, 2.5f), -random.real(0.5f, 2.5f), random.real(0.5f, 2.5f)}; break;
      case 2: clip = pixels(0, random.real(0, 700), random.real(1100, 1290), random.real(2, 60)); break;
      case 3: clip = pixels(random.real(-40, 25), random.real(0, 500), random.real(20, 500), random.real(20, 300)); break;
      case 4: {
        const float w = random.real(20, 500);
        clip = pixels(random.real(1255, 1330) - w, random.real(0, 500), w, random.real(20, 300));
        break;
      }
      case 5:  // a panel by a side: the minimap, a list
        clip = pixels(random.chance(0.5) ? random.real(26, 200) : random.real(900, 1060), random.real(20, 500),
                      random.real(80, 200), random.real(60, 200));
        break;
      case 6: case 7: case 8: {  // an icon on a marker, or beside it
        const float s = random.real(4, 60);
        reference::Marker at{random.real(0, 1280), random.real(0, 720)};
        if (!markers.empty() && random.chance(0.8)) at = markers[random.below(uint32_t(markers.size()))];
        clip = pixels(at.x - s / 2 + random.real(-30, 30), at.y - s / 2 + random.real(-30, 30), s,
                      s * (random.chance(0.6) ? 1.0f : random.real(0.3f, 3.0f)));
        break;
      }
      case 9: case 10: {  // a name beside its marker
        const float h = random.real(5, 30), w = random.real(10, 300);
        reference::Marker at{random.real(0, 1280), random.real(0, 720)};
        if (!markers.empty() && random.chance(0.9)) at = markers[random.below(uint32_t(markers.size()))];
        clip = pixels(random.chance(0.6) ? at.x + 12 + random.real(-12, 12) : at.x - w / 2 + random.real(-12, 12),
                      at.y - h / 2 + random.real(-12, 12), w, h);
        m = quad_at(clip, random);
        m.draw.sheet_width = 512, m.draw.sheet_height = 256, m.draw.sheet_format = 2;
        m.draw.vertex_hash = kShaders[random.below(4)];
        return m;
      }
      case 11: case 12:  // the first glyph of a line
        line = pixels(random.real(0, 1200), random.real(0, 700), random.real(6, 24), random.real(10, 30));
        in_line = true, line_shader = kShaders[random.below(4)], line_sheet = random.chance(0.5) ? 2 : 6;
        m = quad_at(line, random);
        m.draw.vertex_hash = line_shader;
        m.draw.sheet_width = m.draw.sheet_height = 512, m.draw.sheet_format = line_sheet;
        return m;
      case 13: {  // no transform is known for it
        const uint32_t count = 1 + random.below(40), extra = random.below(4);
        for (uint32_t i = 0; i < count; ++i) m.vertex(random.real(-2000, 2000), random.real(-900, 900), extra, random);
        fill_noise(m, random.below(240), random.below(8), random);
        m.draw.vertex_hash = kShaders[random.below(4)];
        return m;
      }
      case 14: {  // from the vertex buffers: a scope's mask or a flat mesh
        if (!random.chance(0.15)) break;
        const uint32_t r = random.below(200), count = random.below(12);
        fill_noise(m, r, count, random);
        if (count >= 3 && random.chance(0.6)) m.set(r + 2, 0, 0, 1, random.chance(0.5) ? 0.0f : 0.0009f);
        if (random.chance(0.3)) m.draw.count = 30;
        return m;
      }
      case 15:  // of the smallest sizes a rule asks for
        clip = pixels(random.chance(0.5) ? 0 : 1184, random.real(0, 700), random.real(94, 98), random.real(5, 7));
        break;
      default: {
        const float w = random.chance(0.5) ? random.real(4, 90) : random.real(4, 900);
        clip = pixels(random.real(0, 1280) - w / 2, random.real(-20, 720), w, random.real(4, random.chance(0.7) ? 60 : 500));
        break;
      }
    }
    if (clip.x1 == clip.x0) clip = pixels(600, 300, 40, 40);
    m = quad_at(clip, random);
    m.draw.vertex_hash = kShaders[random.below(4)];
    if (random.chance(0.8)) {
      const uint32_t sizes[] = {64, 128, 256, 512, 1024};
      const uint32_t formats[] = {2, 6, 18, 20};
      m.draw.sheet_width = sizes[random.below(5)];
      m.draw.sheet_height = random.chance(0.5) ? m.draw.sheet_width : sizes[random.below(5)];
      m.draw.sheet_format = formats[random.below(4)];
      if (random.chance(0.1)) m.draw.sheet_width = m.draw.sheet_height = 256, m.draw.sheet_format = 6;
    }
    if (random.chance(0.02)) m.indexed = true;
    if (random.chance(0.01)) m.draw.count *= 4;  // fewer than 8 bytes a vertex
    return m;
  }
};

bool find(double x, double y, double radius, double* marker_x, bool newest) {
  return reference::find_marker(x, y, radius, marker_x, newest);
}

void frames(uint64_t seed, uint64_t count) {
  Random random{std::mt19937_64(seed)};
  Placer placer(&find);
  reference::reset();
  uint64_t modes[6] = {}, bars = 0, draws = 0;
  double ours_ns = 0.0, theirs_ns = 0.0;
  Settings settings;
  Target target;
  const uint32_t windows[][2] = {{1280, 720},  {1920, 1080}, {3440, 1440}, {2560, 1080}, {5120, 1440}, {3840, 1600},
                                 {1920, 1200}, {1600, 1200}, {1280, 1024}, {800, 600},   {1366, 768},  {3840, 2160}};
  for (uint64_t frame = 0; frame < count; ++frame) {
    if (!(frame % 16)) {
      const auto& w = windows[random.below(12)];
      target.scale_x = float(w[0]) / 1280.0f, target.scale_y = float(w[1]) / 720.0f;
      if (random.chance(0.2)) target.scale_x *= random.real(0.5f, 1.5f);
      settings.box = target.scale_x != target.scale_y;
      settings.edges = random.chance(0.7);
      settings.hud_scale = random.chance(0.5) ? 1.0f : random.real(0.5f, 1.0f);
      settings.minimap_scale = random.chance(0.5) ? 1.0f : random.real(0.5f, 1.5f);
      if (!settings.box && !settings.scaled()) settings.hud_scale = 0.75f;  // else no draw is placed
    }
    Maker maker{random, {}, {}, false, 0, 0};
    for (uint32_t i = random.below(12); i; --i) maker.markers.push_back({random.real(-60, 1340), random.real(-60, 780)});
    reference::set_markers(maker.markers.data(), uint32_t(maker.markers.size()));
    const uint32_t in_frame = 1 + random.below(50);
    for (uint32_t i = 0; i < in_frame; ++i) {
      Made m = maker.make();
      const uint32_t claimed = m.draw.count;
      m.done();
      m.draw.count = claimed;
      GuestRect viewport{0, 0, 1280, 720}, scissor{0, 0, 1280, 720};
      if (random.chance(0.1)) viewport = {random.below(400), random.below(300), 1 + random.below(800), 1 + random.below(400)};
      if (random.chance(0.15)) scissor = {random.below(400), random.below(300), random.below(1281), random.below(721)};
      Draw seen = m.draw;
      if (m.indexed) seen.vertices = nullptr;
      const auto a = std::chrono::steady_clock::now();
      const Place place = placer.place(seen, settings);
      const Placed placed = place_on(target, viewport, scissor, place, settings, placer.menu());
      const auto b = std::chrono::steady_clock::now();
      const reference::Result theirs = reference::place(m.draw, settings, target, viewport, scissor, m.indexed);
      const auto c = std::chrono::steady_clock::now();
      ours_ns += std::chrono::duration<double, std::nano>(b - a).count();
      theirs_ns += std::chrono::duration<double, std::nano>(c - b).count();
      check(place, theirs.place, frame, i);
      check(placed, theirs.placed, frame, i);
      ++modes[int(place.mode)], bars += placed.bar_count, ++draws;
    }
    const bool game_menu = random.chance(0.05);
    placer.end_frame(game_menu);
    reference::end_frame(game_menu);
    check(int(placer.menu()), int(reference::menu()), "menu", frame, 0);
    check(int(placer.scope()), int(reference::scope()), "scope", frame, 0);
  }
  const Placer::Counts& c = placer.counts();
  std::printf("  %llu draws: boxed %llu, stretched %llu, from the left %llu, from the right %llu, oversize %llu (%llu "
              "bars), on a marker %llu; not known %llu, menu frames %llu\n",
              (unsigned long long)draws, (unsigned long long)modes[0], (unsigned long long)modes[1],
              (unsigned long long)modes[2], (unsigned long long)modes[3], (unsigned long long)modes[4],
              (unsigned long long)bars, (unsigned long long)modes[5], (unsigned long long)c.unknown,
              (unsigned long long)c.menu_frames);
  std::printf("  a draw: ours %.0f ns, theirs %.0f ns (with the stand ins)\n", ours_ns / double(draws),
              theirs_ns / double(draws));
  for (uint64_t n : modes) {
    if (!n) std::printf("  a mode was never seen\n"), ++g_failures;
  }
  if (!bars || !c.unknown || !c.menu_frames) std::printf("  a rule was never reached\n"), ++g_failures;
}

void crosshairs(uint64_t seed, uint64_t count) {
  Random random{std::mt19937_64(seed)};
  uint64_t kept = 0, hidden = 0;
  for (uint64_t i = 0; i < count; ++i) {
    Made m;
    // The sheet's sprites: a quad of the movie's units, placed on the sheet by c11 and c12.
    const float size = random.real(4, 40), x = random.real(-20, 20), y = random.real(-20, 20);
    m.vertex(x, y, 0, random), m.vertex(x + size, y, 0, random), m.vertex(x, y + size, 0, random), m.vertex(x + size, y + size, 0, random);
    if (random.chance(0.05)) m.vertex(std::numeric_limits<float>::quiet_NaN(), 0, 0, random);
    float u = random.real(-10, 260), v = random.real(-10, 260), scale = random.real(0.5f, 1.5f);
    if (random.chance(0.6)) u = 178.0f + random.real(-12, 12), v = random.real(-10, 12), scale = 36.0f / size * random.real(0.8f, 1.2f);
    m.set(11, scale / 256.0f, 0, 0, (u - x * scale) / 256.0f);
    m.set(12, 0, scale / 256.0f, 0, (v - y * scale) / 256.0f);
    m.done();
    const uint32_t stride = random.chance(0.05) ? 3 : 2, vertices = random.chance(0.05) ? 0 : m.draw.count;
    const uint32_t width = random.chance(0.1) ? 512 : 256, format = random.chance(0.1) ? 18 : 6;
    const bool depth = random.chance(0.1);
    const bool ours = depth || !is_crosshair_sheet(width, 256, format) ||
                      is_hit_marker(m.draw.vertices, m.vertices.size(), stride, vertices, m.registers.data());
    const bool theirs = reference::crosshair_drawn(m.draw.vertices, stride, vertices, m.registers.data(), width, 256, format, depth);
    check(int(ours), int(theirs), "the crosshair drawn", i, 0);
    ++(ours ? kept : hidden);
  }
  std::printf("  crosshairs: %llu drawn, %llu hidden\n", (unsigned long long)kept, (unsigned long long)hidden);
}

}  // namespace

int main(int argc, char** argv) {
  const uint64_t seed = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 1;
  const uint64_t count = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 20000;
  std::printf("seed %llu\n", (unsigned long long)seed);
  frames(seed, count);
  crosshairs(seed, count);
  std::printf("  %llu checks, %llu failures\n", (unsigned long long)g_checks, (unsigned long long)g_failures);
  return g_failures ? 1 : 0;
}
