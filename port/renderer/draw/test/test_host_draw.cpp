// The test of the recording of a draw (src/host_draw.cpp), on the GPU.
//
// Every piece a draw is made of has its own test against NativeXRenderer or the SDK. This one checks that HostDraws
// puts them together: that a draw of the native state reaches the image. A frame is a random run of draws into one
// color target, each a rectangle of its own color, then read back and compared, pixel by pixel, with a model that
// paints the rectangles in order inside their scissors.
//
// The shaders are the test's (shaders/draw_test.vert and .frag, compiled by run.py with our glslang), in the
// translator's layout, under analysis records of the test: the vertex shader reads its index as the translator does
// (the system constants' endian and base index) and its position from guest memory through vertex fetch constant 0;
// the pixel shader samples the texture of fetch constant 1 and reads a packed float constant of each stage. The
// translations are put into a prepared set under the keys ChooseModifications gives for the test's registers, so a
// draw whose registers reach the choice differently finds no translation.
//
// What a frame's draws cover, at random: triangle strips, auto indexed fans and quad lists (converted indices), lists
// of 16 bit guest indices (8 in 16) and of 32 bit ones (8 in 32) with a base vertex, fans of guest indices (converted
// from them); scissors; vertex and index data at new addresses or written again at old ones and announced; the
// texture written again and announced; the float constants of both stages; draws with no color written (not drawn)
// and with an empty scissor (not drawn). Checked besides the image: each draw's result, that a render pass is kept
// while nothing has to be recorded outside it, and that every pass the recorder ends is for work outside it.
//
// With --msaa 2 or 4 (task T-0222): host MSAA, the target of the output's size (here the surface's) with a twin of
// that many samples. Every draw must go into the twin, and the target is cleared through msaa_write and read through
// msaa_read, so the picture is the twin's samples averaged. The model then holds for every pixel that no edge of a
// rectangle crosses (all its samples alike); the pixels an edge crosses are counted, and those that differ from the
// model of one sample (a blend of the edge) must be some of them over the run.
// With --msaa 0 the number changes now and then between two draws of a frame (Targets::change_msaa): what was drawn
// before a change must still be in the picture.
//
// The reloads of task T-0232 (HostTextures::reload, NativeXRenderer's D160): each draw samples one of two textures,
// and a made up load hook writes a picture of its own over a texture's texels at its load when the test has given it
// one, as NativeXRenderer's patcher does. Now and then between draws the test changes a texture's picture (a new
// one, none, or the same) with its guest data unchanged and asks for a reload: by key, by HostTexture, from the hook's
// load of the other texture, or from the hook's next load of this one. The model says which draw loads which texture:
// a texture is loaded at the first draw that binds it after its guest data was written or a reload was asked for, and
// at no other draw. Checked: the hook is told exactly those loads, each with `base`, the guest bytes and `again`
// (asked for, loaded before, its data not written since), the other texture is not loaded, the image shows the hook's
// picture, and the counts of HostTextures agree with the model's.
//
// What the recorder keeps from draw to draw (docs/r2d/core.md, "What a draw looks at"): with an odd seed each draw says
// exactly what it changed (DrawCall::changes, by find_changes.h), so the pictures above are drawn with everything that is
// kept; with an even one it says nothing. With every other odd seed the recorder's own check is on
// (HostDraws::set_check_changes) and draws of random registers, programs, surfaces, constants and settings follow, each
// a step or two from the one before or back at an old state, with targets that go now and then, a small constant ring
// that fills, and a hook that changes the constants of some draws: no kept part may differ from what the draw would make
// anew, and a hook's constants are the ones uploaded. Then changes that are not said: both checks must find each.
//
// A pass with more targets than a draw has (HostDraws::set_wide_passes; one sample alone). Frames of draws that differ in
// what they draw into, one of two colors, one of two depths, a depth alone, with the depth test, the writing of depth, the
// stencil and blending on and off, in nearly the same order again and again, with clears that wait (Targets::clear_later)
// between them: drawn twice, each in a pass for its own targets and in passes for all. Every target must be the same, bit
// for bit, the depth and the stencil too, and there must be fewer passes.
//
// Not checked here: resolved textures and their barriers, point and rectangle lists (expanded in the translated vertex
// shader), the translations of the game.
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "other_card.h"
#include "../../device/src/state.h"
#include "../../shaders/modification.h"
#include "../src/blit.h"
#include "../src/find_changes.h"
#include "../src/host_draw.h"

using namespace bf::render;
using namespace bf::render::draw;
using bf::render::backend::Allocator;
using bf::render::backend::Device;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;

bool expect(bool ok, const std::string& what) {
  ++g_checks;
  if (!ok) {
    ++g_failures;
    if (g_failures <= 40) std::printf("FAIL %s\n", what.c_str());
  }
  return ok;
}

struct Rng {
  uint64_t s;
  explicit Rng(uint64_t seed) : s(seed * 0x9E3779B97F4A7C15ull ^ 0xD1B54A32D192ED03ull) { next(); }
  uint64_t next() {
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  uint32_t below(uint32_t n) { return n ? uint32_t(next() % n) : 0; }
};

uint32_t float_bits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}

