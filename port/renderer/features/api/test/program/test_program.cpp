// The features of this track as the program has them (track api of docs/recomp-into-decomp.md): the files of
// ../../sources.txt built without BF_FEATURES_CHECK, the layer's own settings, the features attached from the frame's
// list, and a session with real draws and no window.
//
// A small game stands in for Battlefield 1943: each frame a view of the world with undergrowth and a first person weapon
// (its own depth range and field of view), the Resolves of the AO point and of the finished scene, the composite, a
// scope's mask pass and HUD sprites. The features join the session as in the program (../../session_features.h).
//
// Checks, by the features' own reports and the session:
//   - every feature is on with no variable set, does its work at Reborn's defaults, and hooks no draw;
//   - Reborn's settings changed while playing are taken: antialiasing, occlusion, global light, shadow scale, soft
//     shadows; and with everything off nothing is drawn;
//   - the texture patcher is told each new texture once, and each again after RepatchTextures, at the next draw;
//   - a weapon skin hooks the draws while it is worn, and only then; its copies, its mesh pass and its overlay are drawn,
//     by night after the composite;
//   - the scope does nothing until Reborn notes its view, remembers the view, draws the lens and cuts the reticle;
//   - the weather's mask of what lies under snow and rain is right at every pixel, with 1, 2 and 4 samples.
//
// --bench: what the features cost the CPU: one draw as the session hands it on, a frame of 3000 draws told to the frame
// with no feature and with all of them, and the cost of a Present.
//
// --gpu: what each feature costs the GPU: whole frames of the small game between two timestamps, each followed by a wait
// for the queue. The frames with one feature on and those with none take turns in short blocks, N times (--frames): the
// card changes its clock and other programs use it. --scale sets the render scale (1.5 is 1080p, 2 is 1440p, 3 is
// 2160p).
//
// --refuse N: the driver refuses some of all that is asked of it, images, memory, shaders, pipelines and the rest, by the
// dice of the seed N, while the checks above are played. What a feature could not make it goes without, and the game must
// go on. (What the game's own draws could not make they do not ask for again, as in the original: so nothing is said of
// the picture after that.)
//
// --walk N: a walk by the dice of the seed N: the settings change while the game plays, a few between two frames, and the
// skin, the scope, the aim, the night, the HUD and the targets' samples come and go. Now and then all of it goes back to one
// of three fixed sets. The picture must then be to the bit that of the beginning, and no memory may be lost on the way.
//
//   test_program --set <scratch file> --vs <spv> --ps <spv> --mask <spv> [--frames N] [--bench] [--gpu] [--refuse N]
//                [--walk N] [--scale S] [--device N]
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <bf/reborn/log_sink.h>
#include <rex/cvar.h>

#include "../../../../device/src/state.h"
#include "../../../../draw/src/blit.h"
#include "../../../../draw/src/session.h"
#include "../../../../shaders/modification.h"
#include "../../../../shaders/translator_config.h"
#include "../../../ao/src/keep_out.h"
#include "../../../extras/game/extras_game.h"
#include "../../../extras/scope.h"
#include "../../../weather/common.h"
#include "../../../weather/game/scene_masks.h"
#include "../../../weather/game/scene_textures.h"
#include "../../../weather/shader_code.h"
#include "../../api.h"
#include "../../cpu_reads.h"
#include "../../session_features.h"
#include "../set_config.h"

// What the settings need of the layer's log.
namespace bf::reborn {
bool log_wants(LogLevel level) { return level >= LogLevel::warn; }
void log_line(LogLevel, const char* category, std::string_view text) noexcept {
  std::printf("[%s] %.*s\n", category, int(text.size()), text.data());
}
}  // namespace bf::reborn

using namespace bf::render;
using namespace bf::render::draw;
namespace features = bf::render::features;

