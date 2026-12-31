// The HUD's place on a wide or a scaled picture (hud_place.h). From NativeXRenderer 0.4.8.12 (draw.cpp, draw.h; MIT,
// Copyright (c) 2026 Gustavo Garcia).
#include "hud_place.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace bf::render::features::hud {
namespace {

// The canvas, in its pixels a unit of clip space.
constexpr double kHalfWidth = 640.0, kHalfHeight = 360.0;
constexpr double kNearSide = 0.97;     // a quad from here on begins at the canvas's edge
constexpr double kSmallest = 0.15;     // what is narrower is an icon and stays one
constexpr double kPanelSlack = 0.005;  // how far a part of a panel may stand out of it
constexpr uint32_t kFont = 2, kColour = 6;  // guest formats: 8 bits (the glyphs), 8 8 8 8

struct Corners {
  float lo_x = 1e30f, hi_x = -1e30f, lo_y = 1e30f, hi_y = -1e30f;
};

// The extent of the vertices' first two numbers.
bool corners_of(const Draw& draw, Corners& out) {
  if (!draw.vertices || !draw.count) return false;
  const uint32_t stride = draw.size / draw.count;
  if (stride < 8) return false;
  for (uint32_t v = 0; v < draw.count; ++v) {
    uint32_t words[2];
    std::memcpy(words, draw.vertices + size_t(v) * stride, sizeof(words));
    const float x = std::bit_cast<float>(__builtin_bswap32(words[0]));
    const float y = std::bit_cast<float>(__builtin_bswap32(words[1]));
    if (!std::isfinite(x) || !std::isfinite(y)) continue;
    out.lo_x = std::min(out.lo_x, x), out.hi_x = std::max(out.hi_x, x);
    out.lo_y = std::min(out.lo_y, y), out.hi_y = std::max(out.hi_y, y);
  }
  return out.lo_x <= out.hi_x;
}

// The constants the vertex shader reads, in the order of their registers.
struct Used {
  explicit Used(const Draw& draw) : file(draw.registers) {
    if (!file) return;
    for (uint32_t word = 0; word < 4; ++word) {
      for (uint64_t bits = draw.float_bitmap[word]; bits; bits &= bits - 1) {
        registers[count++] = uint8_t(word * 64 + uint32_t(std::countr_zero(bits)));
      }
    }
  }
  const float* at(uint32_t i) const { return file + size_t(registers[i]) * 4; }
  // The registers i to i + n follow each other.
  bool run(uint32_t i, uint32_t n) const { return i + n < count && registers[i + n] == registers[i] + n; }

  const float* file;
  uint8_t registers[256];
  uint32_t count = 0;
};

}  // namespace

// A name over a soldier or a flag: one line of glyphs, its left end 12 pixels right of the place the game projected, or
// its middle on it.
bool Placer::marker_label(const Draw& draw, const Settings& settings, const Extent& e, double& x) const {
  if (!settings.box || menu_ || scope_ || draw.sheet_format != kFont) return false;
  const double width = (e.hi - e.lo) * kHalfWidth, height = (e.y_hi - e.y_lo) * kHalfHeight;
  if (height < 6.0 || height > 96.0 || width <= height || width > 640.0) return false;
  const double left = (e.lo + 1.0) * kHalfWidth, middle = ((e.lo + e.hi) * 0.5 + 1.0) * kHalfWidth;
  const double y = (1.0 - (e.y_lo + e.y_hi) * 0.5) * kHalfHeight;
  return find_(left - 12.0, y, 16.0, &x, true) || find_(middle, y, 16.0, &x, true);
}

// An icon on a place of the world, by its size, its shape and the place it is near. The game's crosshairs and sights are
// on a sheet of their own: nothing of it is one.
bool Placer::marker_icon(const Draw& draw, const Extent& e, double& x) const {
  if (menu_) return false;
  if (draw.sheet_format == kColour && draw.sheet_width == 256 && draw.sheet_height == 256) return false;
  const double width = (e.hi - e.lo) * kHalfWidth, height = (e.y_hi - e.y_lo) * kHalfHeight;
  const bool square = width <= height * 1.2 && height <= width * 1.2;
  const double most = square ? 56.0 : 44.0;  // a ring round a flag is larger than an icon (D206)
  if (!(width >= 6.0 && width <= most && height >= 6.0 && height <= most)) return false;
  if (!(width <= height * 2.5 && height <= width * 2.5)) return false;
  return find_(((e.lo + e.hi) * 0.5 + 1.0) * kHalfWidth, (1.0 - (e.y_lo + e.y_hi) * 0.5) * kHalfHeight, 48.0, &x,
               false);
}