std::vector<uint8_t> read_file(const char* path) {
  std::ifstream in(path, std::ios::binary);
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

constexpr uint32_t kMemoryBytes = 8u << 20;
constexpr uint32_t kWidth = 64, kHeight = 32;   // the surface, in guest pixels
constexpr uint32_t kTexture = 0x00100000;      // the first texture's two pages
constexpr uint32_t kTexture2 = 0x00104000;     // the second texture's two pages
constexpr uint32_t kArena = 0x00200000;        // vertex and index data from here
constexpr uint32_t kArenaEnd = 0x00700000;
constexpr uint32_t kOwnBytes = 512;           // vertices that come with their draw, after the arena
constexpr uint64_t kVertexHash = 0x7E57000000000001ull, kPixelHash = 0x7E57000000000002ull;
constexpr uint32_t kVertexFloat = 2, kPixelFloat = 5;  // the one float constant each stage reads
constexpr uint32_t kTextureFetch = 1;
// The random states have a second shader for each stage, the same code under a record that reads more constants. Its
// hash is the first's with this.
constexpr uint64_t kWide = 0x100;
constexpr uint32_t kSecondVertexFetch = 7;  // of the wide vertex shader, beside 0: in fetch slot 2

// The primitive types of VGT_DRAW_INITIATOR the test draws.
constexpr uint32_t kTriangleList = 4, kTriangleFan = 5, kTriangleStrip = 6, kQuadList = 13;

struct Memory {
  std::vector<uint8_t> bytes = std::vector<uint8_t>(kMemoryBytes);
  void be32(uint32_t address, uint32_t v) {
    bytes[address] = uint8_t(v >> 24), bytes[address + 1] = uint8_t(v >> 16);
    bytes[address + 2] = uint8_t(v >> 8), bytes[address + 3] = uint8_t(v);
  }
  void be16(uint32_t address, uint16_t v) {
    bytes[address] = uint8_t(v >> 8), bytes[address + 1] = uint8_t(v);
  }
};

// A rectangle a draw paints, in guest pixels, and its color.
struct Rect {
  float x0, y0, x1, y1;
  float color[4];
  uint32_t scissor[4];  // left, top, right, bottom in guest pixels
};

// The registers of the test's draws, as the native state keeps them.
void base_state(bf::device::State& s) {
  s.reset();
  s.programs.mode.value = 4;  // color and depth
  s.targets.surface_info.value = kWidth;  // pitch, 1x
  s.targets.info.value[0] = 0;  // color 0: EDRAM base 0, k_8_8_8_8
  s.targets.color_mask.value = 0xF;
  s.blend.target0.value = 0x00010001;  // one, zero, add for color and alpha: no blending
  s.depth.control.value = 0;
  s.raster.control.value = 0;           // no culling, solid
  s.raster.clip_control.value = 1u << 19;  // Direct3D's clip space
  s.raster.transform_control.value = 0x3F;  // the viewport scale and offset of x, y and z
  s.raster.vertex_control.value = 1;     // pixel centres at .5: no half pixel offset
  const float transform[6] = {kWidth / 2.0f, kWidth / 2.0f, -(kHeight / 2.0f), kHeight / 2.0f, 1.0f, 0.0f};
  for (uint32_t i = 0; i < 6; ++i) s.view.transform.value[i] = float_bits(transform[i]);
  s.view.screen_scissor.value[0] = 0;
  s.view.screen_scissor.value[1] = 8192u | (8192u << 16);
  s.geometry.maximum_index.value = 0xFFFFFF;
  s.geometry.minimum_index.value = 0;
  s.geometry.restart_index.value = 0xFFFF;
}

bf_shaders::ShaderAnalysis vertex_analysis(bool wide = false) {
  bf_shaders::ShaderAnalysis a;
  a.float_bitmap[0] = uint64_t(1) << kVertexFloat;
  a.float_count = 1;
  a.vertex_fetch_bitmap[0] = 1;
  if (wide) {
    a.float_bitmap[0] |= uint64_t(0xF) << 3 | uint64_t(1) << 63;
    a.float_bitmap[1] = 1;
    a.float_bitmap[3] = uint64_t(3) << 62;
    a.float_count = 9;
    a.vertex_fetch_bitmap[0] |= 1u << kSecondVertexFetch;
  }
  a.writes_interpolators = 1;
  a.register_static_address_bound = 1;
  return a;
}

bf_shaders::ShaderAnalysis pixel_analysis(bool wide = false) {
  bf_shaders::ShaderAnalysis a;
  a.float_bitmap[0] = uint64_t(1) << kPixelFloat;
  a.float_count = 1;
  if (wide) {
    a.float_bitmap[0] |= uint64_t(3) << 6;
    a.float_bitmap[2] = ~uint64_t(0);
    a.float_count = 67;
  }
  a.writes_color_targets = 1;
  a.register_static_address_bound = 1;
  return a;
}

constexpr uint32_t kProgramControl = 1u | (1u << 8);  // one register in each stage
constexpr uint32_t kContextMisc = 0;
constexpr uint32_t kInterpolatorControl = 0;

// Adds the test's translations under the keys of a draw of these registers and host vertex shader type.
void add_translations(bf_shaders::PreparedSet& set, const bf::device::State& s, uint32_t initiator,
                      const std::vector<uint8_t>& vs, const std::vector<uint8_t>& ps,
                      const uint32_t (&programs)[3] = {kProgramControl, kContextMisc, kInterpolatorControl},
                      const DrawOptions& options = DrawOptions()) {
  bf_shaders::DrawInputs in;
  in.param_gen_texel_centre = options.param_gen_texel_centre;
  in.nan_clip = options.nan_clip;
  in.regs.sq_program_cntl = programs[0];
  in.regs.sq_context_misc = programs[1];
  in.regs.sq_interpolator_cntl = programs[2];
  in.regs.pa_cl_clip_cntl = s.raster.clip_control.value;
  in.regs.vgt_draw_initiator = initiator;
  in.regs.rb_modecontrol = s.programs.mode.value;
  in.regs.rb_surface_info = s.targets.surface_info.value;
  in.regs.rb_colorcontrol = s.blend.color_control.value;
  in.regs.rb_color_mask = s.targets.color_mask.value;
  in.regs.rb_color_info[0] = s.targets.info.value[0];
  for (uint32_t i = 1; i < 4; ++i) in.regs.rb_color_info[i] = s.targets.info.value[i + 1];
  in.host_vertex_shader_type = 0;
  const bf_shaders::ShaderAnalysis va = vertex_analysis(), pa = pixel_analysis();
  const bf_shaders::DrawModifications m = bf_shaders::ChooseModifications(va, &pa, in);
  for (uint64_t wide : {uint64_t(0), kWide}) {
    set.Add({0, kVertexHash ^ wide, m.vertex}, vs);
    if (m.pixel_shader_used) set.Add({1, kPixelHash ^ wide, m.pixel}, ps);
  }
}

struct Frame {
  std::vector<Rect> rects;
};

class Test;

// The made up load hook of the reloads (task T-0232): Test::hook_load does the work.
class ReloadHook : public TextureLoadHook {
 public:
  explicit ReloadHook(Test& test) : test_(test) {}
  void load(GuestTextureLoad& load) override;

 private:
  Test& test_;
};

// A hook that changes the constants of the draws it wants: a vector of each stage and a word of the system constants.
// It keeps what it left.
class ConstantsHook : public DrawHook {
 public:
  uint32_t calls() const override { return kHookConstants; }
  bool changes_constants(const DrawHookInfo&, uint32_t stage, uint64_t) override { return wanted[stage]; }
  void constants(const DrawHookInfo&, DrawConstants& c) override {
    c.values[4 * (c.count - 1)] += 1.0f;
    if (system) c.system->soft_shadow[3][c.stage] = 1.0f + float(++calls_);
    values[c.stage].assign(c.values, c.values + 4 * c.count);
    left = *c.system;
    told = true;
  }

  bool wanted[2] = {}, system = false;
  bool told = false;  // of the last draw
  std::vector<float> values[2];
  SystemConstants left{};

 private:
  uint32_t calls_ = 0;
};

// A hook that is asked at each draw whether it wants to see it, and changes nothing.
class LookingHook : public DrawHook {
 public:
  uint32_t calls() const override { return kHookBefore | kHookAfter; }
  bool edits(const DrawHookInfo&) override { return ++asked, wants; }
  void before(const DrawHookInfo&, DrawEdit&) override { ++looked; }
  void after(VkCommandBuffer, const DrawHookInfo&, DrawResult) override { ++told; }

  bool wants = false;
  uint32_t asked = 0, looked = 0, told = 0;  // of the last draw
};

// One of the two textures the draws sample, in the model and in what the hook does.
struct Slot {
  uint32_t address = 0;
  float guest[4] = {};  // the color of its guest texels now
  float patch[4] = {};  // the hook's picture, when `patched`
  float image[4] = {};  // the color the model says its host image holds
  bool patched = false;
  bool loaded = false;   // loaded once: the model
  bool written = false;  // its guest data written and announced since its last load
  bool pending = false;  // a reload asked for since its last load
  int32_t ask = -1;      // the hook asks for a reload of this slot at this slot's next load
  // Known to the hook from the first load.
  bool has_key = false;
  bf::resources::TextureKey key{};
  uint64_t told = 0;      // loads the hook was told
  bool last_again = false;
};

class Test {
 public:
  Test(Device& device, Allocator& allocator, float scale, uint32_t seed, uint32_t msaa)
      : device_(device), allocator_(allocator), scale_(scale), msaa_(std::max(msaa, 1u)), changes_msaa_(msaa == 0),
        exact_(seed & 1), check_((seed & 3) == 1), in_front_(((seed >> 1) ^ uint32_t(scale)) & 1), rng_(seed) {}

  bool setup(const std::vector<uint8_t>& vs, const std::vector<uint8_t>& ps);
  void run(uint32_t frames);
  // Only with the recorder's check: draws of random states, and one that changes something and does not say so.
  bool checks() const { return check_; }
  void random_states(uint32_t rounds);
  // The same frames in passes for the targets of each draw, and in passes with more.
  void wide_passes(uint32_t frames);
  void teardown();
  // The hook's load (task T-0232).
  void hook_load(GuestTextureLoad& load);

 private:
  // Draws one rectangle (or a draw that draws nothing) and adds what it paints to the frame.
  void one_draw(VkCommandBuffer cmd, Frame& frame);
  // Writes the vertex (and index) data of a rectangle drawn as `kind` into guest memory, and makes its parts.
  void make_geometry(const Rect& r, uint32_t kind, std::vector<DrawPart>& parts);
  uint32_t take(uint32_t bytes) {
    if (arena_ + bytes > kArenaEnd) arena_ = kArena;
    const uint32_t at = arena_;
    arena_ += (bytes + 255) & ~255u;
    return at;
  }
  void write_texture(uint32_t slot, float color[4]);
  // Changes a texture's picture with its guest data unchanged and asks for a reload (task T-0232).
  void repatch();
  bool check(const Frame& frame, const uint8_t* pixels, uint32_t number);
  DrawCall call_of(const DrawPart& part);
  // The draw, with exactly what it changed (exact_) or with nothing said.
  DrawResult draw(VkCommandBuffer cmd, DrawCall& call);
  bool submit(VkCommandBuffer cmd);
  // Another number of samples from here on, in the middle of a frame. False: the submit failed.
  bool change_msaa(VkCommandBuffer& cmd);
  uint64_t give(VkCommandBuffer cmd);  // submits it, with what goes in front of it

  Device& device_;
  Allocator& allocator_;
  float scale_;
  uint32_t msaa_ = 1;
  const bool changes_msaa_;
  uint64_t msaa_changes_ = 0;
  const bool exact_, check_;
  const bool in_front_;  // the vertices and indices are copied in front of the submit where no draw used the memory
  ChangeFinder finder_;
  Blitter blitter_;
  uint64_t edge_pixels_ = 0, blended_ = 0, multisampled_ = 0, drawn_frames_ = 0, asked_new_ = 0;
  Rng rng_;
  Memory memory_;
  bf_shaders::PreparedSet set_;
  Pipelines pipelines_;
  Primitives primitives_;
  Geometry geometry_;
  Targets targets_;
  ConstantBuffers constants_;
  HostTextures textures_;
  Samplers samplers_;
  TextureSets sets_;
  TextureBindings bindings_;
  TextureViews views_;
  bf::resources::DirtyRanges dirty_;
  bf::resources::BufferUploads uploads_{dirty_};
  HostDraws draws_;
  backend::CommandPool commands_;
  VkCommandBuffer front_ = VK_NULL_HANDLE;  // what goes in front of the next submit, with in_front_
  uint64_t submits_in_front_ = 0, changes_with_front_ = 0;  // that had one, and changes of the samples among them
  bf::device::State state_;
  GuestSurface surface_{};
  Slot slots_[2];
  ReloadHook hook_{*this};
  uint32_t arena_ = kArena;
  // Old vertex and index data that a draw may write again at the same place.
  struct Old {
    uint32_t address, bytes;
  };
  std::vector<Old> old_vertices_, old_indices_;
  // Memory for vertices that come with their draw (DrawCall::own_vertices), taken from its start again and again.
  uint32_t own_used_ = 0;
  DrawCall::OwnVertices own_;  // of the geometry made last
  uint64_t own_serial_ = 0;
  std::vector<uint8_t> vs_, ps_;
  // The last draw's geometry: drawn again as it is, nothing to copy, with new constants and scissor.
  struct Repeat {
    bool valid = false;
    Rect rect;
    uint32_t fetch[2];
    std::vector<DrawPart> parts;
    DrawCall::OwnVertices own;
  } repeat_;
  uint64_t counts_[uint32_t(DrawResult::kCount)] = {};
  uint64_t frame_number_ = 0, kinds_[8] = {}, rewritten_ = 0, texture_writes_ = 0, kept_ = 0;
  // The reloads: asked by key, by HostTexture, from the other texture's load, from its own load; the model's loads
  // and those of them that are `again`; reloads asked successfully in all.
  uint64_t asks_[4] = {}, model_loads_ = 0, model_again_ = 0, model_reloads_asked_ = 0;
};

void ReloadHook::load(GuestTextureLoad& load) { test_.hook_load(load); }

void Test::hook_load(GuestTextureLoad& load) {
  Slot* slot = nullptr;
  for (Slot& s : slots_) {
    if (load.texture && load.texture->ranges.base_address == s.address) slot = &s;
  }
  if (!expect(slot != nullptr, "a load of a texture the test does not know")) return;
  ++slot->told;
  slot->last_again = load.again;
  slot->key = load.texture->key;
  slot->has_key = true;
  expect(load.base, "a load told without its base");
  // The guest bytes of the base as they are now: guest memory itself.
  expect(load.guest_base == memory_.bytes.data() + slot->address && load.guest_base_size >= 16,
         "the guest base bytes of a load");
  if (slot->patched) {
    // The hook's picture over level 0 (k_8_8_8_8 is R8G8B8A8 on the host: R, G, B, A in each texel's bytes).
    if (expect(load.levels && !load.levels->empty() && load.levels->front().level == 0 &&
                   load.levels->front().data.size() % 4 == 0,
               "the texels of a load")) {
      std::vector<uint8_t>& data = load.levels->front().data;
      for (size_t i = 0; i < data.size(); i += 4) {
        for (uint32_t c = 0; c < 4; ++c) data[i + c] = uint8_t(std::lround(slot->patch[c] * 255.0f));
      }
    }
  }
  if (slot->ask >= 0) {
    Slot& target = slots_[slot->ask];
    slot->ask = -1;
    // A slot the hook has not seen loaded has no texture yet, or one never tried: it loads at its next binding anyway.
    if (target.has_key) expect(textures_.reload(target.key), "a reload asked from a load");
  }
}

bool Test::setup(const std::vector<uint8_t>& vs, const std::vector<uint8_t>& ps) {
  vs_ = vs;
  ps_ = ps;
  std::string error;
  set_.AddAnalysis({0, kVertexHash}, vertex_analysis());
  set_.AddAnalysis({1, kPixelHash}, pixel_analysis());
  set_.AddAnalysis({0, kVertexHash ^ kWide}, vertex_analysis(true));
  set_.AddAnalysis({1, kPixelHash ^ kWide}, pixel_analysis(true));
  GeometryConfig gc;
  gc.guest_bytes = kMemoryBytes;
  RenderScale render;
  render.x = render.y = scale_;
  const uint32_t parts = Geometry::memory_parts(device_.properties.limits.maxStorageBufferRange);
  bool ok = expect(pipelines_.create(device_, &error, 0, parts), "Pipelines::create: " + error) &&
            expect(geometry_.create(device_, allocator_, device_.graphics, primitives_, gc, &error),
                   "Geometry::create: " + error) &&
            expect(targets_.create(device_, allocator_, render, &error), "Targets::create: " + error) &&
            expect(constants_.create(device_, allocator_, device_.graphics, pipelines_.constants_layout(), 4u << 20,
                                     &error),
                   "ConstantBuffers::create: " + error) &&
            expect(textures_.create(device_, allocator_, device_.graphics, HostTexturesConfig(), &error),
                   "HostTextures::create: " + error) &&
            expect(samplers_.create(device_, &error), "Samplers::create: " + error) &&
            expect(sets_.create(device_, device_.graphics, &error), "TextureSets::create: " + error) &&
            expect(commands_.create(device_, device_.graphics), "command pool");
  if (!ok) return false;
  if (in_front_) {
    geometry_.set_front([this] {
      if (!front_) front_ = commands_.begin();
      return front_;
    });
  }
  if (msaa_ > 1 || changes_msaa_) {
    if (!expect(blitter_.create(device_, device_.graphics, &error), "Blitter::create: " + error)) return false;
    MsaaConfig msaa;
    msaa.samples = msaa_;
    msaa.output_width = kWidth;
    msaa.output_height = kHeight;
    targets_.set_msaa(msaa, &blitter_);
  }
  bindings_.init(&textures_, device_.features.texture_compression_bc);
  textures_.add_load_hook(&hook_);
  // A key with no texture: nothing to load again.
  bf::resources::TextureKey none{};
  none.base_page = 0x777;
  expect(!textures_.reload(none) && textures_.stats().reloads_asked == 0, "a reload of a key with no texture");
  views_.init(&bindings_, nullptr);
  DrawResources r;
  r.device = &device_;
  r.set = &set_;
  r.pipelines = &pipelines_;
  r.primitives = &primitives_;
  r.geometry = &geometry_;
  r.targets = &targets_;
  r.constants = &constants_;
  r.bindings = &bindings_;
  r.views = &views_;
  r.textures = &textures_;
  r.samplers = &samplers_;
  r.sets = &sets_;
  r.dirty = &dirty_;
  r.uploads = &uploads_;
  r.memory = {memory_.bytes.data(), memory_.bytes.size()};
  DrawOptions options;
  options.system.resolution_scaled = scale_ != 1.0f;
  if (!expect(draws_.create(r, options, &error), "HostDraws::create: " + error)) return false;
  draws_.set_check_changes(check_);

  base_state(state_);
  surface_ = read_surface(0x1000, false, kWidth, 0, ((kWidth - 1) << 18) | ((kHeight - 1) << 3));
  // The textures: 2 by 2 linear k_8_8_8_8 in 8 in 32 at kTexture and kTexture2, sampled at their nearest texel.
  // Each draw puts the base page of one of them into the fetch constant.
  uint32_t* t = &state_.sent.fetch[6 * kTextureFetch];
  t[0] = 2u | (1u << 22);                       // a texture, pitch 32 texels, linear
  t[1] = 6u | (2u << 6) | (kTexture & ~0xFFFu);  // k_8_8_8_8, 8 in 32, the base page
  t[2] = 1u | (1u << 13);                       // 2 by 2
  t[3] = 0x688u << 1;                           // the swizzle RGBA
  t[4] = 0;
  t[5] = 1u << 9;                               // 2D
  slots_[0].address = kTexture;
  slots_[1].address = kTexture2;
  float color[4] = {0.25f, 0.5f, 0.75f, 1.0f};
  write_texture(0, color);
  float color2[4] = {0.75f, 0.25f, 0.5f, 1.0f};
  write_texture(1, color2);
  return true;
}

void Test::write_texture(uint32_t index, float color[4]) {
  // Each texel's word, in guest order for 8 in 32: the host reads it back as R, G, B, A in its bytes.
  Slot& slot = slots_[index];
  uint32_t word = 0;
  for (uint32_t c = 0; c < 4; ++c) {
    const uint32_t v = uint32_t(std::lround(color[c] * 255.0f));
    slot.guest[c] = float(v) / 255.0f;
    word |= v << (8 * c);
  }
  for (uint32_t a = slot.address; a < slot.address + 0x2000; a += 4) memory_.be32(a, word);
  dirty_.announce(slot.address, 0x2000, bf::resources::Source::kTextureUnlock);
  slot.written = true;
}

void Test::repatch() {
  const uint32_t index = rng_.below(2);
  Slot& slot = slots_[index];
  // A new picture, none, or the same one: the guest data stays as it is.
  switch (rng_.below(3)) {
    case 0:
      slot.patched = true;
      for (float& c : slot.patch) c = float(rng_.below(256)) / 255.0f;
      break;
    case 1: slot.patched = false; break;
    default: break;
  }
  const uint32_t how = rng_.below(4);
  ++asks_[how];
  switch (how) {
    case 0: {
      // By key, between draws. Only a texture made by a binding is found.
      const bool found = textures_.reload(slot.key);
      expect(found == slot.loaded, "a reload by key between draws");
      if (found) {
        slot.pending = true;
        ++model_reloads_asked_;
      }
      break;
    }
    case 1:
      // By HostTexture, between draws.
      if (slot.loaded) {
        HostTexture* texture = textures_.find_or_create(slot.key);
        if (expect(texture != nullptr, "the texture of a reload")) {
          textures_.reload(*texture);
          slot.pending = true;
          ++model_reloads_asked_;
        }
      }
      break;
    case 2: slots_[index ^ 1].ask = int32_t(index); break;  // from the hook's next load of the other texture
    default: slot.ask = int32_t(index); break;               // from the hook's next load of this one
  }
}

void Test::make_geometry(const Rect& r, uint32_t kind, std::vector<DrawPart>& parts) {
  bf::device::State& s = state_;
  // The corners in clip space: top left, top right, bottom left, bottom right.
  auto clip_x = [](float x) { return (x - kWidth / 2.0f) / (kWidth / 2.0f); };
  auto clip_y = [](float y) { return (y - kHeight / 2.0f) / -(kHeight / 2.0f); };
  const float corners[4][2] = {{clip_x(r.x0), clip_y(r.y0)}, {clip_x(r.x1), clip_y(r.y0)},
                               {clip_x(r.x0), clip_y(r.y1)}, {clip_x(r.x1), clip_y(r.y1)}};
  ++kinds_[kind];
  // The vertex order of each kind, as corners, and its indices.
  std::vector<uint32_t> order, indices;
  uint32_t type = kTriangleStrip, base_vertex = 0;
  bool indexed = false, index32 = false;
  switch (kind) {
    case 0: order = {0, 1, 2, 3}; break;  // strip
    case 1: order = {0, 1, 3, 2}, type = kTriangleFan; break;  // fan: converted
    case 2: order = {0, 1, 3, 2}, type = kQuadList; break;     // quad list: converted
    case 3: order = {0, 1, 2, 3}, indices = {0, 1, 2, 2, 1, 3}, type = kTriangleList, indexed = true; break;
    case 4:
      order = {0, 1, 2, 3}, indices = {0, 1, 2, 2, 1, 3}, type = kTriangleList, indexed = index32 = true;
      base_vertex = 1 + rng_.below(5);
      break;
    case 5: order = {0, 1, 3, 2}, indices = {0, 1, 2, 3}, type = kTriangleFan, indexed = true; break;  // converted
    default: order = {3, 2, 1, 0}, indices = {3, 2, 1, 0}, type = kTriangleStrip, indexed = true; break;
  }
  // Vertex data: at a new place, or written again where an earlier draw's was and announced.
  const uint32_t vertex_count = base_vertex + 4;
  const uint32_t vertex_bytes = vertex_count * 16;
  uint32_t vertices = 0;
  for (const Old& o : old_vertices_) {
    if (o.bytes == vertex_bytes && rng_.below(4) == 0) {
      vertices = o.address;
      break;
    }
  }
  // Or with the draw alone: nobody announces them, and the place of an earlier draw's comes again in the same submit.
  own_ = {};
  if (rng_.below(3) == 0) {
    if (own_used_ + vertex_bytes > kOwnBytes) own_used_ = 0;
    vertices = kArenaEnd + own_used_;
    own_used_ += (vertex_bytes + 15) & ~15u;
    own_ = {vertices, vertices + vertex_bytes, ++own_serial_};
  }
  const bool rewrite = vertices != 0 && !own_.serial;
  if (!vertices) {
    vertices = take(vertex_bytes);
    old_vertices_.push_back({vertices, vertex_bytes});
    if (old_vertices_.size() > 64) old_vertices_.erase(old_vertices_.begin());
  }
  for (uint32_t i = 0; i < vertex_count; ++i) {
    const uint32_t corner = order[i < base_vertex ? 0 : i - base_vertex];
    const float p[4] = {corners[corner][0], corners[corner][1], 0.5f, 1.0f};
    for (uint32_t c = 0; c < 4; ++c) memory_.be32(vertices + 16 * i + 4 * c, float_bits(p[c]));
  }
  if (rewrite) {
    dirty_.announce(vertices, vertex_bytes, bf::resources::Source::kFlushCpuRange);
    ++rewritten_;
  }
  s.sent.fetch[0] = vertices | 3u;                   // a vertex fetch at that address
  s.sent.fetch[1] = 2u | ((vertex_bytes / 4) << 2);  // 8 in 32, its size in words

  if (indexed) {
    const uint32_t index_bytes = uint32_t(indices.size()) * (index32 ? 4 : 2);
    uint32_t at = 0;
    for (const Old& o : old_indices_) {
      if (o.bytes == index_bytes && rng_.below(4) == 0) {
        at = o.address;
        break;
      }
    }
    const bool again = at != 0;
    if (!at) {
      at = take(index_bytes);
      old_indices_.push_back({at, index_bytes});
      if (old_indices_.size() > 64) old_indices_.erase(old_indices_.begin());
    }
    for (size_t i = 0; i < indices.size(); ++i) {
      if (index32) {
        memory_.be32(at + 4 * uint32_t(i), indices[i]);
      } else {
        memory_.be16(at + 2 * uint32_t(i), uint16_t(indices[i]));
      }
    }
    if (again) dirty_.announce(at, index_bytes, bf::resources::Source::kFlushCpuRange);
    IndexBufferView view;
    // Bit 31: 32 bit indices; bits 29 and 30: the swap, 8 in 32 for them and 8 in 16 for the 16 bit ones.
    view.common = index32 ? (1u << 31) | (2u << 29) : (1u << 29);
    view.address = at;
    expect(split_indexed(type, base_vertex, 0, uint32_t(indices.size()), view, parts) == SplitFault::kNone,
           "split_indexed");
  } else {
    expect(split_vertices(type, 0, 4, parts) == SplitFault::kNone, "split_vertices");
  }
  repeat_.valid = true;
  repeat_.rect = r;
  repeat_.fetch[0] = s.sent.fetch[0];
  repeat_.fetch[1] = s.sent.fetch[1];
  repeat_.parts = parts;
  repeat_.own = own_;
}

DrawCall Test::call_of(const DrawPart& part) {
  DrawCall call;
  call.state = &state_;
  call.part = part;
  call.program_control = kProgramControl;
  call.context_misc = kContextMisc;
  call.interpolator_control = kInterpolatorControl;
  call.vertex_hash = kVertexHash;
  call.pixel_hash = kPixelHash;
  call.pixel_loaded = true;
  call.surfaces[0] = surface_;
  call.frame = frame_number_;
  call.own_vertices = own_;
  return call;
}

DrawResult Test::draw(VkCommandBuffer cmd, DrawCall& call) {
  DrawChanges changes;
  if (exact_) {
    changes = finder_.find(call);
    call.changes = &changes;
  }
  const DrawResult result = draws_.draw(cmd, call);
  call.changes = nullptr;
  return result;
}

uint64_t Test::give(VkCommandBuffer cmd) {
  submits_in_front_ += front_ != VK_NULL_HANDLE;
  geometry_.close_front(front_);
  const uint64_t point = commands_.submit(cmd, nullptr, 0, nullptr, 0, front_);
  front_ = VK_NULL_HANDLE;
  if (!expect(point != 0, "submit")) return 0;
  draws_.submitted(point);
  blitter_.close(point);
  return point;
}

bool Test::submit(VkCommandBuffer cmd) {
  draws_.end_pass(cmd);
  const uint64_t point = give(cmd);
  if (!point) return false;
  if (!expect(device_.graphics.wait(point), "the frame's submit")) return false;
  primitives_.end_frame();
  geometry_.end_frame();
  return true;
}

bool Test::change_msaa(VkCommandBuffer& cmd) {
  draws_.end_pass(cmd);
  targets_.msaa_settle(cmd);
  changes_with_front_ += front_ != VK_NULL_HANDLE;
  const uint64_t point = give(cmd);
  if (!point) return false;
  const uint32_t before = msaa_;
  msaa_ = 1u << rng_.below(3);
  targets_.change_msaa(msaa_, device_.graphics, point);
  msaa_changes_ += msaa_ != before;
  cmd = commands_.begin();
  const Target* target = targets_.get(surface_);
  return expect(target && bool(target->msaa) == (msaa_ > 1) && target->msaa_samples == msaa_ && !target->single_stale &&
                    (msaa_ == 1 || before == msaa_ || target->msaa_stale),
                "the target's twin after a change");
}

void Test::one_draw(VkCommandBuffer cmd, Frame& frame) {
  bf::device::State& s = state_;
  // A rectangle at fractions of .3 and .7 of a guest pixel: no pixel centre is near an edge at scales 1 and 2.
  auto edge = [&](uint32_t limit) { return float(rng_.below(limit)) + (rng_.below(2) ? 0.3f : 0.7f); };
  Rect r;
  r.x0 = edge(kWidth - 8), r.y0 = edge(kHeight - 6);
  r.x1 = std::min(r.x0 + 1.0f + float(rng_.below(24)), float(kWidth) + 0.3f);
  r.y1 = std::min(r.y0 + 1.0f + float(rng_.below(12)), float(kHeight) + 0.3f);
  // The texture this draw samples.
  const uint32_t bound = rng_.below(2);
  Slot& slot = slots_[bound];
  uint32_t* t = &s.sent.fetch[6 * kTextureFetch];
  t[1] = (t[1] & 0xFFFu) | (slot.address & ~0xFFFu);
  // The model: the draw loads the texture when it was never loaded, its guest data was written or a reload was asked
  // for since its last load; the hook then writes its picture, if it has one, over the guest texels.
  const bool loads = !slot.loaded || slot.written || slot.pending;
  float image[4];
  for (uint32_t c = 0; c < 4; ++c) image[c] = loads ? (slot.patched ? slot.patch[c] : slot.guest[c]) : slot.image[c];
  // The colors: the vertex stage's constant, the pixel stage's factor.
  float v[4];
  for (float& c : v) c = float(rng_.below(128)) / 255.0f;
  const float factors[3] = {0.25f, 0.5f, 1.0f};
  const float k = factors[rng_.below(3)];
  for (uint32_t c = 0; c < 4; ++c) {
    s.sent.constants[4 * kVertexFloat + c] = float_bits(v[c]);
    r.color[c] = std::min(1.0f, image[c] * k + v[c]);
  }
  s.sent.constants[4 * bf::device::kShaderConstants + 4 * kPixelFloat] = float_bits(k);
  // The scissor: the whole surface, or a part of it.
  uint32_t sc[4] = {0, 0, kWidth, kHeight};
  if (rng_.below(3) == 0) {
    sc[0] = rng_.below(kWidth / 2), sc[1] = rng_.below(kHeight / 2);
    sc[2] = sc[0] + 1 + rng_.below(kWidth / 2), sc[3] = sc[1] + 1 + rng_.below(kHeight / 2);
  }
  const bool empty_scissor = rng_.below(20) == 0;
  if (empty_scissor) sc[2] = sc[0];
  for (uint32_t i = 0; i < 4; ++i) r.scissor[i] = sc[i];
  s.view.window_scissor.value[0] = sc[0] | (sc[1] << 16) | (1u << 31);  // the window offset off
  s.view.window_scissor.value[1] = sc[2] | (sc[3] << 16);
  const bool no_color = rng_.below(20) == 0;
  s.targets.color_mask.value = no_color ? 0 : 0xF;

  // Now and then the last draw again, on the same data (no copy, so its render pass is kept).
  std::vector<DrawPart> parts;
  uint32_t kind = 7;
  if (repeat_.valid && rng_.below(3) == 0) {
    r.x0 = repeat_.rect.x0, r.y0 = repeat_.rect.y0, r.x1 = repeat_.rect.x1, r.y1 = repeat_.rect.y1;
    s.sent.fetch[0] = repeat_.fetch[0];
    s.sent.fetch[1] = repeat_.fetch[1];
    parts = repeat_.parts;
    own_ = repeat_.own;
    ++kinds_[kind];
  } else {
    kind = rng_.below(7);
    make_geometry(r, kind, parts);
  }
  for (const DrawPart& part : parts) add_translations(set_, s, part.draw.initiator, vs_, ps_);

  const bool pass_before = draws_.pass_open();
  for (const DrawPart& part : parts) {
    DrawCall call = call_of(part);
    const uint64_t told_before[2] = {slots_[0].told, slots_[1].told};
    const int32_t ask_before = slot.ask;
    // Asked for ahead, the draw then finds its pipeline there; one with no target has none.
    const uint32_t pipelines_before = pipelines_.new_count();
    const bool asked = draws_.ask(call);
    const uint32_t pipelines_asked = pipelines_.new_count();
    asked_new_ += pipelines_asked - pipelines_before;
    expect(asked == !no_color, "a draw that has targets has a pipeline to ask for");
    const DrawResult result = draw(cmd, call);
    expect(pipelines_.new_count() == pipelines_asked, "a draw that was asked for ahead begins no other pipeline");
    ++counts_[uint32_t(result)];
    const DrawResult want = no_color ? DrawResult::kNoTargets
                            : empty_scissor ? DrawResult::kEmptyScissor
                                            : DrawResult::kDrawn;
    expect(result == want, std::string("draw of kind ") + std::to_string(kind) + ": " + draw_result_name(result) +
                               ", expected " + draw_result_name(want));
    // Task T-0232: the loads of this draw part. Only a drawn draw loads its textures (step 8), and only the bound one.
    const bool load_now = result == DrawResult::kDrawn && (!slot.loaded || slot.written || slot.pending);
    expect(slot.told - told_before[bound] == (load_now ? 1u : 0u),
           "frame " + std::to_string(frame_number_) + ": texture " + std::to_string(bound) + " told " +
               std::to_string(slot.told - told_before[bound]) + " loads, the model gives " +
               std::to_string(load_now ? 1 : 0));
    expect(slots_[bound ^ 1].told == told_before[bound ^ 1], "a load of the texture not bound");
    if (load_now) {
      const bool again = slot.pending && slot.loaded && !slot.written;
      expect(slot.last_again == again, "frame " + std::to_string(frame_number_) + ": a load told again " +
                                           std::to_string(slot.last_again) + ", the model gives " +
                                           std::to_string(again));
      ++model_loads_;
      if (again) ++model_again_;
      for (uint32_t c = 0; c < 4; ++c) slot.image[c] = image[c];
      slot.loaded = true;
      slot.written = slot.pending = false;
      // The hook asked at this load (and cleared the ask): a reload of that texture at its next binding, when it has
      // a texture. Asked for this texture itself, it is loaded once more.
      if (ask_before >= 0 && slots_[ask_before].loaded) {
        slots_[ask_before].pending = true;
        ++model_reloads_asked_;
      }
    }
    if (result != DrawResult::kDrawn) continue;
    const HostDraws::Last& last = draws_.last();
    expect(last.samples == msaa_, "a draw into the twin when there is one");
    multisampled_ += last.samples > 1;
    // A pass is begun only for the first draw into the target or after work outside the pass.
    expect(last.new_pass == (!pass_before || last.outside),
           "draw of kind " + std::to_string(kind) + ": a new pass " + std::to_string(last.new_pass) +
               " with a pass open before " + std::to_string(pass_before) + " and work outside " +
               std::to_string(last.outside));
    if (!last.new_pass) ++kept_;
    frame.rects.push_back(r);
  }
}

bool Test::check(const Frame& frame, const uint8_t* pixels, uint32_t number) {
  const uint32_t w = uint32_t(std::lround(kWidth * scale_)), h = uint32_t(std::lround(kHeight * scale_));
  std::vector<float> model(size_t(w) * h * 4, 0.0f);
  RenderScale scale;
  scale.x = scale.y = scale_;
  for (const Rect& r : frame.rects) {
    const int32_t sl = scale.host_x(r.scissor[0]), st = scale.host_y(r.scissor[1]);
    const int32_t sr = scale.host_x(r.scissor[2]), sb = scale.host_y(r.scissor[3]);
    for (uint32_t y = 0; y < h; ++y) {
      const float cy = (float(y) + 0.5f) / scale_;
      if (!(cy > r.y0 && cy < r.y1) || int32_t(y) < st || int32_t(y) >= sb) continue;
      for (uint32_t x = 0; x < w; ++x) {
        const float cx = (float(x) + 0.5f) / scale_;
        if (!(cx > r.x0 && cx < r.x1) || int32_t(x) < sl || int32_t(x) >= sr) continue;
        for (uint32_t c = 0; c < 4; ++c) model[(size_t(y) * w + x) * 4 + c] = r.color[c];
      }
    }
  }
  // With MSAA, the pixels an edge of a rectangle crosses (inside its scissor) are not in the model.
  std::vector<uint8_t> edge(size_t(w) * h, 0);
  if (msaa_ > 1 || changes_msaa_) {
    for (const Rect& r : frame.rects) {
      const int32_t sl = scale.host_x(r.scissor[0]), st = scale.host_y(r.scissor[1]);
      const int32_t sr = scale.host_x(r.scissor[2]), sb = scale.host_y(r.scissor[3]);
      const int32_t ex[2] = {int32_t(std::floor(r.x0 * scale_)), int32_t(std::floor(r.x1 * scale_))};
      const int32_t ey[2] = {int32_t(std::floor(r.y0 * scale_)), int32_t(std::floor(r.y1 * scale_))};
      for (uint32_t y = 0; y < h; ++y) {
        for (uint32_t x = 0; x < w; ++x) {
          if (int32_t(x) < sl || int32_t(x) >= sr || int32_t(y) < st || int32_t(y) >= sb) continue;
          const bool in_x = int32_t(x) >= ex[0] && int32_t(x) <= ex[1];
          const bool in_y = int32_t(y) >= ey[0] && int32_t(y) <= ey[1];
          if ((in_x && (int32_t(y) == ey[0] || int32_t(y) == ey[1])) ||
              (in_y && (int32_t(x) == ex[0] || int32_t(x) == ex[1]))) {
            edge[size_t(y) * w + x] = 1;
          }
        }
      }
    }
  }
  uint32_t bad = 0;
  for (uint32_t i = 0; i < w * h; ++i) {
    if (edge[i]) {
      ++edge_pixels_;
      for (uint32_t c = 0; c < 4; ++c) {
        if (pixels[size_t(i) * 4 + c] != uint8_t(std::lround(model[size_t(i) * 4 + c] * 255.0f))) {
          ++blended_;
          break;
        }
      }
      continue;
    }
    for (uint32_t c = 0; c < 4; ++c) {
      const int32_t want = int32_t(std::lround(model[size_t(i) * 4 + c] * 255.0f));
      const int32_t got = pixels[size_t(i) * 4 + c];
      if (std::abs(got - want) > 1) {
        if (++bad <= 4) {
          expect(false, "frame " + std::to_string(number) + " pixel " + std::to_string(i % w) + ", " +
                            std::to_string(i / w) + " component " + std::to_string(c) + ": " + std::to_string(got) +
                            ", the model gives " + std::to_string(want));
        }
        break;
      }
    }
  }
  return expect(bad == 0, "frame " + std::to_string(number) + ": " + std::to_string(bad) + " pixels differ");
}

void Test::run(uint32_t frames) {
  const auto& fn = device_.fn;
  const uint32_t w = uint32_t(std::lround(kWidth * scale_)), h = uint32_t(std::lround(kHeight * scale_));
  backend::Buffer back;
  if (!expect(allocator_.make_buffer(VkDeviceSize(w) * h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                     backend::MemoryUse::kReadback, back) &&
                  back.data(),
              "the readback buffer")) {
    return;
  }
  uint64_t passes = 0, breaks = 0;
  for (uint32_t f = 0; f < frames; ++f) {
    ++frame_number_;
    if (f && rng_.below(3) == 0) {
      float color[4];
      for (float& c : color) c = float(rng_.below(256)) / 255.0f;
      write_texture(rng_.below(2), color);
      ++texture_writes_;
    }
    Frame frame;
    VkCommandBuffer cmd = commands_.begin();
    Target* target = targets_.get(surface_);
    if (!expect(target != nullptr && target->width == w && target->height == h, "the target")) break;
    if (!expect(msaa_ == 1 || (target->msaa && target->msaa_samples == msaa_), "the target's twin")) break;
    // The clear is a write of the image by something other than a draw (NativeXRenderer's MsaaWrite).
    targets_.msaa_write(cmd, target);
    targets_.use(cmd, *target, TargetUse::kTransferDestination);
    const VkClearColorValue zero{};
    const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    fn.vkCmdClearColorImage(cmd, target->image.handle, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &all);
    // The draws that reach their targets: drawn, or stopped by an empty scissor after the twin was brought up to date
    // (as NativeXRenderer's MsaaDrawView runs before its viewport and scissor).
    auto reached = [&] { return counts_[uint32_t(DrawResult::kDrawn)] + counts_[uint32_t(DrawResult::kEmptyScissor)]; };
    const uint64_t drawn_before = reached();
    const uint32_t count = 1 + rng_.below(16);
    for (uint32_t d = 0; d < count; ++d) {
      // Now and then the texture changes within the frame: the draws after it sample the new texels.
      if (d && rng_.below(12) == 0) {
        float color[4];
        for (float& c : color) c = float(rng_.below(256)) / 255.0f;
        write_texture(rng_.below(2), color);
        ++texture_writes_;
      }
      // Now and then a texture's picture changes with its guest data as it is, and a reload is asked for (T-0232).
      if (rng_.below(8) == 0) repatch();
      if (changes_msaa_ && rng_.below(6) == 0 && !change_msaa(cmd)) return;
      one_draw(cmd, frame);
    }
    draws_.end_pass(cmd);
    drawn_frames_ += reached() != drawn_before;
    targets_.msaa_read(cmd, target);  // the twin's samples averaged into the image (MsaaRead)
    targets_.use(cmd, *target, TargetUse::kTransferSource);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {w, h, 1};
    fn.vkCmdCopyImageToBuffer(cmd, target->image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.handle, 1,
                              &region);
    if (!submit(cmd)) break;
    allocator_.invalidate(back.memory);
    check(frame, back.data(), f);
    passes = draws_.stats().passes;
    breaks = draws_.stats().pass_breaks;
  }
  const HostDraws::Stats& st = draws_.stats();
  // N20 (task T-0245): a draw whose pipeline is already bound in its command buffer binds nothing; the images
  // checked above are the same either way.
  expect(st.pipelines_kept <= counts_[uint32_t(DrawResult::kDrawn)] + counts_[uint32_t(DrawResult::kUploads)],
         "a pipeline is kept only by a draw");
  std::printf("  pipelines kept bound %llu, begun by asking ahead %llu\n", (unsigned long long)st.pipelines_kept,
              (unsigned long long)asked_new_);
  expect(asked_new_ == pipelines_.new_count() && asked_new_ > 0, "every pipeline was begun by asking ahead");
  std::printf("scale %.0f: %u frames, results:", double(scale_), frames);
  for (uint32_t i = 0; i < uint32_t(DrawResult::kCount); ++i) {
    if (counts_[i]) std::printf(" %s %llu", draw_result_name(DrawResult(i)), (unsigned long long)counts_[i]);
  }
  std::printf("\n  kinds: strip %llu, auto fan %llu, quad list %llu, 16 bit list %llu, 32 bit list %llu, index fan "
              "%llu, index strip %llu, the last again %llu; data written again %llu, texture written %llu\n",
              (unsigned long long)kinds_[0], (unsigned long long)kinds_[1], (unsigned long long)kinds_[2],
              (unsigned long long)kinds_[3], (unsigned long long)kinds_[4], (unsigned long long)kinds_[5],
              (unsigned long long)kinds_[6], (unsigned long long)kinds_[7], (unsigned long long)rewritten_,
              (unsigned long long)texture_writes_);
  std::printf("  draws given vertices of their own %llu\n", (unsigned long long)own_serial_);
  std::printf("  passes %llu, ended for work outside %llu, draws in a pass kept %llu; texture updates %llu, guest "
              "copies %llu (%llu late, %s), converted copies %llu; textures loaded %llu\n",
              (unsigned long long)passes, (unsigned long long)breaks, (unsigned long long)kept_,
              (unsigned long long)st.texture_updates,
              (unsigned long long)st.guest_copies, (unsigned long long)st.late_copies,
              in_front_ ? "the others in front of their submit" : "all in their order",
              (unsigned long long)st.converted_copies,
              (unsigned long long)textures_.stats().loads);
  if (in_front_) {
    std::printf("  %llu submits had copies in front of them, %llu of these where the number of samples changed\n",
                (unsigned long long)submits_in_front_, (unsigned long long)changes_with_front_);
    expect(submits_in_front_ > 0 && (!changes_msaa_ || changes_with_front_ > 0), "copies went in front of a submit");
  }
  if (changes_msaa_) {
    const Targets::MsaaStats& m = targets_.msaa_stats();
    std::printf("  MSAA changed %llu times: twins %llu, draws into a twin %llu, copies down %llu up %llu; pixels an edge "
                "crosses %llu, blended %llu\n",
                (unsigned long long)msaa_changes_, (unsigned long long)m.twins, (unsigned long long)multisampled_,
                (unsigned long long)m.downs, (unsigned long long)m.ups, (unsigned long long)edge_pixels_,
                (unsigned long long)blended_);
    expect(msaa_changes_ > frames / 4 && m.twins > 2 && multisampled_ > 0 && blended_ > 0,
           "the number of samples changed, and draws went into the samples");
  } else if (msaa_ > 1) {
    const Targets::MsaaStats& m = targets_.msaa_stats();
    std::printf("  MSAA %u: twins %llu, draws into the twin %llu, copies down %llu up %llu; pixels an edge crosses "
                "%llu, blended %llu\n",
                msaa_, (unsigned long long)m.twins, (unsigned long long)multisampled_, (unsigned long long)m.downs,
                (unsigned long long)m.ups, (unsigned long long)edge_pixels_, (unsigned long long)blended_);
    // The clear marks the twin stale: the first draw of a frame that reaches its target copies up, the read copies
    // down; a frame with none copies nothing.
    expect(m.twins == 1 && m.downs == drawn_frames_ && m.ups == drawn_frames_,
           "a twin, and a copy each way in every frame with a draw");
    expect(blended_ > 0, "some pixels an edge crosses are blends (the draws went into the samples)");
  }
  // Task T-0232: every load the model gives was made, and no other; every reload asked for was counted.
  const HostTextures::Stats& ts = textures_.stats();
  std::printf("  reloads asked: by key %llu, by texture %llu, from the other's load %llu, from its own load %llu; "
              "found %llu, loads made with one asked %llu, loads told again %llu, hooked loads %llu, patched %llu\n",
              (unsigned long long)asks_[0], (unsigned long long)asks_[1], (unsigned long long)asks_[2],
              (unsigned long long)asks_[3], (unsigned long long)ts.reloads_asked, (unsigned long long)ts.reloads,
              (unsigned long long)model_again_, (unsigned long long)ts.hooked_loads,
              (unsigned long long)ts.patched_loads);
  expect(ts.loads == model_loads_ && ts.hooked_loads == model_loads_ && slots_[0].told + slots_[1].told == model_loads_,
         "the loads: " + std::to_string(ts.loads) + " made, " + std::to_string(ts.hooked_loads) + " told, the model gives " +
             std::to_string(model_loads_));
  expect(ts.reloads_asked == model_reloads_asked_, "the reloads asked: " + std::to_string(ts.reloads_asked) +
                                                       ", the model gives " + std::to_string(model_reloads_asked_));
  expect(ts.failed_loads == 0, "failed loads");
  std::printf("  recipes of the draw before %llu, found %llu, made %llu\n", (unsigned long long)st.recipes_same,
              (unsigned long long)st.recipes_found, (unsigned long long)st.recipes_made);
  // (The scissors are random, so many a draw has a recipe of its own. Another number of samples makes all of them anew.)
  expect(changes_msaa_ || st.recipes_same + st.recipes_found > st.recipes_made, "most draws find what they are drawn with");
  if (check_) {
    expect(draws_.broken_changes() == 0 && draws_.broken_kept() == 0,
           std::to_string(draws_.broken_changes()) + " changes not said, " + std::to_string(draws_.broken_kept()) +
               " kept parts that were wrong");
  }
  allocator_.destroy(back);
}

void Test::random_states(uint32_t rounds) {
  bf::device::State& s = state_;
  // The registers a draw is drawn with, each with four values it may have: as the frames above left it, two near ones
  // and one of any bits.
  std::vector<uint32_t*> words;
  const auto add = [&](auto& field) {
    if constexpr (requires { field.value[0]; }) {
      for (uint32_t& w : field.value) words.push_back(&w);
    } else {
      words.push_back(&field.value);
    }
  };
  add(s.targets.surface_info), add(s.targets.info), add(s.targets.color_mask), add(s.blend.target0);
  add(s.blend.target), add(s.blend.color_control), add(s.blend.alpha_reference), add(s.blend.factor);
  add(s.depth.control), add(s.depth.reference_back), add(s.depth.reference), add(s.raster.control);
  add(s.raster.clip_control), add(s.raster.vertex_control), add(s.raster.depth_offset), add(s.raster.point_size);
  add(s.view.window_scissor), add(s.view.screen_scissor), add(s.view.window_offset), add(s.tessellation.control);
  add(s.tessellation.output_path), add(s.programs.mode), add(s.geometry.restart_index), add(s.geometry.maximum_index);
  add(s.geometry.minimum_index), add(s.tessellation.maximum), add(s.tessellation.minimum), add(s.raster.point_limits);
  const size_t first_float = words.size();  // the viewport's words are floats of a target's size
  add(s.view.transform);
  std::vector<std::array<uint32_t, 4>> values(words.size());
  for (size_t i = 0; i < words.size(); ++i) {
    const uint32_t v = *words[i];
    values[i] = {v, v ^ (1u << rng_.below(32)), v ^ (1u << rng_.below(8)), uint32_t(rng_.next())};
    if (i < first_float) continue;
    for (uint32_t k = 1; k < 4; ++k) values[i][k] = float_bits(float(int32_t(rng_.below(200)) - 100) / 2.0f);
  }
  GuestSurface surfaces[4];
  surfaces[1] = surface_;
  surfaces[2] = read_surface(0x2000, false, kWidth, 0x40, ((kWidth - 1) << 18) | ((kHeight - 1) << 3));
  surfaces[3] = read_surface(0x3000, false, kWidth, 0x80 | (4u << 16), ((kWidth - 1) << 18) | ((kHeight - 1) << 3));
  GuestSurface depths[3];
  depths[1] = read_surface(0x4000, true, kWidth, 0xC0, ((kWidth - 1) << 18) | ((kHeight - 1) << 3));
  depths[2] = read_surface(0x5000, true, kWidth, 0x100 | (1u << 16), ((kWidth - 1) << 18) | ((kHeight - 1) << 3));
  const uint32_t program_values[3][3] = {{kProgramControl, kProgramControl ^ (1u << 19), kProgramControl ^ 0x100u},
                                         {kContextMisc, 1u << 5, 1u << 8},
                                         {kInterpolatorControl, 1, 0x10}};
  // What else a draw is of. A state of before may come back whole.
  struct Choice {
    uint32_t programs[3] = {kProgramControl, kContextMisc, kInterpolatorControl};
    uint32_t color = 1, second = 0, depth = 0, pixel = 0, wide = 0;
    std::vector<uint32_t> words;
  };
  Choice now, old[12];
  const auto keep = [&](Choice& to) {
    to = now;
    to.words.clear();
    for (const uint32_t* w : words) to.words.push_back(*w);
  };
  keep(old[0]);
  const Choice base = old[0];
  for (Choice& o : old) o = base;
  const auto go_to = [&](const Choice& o) {
    now = o;
    for (size_t i = 0; i < words.size(); ++i) *words[i] = o.words[i];
  };
  const DrawOptions options = draws_.options();
  // The second vertex buffer of the wide vertex shader.
  uint32_t* const second = &s.sent.fetch[2 * kSecondVertexFetch];
  second[0] = kArena | 3, second[1] = 64u << 2;
  // A small ring, which a few wide draws fill.
  constants_.destroy();
  std::string error;
  if (!expect(constants_.create(device_, allocator_, device_.graphics, pipelines_.constants_layout(), 65536, &error),
              "the small ring: " + error)) {
    return;
  }
  ConstantsHook hook;
  LookingHook looks[2];
  bool hooked = false, looking = false;
  uint64_t full = 0, told = 0;
  std::vector<DrawPart> parts;
  const HostDraws::Stats before = draws_.stats();
  uint64_t results[uint32_t(DrawResult::kCount)] = {};
  std::vector<DrawPart> made;
  VkCommandBuffer cmd = commands_.begin();
  for (uint32_t n = 0; n < rounds; ++n) {
    if (parts.empty() || rng_.below(6) == 0) {
      Rect r{2.3f, 3.3f, 40.7f, 20.7f, {}, {}};
      make_geometry(r, rng_.below(7), made);
      parts = made;
    }
    for (uint32_t steps = rng_.below(4); steps; --steps) {
      const uint32_t what = rng_.below(36);
      if (what < 8) {
        const size_t i = rng_.below(uint32_t(words.size()));
        *words[i] = values[i][rng_.below(4)];
      } else if (what < 13) {
        go_to(base);
      } else if (what < 18) {
        go_to(old[rng_.below(12)]);
      } else if (what == 18) {
        const uint32_t i = rng_.below(3);
        now.programs[i] = program_values[i][rng_.below(3)];
      } else if (what == 19) {
        now.color = rng_.below(8) ? 1 + rng_.below(3) : 0;
      } else if (what == 20) {
        now.second = rng_.below(4) == 0 ? 2 : 0;
        now.depth = rng_.below(3);
      } else if (what == 21) {
        now.pixel = rng_.below(8) ? 0 : 1 + rng_.below(2);
      } else if (what == 22) {
        now.wide = rng_.below(4);
      } else if (what < 28) {
        // A float constant of a stage: one that a shader reads, or any.
        static const uint32_t kRead[] = {kVertexFloat, kPixelFloat, 4, 6, 7, 63, 64, 130, 191, 254, 255};
        const uint32_t reg = rng_.below(3) ? kRead[rng_.below(11)] : rng_.below(256);
        const uint32_t stage = rng_.below(2);
        s.sent.constants[stage * 4 * bf::device::kShaderConstants + 4 * reg + rng_.below(4)] =
            float_bits(float(rng_.below(64)) / 64.0f);
      } else if (what == 28) {
        s.sent.bool_loop[rng_.below(uint32_t(s.sent.bool_loop.size()))] = uint32_t(rng_.next());
      } else if (what == 29) {
        // A fetch constant: the bias of the texture's levels with its sign, that of one nobody samples, the second
        // vertex buffer's size, or its type, which the wide vertex shader's draws are dropped for.
        const uint32_t bias = uint32_t(rng_.next()) & 0x3FF000;
        switch (rng_.below(8)) {
          case 0:
          case 1:
          case 2: s.sent.fetch[6 * kTextureFetch + 4] = bias; break;
          case 3: s.sent.fetch[6 * 2 + 4] = bias; break;
          case 4: s.sent.fetch[6 * (3 + rng_.below(29)) + rng_.below(6)] = uint32_t(rng_.next()); break;
          case 5: second[0] ^= rng_.below(4) ? 0 : 1; break;
          default: second[1] = (1 + rng_.below(64)) << 2; break;
        }
      } else if (what == 30) {
        hook.wanted[0] = rng_.below(2), hook.wanted[1] = rng_.below(2), hook.system = rng_.below(2);
        if (hooked != (rng_.below(3) == 0)) {
          hooked = !hooked;
          hooked ? draws_.add_hook(&hook) : draws_.remove_hook(&hook);
        }
        for (LookingHook& look : looks) look.wants = rng_.below(3) == 0;
        if (looking != (rng_.below(3) != 0)) {
          looking = !looking;
          for (LookingHook& look : looks) looking ? draws_.add_hook(&look) : draws_.remove_hook(&look);
        }
      } else if (what < 35 || rng_.below(16) != 0) {
        continue;  // the same state again
      } else if (rng_.below(2) == 0) {
        switch (rng_.below(8)) {
          case 0: draws_.options().caps.alpha_to_coverage_blend_one ^= 1; break;
          case 1: draws_.options().partition_overlap = rng_.below(2) ? 0.0f : kPartitionOverlap; break;
          case 2: draws_.options().param_gen_texel_centre ^= 1; break;
          case 3: draws_.options().nan_clip ^= 1; break;
          case 4: draws_.options().system.guest_color_range ^= 1; break;
          case 5: draws_.options().system.soft_shadow_alpha_tested ^= 1; break;
          default: samplers_.anisotropic_override = int32_t(rng_.below(8)) - 1; break;
        }
      } else {
        // The targets go. What is recorded was submitted before.
        if (!submit(cmd)) return;
        for (uint32_t i = 0; i < 1300; ++i) targets_.end_frame(600, device_.graphics, 0);
        cmd = commands_.begin();
      }
    }
    DrawResult result = DrawResult::kCount;
    for (const DrawPart& part : parts) {
      DrawCall call = call_of(part);
      call.program_control = now.programs[0];
      call.context_misc = now.programs[1];
      call.interpolator_control = now.programs[2];
      call.surfaces[0] = surfaces[now.color];
      call.surfaces[1] = surfaces[now.second];
      call.surfaces[4] = depths[now.depth];
      if (now.wide & 1) call.vertex_hash ^= kWide;
      if (now.wide & 2) call.pixel_hash ^= kWide;
      if (now.pixel == 1) call.pixel_loaded = false;
      if (now.pixel == 2) call.pixel_hash ^= 1;  // a shader the set does not have
      add_translations(set_, s, part.draw.initiator, vs_, ps_, now.programs, draws_.options());
      hook.told = false;
      for (LookingHook& look : looks) look.asked = look.looked = look.told = 0;
      result = draw(cmd, call);
      if (result == DrawResult::kConstantsFull) {
        // What is recorded is submitted, and the draw is made again, as a session does.
        ++full;
        if (!submit(cmd)) return;
        cmd = commands_.begin();
        hook.told = false;
        result = draw(cmd, call);
      }
      ++results[uint32_t(result)];
      if (result == DrawResult::kDrawn) {
        for (const LookingHook& look : looks) {
          expect(look.asked == looking && look.looked == (looking && look.wants) && look.told == looking,
                 "a hook is shown the draws it wants, and told of each");
        }
      }
      if (result != DrawResult::kDrawn || !hook.told) continue;
      ++told;
      bool same = !std::memcmp(constants_.written(kConstantsSystem), &hook.left, sizeof(hook.left)) &&
                  !std::memcmp(&draws_.last_system(), &hook.left, sizeof(hook.left));
      for (uint32_t stage = 0; stage < 2; ++stage) {
        if (!hook.wanted[stage] || (stage && !draws_.last().pixel_shader)) continue;
        const std::vector<float>& v = hook.values[stage];
        same = same && !std::memcmp(constants_.written(kConstantsFloatVertex + stage), v.data(), 4 * v.size()) &&
               !std::memcmp(draws_.last_values(stage), v.data(), 4 * v.size());
      }
      expect(same, "the constants a hook left are the ones uploaded");
    }
    if (result == DrawResult::kDrawn && rng_.below(4) == 0) keep(old[rng_.below(12)]);
    if (n % 192 == 191) {  // more than the ring holds
      if (!submit(cmd)) return;
      ++frame_number_;
      cmd = commands_.begin();
    }
  }
  const HostDraws::Stats& st = draws_.stats();
  std::printf("  random states: %u rounds, results:", rounds);
  for (uint32_t i = 0; i < uint32_t(DrawResult::kCount); ++i) {
    if (results[i]) std::printf(" %s %llu", draw_result_name(DrawResult(i)), (unsigned long long)results[i]);
  }
  std::printf("\n  recipes of the draw before %llu, found %llu, made %llu, dropped %llu times\n",
              (unsigned long long)(st.recipes_same - before.recipes_same),
              (unsigned long long)(st.recipes_found - before.recipes_found),
              (unsigned long long)(st.recipes_made - before.recipes_made),
              (unsigned long long)(st.recipe_drops - before.recipe_drops));
  const ConstantBuffers::Stats& cs = constants_.stats();
  std::printf("  constants of %llu draws, written: system %llu, vertex %llu, pixel %llu, bool and loop %llu, fetch %llu; "
              "changed by a hook %llu, the ring full %llu times\n",
              (unsigned long long)cs.draws, (unsigned long long)cs.written[kConstantsSystem],
              (unsigned long long)cs.written[kConstantsFloatVertex], (unsigned long long)cs.written[kConstantsFloatPixel],
              (unsigned long long)cs.written[kConstantsBoolLoop], (unsigned long long)cs.written[kConstantsFetch],
              (unsigned long long)told, (unsigned long long)full);
  expect(draws_.broken_changes() == 0 && draws_.broken_kept() == 0,
         "random states: " + std::to_string(draws_.broken_changes()) + " changes not said, " +
             std::to_string(draws_.broken_kept()) + " kept parts that were wrong");
  bool some = full && told;
  for (uint32_t i = 0; i < kConstantsCount; ++i) some = some && cs.written[i] && cs.written[i] < cs.draws;
  expect(rounds < 2000 || some, "random states: each piece of the constants written and kept");
  expect(rounds < 2000 || (st.recipes_same > before.recipes_same && st.recipes_found > before.recipes_found &&
                           st.recipe_drops > before.recipe_drops),
         "random states: every way to a recipe");

  // Something that changes and is not said to: the recorder is wrong then, and both checks say so. Once it is said that
  // everything may have changed, the recorder is right again.
  if (hooked) draws_.remove_hook(&hook);
  for (LookingHook& look : looks) draws_.remove_hook(&look);
  go_to(base);
  s.view.window_scissor.value[0] = 1u << 31;
  s.view.window_scissor.value[1] = kWidth | (kHeight << 16);
  s.targets.color_mask.value = 0xF;
  draws_.options() = options;
  DrawCall call = call_of(parts.front());
  add_translations(set_, s, call.part.draw.initiator, vs_, ps_);
  if (!submit(cmd)) return;
  cmd = commands_.begin();
  uint32_t* const unsaid[] = {&s.view.window_scissor.value[1], &s.sent.constants[4 * kVertexFloat],
                              &s.sent.constants[4 * bf::device::kShaderConstants + 4 * kPixelFloat],
                              &s.sent.bool_loop[3], &s.sent.fetch[6 * kTextureFetch + 4], &s.blend.alpha_reference.value};
  std::printf("  warnings must follow, of promises broken on purpose\n");
  std::fflush(stdout);
  for (uint32_t* word : unsaid) {
    expect(draws_.draw(cmd, call) == DrawResult::kDrawn, "the draw before the broken promise");
    const uint64_t changes = draws_.broken_changes(), kept = draws_.broken_kept();
    *word ^= word == unsaid[0] ? kWidth ^ (kWidth / 2) : 1;
    DrawChanges none;
    none.none();
    call.changes = &none;
    draws_.draw(cmd, call);
    call.changes = nullptr;
    expect(draws_.broken_changes() == changes + 1 && draws_.broken_kept() > kept,
           "a change that was not said is found: " + std::to_string(draws_.broken_changes() - changes) + " and " +
               std::to_string(draws_.broken_kept() - kept));
    const uint64_t known = draws_.broken_kept();
    draws_.draw(cmd, call);
    expect(draws_.broken_kept() == known, "right again once everything may have changed");
  }
  submit(cmd);
}

void Test::wide_passes(uint32_t frames) {
  const auto& fn = device_.fn;
  const uint32_t w = uint32_t(std::lround(kWidth * scale_)), h = uint32_t(std::lround(kHeight * scale_));
  const uint32_t size = ((kWidth - 1) << 18) | ((kHeight - 1) << 3);
  // Two colors, then two depths. 0 for a draw means that it has none.
  const GuestSurface surfaces[4] = {surface_, read_surface(0x2000, false, kWidth, 0x40, size),
                                    read_surface(0x4000, true, kWidth, 0xC0, size),
                                    read_surface(0x5000, true, kWidth, 0x100 | (1u << 16), size)};
  struct Look {
    uint32_t color = 0, depth = 0;       // from 1: which of the two
    uint32_t control = 0, stencil = 0;   // RB_DEPTHCONTROL, and the stencil's reference and masks
    uint32_t blend = 0x00010001, z = 0;
  };
  struct Step {
    uint32_t look = 0;
    uint32_t fetch[2] = {};
    uint32_t constants[4] = {}, factor = 0;
    bool end = false;           // the pass ends in front of it
    uint32_t clears = 0;        // the targets that are cleared in front of it, a bit for each
    VkClearValue values[4] = {};
  };
  const auto a_look = [&] {
    Look l;
    l.color = rng_.below(5) ? 1 + (rng_.below(6) == 0) : 0;
    l.depth = !l.color || rng_.below(3) ? 1 + (rng_.below(8) == 0) : 0;
    if (l.depth) {
      // A depth that is neither tested nor written is no target.
      const uint32_t test = !l.color || rng_.below(3), write = !l.color || rng_.below(2), func = 1 + rng_.below(7);
      l.control = test << 1 | write << 2 | func << 4;
      if (rng_.below(3) == 0) {
        const uint32_t ops = rng_.below(8) | rng_.below(8) << 3 | rng_.below(8) << 6;
        l.control |= 1 | rng_.below(8) << 8 | ops << 11;
        l.stencil = rng_.below(256) | (rng_.below(2) ? 255 : rng_.below(256)) << 8 | (rng_.below(2) ? 255 : 0xF) << 16;
      }
    }
    if (rng_.below(3) == 0) l.blend = 0x01010101;  // the sum of both
    l.z = rng_.below(3);
    return l;
  };
  const auto a_clear = [&](Step& s, uint32_t target) {
    s.clears |= 1u << target;
    if (target < 2) {
      for (float& c : s.values[target].color.float32) c = float(rng_.below(256)) / 255.0f;
    } else {
      s.values[target].depthStencil = {float(rng_.below(5)) / 4.0f, rng_.below(256)};
    }
  };
  std::vector<Look> looks;
  std::vector<uint32_t> order;
  for (uint32_t i = 0; i < 12; ++i) looks.push_back(a_look());
  for (uint32_t i = 0; i < 24; ++i) order.push_back(rng_.below(12));

  backend::Buffer back;
  const VkDeviceSize texels = VkDeviceSize(w) * h, bytes = 4 * 4 * texels + 2 * texels;
  if (!expect(allocator_.make_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, backend::MemoryUse::kReadback, back) &&
                  back.data(),
              "the buffer for all targets")) {
    return;
  }
  const bf::device::State before = state_;
  uint64_t passes[2] = {}, apart = 0, drawn = 0;
  const HostDraws::Stats first = draws_.stats();
  for (uint32_t f = 0; f < frames; ++f) {
    // The frame, made once. Now and then it has another look, or two draws change places.
    if (rng_.below(8) == 0) looks[rng_.below(12)] = a_look();
    if (rng_.below(4) == 0) std::swap(order[rng_.below(24)], order[rng_.below(24)]);
    std::vector<Step> steps;
    for (uint32_t i = 0; i < order.size(); ++i) {
      Step s;
      s.look = order[i];
      auto edge = [&](uint32_t limit) { return float(rng_.below(limit)) + (rng_.below(2) ? 0.3f : 0.7f); };
      const float x0 = edge(kWidth - 8), y0 = edge(kHeight - 6);
      const float x1 = std::min(x0 + 1.0f + float(rng_.below(40)), float(kWidth) + 0.3f);
      const float y1 = std::min(y0 + 1.0f + float(rng_.below(24)), float(kHeight) + 0.3f);
      const uint32_t vertices = take(64);
      for (uint32_t c = 0; c < 4; ++c) {
        const float place[4] = {((c & 1 ? x1 : x0) - kWidth / 2.0f) / (kWidth / 2.0f),
                                ((c & 2 ? y1 : y0) - kHeight / 2.0f) / -(kHeight / 2.0f), 0.5f, 1.0f};
        for (uint32_t k = 0; k < 4; ++k) memory_.be32(vertices + 16 * c + 4 * k, float_bits(place[k]));
      }
      dirty_.announce(vertices, 64, bf::resources::Source::kFlushCpuRange);
      s.fetch[0] = vertices | 3u;
      s.fetch[1] = 2u | (16u << 2);
      for (uint32_t& c : s.constants) c = float_bits(float(rng_.below(128)) / 255.0f);
      s.factor = float_bits(float(rng_.below(3)) / 2.0f);
      s.end = rng_.below(16) == 0;
      for (uint32_t t = 0; t < 4; ++t) {
        if (i == 0 || rng_.below(24) == 0) a_clear(s, t);
      }
      steps.push_back(s);
    }
    std::vector<uint8_t> pictures[2];
    for (uint32_t way = 0; way < 2; ++way) {
      draws_.set_wide_passes(way == 1);
      ++frame_number_;
      const uint64_t passes_before = draws_.stats().passes;
      VkCommandBuffer cmd = commands_.begin();
      Target* targets[4];
      bool all = true;
      for (uint32_t t = 0; t < 4; ++t) {
        targets[t] = targets_.get(surfaces[t]);
        all = all && targets[t] && targets[t]->width == w && targets[t]->height == h;
      }
      if (!expect(all, "the four targets")) return;
      for (const Step& s : steps) {
        const Look& l = looks[s.look];
        if (s.end || s.clears) draws_.end_pass(cmd);
        for (uint32_t t = 0; t < 4; ++t) {
          if (!(s.clears >> t & 1)) continue;
          const VkImageAspectFlags parts =
              t < 2 ? VK_IMAGE_ASPECT_COLOR_BIT : VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
          expect(targets_.clear_later(*targets[t], parts, s.values[t]), "a clear that waits");
        }
        state_ = before;
        state_.targets.color_mask.value = l.color ? 0xF : 0;
        state_.blend.target0.value = l.blend;
        state_.depth.control.value = l.control;
        state_.depth.reference.value = state_.depth.reference_back.value = l.stencil;
        state_.view.transform.value[4] = float_bits(0.5f);
        state_.view.transform.value[5] = float_bits(float(l.z) * 0.25f);
        state_.view.window_scissor.value[0] = 1u << 31;
        state_.view.window_scissor.value[1] = kWidth | (kHeight << 16);
        state_.sent.fetch[0] = s.fetch[0], state_.sent.fetch[1] = s.fetch[1];
        for (uint32_t c = 0; c < 4; ++c) state_.sent.constants[4 * kVertexFloat + c] = s.constants[c];
        state_.sent.constants[4 * bf::device::kShaderConstants + 4 * kPixelFloat] = s.factor;
        own_ = {};
        std::vector<DrawPart> parts;
        expect(split_vertices(kTriangleStrip, 0, 4, parts) == SplitFault::kNone, "split_vertices");
        for (const DrawPart& part : parts) {
          add_translations(set_, state_, part.draw.initiator, vs_, ps_);
          DrawCall call = call_of(part);
          call.surfaces[0] = l.color ? surfaces[l.color - 1] : GuestSurface();
          call.surfaces[4] = l.depth ? surfaces[1 + l.depth] : GuestSurface();
          const DrawResult result = draw(cmd, call);
          drawn += result == DrawResult::kDrawn;
          expect(result == DrawResult::kDrawn, std::string("a draw into the four targets: ") + draw_result_name(result));
        }
      }
      draws_.end_pass(cmd);
      VkDeviceSize at = 0;
      for (uint32_t t = 0; t < 4; ++t) {
        targets_.use(cmd, *targets[t], TargetUse::kTransferSource);
        for (VkImageAspectFlags part : {VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_ASPECT_STENCIL_BIT}) {
          if ((t < 2) != (part == VK_IMAGE_ASPECT_COLOR_BIT)) continue;
          VkBufferImageCopy region{};
          region.bufferOffset = at;
          region.imageSubresource = {part, 0, 0, 1};
          region.imageExtent = {w, h, 1};
          fn.vkCmdCopyImageToBuffer(cmd, targets[t]->image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, back.handle, 1,
                                    &region);
          at += texels * (part == VK_IMAGE_ASPECT_STENCIL_BIT ? 1 : 4);
        }
      }
      if (!submit(cmd)) return;
      allocator_.invalidate(back.memory);
      pictures[way].assign(back.data(), back.data() + at);
      // The depth of 24 bits stands in words of 32: what is above it means nothing.
      for (uint32_t t = 2, from = uint32_t(8 * texels); t < 4; ++t, from += uint32_t(5 * texels)) {
        if (targets[t]->format != VK_FORMAT_D24_UNORM_S8_UINT) continue;
        for (VkDeviceSize i = 0; i < texels; ++i) pictures[way][from + 4 * i + 3] = 0;
      }
      passes[way] += draws_.stats().passes - passes_before;
    }
    if (pictures[0] != pictures[1]) {
      ++apart;
      static const char* const kPart[6] = {"color 1", "color 2", "depth 1", "stencil 1", "depth 2", "stencil 2"};
      const uint64_t from[7] = {0, 4 * texels, 8 * texels, 12 * texels, 13 * texels, 17 * texels, 18 * texels};
      for (uint32_t k = 0; k < 6; ++k) {
        const bool same = std::equal(pictures[0].begin() + from[k], pictures[0].begin() + from[k + 1],
                                     pictures[1].begin() + from[k]);
        expect(same, "frame " + std::to_string(f) + " in passes with more targets: another " + kPart[k]);
      }
    }
  }
  const HostDraws::Stats& st = draws_.stats();
  std::printf("  passes with more targets: %u frames twice, %llu draws, %llu frames apart; %llu passes for each draw's own "
              "targets, %llu with more (%llu begun so); %llu draws among targets they do not draw into\n",
              frames, (unsigned long long)drawn, (unsigned long long)apart, (unsigned long long)passes[0],
              (unsigned long long)passes[1], (unsigned long long)(st.wide_begun - first.wide_begun),
              (unsigned long long)(st.wide - first.wide));
  const Targets::ClearStats& cleared = targets_.clear_stats();
  std::printf("  clears that waited: %llu done by a pass with draws, %llu in one of their own\n",
              (unsigned long long)cleared.with_draws, (unsigned long long)cleared.alone);
  expect(apart == 0, std::to_string(apart) + " frames differ in passes with more targets");
  expect(frames < 20 || (passes[1] < passes[0] && st.wide > first.wide && st.wide_begun > first.wide_begun &&
                         cleared.with_draws > 0),
         "draws share passes that have more targets");
  expect(draws_.broken_changes() == 0 && draws_.broken_kept() == 0, "what is kept for such a pass is right");
  state_ = before;
  allocator_.destroy(back);
}