namespace {

int g_failures = 0;
uint64_t g_checks = 0;
bool g_forgives = false;  // what fails is no failure of the test (--refuse)

bool expect(bool ok, const std::string& what) {
  if (g_forgives) return ok;
  ++g_checks;
  if (!ok && ++g_failures <= 60) std::printf("FAIL %s\n", what.c_str());
  return ok;
}

uint32_t float_bits(float f) {
  uint32_t u;
  std::memcpy(&u, &f, 4);
  return u;
}

std::vector<uint8_t> read_file(const char* path) {
  std::ifstream in(path, std::ios::binary);
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

constexpr uint32_t kMemoryBytes = 64u << 20;
constexpr uint32_t kWidth = 1280, kHeight = 720;
constexpr uint32_t kWhite = 0x00100000, kGun = 0x00200000, kAtlas = 0x00300000, kArena = 0x00400000;
constexpr uint32_t kScene = 0x02000000, kDepthCopy = 0x02800000, kMasks = 0x03000000;
constexpr uint32_t kShadowMap = 0x03400000, kShadowSide = 512;
// A vertex shader of the world reads its colour (c0) and its camera's matrix (c4 to c7), that of a model at the eye of a
// vehicle's camera its world matrix too (c8 to c10).
constexpr uint32_t kVertexFloat = 0, kMatrixFloat = 4, kPixelFloat = 5, kTextureFetch = 1, kTriangleStrip = 6;
constexpr uint32_t kWorldFloat = 8;
constexpr uint32_t kProgramControl = 1u | (1u << 8);
constexpr uint32_t kSceneCaller = 0x82586834u, kAoCaller = 0x825868A4u;

constexpr uint64_t kWorldVertex = 0x7E57000000000031ull, kGunVertex = 0x7E57000000000033ull;
constexpr uint64_t kPlainPixel = 0x7E57000000000032ull, kSlitVertex = 0x7E57000000000034ull;
constexpr uint64_t kTuftVertex = features::ao::KeepOut::kVertexShader;
constexpr uint64_t kMaskVertex = 0x962547C8BB566F8Bull, kMaskPixel = 0x8DD620FF8D8BB8FAull;
constexpr uint64_t kSpriteVertex = features::extras::kReticleVertex, kSpritePixel = features::extras::kReticlePixel;

// What a draw of the small game is.
struct Piece {
  uint64_t vertex = kWorldVertex, pixel = kPlainPixel;
  float corner[4][3] = {};     // view space: x right, y up, z forward; or clip space with `flat`
  float color[4] = {0.5f, 0.5f, 0.5f, 1.0f};
  float py = 2.0f;             // the projection's vertical scale
  float z_min = 0.0133f, z_max = 0.0f;
  bool flat = false;           // clip space, no depth, no matrix
  bool buffers = false;        // drawn from vertex buffers, not sent with the call
  uint32_t texture = kWhite;
  float place[3] = {};         // of a model at the eye in the world: its world matrix turns nothing
};

Piece quad(float x0, float y0, float x1, float y1, float z) {
  Piece p;
  const float xy[4][2] = {{x0, y1}, {x1, y1}, {x0, y0}, {x1, y0}};
  for (int i = 0; i < 4; ++i) p.corner[i][0] = xy[i][0], p.corner[i][1] = xy[i][1], p.corner[i][2] = z;
  return p;
}

Piece flat(float x0, float y0, float x1, float y1, uint64_t vertex, uint64_t pixel) {
  Piece p = quad(x0, y0, x1, y1, 0.0f);
  p.flat = true;
  p.vertex = vertex, p.pixel = pixel;
  p.z_min = 0.0f, p.z_max = 1.0f;
  return p;
}

// `rows`: the shader reads c0 to c3, which place a HUD sprite. `world`: it reads a world matrix as well.
bf_shaders::ShaderAnalysis vertex_analysis(bool rows = false, bool world = false) {
  bf_shaders::ShaderAnalysis a;
  a.float_bitmap[0] = rows ? 0xF : uint64_t(1) << kVertexFloat | uint64_t(0xF) << kMatrixFloat;
  a.float_count = rows ? 4 : 5;
  if (world) a.float_bitmap[0] |= uint64_t(7) << kWorldFloat, a.float_count += 3;
  a.vertex_fetch_bitmap[0] = 1;
  a.writes_interpolators = 1;
  a.register_static_address_bound = 1;
  return a;
}

bf_shaders::ShaderAnalysis pixel_analysis() {
  bf_shaders::ShaderAnalysis a;
  a.float_bitmap[0] = uint64_t(1) << kPixelFloat;
  a.float_count = 1;
  a.writes_color_targets = 1;
  a.register_static_address_bound = 1;
  return a;
}

class Game {
 public:
  bool create(const char* set_path, const std::vector<uint8_t>& vs, const std::vector<uint8_t>& ps, int32_t device,
              float scale, std::string* error);
  void attach();
  // From now on each frame is timed on the GPU (gpu_ms, below 0: no answer), and waited for.
  bool time_frames();
  double gpu_ms = -1.0;
  bool hud_hidden = false;  // its draws are left out then
  // One frame. `extra` draws after the world's, in the view; `hud` after the composite.
  void frame(const std::vector<Piece>& extra = {}, const std::vector<Piece>& hud = {}, bool mask = false);
  std::map<std::string, std::string> report(const char* feature);
  long long value(const char* feature, const char* name);
  void destroy() {
    session.device().wait_idle();
    session.destroy();
  }

  // The undergrowth's: a 64 x 64 picture with a few shapes of its own, resolved to k_8_8_8_8 texels at `address`.
  // Returns whether the read back took it.
  bool mask(features::CpuReads& reads, uint32_t address, uint32_t look, bool tiled, uint32_t endian);
  // A shadow map: a depth surface with no color bound, drawn and resolved. Returns the widths of its host target and of
  // the texture the game then samples.
  std::pair<uint32_t, uint32_t> shadow_map();
  uint8_t* memory(uint32_t address) { return &memory_[address]; }
  // The world alone, `told` called right after each of its draws. The frame stays open.
  void world(const std::vector<Piece>& pieces, const std::function<void(size_t)>& drawn);
  const GuestSurface& surface(uint32_t i) const { return surfaces_[i]; }

  // The hooks on the draws beside the features' own ear, and the classes asked for them.
  size_t hooks() const { return session.draws().hooks() - 1; }
  uint64_t classed() const { return session.draws().stats().classified; }

  HostSession session;
  features::SessionFeatures told;
  uint64_t frames = 0, draws = 0;

 private:
  void draw(const Piece& piece);
  void resolve(uint32_t caller, uint32_t address, bool depth);

  VkQueryPool stamps_ = VK_NULL_HANDLE;
  std::vector<uint8_t> memory_ = std::vector<uint8_t>(kMemoryBytes);
  bf::device::State state_;
  GuestSurface surfaces_[5];
  DrawPart part_;
  uint32_t arena_ = 0;
};

void fetch_of(uint32_t address, uint32_t format, uint32_t width, uint32_t height, uint32_t pitch, uint32_t (&t)[6]) {
  t[0] = 2u | ((pitch / 32) << 22);
  t[1] = format | (2u << 6) | (address & ~0xFFFu);
  t[2] = (width - 1) | (height - 1) << 13;
  t[3] = 0x688u << 1;
  t[4] = 0;
  t[5] = 1u << 9;
}

bool Game::create(const char* set_path, const std::vector<uint8_t>& vs, const std::vector<uint8_t>& ps, int32_t device,
                  float scale, std::string* error) {
  const uint32_t size = (kWidth - 1) << 18 | (kHeight - 1) << 3;
  surfaces_[0] = read_surface(0x3000, false, kWidth, 0, size);
  surfaces_[4] = read_surface(0x3100, true, kWidth, 720 | 1u << 16, size);  // the game's float depth
  bf::device::State& s = state_;
  s.reset();
  s.programs.mode.value = 4;
  s.targets.surface_info.value = kWidth;
  s.targets.info.value[0] = 0;
  s.targets.info.value[1] = 720 | 1u << 16;
  s.targets.color_mask.value = 0xF;
  s.blend.target0.value = 0x00010001;
  s.raster.clip_control.value = 1u << 19;
  s.raster.transform_control.value = 0x3F;
  s.raster.vertex_control.value = 1;
  const float transform[4] = {kWidth / 2.0f, kWidth / 2.0f, -(kHeight / 2.0f), kHeight / 2.0f};
  for (uint32_t i = 0; i < 4; ++i) s.view.transform.value[i] = float_bits(transform[i]);
  s.view.screen_scissor.value[1] = 8192u | (8192u << 16);
  s.view.window_scissor.value[0] = 1u << 31;
  s.view.window_scissor.value[1] = kWidth | (kHeight << 16);
  s.geometry.maximum_index.value = 0xFFFFFF;
  s.geometry.restart_index.value = 0xFFFF;
  std::vector<DrawPart> parts;
  if (split_vertices(kTriangleStrip, 0, 4, parts) != SplitFault::kNone || parts.size() != 1) return false;
  part_ = parts[0];
  SessionConfig config;
  config.set_path = set_path;
  config.device_index = device;
  config.scale = scale;
  config.validation = true;  // when the PC has the layer; its absence is no error
  config.nan_clip = false;   // the test's own shaders are not made for it
  {
    bf_shaders::PreparedSet set;
    if (!features::config_for_device(config, set, error)) return false;
    bf_shaders::DrawInputs in;
    in.regs.sq_program_cntl = kProgramControl;
    in.regs.pa_cl_clip_cntl = s.raster.clip_control.value;
    in.regs.vgt_draw_initiator = part_.draw.initiator;
    in.regs.rb_modecontrol = s.programs.mode.value;
    in.regs.rb_surface_info = s.targets.surface_info.value;
    in.regs.rb_colorcontrol = s.blend.color_control.value;
    in.regs.rb_color_mask = s.targets.color_mask.value;
    const bf_shaders::ShaderAnalysis va = vertex_analysis(), pa = pixel_analysis();
    const bf_shaders::DrawModifications m = bf_shaders::ChooseModifications(va, &pa, in);
    for (uint64_t hash : {kWorldVertex, kGunVertex, kTuftVertex, kMaskVertex, kSpriteVertex, kSlitVertex}) {
      set.AddAnalysis({0, hash}, vertex_analysis(hash == kSpriteVertex, hash == kSlitVertex));
      set.Add({0, hash, m.vertex}, vs);
    }
    for (uint64_t hash : {kPlainPixel, kMaskPixel, kSpritePixel}) {
      set.AddAnalysis({1, hash}, pa);
      set.Add({1, hash, m.pixel}, ps);
    }
    if (!set.Write(set_path, error)) return false;
  }
  // The gun's DXT1 texture: blocks of two greys. The white and the atlas.
  for (uint32_t i = 0; i < 512 * 512 / 2; i += 8) {
    uint8_t* b = &memory_[kGun + i];
    b[0] = 0x94, b[1] = 0xB2, b[2] = 0x52, b[3] = 0x8A;
    for (int k = 4; k < 8; ++k) b[k] = uint8_t(i * 7 + k * 31);
  }
  std::memset(&memory_[kWhite], 0xFF, 0x1000);
  for (uint32_t i = 0; i < 256 * 256 * 4; ++i) memory_[kAtlas + i] = uint8_t(i * 5);
  if (!session.create(config, {memory_.data(), memory_.size()}, error)) return false;
  session.announce(0, kMemoryBytes, bf::resources::Source::kTextureUnlock);
  return true;
}

bool Game::time_frames() {
  VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
  info.queryType = VK_QUERY_TYPE_TIMESTAMP;
  info.queryCount = 2;
  const backend::Device& d = session.device();
  return d.fn.vkCreateQueryPool(d.handle, &info, nullptr, &stamps_) == VK_SUCCESS;
}

void Game::attach() { told.attach(session); }

void Game::draw(const Piece& piece) {
  bf::device::State& s = state_;
  const uint32_t at = kArena + (arena_++ % 4096) * 64;
  const float px = piece.py * float(kHeight) / float(kWidth);
  for (uint32_t v = 0; v < 4; ++v) {
    const float* c = piece.corner[v];
    // The game's projection: near 0.1, far 1000, the viewport turns the depth round.
    const float a = 1000.0f / (1000.0f - 0.1f);
    const float p[4] = {piece.flat ? c[0] : px * c[0], piece.flat ? c[1] : piece.py * c[1],
                        piece.flat ? 0.0f : a * (c[2] - 0.1f), piece.flat ? 1.0f : c[2]};
    for (uint32_t k = 0; k < 4; ++k) {
      const uint32_t bits = float_bits(p[k]);
      uint8_t* to = &memory_[at + v * 16 + k * 4];
      to[0] = uint8_t(bits >> 24), to[1] = uint8_t(bits >> 16), to[2] = uint8_t(bits >> 8), to[3] = uint8_t(bits);
    }
  }
  session.announce(at, 64, bf::resources::Source::kFlushCpuRange);
  s.view.transform.value[4] = float_bits(piece.z_max - piece.z_min);
  s.view.transform.value[5] = float_bits(piece.z_min);
  // Test and write, nearer or equal (the larger value); a flat draw does neither.
  s.depth.control.value = piece.flat ? 0 : (1u << 1) | (1u << 2) | (6u << 4);
  uint32_t* constants = s.sent.constants.data();
  const float a = 1000.0f / (1000.0f - 0.1f);
  const float rows[16] = {px, 0, 0, 0, 0, piece.py, 0, 0, 0, 0, a, -0.1f * a, 0, 0, 1.0f, 0};
  const float none[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  const uint32_t matrix = piece.vertex == kSpriteVertex ? 0 : kMatrixFloat;
  for (int i = 0; i < 4; ++i) constants[kVertexFloat * 4 + i] = float_bits(piece.color[i] * 0.5f);
  for (int i = 0; i < 16; ++i) constants[matrix * 4 + i] = float_bits(piece.flat ? none[i] : rows[i]);
  if (piece.vertex == kSlitVertex) {
    for (int i = 0; i < 12; ++i) constants[kWorldFloat * 4 + i] = float_bits(i % 4 == 3 ? piece.place[i / 4] : none[i]);
  }
  for (int i = 0; i < 4; ++i) constants[(256 + kPixelFloat) * 4 + i] = float_bits(0.5f);
  uint32_t fetch[6];
  if (piece.texture == kGun) fetch_of(kGun, 18, 512, 512, 512, fetch);         // k_DXT1
  else if (piece.texture == kAtlas) fetch_of(kAtlas, 6, 256, 256, 256, fetch);  // k_8_8_8_8
  else fetch_of(kWhite, 6, 2, 2, 32, fetch);
  std::memcpy(&s.sent.fetch[6 * kTextureFetch], fetch, sizeof(fetch));
  s.sent.fetch[0] = at | 3u;
  s.sent.fetch[1] = 2u | ((64 / 4) << 2);
  // The inline vertices' stream (slot 95), as the game's DrawVerticesUP leaves it, with no streams 1 and 2.
  s.sent.fetch[31 * 6 + 0] = 1, s.sent.fetch[31 * 6 + 1] = 0;
  s.sent.fetch[31 * 6 + 2] = piece.buffers ? 0 : 1, s.sent.fetch[31 * 6 + 3] = 0;
  s.sent.fetch[31 * 6 + 4] = at | 3u;
  s.sent.fetch[31 * 6 + 5] = 2u | ((64 / 4) << 2);

  DrawCall call;
  call.state = &s;
  call.part = part_;
  call.program_control = kProgramControl;
  call.vertex_hash = piece.vertex;
  call.pixel_hash = piece.pixel;
  call.pixel_loaded = true;
  call.surfaces[0] = surfaces_[0];
  if (!piece.flat) call.surfaces[4] = surfaces_[4];
  call.frame = frames + 1;

  const DrawResult result = session.draw(call);
  expect(result == DrawResult::kDrawn || (hud_hidden && result == DrawResult::kLeftOut),
         std::string("a draw: ") + draw_result_name(result));
  ++draws;
}

void Game::resolve(uint32_t caller, uint32_t address, bool depth) {
  features::ResolveCall call;
  call.caller = caller;
  call.surface_bound = true;
  call.surface_depth = depth;
  call.surface_width = kWidth;
  call.surface_height = kHeight;
  call.has_texture = true;
  fetch_of(address, depth ? 23u : 6u, kWidth, kHeight, kWidth, call.fetch);
  told.resolve_before(call);
  if (!depth) {
    HostResolveCall host;
    host.has_texture = true;
    std::memcpy(host.fetch, call.fetch, sizeof(host.fetch));
    host.dest_info = 6u << 7;
    expect(session.resolve(ResolvePlan(), host, surfaces_).copies == 1, "a Resolve is copied");
  }
  told.resolve_after(nullptr, 0);
}

bool Game::mask(features::CpuReads& reads, uint32_t address, uint32_t look, bool tiled, uint32_t endian) {
  constexpr uint32_t kSide = 64;
  const bf::device::State state = state_;
  GuestSurface surfaces[5];
  std::swap(surfaces[0], surfaces_[0]);
  surfaces_[0] = read_surface(0x3200, false, kSide, 0x500, (kSide - 1) << 18 | (kSide - 1) << 3);
  state_.targets.surface_info.value = kSide;
  state_.targets.info.value[0] = 0x500;
  const float transform[4] = {kSide / 2.0f, kSide / 2.0f, -(kSide / 2.0f), kSide / 2.0f};
  for (uint32_t i = 0; i < 4; ++i) state_.view.transform.value[i] = float_bits(transform[i]);
  state_.view.window_scissor.value[1] = kSide | (kSide << 16);
  ClearPlan clear;
  for (int i = 0; i < 4; ++i) clear.color[i] = float((look >> (4 * i)) & 0xF) / 15.0f;
  ClearOp op;
  op.target = 0;
  op.color = true;
  op.rect = {0, 0, int32_t(kSide), int32_t(kSide)};
  clear.ops.push_back(op);
  session.clear(clear, surfaces_);
  for (uint32_t i = 0; i < 5; ++i) {
    const float x = -0.95f + 0.37f * float(i), y = -0.9f + 0.11f * float((look + 3 * i) % 13);
    Piece shape = flat(x, y, x + 0.31f, y + 0.53f, kWorldVertex, kPlainPixel);
    for (int c = 0; c < 4; ++c) shape.color[c] = float((look >> i ^ 5 * i + 3 * uint32_t(c)) % 17) / 16.0f;
    draw(shape);
  }
  features::ResolveCall call;
  call.caller = kSceneCaller;
  call.surface_bound = true;
  call.surface_width = call.surface_height = kSide;
  call.has_texture = true;
  fetch_of(address, 6u, kSide, kSide, kSide, call.fetch);
  call.fetch[0] |= tiled ? 1u << 31 : 0u;
  call.fetch[1] = (call.fetch[1] & ~(3u << 6)) | endian << 6;
  told.resolve_before(call);
  HostResolveCall host;
  host.has_texture = true;
  std::memcpy(host.fetch, call.fetch, sizeof(host.fetch));
  host.dest_info = 6u << 7;
  expect(session.resolve(ResolvePlan(), host, surfaces_).copies == 1, "a mask's Resolve is copied");
  const features::ResolveOutcome& out = told.resolve_after(memory_.data(), memory_.size());
  expect(out.points.zeroed && out.points.destination.address == address, "a mask's Resolve is one the game reads");
  std::swap(surfaces[0], surfaces_[0]);
  state_ = state;
  return reads.record(address);
}

std::pair<uint32_t, uint32_t> Game::shadow_map() {
  const bf::device::State state = state_;
  GuestSurface surfaces[5];
  std::swap(surfaces, surfaces_);
  surfaces_[4] = read_surface(0x3300, true, kShadowSide, 0x600 | 1u << 16, (kShadowSide - 1) << 18 | (kShadowSide - 1) << 3);
  state_.targets.surface_info.value = kShadowSide;
  state_.targets.info.value[0] = 0;
  const float half = kShadowSide / 2.0f, transform[4] = {half, half, -half, half};
  for (uint32_t i = 0; i < 4; ++i) state_.view.transform.value[i] = float_bits(transform[i]);
  state_.view.window_scissor.value[1] = kShadowSide | (kShadowSide << 16);
  ClearPlan clear;
  ClearOp op;
  op.target = -1;
  op.depth = op.stencil = true;
  op.rect = {0, 0, int32_t(kShadowSide), int32_t(kShadowSide)};
  clear.ops.push_back(op);
  session.clear(clear, surfaces_);
  draw(quad(-4.0f, -2.0f, 4.0f, 2.0f, 10.0f));
  HostResolveCall host;
  host.flags = 4;  // the depth surface
  host.has_texture = true;
  fetch_of(kShadowMap, 23u, kShadowSide, kShadowSide, kShadowSide, host.fetch);
  host.dest_info = 23u << 7;
  ResolvePlan plan;
  plan.source = 4;
  plan.copy = ResolveCopy::kRaw;
  const HostResolveCounts done = session.resolve(plan, host, surfaces_);
  expect(done.copies + done.given == 1, "a shadow map's Resolve is copied, or gives its picture (draw/src/given.h)");
  Targets& targets = session.targets();
  const Target* target = targets.get(surfaces_[4], targets.kind_of(surfaces_[4], Binding::kDepthOnly));
  const ResolvedTexture* texture = session.resolved().find_newest(kShadowMap);
  std::swap(surfaces, surfaces_);
  state_ = state;
  return {target ? target->width : 0, texture ? texture->width : 0};
}

void Game::frame(const std::vector<Piece>& extra, const std::vector<Piece>& hud, bool mask) {
  const backend::Device& d = session.device();
  if (stamps_) {
    VkCommandBuffer cmd = session.frame_commands();
    d.fn.vkCmdResetQueryPool(cmd, stamps_, 0, 2);
    d.fn.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, stamps_, 0);
  }
  ClearPlan clear;
  clear.color[0] = 0.4f, clear.color[1] = 0.5f, clear.color[2] = 0.7f, clear.color[3] = 1.0f;
  ClearOp op;
  op.target = 0;
  op.color = true;
  op.rect = {0, 0, int32_t(kWidth), int32_t(kHeight)};
  clear.ops.push_back(op);
  op.target = -1;
  op.color = false;
  op.depth = op.stencil = true;
  clear.ops.push_back(op);
  session.clear(clear, surfaces_);

  Piece ground = quad(-400, -1.6f, 400, -1.6f, 1.0f);
  ground.corner[0][2] = ground.corner[1][2] = 600.0f;
  draw(ground);
  for (int i = 0; i < 6; ++i) {
    const float z = 12.0f + 9.0f * float(i), x = -14.0f + 6.0f * float(i);
    Piece box = quad(x, -1.6f, x + 4.0f, 2.5f, z);
    box.color[i % 3] = 0.8f;
    draw(box);
  }
  for (int i = 0; i < 3; ++i) {
    Piece tuft = quad(-3.0f + 2.0f * float(i), -1.6f, -2.4f + 2.0f * float(i), -1.0f, 6.0f + float(i));
    tuft.vertex = kTuftVertex;
    draw(tuft);
  }
  resolve(kAoCaller, kDepthCopy, true);
  for (const Piece& p : extra) draw(p);
  resolve(kSceneCaller, kScene, false);
  draw(flat(-1, -1, 1, 1, kWorldVertex, kPlainPixel));  // the composite
  if (mask) draw(flat(-1, -1, 1, 1, kMaskVertex, kMaskPixel));
  for (const Piece& p : hud) draw(p);
  told.present();
  if (stamps_) d.fn.vkCmdWriteTimestamp(session.frame_commands(), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, stamps_, 1);
  const bool open = session.commands_open();  // a change of the shadow scale submits what is recorded
  expect(session.end_frame() != 0 || !open, "the frame's submit");
  if (stamps_) {
    session.device().wait_idle();
    uint64_t at[2] = {};
    gpu_ms = d.fn.vkGetQueryPoolResults(d.handle, stamps_, 0, 2, sizeof(at), at, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS
                 ? double(at[1] - at[0]) * d.properties.limits.timestampPeriod * 1e-6
                 : -1.0;
  }
  ++frames;
}

void Game::world(const std::vector<Piece>& pieces, const std::function<void(size_t)>& drawn) {
  ClearPlan clear;
  clear.color[3] = 1.0f;
  ClearOp op;
  op.target = 0;
  op.color = true;
  op.rect = {0, 0, int32_t(kWidth), int32_t(kHeight)};
  clear.ops.push_back(op);
  op.target = -1;
  op.color = false;
  op.depth = op.stencil = true;
  clear.ops.push_back(op);
  session.clear(clear, surfaces_);
  for (size_t i = 0; i < pieces.size(); ++i) draw(pieces[i]), drawn(i);
}

std::map<std::string, std::string> Game::report(const char* feature) {
  std::map<std::string, std::string> out;
  FILE* f = std::tmpfile();
  if (!f) return out;
  for (features::GameFeature* g = features::game_features(); g; g = g->next) {
    if (g->report) g->report(f);
  }
  std::rewind(f);
  const std::string head = std::string("feature ") + feature + "\t";
  char buffer[512];
  while (std::fgets(buffer, sizeof(buffer), f)) {
    std::string text(buffer);
    if (text.compare(0, head.size(), head) != 0) continue;
    text.erase(0, head.size());
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) text.pop_back();
    const size_t tab = text.find('\t');
    if (tab != std::string::npos) out[text.substr(0, tab)] = text.substr(tab + 1);
  }
  std::fclose(f);
  return out;
}

long long Game::value(const char* feature, const char* name) {
  const auto lines = report(feature);
  const auto it = lines.find(name);
  return it == lines.end() ? -1 : std::atoll(it->second.c_str());
}

void set(const char* name, const char* value) {
  expect(rex::cvar::SetFlagByName(name, value), std::string("the setting ") + name + " is " + value);
}

// Reborn's patcher: it takes the atlas and turns every byte round.
int g_patched = 0;
bool patch(uint32_t width, uint32_t height, const uint8_t* guest, std::vector<uint8_t>& rgba, bool, uint32_t,
           const uint8_t*) {
  if (width != 256) return false;
  ++g_patched;
  rgba.resize(size_t(width) * height * 4);
  for (size_t i = 0; i < rgba.size(); ++i) rgba[i] = uint8_t(~guest[i]);
  return true;
}

// ---- The checks ----

void test_defaults(Game& g, int frames) {
  for (int i = 0; i < frames; ++i) g.frame();
  expect(g.value("aa", "on") == 1 && g.value("aa", "applied") >= frames - 1, "antialiasing at every scene copy");
  expect(g.value("ao", "ready") == 1 && g.value("ao", "gtao applied") == frames && g.value("ao", "ssgi applied") == frames,
         "the occlusion and the global light in every frame");
  expect(g.value("ao", "keep out masks") == frames || g.value("ao", "masks") == frames,
         "the undergrowth kept out in every frame");
  expect(g.value("extras", "textures") == 1, "the texture patcher is there");
  expect(g.value("extras", "skin ready") == 0 && g.value("extras", "scope ready") == 0, "no skin, no scope made");
  expect(g.hooks() == 0 && g.classed() == 0, "no draw is hooked and none classed twice");
}

void test_settings(Game& g) {
  auto applied = [&](const char* feature, const char* name) { return g.value(feature, name); };
  // The method of the antialiasing, and none.
  for (const char* method : {"cmaa2", "fxaa", "smaa"}) {
    set("native_x_renderer_antialiasing", method);
    g.frame();
    const long long before = applied("aa", "applied");
    g.frame(), g.frame();
    expect(applied("aa", "applied") == before + 2, std::string("antialiasing by ") + method);
  }
  set("native_x_renderer_antialiasing", "off");
  g.frame();
  long long before = applied("aa", "applied");
  g.frame(), g.frame();
  expect(applied("aa", "applied") == before, "antialiasing off");
  // The occlusion and the global light, each off, then both.
  set("native_ao_mode", "0");
  g.frame();
  before = applied("ao", "gtao applied");
  long long light = applied("ao", "ssgi applied");
  g.frame(), g.frame();
  expect(applied("ao", "gtao applied") == before && applied("ao", "ssgi applied") == light + 2, "the occlusion off");
  set("native_gi_mode", "0");
  g.frame();
  light = applied("ao", "ssgi applied");
  g.frame(), g.frame();
  expect(applied("ao", "ssgi applied") == light, "the global light off");
  set("native_ao_mode", "2"), set("native_gi_mode", "2"), set("native_gi_quality", "3");
  g.frame();
  before = applied("ao", "gtao applied"), light = applied("ao", "ssgi applied");
  g.frame(), g.frame();
  expect(applied("ao", "gtao applied") == before + 2 && applied("ao", "ssgi applied") == light + 2, "both on again");
  set("native_ao_mode", "1"), set("native_gi_mode", "1"), set("native_gi_quality", "2");
  set("native_x_renderer_antialiasing", "smaa");
  // The shadows.
  expect(g.session.targets().shadow_scaled() == false, "the shadows' own scale by default");
  set("native_x_renderer_shadow_scale", "4");  // above the render scale, else it does nothing
  g.frame();
  expect(g.session.targets().shadow_scaled() && g.session.targets().shadow_scale().x == 4.0f, "the shadow scale 4");
  // D953: while playing, the maps of the old scale are not used again.
  for (const char* scale : {"4", "3", "4", "0", "3", "0"}) {
    set("native_x_renderer_shadow_scale", scale);
    g.frame();
    const float times = *scale == '0' ? g.session.scale() : float(*scale - '0');
    const uint32_t want = uint32_t(kShadowSide * times + 0.5f);
    for (int i = 0; i < 2; ++i) {
      const auto [target, texture] = g.shadow_map();
      expect(target == want && texture == want, std::string("a shadow map at the scale ") + scale + ": " +
                                                    std::to_string(target) + " and " + std::to_string(texture));
      g.frame();
    }
  }
  expect(!g.session.targets().shadow_scaled(), "the shadow scale back");
  for (const auto& [text, mode] : {std::pair("softer", SoftShadowMode::kSofter), std::pair("soft", SoftShadowMode::kSoft),
                                   std::pair("off", SoftShadowMode::kOff)}) {
    set("native_x_renderer_soft_shadows", text);
    g.frame();
    expect(g.session.soft_shadows().mode() == mode, std::string("soft shadows ") + text);
  }
}

// With every feature off that needs them no draw is told, and what does without them goes on.
void test_untold(Game& g, const std::vector<Piece>& hud) {
  const auto views = [&] { return g.told.frame().counts().view_starts; };
  expect(g.told.tells_draws(), "the occlusion is on: the draws are told");
  set("native_ao_mode", "0"), set("native_gi_mode", "0");
  uint64_t seen = views();
  g.frame();  // told to its end, where the settings are read
  expect(views() == seen + 1 && !g.told.tells_draws(), "both off: this frame's draws were told, the next one's are not");
  const long long smoothed = g.value("aa", "applied"), asked = g.value("extras", "asked between presents");
  const int patched = g_patched;
  g.frame({}, hud);
  api::RepatchTextures("the test, with no draw told");
  g.frame({}, hud);
  expect(views() == seen + 1, "no draw told in two frames");
  expect(g.value("aa", "applied") == smoothed + 2, "the scene antialiased all the same");
  expect(g_patched == patched + 1 && g.value("extras", "asked between presents") == asked + 1,
         "the atlas offered again in the same frame");
  // The HUD hidden: from the next draw on, and to the end of the frame in which it is shown again.
  g.told.set_hud_hidden(true);
  expect(g.told.tells_draws(), "the HUD hidden: the draws are told");
  g.frame();
  expect(views() == seen + 2 && g.told.tells_draws(), "a whole frame of them");
  g.told.set_hud_hidden(false);
  g.frame();
  expect(views() == seen + 3 && !g.told.tells_draws(), "the HUD shown: told no more after this frame");
  // Each effect asks for them by itself, and has the whole frame after the one that read its setting.
  for (const auto& [setting, count] : {std::pair("native_ao_mode", "gtao applied"), std::pair("native_gi_mode", "ssgi applied")}) {
    set(setting, "1");
    seen = views();
    const long long before = g.value("ao", count);
    g.frame();
    expect(views() == seen && g.told.tells_draws() && g.value("ao", count) == before, std::string(setting) + " on: from the next frame");
    g.frame(), g.frame();
    expect(views() == seen + 2 && g.value("ao", count) == before + 2, std::string(setting) + " on: in every frame");
    set(setting, "0");
    g.frame();
    expect(!g.told.tells_draws(), std::string(setting) + " off again");
  }
  set("native_ao_mode", "1"), set("native_gi_mode", "1");
  g.frame();
  expect(g.told.tells_draws(), "both on: told again");
}

// The graphics card's time of the frame's parts, as Reborn's benchmark report and its black box ask for it.
void test_sections(Game& g) {
  using Total = std::pair<double, uint64_t>;  // ms, frames
  const auto totals = [] {
    std::map<std::string, Total> out;
    api::GpuSectionTotal t[64];
    const uint32_t n = api::GpuSectionTotals(t, 64);
    for (uint32_t i = 0; i < n; ++i) out[t[i].name] = {t[i].ms, t[i].frames};
    return out;
  };
  const auto run = [&](int count, bool wait) {
    for (int i = 0; i < count; ++i) {
      g.frame();
      if (wait) g.session.device().wait_idle();
    }
  };
  run(3, true);
  expect(totals().empty(), "no part is timed while the setting is off");

  set("native_x_renderer_gpu_sections", "true");
  run(1, true);  // at its end the setting is seen
  const uint64_t first = g.frames + 1;
  constexpr int kTimed = 12;
  run(kTimed, true);
  set("native_x_renderer_gpu_sections", "false");
  run(1, true);  // the last one is read at the next frame's end; this one was begun before the setting went
  run(1, true);
  auto t = totals();
  const std::vector<std::string> parts = {
      "GTAO", "SSGI", "AA", "the game's 3D view", "(GTAO's depth and normals)", "(GTAO's occlusion and blur)",
      "(GTAO's history and apply)", "(SSGI's depth and normals)", "(SSGI's light and gather)",
      "(SSGI's history and blur)", "(SSGI's composite)"};
  for (const std::string& name : parts) {
    expect(t.count(name) && t[name].second == kTimed + 1 && t[name].first > 0,
           name + " in each frame: " + std::to_string(t[name].second));
  }
  expect(t.size() == parts.size(), "and no other part: " + std::to_string(t.size()));
  // The parts of an effect lie in it. They fill most of it in the frame where no other program had the card between two of
  // them: 0.78 was seen in this small picture, where an effect takes a tenth of a millisecond.
  for (const std::string effect : {"GTAO", "SSGI"}) {
    double filled = 0;
    for (int i = 0; i < kTimed; ++i) {
      api::GpuSection of[16];
      const uint32_t n = api::GpuSectionsOfFrame(first + i, of, 16);
      double whole = 0, sum = 0;
      for (uint32_t k = 0; k < n; ++k) {
        const std::string name = of[k].name;
        if (name == effect) whole = of[k].ms;
        else if (name.rfind("(" + effect, 0) == 0) sum += of[k].ms;
      }
      expect(whole > 0 && sum > 0 && sum <= whole * 1.001,
             "the parts of " + effect + " lie in it: " + std::to_string(sum) + " of " + std::to_string(whole));
      filled = std::max(filled, whole > 0 ? sum / whole : 0);
    }
    expect(filled > 0.5, "and fill it: " + std::to_string(filled));
  }
  expect(t["the game's 3D view"].first > t["GTAO"].first + t["SSGI"].first, "both effects lie in the view");
  api::GpuSection of[8];
  const uint32_t n = api::GpuSectionsOfFrame(first + 3, of, 8);
  // The antialiasing comes after the view. When another program has the card just then, it is the longest of the frame.
  std::string listed;
  double view = 0, inside = 0;
  for (uint32_t i = 0; i < n; ++i) {
    const std::string name = of[i].name;
    listed += (i ? ", " : "") + name + " " + std::to_string(of[i].ms);
    if (name == "the game's 3D view") view = of[i].ms;
    else if (name != "AA") inside = std::max(inside, double(of[i].ms));
  }
  std::printf("the parts of one frame: %s\n", listed.c_str());
  expect(n == 8 && view > 0 && view >= inside, "of one frame, the view longer than each part in it: " + listed);
  for (uint32_t i = 1; i < n; ++i) expect(of[i].ms <= of[i - 1].ms, "the longest first");
  expect(api::GpuSectionsOfFrame(first - 1, of, 8) == 0, "none of a frame that was not timed");

  // One frame in three, and the whole frame that the program times itself.
  set("native_x_renderer_gpu_sections_every", "3"), set("native_x_renderer_gpu_sections", "true");
  run(1, true);
  const uint64_t from = g.frames;
  run(9, true);
  features::GpuSections::whole_frame(300, 1.5), features::GpuSections::whole_frame(301, 100.0);
  run(4, true);
  uint64_t want = 0;
  for (uint64_t frame = from + 1; frame < g.frames; ++frame) want += frame % 3 == 0;
  auto u = totals();
  expect(u["AA"].second - t["AA"].second == want, "one frame in three: " + std::to_string(u["AA"].second - t["AA"].second));
  expect(u["the whole frame"].first == 1.5 && u["the whole frame"].second == 1, "the whole frame");

  // Faster than the card: a frame is timed or left out, and nothing waits.
  set("native_x_renderer_gpu_sections_every", "1");
  run(2, true);
  const uint64_t before = totals()["AA"].second, left_out = g.told.sections().frames_left_out();
  run(40, false);
  g.session.device().wait_idle();
  run(2, true);
  expect(totals()["AA"].second - before + g.told.sections().frames_left_out() - left_out == 42,
         "each frame timed or left out");

  // With no draw told the view is not known; the antialiasing is timed all the same.
  set("native_ao_mode", "0"), set("native_gi_mode", "0");
  run(3, true);
  t = totals();
  run(4, true);
  u = totals();
  expect(u["AA"].second == t["AA"].second + 4 && u["the game's 3D view"].second == t["the game's 3D view"].second,
         "with no draw told");
  set("native_ao_mode", "1"), set("native_gi_mode", "1"), set("native_x_renderer_gpu_sections", "false");
  run(3, true);
}

// The graphics card's speed, which a new install's automatic settings wait for.
void test_benchmark(Game& g) {
  double ms = 0;
  g.frame();
  expect(!api::GpuBenchmarkResult(&ms), "no speed of the card before Reborn asks");
  api::GpuBenchmarkStart();
  int frames = 0;
  for (; frames < 20000 && !api::GpuBenchmarkResult(&ms); ++frames) {
    g.frame();
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  std::printf("the graphics card's benchmark: %.3f ms after %d frames\n", ms, frames);
  expect(api::GpuBenchmarkResult(&ms) && ms > 0.2 && ms < 5000.0, "the card's speed");
  api::GpuBenchmarkStart();  // once a run
  for (int i = 0; i < 3; ++i) g.frame();
  double again = 0;
  expect(api::GpuBenchmarkResult(&again) && again == ms, "and it stays");
}

void test_textures(Game& g) {
  Piece sprite = flat(-0.9f, -0.9f, -0.8f, -0.8f, kSpriteVertex, kSpritePixel);
  sprite.texture = kAtlas;
  api::SetTexturePatcher(&patch);
  const std::vector<Piece> hud = {sprite, sprite, sprite};
  g.frame({}, hud);
  g.frame({}, hud), g.frame({}, hud);
  expect(g_patched == 1, "the atlas is offered once: " + std::to_string(g_patched));
  const long long asked = g.value("extras", "asked between presents");
  api::RepatchTextures("the test");
  g.frame({}, hud);
  expect(g_patched == 2, "and once more after RepatchTextures, in the same frame: " + std::to_string(g_patched));
  expect(g.value("extras", "asked between presents") == asked + 1, "the patcher looked at one Resolve");
  g.frame({}, hud);
  expect(g_patched == 2 && g.value("extras", "asked between presents") == asked + 1, "and not again");
  test_untold(g, hud);
}

// The word of a guest texel's place in a tiled texture, and the words' endian, as NativeXRenderer's kReadBackShader
// (blit.cpp of 0.4.8.12, MIT, Copyright (c) 2026 Gustavo Garcia) writes them.
uint32_t reference_offset(int x, int y, uint32_t pitch) {
  const int p = int((pitch + 31u) & ~31u);
  const int macro = ((x >> 5) + (y >> 5) * (p >> 5)) << (2 + 7);
  const int micro = ((x & 7) + ((y & 0xE) << 2)) << 2;
  const int offset = macro + ((micro & ~0xF) << 1) + (micro & 0xF) + ((y & 1) << 4);
  return uint32_t(((offset & ~0x1FF) << 3) + ((y & 16) << 7) + ((offset & 0x1C0) << 2) +
                  (((((y & 8) >> 2) + (x >> 3)) & 3) << 6) + (offset & 0x3F));
}
uint32_t reference_swap(uint32_t v, uint32_t endian) {
  if (endian == 1u) return ((v & 0x00FF00FFu) << 8) | ((v >> 8) & 0x00FF00FFu);
  if (endian == 2u) return (v << 24) | ((v & 0xFF00u) << 8) | ((v >> 8) & 0xFF00u) | (v >> 24);
  if (endian == 3u) return (v << 16) | (v >> 16);
  return v;
}

// The undergrowth's masks: in guest memory once the GPU is past them, zero until then.
void test_cpu_reads(Game& g) {
  features::CpuReads reads;
  reads.start(g.session, g.memory(0), kMemoryBytes);
  struct Mask {
    uint32_t address, look;
    bool tiled;
    uint32_t endian;
  };
  // The last one goes over the first in the same submit: the first one's texels must not stay.
  const std::vector<Mask> masks = {{kMasks, 0x1234, true, 2},           {kMasks + 0x4000, 0x2F81, true, 2},
                                   {kMasks + 0x8000, 0x7A3C, false, 2}, {kMasks + 0xC000, 0x5B19, true, 0},
                                   {kMasks + 0x10000, 0x9E07, true, 1}, {kMasks + 0x14000, 0x4D62, false, 3},
                                   {kMasks, 0x8C55, true, 2}};
  std::memset(g.memory(kMasks), 0xAB, masks.size() * 0x4000);
  for (const Mask& m : masks) expect(g.mask(reads, m.address, m.look, m.tiled, m.endian), "a mask is taken");
  auto words = [&](uint32_t address) {
    std::vector<uint32_t> out(64 * 64);
    std::memcpy(out.data(), g.memory(address), out.size() * 4);
    return out;
  };
  const std::vector<uint32_t> zeros(64 * 64);
  reads.finish(g.session.last_submit());  // the submits before them
  bool zero = true;
  for (size_t i = 0; i + 1 < masks.size(); ++i) zero &= words(masks[i].address) == zeros;
  expect(zero && reads.counts().written == 0, "a mask's memory is zero until the GPU is past it");
  const uint64_t point = g.session.flush();
  expect(point && g.session.device().graphics.wait(point), "the masks' submit");
  std::thread([&] { reads.finish(point); }).join();  // as the thread of the game's fences does
  const features::CpuReads::Counts c = reads.counts();
  expect(c.recorded == masks.size() && c.written == c.recorded && c.held == c.recorded && c.refused == 0 &&
             c.buffers == c.recorded,
         "every mask is written");
  for (size_t i = 1; i < masks.size(); ++i) {
    const Mask& m = masks[i];
    HostSession::Picture picture;
    if (!expect(g.session.read_resolved(m.address, picture) && picture.bytes_per_texel == 4, "a mask read back")) continue;
    const float scale = float(picture.width) / 64.0f;
    std::vector<uint32_t> want(64 * 64);
    std::map<uint32_t, int> values;
    for (int y = 0; y < 64; ++y) {
      for (int x = 0; x < 64; ++x) {
        const uint8_t* from = &picture.texels[(size_t((float(y) + 0.5f) * scale) * picture.width +
                                               size_t((float(x) + 0.5f) * scale)) * 4];
        const uint32_t v = uint32_t(from[0]) | uint32_t(from[1]) << 8 | uint32_t(from[2]) << 16 | uint32_t(from[3]) << 24;
        ++values[v];
        want[(m.tiled ? reference_offset(x, y, 64) : uint32_t(y * 64 + x) * 4) / 4] = reference_swap(v, m.endian);
      }
    }
    expect(values.size() >= 4, "a mask has shapes");
    expect(words(m.address) == want, "mask " + std::to_string(i) + "'s texels are in guest memory, in its layout");
  }
  // The buffers are used again, and what is not one of ours is refused.
  expect(g.mask(reads, kMasks, 0x1111, true, 2) && reads.counts().buffers == c.buffers, "a buffer used again");
  expect(!reads.record(kScene + 0x1000) && reads.counts().refused == 1, "no texture, no copy");
  reads.stop();
  reads.finish(~uint64_t(0) - 1);
  expect(reads.counts().written == c.written, "nothing is written once it is stopped");
}

std::vector<Piece> gun() {
  std::vector<Piece> out;
  for (int i = 0; i < 3; ++i) {
    Piece p = quad(0.05f + 0.1f * float(i), -0.3f, 0.15f + 0.1f * float(i), -0.1f, 0.5f + 0.1f * float(i));
    p.vertex = kGunVertex;
    p.py = 2.6f;
    p.z_min = 1.0f, p.z_max = 0.0133f;
    p.texture = kGun;
    out.push_back(p);
  }
  return out;
}

// The fetch words a draw sends while a texture filter is forced, against NativeXRenderer's rule of 13 Nov 2026 written
// out: bit 21 of word 4 is the sign of the texture's own LOD bias, and a negative one becomes none, only for the
// constants the draw's shaders sample. The same with the offsets that the shorter shaders take ready made
// (translator_config.h, SentTexture), which a constant of vertex buffers never gets.
void test_forced_filter(Game& g) {
  Samplers& samplers = g.session.samplers();
  const int32_t was = samplers.anisotropic_override;
  const bool ready = samplers.ready_offsets;
  std::mt19937 random(5);
  uint32_t fetch[32][6], changed[32][6];
  uint32_t copies = 0;
  for (int round = 0; round < 800; ++round) {
    samplers.ready_offsets = round >= 400;
    for (auto& words : fetch) {
      for (uint32_t& word : words) word = random();
      if (round % 4 == 0) words[4] &= ~(1u << 21);  // no texture of the draw has a negative bias
    }
    const uint32_t used = random() & random();
    samplers.anisotropic_override = round % 8 - 1;
    const uint32_t* sent = samplers.sent_fetch(fetch, used, changed);
    const bool forced = samplers.anisotropic_override >= 2 && samplers.anisotropic_override < 6;
    bool same = true;
    for (uint32_t c = 0; c < 32; ++c) {
      uint32_t want[6];
      std::memcpy(want, fetch[c], sizeof(want));
      if (used >> c & 1) {
        const bool vertices = samplers.ready_offsets && (want[0] & 1);
        if (samplers.ready_offsets && !vertices) bf_shaders::SentTexture(fetch[c], want);
        if (forced && !vertices && (want[4] >> 21 & 1)) want[4] &= 0xFFC00FFFu;
      }
      same = same && !std::memcmp(sent + 6 * size_t(c), want, sizeof(want));
    }
    expect(same, "the fetch words under a forced filter");
    expect(forced || samplers.ready_offsets || sent == fetch[0], "no copy without a forced filter");
    copies += !samplers.ready_offsets && sent != fetch[0];
  }
  expect(copies > 100, "some draws had a negative bias");
  samplers.anisotropic_override = was;
  samplers.ready_offsets = ready;
}

// What the game says every frame of its own, and what counts for a quarter second only: said again and again, however
// long the frames take on a busy PC.
class Saying {
 public:
  explicit Saying(std::function<void()> word) : word_(std::move(word)) {
    say();
    thread_ = std::thread([this] {
      while (!done_) {
        say();
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      }
    });
  }
  ~Saying() {
    done_ = true;
    thread_.join();
  }
  void begin() { gap_ = 0; }
  // Whether each word since the last begin() still counted when the next one came. On a PC with more work than
  // processors this whole program stands still for longer now and then.
  bool counted() const { return std::max<int64_t>(gap_, milliseconds() - last_) < 200; }

 private:
  static int64_t milliseconds() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
  }
  void say() {
    word_();
    const int64_t now = milliseconds();
    gap_ = std::max<int64_t>(gap_, now - last_);
    last_ = now;
  }

  std::function<void()> word_;
  std::atomic<int64_t> last_{milliseconds()}, gap_{0};
  std::atomic<bool> done_{false};
  std::thread thread_;
};

// Draws, and draws again when a word did not count for a while in between: what was drawn then says nothing.
void while_said(std::initializer_list<Saying*> words, const std::function<void()>& draws) {
  for (int i = 0; i < 50; ++i) {
    for (Saying* word : words) word->begin();
    draws();
    if (std::all_of(words.begin(), words.end(), [](const Saying* word) { return word->counted(); })) return;
    std::printf("the PC kept this program waiting: drawn again\n");
  }
}

void test_skin(Game& g, int frames) {
  g.frame(gun());
  expect(g.hooks() == 0, "no skin: no draw hooked");
  auto worn = std::make_unique<Saying>([] { api::SetWeaponSkin(1); });
  long long overlays = 0, shots = 0;
  while_said({worn.get()}, [&] {
    // Below 0: no such count yet.
    overlays = std::max(0ll, g.value("extras", "skin overlay draws"));
    shots = std::max(0ll, g.value("extras", "skin shots"));
    for (int i = 0; i < frames; ++i) {
      if (i % 3 == 0) api::WeaponSkinShot();
      g.frame(gun());
    }
  });
  overlays = g.value("extras", "skin overlay draws") - overlays, shots = g.value("extras", "skin shots") - shots;
  expect(g.hooks() == 1 && g.classed() > 0, "a skin worn: the draws hooked and classed");
  expect(g.value("extras", "skin ready") == 1 && g.value("extras", "skin draws not classed") == 0, "the skin is made");
  expect(g.value("extras", "skin copies made") >= 1 && g.value("extras", "skin copies created") == 1, "its copy");
  expect(g.value("extras", "skin views given") >= 3, "drawn with");
  expect(g.value("extras", "skin mesh drawn") >= 3 && g.value("extras", "skin mesh failed") == 0, "the light on the mesh");
  expect(overlays >= frames - 2 && g.value("extras", "skin overlay failed") == 0, "the overlay");
  expect(g.value("extras", "skin no targets") == 0 && shots == (frames + 2) / 3,
         "the scene's targets were there, the shots were heard");
  // By night after the composite.
  bf_features_extras_set_sky(0.8f, 0.0f);
  while_said({worn.get()}, [&] {
    g.frame(gun());
    overlays = g.value("extras", "skin overlay draws");
    for (int i = 0; i < 3; ++i) g.frame(gun());
  });
  expect(g.value("extras", "skin overlay draws") == overlays + 3 && g.value("extras", "skin no targets") == 0,
         "the overlay after the night");
  bf_features_extras_set_sky(0.0f, 0.0f);
  // Taken off: a quarter second after the last SetWeaponSkin.
  worn.reset();
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  g.frame(gun());
  const uint64_t asked = g.classed();
  g.frame(gun());
  expect(g.hooks() == 0 && g.classed() == asked, "the skin off: no draw hooked");
}

// The constants 4 to 10 that the last draw of a shader was given, by a hook behind the features'.
// The one program of the weather's that its mask is drawn with.
std::vector<uint8_t> g_mask_program;

// A target's one sample image, four bytes a pixel.
std::vector<uint8_t> pixels_of(HostSession& session, const GuestSurface& surface) {
  std::vector<uint8_t> out;
  Target* target = session.targets().get(surface);
  backend::Buffer back;
  const VkDeviceSize bytes = target ? VkDeviceSize(target->width) * target->height * 4 : 0;
  if (!expect(target && session.allocator().make_buffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                                        backend::MemoryUse::kReadback, back), "a read back")) {
    return out;
  }
  const VkCommandBuffer cmd = session.frame_commands();
  session.targets().use(cmd, *target, TargetUse::kTransferSource);
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {target->width, target->height, 1};
  session.device().fn.vkCmdCopyImageToBuffer(cmd, target->image.handle, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                             back.handle, 1, &region);
  const uint64_t point = session.flush();
  expect(point && session.device().graphics.wait(point), "the read back's submit");
  session.allocator().invalidate(back.memory);
  out.assign(back.data(), back.data() + bytes);
  session.allocator().destroy(back);
  return out;
}

// The weather's mask of the view (weather/game/scene_masks.h): each pixel of it must be of what the pixel's first sample
// shows and of nothing hidden, with 1, 2 and 4 samples. The scene: the ground, walls turned every way, leaning cards.
void test_weather_mask(Game& g, uint32_t seed) {
  namespace weather = bf::render::weather;
  namespace gfx = bf::render::gfx;
  HostSession& session = g.session;
  Targets& targets = session.targets();
  gfx::IRenderDevice device;
  gfx::IDeviceContext context(device);
  std::string error;
  Blitter blitter;
  device.create(session.device(), session.allocator(), session.device().graphics);
  if (!expect(blitter.create(session.device(), session.device().graphics, &error), "the blitter: " + error)) return;
  struct Kind {
    uint8_t channels, texel[4];
    bool vehicle;
  };
  // Nothing, foliage, a road, white grass, a palm, cloth, a vehicle.
  constexpr Kind kKinds[] = {{0, {0, 0, 0, 0}, false},   {1, {255, 0, 0, 0}, false}, {2, {0, 255, 0, 0}, false},
                             {4, {0, 0, 255, 0}, false}, {8, {0, 0, 0, 255}, false}, {16, {0, 0, 0, 128}, false},
                             {0, {0, 0, 0, 204}, true}};
  std::mt19937 dice(seed);
  auto real = [&](float lo, float hi) { return lo + (hi - lo) * float(dice() >> 8) / float(1 << 24); };
  const uint32_t size = (kWidth - 1) << 18 | (kHeight - 1) << 3;
  const GuestSurface shown = read_surface(0x3400, false, kWidth, 0x400, size);
  const GuestSurface masked = read_surface(0x3500, false, kWidth, 0x500, size);
  weather::SurfaceMask mask;
  weather::SnowModels models;
  uint64_t pixels = 0, wrong = 0, inside = 0, marked = 0;
  for (int round = 0; round < 9; ++round) {
    const uint32_t samples = 1u << (round % 3);
    session.set_msaa(int32_t(samples));
    std::vector<Piece> pieces;
    std::vector<Kind> kinds;
    auto add = [&](std::initializer_list<float> at) {
      Piece p;
      int i = 0;
      for (float v : at) p.corner[i / 3][i % 3] = v, ++i;
      // The test's shader gives half of it and half of the white texture: 127.5 and twice the draw's number.
      p.color[0] = float(pieces.size() + 1) * 2.0f / 127.5f, p.color[1] = p.color[2] = 0.0f;
      pieces.push_back(p);
      kinds.push_back(kKinds[dice() % std::size(kKinds)]);
    };
    add({-300, -1.6f, 400, 300, -1.6f, 400, -3, -1.6f, 0.8f, 3, -1.6f, 0.8f});
    for (int i = 0; i < 60; ++i) {
      const float z = real(2.0f, 60.0f), x = real(-0.8f, 0.8f) * z, w = real(0.3f, 4.0f), turn = real(-4.0f, 4.0f);
      const float top = -1.6f + real(0.3f, 4.0f), lean = real(-1.5f, 1.5f), far = std::max(1.0f, z + turn);
      add({x, top, std::max(1.0f, z + lean), x + w, top, std::max(1.0f, far + lean), x, -1.6f, z, x + w, -1.6f, far});
    }
    weather::SurfaceMask::Wants wants;
    wants.channels = 1 | 2 | 4 | 8 | 16 | 32;
    wants.near_side = true;
    mask.set(wants);
    g.world(pieces, [&](size_t i) {
      weather::ShaderFacts facts;
      facts.channels = kinds[i].channels;
      mask.drawn(session.draws(), features::DrawInfo(), facts, nullptr, models, kinds[i].vehicle, false);
    });
    Target *color = targets.get(g.surface(0)), *depth = targets.get(g.surface(4));
    Target *first = targets.get(shown), *seen = targets.get(masked);
    if (!expect(color && depth && first && seen && (depth->msaa ? depth->msaa_samples : 1) == samples, "the targets")) {
      break;
    }
    session.target_read(depth);
    const VkCommandBuffer cmd = session.frame_commands();
    const BlitRect all{0, 0, color->width, color->height};
    auto into = [&](Target& to, BlitSource kind, VkImageView from, const BlitOptions& options) {
      targets.use(cmd, to, TargetUse::kAttachment);
      expect(blitter.copy(cmd, kind, from, VK_NULL_HANDLE, all, {to.attachment, to.format, to.width, to.height}, all,
                          options), "a copy");
    };
    BlitOptions of_first;
    if (color->msaa) targets.use(cmd, *color, color->msaa, TargetUse::kSampled);
    else targets.use(cmd, *color, TargetUse::kSampled);
    if (color->msaa) of_first.samples = samples, of_first.sample = 0;
    into(*first, color->msaa ? BlitSource::kColorMsaa : BlitSource::kColor,
         color->msaa ? color->msaa.sampled : color->sampled, of_first);
    gfx::ImportedImage image;
    image.name = "the scene's depth";
    image.image = depth->image.handle, image.format = depth->format;
    image.width = depth->width, image.height = depth->height;
    image.attachment = depth->attachment, image.sampled = depth->sampled;
    image.bind = gfx::BIND_SHADER_RESOURCE | gfx::BIND_DEPTH_STENCIL;
    gfx::RefCntAutoPtr<gfx::ITexture> taken;
    device.Import(image, &taken);
    taken->set_usage({depth->layout, depth->stages, depth->access});
    context.begin(cmd);
    gfx::ITextureView* const made = mask.draw(device, context, session.draws(), taken, *depth);
    if (expect(made != nullptr, "the mask")) {
      context.use(made->GetTexture(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_SHADER_READ_BIT);
    }
    context.end();
    depth->layout = taken->usage().layout, depth->stages = taken->usage().stages, depth->access = taken->usage().access;
    if (made) into(*seen, BlitSource::kColor, made->handle(), BlitOptions());
    const std::vector<uint8_t> what = pixels_of(session, shown), is = pixels_of(session, masked);
    const uint32_t w = color->width, h = color->height;
    if (!expect(what.size() == size_t(w) * h * 4 && is.size() == what.size(), "the two pictures")) break;
    for (size_t i = 0; i < size_t(w) * h; ++i) {
      const uint8_t* const here = &what[i * 4];
      const int of = here[0] < 127 ? -1 : (here[0] - 127) / 2 - 1;  // the draw it shows, -1 for none
      const Kind& kind = of < 0 || size_t(of) >= kinds.size() ? kKinds[0] : kinds[size_t(of)];
      marked += kind.channels || kind.vehicle;
      bool right = true;  // (half of 255 is 127 or 128)
      for (int c = 0; c < 4; ++c) right &= std::abs(int(kind.texel[c]) - int(is[i * 4 + size_t(c)])) <= 1;
      if (right) continue;
      ++wrong;
      const uint32_t x = uint32_t(i % w), y = uint32_t(i / w);
      bool edge = false;
      for (uint32_t v = y ? y - 1 : 0; v <= std::min(y + 1, h - 1); ++v) {
        for (uint32_t u = x ? x - 1 : 0; u <= std::min(x + 1, w - 1); ++u) {
          edge |= std::memcmp(&what[(size_t(v) * w + u) * 4], here, 4) != 0;
        }
      }
      inside += !edge;
    }
    pixels += size_t(w) * h;
    mask.present();
    taken.Release();
    const uint64_t point = session.end_frame();
    device.submitted(point), blitter.close(point);
    ++g.frames;
    session.device().wait_idle();
    device.collect();
  }
  std::printf("the weather's mask: %llu pixels with 1, 2 and 4 samples, %llu of them marked, %llu not of what the first "
              "sample shows, %llu of those away from an edge\n", (unsigned long long)pixels, (unsigned long long)marked,
              (unsigned long long)wrong, (unsigned long long)inside);
  expect(marked * 4 > pixels && marked < pixels, "the mask marks something and not all");
  expect(!inside && wrong * 1000 < pixels, "the mask is right at every pixel");
  session.set_msaa(1);
  session.device().wait_idle();
  mask.release(&session.draws());
  blitter.destroy();
}

// A pass may draw beside a target's picture, and the target goes on with the other image (Targets::pass_beside). What the
// weather and the event keep of the scene must follow: a texture for each of the two and no new one every frame, and
// another one for a later image, also when the driver gives it the handles of one that is gone.
void test_target_textures(Game& g) {
  namespace gfx = bf::render::gfx;
  HostSession& session = g.session;
  Targets& targets = session.targets();
  gfx::IRenderDevice device;
  device.create(session.device(), session.allocator(), session.device().graphics);
  bf::render::weather::TargetTexture kept;
  const auto number = [&](Target& target) -> uint64_t {
    gfx::ITexture* const texture = kept.take(device, target, "the scene's colour");
    if (!expect(texture && texture->image() == target.image.handle, "the texture of the target's image")) return 0;
    const uint64_t of = texture->GetDefaultView(gfx::TEXTURE_VIEW_RENDER_TARGET)->id();
    kept.give_back();
    return of;
  };
  const bool beside = targets.beside();
  targets.set_beside(true, 0);  // however full the card is
  std::map<uint64_t, uint64_t> numbers;  // of each image, by the image's own
  for (int i = 0; i < 6; ++i) {
    if (i % 2 == 0) g.frame();
    Target* const color = targets.get(g.surface(0));
    const VkCommandBuffer cmd = session.frame_commands();
    VkImageView before = VK_NULL_HANDLE;
    Targets::Pass pass;
    if (!expect(color && cmd && targets.pass_beside(cmd, *color, before, pass), "a pass beside the picture")) break;
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = pass.pass, begin.framebuffer = pass.framebuffer;
    begin.renderArea = {{0, 0}, {pass.width, pass.height}};
    session.device().fn.vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
    session.device().fn.vkCmdEndRenderPass(cmd);
    const uint64_t of = number(*color);
    const auto [at, first] = numbers.emplace(color->image.serial, of);
    expect(of && (first || at->second == of), "an image keeps its texture");
  }
  expect(numbers.size() == 2 && numbers.begin()->second != numbers.rbegin()->second, "two images, a texture for each");
  if (const Target* const color = targets.get(g.surface(0))) {
    Target later;
    later.image = color->image, later.attachment = color->attachment, later.sampled = color->sampled;
    later.format = color->format, later.width = color->width, later.height = color->height;
    later.image.serial += 1u << 20;
    const uint64_t of = number(later);
    expect(of && of != numbers.begin()->second && of != numbers.rbegin()->second,
           "another one for a later image with the same handles");
    // The terrain's heights, of which only a view is known.
    bf::render::weather::GameTexture heights;
    bf::render::features::VertexTextureView view;
    std::memcpy(&view.view, &color->sampled, sizeof(color->sampled));
    view.image = color->image.serial, view.format = uint32_t(color->format);
    view.layout = uint32_t(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL), view.kind = 1;
    const auto taken = [&]() -> uint64_t {
      gfx::ITextureView* const of_view = heights.take(device, view, 64, "heights");
      return of_view ? of_view->id() : 0;
    };
    const uint64_t first = taken();
    expect(first && taken() == first, "the heights keep their texture");
    view.image += 1u << 20;
    expect(taken() != first, "the heights of another image with the same view handle get another texture");
    heights.release();
  }
  targets.set_beside(beside);
  session.device().wait_idle();
  kept.release();
  device.collect();
}

struct Given final : DrawHook {
  explicit Given(uint64_t of) : hash(of) {}
  uint64_t hash;
  float rows[7][4] = {};
  uint32_t calls() const override { return kHookConstants; }
  bool changes_constants(const DrawHookInfo&, uint32_t stage, uint64_t of) override { return !stage && of == hash; }
  void constants(const DrawHookInfo&, DrawConstants& c) override {
    for (uint32_t i = 0; i < 7; ++i) {
      if (const float* at = c.at(kMatrixFloat + i)) std::memcpy(rows[i], at, 16);
    }
  }
  bool close(uint32_t row, float x, float y, float z, float w) const {
    const float want[4] = {x, y, z, w};
    bool same = true;
    for (int i = 0; i < 4; ++i) same = same && std::abs(rows[row][i] - want[i]) < 1e-5f;
    return same;
  }
};

// The Iron Sight's move of the held weapon: the draws are looked at only while Reborn asks for it, and the gun's alone
// are moved. The skin draws the gun again as before. Then the move of a model at the eye of a vehicle's camera.
void test_moves(Game& g, int frames) {
  const float move[16] = {1, 0, 0, -0.02f, 0, 1, 0, 0.03f, 0, 0, 1, 0.01f, 0, 0, 0, 1};
  const float fov = 2.0f * std::atan(1.0f / gun().front().py) * 180.0f / 3.14159265f;
  g.frame(gun());
  expect(g.hooks() == 0 && g.value("moves", "draws moved") == 0, "no move: no draw hooked");
  auto worn = std::make_unique<Saying>([] { api::SetWeaponSkin(1); });
  auto aims = std::make_unique<Saying>([&] { api::SetWeaponLayerMove(move, fov); });
  long long moved = 0, looked = 0, lit = 0;
  uint64_t draws = 0;
  while_said({worn.get(), aims.get()}, [&] {
    g.frame(gun());  // told in this frame: the next is the first whose draws are looked at
    moved = g.value("moves", "draws moved"), looked = g.value("moves", "draws looked at");
    lit = g.value("extras", "skin mesh drawn");
    draws = g.draws;
    for (int i = 0; i < frames; ++i) g.frame(gun());
  });
  expect(g.hooks() == 2, "a move and a skin: the draws hooked");
  expect(g.value("moves", "draws moved") == moved + frames * (long long)gun().size(), "the gun's draws moved, no other");
  expect(g.value("moves", "draws looked at") == looked + (long long)(g.draws - draws), "each draw looked at once");
  expect(g.value("extras", "skin mesh drawn") == lit + frames * (long long)gun().size(), "the light on the moved gun");
  // P x move: the projection's rows with the shift in the view.
  const float py = gun().front().py, px = py * float(kHeight) / float(kWidth), a = 1000.0f / (1000.0f - 0.1f);
  auto given = std::make_unique<Given>(kGunVertex);
  g.session.draws().add_hook(given.get());
  while_said({aims.get()}, [&] { g.frame(gun()), g.frame(gun()); });
  g.session.draws().remove_hook(given.get());
  expect(given->close(0, px, 0, 0, px * move[3]) && given->close(1, 0, py, 0, py * move[7]) &&
             given->close(2, 0, 0, a, a * move[11] - 0.1f * a) && given->close(3, 0, 0, 1, move[11]),
         "the gun's matrix with the move in it");
  aims.reset(), worn.reset();
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  g.frame(gun());
  expect(g.hooks() == 0, "no move told for a quarter second: no draw hooked");

  // The slit of a tank 200 m from the world's middle, placed from a camera 10 cm from the frame's; and another model
  // that stands two metres beside the eye.
  std::vector<Piece> slit(2, gun().front());
  slit[0].vertex = slit[1].vertex = kSlitVertex;
  slit[0].place[0] = 200, slit[0].place[1] = 30, slit[0].place[2] = -50;
  slit[1].place[0] = 202, slit[1].place[1] = 30, slit[1].place[2] = -50;
  const float shown[3] = {200, 30, -50}, placed[3] = {200.1f, 30, -50};
  const float by[16] = {1, 0, 0, -0.1f, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  auto drives = std::make_unique<Saying>([&] { api::SetAttachedCameraMove(shown, by, placed); });
  long long before = 0;
  while_said({drives.get()}, [&] {
    g.frame(slit);
    before = g.value("moves", "draws moved");
    for (int i = 0; i < frames; ++i) g.frame(slit);
  });
  expect(g.hooks() == 1, "in a vehicle: the draws hooked");
  expect(g.value("moves", "draws moved") == before + frames, "the slit moved, no other");
  std::reverse(slit.begin(), slit.end());
  given = std::make_unique<Given>(kSlitVertex);
  g.session.draws().add_hook(given.get());
  while_said({drives.get()}, [&] { g.frame(slit), g.frame(slit); });
  g.session.draws().remove_hook(given.get());
  expect(given->close(0, px, 0, 0, px * by[3]) && given->close(1, 0, py, 0, 0) && given->close(3, 0, 0, 1, 0) &&
             given->close(4, 1, 0, 0, 199.9f) && given->close(5, 0, 1, 0, 30) && given->close(6, 0, 0, 1, -50),
         "the slit's matrices moved to the frame's camera");
  drives.reset();
  std::this_thread::sleep_for(std::chrono::milliseconds(550));
  g.frame(slit);
  expect(g.hooks() == 0, "out of the vehicle for half a second: no draw hooked");
}

void test_scope(Game& g) {
  const float right[3] = {1, 0, 0}, up[3] = {0, 1, 0}, back[3] = {0, 0, 1};
  std::vector<Piece> hud(3, flat(-1.0f, -0.01f, 1.0f, 0.01f, kSpriteVertex, kSpritePixel));
  hud[1] = flat(0.8f, 0.8f, 0.9f, 0.9f, kSpriteVertex, kSpritePixel);
  hud[2].buffers = true;  // NativeXRenderer has no copy of its vertices
  g.frame({}, hud, true);
  expect(g.value("extras", "scope ready") == 0, "no view noted: no scope");
  // Three frames with the view noted, after one in which it is heard, and what the scope counted in the three.
  std::map<std::string, long long> before;
  const auto three = [&](float zoom) {
    Saying noted([&, zoom] { api::NoteScopeView(true, right, up, back, 0.5f, zoom); });
    while_said({&noted}, [&] {
      g.frame({}, hud, true);
      for (const char* name : {"scope remembers", "scope remembers with depth", "scope applies", "scope reticle sprites",
                               "scope reticle sprites placed", "scope reticle pieces cut"}) {
        before[name] = std::max(0ll, g.value("extras", name));
      }
      for (int i = 0; i < 3; ++i) g.frame({}, hud, true);
    });
  };
  const auto more = [&](const char* name) { return g.value("extras", name) - before[name]; };
  three(1.0f);
  expect(g.value("extras", "scope ready") == 1 && more("scope remembers") == 3 && more("scope remembers with depth") >= 2,
         "the view remembered while it is not zoomed");
  expect(g.value("extras", "scope applies") == 0 && g.hooks() == 0, "no lens yet");
  three(0.2f);
  expect(more("scope applies") == 3, "the lens while zoomed");
  expect(more("scope reticle sprites") == 9 && more("scope reticle sprites placed") == 6 &&
             more("scope reticle pieces cut") == 3,
         "the long sprite is cut to the lens, the small one and the one from vertex buffers are not");
  expect(g.hooks() == 0, "the draws are hooked only from the lens to the present");
  expect(g.value("extras", "scope no target") == 0, "its targets were there");
}

// ---- A walk by dice ----

void test_walk(Game& g, uint32_t seed, int steps) {
  struct Setting {
    const char* name;
    std::vector<const char*> values;  // the first is that of nothing on
    size_t full;                      // the one of all on
  };
  const Setting kSettings[] = {
      {"native_x_renderer_antialiasing", {"off", "fxaa", "smaa", "cmaa2"}, 2},
      {"native_ao_mode", {"0", "1", "2"}, 1},
      {"native_ao_samples", {"3", "1", "2"}, 0},
      {"native_ao_quality", {"full", "half", "auto"}, 0},
      {"native_ao_strength", {"3", "1", "2"}, 0},
      {"native_gi_mode", {"0", "1", "2"}, 1},
      {"native_gi_quality", {"3", "1", "2"}, 0},
      {"native_gi_distance", {"3", "1", "2"}, 0},
      {"native_x_renderer_soft_shadows", {"off", "soft", "softer"}, 1},
      {"native_x_renderer_shadow_scale", {"0", "2", "3", "4"}, 3},
  };
  struct Doing {  // what the game says in each frame
    bool skin = false, shoots = false, aims = false, night = false, hidden = false, maps = false;
    float zoom = 0.0f;  // the scope's, 0: no view noted
    int samples = 1;
  };
  std::mt19937 dice(seed);
  const auto one_of = [&](uint32_t n) { return dice() % n; };
  const float move[16] = {1, 0, 0, -0.02f, 0, 1, 0, 0.03f, 0, 0, 1, 0.01f, 0, 0, 0, 1};
  const float fov = 2.0f * std::atan(1.0f / gun().front().py) * 180.0f / 3.14159265f;
  const float right[3] = {1, 0, 0}, up[3] = {0, 1, 0}, back[3] = {0, 0, 1};
  const std::vector<Piece> hud(3, flat(-1.0f, -0.01f, 1.0f, 0.01f, kSpriteVertex, kSpritePixel));
  Doing now;
  std::string last;  // what changed since the last comparison, for its message
  const auto play = [&](int frames) {
    for (int i = 0; i < frames; ++i) {
      if (now.skin) api::SetWeaponSkin(1);
      if (now.shoots) api::WeaponSkinShot();
      if (now.aims) api::SetWeaponLayerMove(move, fov);
      if (now.zoom > 0.0f) api::NoteScopeView(true, right, up, back, 0.5f, now.zoom);
      if (now.maps) g.shadow_map();
      g.frame(gun(), hud, true);
    }
  };
  const auto change = [&](const Setting& setting, size_t value) {
    set(setting.name, setting.values[value]);
    last += std::string(" ") + setting.name + "=" + setting.values[value];
  };
  const auto samples = [&](int count) {
    if (now.samples != count) g.session.set_msaa(count), last += " samples=" + std::to_string(count);
    now.samples = count;
  };
  const auto say = [&](bool& what, bool on, const char* name) {
    if (what != on) last += std::string(on ? " +" : " -") + name;
    what = on;
  };
  const auto night = [&](bool on) { say(now.night, on, "night"), bf_features_extras_set_sky(on ? 0.8f : 0.0f, 0.0f); };
  const auto hide = [&](bool on) { say(now.hidden, on, "hidden"), g.told.set_hud_hidden(on), g.hud_hidden |= on; };
  // Nothing on; everything; everything with four samples.
  HostSession::Picture first[3];
  uint64_t memory[2] = {}, compared = 0;
  const auto settle = [&](int which) {
    for (const Setting& setting : kSettings) set(setting.name, setting.values[which ? setting.full : 0]);
    const int count = which == 2 ? 4 : 1;
    if (now.samples != count) g.session.set_msaa(count);
    night(false), hide(false);
    now = Doing();
    now.samples = count;
    play(1);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));  // the skin's, the scope's and the aim's last word
    play(6);
    HostSession::Picture shown;
    if (!expect(g.session.read_resolved(kScene, shown) && !shown.texels.empty(), "the scene's picture")) return;
    if (first[which].texels.empty()) {
      first[which] = std::move(shown);
    } else {
      size_t off = 0, texels = shown.texels.size() / 4;
      const bool same_size = shown.texels.size() == first[which].texels.size();
      for (size_t i = 0; same_size && i < texels; ++i) off += std::memcmp(&shown.texels[i * 4], &first[which].texels[i * 4], 4) != 0;
      ++compared;
      expect(same_size && !off, "the picture of the set " + std::to_string(which) + " again: " + std::to_string(off) + " of " +
                                    std::to_string(texels) + " texels are not the same, after" + last);
    }
    last.clear();
  };
  for (int which : {0, 1, 2}) settle(which);
  expect(first[0].texels != first[1].texels && first[1].texels != first[2].texels, "the three sets do not look the same");
  for (int step = 0; step < steps; ++step) {
    for (uint32_t n = 1 + one_of(3); n; --n) {
      const Setting& setting = kSettings[one_of(uint32_t(std::size(kSettings)))];
      change(setting, one_of(uint32_t(setting.values.size())));
    }
    if (!one_of(6)) samples(1 << one_of(3));
    if (!one_of(4)) say(now.skin, one_of(2), "skin");
    if (!one_of(4)) say(now.shoots, one_of(2), "shots");
    if (!one_of(4)) say(now.aims, one_of(2), "aim");
    if (!one_of(4)) say(now.maps, one_of(2), "shadow maps");
    if (!one_of(6)) night(one_of(2));
    if (!one_of(8)) hide(one_of(2));
    if (!one_of(4)) now.zoom = float(one_of(3)) * 0.4f, last += " zoom=" + std::to_string(now.zoom);
    if (!one_of(20)) api::RepatchTextures("the walk"), last += " patched";
    play(1 + int(one_of(3)));
    if ((step + 1) % 25) continue;
    settle(int(one_of(3)));
    settle(0);
    // The second pictures of the shadow maps come and go with the calls (draw/src/given.h).
    const uint64_t used = g.session.allocator().stats().used_bytes - g.session.given().bytes();
    (step < steps / 2 ? memory[0] : memory[1]) = std::max(step < steps / 2 ? memory[0] : memory[1], used);
  }
  std::printf("the walk %u: %llu pictures of the three sets are the first ones to the bit; memory in use with nothing on, the "
              "most of each half: %.1f and %.1f MB\n", seed, (unsigned long long)compared, double(memory[0]) / (1 << 20),
              double(memory[1]) / (1 << 20));
  expect(memory[1] <= memory[0] + (4u << 20), "no memory is lost on the way");
}

// ---- A driver that refuses ----

backend::Functions g_driver;
std::atomic<uint32_t> g_refuse{0}, g_turn{0};  // so many calls of a hundred; the dice
std::atomic<uint64_t> g_refused{0};

bool refused() {
  const uint32_t part = g_refuse;
  if (!part) return false;
  uint32_t x = g_turn.fetch_add(0x9E3779B9u);
  x ^= x >> 16, x *= 0x85EBCA6Bu, x ^= x >> 13, x *= 0xC2B2AE35u, x ^= x >> 16;
  if (x % 100 >= part) return false;
  ++g_refused;
  return true;
}

#define BF_REFUSES(name, Info, Out)                                                                               \
  VKAPI_ATTR VkResult VKAPI_CALL refusing_##name(VkDevice d, const Info* info, const VkAllocationCallbacks* a, Out* out) { \
    if (!refused()) return g_driver.name(d, info, a, out);                                                        \
    *out = VK_NULL_HANDLE;                                                                                        \
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;                                                                         \
  }