const Placer::Panel* Placer::panel_of(const Extent& e) const {
  for (auto p = panels_.rbegin(); p != panels_.rend(); ++p) {
    const Extent& in = p->extent;
    if (e.lo >= in.lo - kPanelSlack && e.hi <= in.hi + kPanelSlack && e.y_lo >= in.y_lo - kPanelSlack &&
        e.y_hi <= in.y_hi + kPanelSlack) {
      return &*p;
    }
  }
  return nullptr;
}

void Placer::count_side(const Place& place) {
  ++(place.align == 0.0f ? counts_.left : place.align == 1.0f ? counts_.right : counts_.middle);
}

Place Placer::place(const Draw& draw, const Settings& settings) {
  ++counts_.draws;
  const Used used(draw);
  Corners c;
  const bool quad = corners_of(draw, c);

  // Where the quad lies on the canvas. The shaders are many, their matrices few: two rows of one, or its columns. The
  // first that puts every corner near the canvas and leaves the quad a size is the draw's.
  Extent e;
  const auto lies = [&](auto&& to_x, auto&& to_y) {
    Extent at{1e30, -1e30, 1e30, -1e30};
    const float xs[4] = {c.lo_x, c.hi_x, c.lo_x, c.hi_x}, ys[4] = {c.lo_y, c.lo_y, c.hi_y, c.hi_y};
    for (int k = 0; k < 4; ++k) {
      const double x = to_x(xs[k], ys[k]), y = to_y(xs[k], ys[k]);
      if (!std::isfinite(x) || !std::isfinite(y) || std::fabs(x) > 6.0 || std::fabs(y) > 6.0) return false;
      at.lo = std::min(at.lo, x), at.hi = std::max(at.hi, x);
      at.y_lo = std::min(at.y_lo, y), at.y_hi = std::max(at.y_hi, y);
    }
    if (at.hi - at.lo < 1e-4 || at.y_hi - at.y_lo < 1e-4) return false;
    e = at;
    return true;
  };
  bool known = false;
  if (quad) {
    for (uint32_t i = 0; i + 1 < used.count && !known; ++i) {
      if (!used.run(i, 1)) continue;
      const float *a = used.at(i), *b = used.at(i + 1);
      known = lies([&](float x, float y) { return double(a[0]) * x + a[1] * y + a[3]; },
                   [&](float x, float y) { return double(b[0]) * x + b[1] * y + b[3]; });
    }
    for (uint32_t i = 0; i + 3 < used.count && !known; ++i) {
      if (!used.run(i, 3)) continue;
      const float *a = used.at(i), *b = used.at(i + 1), *d = used.at(i + 3);
      known = lies([&](float x, float y) { return double(a[0]) * x + b[0] * y + d[0]; },
                   [&](float x, float y) { return double(a[1]) * x + b[1] * y + d[1]; });
    }
  }

  Place place;
  if (!known) {
    // A mesh under a 3D matrix is a scope's mask: it goes with the view. The rest is a batch of glyphs whose place its
    // vertices do not tell: it goes with the draw before it.
    if (!quad && used.count >= 3) {
      const float* row = used.at(2);
      if (std::fabs(row[0]) > 1e-4f || std::fabs(row[1]) > 1e-4f || std::fabs(row[3]) > 1e-3f) {
        ++counts_.stretched;
        place.mode = Mode::kStretch;
        mesh_ = true;
        return place;
      }
    }
    ++counts_.unknown;
    return have_last_ && last_.mode == Mode::kBox ? last_ : place;
  }

  const double width = e.hi - e.lo, middle = (e.lo + e.hi) * 0.5;
  bool follows = false;  // its place, and the point it is scaled about, are another draw's
  double marker = -1.0;
  if (marker_label(draw, settings, e, marker)) {
    ++counts_.middle, ++counts_.markers;
    place.mode = Mode::kPoint;
    place.point_x = marker;
  } else if (e.lo < -1.02 && e.hi > 1.02) {
    ++counts_.stretched;
    place.mode = Mode::kOversize;
  } else if (width >= 1.8) {
    ++counts_.stretched;
    place.mode = Mode::kStretch;
  } else if (e.lo <= -kNearSide && width >= kSmallest) {
    ++counts_.left;
    place.mode = Mode::kExtendLeft;
  } else if (e.hi >= kNearSide && width >= kSmallest) {
    ++counts_.right;
    place.mode = Mode::kExtendRight;
  } else if (const Panel* panel = panel_of(e)) {
    place = panel->place;
    follows = true;
    count_side(place);
  } else if (marker = -1.0; marker_icon(draw, e, marker)) {
    ++counts_.middle, ++counts_.markers;
    place.mode = Mode::kPoint;
    // Through a scope the flags lie near its own marks, which must stay on it: each by its own middle.
    place.point_x = scope_ ? -1.0 : marker;
  } else if (have_last_ && last_.mode == Mode::kBox && last_shader_ == draw.vertex_hash &&
             e.y_lo <= last_extent_.y_hi && e.y_hi >= last_extent_.y_lo && e.lo >= last_extent_.lo - 0.02 &&
             e.lo <= last_extent_.hi + 0.15) {
    place = last_;  // the next glyph of a line, the next part of a bar
    follows = true;
    count_side(place);
  } else if (settings.edges && !menu_ && middle <= -0.4) {
    ++counts_.left;
    place.align = 0.0f;
  } else if (settings.edges && !menu_ && middle >= 0.4) {
    ++counts_.right;
    place.align = 1.0f;
  } else {
    ++counts_.middle;
  }

  if (!follows) {
    const double y = (e.y_lo + e.y_hi) * 0.5;
    place.anchor_y = y > 0.34 ? 0.0f : y < -0.34 ? 1.0f : 0.5f;
    place.anchor_x = middle < -0.34 ? 0.0f : middle > 0.34 ? 1.0f : 0.5f;
  }
  if (e.lo <= -0.99 && e.hi >= 0.99 && e.y_lo <= -0.99 && e.y_hi >= 0.99 && e.hi <= 1.01 && e.lo >= -1.01) {
    backdrop_ = true;
  }
  place.lo = e.lo, place.hi = e.hi, place.y_lo = e.y_lo, place.y_hi = e.y_hi;
  have_last_ = true;
  last_shader_ = draw.vertex_hash;
  last_extent_ = e;
  last_ = place;
  // Only a panel at a side hands its place on: a container in the middle would take every widget with it.
  const double height = e.y_hi - e.y_lo;
  if (place.mode == Mode::kBox && place.align != 0.5f && width >= 0.12 && height >= 0.2 && height < 1.9) {
    panels_.push_back({e, place});
  }
  return place;
}

