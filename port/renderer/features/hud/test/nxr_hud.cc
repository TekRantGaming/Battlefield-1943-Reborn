// NativeXRenderer's rules for the HUD with stand ins for what they read. The rules are its own text, taken from the
// main checkout's local/reborn-0814 by run.py into the build folder.
#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "reference.h"

#define REXLOG_INFO(...) ((void)0)

namespace fmt {
template <typename... A>
std::string format(const char*, A&&...) {
  return {};
}
}  // namespace fmt

namespace rex {
inline uint32_t byte_swap(uint32_t v) { return __builtin_bswap32(v); }
namespace graphics {
enum : uint32_t { XE_GPU_REG_VGT_DRAW_INITIATOR = 0, XE_GPU_REG_SHADER_CONSTANT_000_X = 1 };
namespace xenos {
struct xe_gpu_vertex_fetch_t {
  uint32_t address = 0;
};
}  // namespace xenos
}  // namespace graphics
namespace system {
struct Memory {
  const uint8_t* at = nullptr;
  template <typename T>
  T TranslatePhysical(uint32_t) {
    return at;
  }
};
struct Kernel {
  Memory held;
  Memory* memory() { return &held; }
};
Kernel g_kernel;
Kernel* kernel_state() { return &g_kernel; }
}  // namespace system
}  // namespace rex

namespace rg = rex::graphics;
namespace xenos = rex::graphics::xenos;

namespace {

std::vector<reference::Marker> g_markers;

bool NearHudMarker(double x, double y, double radius, double* marker_x = nullptr, double* marker_y = nullptr,
                   bool newest = false) {
  double at = 0.0;
  if (!reference::find_marker(x, y, radius, &at, newest)) return false;
  if (marker_x) *marker_x = at;
  (void)marker_y;
  return true;
}
bool g_game_menu = false;
bool GameMenuRecently() { return g_game_menu; }

struct RenderScale {
  float x = 1.0f, y = 1.0f;
};
struct Rect {
  int32_t left = 0, top = 0, right = 0, bottom = 0;
};
struct Viewport {
  float TopLeftX = 0, TopLeftY = 0, Width = 0, Height = 0, MinDepth = 0, MaxDepth = 1;
};
void PartitionOverlap(float*, bool) {}

struct Fetch {
  struct {
    uint32_t width = 0, height = 0;
  } size_2d;
  uint32_t format = 0;
};
struct Registers {
  uint32_t words[1 + 4 * 256] = {};
  Fetch texture;
  Fetch GetTextureFetch(uint32_t) const { return texture; }
  xenos::xe_gpu_vertex_fetch_t GetVertexFetch(uint32_t) const { return {}; }
  const uint32_t& operator[](uint32_t i) const { return words[i]; }
};
struct RegisterFile {
  uint32_t values[1] = {};
};
struct VertexBinding {
  uint32_t stride_words = 0, fetch_constant = 0;
};
struct Shader {
  uint32_t textures = 0;
  std::vector<VertexBinding> bindings;
  uint32_t GetUsedTextureMaskAfterTranslation() const { return textures; }
  uint64_t GetUcodeDataHash() const { return 0; }
  const std::vector<VertexBinding>& GetVertexBindings() const { return bindings; }
};
struct HostTarget {
  uint32_t guest_width = 0, guest_height = 0;
  RenderScale scale;
};
struct Profile {
  void Mark(int) {}
};
enum { kStepPlace };
std::atomic<int64_t> g_hide_crosshair_until{std::numeric_limits<int64_t>::max()};
template <typename... A>
void NoteRuleSkip(A&&...) {}

class DrawPath {
 public:
  struct Copy {
    uint32_t address = 0;
    const uint8_t* data = nullptr;
    uint32_t size = 0;
  };

  // DrawInternal's part: the place, then the viewport, the scissor and the bars.
  void place_draw(std::span<const Copy> copies, const HostTarget* sized, const reference::GuestRect& view,
                  const reference::GuestRect& cut, uint64_t vertex_hash, const Registers& regs,
                  const Shader* pixel_shader, reference::Result& out);