BF_REFUSES(vkAllocateMemory, VkMemoryAllocateInfo, VkDeviceMemory)
BF_REFUSES(vkCreateBuffer, VkBufferCreateInfo, VkBuffer)
BF_REFUSES(vkCreateImage, VkImageCreateInfo, VkImage)
BF_REFUSES(vkCreateImageView, VkImageViewCreateInfo, VkImageView)
BF_REFUSES(vkCreateSampler, VkSamplerCreateInfo, VkSampler)
BF_REFUSES(vkCreateDescriptorPool, VkDescriptorPoolCreateInfo, VkDescriptorPool)
BF_REFUSES(vkCreateDescriptorSetLayout, VkDescriptorSetLayoutCreateInfo, VkDescriptorSetLayout)
BF_REFUSES(vkCreatePipelineLayout, VkPipelineLayoutCreateInfo, VkPipelineLayout)
BF_REFUSES(vkCreateShaderModule, VkShaderModuleCreateInfo, VkShaderModule)
BF_REFUSES(vkCreateRenderPass, VkRenderPassCreateInfo, VkRenderPass)
BF_REFUSES(vkCreateFramebuffer, VkFramebufferCreateInfo, VkFramebuffer)
BF_REFUSES(vkCreateQueryPool, VkQueryPoolCreateInfo, VkQueryPool)
#undef BF_REFUSES