void Placer::end_frame(bool game_menu) {
  menu_ = (backdrop_ || game_menu) && !mesh_;
  counts_.menu_frames += menu_;
  scope_ = mesh_;
  mesh_ = backdrop_ = have_last_ = false;
  panels_.clear();
}

Placed place_on(const Target& target, const GuestRect& viewport, const GuestRect& scissor, const Place& place,
                const Settings& settings, bool menu) {
  const float sx = target.scale_x, sy = target.scale_y;
  const float width = float(target.width), height = float(target.height);
  // From guest pixels to the host's: a scale and an offset for each axis.
  float scale_x = sx, scale_y = sy, offset_x = 0.0f, offset_y = 0.0f;
  if (settings.box && place.mode != Mode::kStretch && sx != sy) {
    const float uniform = std::min(sx, sy);
    offset_x = width * (sx - uniform) * place.align;
    const bool ends = settings.tall && settings.edges && !menu && place.mode == Mode::kBox;
    offset_y = height * (sy - uniform) * (ends ? place.anchor_y : 0.5f);
    scale_x = scale_y = uniform;
    if (place.mode == Mode::kPoint) {
      // Its middle where the full picture has that place of the world.
      const double x = place.point_x >= 0 ? place.point_x / 1280.0 * width
                                          : ((place.lo + place.hi) * 0.5 + 1.0) * 0.5 * width;
      const double y = (1.0 - (place.y_lo + place.y_hi) * 0.5) * 0.5 * height;
      offset_x = float(x * (sx - uniform));
      offset_y = float(y * (sy - uniform));
    } else if (place.mode == Mode::kExtendLeft || place.mode == Mode::kExtendRight) {
      // From the picture's edge to where its inner edge lies in the middle box. What of it is off the canvas stays off.
      const float box = width * (sx - uniform) * 0.5f;
      const float lo = std::max(0.0f, float((place.lo + 1.0) * 0.5) * width);
      const float hi = std::min(width, float((place.hi + 1.0) * 0.5) * width);
      if (hi - lo > 0.5f) {
        if (place.mode == Mode::kExtendLeft) {
          scale_x = (box + hi * uniform) / (hi - lo);
          offset_x = -lo * scale_x;
        } else {
          const float inner = box + lo * uniform;
          scale_x = (width * sx - inner) / (hi - lo);
          offset_x = inner - lo * scale_x;
        }
      }
    }
  }
  // The size of the HUD: about the point of the picture that this part of it hangs on, so that a group of draws keeps
  // its shape. What marks a place of the world keeps the game's size, and so does a menu.
  if (settings.scaled() && !menu && place.mode == Mode::kBox) {
    const float side = settings.edges ? place.align : place.anchor_x;
    const bool minimap = side == 0.0f && place.anchor_y == 1.0f;
    const float k = minimap ? settings.minimap_scale : settings.hud_scale;
    if (k != 1.0f && k > 0.1f) {
      const float x = side * width, y = place.anchor_y * height;
      offset_x += x * scale_x * (1.0f - k);
      offset_y += y * scale_y * (1.0f - k);
      scale_x *= k, scale_y *= k;
    }
  }

  const auto rounded = [](double offset, int64_t at, float scale) {
    return int32_t(std::floor(offset + double(at) * scale + 0.5));
  };
  // Never left of or above the target: Vulkan takes no such scissor.
  const auto on_target = [](HostRect r) {
    r.left = std::max(r.left, 0), r.top = std::max(r.top, 0);
    r.right = std::max(r.right, r.left), r.bottom = std::max(r.bottom, r.top);
    return r;
  };
  const auto scissor_at = [&](float x, float y, float by_x, float by_y) {
    return on_target({rounded(double(x), scissor.x, by_x), rounded(double(y), scissor.y, by_y),
                      rounded(double(x), int64_t(scissor.x) + scissor.width, by_x),
                      rounded(double(y), int64_t(scissor.y) + scissor.height, by_y)});
  };

  Placed out;
  out.viewport = {offset_x + float(viewport.x) * scale_x, offset_y + float(viewport.y) * scale_y,
                  float(viewport.width) * scale_x, float(viewport.height) * scale_y};
  out.scissor = scissor_at(offset_x, offset_y, scale_x, scale_y);
  if (place.mode == Mode::kPoint && !scissor.x && !scissor.y && scissor.width >= target.width &&
      scissor.height >= target.height) {
    // The game cuts at its canvas. A marker beyond it is on the picture all the same.
    out.scissor = {0, 0, int32_t(std::lround(width * sx)), int32_t(std::lround(height * sy))};
  }
  if (place.mode == Mode::kOversize) {
    // Beside the box only, so that no pixel is drawn twice: a fade to black would darken the middle first.
    out.bars_viewport = {float(viewport.x) * sx, float(viewport.y) * sy, float(viewport.width) * sx,
                         float(viewport.height) * sy};
    const HostRect full = scissor_at(0.0f, 0.0f, sx, sy);
    const int32_t left = rounded(double(offset_x), 0, scale_x), right = rounded(double(offset_x), target.width, scale_x);
    const int32_t top = rounded(double(offset_y), 0, scale_y), bottom = rounded(double(offset_y), target.height, scale_y);
    const auto add = [&](int32_t l, int32_t t, int32_t r, int32_t b) {
      const HostRect bar{std::max(l, full.left), std::max(t, full.top), std::min(r, full.right),
                         std::min(b, full.bottom)};
      if (bar.right > bar.left && bar.bottom > bar.top) out.bars[out.bar_count++] = bar;
    };
    add(full.left, full.top, left, full.bottom);
    add(right, full.top, full.right, full.bottom);
    add(std::max(left, full.left), full.top, std::min(right, full.right), top);
    add(std::max(left, full.left), bottom, std::min(right, full.right), full.bottom);
  }
  return out;
}

}  // namespace bf::render::features::hud