void Test::teardown() {
  device_.graphics.wait_idle();
  draws_.destroy();
  blitter_.destroy();
  commands_.destroy();
  sets_.destroy();
  samplers_.destroy();
  textures_.destroy();
  constants_.destroy();
  targets_.destroy();
  geometry_.destroy();
  pipelines_.destroy();
}

}  // namespace

int main(int argc, char** argv) {
  int32_t index = -1;
  uint32_t frames = 200, seed = 1;
  float scale = 1.0f;
  uint32_t msaa = 1;
  const char* vs_path = nullptr;
  const char* ps_path = nullptr;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--device") && i + 1 < argc) index = int32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) frames = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) seed = uint32_t(std::atoi(argv[++i]));
    else if (!std::strcmp(argv[i], "--scale") && i + 1 < argc) scale = float(std::atof(argv[++i]));
    else if (!std::strcmp(argv[i], "--msaa") && i + 1 < argc) {
      msaa = std::atoi(argv[++i]) ? msaa_samples_of(std::atoi(argv[i])) : 0;
    }
    else if (!std::strcmp(argv[i], "--vs") && i + 1 < argc) vs_path = argv[++i];
    else if (!std::strcmp(argv[i], "--ps") && i + 1 < argc) ps_path = argv[++i];
  }
  if (!vs_path || !ps_path) {
    std::printf("FAIL give the test shaders with --vs and --ps\n");
    return 2;
  }
  const std::vector<uint8_t> vs = read_file(vs_path), ps = read_file(ps_path);
  if (vs.empty() || ps.empty()) {
    std::printf("FAIL the test shaders could not be read\n");
    return 2;
  }
  backend::Instance instance;
  backend::InstanceConfig ic;
  other_card(ic);
  ic.application = "bf host draw test";
  ic.surfaces = false;
  std::string error;
  if (!instance.create(ic, &error)) {
    std::printf("FAIL instance: %s\n", error.c_str());
    return 2;
  }
  Device device;
  backend::DeviceConfig dc;
  dc.index = index;
  if (!device.create(instance, dc, &error)) {
    std::printf("FAIL device: %s\n", error.c_str());
    return 2;
  }
  {
    Allocator allocator;
    expect(allocator.create(device), "allocator");
    std::printf("device: %s, seed %u\n", device.properties.deviceName, seed);
    Test test(device, allocator, scale, seed, msaa);
    if (test.setup(vs, ps)) {
      test.run(frames);
      if (msaa == 1) test.wide_passes(std::max(40u, frames / 2));
      if (test.checks()) test.random_states(std::max(3000u, 20 * frames));
    }
    test.teardown();
    allocator.destroy();
  }
  device.destroy();
  instance.destroy();
  std::printf("test_host_draw: %llu checks, %d failures\n", (unsigned long long)g_checks, g_failures);
  return g_failures ? 1 : 0;
}