template <typename Info>
VkResult refusing_pipelines(VkResult (VKAPI_PTR* make)(VkDevice, VkPipelineCache, uint32_t, const Info*,
                                                       const VkAllocationCallbacks*, VkPipeline*),
                            VkDevice d, VkPipelineCache c, uint32_t n, const Info* info, const VkAllocationCallbacks* a,
                            VkPipeline* out) {
  if (!refused()) return make(d, c, n, info, a, out);
  std::fill_n(out, n, VkPipeline(VK_NULL_HANDLE));
  return VK_ERROR_OUT_OF_DEVICE_MEMORY;
}
VKAPI_ATTR VkResult VKAPI_CALL refusing_graphics(VkDevice d, VkPipelineCache c, uint32_t n,
                                                 const VkGraphicsPipelineCreateInfo* info, const VkAllocationCallbacks* a,
                                                 VkPipeline* out) {
  return refusing_pipelines(g_driver.vkCreateGraphicsPipelines, d, c, n, info, a, out);
}
VKAPI_ATTR VkResult VKAPI_CALL refusing_compute(VkDevice d, VkPipelineCache c, uint32_t n,
                                                const VkComputePipelineCreateInfo* info, const VkAllocationCallbacks* a,
                                                VkPipeline* out) {
  return refusing_pipelines(g_driver.vkCreateComputePipelines, d, c, n, info, a, out);
}
VKAPI_ATTR VkResult VKAPI_CALL refusing_sets(VkDevice d, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* out) {
  if (!refused()) return g_driver.vkAllocateDescriptorSets(d, info, out);
  std::fill_n(out, info->descriptorSetCount, VkDescriptorSet(VK_NULL_HANDLE));
  return VK_ERROR_OUT_OF_POOL_MEMORY;
}

