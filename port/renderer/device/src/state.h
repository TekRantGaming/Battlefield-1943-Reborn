// The native state of one Direct3D device (task T-0040).
//
// Every state has a name and one home here. There is no register file and no packet: a setter stores into a
// field and a draw reads the fields. A field keeps the encoding of the setter that stores it (the D3D state as
// the XDK packs it), so the draw decodes it once.
//
// Each field also says where the XDK's device kept it. Two things use that: the bridge, which mirrors a field
// there while the draws, clears and resolves are still the library's (until T-0041), and the observer.
#pragma once
#include <array>
#include <cstdint>
#include <type_traits>
#include <vector>

namespace bf::device {

template <uint32_t Offset>
struct Word {
  static constexpr uint32_t kOffset = Offset;
  uint32_t value = 0;
};

template <uint32_t Offset, uint32_t Count>
struct Words {
  static constexpr uint32_t kOffset = Offset;
  static constexpr uint32_t kCount = Count;
  std::array<uint32_t, Count> value{};
};

template <uint32_t Offset, uint32_t Count>
struct Bytes {
  static constexpr uint32_t kOffset = Offset;
  static constexpr uint32_t kCount = Count;
  std::array<uint8_t, Count> value{};
};

constexpr uint32_t kRenderTargets = 4;
constexpr uint32_t kDepthSurface = 4;  // its index in Targets::surface
constexpr uint32_t kSamplers = 26;
constexpr uint32_t kStreams = 16;
constexpr uint32_t kFetchSlots = 32;
constexpr uint32_t kShaderConstants = 256;  // vectors, for each stage
constexpr uint32_t kBoolLoopWords = 40;
constexpr uint32_t kClipPlanes = 6;

struct Targets {
  Words<12448, 5> surface;  // the color surfaces, then the depth surface
  Word<10368> surface_info;  // pitch and samples
  Words<10372, 5> info;      // color 0, depth, color 1 to 3
  Word<10684> multisample;
  Words<12036, 4> format_choice;
  Word<10460> color_mask;
  Words<11868, 4> color_write;  // as given
};

struct Blend {
  Word<11856> packed;   // both halves as given
  Word<10552> target0;  // what applies
  Words<10584, 3> target;  // of targets 1 to 3
  Words<10464, 4> factor;  // floats
  Word<10556> color_control;  // alpha test and alpha to mask
  Word<10500> alpha_reference;  // float
};

struct DepthStencil {
  Word<10548> control;
  Word<10560> early;  // the early depth word
  Word<10492> reference_back;  // reference, mask and write mask
  Word<10496> reference;
  Word<11884> depth_enable;  // as given
  Word<11888> stencil_enable;
};

struct Raster {
  Word<10568> control;  // cull, fill, offset enables, window offset
  Word<10564> clip_control;
  Word<10572> transform_control;
  Word<10680> line_control;
  Word<10688> vertex_control;
  Words<10692, 4> guard_band;  // floats
  Word<10596> point_size;
  Word<10600> point_limits;
  Word<10604> line_width;
  Word<10608> line_stipple;
  Word<11892> point_sprite;
  Words<11900, 3> point_given;   // size, smallest, largest: floats
  Words<10832, 4> depth_offset;  // front scale and offset, back scale and offset: floats
  Words<10848, 4> point_radius;  // floats
  Word<10752> sample_mask;
  Words<10272, 4 * kClipPlanes> clip_plane;  // floats
  Word<10420> clip_coherency;
};

struct View {
  Words<12656, 6> viewport;  // floats: x, y, width, height, min z, max z
  Word<12680> viewport_flag;
  Words<10504, 6> transform;  // floats: scale and offset of x, y and z
  Word<11864> scissor_enable;
  Words<12684, 4> scissor;         // as given
  Words<10436, 2> window_scissor;  // what applies
  Words<10424, 2> screen_scissor;
  Word<10432> window_offset;
};

struct Tessellation {
  Word<10616> control;
  Word<10620> maximum;  // float
  Word<10624> minimum;  // float
  Word<10628> reuse_depth;
  Word<10612> output_path;
  Words<10632, 9> grouping;
};

struct Programs {
  Word<12704> vertex_shader;
  Word<12700> pixel_shader;
  Word<11824> declaration;
  Word<10580> mode;  // color and depth, or depth only
  Words<10540, 2> wrapping;
  Words<10708, 2> constant_window;  // vertex, pixel
  Word<10764> program_size;
};

struct Geometry {
  Word<12444> indices;
  Words<12468, kStreams> buffer;
  Word<10444> maximum_index;
  Word<10448> minimum_index;
  Word<10456> restart_index;
  Word<10768> vertex_reuse;
  Word<10772> dealloc;
};

struct Samplers {
  Words<12552, kSamplers> texture;
  Bytes<11932, kSamplers> anisotropy;
  Bytes<11958, kSamplers> most_detailed;
  Bytes<11984, kSamplers> least_detailed;
  Bytes<12010, kSamplers> filter_mode;
};

// States that no setter changes after the device's start, kept so that a draw has all of them.
struct Fixed {
  Words<10392, 7> coherency_base;
  Word<10576> bin_id;
  Word<10668> multipass;
  Word<10672> visibility_query;
  Word<10676> enhance;
  Words<10716, 2> debug;
  Words<10724, 7> reserved;
  Words<10756, 2> reserved_after_mask;
  Word<10824> sample_count;
};

struct Options {
  Word<11860> packed;  // blend enable, separate alpha, early depth modes, present threshold
  Word<13596> present_interval;
  Word<23980> creation;
};

// What the GPU ownership path handed over since the last draw, in call order.
struct OwnershipEvent {
  enum Kind : uint32_t { kShaders, kConstants };
  Kind kind = kShaders;
  uint32_t vertex_shader = 0, pixel_shader = 0;  // kShaders
  uint32_t first = 0, count = 0, address = 0;    // kConstants: the vector of 512, how many, where they are
  bool has_bool_loop = false;
  std::array<uint32_t, kBoolLoopWords> bool_loop{};
};

// What a draw uses of the data that stays in guest memory: the values as they were last sent.
struct Sent {
  std::array<uint32_t, 6 * kFetchSlots> fetch{};
  std::array<uint32_t, 8 * kShaderConstants> constants{};  // the vertex stage's, then the pixel stage's
  std::array<uint32_t, kBoolLoopWords> bool_loop{};
  std::array<uint32_t, 4 * kClipPlanes> clip_plane{};
  uint32_t vertex_shader = 0, pixel_shader = 0, vertex_variant = 0;
  uint32_t mode = 0;
};

// Which parts of Sent were written since somebody last cleared this. The first group or slot is the top bit, as in
// the library's masks.
struct Written {
  uint64_t vertex = 0, pixel = 0;  // groups of four constants
  // Groups that a draw sent with the values they had. Whoever has all that Sent had before needs not hear of them.
  uint64_t same_vertex = 0, same_pixel = 0;
  uint32_t fetch = 0;              // slots
  uint32_t same_fetch = 0;         // slots whose vertex stream was set again as it was, so that nothing marked them
  bool bool_loop = false, clip_plane = false;

