// Where a draw of the game's HUD goes on a picture that is not 16:9, or with the HUD or the minimap at another size
// (docs/r2d/hud.md). The rules are NativeXRenderer 0.4.8.12's (draw.cpp: ClassifyHudDraw and the viewport and scissor
// of DrawInternal; draw.h: EndHudFrame; D43, D60, D206, D1010; MIT, Copyright (c) 2026 Gustavo Garcia), written again.
// test/ checks them against its own text.
//
// The game draws its HUD, its menus and its loading screens on a canvas of 1280 x 720. On a wider picture that canvas
// would be pulled wide with it. So each draw is placed by itself: what the draw is follows from where its quad lies on
// the canvas, and that follows from its vertices and the constants of its vertex shader.
//
// Host C++20, no Vulkan and nothing of the game. One thread at a time.
#pragma once
#include <cstdint>
#include <vector>

namespace bf::render::features::hud {

enum class Mode : uint8_t {
  kBox,          // the canvas's own shape: beside a side of the picture, or in its middle (align)
  kStretch,      // as wide as the picture, with the 3D view
  kExtendLeft,   // from the picture's left edge to where its inner edge lies in the middle box
  kExtendRight,  // the same from the right edge
  kOversize,     // past both edges of the canvas: stretched beside the box, and its own shape in the box
  kPoint,        // on a place of the world, at the canvas's own size
};

// A draw's place. The extents are in clip space (-1 to 1 across the canvas, up is 1).
struct Place {
  Mode mode = Mode::kBox;
  float align = 0.5f;     // kBox: 0 at the picture's left, 0.5 in its middle, 1 at its right
  float anchor_x = 0.5f;  // the point the HUD's size is changed about: 0 the left, 1 the right
  float anchor_y = 0.5f;  // and 0 the top, 1 the bottom
  double lo = 0.0, hi = 0.0, y_lo = 0.0, y_hi = 0.0;
  double point_x = -1.0;  // kPoint: the marker's own x in the canvas's pixels; below 0 when it is not known
};

// What is read of a draw.
struct Draw {
  uint64_t vertex_hash = 0;
  // The vertices the game sent with the draw, as it wrote them (big endian), when the draw has them and no indices.
  const uint8_t* vertices = nullptr;
  uint32_t size = 0, count = 0;  // their bytes; the draw's vertex count
  // The vertex shader's 256 float constants and which of them it reads. Null: none.
  const float* registers = nullptr;
  uint64_t float_bitmap[4] = {};
  // The first texture the pixel shader samples: its size and its guest format. 0: none.
  uint32_t sheet_width = 0, sheet_height = 0, sheet_format = 0;
};

struct Settings {
  bool box = false;          // the picture is not 16:9
  bool edges = true;         // native_x_renderer_hud_layout: the HUD at the picture's sides
  bool tall = false;         // half of a screen split left and right: the HUD at the picture's top and bottom too
  float hud_scale = 1.0f;    // native_x_renderer_hud_scale / 100, 0.5 to 1
  float minimap_scale = 1.0f;  // native_x_renderer_minimap_scale / 100, 0.5 to 1.5
  bool scaled() const { return hud_scale != 1.0f || minimap_scale != 1.0f; }
};

// The nearest of the places the game projected for its HUD (a flag, a soldier's name) within `radius` of a point of
// the canvas, or the newest of them. The API's NearHudMarker.
using FindMarker = bool (*)(double x, double y, double radius, double* marker_x, bool newest);

// The draws of a frame in their order: a glyph follows the glyph before it, and what lies in a panel goes with it.
class Placer {
 public:
  explicit Placer(FindMarker find) : find_(find) {}

  Place place(const Draw& draw, const Settings& settings);
  // At the end of the frame. `game_menu`: the game said within the last 1.5 s that a menu of its is open.
  void end_frame(bool game_menu);
  // The last frame was a menu's: nothing goes to the sides, and nothing is scaled.
  bool menu() const { return menu_; }
  // The last frame drew a scope's mask.
  bool scope() const { return scope_; }

  struct Counts {
    uint64_t draws = 0, stretched = 0, left = 0, right = 0, middle = 0, unknown = 0, markers = 0, menu_frames = 0;
  };
  const Counts& counts() const { return counts_; }

 private:
  struct Extent {
    double lo = 0.0, hi = 0.0, y_lo = 0.0, y_hi = 0.0;
  };
  struct Panel {
    Extent extent;
    Place place;
  };
  bool marker_label(const Draw& draw, const Settings& settings, const Extent& e, double& x) const;
  bool marker_icon(const Draw& draw, const Extent& e, double& x) const;
  const Panel* panel_of(const Extent& e) const;
  void count_side(const Place& place);

  FindMarker find_;
  bool menu_ = false, scope_ = false;
  // Of this frame.
  bool mesh_ = false;      // a mesh with a 3D matrix was drawn: a scope's mask
  bool backdrop_ = false;  // a quad over exactly the whole canvas was drawn: a menu's
  bool have_last_ = false;
  uint64_t last_shader_ = 0;
  Extent last_extent_;
  Place last_;
  std::vector<Panel> panels_;
  Counts counts_;
};

// The draw's viewport and scissor on the host.
struct Target {
  uint32_t width = 1280, height = 720;  // in guest pixels
  float scale_x = 1.0f, scale_y = 1.0f;
};
struct GuestRect {
  uint32_t x = 0, y = 0, width = 0, height = 0;
};
struct HostRect {
  int32_t left = 0, top = 0, right = 0, bottom = 0;
};
struct HostView {
  float x = 0.0f, y = 0.0f, width = 0.0f, height = 0.0f;  // y down from the top
};
struct Placed {
  HostView viewport;
  HostRect scissor;
  // kOversize: the draw is drawn again in each of these, the picture beside the box, with this viewport.
  HostView bars_viewport;
  HostRect bars[4];
  uint32_t bar_count = 0;
};
Placed place_on(const Target& target, const GuestRect& viewport, const GuestRect& scissor, const Place& place,
                const Settings& settings, bool menu);

}  // namespace bf::render::features::hud