void test_refusals(Game& g, uint32_t seed, int frames) {
  backend::Functions& fn = g.session.device().fn;
  g_driver = fn;
#define BF_REFUSES(name) fn.name = refusing_##name;
  BF_REFUSES(vkAllocateMemory)
  BF_REFUSES(vkCreateBuffer)
  BF_REFUSES(vkCreateImage)
  BF_REFUSES(vkCreateImageView)
  BF_REFUSES(vkCreateSampler)
  BF_REFUSES(vkCreateDescriptorPool)
  BF_REFUSES(vkCreateDescriptorSetLayout)
  BF_REFUSES(vkCreatePipelineLayout)
  BF_REFUSES(vkCreateShaderModule)
  BF_REFUSES(vkCreateRenderPass)
  BF_REFUSES(vkCreateFramebuffer)
  BF_REFUSES(vkCreateQueryPool)
#undef BF_REFUSES
  fn.vkCreateGraphicsPipelines = refusing_graphics;
  fn.vkCreateComputePipelines = refusing_compute;
  fn.vkAllocateDescriptorSets = refusing_sets;
  g_turn = seed * 7919u;
  constexpr uint32_t kParts[] = {2, 5, 10, 20, 40, 70};
  g_refuse = kParts[seed % 6];
  g_forgives = true;
  test_defaults(g, frames);
  test_settings(g);
  test_textures(g);
  test_cpu_reads(g);
  test_forced_filter(g);
  test_skin(g, frames);
  test_moves(g, frames);
  test_scope(g);
  std::printf("refused: %llu calls, %u of a hundred\n", (unsigned long long)g_refused, uint32_t(g_refuse));
  g_refuse = 0;
  for (int i = 0; i < 4; ++i) g.frame();
  g_forgives = false;
}