  // `count` words of the constants from word `first` on.
  void constants(uint32_t first, uint32_t count) {
    if (!count) return;
    uint32_t end = (first + count - 1) / 16;
    if (end > 127) end = 127;
    for (uint32_t group = first / 16; group <= end; ++group) {
      (group < 64 ? vertex : pixel) |= (uint64_t(1) << 63) >> (group & 63);
    }
  }
};

// The states that a setter stores or that follow from them: plain words, so that a copy or a comparison may take them
// as bytes.
struct Fields {
  uint32_t device = 0;  // the guest device's address. It keeps it for its whole life.
  Targets targets;
  Blend blend;
  DepthStencil depth;
  Raster raster;
  View view;
  Tessellation tessellation;
  Programs programs;
  Geometry geometry;
  Samplers samplers;
  Fixed fixed;
  Options options;
  bool early_depth_allowed = false;
  bool color_format_off_for_depth_only = false;
};
static_assert(std::is_trivially_copyable_v<Fields>);

struct State : Fields {
  std::vector<OwnershipEvent> ownership;
  uint32_t scratch = 0, scratch_bytes = 0, scratch_used = 0;  // guest memory for the engine's own writes
  Sent sent;
  Written written;
  // A list that the device ran kept fetch constants of its own, so whoever draws may have others than the device's words
  // say: every stream is sent. The game has no such list (docs/r2d/core.md, "What a draw does not send again").
  bool every_stream = false;