  bool aspect_box_ = false, hud_classify_ = true, hud_edges_ = false, hud_debug_ = false;
  float aspect_align_ = 0.5f, hud_scale_ = 1.0f, minimap_scale_ = 1.0f;
  uint32_t hud_sheet_w_ = 0, hud_sheet_h_ = 0, hud_sheet_format_ = 0;
  std::vector<uint8_t> vertex_constants_, vertex_registers_;
  RegisterFile* registers_ = nullptr;

#include "nxr_hud_state.inc"
};

#include "nxr_hud_classify.inc"

void DrawPath::place_draw(std::span<const Copy> copies, const HostTarget* sized, const reference::GuestRect& view,
                          const reference::GuestRect& cut, uint64_t vertex_hash, const Registers& regs,
                          const Shader* pixel_shader, reference::Result& out) {
  struct {
    uint64_t hash;
  } vertex_program{vertex_hash};
  struct {
    uint32_t xy_offset[2], xy_extent[2];
    float z_min, z_max, ndc_scale[3], ndc_offset[3];
  } viewport_info{{view.x, view.y}, {view.width, view.height}, 0.0f, 1.0f, {1, 1, 1}, {0, 0, 0}};
  struct {
    uint32_t offset[2], extent[2];
  } scissor{{cut.x, cut.y}, {cut.width, cut.height}};
  const bool terrain_overlap = false;
  Profile profile;
#include "nxr_hud_place.inc"
  using reference::Mode;
  const Mode modes[] = {Mode::kBox, Mode::kStretch, Mode::kExtendLeft, Mode::kExtendRight, Mode::kOversize, Mode::kPoint};
  out.place.mode = modes[int(place.mode)];
  out.place.align = place.align, out.place.anchor_x = place.anchor_x, out.place.anchor_y = place.anchor_y;
  out.place.lo = place.lo, out.place.hi = place.hi, out.place.y_lo = place.y_lo, out.place.y_hi = place.y_hi;
  out.place.point_x = place.point_x;
  out.placed.viewport = {viewport.TopLeftX, viewport.TopLeftY, viewport.Width, viewport.Height};
  out.placed.scissor = {scissor_rect.left, scissor_rect.top, scissor_rect.right, scissor_rect.bottom};
  if (oversize) {
    out.placed.bars_viewport = {stretched_viewport.TopLeftX, stretched_viewport.TopLeftY, stretched_viewport.Width,
                                stretched_viewport.Height};
  }
  out.placed.bar_count = bar_count;
  for (uint32_t i = 0; i < bar_count; ++i) {
    out.placed.bars[i] = {bars[i].left, bars[i].top, bars[i].right, bars[i].bottom};
  }
}

struct DrawState {
  bool depth_enable = false;
};
bool draw_with_crosshair_hidden(const DrawState& state, const Shader* pixel_shader, const Shader* vertex_shader,
                                const Registers& regs, const RegisterFile* registers_) {
#include "nxr_hud_crosshair.inc"
  return true;
}

DrawPath g_path;
RegisterFile g_registers;

}  // namespace

namespace reference {

void set_markers(const Marker* markers, uint32_t count) { g_markers.assign(markers, markers + count); }

bool find_marker(double x, double y, double radius, double* marker_x, bool newest) {
  const Marker* best = nullptr;
  double near = radius * radius;
  for (const Marker& m : g_markers) {
    const double dx = m.x - x, dy = m.y - y, d = dx * dx + dy * dy;
    if (d > near) continue;
    if (!newest) near = d;
    best = &m;  // the last noted, or the nearest
  }
  if (best) *marker_x = best->x;
  return best != nullptr;
}

void reset() { g_path = DrawPath(); }

Result place(const Draw& draw, const Settings& settings, const Target& target, const GuestRect& viewport,
             const GuestRect& scissor, bool indexed) {
  g_registers.values[rg::XE_GPU_REG_VGT_DRAW_INITIATOR] = draw.count << 16;
  g_path.registers_ = &g_registers;
  g_path.aspect_box_ = settings.box;
  g_path.hud_edges_ = settings.edges;
  g_path.hud_scale_ = settings.hud_scale;
  g_path.minimap_scale_ = settings.minimap_scale;
  g_path.vertex_constants_.clear();
  g_path.vertex_registers_.clear();
  for (uint32_t r = 0; draw.registers && r < 256; ++r) {
    if (!(draw.float_bitmap[r >> 6] >> (r & 63) & 1)) continue;
    const uint8_t* at = reinterpret_cast<const uint8_t*>(draw.registers + r * 4);
    g_path.vertex_constants_.insert(g_path.vertex_constants_.end(), at, at + 16);
    g_path.vertex_registers_.push_back(uint8_t(r));
  }
  std::vector<DrawPath::Copy> copies;
  if (draw.vertices) copies.push_back({0, draw.vertices, draw.size});
  if (indexed) copies.push_back({0, draw.vertices, 64});
  Registers regs;
  Shader pixel;
  pixel.textures = draw.sheet_width ? 5 : 0;  // the first of its two textures counts
  regs.texture.size_2d = {draw.sheet_width - 1, draw.sheet_height - 1};
  regs.texture.format = draw.sheet_format;
  HostTarget sized{target.width, target.height, {target.scale_x, target.scale_y}};
  Result out;
  g_path.place_draw(copies, &sized, viewport, scissor, draw.vertex_hash, regs, &pixel, out);
  return out;
}

void end_frame(bool game_menu) {
  g_game_menu = game_menu;
  g_path.EndHudFrame();
}
bool menu() { return g_path.hud_menu_; }
bool scope() { return g_path.hud_scope_; }

bool crosshair_drawn(const uint8_t* vertices, uint32_t stride_words, uint32_t count, const float* registers,
                     uint32_t sheet_width, uint32_t sheet_height, uint32_t sheet_format, bool depth_test) {
  Registers regs;
  std::memcpy(regs.words + 1, registers, 256 * 16);
  regs.texture.size_2d = {sheet_width - 1, sheet_height - 1};
  regs.texture.format = sheet_format;
  Shader pixel, vertex;
  pixel.textures = sheet_width ? 2 : 0;
  vertex.bindings.push_back({stride_words, 95});
  g_registers.values[rg::XE_GPU_REG_VGT_DRAW_INITIATOR] = count << 16;
  rex::system::g_kernel.held.at = vertices;
  return draw_with_crosshair_hidden({depth_test}, &pixel, &vertex, regs, &g_registers);
}

}  // namespace reference