// ---- The first frame of each setting ----

// What the driver makes on the thread of the frames, where the game waits for it, and what on others.
struct Made {
  uint32_t pipelines = 0, modules = 0;
  double ms = 0.0;
};
std::mutex g_made_lock;
Made g_made[2];  // on the frames' thread, elsewhere
std::thread::id g_frames_thread;

template <typename Call>
VkResult timed(uint32_t pipelines, uint32_t modules, const Call& call) {
  const auto start = std::chrono::steady_clock::now();
  const VkResult result = call();
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  std::lock_guard<std::mutex> hold(g_made_lock);
  Made& made = g_made[std::this_thread::get_id() != g_frames_thread];
  made.pipelines += pipelines, made.modules += modules, made.ms += ms;
  return result;
}
VKAPI_ATTR VkResult VKAPI_CALL timed_graphics(VkDevice d, VkPipelineCache c, uint32_t n,
                                              const VkGraphicsPipelineCreateInfo* info, const VkAllocationCallbacks* a,
                                              VkPipeline* out) {
  return timed(n, 0, [&] { return g_driver.vkCreateGraphicsPipelines(d, c, n, info, a, out); });
}
VKAPI_ATTR VkResult VKAPI_CALL timed_compute(VkDevice d, VkPipelineCache c, uint32_t n,
                                             const VkComputePipelineCreateInfo* info, const VkAllocationCallbacks* a,
                                             VkPipeline* out) {
  return timed(n, 0, [&] { return g_driver.vkCreateComputePipelines(d, c, n, info, a, out); });
}
VKAPI_ATTR VkResult VKAPI_CALL timed_module(VkDevice d, const VkShaderModuleCreateInfo* info,
                                            const VkAllocationCallbacks* a, VkShaderModule* out) {
  return timed(0, 1, [&] { return g_driver.vkCreateShaderModule(d, info, a, out); });
}