  void reset() {
    const uint32_t keep = device, base = scratch, bytes = scratch_bytes;
    *this = State();
    device = keep;
    scratch = base;
    scratch_bytes = bytes;
  }
};

// Calls f with every field of the state that has a place in the XDK's device.
template <class S, class F>
void visit(S& s, F&& f) {
  auto& t = s.targets;
  f(t.surface), f(t.surface_info), f(t.info), f(t.multisample), f(t.format_choice), f(t.color_mask);
  f(t.color_write);
  auto& b = s.blend;
  f(b.packed), f(b.target0), f(b.target), f(b.factor), f(b.color_control), f(b.alpha_reference);
  auto& d = s.depth;
  f(d.control), f(d.early), f(d.reference_back), f(d.reference), f(d.depth_enable), f(d.stencil_enable);
  auto& r = s.raster;
  f(r.control), f(r.clip_control), f(r.transform_control), f(r.line_control), f(r.vertex_control);
  f(r.guard_band), f(r.point_size), f(r.point_limits), f(r.line_width), f(r.line_stipple), f(r.point_sprite);
  f(r.point_given), f(r.depth_offset), f(r.point_radius), f(r.sample_mask), f(r.clip_plane), f(r.clip_coherency);
  auto& v = s.view;
  f(v.viewport), f(v.viewport_flag), f(v.transform), f(v.scissor_enable), f(v.scissor), f(v.window_scissor);
  f(v.screen_scissor), f(v.window_offset);
  auto& e = s.tessellation;
  f(e.control), f(e.maximum), f(e.minimum), f(e.reuse_depth), f(e.output_path), f(e.grouping);
  auto& p = s.programs;
  f(p.vertex_shader), f(p.pixel_shader), f(p.declaration), f(p.mode), f(p.wrapping), f(p.constant_window);
  f(p.program_size);
  auto& g = s.geometry;
  f(g.indices), f(g.buffer), f(g.maximum_index), f(g.minimum_index), f(g.restart_index), f(g.vertex_reuse);
  f(g.dealloc);
  auto& m = s.samplers;
  f(m.texture), f(m.anisotropy), f(m.most_detailed), f(m.least_detailed), f(m.filter_mode);
  auto& x = s.fixed;
  f(x.coherency_base), f(x.bin_id), f(x.multipass), f(x.visibility_query), f(x.enhance), f(x.debug);
  f(x.reserved), f(x.reserved_after_mask), f(x.sample_count);
  auto& o = s.options;
  f(o.packed), f(o.present_interval), f(o.creation);
}

// Calls f(offset, value, bytes) with every word or byte of the state that has a place in the XDK's device.
template <class S, class F>
void visit_values(S& s, F&& f) {
  visit(s, [&](auto& field) {
    if constexpr (requires { field.kCount; }) {
      const uint32_t size = sizeof(field.value[0]);
      for (uint32_t i = 0; i < field.kCount; ++i) f(field.kOffset + size * i, field.value[i], size);
    } else {
      f(field.kOffset, field.value, uint32_t(sizeof(field.value)));
    }
  });
}

}  // namespace bf::device