// Before the features are attached, which may make things from then on.
void watch_makes(Game& g) {
  backend::Functions& fn = g.session.device().fn;
  g_driver = fn;
  g_frames_thread = std::this_thread::get_id();
  fn.vkCreateGraphicsPipelines = timed_graphics;
  fn.vkCreateComputePipelines = timed_compute;
  fn.vkCreateShaderModule = timed_module;
}

// Each setting switched on in a running match: how long its first two frames take, and what the driver makes on their
// thread. A player sees the picture stand still for that long.
void test_first(Game& g, int seconds) {
  bool worn = false;
  float zoom = 0.0f;
  const float right[3] = {1, 0, 0}, up[3] = {0, 1, 0}, back[3] = {0, 0, 1};
  const std::vector<Piece> hud(3, flat(-1.0f, -0.01f, 1.0f, 0.01f, kSpriteVertex, kSpritePixel));
  const auto play = [&](int frames) {
    for (int i = 0; i < frames; ++i) {
      if (worn) api::SetWeaponSkin(1), api::WeaponSkinShot();
      if (zoom > 0.0f) api::NoteScopeView(true, right, up, back, 0.5f, zoom);
      g.frame(gun(), hud, true);
    }
  };
  const auto off = [&] {
    for (const char* name : {"native_ao_mode", "native_gi_mode"}) set(name, "0");
    for (const char* name : {"native_x_renderer_antialiasing", "native_x_renderer_soft_shadows"}) set(name, "off");
    set("native_x_renderer_shadow_scale", "0");
    worn = false, zoom = 0.0f;
  };
  off();
  play(4);
  // The time that a player needs to get into a match.
  std::this_thread::sleep_for(std::chrono::seconds(seconds));
  play(4);
  const auto first = [&](const char* name, const std::function<void()>& on) {
    double ms[3];
    Made here[3];
    on();
    for (int i = 0; i < 3; ++i) {
      {
        std::lock_guard<std::mutex> hold(g_made_lock);
        g_made[0] = Made();
      }
      const auto start = std::chrono::steady_clock::now();
      play(1);
      ms[i] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
      std::lock_guard<std::mutex> hold(g_made_lock);
      here[i] = g_made[0];
    }
    std::printf("first %-24s the frames %7.1f %7.1f %7.1f ms; made on their thread %2u and %2u pipelines, %2u and %2u shaders, "
                "%.1f and %.1f ms\n", name, ms[0], ms[1], ms[2], here[0].pipelines, here[1].pipelines, here[0].modules,
                here[1].modules, here[0].ms, here[1].ms);
    std::fflush(stdout);
  };
  for (int round = 0; round < 2; ++round) {
    for (const char* method : {"fxaa", "smaa", "cmaa2"}) {
      first(method, [&] { set("native_x_renderer_antialiasing", method); });
      off(), play(2);
    }
    first("occlusion", [&] { set("native_ao_mode", "1"); });
    first("light beside it", [&] { set("native_gi_mode", "1"); });
    off(), play(2);
    first("occlusion and light", [&] { set("native_ao_mode", "1"), set("native_gi_mode", "1"); });
    off(), play(2);
    first("soft shadows", [&] { set("native_x_renderer_soft_shadows", "soft"), set("native_x_renderer_shadow_scale", "4"); });
    off(), play(2);
    first("skin", [&] { worn = true; });
    off();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    play(2);
    first("scope", [&] { zoom = 0.4f; });
    off();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    play(2);
  }
  std::lock_guard<std::mutex> hold(g_made_lock);
  std::printf("first: elsewhere %u pipelines and %u shaders in %.1f ms\n", g_made[1].pipelines, g_made[1].modules, g_made[1].ms);
}

double best_ns(int rounds, const std::function<void()>& work) {
  double best = 1e18;
  for (int i = 0; i < rounds; ++i) {
    const auto start = std::chrono::steady_clock::now();
    work();
    best = std::min(best, std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count());
  }
  return best;
}

// ---- The cost on the CPU ----

// Times what the features take of a draw as the session hands it on (SessionFeatures), at one real draw.
class DrawTimer final : public DrawHook {
 public:
  explicit DrawTimer(Game& game) : game_(game) {}
  uint32_t calls() const override { return kHookAfter; }
  void after(VkCommandBuffer cmd, const DrawHookInfo& draw, DrawResult result) override {
    if (draw.call->vertex_hash != kGunVertex || best > 0) return;
    constexpr int kTimes = 2000;
    best = best_ns(100, [&] {
             for (int i = 0; i < kTimes; ++i) {
               game_.told.draw_start(*draw.call);
               game_.told.after(cmd, draw, result);
             }
           }) / kTimes;
  }
  double best = 0;

 private:
  Game& game_;
};

void bench(Game& g) {
  {
    DrawTimer timer(g);
    g.session.draws().add_hook(&timer);
    g.frame(gun());
    g.session.draws().remove_hook(&timer);
    std::printf("bench: a draw as the session hands it on, before and after: %.1f ns\n", timer.best);
  }
  constexpr int kDraws = 3000;
  float registers[256 * 4] = {};
  const float rows[16] = {1.1f, 0, 0, 0, 0, 2.0f, 0, 0, 0, 0, 1.0001f, -0.1f, 0, 0, 1.0f, 0};
  std::memcpy(registers, rows, sizeof(rows));
  GuestSurface surfaces[5];
  const uint32_t size = (kWidth - 1) << 18 | (kHeight - 1) << 3;
  surfaces[0] = read_surface(0x3000, false, kWidth, 0, size);
  surfaces[4] = read_surface(0x3100, true, kWidth, 720 | 1u << 16, size);
  features::DrawInfo info;
  info.vertex_hash = kWorldVertex, info.pixel_hash = kPlainPixel;
  info.pixel_shader = true;
  info.color0_width = info.sized_width = kWidth, info.color0_height = info.sized_height = kHeight;
  info.color_count = 1;
  info.depth_bound = info.depth_enable = info.depth_write = true;
  info.z_min = 0.0133f, info.z_max = 0.0f;
  info.vertex_registers = registers;
  info.vertex_float_bitmap[0] = 0xF;
  info.surfaces = surfaces;
  info.main_view = true;
  features::DrawStart start;
  start.vertex_hash = info.vertex_hash, start.pixel_hash = info.pixel_hash;
  start.pixel_shader = true;
  start.first_width = start.color0_width = kWidth, start.first_height = start.color0_height = kHeight;
  start.surfaces = surfaces;
  // Each draw with a matrix of its own (its object's place), as most of the game's have.
  auto tell = [&](features::Frame& frame) {
    for (int i = 0; i < kDraws; ++i) {
      registers[3] = float(i & 255);
      frame.draw_start(start);
      frame.draw(info);
    }
  };
  // A shader the table of matrices lists (matrices.inc: its camera matrix at c0), and one it does not.
  for (const auto& [hash, name] : {std::pair(uint64_t(0x00AB67BFF5297087ull), "a listed shader"),
                                   std::pair(kWorldVertex, "a shader not listed")}) {
    info.vertex_hash = start.vertex_hash = hash;
    features::Frame bare;
    tell(bare);  // the view starts
    tell(g.told.frame());
    const double without = best_ns(200, [&] { tell(bare); });
    const double with = best_ns(200, [&] { tell(g.told.frame()); });
    std::printf("bench: %s, a draw before the AO point told to the frame: %.1f ns with no feature, %.1f ns with this "
                "track's: %.1f ns more, %.3f ms for %d draws\n",
                name, without / kDraws, with / kDraws, (with - without) / kDraws, (with - without) * 1e-6, kDraws);
  }
  // Past the AO point no vote is taken.
  set("native_ao_mode", "0"), set("native_gi_mode", "0");
  g.told.frame().present();
  features::Frame bare;
  tell(bare), tell(g.told.frame());
  const double without = best_ns(200, [&] { tell(bare); }), with = best_ns(200, [&] { tell(g.told.frame()); });
  std::printf("bench: with no vote: %.1f ns with no feature, %.1f ns with this track's: %.1f ns more\n", without / kDraws,
              with / kDraws, (with - without) / kDraws);
  const double present = best_ns(2000, [&] { g.told.frame().present(); }), empty = best_ns(2000, [&] { bare.present(); });
  std::printf("bench: a Present: %.0f ns with no feature, %.0f ns with this track's\n", empty, present);
}

double middle(std::vector<double> of) {
  if (of.empty()) return 0.0;
  std::nth_element(of.begin(), of.begin() + of.size() / 2, of.end());
  return of[of.size() / 2];
}

// What each feature adds to the GPU time of a frame. The feature and the plain frame take turns in short blocks, and a
// block with it is compared with the two beside it, since the card changes its clock as it likes. The shortest frame of
// a block counts: another program's work may come in between the two timestamps of a frame. On a card that other
// programs keep busy the clock stands still and few frames are whole: then the shortest frames of all blocks are the
// better answer. Both are printed.
void bench_gpu(Game& g, int rounds, float scale) {
  if (!expect(g.time_frames(), "the timestamps")) return;
  const float right[3] = {1, 0, 0}, up[3] = {0, 1, 0}, back[3] = {0, 0, 1};
  float zoom = 0.0f;
  bool worn = false;
  // Without a block's first frames, which make images and pipelines.
  auto block = [&](int first, int count) {
    double shortest = 1e9;
    for (int i = 0; i < first + count; ++i) {
      if (worn) api::SetWeaponSkin(1);
      if (zoom > 0.0f) api::NoteScopeView(true, right, up, back, 0.5f, zoom);
      g.frame(gun(), {}, true);
      if (i >= first && g.gpu_ms > 0) shortest = std::min(shortest, g.gpu_ms);
    }
    return shortest;
  };
  auto off = [&] {
    set("native_x_renderer_antialiasing", "off"), set("native_ao_mode", "0"), set("native_gi_mode", "0");
    worn = false, zoom = 0.0f;
  };
  std::vector<double> plain;
  auto line = [&](const std::string& name, const std::function<void()>& on) {
    std::vector<double> more;
    double shortest_with = 1e9, shortest_plain = 1e9;
    off();
    block(8, 4);
    double before = block(4, 16);
    for (int i = 0; i < rounds; ++i) {
      on();
      const double with = block(8, 24);
      // The skin's and the scope's last word counts for a quarter second.
      const bool told = worn || zoom > 0.0f;
      off();
      if (told) std::this_thread::sleep_for(std::chrono::milliseconds(300));
      const double after = block(4, 16);
      more.push_back(with - (before + after) / 2);
      shortest_with = std::min(shortest_with, with);
      shortest_plain = std::min({shortest_plain, before, after});
      plain.push_back(after);
      before = after;
    }
    std::printf("gpu %.0f x %.0f: %-44s %.3f ms by the shortest frames, %.3f ms by the blocks\n", kWidth * scale,
                kHeight * scale, name.c_str(), shortest_with - shortest_plain, middle(more));
    std::fflush(stdout);
  };
  for (const char* method : {"fxaa", "cmaa2", "smaa"}) {
    line(std::string("antialiasing ") + method, [&, method] { set("native_x_renderer_antialiasing", method); });
  }
  struct Level {
    const char* name;
    std::vector<std::pair<const char*, const char*>> settings;
  };
  const std::vector<Level> levels = {
      {"occlusion, samples 2 (default)", {{"native_ao_mode", "1"}, {"native_ao_samples", "2"}}},
      {"occlusion, samples 3 at full size (Ultra)",
       {{"native_ao_mode", "1"}, {"native_ao_samples", "3"}, {"native_ao_quality", "full"}}},
      {"global light, quality 1", {{"native_gi_mode", "1"}, {"native_gi_quality", "1"}}},
      {"global light, quality 2 (default)", {{"native_gi_mode", "1"}, {"native_gi_quality", "2"}}},
      {"global light, quality 3 (Ultra)", {{"native_gi_mode", "1"}, {"native_gi_quality", "3"}}},
      {"both as Ultra has them, light from further",
       {{"native_ao_mode", "1"}, {"native_ao_samples", "3"}, {"native_ao_quality", "full"}, {"native_gi_mode", "1"},
        {"native_gi_quality", "3"}, {"native_gi_distance", "3"}}},
  };
  for (const Level& level : levels) {
    std::vector<std::pair<std::string, std::string>> was;
    for (const auto& [name, value] : level.settings) was.emplace_back(name, rex::cvar::GetFlagByName(name));
    line(level.name, [&] {
      for (const auto& [name, value] : level.settings) set(name, value);
    });
    for (const auto& [name, value] : was) set(name.c_str(), value.c_str());
  }
  line("weapon skin", [&] { worn = true; });
  line("scope's lens, zoomed", [&] { zoom = 0.2f; });
  line("scope's view remembered", [&] { zoom = 1.0f; });
  std::printf("gpu %.0f x %.0f: a frame with no feature %.3f ms\n", kWidth * scale, kHeight * scale, middle(plain));
}

}  // namespace

// The weather's shaders in this program: that of its mask. And what WorldDepth (scene_textures.cpp) needs, which nothing here
// makes.
namespace bf::render::weather {
gfx::RefCntAutoPtr<gfx::IShader> MakeShader(gfx::IRenderDevice*, const char*) { return {}; }
void log_line(LogLevel, const std::string&) {}
std::span<const ShaderCode> weather_shaders() {
  static const ShaderCode code[] = {{"surface_mask_ps", gfx::SHADER_TYPE_PIXEL,
                                     reinterpret_cast<const uint32_t*>(g_mask_program.data()), g_mask_program.size()}};
  return code;
}
}  // namespace bf::render::weather

int main(int argc, char** argv) {
  const char *set_path = nullptr, *vs = nullptr, *ps = nullptr;
  int frames = 8, device = -1;
  bool time = false, gpu = false, alone = false;
  int first = -1;
  uint32_t refuse = 0, walk = 0;
  float scale = 1.0f;
  for (int i = 1; i < argc; ++i) {
    auto next = [&] { return i + 1 < argc ? argv[++i] : ""; };
    if (!std::strcmp(argv[i], "--set")) set_path = next();
    else if (!std::strcmp(argv[i], "--vs")) vs = next();
    else if (!std::strcmp(argv[i], "--ps")) ps = next();
    else if (!std::strcmp(argv[i], "--mask")) g_mask_program = read_file(next());
    else if (!std::strcmp(argv[i], "--frames")) frames = std::max(3, std::atoi(next()));
    else if (!std::strcmp(argv[i], "--device")) device = std::atoi(next());
    else if (!std::strcmp(argv[i], "--bench")) time = true;
    else if (!std::strcmp(argv[i], "--gpu")) gpu = true;
    else if (!std::strcmp(argv[i], "--alone")) alone = true;
    else if (!std::strcmp(argv[i], "--refuse")) refuse = uint32_t(std::atoi(next()));
    else if (!std::strcmp(argv[i], "--walk")) walk = uint32_t(std::atoi(next()));
    else if (!std::strcmp(argv[i], "--first")) first = std::atoi(next());
    else if (!std::strcmp(argv[i], "--scale")) scale = std::max(1.0f, float(std::atof(next())));
  }
  if (!set_path || !vs || !ps) return 2;
  api::set_renders(true);
  Game* g = new Game();  // the features keep pointers to it to the end of the process
  std::string error;
  if (!g->create(set_path, read_file(vs), read_file(ps), device, scale, &error)) {
    std::printf("FAIL the session: %s\n", error.c_str());
    return 1;
  }
  std::printf("device: %s\n", g->session.device_name());
  std::string names;
  for (const features::GameFeature* f = features::game_features(); f; f = f->next) names += std::string(" ") + f->name;
  expect(names == " aa ao extras moves shadows", "the features in the list:" + names);
  if (first >= 0) watch_makes(*g);
  g->attach();
  if (first >= 0) {
    test_first(*g, first);
  } else if (time) {
    g->frame();
    bench(*g);
  } else if (gpu) {
    bench_gpu(*g, frames, scale);
  } else if (refuse) {
    test_refusals(*g, refuse, frames);
    expect(g->session.stats().failed_submits == 0 && !g->session.lost(), "no submit failed");
  } else if (walk) {
    test_walk(*g, walk, frames);
    expect(g->session.stats().failed_submits == 0 && !g->session.lost(), "no submit failed");
  } else if (alone) {
    // The skin and the scope with nothing else on that needs the draws.
    set("native_ao_mode", "0"), set("native_gi_mode", "0");
    g->frame();
    expect(!g->told.tells_draws(), "nothing needs the draws");
    test_skin(*g, frames);
    g->frame();
    expect(!g->told.tells_draws(), "the skin off: no draw told");
    test_moves(*g, frames);
    expect(!g->told.tells_draws(), "the move over: no draw told");
    test_scope(*g);
    expect(g->told.tells_draws(), "the scope's view noted: told");
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    g->frame();
    expect(!g->told.tells_draws(), "the view noted no more: no draw told");
  } else {
    test_defaults(*g, frames);
    test_settings(*g);
    test_sections(*g);
    test_benchmark(*g);
    test_textures(*g);
    test_cpu_reads(*g);
    test_forced_filter(*g);
    test_skin(*g, frames);
    test_moves(*g, frames);
    test_scope(*g);
    test_weather_mask(*g, 1);
    test_target_textures(*g);
    expect(g->session.stats().failed_submits == 0 && !g->session.lost(), "no submit failed");
    if (g_failures) {
      for (const char* feature : {"aa", "ao", "extras", "moves", "shadows"}) {
        for (const auto& [name, text] : g->report(feature)) std::printf("%s\t%s\t%s\n", feature, name.c_str(), text.c_str());
      }
    }
  }
  std::printf("test_program: %llu frames, %llu draws, %llu checks, %d failures\n", (unsigned long long)g->frames,
              (unsigned long long)g->draws, (unsigned long long)g_checks, g_failures);
  std::fflush(stdout);
  // The program keeps its session to the end of the process, as here. With --refuse it goes, what was made and what was
  // not, so that a checking layer tells all it saw. The features keep their pictures: the backend's warning says so.
  if (refuse) g->told.detach(), g->destroy();
  else g->session.device().wait_idle();
  std::_Exit(g_failures ? 1 : 0);
}
